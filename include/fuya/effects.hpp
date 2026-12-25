#pragma once

#include "fuya/canvas.hpp"
#include "fuya/core.hpp"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace fuya {

// Main-thread API. Opens the default output lazily on the first valid WAV.
// Close during scene shutdown, before the host calls SDL_Quit().
class SoundBank {
public:
    SoundBank();
    ~SoundBank();
    SoundBank(const SoundBank&) = delete;
    SoundBank& operator=(const SoundBank&) = delete;

    bool load(std::string_view key, std::wstring_view path);
    void play(std::string_view key, float gain = 1.f, float pitch = 1.f);
    void mute(bool muted); // Discards one-shots only.
    // Independent loop. Calling loop again with the same sound updates its gain.
    void loop(std::string_view key, float gain = 1.f);
    void stopLoop();
    bool looping() const;
    bool available() const;
    std::size_t activeVoices() const;
    void close();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool muted_ = false;
};

class Particles {
public:
    static constexpr std::size_t capacity = 512;
    void burst(Vec2 pos, Color color, int count = 16, float strength = 1.f);
    void update(float dt); // Seconds, once per simulation tick.
    void draw(Canvas& c, float alpha) const;
    void clear();
    std::size_t size() const { return live_.size(); }

private:
    enum class Kind { Flash, Spark, Shard, Ember };
    struct Particle {
        Vec2 origin, velocity;
        Color color;
        Kind kind;
        float radius, duration, spin;
        float previous = 0, age = 0;
    };
    std::vector<Particle> live_;
    static constexpr std::uint32_t seed = 0xb63a492du;
    std::uint32_t randomState_ = seed;
    float randomUnit();
};

} // namespace fuya
