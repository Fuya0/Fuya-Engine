// Optional Windows QA tool. ETW supplies raw QPC ticks, never wall-clock time.
// No kernel ETL is written. Only the selected thread's transitions and packets
// submitted by the target process may leave the real-time consumer.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <evntrace.h>
#include <evntcons.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <sstream>
#include <vector>
#pragma comment(lib,"advapi32.lib")
namespace fs=std::filesystem;
namespace {
using Tick=std::int64_t;
using Key=std::uint64_t;
constexpr GUID frameId{0x1d7897df,0x8e7b,0x4974,{0x86,0xbf,0x06,0x0d,0xb3,0x3a,0xb7,0xef}};
constexpr GUID dxgi{0xca11c036,0x0102,0x4a2d,{0xa6,0xad,0xf0,0x3c,0xfe,0xd5,0xd3,0xc9}};
constexpr GUID d3d12{0x5d8087dd,0x3a9b,0x4f56,{0x90,0xdf,0x49,0x19,0x6c,0xdc,0x4f,0x11}};
constexpr GUID threadId{0x3d6fa8d1,0xfe05,0x11d0,{0x9d,0xda,0x00,0xc0,0x4f,0xd7,0xba,0x7c}};
constexpr GUID dxgk{0x802ec45a,0x1e99,0x4b83,{0x99,0x20,0x87,0xc9,0x82,0x77,0xba,0x9d}};
void require(bool result,const char* message){if(!result)throw std::runtime_error(message);}
Tick qpc(){LARGE_INTEGER value;QueryPerformanceCounter(&value);return value.QuadPart;}
template<class T> T number(std::string_view s){
    T v{};
    auto p=std::from_chars(s.data(),s.data()+s.size(),v);
    require(p.ec==std::errc{}&&p.ptr==s.data()+s.size(),"Invalid number");
    return v;
}
struct Row {
    std::array<std::string_view,256> columns{};
    size_t size{};
    explicit Row(std::string_view line){
        while(!line.empty()){
            require(size<columns.size(),"Too many CSV fields");
            auto i=line.find(',');
            columns[size++]=line.substr(0,i);
            if(i==line.npos)break;
            line.remove_prefix(i+1);
        }
    }
    size_t field(std::string_view name)const{
        for(size_t i=0;i<size;++i)if(columns[i]==name)return i;
        throw std::runtime_error("Missing CSV field: "+std::string(name));
    }
    template<class T> T get(size_t i)const{
        require(i<size,"Truncated CSV");
        return number<T>(columns[i]);
    }
};
// CPU event codes: 1 running, 2 runnable, 3 descheduled. Code 4 is the
// lifetime of an OS graphics queue packet (includes queueing; not GPU time).
struct SystemSink {
    DWORD pid{},tid{};
    std::ostream& output;
    std::map<std::pair<Key,DWORD>,Tick> packets;
    size_t switches{},ready{},queueStarts{},queueEnds{},unknown{},overflow{},duplicates{},badTime{};
    bool failed{};
    SystemSink(DWORD process,DWORD thread,std::ostream& stream):pid(process),tid(thread),output(stream){}
    template<class T> static T load(const EVENT_RECORD& r,unsigned offset){
        T v{};
        memcpy(&v,static_cast<const BYTE*>(r.UserData)+offset,sizeof(v));
        return v;
    }
    void consume(const EVENT_RECORD& r){
        const auto& h=r.EventHeader;
        const auto& d=h.EventDescriptor;
        const auto stamp=h.TimeStamp.QuadPart;
        if(h.ProviderId==threadId){
            // Microsoft Thread_V2 MOF. Ignore other threads before any output.
            if(d.Opcode==36&&r.UserDataLength>=24){
                if(load<DWORD>(r,0)==tid){
                    output<<stamp<<",1,0,0,0\n";++switches;
                }else if(load<DWORD>(r,4)==tid){
                    auto state=load<BYTE>(r,14);
                    bool runnable=state==1||state==3||state==7;
                    output<<stamp<<(runnable?",2":",3")<<",0,0,0\n";++switches;
                }
            }else if(d.Opcode==50&&r.UserDataLength>=4&&load<DWORD>(r,0)==tid){
                output<<stamp<<",2,0,0,0\n";++ready;
            }
            return;
        }
        if(h.ProviderId!=dxgk||(d.Id!=178&&d.Id!=180))return;
        bool start=d.Id==178;
        if(start&&h.ProcessId!=pid)return;
        // QueuePacket_Start/Stop v1. A completion often belongs to System, so
        // pair by context and submit sequence, never by completion process.
        const unsigned width=h.Flags&EVENT_HEADER_FLAG_32_BIT_HEADER?4:8;
        if(d.Version!=1||r.UserDataLength<width+(start?8:16)){
            if(start)++unknown;
            return;
        }
        Key context=width==4?load<DWORD>(r,0):load<Key>(r,0);
        auto k=std::pair{context,load<DWORD>(r,width+4)};
        if(start){
            ++queueStarts;
            if(packets.size()>=65536){++overflow;return;}
            if(!packets.emplace(k,stamp).second){++duplicates;packets[k]=0;}
        }else if(auto i=packets.find(k);i!=packets.end()){
            if(i->second&&stamp>=i->second){
                output<<stamp<<",4,"<<i->second<<','<<(load<DWORD>(r,width+8)!=0)
                      <<','<<(load<DWORD>(r,width+12)!=0)<<'\n';
                ++queueEnds;
            }else ++badTime;
            packets.erase(i);
        }
    }
    static void WINAPI callback(PEVENT_RECORD r)noexcept{
        auto& sink=*static_cast<SystemSink*>(r->UserContext);
        if(sink.failed)return;
        try{sink.consume(*r);}catch(...){sink.failed=true;}
    }
};
struct Session {
    struct Storage { EVENT_TRACE_PROPERTIES p{}; wchar_t name[128]{}; } storage;
    TRACEHANDLE handle{};
    ULONG systemError{ERROR_NOT_READY},regularError{ERROR_NOT_READY},gpuError{ERROR_NOT_READY},stopError{ERROR_NOT_READY};
    bool kernel{};
    ULONG begin(bool cpu){
        storage={};
        auto& p=storage.p;
        p.Wnode.BufferSize=sizeof(storage);
        p.Wnode.Flags=WNODE_FLAG_TRACED_GUID;
        p.Wnode.ClientContext=1;
        p.LoggerNameOffset=offsetof(Storage,name);
        p.LogFileMode=EVENT_TRACE_REAL_TIME_MODE|(cpu?EVENT_TRACE_SYSTEM_LOGGER_MODE:0);
        p.BufferSize=64;
        p.MinimumBuffers=32;
        p.MaximumBuffers=128;
        p.FlushTimer=1;
        if(cpu)p.EnableFlags=EVENT_TRACE_FLAG_CSWITCH|EVENT_TRACE_FLAG_DISPATCHER;
        swprintf_s(storage.name,L"Fuya.Schedule.%lu.%lld",GetCurrentProcessId(),qpc());
        TRACEHANDLE own{};
        ULONG err=StartTraceW(&own,storage.name,&p);
        if(!err){handle=own;kernel=cpu;}
        return err;
    }
    bool start(){
        systemError=begin(true);
        if(systemError){
            regularError=begin(false);
            if(regularError)return false;
        }
        // The event ID filter avoids high-volume unrelated DxgKrnl traffic.
        // Deliberately avoid its Performance channel keyword.
        struct {EVENT_FILTER_EVENT_ID head; USHORT stop;} ids{{TRUE,0,2,{178}},180};
        EVENT_FILTER_DESCRIPTOR filter{reinterpret_cast<ULONGLONG>(&ids),sizeof(ids),EVENT_FILTER_TYPE_EVENT_ID};
        ENABLE_TRACE_PARAMETERS parameters{};
        parameters.Version=ENABLE_TRACE_PARAMETERS_VERSION_2;
        parameters.FilterDescCount=1;
        parameters.EnableFilterDesc=&filter;
        gpuError=EnableTraceEx2(handle,&dxgk,EVENT_CONTROL_CODE_ENABLE_PROVIDER,TRACE_LEVEL_INFORMATION,1,0,1000,&parameters);
        return kernel||!gpuError;
    }
    void stop()noexcept{
        if(!handle)return;
        stopError=ControlTraceW(handle,nullptr,&storage.p,EVENT_TRACE_CONTROL_STOP);
        handle=0;
    }
    ~Session(){stop();}
};
volatile LONG interrupted{};
BOOL WINAPI cancelTrace(DWORD ctrl){
    if(ctrl==CTRL_C_EVENT||ctrl==CTRL_BREAK_EVENT){
        InterlockedExchange(&interrupted,1);
        return TRUE;
    }
    return FALSE;
}
void systemTrace(DWORD pid,DWORD tid,const fs::path& dir,DWORD seconds){
    Session session;
    bool probe=!pid;
    std::ofstream stream;
    HANDLE child{};
    if(!probe){
        require(tid&&seconds>0&&seconds<=7200,"Invalid capture target or duration");
        child=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,pid);
        require(child!=nullptr,"Target process unavailable");
        HANDLE th=OpenThread(THREAD_QUERY_LIMITED_INFORMATION,FALSE,tid);
        require(th&&GetProcessIdOfThread(th)==pid,"Target thread mismatch");
        CloseHandle(th);
        fs::create_directories(dir);
        require(!fs::exists(dir/"system.csv")&&!fs::exists(dir/"system-status.json"),"Use a new capture directory");
        stream.open(dir/"system.csv",std::ios::trunc);
        require(stream.good(),"Cannot create system.csv");
        stream<<"qpc,event,submitted,preempted,timeout\n";
    }
    SystemSink sink(pid,tid,stream);
    ULONG consumerError=ERROR_NOT_READY;
    Tick begin=0,end=0;
    SetConsoleCtrlHandler(cancelTrace,TRUE);
    bool active=session.start();
    if(active&&!probe){
        EVENT_TRACE_LOGFILEW log{};
        log.LoggerName=session.storage.name;
        log.ProcessTraceMode=PROCESS_TRACE_MODE_EVENT_RECORD|PROCESS_TRACE_MODE_REAL_TIME|PROCESS_TRACE_MODE_RAW_TIMESTAMP;
        log.EventRecordCallback=&SystemSink::callback;
        log.Context=&sink;
        TRACEHANDLE reader=OpenTraceW(&log);
        if(reader==INVALID_PROCESSTRACE_HANDLE)consumerError=GetLastError();
        else{
            begin=qpc();
            std::thread worker([&]{consumerError=ProcessTrace(&reader,1,nullptr,nullptr);});
            const auto deadline=GetTickCount64()+seconds*1000ULL;
            while(!InterlockedCompareExchange(&interrupted,0,0)&&GetTickCount64()<deadline&&
                  WaitForSingleObject(child,125)==WAIT_TIMEOUT){}
            end=qpc();
            session.stop();
            if(session.stopError)CloseTrace(reader);
            worker.join();
            if(!session.stopError)CloseTrace(reader);
        }
    }
    session.stop();
    SetConsoleCtrlHandler(cancelTrace,FALSE);
    if(child)CloseHandle(child);
    if(!probe){stream.close();require(stream.good(),"Failed to finish system.csv");}
    auto& p=session.storage.p;
    std::ofstream file;
    if(!probe){file.open(dir/"system-status.json");require(file.good(),"Cannot write trace status");}
    std::ostream& out=probe?std::cout:file;
    out<<"{\"systemError\":"<<session.systemError<<",\"fallbackError\":"<<session.regularError
       <<",\"gpuError\":"<<session.gpuError<<",\"stopError\":"<<session.stopError
       <<",\"systemAvailable\":"<<(session.kernel?"true":"false")
       <<",\"gpuAvailable\":"<<(!session.gpuError?"true":"false")
       <<",\"consumerError\":"<<consumerError<<",\"consumerFault\":"<<(sink.failed?"true":"false")
       <<",\"pid\":"<<pid<<",\"tid\":"<<tid<<",\"start\":"<<begin<<",\"end\":"<<end
       <<",\"eventsLost\":"<<p.EventsLost<<",\"buffersLost\":"<<p.RealTimeBuffersLost
       <<",\"switches\":"<<sink.switches<<",\"ready\":"<<sink.ready
       <<",\"queueStarts\":"<<sink.queueStarts<<",\"queueEnds\":"<<sink.queueEnds
       <<",\"overflow\":"<<sink.overflow<<",\"badTime\":"<<sink.badTime
       <<",\"duplicates\":"<<sink.duplicates<<",\"unsupported\":"<<sink.unknown<<"}\n";
}
struct Payload {
    Key index;
    Tick begin,update,draw,record,present,end;
    Key source;
    double wait;
    Key cycles;
};
static_assert(sizeof(Payload)==80);
struct Frame {
    Payload data{};
    Tick onCPU{},descheduled{},ready{},maxQueue{},maxSubmit{-1},maxPresent{-1};
    unsigned dxgi{},executes{},completed{},preemptions{},timeouts{};
    bool marker{};
};
struct Analysis {
    std::vector<Frame> frames;
    std::array<Tick,4> calls{};
    size_t executePairs{},presentPairs{},ambiguousCalls{};
    Tick longestSubmit{},longestPresent{};
    DWORD pid{},tid{};
    Tick frequency{};
    size_t markers{},dxgiCalls{},executes{},badMarkers{},unsupported{},firstMarker{},lastMarker{};
    ULONG lostBuffers{},lostEvents{};
    bool hasCPU{},hasGPU{},api{};
    Tick captureStart{},captureEnd{};
    void readFrames(const fs::path& dir){
        std::ifstream input(dir/"frames.csv");
        std::string head,line;
        require(bool(std::getline(input,head)),"frames.csv unavailable");
        Row h(head);
        size_t n=h.field("frame"),begin=h.field("qpc_begin"),end=h.field("qpc_end"),freq=h.field("qpc_freq"),
            thread=h.field("thread_id"),update=h.field("qpc_update"),draw=h.field("qpc_draw"),
            record=h.field("qpc_record"),present=h.field("qpc_present"),source=h.field("fence_source"),
            wait=h.field("fence_ms"),first=h.field("cycle_begin"),last=h.field("cycle_end");
        while(std::getline(input,line)){
            Row r(line);
            auto id=r.get<DWORD>(thread);
            auto hz=r.get<Tick>(freq);
            if(frames.empty()){tid=id;frequency=hz;}
            require(id==tid&&hz==frequency&&hz>0,"CSV clock or thread changed");
            Frame f{};
            Payload& v=f.data;
            v={r.get<Key>(n),r.get<Tick>(begin),r.get<Tick>(update),r.get<Tick>(draw),r.get<Tick>(record),
               r.get<Tick>(present),r.get<Tick>(end),r.get<Key>(source),r.get<double>(wait),r.get<Key>(last)-r.get<Key>(first)};
            require(v.index==frames.size()+1&&v.end>v.begin&&
                    (frames.empty()||frames.back().data.end==v.begin),"Non-contiguous frame capture");
            frames.push_back(f);
        }
        require(input.eof()&&!frames.empty(),"No frame boundaries");
    }
    auto lookup(Tick stamp){
        return std::lower_bound(frames.begin(),frames.end(),stamp,
            [](const Frame& f,Tick t){return f.data.end<t;});
    }
    void mark(const EVENT_RECORD& r){
        auto& h=r.EventHeader;
        if(h.ProcessId!=pid)return;
        auto id=h.EventDescriptor.Id;
        if(h.ProviderId==frameId&&id==41){
            if(h.EventDescriptor.Version!=1||r.UserDataLength!=sizeof(Payload)){++unsupported;return;}
            auto p=SystemSink::load<Payload>(r,0);
            if(h.ThreadId!=tid||!p.index||p.index>frames.size()){++badMarkers;return;}
            auto& f=frames[static_cast<size_t>(p.index)-1];
            auto& v=f.data;
            if(f.marker||v.begin!=p.begin||v.end!=p.end||v.source!=p.source||v.cycles!=p.cycles||
               v.update!=p.update||v.draw!=p.draw||v.present!=p.present||v.record!=p.record||
               !std::isfinite(p.wait)||!std::isfinite(v.wait)||std::abs(v.wait-p.wait)>0.00000051){
                ++badMarkers;return;
            }
            f.marker=true;
            ++markers;
            auto frame=static_cast<size_t>(p.index);
            if(!firstMarker||frame<firstMarker)firstMarker=frame;
            if(frame>lastMarker)lastMarker=frame;
            return;
        }
        if(!api)return;
        // Only match API calls on the main thread. Their elapsed durations
        // can include descheduling and are not hardware execution timestamps.
        if(h.ThreadId!=tid)return;
        bool present=h.ProviderId==dxgi&&(id==42||id==43||id==178||id==179);
        bool execute=h.ProviderId==d3d12&&(id==53||id==54||id==139||id==140);
        if(!present&&!execute)return;
        bool start=present?(id==42||id==178):(id==53||id==139);
        Tick t=h.TimeStamp.QuadPart;
        auto& call=calls[(present?2:0)+(id>=100?1:0)];
        if(start){
            auto i=lookup(t);
            if(i==frames.end()||t<=i->data.begin)return;
            if(present){++i->dxgi;++dxgiCalls;}
            else{++i->executes;++executes;}
            if(call){++ambiguousCalls;call=-1;}
            else call=t;
        }else if(call){
            auto begin=call;
            call=0;
            if(begin<0||t<begin)return;
            auto& f=*lookup(begin);
            auto& longest=present?f.maxPresent:f.maxSubmit;
            longest=(std::max)(longest,t-begin);
            if(present){++presentPairs;longestPresent=(std::max)(longestPresent,t-begin);}
            else{++executePairs;longestSubmit=(std::max)(longestSubmit,t-begin);}
        }
    }
    static void WINAPI consume(PEVENT_RECORD r)noexcept{
        static_cast<Analysis*>(r->UserContext)->mark(*r);
    }
    void readPrivate(const fs::path& dir){
        auto path=(dir/"fuya.etl").wstring();
        EVENT_TRACE_LOGFILEW log{};
        log.LogFileName=path.data();
        log.ProcessTraceMode=PROCESS_TRACE_MODE_EVENT_RECORD|PROCESS_TRACE_MODE_RAW_TIMESTAMP;
        log.EventRecordCallback=&Analysis::consume;
        log.Context=this;
        auto reader=OpenTraceW(&log);
        require(reader!=INVALID_PROCESSTRACE_HANDLE,"Failed to open private fuya.etl");
        auto err=ProcessTrace(&reader,1,nullptr,nullptr);
        CloseTrace(reader);
        require(!err,"Private ETW reader failed");
        lostBuffers=log.LogfileHeader.BuffersLost;
        lostEvents=log.EventsLost;
        require(markers&&!badMarkers&&!unsupported,"Private trace does not match frames.csv");
    }
    void interval(Tick from,Tick to,unsigned state){
        if(to<=from)return;
        for(auto i=lookup(from);i!=frames.end()&&i->data.begin<to;++i){
            Tick delta=(std::min)(to,i->data.end)-(std::max)(from,i->data.begin);
            if(delta<=0)continue;
            if(state==1)i->onCPU+=delta;
            else{
                i->descheduled+=delta;
                if(state==2)i->ready+=delta;
            }
        }
    }
    void readSystem(std::istream& stream){
        std::string line;
        require(bool(std::getline(stream,line))&&line=="qpc,event,submitted,preempted,timeout","Unknown system.csv");
        Tick last=0;
        unsigned state=0;
        while(std::getline(stream,line)){
            Row r(line);
            auto t=r.get<Tick>(0);
            unsigned code=r.get<unsigned>(1);
            require(code>=1&&code<=4,"Malformed system event");
            if(t<captureStart||t>captureEnd)continue;
            if(code==4){
                if(!hasGPU)continue;
                Tick submitted=r.get<Tick>(2);
                if(submitted<captureStart||submitted>t)continue;
                auto i=lookup(t);
                if(i==frames.end()||t<=i->data.begin)continue;
                ++i->completed;
                i->preemptions+=r.get<unsigned>(3);
                i->timeouts+=r.get<unsigned>(4);
                i->maxQueue=(std::max)(i->maxQueue,t-submitted);
            }else if(hasCPU){
                require(!last||t>=last,"Out-of-order CPU transitions");
                if(state)interval(last,t,state);
                last=t;
                state=code;
            }
        }
        // No assumptions before the first or after the last observed switch.
        require(stream.eof(),"Invalid system.csv");
    }
    void report(const fs::path& dir){
        std::ofstream out(dir/"trace-frames.csv",std::ios::trunc);
        out<<"frame,qpc_begin,qpc_end,wall_ms,fence_source,fence_ms,marker,api_execute_starts,dxgi_present_starts,"
               "api_execute_longest_ms,dxgi_present_longest_ms,cpu_covered_ms,cpu_running_ms,cpu_off_ms,cpu_ready_observed_ms,queue_completed,queue_max_lifetime_ms,"
               "queue_preempted,queue_timeout\n";
        out<<std::fixed<<std::setprecision(6);
        size_t covered=0,slow=0,slowMarked=0,preempt=0,complete=0,timeout=0;
        auto ms=[this](Tick t){return 1000.*t/double(frequency);};
        for(auto& f:frames){
            auto& v=f.data;
            auto wall=ms(v.end-v.begin);
            if(v.index!=1&&wall>50){++slow;if(f.marker)++slowMarked;}
            out<<v.index<<','<<v.begin<<','<<v.end<<','<<wall<<','<<v.source<<','<<v.wait<<','<<f.marker<<',';
            if(api&&f.marker)out<<f.executes<<','<<f.dxgi;else out<<',';
            out<<',';
            if(api&&f.marker&&f.maxSubmit>=0)out<<ms(f.maxSubmit);
            out<<',';
            if(api&&f.marker&&f.maxPresent>=0)out<<ms(f.maxPresent);
            out<<',';
            if(hasCPU&&f.onCPU+f.descheduled>0){
                out<<ms(f.onCPU+f.descheduled)<<','<<ms(f.onCPU)<<','<<ms(f.descheduled)<<','<<ms(f.ready);
                if(f.onCPU+f.descheduled==v.end-v.begin)++covered;
            }else out<<",,,";
            out<<',';
            if(hasGPU&&v.begin>=captureStart&&v.end<=captureEnd){
                out<<f.completed<<',';
                if(f.completed)out<<ms(f.maxQueue);
                out<<','<<f.preemptions<<','<<f.timeouts;
                preempt+=f.preemptions;
                complete+=f.completed;
                timeout+=f.timeouts;
            }else out<<",,,";
            out<<'\n';
        }
        out.close();
        require(out.good(),"Cannot finish trace-frames.csv");
        std::cout<<"{\"frames\":"<<frames.size()<<",\"markers\":"<<markers
                 <<",\"firstMarker\":"<<firstMarker<<",\"lastMarker\":"<<lastMarker
                 <<",\"readerLostEvents\":"<<lostEvents<<",\"readerLostBuffers\":"<<lostBuffers
                 <<",\"executeStarts\":"<<executes<<",\"presentStarts\":"<<dxgiCalls
                 <<",\"executePairs\":"<<executePairs<<",\"presentPairs\":"<<presentPairs
                 <<",\"ambiguousApiStarts\":"<<ambiguousCalls
                 <<",\"longestExecuteMs\":"<<(executePairs?std::to_string(ms(longestSubmit)):"null")
                 <<",\"longestPresentMs\":"<<(presentPairs?std::to_string(ms(longestPresent)):"null")
                 <<",\"slowFrames\":"<<slow<<",\"slowMarked\":"<<slowMarked<<",\"cpuCompleteFrames\":"<<covered
                 <<",\"packetsCompleted\":"<<complete<<",\"packetsPreempted\":"<<preempt
                 <<",\"packetsTimedOut\":"<<timeout<<"}\n";
    }
};
// Synthetic payloads exercise filtering and interval math on hosts where
// the kernel logger is unavailable. They are never saved as measurements.
void selfTest(){
    std::ostringstream out;
    SystemSink sink(10,11,out);
    EVENT_RECORD r{};
    auto& h=r.EventHeader;
    std::array<DWORD,8> payload{};
    r.UserData=payload.data();
    r.UserDataLength=sizeof(payload);
    h.ProviderId=threadId;
    h.EventDescriptor.Opcode=36;
    auto send=[&](Tick t){h.TimeStamp.QuadPart=t;sink.consume(r);};
    payload[0]=22;payload[1]=23;send(99);
    payload[0]=11;send(100);
    payload[0]=22;payload[1]=11;payload[3]=5u<<16;send(130);
    h.EventDescriptor.Opcode=50;
    payload[0]=11;send(160);
    h.EventDescriptor.Opcode=36;payload[1]=23;send(220);
    h.ProviderId=dxgk;h.EventDescriptor.Version=1;
    payload={9,0,0,4,0,0};
    h.EventDescriptor.Id=178;h.ProcessId=21;send(224);
    require(sink.packets.empty(),"Unexpected foreign packet");
    h.ProcessId=10;send(230);
    h.EventDescriptor.Id=180;h.ProcessId=4;
    payload[3]=5;send(238);
    payload[3]=4;payload[4]=1;send(255);
    h.ProviderId=threadId;payload={22,11,0,1u<<16};send(300);
    require(out.str()=="100,1,0,0,0\n130,3,0,0,0\n160,2,0,0,0\n220,1,0,0,0\n255,4,230,1,0\n300,2,0,0,0\n",
            "Unexpected filtered events");
    Analysis a;
    a.hasCPU=a.hasGPU=true;
    a.captureStart=100;a.captureEnd=300;
    a.frames.resize(2);
    auto& first=a.frames[0];auto& second=a.frames[1];
    first.data.begin=100;first.data.end=second.data.begin=200;second.data.end=300;
    std::istringstream events("qpc,event,submitted,preempted,timeout\n"+out.str());
    a.readSystem(events);
    require(first.onCPU==30&&first.descheduled==70&&first.ready==40&&second.ready==20&&second.onCPU==80,
            "Unexpected scheduler coverage");
    require(second.completed==1&&second.preemptions==1&&second.maxQueue==25,"Unexpected packet pairing");
    a.pid=10;a.tid=11;a.api=true;
    auto api=[&](DWORD thread,USHORT type,Tick t){
        h.ProviderId=type>=139?d3d12:dxgi;
        h.ProcessId=10;
        h.ThreadId=thread;
        h.EventDescriptor.Id=type;
        h.TimeStamp.QuadPart=t;
        a.mark(r);
    };
    api(11,139,120);api(45,140,135);api(11,140,160);
    api(11,42,190);api(11,43,220);
    require(a.executePairs==1&&a.presentPairs==1&&first.maxSubmit==40&&first.maxPresent==30&&second.maxPresent==-1,
            "API stop crossed threads or assigned to the wrong frame");
    std::cout<<"{\"synthetic\":true,\"passed\":true}\n";
}
}
int wmain(int argc,wchar_t** argv){
    try{
        require(argc>=2,"Missing action");
        std::wstring_view action=argv[1];
        auto arg=[&](int i){return std::stoull(argv[i]);};
        if(action==L"probe")systemTrace(0,0,{},0);
        else if(action==L"selftest")selfTest();
        else if(action==L"capture"&&argc==6){
            systemTrace(static_cast<DWORD>(arg(3)),static_cast<DWORD>(arg(4)),argv[2],static_cast<DWORD>(arg(5)));
        }else if(action==L"analyze"&&argc==10){
            fs::path dir=argv[2];
            Analysis analysis;
            analysis.readFrames(dir);
            analysis.pid=static_cast<DWORD>(arg(3));
            analysis.api=arg(4)!=0;
            if(analysis.pid)analysis.readPrivate(dir);
            analysis.hasCPU=arg(5)!=0;
            analysis.hasGPU=arg(6)!=0;
            if(analysis.hasCPU||analysis.hasGPU){
                require(arg(7)==analysis.tid,"System capture belongs to another thread");
                analysis.captureStart=static_cast<Tick>(arg(8));
                analysis.captureEnd=static_cast<Tick>(arg(9));
                require(analysis.captureStart<analysis.frames.back().data.end&&
                        analysis.captureEnd>analysis.frames.front().data.begin,"System capture does not overlap frames");
                std::ifstream events(dir/"system.csv");
                analysis.readSystem(events);
            }
            require(analysis.pid||analysis.hasCPU||analysis.hasGPU,"No usable ETW measurements");
            analysis.report(dir);
        }else throw std::runtime_error("Invalid action or parameters");
    }catch(const std::exception& e){
        std::cerr<<"Fuya ETW: "<<e.what()<<'\n';
        return 1;
    }
}
