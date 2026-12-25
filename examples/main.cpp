#include "lab.hpp"
#include "orbit/orbit.hpp"
#include "sweep/sweep.hpp"
#include <windows.h>
#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int count=0;
    auto args=CommandLineToArgvW(GetCommandLineW(),&count);
    bool second=false, smoke=false;
    for(int i=1;args && i<count;++i) {
        if (std::wstring_view(args[i])==L"--sweep") second=true;
        if (std::wstring_view(args[i])==L"--smoke") smoke=true;
    }
    LocalFree(args);
    orbit::OrbitScene orbit;
    sweep::SweepScene sweep;
    lab::Laboratory lab(orbit,sweep,second);
    const fuya::SmokeCheck test=second
        ? fuya::SmokeCheck{{648,331},31,L".codex/qa/sweep.png"}
        : fuya::SmokeCheck{::orbit::targets[0],109,L".codex/qa/demo.png"};
    const int result=fuya::run(lab,{L"Fuya Engine  /  物理实验室",1440,900},smoke ? &test : nullptr);
    if (result || !smoke) return result;
    if (second) return !sweep.sampledHit() && sweep.sweptHit() && sweep.target()==648 ? 0 : 2;
    return orbit.shots()==1 && orbit.hits()==1 ? 0 : 3;
}
