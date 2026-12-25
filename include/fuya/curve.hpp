#pragma once

#include "fuya/core.hpp"

#include <array>
#include <cstddef>
#include <deque>
#include <filesystem>
#include <optional>
#include <vector>

namespace fuya {

struct Curve {
    Vec2 start, marker;
    float speed{};
    // Each cubic segment continues from the previous anchor and stores its
    // outgoing handle, incoming handle and end anchor, in that order.
    std::vector<std::array<Vec2, 3>> turns;

    bool save(const std::filesystem::path& file) const;
    static std::optional<Curve> load(const std::filesystem::path& file);
};

class CurveEditor {
public:
    void reset(Curve curve);
    const Curve& value() const { return value_; }

    // All positions are in curve coordinates. A grab preserves the pointer's
    // offset from the selected point. A complete drag consumes one undo entry.
    bool grab(Vec2 p, float radius = 14.f);
    bool drag(Vec2 p);
    void release();
    void setSpeed(float speed);
    bool undo();
    bool redo();

private:
    enum class Part { Start, Marker, Outgoing, Incoming, Anchor };
    Part selected_{};
    std::size_t turn_{};
    Vec2 origin_{};
    Curve value_;
    std::optional<Curve> before_;
    std::deque<Curve> undo_, redo_;

    std::array<Vec2*, 3> linked(Curve& curve) const;
    void remember(Curve previous);
};

} // namespace fuya
