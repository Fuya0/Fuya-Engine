#include "fuya/runtime.hpp"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <memory>
#include <stdexcept>
#include <utility>

namespace fuya {
namespace {

constexpr double tickHz = 120;
constexpr int maxSteps = 12;

void checkSDL(bool success, const char* operation) {
    if (!success) throw std::runtime_error(std::string(operation) + ": " + SDL_GetError());
}

std::string utf8(const std::wstring& value) {
    const int count = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (!count) throw std::runtime_error("Failed to convert the window title to UTF-8");
    std::string result(count, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, result.data(), count, nullptr, nullptr);
    return result;
}

using WindowPtr = std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)>;

WindowPtr createWindow(const Window& settings, bool smoke) {
    int w = settings.width, h = settings.height;
    if (w <= 0 || h <= 0) throw std::invalid_argument("Invalid logical resolution");
    SDL_Rect desktop{};
    if (!smoke && SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &desktop)) {
        // Leave space for the title bar, frame and resize handles.
        const double scale = std::min({1.0, 0.95 * desktop.w / w, 0.89 * desktop.h / h});
        w = std::max(1, static_cast<int>(std::round(w * scale)));
        h = std::max(1, static_cast<int>(std::round(h * scale)));
    }

    WindowPtr window(SDL_CreateWindow(utf8(settings.title).c_str(), w, h, SDL_WINDOW_HIDDEN |
                         SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY), SDL_DestroyWindow);
    checkSDL(window != nullptr, "SDL_CreateWindow");
    if (!smoke) {
        checkSDL(SDL_SetWindowPosition(window.get(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED),
                 "SDL_SetWindowPosition");
        checkSDL(SDL_ShowWindow(window.get()), "SDL_ShowWindow");
    }
    return window;
}

// SDL mouse positions are in window units. Direct2D's swap chain uses physical pixels.
struct Mapping {
    Viewport view;
    int w{}, h{};
    float densityX{1}, densityY{1};

    void refresh(SDL_Window* window, const Window& settings) {
        int unitsX{}, unitsY{};
        checkSDL(SDL_GetWindowSize(window, &unitsX, &unitsY), "SDL_GetWindowSize");
        checkSDL(SDL_GetWindowSizeInPixels(window, &w, &h), "SDL_GetWindowSizeInPixels");
        densityX = static_cast<float>(w) / static_cast<float>(std::max(unitsX, 1));
        densityY = static_cast<float>(h) / static_cast<float>(std::max(unitsY, 1));
        view = Viewport::fit(w, h, static_cast<float>(settings.width), static_cast<float>(settings.height));
    }

    Vec2 logical(float x, float y) const { return view.toWorld({x * densityX, y * densityY}); }
};

struct FrameStats {
    double seconds{};
    int frames{};

    void record(Display& display, double elapsed) {
        if (elapsed <= 0) return;
        auto& history = display.history;
        std::move(history.begin() + 1, history.end(), history.begin());
        history.back() = static_cast<float>(elapsed * 1000);
        seconds += elapsed;
        ++frames;
        if (seconds >= 0.35) {
            display.frameMs = static_cast<float>(1000 * seconds / frames);
            display.fps = static_cast<int>(std::round(frames / seconds));
            frames = 0;
            seconds = 0;
        }
    }
};

struct Host {
    Scene& scene;
    Controls controls{};
    Display display{};
    Input input{};
    FixedClock clock{tickHz, maxSteps};
    Mapping mapping{};
    bool uiCaptured{}, metrics{};
    std::array<unsigned, 4> directions{};
    bool freshFrame{true};

    void releaseInput() {
        if (uiCaptured) scene.ui(Pointer::Up, display.pointer, controls);
        uiCaptured = false;
        directions.fill(0);
        input.clear();
        display.pointer = {-1000, -1000};
    }

    void pointer(Pointer kind, Vec2 pos) {
        display.pointer = pos;
        if (kind == Pointer::Down) {
            if (!mapping.view.contains(pos)) return;
            uiCaptured = scene.ui(kind, pos, controls);
            if (!uiCaptured && !controls.paused) input.push(Key::Primary, true, pos);
        } else if (uiCaptured) {
            scene.ui(kind, pos, controls);
            if (kind == Pointer::Up) uiCaptured = false;
        } else if (kind == Pointer::Up) {
            input.push(Key::Primary, false, pos);
        }
    }

    void key(SDL_Keycode code, bool down) {
        if (code==SDLK_F3) { if (down) metrics=!metrics; return; }
        // Scenes may override host defaults without depending on SDL key codes.
        std::optional<Button> shortcutKey;
        switch (code) {
        case SDLK_ESCAPE: if (!display.fullscreen) shortcutKey=Button::Escape; break;
        case SDLK_SPACE: shortcutKey=Button::Space; break;
        case SDLK_RETURN: case SDLK_KP_ENTER: shortcutKey=Button::Enter; break;
        case SDLK_P: shortcutKey=Button::P; break;
        case SDLK_F: shortcutKey=Button::F; break;
        case SDLK_R: shortcutKey=Button::R; break;
        case SDLK_E: shortcutKey=Button::E; break;
        case SDLK_Z: shortcutKey=Button::Z; break;
        case SDLK_Y: shortcutKey=Button::Y; break;
        case SDLK_S: shortcutKey=Button::S; break;
        case SDLK_TAB: shortcutKey=Button::Tab; break;
        case SDLK_LSHIFT: case SDLK_RSHIFT: shortcutKey=Button::Shift; break;
        }
        if (shortcutKey && scene.shortcut(*shortcutKey,down,controls)) return;
        // Physical aliases share a logical button. Releasing A while holding Left
        // must not stop the player.
        auto axis = [&](Key button, unsigned bit) {
            auto& held = directions[static_cast<std::size_t>(button)];
            if (down) held |= bit;
            else held &= ~bit;
            input.push(button, held != 0);
        };
        switch (code) {
        case SDLK_LEFT:  return axis(Key::Left, 1);
        case SDLK_A:     return axis(Key::Left, 2);
        case SDLK_RIGHT: return axis(Key::Right, 1);
        case SDLK_D:     return axis(Key::Right, 2);
        case SDLK_UP:    return axis(Key::Up, 1);
        case SDLK_W:     return axis(Key::Up, 2);
        case SDLK_DOWN:  return axis(Key::Down, 1);
        case SDLK_S:     return axis(Key::Down, 2);
        }
        if (!down) return;
        switch (code) {
        case SDLK_SPACE: case SDLK_P: controls.togglePause(); break;
        case SDLK_PERIOD: case SDLK_KP_PERIOD: controls.singleStep = controls.paused; break;
        case SDLK_R: controls.restart = true; break;
        case SDLK_F11: controls.toggleFullscreen = true; break;
        case SDLK_ESCAPE: controls.toggleFullscreen = display.fullscreen; break;
        }
    }

    void event(const SDL_Event& e) {
        switch (e.type) {
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP:
            if (!e.key.repeat) key(e.key.key, e.key.down);
            break;
        case SDL_EVENT_MOUSE_MOTION:
            pointer(Pointer::Drag, mapping.logical(e.motion.x, e.motion.y));
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const Vec2 point = mapping.logical(e.button.x, e.button.y);
            if (e.button.button == SDL_BUTTON_LEFT)
                pointer(e.button.down ? Pointer::Down : Pointer::Up, point);
            if (e.button.button == SDL_BUTTON_RIGHT && (!e.button.down ||
                (mapping.view.contains(point) && !controls.paused)))
                input.push(Key::Secondary, e.button.down, point);
            break;
        }
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            if (!uiCaptured) display.pointer = {-1000, -1000};
            break;
        }
    }

    int simulate(double elapsed) {
        if (std::exchange(controls.restart, false)) {
            releaseInput();
            clock.reset();
            scene.reset();
            controls.hitch = controls.singleStep = false;
            freshFrame = true;
            return 0;
        }
        if (controls.paused) {
            // Freeze the last interpolation fraction. A manual step exposes the
            // newest simulation state until another tick runs after resuming.
            if (!std::exchange(controls.singleStep, false)) return 0;
            freshFrame = true;
            scene.update(static_cast<float>(1 / tickHz), input);
            return 1;
        }

        controls.singleStep = false;
        const double hitch = std::exchange(controls.hitch, false) ? 0.5 : 0;
        const int count = clock.advance(elapsed * controls.speed + hitch, [&](float dt) {
            scene.update(dt, input);
        });
        if (count) freshFrame = false;
        return count;
    }

    void draw(Canvas& canvas, bool smoke, const wchar_t* capture) {
        canvas.resize(mapping.w, mapping.h);
        if (!canvas.begin({0.014f, 0.018f, 0.036f})) {
            if (smoke) throw std::runtime_error("No drawable surface in smoke mode");
            return;
        }
        display.software = canvas.software();
        display.lostSeconds = clock.dropped();
        const auto& v = mapping.view;
        display.view=v;
        canvas.transform(v.scale, v.dx, v.dy);
        canvas.clip(0, 0, v.width, v.height);
        const float alpha = controls.interpolate && !freshFrame ? clock.alpha() : 1.f;
        scene.draw(canvas, alpha, controls, display);
        if (metrics) {
            constexpr Color fg{.92f,.97f,1.f},ac{.40f,.97f,.82f};
            canvas.rect(12,12,265,110,{.025f,.07f,.09f,.95f},8);
            canvas.outline(12,12,265,110,{.24f,.56f,.52f},1,8);
            canvas.text(std::format(L"{} FPS     {:.2f} ms",display.fps,display.frameMs),
                        26,16,183,32,16,ac,Align::Left,true);
            canvas.text(L"F3",220,16,40,32,15,fg,Align::Right);
            canvas.text(std::format(L"{} × {}    D3D11 / {}",mapping.w,mapping.h,display.software?L"WARP":L"GPU"),
                        26,44,246,26,14,fg);
            for(size_t i=1;i<display.history.size();++i) {
                const float x=26.f+2.38f*float(i);
                canvas.line(x-2.38f,106-std::min(32.f,display.history[i-1]*.9f),
                            x,106-std::min(32.f,display.history[i]*.9f),ac,1.3f);
            }
        }
        canvas.unclip();
        if (capture) canvas.savePng(capture);
        canvas.end(!smoke && controls.frameLimit == 0);
    }
};

// Drive the same input, clock, resize, drawing and capture paths without a visible window.
// Simulation is repeatable, but the performance graph still uses measured wall time.
void smokeAction(Host& host, SDL_Window* window, const Window& config, const SmokeCheck& test, int frame) {
    switch (frame) {
    case 4:  host.controls.togglePause(); break;
    case 6:  host.key(SDLK_PERIOD, true); break;
    case 8:  host.controls.togglePause(); break;
    case 10: case 112:
        checkSDL(SDL_SetWindowSize(window, frame == 10 ? 1024 : config.width, frame == 10 ? 768 : config.height),
                 "SDL_SetWindowSize");
        checkSDL(SDL_SyncWindow(window), "SDL_SyncWindow");
        break;
    case 16: host.controls.hitch = true; break;
    }
    if (frame == test.clickFrame) {
        // Feed a complete click through the same window-to-pixel-to-world path
        // as a physical mouse, including both edges before the first update.
        const auto& map = host.mapping;
        const Vec2 target = test.click;
        const Vec2 pixels = map.view.toPixel(target);
        SDL_Event click{};
        click.button.button = SDL_BUTTON_LEFT;
        click.button.x = pixels.x / map.densityX;
        click.button.y = pixels.y / map.densityY;
        click.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        click.button.down = true;
        host.event(click);
        if (!host.input.held(Key::Primary) || length(host.display.pointer - target) > 0.01f)
            throw std::runtime_error("Smoke test failed: click mapping");
        click.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
        click.button.down = false;
        host.event(click);
        if (host.input.held(Key::Primary)) throw std::runtime_error("Smoke test failed: button release");
    }
}

void play(Scene& scene, const Window& config, const SmokeCheck* test) {
    const bool smoke = test != nullptr;
    auto window = createWindow(config, smoke);
    auto* native = window.get();
    auto* hwnd = SDL_GetPointerProperty(SDL_GetWindowProperties(native), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    checkSDL(hwnd != nullptr, "SDL HWND");
    Host host{scene};
    auto& controls = host.controls;
    auto& display = host.display;
    host.mapping.refresh(native, config);
    Canvas canvas;
    canvas.open(hwnd, host.mapping.w, host.mapping.h);
    scene.reset();

    FrameStats stats;
    Uint64 previous{};
    bool sleeping = false;
    int qaFrame = 0;
    for (;;) {
        const Uint64 start = SDL_GetTicksNS();
        const bool wasPaused = controls.paused;
        bool discontinuity = sleeping;
        SDL_Event e{};
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
                if (smoke) throw std::runtime_error("Unexpected window close during smoke test");
                return;
            }
            if (smoke) continue;
            switch (e.type) {
            case SDL_EVENT_WINDOW_HIDDEN:
            case SDL_EVENT_WINDOW_MINIMIZED:
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                host.releaseInput();
                discontinuity = true;
                break;
            case SDL_EVENT_WINDOW_FOCUS_GAINED:
            case SDL_EVENT_WINDOW_RESTORED:
            case SDL_EVENT_WINDOW_SHOWN:
                discontinuity = true;
                break;
            case SDL_EVENT_WINDOW_RESIZED:
            case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
                host.mapping.refresh(native, config);
                break;
            default: host.event(e); break;
            }
        }

        if (smoke) smokeAction(host, native, config, *test, qaFrame);
        if (std::exchange(controls.toggleFullscreen, false)) {
            checkSDL(SDL_SetWindowFullscreen(native, !display.fullscreen), "SDL_SetWindowFullscreen");
            checkSDL(SDL_SyncWindow(native), "SDL_SyncWindow");
            discontinuity = true;
        }
        const auto flags = SDL_GetWindowFlags(native);
        display.fullscreen = (flags & SDL_WINDOW_FULLSCREEN) != 0;
        host.mapping.refresh(native, config);
        const bool invisible = (flags & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) ||
                               !host.mapping.w || !host.mapping.h;
        const bool inactive = !smoke && (invisible || !(flags & SDL_WINDOW_INPUT_FOCUS));
        if (inactive!=sleeping) scene.focus(!inactive);
        sleeping = inactive;
        if (sleeping) {
            host.releaseInput();
            if (!invisible) host.draw(canvas, false, nullptr);
            SDL_WaitEventTimeout(nullptr, 100);
            previous = 0;
            continue;
        }

        const double actual = previous ? static_cast<double>(start - previous) * 1e-9 : 0;
        previous = discontinuity ? SDL_GetTicksNS() : start;
        if (!discontinuity) stats.record(display, actual);
        const double elapsed = (discontinuity || wasPaused) ? 0 : actual;
        const int steps = host.simulate(smoke ? 1.0 / 60 : elapsed);

        const bool capture = smoke && qaFrame == 129;
        if (smoke && ((qaFrame == 4 && steps != 0) || (qaFrame == 6 && steps != 1) ||
                      (qaFrame == 8 && steps != 2) || (qaFrame == 16 && steps != maxSteps) ||
                      (capture && (controls.paused || host.clock.dropped() < 0.4 ||
                                   host.mapping.w != config.width || host.mapping.h != config.height))))
            throw std::runtime_error("Smoke test failed: pause, step, resume, hitch or canvas size");

        host.draw(canvas, smoke, capture ? test->output.c_str() : nullptr);
        if (capture) return;
        if (smoke) ++qaFrame;
        const int limit = smoke ? 60 : controls.frameLimit;
        if (limit > 0) {
            const auto period = 1'000'000'000ULL / static_cast<Uint64>(limit);
            const auto spent = SDL_GetTicksNS() - start;
            if (spent < period) SDL_DelayPrecise(period - spent);
        }
    }
}

} // namespace

int run(Scene& scene, const Window& window, const SmokeCheck* test) {
    const bool smoke = test != nullptr;
    try {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
            throw std::runtime_error("COM initialization failed");
        struct ComSession { ~ComSession() { CoUninitialize(); } } com;

        SDL_SetMainReady();
        struct SdlSession { ~SdlSession() { SDL_Quit(); } } sdl;
        checkSDL(SDL_Init(SDL_INIT_VIDEO), "SDL_Init");
        struct SceneSession { Scene& scene; ~SceneSession() { scene.close(); } } session{scene};
        scene.open();
        play(scene, window, test);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Fuya Engine: %s\n", error.what());
        OutputDebugStringA(error.what());
        if (!smoke) MessageBoxA(nullptr, error.what(), "Fuya Engine", MB_ICONERROR);
        return 1;
    } catch (...) {
        if (!smoke) MessageBoxW(nullptr, L"Unknown runtime error", L"Fuya Engine", MB_ICONERROR);
        return 1;
    }
}

} // namespace fuya
