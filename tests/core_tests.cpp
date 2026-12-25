#include "fuya/core.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace fuya;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(double a, double b) {
    return std::abs(a - b) < 1e-6;
}

void testViewport() {
    Vec2 v{3, 4};
    check(near(length(v), 5), "vector length");
    v += {1, 2};
    v -= {2, 3};
    v *= 2;
    check(v.x == 4 && v.y == 6, "vector updates");
    check(near(length(lerp({}, v, 0.5f) - v / 2), 0), "interpolation");

    const auto wide = Viewport::fit(1920, 1080, 800, 600);
    check(near(wide.scale, 1.8) && wide.dx == 240 && wide.dy == 0, "wide aspect");
    check(!wide.contains(wide.toWorld({239, 540})), "left bar");
    check(wide.contains(wide.toWorld({240, 0})), "top left corner");
    check(!wide.contains(wide.toWorld({1680, 540})), "right bar");

    const auto tall = Viewport::fit(800, 900, 800, 600);
    check(tall.dx == 0 && tall.dy == 150, "tall aspect");
    check(!tall.contains(tall.toWorld({400, 750})), "bottom bar");
    const Vec2 point{12.5f, 250.25f};
    const auto resized = Viewport::fit(991, 515, 800, 600);
    check(length(resized.toWorld(resized.toPixel(point)) - point) < 1e-4f, "round trip");

    for (const auto invalid : {Viewport::fit(0, 0, 800, 600), Viewport::fit(800, 600, 0, 600)}) {
        check(!invalid.contains({}) && std::isfinite(invalid.toWorld(point).x), "zero size");
    }
}

void testClock() {
    for (int fps : {30, 60, 75, 90, 120, 144, 165, 240}) {
        FixedClock clock;
        int ticks = 0;
        double simulated = 0;
        for (int frame = 0; frame < fps; ++frame) {
            clock.advance(1.0 / fps, [&](float dt) {
                ++ticks;
                simulated += dt;
            });
            check(clock.alpha() >= 0 && clock.alpha() < 1, "interpolation bounds");
        }
        check(ticks == 120 && near(simulated, 1), "frame rate independence");
        check(clock.dropped() == 0 && near(clock.alpha(), 0), "no drift");
    }

    FixedClock clock(100, 3);
    int calls = 0;
    const auto count = [&](float) { ++calls; };
    check(clock.advance(0.005, count) == 0 && near(clock.alpha(), 0.5), "partial tick");
    check(clock.advance(0.1, count) == 3 && calls == 3, "bounded catch-up");
    check(near(clock.dropped(), 0.07) && near(clock.alpha(), 0.5), "preserve remainder");
    check(clock.advance(0.055, count) == 3 && near(clock.dropped(), 0.1), "cumulative loss");
    for (double dt : {0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                      std::numeric_limits<double>::infinity()}) {
        check(clock.advance(dt, count) == 0, "bad timer sample");
    }
    check(clock.advance(1e12, count) == 3 && calls == 9, "long suspend");
    clock.reset();
    check(clock.dropped() == 0 && clock.alpha() == 0, "clock reset");
    try {
        FixedClock invalid(0);
        check(false, "invalid frequency accepted");
    } catch (const std::invalid_argument&) {
    }
}

void testInput() {
    FixedClock clock;
    Input input;
    input.push(Key::Primary, true, {2, 5});
    input.push(Key::Primary, true, {60, 80}); // OS key repeat
    check(input.held(Key::Primary), "immediate button state");
    int events = 0;
    const auto update = [&](float) {
        const auto edges = input.consume();
        if (edges.empty()) return;
        check(edges.size() == 3 && edges[0].down && edges[0].pos.x == 2
              && edges[1].key == Key::Left && !edges[2].down && edges[2].pos.y == 7,
              "tap ordering and pointer positions");
        ++events;
    };
    clock.advance(1.0 / 240, update);
    input.push(Key::Left, true);
    input.push(Key::Primary, false, {4, 7});
    input.push(Key::Primary, false);
    check(clock.advance(1.0 / 30, update) == 4 && events == 1, "single delivery on catch-up");
    check(!input.held(Key::Primary) && input.held(Key::Left), "held survives consumption");

    for (int i = 0; i < 1024; ++i)
        input.push(Key::Action, i % 2 == 0, {static_cast<float>(i), 0});
    const auto backlog = input.consume();
    check(backlog.size() == 256 && backlog.front().pos.x == 768 && backlog.back().pos.x == 1023,
          "retain latest transitions");
    input.push(Key::Secondary, true);
    input.clear();
    input.push(Key::Count, true);
    check(!input.held(Key::Left) && !input.held(Key::Secondary) && input.consume().empty(),
          "focus loss and ignored sentinel");
}

void testSweep() {
    const auto hit = sweepCircle({0, 0}, {1000, 0}, {500, 0}, 10);
    check(hit && near(*hit, 0.49), "first hit across target");
    const auto tangent = sweepCircle({-2, 1}, {2, 1}, {}, 1);
    check(tangent && near(*tangent, 0.5), "tangent");
    check(sweepCircle({0, 2}, {0, 1}, {}, 1) == 1.0f, "endpoint");
    check(sweepCircle({}, {}, {}, 1) == 0.0f, "initial overlap");
    check(!sweepCircle({2, 0}, {2, 0}, {}, 1), "stationary miss");
    check(!sweepCircle({2, 0}, {4, 0}, {}, 1), "moving away");
    check(!sweepCircle({2, 0}, {1.1f, 0}, {}, 1), "beyond segment");
    check(!sweepCircle({-1e8f, 1.01f}, {1e8f, 1.01f}, {}, 1), "long near miss");
    check(!sweepCircle({}, {}, {}, -1), "negative radius");
}
} // namespace

int main() {
    try {
        testViewport();
        testClock();
        testInput();
        testSweep();
        std::cout << "Fuya core passed: viewport, fixed clock, input, circle sweep\n";
    } catch (const std::exception& e) {
        std::cerr << "Fuya core failed: " << e.what() << '\n';
        return 1;
    }
}
