#include "game.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace temple {
namespace {

constexpr double touch = SPACING + 0.05;
constexpr float previewLength = 1280;
constexpr int opening[] = {
    0, 0, 1, 1, 0, 3, 3, 4, 4, 0, 1, 1, 3, 2, 2, 0, 0, 4, 1, 1, 3, 3,
    2, 4, 4, 0, 0, 4, 2, 2
};

Power powerAt(int index) {
    if (index % 24 == 10) return Power::Freeze;
    if (index % 24 == 21) return Power::Blast;
    return Power::None;
}

double countDown(double remaining, double dt) {
    return remaining - dt > 1e-9 ? remaining - dt : 0;
}

double cross(Vec2 a, Vec2 b) { return double(a.x) * b.y - double(a.y) * b.x; }
double dot(Vec2 a, Vec2 b) { return double(a.x) * b.x + double(a.y) * b.y; }

bool touching(const Ball& a, const Ball& b) {
    return b.s - a.s <= touch && !a.settle && !b.settle;
}

bool joined(const Ball& a, const Ball& b) { return a.color == b.color && touching(a, b); }

Shot projectile(Vec2 launcher, Vec2 direction, int color) {
    const auto muzzle = launcher + direction * 47;
    Shot shot;
    shot.x = muzzle.x;
    shot.y = muzzle.y;
    shot.ux = direction.x;
    shot.uy = direction.y;
    shot.vx = direction.x * SHOT_SPEED;
    shot.vy = direction.y * SHOT_SPEED;
    shot.color = color;
    return shot;
}

void describeShot(Event& event, const Shot& shot) {
    event.ux = shot.ux;
    event.uy = shot.uy;
    event.angle = std::atan2(shot.uy, shot.ux);
}

} // namespace

const std::array<Level, 3>& levels() {
    static const std::array<Level, 3> boards{{
        {L"青藤庭院", {535, 347}, {2, 370}, 29, 30, 44, {
            {{{64, 355}, {46, 232}, {131, 163}}},
            {{{216, 94}, {362, 74}, {487, 77}}},
            {{{612, 80}, {719, 94}, {790, 133}}},
            {{{878, 181}, {934, 242}, {921, 338}}},
            {{{908, 434}, {881, 503}, {786, 548}}},
            {{{659, 608}, {449, 604}, {312, 568}}},
            {{{201, 539}, {127, 500}, {127, 424}}},
            {{{127, 351}, {217, 307}, {310, 330}}}
        }, {}, L"Ivy Courtyard"},
        {L"潮汐回廊", {523, 335}, {25, 435}, 36, 29, 55, {
            {{{62, 404}, {50, 246}, {134, 170}}},
            {{{192, 118}, {278, 94}, {350, 105}}},
            {{{402, 113}, {427, 145}, {412, 186}}},
            {{{397, 227}, {305, 209}, {260, 242}}},
            {{{218, 273}, {194, 308}, {211, 357}}},
            {{{231, 415}, {272, 512}, {378, 534}}},
            {{{495, 558}, {645, 594}, {775, 542}}},
            {{{871, 504}, {927, 445}, {921, 327}}},
            {{{915, 211}, {868, 135}, {777, 116}}},
            {{{692, 98}, {611, 119}, {565, 188}}}
        }, {1, 1, 2, 2, 3, 4, 4, 0, 0, 1, 2, 2, 4, 3, 3, 1, 1, 0, 2, 2, 4, 4, 3, 0, 0, 4, 1, 1, 3}, L"Tidal Passage"},
        {L"太阳祭坛", {512, 342}, {968, 545}, 43, 30, 67, {
            {{{885, 537}, {924, 429}, {925, 344}}},
            {{{927, 208}, {874, 107}, {767, 86}}},
            {{{660, 65}, {600, 125}, {485, 122}}},
            {{{372, 119}, {327, 66}, {219, 88}}},
            {{{113, 110}, {54, 200}, {64, 319}}},
            {{{74, 442}, {101, 535}, {214, 568}}},
            {{{330, 602}, {447, 544}, {539, 552}}},
            {{{643, 561}, {742, 593}, {795, 509}}},
            {{{843, 433}, {785, 351}, {685, 351}}}
        }, {}, L"Sun Altar"}
    }};
    return boards;
}

Game::Game(const Level& board, int index, unsigned seed)
    : level(board), levelIndex(std::clamp(index, 0, 2)), launcher(board.launcher),
      total(board.supply), rng_(seed) {
    if (level.initial < 1 || level.initial > total || level.turns.empty())
        throw std::invalid_argument("Invalid supply or empty track");

    makeTrack();
    for (int i = 0; i < level.initial; ++i) {
        const int color = level.opening.empty() ?
            (opening[i % std::size(opening)] + levelIndex) % COLOR_COUNT : level.opening.at(i);
        if (color < 0 || color >= COLOR_COUNT) throw std::invalid_argument("Invalid opening color");
        balls.push_back(makeBall(entryPhase + i * SPACING, color, true, powerAt(i)));
    }

    // Generate runs of one or two. Echoing an earlier run makes future cascades possible.
    int previous = balls.front().color, echo = -1;
    const auto reserves = static_cast<std::size_t>(total - level.initial);
    while (queue.size() < reserves) {
        const int color = echo >= 0 && randomUnit() < .34 ? echo :
            (previous + 1 + static_cast<int>(randomUnit() * (COLOR_COUNT - 1))) % COLOR_COUNT;
        queue.push_back(color);
        if (queue.size() < reserves && randomUnit() < .64) queue.push_back(color);
        echo = previous;
        previous = color;
    }
    current = balls[15 % balls.size()].color;
    next = balls[19 % balls.size()].color;
}

// Explicit scaling keeps seeded replays stable across standard library implementations.
double Game::randomUnit() { return rng_() / 4294967296.0; }

Event& Game::emit(EventType type, Vec2 point, int color) {
    auto& event = events.emplace_back();
    event.type = type;
    event.x = point.x;
    event.y = point.y;
    event.color = color;
    return event;
}

void Game::makeTrack() {
    path.push_back(level.entry);
    distances.push_back(0);
    Vec2 origin = level.entry;
    for (const auto& [a, b, end] : level.turns) {
        const double extent = fuya::length(a - origin) + fuya::length(b - a) + fuya::length(end - b);
        const int steps = static_cast<int>(std::ceil(extent / 3));
        for (int i = 1; i <= steps; ++i) {
            const double t = double(i) / steps, u = 1 - t;
            auto coordinate = [&](double x0, double x1, double x2, double x3) {
                return static_cast<float>(u*u*u*x0 + 3*u*u*t*x1 + 3*u*t*t*x2 + t*t*t*x3);
            };
            const Vec2 point{coordinate(origin.x, a.x, b.x, end.x), coordinate(origin.y, a.y, b.y, end.y)};
            const double segment = fuya::length(point - path.back());
            if (segment == 0) continue;
            length += segment;
            distances.push_back(length);
            path.push_back(point);
        }
        origin = end;
    }
    if (!(length > 0)) throw std::invalid_argument("Track has no length");
}

Ball Game::makeBall(double s, int color, bool original, Power power) {
    Ball ball;
    ball.s = s;
    ball.color = color;
    ball.original = original;
    ball.power = power;
    ball.id = nextId++;
    return ball;
}

double Game::progress() const {
    if (balls.empty() && queue.empty()) return 1;
    return total ? std::min(.99, double(cleared) / total) : 0;
}

Vec2 Game::pointAt(double s) const {
    if (!(s > 0)) return path.front();
    if (s >= length) return path.back();
    const auto high = std::lower_bound(distances.begin(), distances.end(), s) - distances.begin();
    const double t = (s - distances[high - 1]) / (distances[high] - distances[high - 1]);
    return fuya::lerp(path[high - 1], path[high], static_cast<float>(t));
}

Vec2 Game::positionOf(const Ball& ball) const {
    const auto p = pointAt(ball.s + ball.slide);
    if (ball.settle <= 0) return p;
    const float t = static_cast<float>(ball.settle / INSERT_TIME);
    return fuya::lerp(p, {ball.fromX, ball.fromY}, t*t);
}

bool Game::start() {
    if (state != State::Ready) return false;
    state = State::Playing;
    return true;
}

bool Game::pause() {
    if (state != State::Playing && state != State::Ready) return false;
    beforePause = state;
    state = State::Paused;
    return true;
}

bool Game::resume() {
    if (state != State::Paused) return false;
    state = beforePause;
    return true;
}

bool Game::swap() {
    if (state != State::Playing && state != State::Ready) return false;
    std::swap(current, next);
    emit(EventType::Swap);
    return true;
}

bool Game::slow() {
    if ((state != State::Playing && state != State::Ready) || charge < 1 || slowTime > 0 || freezeTime > 0)
        return false;
    start();
    charge = 0;
    slowTime = 5;
    emit(EventType::Slow);
    return true;
}

int Game::pickAmmo() {
    if (balls.empty()) return queue.empty() ? current : queue.front();
    const auto sample = [&](std::size_t n) {
        return static_cast<std::size_t>(randomUnit() * static_cast<double>(n));
    };
    const int drawn = balls[sample(balls.size())].color;
    std::vector<int> pairs;
    for (std::size_t i = 1; i < balls.size(); ++i) {
        const auto& a = balls[i - 1];
        const auto& b = balls[i];
        if (a.color != b.color || b.s - a.s > touch || b.color == current) continue;
        if (drawn == b.color) return drawn;
        pairs.push_back(b.color);
    }
    if (pairs.empty() || randomUnit() >= .6) return drawn;
    return pairs[sample(pairs.size())];
}

void Game::refreshAmmo() {
    std::array<bool, COLOR_COUNT> colors{};
    for (const auto& ball : balls) colors[ball.color] = true;
    if (balls.empty() && !queue.empty()) colors[queue.front()] = true;
    std::erase_if(shots, [&](const Shot& shot) { return !colors[shot.color]; });
    if (!colors[current]) current = pickAmmo();
    if (!colors[next]) next = pickAmmo();
}

std::vector<Crossing> Game::railCrossings(const Shot& shot) const {
    const Vec2 ray{shot.ux, shot.uy};
    std::vector<Crossing> crossings;
    for (std::size_t i = 1; i < path.size(); ++i) {
        const auto edge = path[i] - path[i - 1];
        const auto det = cross(ray, edge);
        if (std::abs(det) < 1e-6) continue;
        const auto offset = path[i - 1] - Vec2{shot.x, shot.y};
        const double distance = cross(offset, edge) / det;
        const double u = cross(offset, ray) / det;
        if (distance <= 0 || u < 0 || u >= 1) continue;
        crossings.push_back({distance, std::lerp(distances[i - 1], distances[i], u),
                             path[i - 1] + edge * static_cast<float>(u)});
    }
    std::sort(crossings.begin(), crossings.end(), [](const Crossing& a, const Crossing& b) {
        return a.distance < b.distance;
    });
    return crossings;
}

bool Game::isOpenGap(const Crossing& crossing, const Shot& shot) const {
    const auto front = std::lower_bound(balls.begin(), balls.end(), crossing.s,
        [](const Ball& ball, double s) { return ball.s < s; });
    if (front == balls.begin() || front == balls.end()) return false;
    const auto rear = front - 1;
    if (crossing.s - rear->s < HIT_RADIUS || front->s - crossing.s < HIT_RADIUS) return false;
    const auto side = [&](const Ball& ball) { return cross(positionOf(ball) - crossing.point, {shot.ux, shot.uy}); };
    const double left = side(*rear), right = side(*front);
    return std::min(left, right) < -HIT_RADIUS && std::max(left, right) > HIT_RADIUS;
}

std::optional<Game::Hit> Game::firstHit(const Shot& shot, Vec2 delta, bool preview) const {
    const Vec2 startPoint{shot.x, shot.y}, ray{shot.ux, shot.uy};
    std::optional<Hit> hit;
    for (std::size_t i = 0; i < balls.size(); ++i) {
        const auto& ball = balls[i];
        Vec2 p = positionOf(ball);
        double visible = ball.s + ball.slide;
        if (preview && !ball.settle && !freezeTime) {
            const double speed = state == State::Ready ? level.speed : ball.velocity;
            if (speed > 0) {
                if (std::abs(cross(p - startPoint, ray)) > HIT_RADIUS + speed * previewLength / SHOT_SPEED)
                    continue;
                // Predict the tick of first contact, then refine the estimate on the curve.
                for (int pass = 0; pass < 2; ++pass) {
                    const double ahead = dot(p - startPoint, ray);
                    const double lateral = cross(p - startPoint, ray);
                    const double depth = std::sqrt(std::max(0., HIT_RADIUS * HIT_RADIUS - lateral * lateral));
                    const double ticks = std::ceil(std::max(0., ahead - depth) / (SHOT_SPEED * STEP_TIME));
                    visible = ball.s + ball.slide + speed * ticks * STEP_TIME;
                    p = pointAt(visible);
                }
            }
        }
        const auto t = fuya::sweepCircle(startPoint, startPoint + delta, p, HIT_RADIUS);
        if (t && (!hit || *t < hit->t)) hit = Hit{*t, i, p, visible};
    }
    return hit;
}

int Game::impactSide(Vec2 impact, Vec2 point, double s) const {
    return dot(impact - point, pointAt(s + 2) - pointAt(s - 2)) > 0 ? 1 : -1;
}

std::optional<Prediction> Game::predictShot(double angle) const {
    if (!std::isfinite(angle)) return std::nullopt;
    const Vec2 ray{static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle))};
    const auto shot = projectile(launcher, ray, current);
    const auto hit = firstHit(shot, ray * previewLength, true);
    if (!hit) return std::nullopt;
    const Vec2 impact = Vec2{shot.x, shot.y} + ray * previewLength * hit->t;
    return Prediction{impact.x, impact.y, static_cast<int>(hit->index),
                      impactSide(impact, hit->point, hit->s), balls[hit->index]};
}

bool Game::shoot(float x, float y) {
    if ((state != State::Ready && state != State::Playing) || cooldown > 0) return false;
    const Vec2 direction = Vec2{x, y} - launcher;
    const auto distance = fuya::length(direction);
    if (!(distance > 1) || !std::isfinite(distance)) return false;
    start();
    auto& shot = shots.emplace_back(projectile(launcher, direction / distance, current));
    shot.crossings = railCrossings(shot);
    describeShot(emit(EventType::Shoot, {shot.x, shot.y}, shot.color), shot);
    current = next;
    next = pickAmmo();
    cooldown = SHOT_INTERVAL;
    return true;
}

void Game::insert(const Shot& shot, std::size_t hitIndex) {
    const auto& target = balls.at(hitIndex);
    const int id = target.id;
    const Vec2 point = positionOf(target);
    const int side = impactSide({shot.x, shot.y}, point, target.s + target.slide);
    const auto index = hitIndex + (side > 0 ? 1 : 0);
    const double s = std::max(target.s + side * SPACING, index ? balls[index - 1].s + SPACING : 0.);
    auto bead = makeBall(s, shot.color, false);
    bead.fromX = shot.x;
    bead.fromY = shot.y;
    bead.settle = INSERT_TIME;

    // Transfer a pending multiplier to the new edge of the same gap.
    if (index && index < balls.size() && balls[index].joinCombo) {
        auto& front = balls[index];
        const auto& rear = balls[index - 1];
        if (s - rear.s > touch) bead.joinCombo = std::exchange(front.joinCombo, 0);
        else if (front.s - s <= touch && rear.color == bead.color && front.color == bead.color)
            bead.seamCombo = front.joinCombo;
    }
    // A gap reward requires a second layer of rail, not a shallow bend on this one.
    for (const auto& gap : shot.clearedGaps) {
        if (shot.distance - gap.distance > SPACING &&
            std::abs(target.s - gap.s) > fuya::length(point - gap.point) + 2 * SPACING) {
            bead.gapBonus = 300;
            break;
        }
    }

    balls.insert(balls.begin() + index, std::move(bead));
    auto& inserted = balls[index];
    for (auto i = index + 1; i < balls.size(); ++i) {
        auto& pushed = balls[i];
        const double delta = balls[i - 1].s + SPACING - pushed.s;
        if (delta <= 0) break;
        if (i + 1 < balls.size()) {
            const auto& ahead = balls[i + 1];
            const auto gap = ahead.s - pushed.s;
            if (gap > touch && gap - delta <= touch)
                inserted.pushedJoins.push_back({ahead.id, std::max(ahead.joinCombo, 1), 0, true});
        } else inserted.headPush = delta;
        pushed.s += delta;
        pushed.slide -= delta;
    }
    auto& event = emit(EventType::Insert, {shot.x, shot.y}, shot.color);
    event.targetId = id;
    event.side = side;
    describeShot(event, shot);
}

void Game::updateShots(double dt) {
    std::size_t survivors = 0;
    for (auto& shot : shots) {
        const Vec2 delta = Vec2{shot.vx, shot.vy} * static_cast<float>(dt);
        const auto hit = firstHit(shot, delta, false);
        const auto travel = delta * (hit ? hit->t : 1.f);
        shot.distance += fuya::length(travel);
        while (shot.nextCrossing < shot.crossings.size() &&
               shot.crossings[shot.nextCrossing].distance <= shot.distance) {
            const auto& crossing = shot.crossings[shot.nextCrossing++];
            if (isOpenGap(crossing, shot)) shot.clearedGaps.push_back(crossing);
        }
        shot.x += travel.x;
        shot.y += travel.y;
        if (hit) {
            insert(shot, hit->index);
            continue;
        }
        if (shot.x < -30 || shot.x > 1030 || shot.y < -30 || shot.y > 690) continue;
        if (&shot != &shots[survivors]) shots[survivors] = std::move(shot);
        ++survivors;
    }
    shots.resize(survivors);
}

bool Game::match(std::size_t index, int depth, int gapBonus) {
    if (index >= balls.size() || balls[index].settle > 0) return false;
    std::size_t first = index, last = index;
    while (first && joined(balls[first - 1], balls[first])) --first;
    while (last + 1 < balls.size() && joined(balls[last], balls[last + 1])) ++last;
    if (last - first + 1 < 3) return false;

    const int color = balls[index].color;
    const auto push = balls[index].headPush;
    const Vec2 center = pointAt((balls[first].s + balls[last].s) / 2);
    for (auto i = first; i <= last; ++i) {
        if (balls[i].power != Power::Blast) continue;
        emit(EventType::Blast, positionOf(balls[i]), balls[i].color);
        for (int side = 0; side < 2; ++side) {
            if (first && touching(balls[first - 1], balls[first])) --first;
            if (last + 1 < balls.size() && touching(balls[last], balls[last + 1])) ++last;
        }
        break;
    }

    const int count = static_cast<int>(last - first + 1);
    std::vector<Marble> removed;
    removed.reserve(count);
    bool frozen = false;
    for (auto i = first; i <= last; ++i) {
        const auto& b = balls[i];
        const auto p = positionOf(b);
        if (!frozen && b.power == Power::Freeze) {
            frozen = true;
            freezeTime = FREEZE_TIME;
            emit(EventType::Freeze, p, b.color);
        }
        if (b.original) ++cleared;
        removed.push_back({p.x, p.y, b.color});
    }
    balls.erase(balls.begin() + first, balls.begin() + last + 1);
    if (first < balls.size()) {
        auto& front = balls[first];
        front.joinCombo = first ? depth + 1 : 0;
        front.gapAge = 0;
        front.pulling = false;
        // A successful shot may pull a temporarily displaced leader back from the exit.
        if (push && balls.back().s >= length) {
            for (auto i = first; i < balls.size(); ++i) {
                balls[i].s -= push;
                balls[i].slide += push;
            }
        }
    }

    auto& event = emit(EventType::Match, center, color);
    event.count = count;
    event.points = count * 100 * depth + gapBonus;
    event.combo = depth;
    event.gapBonus = gapBonus;
    event.marbles = std::move(removed);
    score += event.points;
    combo = depth;
    charge = std::min(1., charge + count * .085 * depth);
    refreshAmmo();
    return true;
}

void Game::moveChain(double dt, double speed) {
    double move = speed * dt, lastOld = 0, lastMove = 0;
    const auto decay = std::exp(-58 * dt);
    std::vector<Trigger> triggers;
    for (std::size_t i = 0; i < balls.size(); ++i) {
        auto& ball = balls[i];
        const double old = ball.s;
        const double gap = old - lastOld - SPACING;
        if (i && gap > .05) {
            const auto& rear = balls[i - 1];
            const bool attracts = ball.color == rear.color && !ball.settle && !rear.settle;
            const int depth = std::max(ball.joinCombo, 1);
            if (attracts && !ball.pulling) {
                ball.gapAge = 0;
                emit(EventType::Pull, positionOf(ball), ball.color).combo = depth;
            }
            ball.pulling = attracts;
            const double boost = 1 + std::min(3, depth - 1) * .2;
            const double pull = attracts ? std::min(530., 255 + 3900 * ball.gapAge) * boost :
                                           (speed > 0 ? 122 * std::exp(-10 * ball.gapAge) : 0);
            if (speed > 0 || attracts) ball.gapAge += dt;
            move = std::max(-pull * dt, lastMove - gap);
            if (gap + move - lastMove < .05) {
                move = lastMove - gap;
                triggers.push_back({ball.id, depth, 0, true});
                ball.joinCombo = 0;
            }
        } else {
            ball.joinCombo = 0;
            ball.gapAge = 0;
            ball.pulling = false;
        }

        ball.velocity = move / dt;
        ball.s += move;
        ball.slide = std::abs(ball.slide) < .025 ? 0 : ball.slide * decay;
        if (ball.settle > 0) {
            ball.settle = countDown(ball.settle, dt);
            if (!ball.settle) {
                triggers.push_back({ball.id, std::max(ball.seamCombo, 1), ball.gapBonus, ball.seamCombo != 0});
                triggers.insert(triggers.end(), ball.pushedJoins.begin(), ball.pushedJoins.end());
                ball.pushedJoins.clear();
                ball.gapBonus = 0;
            }
        }
        lastOld = old;
        lastMove = move;
    }

    // Resolve only after every segment has moved. Earlier matches can erase
    // later triggers, so look up each stable ID just before processing it.
    for (const auto& trigger : triggers) {
        const auto bead = std::find_if(balls.begin(), balls.end(), [&](const Ball& b) {
            return b.id == trigger.id;
        });
        if (bead == balls.end()) continue;
        const auto index = static_cast<std::size_t>(bead - balls.begin());
        const auto eventIndex = events.size();
        if (trigger.joined) emit(EventType::Join, positionOf(*bead), bead->color).combo = trigger.depth;
        const bool matched = match(index, trigger.depth, trigger.gapBonus);
        if (trigger.joined) events[eventIndex].matched = matched;
        if (!matched) balls[index].headPush = 0;
    }
}

void Game::feed(double distance) {
    if (queue.empty()) return;
    const bool empty = balls.empty();
    entryPhase = std::min(entryPhase + distance, SPACING + distance);
    if (!empty && (balls.front().s < SPACING || entryPhase < SPACING)) return;
    const double s = empty ? 0 : std::min(balls.front().s, entryPhase) - SPACING;
    const auto power = powerAt(total - static_cast<int>(queue.size()));
    balls.insert(balls.begin(), makeBall(s, queue.front(), true, power));
    queue.pop_front();
    entryPhase = s;
    if (empty) refreshAmmo();
    else if (balls.front().color == balls[1].color) {
        match(0, 1);
        if (balls.empty()) feed(0);
    }
}

bool Game::settlingAtExit() const {
    for (auto i = balls.size(); i > 0; --i) {
        if (balls[i - 1].settle > 0) return true;
        if (i > 1 && balls[i - 1].s - balls[i - 2].s > touch) break;
    }
    return false;
}

void Game::step(double dt) {
    if (!std::isfinite(dt)) return;
    while (dt > 1e-6 && state == State::Playing) {
        const double tick = std::min(dt, STEP_TIME);
        dt -= tick;
        cooldown = countDown(cooldown, tick);
        const bool frozen = freezeTime > 0;
        const int refill = !queue.empty() && !balls.empty() && balls.back().s < 8 * SPACING ?
            std::max(0, 6 - static_cast<int>(balls.size())) * 22 : 0;
        const double speed = frozen ? 0 : (double(level.speed) + refill) * (slowTime > 0 ? .32 : 1);
        if (frozen) freezeTime = countDown(freezeTime, tick);
        else slowTime = countDown(slowTime, tick);
        moveChain(tick, speed);
        feed(tick * speed);
        updateShots(tick);
        const bool won = balls.empty() && queue.empty();
        if (won || (!balls.empty() && balls.back().s >= length && !settlingAtExit())) {
            state = won ? State::Won : State::Lost;
            shots.clear();
            emit(won ? EventType::Win : EventType::Lose);
        }
    }
}

} // namespace temple
