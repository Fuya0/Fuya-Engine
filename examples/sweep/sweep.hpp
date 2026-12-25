#pragma once
#include "fuya/runtime.hpp"

namespace sweep {
class SweepScene final : public fuya::Scene {
public:
    void reset() override;
    void update(float dt,fuya::Input&) override;
    void draw(fuya::Canvas&,float,const fuya::Controls&,const fuya::Display&) override;
    bool ui(fuya::Pointer,fuya::Vec2,fuya::Controls&) override;

    float target() const { return target_; }
    bool sampledHit() const { return sampled_>=0; }
    bool sweptHit() const { return swept_>=0; }
    float contact() const { return swept_; }
private:
    // Playback is slowed down. Demarcations show the original 120 Hz sample locations.
    float target_{648}, distance_{96};
    float sampled_{-1},swept_{-1};
    float previous_{},time_{};
    int step_{};
    bool dragging_{};
    void replay();
};
} // namespace sweep
