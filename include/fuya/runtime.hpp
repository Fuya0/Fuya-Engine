#pragma once
#include "fuya/core.hpp"
#include "fuya/canvas.hpp"
#include <array>
#include <string>

namespace fuya {

struct Controls {
    bool paused{}, singleStep{}, restart{}, toggleFullscreen{}, hitch{};
    bool interpolate{true};
    int frameLimit{}; // 0 = sync to display
    float speed{1.f};
    void togglePause() { paused=!paused; singleStep=false; }
};

struct Display {
    int fps{};
    float frameMs{};
    double lostSeconds{};
    bool software{}, fullscreen{};
    Vec2 pointer{-1000,-1000};
    std::array<float,100> history{};
};

enum class Pointer { Down, Drag, Up };

// Each game owns its state. The native host only owns time, events and presentation.
class Scene {
public:
    virtual ~Scene() = default;
    virtual void reset() = 0;
    virtual void update(float dt, Input& input) = 0;
    virtual void draw(Canvas&, float alpha, const Controls&, const Display&) = 0;
    virtual bool ui(Pointer, Vec2, Controls&) { return false; }
};

struct Window {
    std::wstring title{L"Fuya Engine"};
    int width{1440}, height{900};
};

// Optional integration check. The calling application owns test coordinates and output.
struct SmokeCheck {
    Vec2 click;
    int clickFrame;
    std::wstring output;
};
int run(Scene& scene, const Window& window={}, const SmokeCheck* test=nullptr);
} // namespace fuya
