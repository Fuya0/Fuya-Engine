#include "scene.hpp"
#include <windows.h>
#include <shellapi.h>
#include <cstdio>

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int) {
    int argc{};
    auto args=CommandLineToArgvW(GetCommandLineW(),&argc);
    temple::Opening mode;
    for (int i=1;args && i<argc;++i) {
        std::wstring_view arg(args[i]);
        if (arg==L"--smoke") mode.smoke=true;
        if (arg==L"--editor") mode.editor=true;
        if (arg==L"--river") mode.index=1;
        if (arg==L"--sun") mode.index=2;
    }
    LocalFree(args);
    std::wstring path(32768,L'\0');
    const auto count=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!count || count>=path.size()) return 4;
    path.resize(count);
    const auto home=std::filesystem::path(path).parent_path();
    mode.assets=home/L"assets"/L"temple";
    mode.data=home/L".codex"/L"player";
    if (!std::filesystem::exists(mode.assets/L"stones.png")) {
        if (!mode.smoke) MessageBoxW(nullptr,L"请完整解压游戏，并保留程序旁的 assets 文件夹。",
                                    L"神庙祖玛 · 缺少资源",MB_ICONERROR);
        return 4;
    }
    temple::Temple game(mode);
    const bool testShot=!mode.editor && mode.index==0;
    const std::wstring file=mode.editor ? L"editor" : (mode.index==1 ? L"river" :
                           (mode.index==2 ? L"sun":L"temple"));
    fuya::SmokeCheck check{{881,203},testShot ? 97 : -1,L".codex/qa/"+file+L".png"};
    int result=fuya::run(game,{L"神庙祖玛  ·  Fuya Engine 0.2",1320,820},mode.smoke?&check:nullptr);
    if (result || !mode.smoke) return result;
    return game.verified()?0:5;
}
