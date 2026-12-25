#pragma once

#include "fuya/core.hpp"

#include <array>
#include <deque>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace temple {

using fuya::Vec2;

inline constexpr double SPACING = 33;
inline constexpr float HIT_RADIUS = 28.5f;
inline constexpr float SHOT_SPEED = 2080.f;
inline constexpr double SHOT_INTERVAL = 7.0 / 60;
inline constexpr double INSERT_TIME = 4.0 / 60;
inline constexpr double STEP_TIME = 1.0 / 120;
inline constexpr double FREEZE_TIME = 4;
inline constexpr int COLOR_COUNT = 5;

struct Level {
    std::wstring name;
    Vec2 launcher, entry;
    float speed{};
    int initial{}, supply{};
    std::vector<std::array<Vec2, 3>> turns;
    std::vector<int> opening;
    std::wstring english;
};

const std::array<Level, 3>& levels();

enum class State { Ready, Playing, Paused, Won, Lost };
enum class Power { None, Freeze, Blast };
enum class EventType { Swap, Slow, Shoot, Insert, Blast, Freeze, Match, Pull, Join, Lose, Win };

struct Marble {
    float x{}, y{};
    int color{};
};

struct Event {
    EventType type{};
    float x{}, y{};
    int color{}, count{}, combo{}, gapBonus{}, points{}, targetId{}, side{};
    float ux{}, uy{}, angle{};
    bool matched{};
    std::vector<Marble> marbles;
};

// A trigger may outlive a vector insertion or a previous match in this tick.
// Keep stable IDs rather than pointers to beads.
struct Trigger {
    int id{}, depth{}, gapBonus{};
    bool joined{};
};

struct Ball {
    double s{};
    int color{};
    bool original{true};
    Power power{};
    int id{};
    double settle{}, slide{}, velocity{}, gapAge{}, headPush{};
    int joinCombo{}, seamCombo{}, gapBonus{};
    bool pulling{};
    float fromX{}, fromY{};
    std::vector<Trigger> pushedJoins;
};

struct Crossing {
    double distance{}, s{};
    Vec2 point;
};

struct Shot {
    float x{}, y{}, vx{}, vy{}, ux{}, uy{};
    int color{};
    double distance{};
    std::size_t nextCrossing{};
    std::vector<Crossing> crossings, clearedGaps;
};

struct Prediction {
    float x{}, y{};
    int index{}, side{};
    Ball ball;
};

class Game {
public:
    explicit Game(const Level& level, int levelIndex = 0, unsigned seed = 1);

    Level level;
    int levelIndex{};
    Vec2 launcher;
    std::vector<Vec2> path;
    std::vector<double> distances;
    double length{};
    std::vector<Ball> balls;
    std::vector<Shot> shots;
    std::deque<int> queue;
    std::vector<Event> events; // The scene drains these after each tick.
    int nextId{1}, total{}, cleared{}, score{}, combo{}, current{}, next{};
    double charge{1}, slowTime{}, freezeTime{}, cooldown{}, entryPhase{19};
    State state{State::Ready}, beforePause{State::Ready};

    double progress() const;
    Vec2 pointAt(double s) const;
    Vec2 positionOf(const Ball& ball) const;
    std::optional<Prediction> predictShot(double angle) const;
    bool start();
    bool pause();
    bool resume();
    bool swap();
    bool slow();
    bool shoot(float x, float y);
    void step(double dt);

    Ball makeBall(double s, int color, bool original = true, Power power = Power::None);
    void insert(const Shot& shot, std::size_t hitIndex);
    bool match(std::size_t index, int depth, int gapBonus = 0);

private:
    struct Hit {
        float t{};
        std::size_t index{};
        Vec2 point;
        double s{};
    };

    std::mt19937 rng_;
    double randomUnit();
    Event& emit(EventType type, Vec2 point = {}, int color = 0);
    void makeTrack();
    int pickAmmo();
    void refreshAmmo();
    std::vector<Crossing> railCrossings(const Shot& shot) const;
    bool isOpenGap(const Crossing& crossing, const Shot& shot) const;
    std::optional<Hit> firstHit(const Shot& shot, Vec2 delta, bool preview) const;
    int impactSide(Vec2 impact, Vec2 point, double s) const;
    void updateShots(double dt);
    void moveChain(double dt, double speed);
    void feed(double distance);
    bool settlingAtExit() const;
};

} // namespace temple
