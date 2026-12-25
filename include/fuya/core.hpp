#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <deque>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

namespace fuya {

struct Vec2 {
    float x = 0, y = 0;

    constexpr Vec2 operator+(Vec2 b) const { return {x + b.x, y + b.y}; }
    constexpr Vec2 operator-(Vec2 b) const { return {x - b.x, y - b.y}; }
    constexpr Vec2 operator-() const { return {-x, -y}; }
    constexpr Vec2 operator*(float s) const { return {x * s, y * s}; }
    constexpr Vec2 operator/(float s) const { return {x / s, y / s}; }
    constexpr Vec2& operator+=(Vec2 b) { return *this = *this + b; }
    constexpr Vec2& operator-=(Vec2 b) { return *this = *this - b; }
    constexpr Vec2& operator*=(float s) { return *this = *this * s; }
};

constexpr Vec2 operator*(float s, Vec2 v) { return v * s; }
inline float length(Vec2 v) { return std::hypot(v.x, v.y); }
inline Vec2 lerp(Vec2 a, Vec2 b, float alpha) {
    return {std::lerp(a.x, b.x, alpha), std::lerp(a.y, b.y, alpha)};
}

// The renderer and pointer hit tests share the same letterbox transform.
struct Viewport {
    float scale = 1, dx = 0, dy = 0;
    float width = 0, height = 0;

    static Viewport fit(int pixelWidth, int pixelHeight, float logicalWidth, float logicalHeight) {
        if (pixelWidth <= 0 || pixelHeight <= 0 || !(logicalWidth > 0) || !(logicalHeight > 0))
            return {};
        const float w = static_cast<float>(pixelWidth), h = static_cast<float>(pixelHeight);
        const float s = (std::min)(w / logicalWidth, h / logicalHeight);
        if (s <= 0 || !std::isfinite(s)) return {};
        return {s, (w - logicalWidth * s) * 0.5f, (h - logicalHeight * s) * 0.5f,
                logicalWidth, logicalHeight};
    }

    Vec2 toWorld(Vec2 pixelPoint) const { return (pixelPoint - Vec2{dx, dy}) / scale; }
    Vec2 toPixel(Vec2 logical) const { return logical * scale + Vec2{dx, dy}; }
    bool contains(Vec2 logical) const {
        return logical.x >= 0 && logical.x < width && logical.y >= 0 && logical.y < height;
    }
};

class FixedClock {
public:
    explicit FixedClock(double hz = 120, int maxSteps = 12) : hz_(hz), maxSteps_(maxSteps) {
        if (!(hz > 0) || maxSteps < 1 || 1 / hz > (std::numeric_limits<float>::max)() ||
            1 / hz < std::numeric_limits<float>::denorm_min())
            throw std::invalid_argument("Invalid fixed-step rate or catch-up limit");
    }

    template<class Update>
    int advance(double elapsedSeconds, Update&& update) {
        if (!(elapsedSeconds > 0) || !std::isfinite(elapsedSeconds)) return 0;

        // Work in ticks so that interpolation and the catch-up budget are independent.
        const double ticks = remainder_ + elapsedSeconds * hz_;
        double whole = 0;
        if (std::isfinite(ticks)) {
            remainder_ = std::modf(ticks, &whole);
            // A sequence of fractional frames can end just below a whole tick.
            if (1 - remainder_ < 1e-10) {
                ++whole;
                remainder_ = 0;
            }
            if (whole > maxSteps_) {
                dropped_ += (whole - maxSteps_) / hz_;
                whole = maxSteps_;
            }
        } else {
            // Finite seconds whose tick count exceeds the range of a double.
            dropped_ += elapsedSeconds - maxSteps_ / hz_;
            whole = maxSteps_;
        }

        const int count = static_cast<int>(whole);
        for (int i = 0; i < count; ++i) update(static_cast<float>(1 / hz_));
        return count;
    }

    float alpha() const {
        return (std::min)(static_cast<float>(remainder_), std::nextafter(1.0f, 0.0f));
    }
    double dropped() const { return dropped_; }
    void reset() { remainder_ = dropped_ = 0; }

private:
    double hz_;
    int maxSteps_;
    double remainder_ = 0;
    double dropped_ = 0;
};

enum class Key { Left, Right, Up, Down, Action, Primary, Secondary, Count };

struct Edge {
    Key key;
    bool down;
    Vec2 pos;
};

// Single-threaded. Poll held state at any time, consume edges once per simulation tick.
class Input {
public:
    void push(Key key, bool down, Vec2 pos = {}) {
        const auto i = static_cast<std::size_t>(key);
        if (i >= held_.size() || held_[i] == down) return;
        // Keep recent transitions if a stalled simulation falls behind the event pump.
        if (edges_.size() == 256) edges_.pop_front();
        edges_.push_back({key, down, pos});
        held_[i] = down;
    }

    bool held(Key key) const {
        const auto i = static_cast<std::size_t>(key);
        return i < held_.size() && held_[i];
    }

    std::vector<Edge> consume() {
        std::vector<Edge> result(edges_.begin(), edges_.end());
        edges_.clear();
        return result;
    }

    void clear() {
        held_.fill(false);
        edges_.clear();
    }

private:
    std::array<bool, static_cast<std::size_t>(Key::Count)> held_{};
    std::deque<Edge> edges_;
};

// First contact on the segment [start, end]. For two disks, pass their summed radius.
inline std::optional<float> sweepCircle(Vec2 start, Vec2 end, Vec2 center, float radius) {
    if (!(radius >= 0) || !std::isfinite(radius)) return std::nullopt;
    const double x = static_cast<double>(start.x) - center.x;
    const double y = static_cast<double>(start.y) - center.y;
    const double vx = static_cast<double>(end.x) - start.x;
    const double vy = static_cast<double>(end.y) - start.y;
    const double r2 = static_cast<double>(radius) * radius;
    const double c = x * x + y * y - r2;
    if (c <= 0) return 0.0f;
    const double approach = -(x * vx + y * vy);
    if (!(approach > 0)) return std::nullopt;
    const double cross = x * vy - y * vx;
    const double discriminant = (vx * vx + vy * vy) * r2 - cross * cross;
    if (discriminant < 0) return std::nullopt;
    // Rationalized smaller root avoids subtracting similar values near contact.
    const double t = c / (approach + std::sqrt(discriminant));
    if (!(t >= 0 && t <= 1)) return std::nullopt;
    return static_cast<float>(t);
}

} // namespace fuya
