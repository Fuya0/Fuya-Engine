// QA-only: private user-mode ETW cannot observe kernel scheduling.
// See scripts/trace.cpp for the frame payload reader and optional system trace.
#include <evntrace.h>
#include <evntprov.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

namespace fuya::diagnostics {
class EtwCapture final {
    static constexpr GUID provider{0x1d7897df,0x8e7b,0x4974,{0x86,0xbf,0x06,0x0d,0xb3,0x3a,0xb7,0xef}};
    static constexpr GUID dxgi{0xca11c036,0x0102,0x4a2d,{0xa6,0xad,0xf0,0x3c,0xfe,0xd5,0xd3,0xc9}};
    static constexpr GUID d3d12{0x5d8087dd,0x3a9b,0x4f56,{0x90,0xdf,0x49,0x19,0x6c,0xdc,0x4f,0x11}};
    struct Options {
        EVENT_TRACE_PROPERTIES properties{};
        wchar_t name[96]{};
        wchar_t path[1024]{};
    } options;
    TRACEHANDLE session{};
    REGHANDLE registration{};
    std::filesystem::path status;
    ULONG sessionError{},markerError{ERROR_NOT_READY},dxgiError{ERROR_NOT_READY},d3dError{ERROR_NOT_READY};
    std::uint64_t attempts{},failed{};
    bool requested{},includeApi{};
    ULONG enable(const GUID& id,ULONGLONG mask){
        return EnableTraceEx2(session,&id,EVENT_CONTROL_CODE_ENABLE_PROVIDER,TRACE_LEVEL_INFORMATION,mask,0,1000,nullptr);
    }
public:
    EtwCapture()=default;
    EtwCapture(const EtwCapture&)=delete;
    EtwCapture& operator=(const EtwCapture&)=delete;
    void start(const std::filesystem::path& dir){
        wchar_t setting[2]{};
        if(requested||GetEnvironmentVariableW(L"FUYA_ETW",setting,2)!=1||(setting[0]!=L'1'&&setting[0]!=L'2'))return;
        requested=true;
        status=dir/"etw-status.json";
        const auto file=std::filesystem::absolute(dir/"fuya.etl");
        if(file.native().size()>=1024){sessionError=ERROR_FILENAME_EXCED_RANGE;return;}
        if(std::filesystem::exists(file)){sessionError=ERROR_FILE_EXISTS;return;}
        wcscpy_s(options.path,file.c_str());
        swprintf_s(options.name,L"Fuya.Frame.%lu",GetCurrentProcessId());
        auto& p=options.properties;
        p.Wnode.BufferSize=sizeof(options);
        p.Wnode.Flags=WNODE_FLAG_TRACED_GUID;
        p.Wnode.ClientContext=1; // Preserve raw performance counter timestamps.
        p.Wnode.Guid=provider;
        p.LoggerNameOffset=offsetof(Options,name);
        p.LogFileNameOffset=offsetof(Options,path);
        p.LogFileMode=EVENT_TRACE_PRIVATE_LOGGER_MODE|EVENT_TRACE_PRIVATE_IN_PROC|EVENT_TRACE_FILE_MODE_CIRCULAR;
        p.BufferSize=64;
        p.MinimumBuffers=8;
        p.MaximumBuffers=32;
        p.MaximumFileSize=128; // MiB, capture the tail of long tests.
        sessionError=EventRegister(&provider,nullptr,nullptr,&registration);
        if(sessionError)return;
        TRACEHANDLE own{};
        sessionError=StartTraceW(&own,options.name,&p);
        if(sessionError)return;
        session=own;
        markerError=EnableTraceEx2(session,&provider,EVENT_CONTROL_CODE_ENABLE_PROVIDER,TRACE_LEVEL_INFORMATION,1,0,1000,nullptr);
        // Private loggers reject event-ID filters on some SDKs. Level 2
        // opts into this process's DXGI Events / D3D12 Devices keywords.
        if((includeApi=setting[0]==L'2')){
            dxgiError=enable(dxgi,2);
            d3dError=enable(d3d12,2);
        }
    }
    void frame(std::uint64_t index,std::int64_t begin,std::int64_t update,std::int64_t draw,
               std::int64_t record,std::int64_t present,std::int64_t end,std::uint64_t source,
               double waitMs,std::uint64_t cycles) noexcept {
        if(!session||markerError)return;
        // Version 1 is ten consecutive 64-bit values, QPC timestamps are absolute.
        struct Frame {
            std::uint64_t index;
            std::int64_t begin,update,draw,record,present,end;
            std::uint64_t source;
            double waitMs;
            std::uint64_t cycles;
        } payload{index,begin,update,draw,record,present,end,source,waitMs,cycles};
        static_assert(sizeof(Frame)==80);
        EVENT_DATA_DESCRIPTOR data{};
        EventDataDescCreate(&data,&payload,sizeof(payload));
        constexpr EVENT_DESCRIPTOR event{41,1,0,TRACE_LEVEL_INFORMATION,0,0,1};
        ++attempts;
        if(EventWrite(registration,&event,1,&data)!=ERROR_SUCCESS)++failed;
    }
    ~EtwCapture() noexcept {
        if(!requested)return;
        auto& p=options.properties;
        ULONG stopError=session?ControlTraceW(session,nullptr,&p,EVENT_TRACE_CONTROL_STOP):ERROR_NOT_READY;
        if(registration)EventUnregister(registration);
        try{
            std::ofstream out(status,std::ios::trunc);
            out<<"{\"scope\":\"private-process\",\"pid\":"<<GetCurrentProcessId()
               <<",\"apiRequested\":"<<(includeApi?"true":"false")<<",\"sessionError\":"<<sessionError<<",\"frameError\":"<<markerError
               <<",\"dxgiError\":"<<dxgiError<<",\"d3d12Error\":"<<d3dError
               <<",\"stopError\":"<<stopError<<",\"attempts\":"<<attempts
               <<",\"writeErrors\":"<<failed<<",\"eventsLost\":"<<p.EventsLost
               <<",\"buffersLost\":"<<p.LogBuffersLost<<",\"buffersWritten\":"<<p.BuffersWritten
               <<",\"bufferKiB\":"<<p.BufferSize<<",\"maxMiB\":"<<p.MaximumFileSize<<"}\n";
        }catch(...){/* Diagnostics must never throw during teardown. */}
    }
};
}
