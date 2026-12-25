#pragma once
#include "fuya/runtime.hpp"

namespace lab {
class Laboratory final : public fuya::Scene {
public:
    Laboratory(fuya::Scene& a,fuya::Scene& b,bool second=false)
        : samples_{&a,&b},current_(second?1:0) {}
    fuya::Scene& active() { return *samples_[current_]; }
    void reset() override { active().reset(); }
    void update(float dt,fuya::Input& input) override { active().update(dt,input); }
    bool ui(fuya::Pointer,fuya::Vec2,fuya::Controls&) override;
    void draw(fuya::Canvas&,float,const fuya::Controls&,const fuya::Display&) override;
private:
    fuya::Scene* samples_[2];
    int current_;
};
} // namespace lab
