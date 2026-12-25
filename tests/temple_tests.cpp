#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace temple;

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

Game board(int index = 0, unsigned seed = 1) { return Game(levels()[index], index, seed); }

Game isolated(std::initializer_list<int> colors) {
    auto game = board();
    game.balls.clear();
    game.queue.clear();
    game.total = static_cast<int>(colors.size());
    double distance = 480;
    for (const auto color : colors) {
        game.balls.push_back(game.makeBall(distance, color));
        distance += SPACING;
    }
    return game;
}

int count(const Game& game, EventType type) {
    return static_cast<int>(std::count_if(game.events.begin(), game.events.end(),
        [=](const Event& event) { return event.type == type; }));
}

void testOpening() {
    for (int fps : {30, 60, 120}) {
        auto game = board();
        game.step(1);
        check(game.state == State::Ready && game.balls.front().s == 19, "ready board moved");
        check(game.shoot(721, 105), "courtyard opening");
        bool pulled = false;
        std::vector<double> beats;
        for (int frame = 1; frame <= fps; ++frame) {
            const auto begin = game.events.size();
            game.step(1.0 / fps);
            for (const auto& b : game.balls) pulled |= b.velocity < -160;
            for (auto i = begin; i < game.events.size(); ++i) {
                const auto& event = game.events[i];
                if (event.type == EventType::Join) check(event.matched, "join without match");
                if (event.type != EventType::Match) continue;
                beats.push_back(double(frame) / fps);
                const int combo = static_cast<int>(beats.size());
                check(event.combo == combo && event.points == 300 * combo, "cascade multiplier");
                check(event.marbles.size() == 3, "missing effect positions");
                for (const auto& m : event.marbles)
                    check(std::isfinite(m.x + m.y) && m.color == event.color, "invalid effect");
            }
        }
        check(beats.size() == 3 && beats.front() <= .21 && beats.back() <= .55, "three beats");
        check(beats[1] - beats[0] >= .12 && beats[2] - beats[1] >= .12, "staggered chain");
        check(pulled && count(game, EventType::Pull) == 2 && count(game, EventType::Join) == 2, "recoil");
        check(game.score == 1800 && game.cleared == 8, "courtyard score");
    }
    auto passage = board(1);
    check(passage.shoot(219, 282), "passage near pair");
    passage.step(.47);
    check(passage.shoot(62, 317), "passage far pair");
    passage.step(1);
    int bonus = 0;
    for (const auto& event : passage.events) bonus += event.gapBonus;
    check(passage.score == 900 && bonus == 300 && count(passage, EventType::Match) == 2, "gap bonus");
}

void testShots() {
    auto game = board();
    check(game.shoot(120, 620), "first shot");
    game.step(SHOT_INTERVAL - STEP_TIME);
    check(!game.shoot(810, 615), "early shot");
    game.step(STEP_TIME);
    check(game.shoot(810, 615) && game.shots.size() == 2, "14-tick volley");

    for (int index = 0; index < 3; ++index) {
        const auto start = board(index);
        check(start.length > 1800 && start.balls[10].power == Power::Freeze &&
              start.balls[21].power == Power::Blast, "track and opening powers");
        for (const auto& ball : start.balls) {
            auto test = start;
            const auto aim = test.pointAt(ball.s);
            const auto offset = aim - test.launcher;
            const auto prediction = test.predictShot(std::atan2(offset.y, offset.x));
            check(prediction && test.shoot(aim.x, aim.y), "preview lost target");
            test.step(.35);
            const auto hit = std::find_if(test.events.begin(), test.events.end(),
                [](const Event& e) { return e.type == EventType::Insert; });
            check(hit != test.events.end() && hit->targetId == prediction->ball.id &&
                  hit->side == prediction->side, "preview target and side");
            check(std::hypot(hit->x - prediction->x, hit->y - prediction->y) < 1, "preview position");
        }
    }

    auto fast = isolated({2, 2, 1, 1, 2});
    const auto p = fast.pointAt(480 + 2.5 * SPACING);
    fast.current = 1;
    fast.shoot(p.x, p.y);
    fast.shots.front().vx *= 30;
    fast.shots.front().vy *= 30;
    fast.step(.1);
    check(fast.score == 300 && fast.progress() == .4, "swept collision");
    fast.step(1);
    check(fast.score == 900 && fast.state == State::Won, "swept follow-up");
}

void testPowers() {
    auto game = isolated({2, 3, 3, 3, 0});
    game.balls[2].power = Power::Freeze;
    check(game.slow() && game.charge == 0, "slow charge");
    check(game.match(2, 1) && game.freezeTime == 4, "freeze activation");
    game.step(1);
    check(game.slowTime == 5 && game.balls.front().s == 480, "freeze priority");
    game.pause();
    const double left = game.freezeTime;
    game.step(5);
    check(game.freezeTime == left && !game.shoot(100, 150) && !game.swap(), "pause");
    game.resume();
    game.step(3.5);
    check(game.freezeTime == 0 && std::abs(game.slowTime - 4.5) < 1e-6, "resume timer");

    for (bool gap : {true, false}) {
        auto blast = isolated({2, 4, 0, 1, 1, 1, 2, 3, 4});
        blast.balls[3].power = Power::Blast;
        if (gap) for (int i = 6; i < 9; ++i) blast.balls[i].s += 100;
        check(blast.match(4, 2), "blast activation");
        check(blast.cleared == (gap ? 5 : 7) && count(blast, EventType::Blast) == 1,
              "blast respects gaps");
    }
}

void testSeams() {
    for (double gap : {22., 105.}) {
        auto game = isolated({2, 2});
        game.balls[1].s += gap;
        game.balls[1].joinCombo = 2;
        game.start();
        const auto target = game.pointAt(game.balls[1].s - 8);
        Shot shot;
        shot.color = 2;
        shot.x = target.x;
        shot.y = target.y;
        game.insert(shot, 1);
        game.step(.5);
        check(game.state == State::Won && game.score == 600 && count(game, EventType::Join) == 1,
              "preserve multiplier on a closing gap");
    }
    for (int color : {1, 2}) {
        auto game = isolated({1, 1});
        game.balls.front().s = game.length - 43;
        game.balls.back().s = game.length - 10;
        const auto target = game.pointAt(game.balls.back().s);
        Shot shot;
        shot.color = color;
        shot.x = target.x;
        shot.y = target.y;
        game.start();
        game.insert(shot, 1);
        game.step(.05);
        check(game.state == State::Playing, "exit waits for insertion");
        game.step(.5);
        check(game.state == (color == 1 ? State::Won : State::Lost), "exit decision");
    }

    auto reserve = isolated({2, 2});
    reserve.queue = {2, 4};
    reserve.total = 4;
    reserve.balls[0].s = reserve.entryPhase = 33;
    reserve.balls[1].s = 66;
    reserve.start();
    reserve.step(1.0 / 60);
    check(reserve.cleared == 3 && reserve.balls.size() == 1 && reserve.current == 4 &&
          reserve.next == 4 && reserve.state == State::Playing, "reserve refill");
}

// Use only legal player controls. Prefer visible pairs on folded sections, then
// aim at a visible singleton to form a pair for a later shot.
void testLevel(int index) {
    auto idle = board(index);
    idle.start();
    idle.step(220);
    check(idle.state == State::Lost && count(idle, EventType::Lose) == 1, "unopposed chain loss");

    auto game = board(index);
    int fired = 0;
    while (fired < 200 && game.state != State::Won) {
        std::vector<const Ball*> playable, visible;
        for (const auto& b : game.balls) {
            if (b.color != game.current && b.color != game.next) continue;
            playable.push_back(&b);
            const auto p = game.pointAt(b.s) - game.launcher;
            const auto prediction = game.predictShot(std::atan2(p.y, p.x));
            if (prediction && prediction->ball.id == b.id) visible.push_back(&b);
        }
        const auto& targets = visible.empty() ? playable : visible;
        check(!targets.empty(), "no playable ammunition");
        const auto pair = std::adjacent_find(targets.begin(), targets.end(), [](const Ball* a, const Ball* b) {
            return a->color == b->color && b->s - a->s < 33.1;
        });
        const bool found = pair != targets.end();
        const auto& target = *(found ? *(pair + 1) : targets.front());
        if (target.color != game.current) check(game.swap(), "swap failed");
        const auto aim = game.pointAt(target.s - (found ? 16 : 0));
        check(game.shoot(aim.x, aim.y), "shot failed");
        game.step(.85);
        ++fired;
        const auto originals = std::count_if(game.balls.begin(), game.balls.end(),
            [](const Ball& b) { return b.original; });
        check(game.cleared + static_cast<int>(game.queue.size()) + originals == game.total, "finite supply");
    }
    std::cout << "  " << (index + 1) << ": " << fired << " shots, " << game.score << " points, "
              << game.cleared << '/' << game.total << " cleared\n";
    check(game.state == State::Won && game.cleared == game.total && game.progress() == 1 &&
          count(game, EventType::Win) == 1, "full level replay");
}
} // namespace

int main() {
    try {
        testOpening();
        testShots();
        testPowers();
        testSeams();
        for (int index = 0; index < 3; ++index) testLevel(index);
        std::cout << "Temple gameplay tests passed\n";
    } catch (const std::exception& error) {
        std::cerr << "Temple gameplay test failed: " << error.what() << '\n';
        return 1;
    }
}
