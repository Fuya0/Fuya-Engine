#pragma once
#include "paint.hpp"
#include <vector>
#include <array>

namespace orbit {
using fuya::Vec2;

using lab::paint::Box;
inline constexpr Box field{24,94,1044,698};
inline constexpr Vec2 center{554,443};
inline constexpr float horizon=66.f;
inline constexpr std::array<Vec2,3> targets{{{332,250},{865,324},{743,664}}};
inline constexpr float gate=23;
inline constexpr float timeStep=1.f/120.f;

struct Particle {
    Vec2 prev, pos, velocity;
    float age{};
    void move(float dt, float gravity);
};

struct Burst { Vec2 pos; float age; bool scored; };

// The sample owns all rules, geometry and presentation. Neither the engine nor
// the clock needs to know what a probe or a gravity well is.
class OrbitScene final : public fuya::Scene {
public:
    void reset() override;
    void update(float dt, fuya::Input& input) override;
    void draw(fuya::Canvas&,float,const fuya::Controls&,const fuya::Display&) override;
    bool ui(fuya::Pointer,Vec2,fuya::Controls&) override;
    int shots() const { return fired_; }
    int hits() const { return hits_; }
    Vec2 ship() const { return ship_; }
    double seconds() const { return seconds_; }
    float gravity() const { return gravity_; }
    const std::vector<Particle>& probes() const { return probes_; }
private:
    Vec2 ship_{194,486}, lastShip_=ship_, forward_{.96f,-.28f};
    std::array<float,3> cooldown_{};
    std::vector<Particle> probes_;
    std::vector<Burst> bursts_;
    int fired_{}, hits_{};
    float gravity_{1.f}, flash_{}, lastDt_{};
    bool dragging_{};
    double seconds_{};
    void drawWorld(fuya::Canvas&, float, const fuya::Display&) const;
    void drawPanel(fuya::Canvas&,const fuya::Controls&,const fuya::Display&) const;
};
} // namespace orbit
