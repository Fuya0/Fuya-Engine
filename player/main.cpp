#include "fuya/stage.hpp"

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace fuya;
using namespace fuya::studio;

std::wstring wide(std::string_view source) {
    if (source.empty()) return {};
    const int size = static_cast<int>(source.size());
    const int count = MultiByteToWideChar(CP_UTF8, 0, source.data(), size, nullptr, 0);
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, source.data(), size, result.data(), count);
    return result;
}

bool smokeRequested() {
    int count{};
    auto** args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) return false;
    bool smoke = false;
    for (int i = 1; i < count; ++i) smoke |= std::wstring_view(args[i]) == L"--smoke";
    LocalFree(args);
    return smoke;
}

struct Window {
    HWND handle{};
    WINDOWPLACEMENT previous{sizeof(WINDOWPLACEMENT)};
    bool quit{}, paused{}, restart{}, fullscreen{}, minimized{};
    Viewport view;
    Vec2 mouse{};
    std::array<bool, 256> held{}, pressed{};

    ~Window() {
        if (handle) DestroyWindow(handle);
    }

    void clearInput() {
        held.fill(false);
        pressed.fill(false);
    }

    // Keep press edges until a simulation tick has seen them, even when press and
    // release both happened between two presentations.
    Pad sample() {
        auto down = [&](unsigned key) { return held[key] || pressed[key]; };
        const Vec2 world = view.toWorld(mouse);
        Pad state{down('A') || down(VK_LEFT), down('D') || down(VK_RIGHT),
                  down('W') || down(VK_UP), down('S') || down(VK_DOWN),
                  down(VK_SPACE), down(VK_LBUTTON) && view.contains(world), world.x, world.y};
        pressed.fill(false);
        return state;
    }

    void toggleFullscreen() {
        if (!fullscreen) {
            MONITORINFO monitor{sizeof(MONITORINFO)};
            if (!GetWindowPlacement(handle, &previous) ||
                !GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitor)) return;
            const auto& r = monitor.rcMonitor;
            SetWindowLongPtrW(handle, GWL_STYLE, WS_POPUP | WS_VISIBLE);
            SetWindowPos(handle, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        } else {
            SetWindowLongPtrW(handle, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
            SetWindowPlacement(handle, &previous);
            SetWindowPos(handle, nullptr, 0, 0, 0, 0,
                         SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        }
        fullscreen = !fullscreen;
    }

    static LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM key, LPARAM data) {
        auto* window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            window = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(data)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(window));
            window->handle = hwnd;
        }
        if (!window) return DefWindowProcW(hwnd, msg, key, data);
        auto& self = *window;
        switch (msg) {
        case WM_CLOSE: self.quit = true; return 0;
        case WM_DESTROY: self.handle = nullptr; self.quit = true; return 0;
        case WM_ERASEBKGND: return 1;
        case WM_SIZE: self.minimized = key == SIZE_MINIMIZED; return 0;
        case WM_DPICHANGED: {
            const auto& r = *reinterpret_cast<RECT*>(data);
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_KILLFOCUS: self.clearInput(); return 0;
        case WM_KEYDOWN:
            if (data & (1LL << 30)) return 0;
            if (key == VK_ESCAPE) self.quit = true;
            else if (key == VK_F11) self.toggleFullscreen();
            else if (key == 'P') { self.paused = !self.paused; self.clearInput(); }
            else if (key == 'R') self.restart = true;
            else if (key < self.held.size()) self.held[key] = self.pressed[key] = true;
            return 0;
        case WM_KEYUP:
            if (key < self.held.size()) self.held[key] = false;
            return 0;
        case WM_MOUSEMOVE:
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            self.mouse = {float(GET_X_LPARAM(data)), float(GET_Y_LPARAM(data))};
            if (msg == WM_LBUTTONDOWN && self.view.contains(self.view.toWorld(self.mouse))) {
                self.held[VK_LBUTTON] = self.pressed[VK_LBUTTON] = true;
                SetCapture(hwnd);
            } else if (msg == WM_LBUTTONUP) {
                self.held[VK_LBUTTON] = false;
                if (GetCapture() == hwnd) ReleaseCapture();
            }
            return 0;
        case WM_CAPTURECHANGED: self.held[VK_LBUTTON] = false; return 0;
        }
        return DefWindowProcW(hwnd, msg, key, data);
    }

    void create(HINSTANCE instance, const Project& project, bool smoke) {
        WNDCLASSW cls{};
        cls.hInstance = instance;
        cls.lpfnWndProc = procedure;
        cls.lpszClassName = L"FuyaNativePlayer";
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        if (!cls.hIcon) cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
        if (!RegisterClassW(&cls)) throw std::runtime_error("Cannot register game window class");
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int screenW = work.right - work.left, screenH = work.bottom - work.top;
        const float scale = smoke ? 1.f : std::min({1.5f, .8f * screenW / project.width,
                                                      .8f * screenH / project.height});
        RECT size{0, 0, LONG(project.width * scale), LONG(project.height * scale)};
        AdjustWindowRectExForDpi(&size, WS_OVERLAPPEDWINDOW, FALSE, 0, GetDpiForSystem());
        const int width = size.right - size.left, height = size.bottom - size.top;
        if (!CreateWindowExW(0, cls.lpszClassName, wide(project.title).c_str(), WS_OVERLAPPEDWINDOW,
                             work.left + (screenW - width) / 2, work.top + (screenH - height) / 2,
                             width, height, nullptr, nullptr, instance, this)) {
            throw std::runtime_error("Cannot create game window");
        }
    }
};

void pausedCard(Canvas& c, float w, float h) {
    c.rect(0, 0, w, h, {.01f,.03f,.09f,.65f});
    const float size = std::min(w * .05f, h * .07f);
    c.text(L"已暂停", 0, h * .39f, w, size * 1.7f, size, {.93f,.97f,1}, Align::Center, true);
    c.text(L"按 P 继续", 0, h * .54f, w, size, size * .48f, {.41f,.97f,.82f}, Align::Center);
}

int run(HINSTANCE instance, bool smoke) {
    Project project;
    std::string error;
    if (!embeddedProject(project, error) || project.width <= 0 || project.height <= 0) {
        throw std::runtime_error(error.empty() ? "Missing or invalid embedded game project" : error);
    }

    Game game;
    if (!game.start(project, error)) throw std::runtime_error(error);
    Window window;
    window.create(instance, project, smoke);
    RECT client{};
    GetClientRect(window.handle, &client);
    Canvas canvas;
    canvas.open(window.handle, client.right, client.bottom);
    Stage stage;
    stage.load(project);
    const float w = float(project.width), h = float(project.height);
    window.mouse = {client.right * .5f, client.bottom * .5f};
    if (!smoke) ShowWindow(window.handle, SW_SHOWNORMAL);

    using Timer = std::chrono::steady_clock;
    auto last = Timer::now();
    FixedClock clock(120);
    int frame = 0;
    while (!window.quit) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) window.quit = true;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (window.quit) break;
        GetClientRect(window.handle, &client);
        if (window.minimized || client.right <= 0 || client.bottom <= 0) {
            if (smoke) throw std::runtime_error("Empty smoke viewport");
            WaitMessage();
            last = Timer::now();
            continue;
        }
        window.view = Viewport::fit(client.right, client.bottom, w, h);
        canvas.resize(client.right, client.bottom);
        if (window.restart) {
            stage.stop();
            if (!game.start(project, error)) throw std::runtime_error(error);
            window.paused = window.restart = false;
            window.clearInput();
            clock.reset();
            last = Timer::now();
        }
        const auto now = Timer::now();
        const double seconds = smoke ? 1.0 / 60 : std::chrono::duration<double>(now - last).count();
        last = now;
        if (!window.paused) {
            clock.advance(seconds, [&](float dt) {
                if (game.world().phase != Phase::Playing) return;
                game.tick(dt, window.sample());
                if (!game.error().empty()) throw std::runtime_error(game.error());
                if (!smoke) for (const auto& sound : game.world().sounds) stage.play(sound);
            });
        }
        if (!canvas.begin({.013f, .019f, .04f})) {
            if (smoke) throw std::runtime_error("Player failed to begin frame");
            continue;
        }
        const auto& view = window.view;
        canvas.transform(view.scale, view.dx, view.dy);
        canvas.clip(0, 0, w, h);
        stage.draw(canvas, project, &game.world(), game.world().time);
        if (window.paused && game.world().phase == Phase::Playing) pausedCard(canvas, w, h);
        canvas.unclip();
        if (smoke && ++frame == 60) {
            fs::create_directories(".codex/qa");
            canvas.savePng(L".codex/qa/player.png");
        }
        canvas.end(!smoke);
        if (smoke && frame == 60) return 0;
    }
    return smoke ? 3 : 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const bool smoke = smokeRequested();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int result = 1;
    try {
        if (FAILED(com)) throw std::runtime_error("COM initialization failed");
        result = run(instance, smoke);
    } catch (const std::exception& error) {
        const auto message = wide(error.what());
        if (smoke) {
            std::fprintf(stderr, "Fuya player: %s\n", error.what());
            OutputDebugStringW(message.c_str());
        } else {
            MessageBoxW(nullptr, message.c_str(), L"Fuya Engine", MB_OK | MB_ICONERROR);
        }
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
