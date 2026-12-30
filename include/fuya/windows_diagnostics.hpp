#pragma once
// Process-level diagnostics for the two Win32 hosts. Do not include from
// engine libraries. No project data, paths or command line enter the text file.
#include <windows.h>
#include <dbghelp.h>
#include <algorithm>
#include <bit>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <iterator>

namespace fuya::diagnostics {
enum class Host { Editor, Player };
namespace fs=std::filesystem;
inline constexpr DWORD terminateCode=0xE0465954u; // synthetic C++ terminate event
#ifdef FUYA_VERSION
inline constexpr char version[]=FUYA_VERSION;
#else
inline constexpr char version[]="unversioned";
#endif

namespace detail {
// POD storage deliberately survives destruction of the C++ runtime. All
// paths, module identities and optional dump facilities are prepared at boot.
struct Module { HMODULE image; const char* label; };
struct Recorder {
    LONG armed{},writing{};
    LPTOP_LEVEL_EXCEPTION_FILTER previous{};
    std::terminate_handler previousTerminate{};
    Host host{};
    wchar_t reportPath[32768]{},dumpPath[32768]{};
    Module modules[10]{};
    DWORD stamp{},imageBytes{};
    bool optedIn{};
    decltype(&MiniDumpWriteDump) dump{};
    HANDLE wake{},writer{};
    EXCEPTION_RECORD savedError{};
    CONTEXT savedContext{};
    EXCEPTION_POINTERS savedFault{};
    MINIDUMP_EXCEPTION_INFORMATION fault{};
};
inline Recorder state{};

struct Line {
    char bytes[768];
    DWORD length{};
    void put(char c) noexcept {if(length<sizeof(bytes))bytes[length++]=c;}
    void text(const char* s) noexcept {while(*s)put(*s++);}
    void hex(DWORD v) noexcept {
        text("0x");
        for(int k=28;k>=0;k-=4)put("0123456789ABCDEF"[(v>>k)&15]);
    }
    void number(unsigned n,unsigned width) noexcept {
        if(width>1)number(n/10,width-1);
        put(char('0'+(n%10)));
    }
    void utc() noexcept {
        SYSTEMTIME t{};GetSystemTime(&t);
        number(t.wYear,4);put('-');number(t.wMonth,2);put('-');number(t.wDay,2);
        put('T');number(t.wHour,2);put(':');number(t.wMinute,2);put(':');
        number(t.wSecond,2);put('.');number(t.wMilliseconds,3);put('Z');
    }
    bool write(HANDLE file) const noexcept {
        DWORD n{};
        return WriteFile(file,bytes,length,&n,nullptr)&&n==length&&FlushFileBuffers(file);
    }
};

inline HANDLE createUnique(const wchar_t* path) noexcept {
    return CreateFileW(path,GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
}

// Only enabled at process start with FUYA_MINIDUMP=1. A thread with an
// independent stack calls DbgHelp. The exception filter never waits forever
// for a thread blocked in the loader or in another DbgHelp client.
inline DWORD WINAPI dumpThread(void*) noexcept {
    if(WaitForSingleObject(state.wake,INFINITE)!=WAIT_OBJECT_0)return 1;
    auto file=createUnique(state.dumpPath);
    if(file==INVALID_HANDLE_VALUE)return 2;
    constexpr auto flags=MINIDUMP_TYPE(MiniDumpNormal|MiniDumpFilterModulePaths|MiniDumpFilterMemory);
    const bool ok=state.dump(GetCurrentProcess(),GetCurrentProcessId(),file,flags,&state.fault,nullptr,nullptr)
                  &&FlushFileBuffers(file);
    CloseHandle(file);
    return ok?0:3;
}
inline void prepareDump() noexcept {
    wchar_t value[2]{};
    if(GetEnvironmentVariableW(L"FUYA_MINIDUMP",value,2)!=1||value[0]!=L'1')return;
    state.optedIn=true;
    auto lib=LoadLibraryExW(L"dbghelp.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib)return;
    state.dump=std::bit_cast<decltype(state.dump)>(GetProcAddress(lib,"MiniDumpWriteDump"));
    if(state.dump){
        state.wake=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(state.wake)state.writer=CreateThread(nullptr,0,dumpThread,nullptr,0,nullptr);
    }
    if(!state.writer){
        if(state.wake)CloseHandle(state.wake);
        FreeLibrary(lib);
    }
}
inline const char* writeDump(EXCEPTION_POINTERS* fault) noexcept {
    if(!state.optedIn)return "off";
    if(!state.writer)return "unavailable";
    if(!fault->ContextRecord)return "failed";
    // The previous exception filter can resume/unwind even after our wait
    // times out. Never hand the dump worker pointers into that thread's stack.
    state.savedError=*fault->ExceptionRecord;
    state.savedError.ExceptionRecord=nullptr;
    state.savedContext=*fault->ContextRecord;
    // Extended register data can live beyond the fixed CONTEXT storage.
    state.savedContext.ContextFlags&=~DWORD(CONTEXT_XSTATE&~CONTEXT_AMD64);
    state.savedFault={&state.savedError,&state.savedContext};
    state.fault={GetCurrentThreadId(),&state.savedFault,FALSE};
    if(!SetEvent(state.wake))return "failed";
    if(WaitForSingleObject(state.writer,8000)!=WAIT_OBJECT_0)return "timeout";
    DWORD code{};
    return GetExitCodeThread(state.writer,&code)&&code==0?"ready":"failed";
}

// Avoid heap allocation, logging locks and loader queries in the faulting
// thread. Store the exception summary before attempting the optional dump.
inline void record(EXCEPTION_POINTERS* fault) noexcept {
    if(!fault||!fault->ExceptionRecord||InterlockedCompareExchange(&state.writing,1,0))return;
    auto file=createUnique(state.reportPath);
    if(file==INVALID_HANDLE_VALUE)return;
    Line out;
    out.text("format=FYCR1\nhost=");out.text(state.host==Host::Editor?"editor":"player");
    out.text("\nengine=");out.text(version);
    out.text("\nhost_stamp=");out.hex(state.stamp);
    out.text("\nhost_bytes=");out.hex(state.imageBytes);
    out.text("\nutc=");out.utc();
    out.text("\nthread=");out.hex(GetCurrentThreadId());
    out.text("\nexception=");out.hex(fault->ExceptionRecord->ExceptionCode);
    MEMORY_BASIC_INFORMATION info{};
    const auto pc=fault->ExceptionRecord->ExceptionAddress;
    if(VirtualQuery(pc,&info,sizeof(info))&&info.Type==MEM_IMAGE){
        const char* label="other-image";
        for(auto& module:state.modules)if(module.image==info.AllocationBase){label=module.label;break;}
        out.text("\nmodule=");out.text(label);
        out.text("\nrva=");out.hex(DWORD(reinterpret_cast<uintptr_t>(pc)-reinterpret_cast<uintptr_t>(info.AllocationBase)));
    }else out.text("\nmodule=unknown\nrva=unknown");
    out.put('\n');
    if(out.write(file)){
        out.length=0;
        out.text("dump=");out.text(writeDump(fault));out.put('\n');
        out.write(file);
    }
    CloseHandle(file);
}
inline LONG WINAPI filter(EXCEPTION_POINTERS* fault) noexcept {
    record(fault);
    return state.previous?state.previous(fault):EXCEPTION_CONTINUE_SEARCH;
}
[[noreturn]] inline void terminating() noexcept {
    CONTEXT registers{};
    RtlCaptureContext(&registers);
    EXCEPTION_RECORD error{};
    error.ExceptionCode=terminateCode;
    error.ExceptionFlags=EXCEPTION_NONCONTINUABLE;
    error.ExceptionAddress=reinterpret_cast<void*>(registers.Rip);
    EXCEPTION_POINTERS fault{&error,&registers};
    record(&fault);
    if(state.previousTerminate)state.previousTerminate();
    TerminateProcess(GetCurrentProcess(),terminateCode);
    ExitProcess(terminateCode);
}
} // namespace detail

inline fs::path directory(){
    std::wstring exe(32768,L'\0');
    auto n=GetModuleFileNameW(nullptr,exe.data(),DWORD(exe.size()));
    if(!n||n>=exe.size())return {};
    exe.resize(n);
    return fs::path(exe).parent_path()/L".codex"/L"crashes";
}
inline bool install(Host host,const fs::path& root) noexcept {
    using namespace detail;
    if(InterlockedCompareExchange(&state.armed,1,0))return false;
    try{
        if(root.empty()||!root.is_absolute())return false;
        fs::create_directories(root);
        auto attrs=GetFileAttributesW(root.c_str());
        if(attrs==INVALID_FILE_ATTRIBUTES||!(attrs&FILE_ATTRIBUTE_DIRECTORY)||(attrs&FILE_ATTRIBUTE_REPARSE_POINT))return false;
        FILETIME now{};GetSystemTimeAsFileTime(&now);
        auto serial=(std::uint64_t(now.dwHighDateTime)<<32)|now.dwLowDateTime;
        std::wstring stem=host==Host::Editor?L"fuya-editor-":L"fuya-player-";
        stem+=std::to_wstring(serial)+L"-"+std::to_wstring(GetCurrentProcessId());
        const auto summary=root/(stem+L".txt"),dump=root/(stem+L".dmp");
        if(summary.native().size()>=std::size(state.reportPath)||dump.native().size()>=std::size(state.dumpPath))return false;
        std::copy(summary.native().begin(),summary.native().end(),state.reportPath);
        std::copy(dump.native().begin(),dump.native().end(),state.dumpPath);
        state.host=host;
        constexpr const char* dlls[]={"host","ntdll.dll","kernelbase.dll","kernel32.dll","ucrtbase.dll",
                                    "user32.dll","d3d11.dll","dxgi.dll","d3d12.dll","win32u.dll"};
        for(size_t i=0;i<std::size(dlls);++i)
            state.modules[i]={GetModuleHandleA(i?dlls[i]:nullptr),dlls[i]};
        if(auto exe=reinterpret_cast<const BYTE*>(state.modules[0].image)){
            auto dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(exe);
            auto nt=reinterpret_cast<const IMAGE_NT_HEADERS*>(exe+dos->e_lfanew);
            state.stamp=nt->FileHeader.TimeDateStamp;
            state.imageBytes=nt->OptionalHeader.SizeOfImage;
        }
        ULONG reserved=64*1024;
        SetThreadStackGuarantee(&reserved);
        prepareDump();
        state.previous=SetUnhandledExceptionFilter(filter);
        state.previousTerminate=std::set_terminate(terminating);
        return true;
    }catch(...){return false;}
}
inline bool install(Host host) noexcept {
    try{return install(host,directory());}catch(...){return false;}
}

// Limit discovery to small regular reports with a recognizable header. Never
// execute a file or open a dump automatically, even in an untrusted folder.
struct Summary {
    fs::path file;
    std::string text;
};
inline Summary latest(const fs::path& root) noexcept {
    try{
        Summary result;
        auto stamp=fs::file_time_type::min();
        if(root.empty()||(GetFileAttributesW(root.c_str())&FILE_ATTRIBUTE_REPARSE_POINT))return {};
        for(const auto& entry:fs::directory_iterator(root)){
            std::error_code ec;
            const auto& path=entry.path();
            if(path.extension()!=L".txt"||!path.filename().native().starts_with(L"fuya-"))continue;
            if(GetFileAttributesW(path.c_str())&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
            auto time=entry.last_write_time(ec);
            if(ec||time<=stamp||entry.file_size(ec)>768||ec)continue;
            std::ifstream input(path,std::ios::binary);
            char buf[769];input.read(buf,sizeof(buf));
            if(!input.eof())continue;
            std::string text(buf,size_t(input.gcount()));
            if(!text.starts_with("format=FYCR1\nhost=")||text.find("\nexception=0x")==text.npos||
               text.find("\nrva=")==text.npos||text.back()!='\n')continue;
            if(!std::all_of(text.begin(),text.end(),[](char c){return c=='\n'||(c>=32&&c<127);}))continue;
            result={path,std::move(text)};stamp=time;
        }
        return result;
    }catch(...){return {};}
}
} // namespace fuya::diagnostics
