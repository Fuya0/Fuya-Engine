#pragma once
#include "fuya/project.hpp"
#include <utility>

namespace fuya::studio::rigid {

inline constexpr std::size_t maxBodies=256, maxParticles=2048;
using Pair=std::pair<std::size_t,std::size_t>;

// All persistent solver state belongs to the playing scene. A copy is also
// sufficient to rewind a tick if a hot-reloaded Lua callback fails.
struct State {
    struct Fuse {int id; float delay;};
    struct Command {int id; int amount;}; // amount -1 triggers an explosion
    std::vector<Fuse> fuses;
    std::vector<Command> pending;
    unsigned seed{0xc542fc99u};
    int launcher{};
    bool pressed{}, action{};
    float flight{}, rest{};
};
struct Result {
    std::vector<Pair> touching;
    int points{};
    bool outOfShots{};
};

void initialize(State&,World&);
Result advance(State&,World&,const Scene&,int width,int height,const Pad&,Vec2 cursor,float dt);
} // namespace fuya::studio::rigid
