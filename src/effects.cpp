#include "fuya/effects.hpp"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_init.h>

#include <array>
#include <filesystem>
#include <limits>
#include <map>
#include <numbers>
#include <string>

namespace fuya {
namespace {

struct Clip {
    SDL_AudioSpec spec{};
    std::unique_ptr<Uint8, decltype(&SDL_free)> pcm{nullptr, SDL_free};
    int bytes{};

    bool enqueue(SDL_AudioStream* stream) const {
        return SDL_PutAudioStreamDataNoCopy(stream, pcm.get(), bytes, nullptr, nullptr);
    }
};

// SDL holds the stream lock here. Only an immutable Clip crosses threads.
// Queue whole repetitions without flushing between them, preserving resampler history.
void SDLCALL repeatClip(void* user, SDL_AudioStream* stream, int needed, int) {
    const auto& clip = *static_cast<const Clip*>(user);
    while (needed > 0 && clip.enqueue(stream)) needed -= clip.bytes;
}

struct Voice {
    SDL_AudioStream* stream{};
    // Replacing a bank entry must not free PCM still referenced by a stream.
    std::shared_ptr<Clip> clip;

    void clear() {
        SDL_ClearAudioStream(stream);
        clip.reset();
    }

    bool prepare(const std::shared_ptr<Clip>& source, float gain, float pitch) {
        clear();
        if (!SDL_SetAudioStreamFormat(stream, &source->spec, nullptr) ||
            !SDL_SetAudioStreamGain(stream, gain) ||
            !SDL_SetAudioStreamFrequencyRatio(stream, pitch)) return false;
        clip = source;
        return true;
    }
};

Color tint(Color c, float white, float alpha) {
    return {std::lerp(c.r, 1.f, white), std::lerp(c.g, 1.f, white),
            std::lerp(c.b, 1.f, white), c.a * alpha};
}

} // namespace

struct SoundBank::Impl {
    std::map<std::string, std::shared_ptr<Clip>, std::less<>> clips;
    std::array<Voice, 16> shots{};
    std::size_t cursor{};
    Voice background;
    bool initialized{};
    SDL_AudioDeviceID device{};

    bool open(const SDL_AudioSpec& spec) {
        // Take our own reference, even if another scene already opened audio.
        initialized = SDL_InitSubSystem(SDL_INIT_AUDIO);
        if (!initialized) return false;
        device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
        if (!device) return false;
        const auto bind = [&](Voice& v) {
            v.stream = SDL_CreateAudioStream(&spec, &spec);
            return v.stream && SDL_BindAudioStream(device, v.stream);
        };
        for (auto& v : shots) if (!bind(v)) return false;
        return bind(background);
    }

    ~Impl() {
        // SDL_Quit destroys SDL's streams even if scene teardown was skipped.
        if (!initialized || !SDL_WasInit(SDL_INIT_AUDIO)) return;
        if (background.stream) {
            SDL_SetAudioStreamGetCallback(background.stream, nullptr, nullptr);
            SDL_DestroyAudioStream(background.stream);
        }
        for (auto& v : shots) if (v.stream) SDL_DestroyAudioStream(v.stream);
        if (device) SDL_CloseAudioDevice(device);
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }

    Voice& acquire() {
        // Prefer an idle voice. At saturation rotate through the pool.
        for (std::size_t n = 0; n < shots.size(); ++n) {
            const auto i = (cursor + n) % shots.size();
            if (SDL_GetAudioStreamQueued(shots[i].stream) == 0) {
                cursor = i;
                break;
            }
        }
        auto& result = shots[cursor];
        cursor = (cursor + 1) % shots.size();
        return result;
    }
};

SoundBank::SoundBank() = default;
SoundBank::~SoundBank() = default;

bool SoundBank::load(std::string_view key, std::wstring_view path) {
    if (key.empty() || path.empty() || path.find(L'\0') != path.npos) return false;
    const auto file = std::filesystem::path(path).u8string();
    auto clip = std::make_shared<Clip>();
    Uint8* data{};
    Uint32 bytes{};
    if (!SDL_LoadWAV(reinterpret_cast<const char*>(file.c_str()), &clip->spec, &data, &bytes))
        return false;
    clip->pcm.reset(data);
    constexpr auto maxBytes = static_cast<Uint32>((std::numeric_limits<int>::max)());
    if (!bytes || bytes > maxBytes || clip->spec.channels < 1 ||
        clip->spec.channels > 8 || clip->spec.freq <= 0) return false;
    clip->bytes = static_cast<int>(bytes);
    if (!available()) {
        close(); // Discard stale handles before reinitializing a stopped host.
        auto next = std::make_unique<Impl>();
        if (!next->open(clip->spec)) return false;
        impl_ = std::move(next);
    }
    impl_->clips.insert_or_assign(std::string(key), std::move(clip));
    return true;
}

void SoundBank::play(std::string_view key, float gain, float pitch) {
    if (muted_ || !available() || !std::isfinite(gain) || gain <= 0 ||
        !std::isfinite(pitch) || pitch <= 0) return;
    const auto it = impl_->clips.find(key);
    if (it == impl_->clips.end()) return;
    auto& v = impl_->acquire();
    if (!v.prepare(it->second, (std::min)(gain, 1.f), std::clamp(pitch, .25f, 4.f))) return;
    if (!v.clip->enqueue(v.stream) || !SDL_FlushAudioStream(v.stream)) v.clear();
}

void SoundBank::mute(bool muted) {
    muted_ = muted;
    if (muted && available()) for (auto& v : impl_->shots) v.clear();
}

void SoundBank::loop(std::string_view key, float gain) {
    if (!available() || !std::isfinite(gain)) return;
    const auto it = impl_->clips.find(key);
    if (it == impl_->clips.end()) return;
    auto& v = impl_->background;
    gain = std::clamp(gain, 0.f, 1.f);
    if (v.clip == it->second) {
        SDL_SetAudioStreamGain(v.stream, gain);
        return;
    }
    stopLoop();
    if (!v.prepare(it->second, gain, 1.f)) return;
    if (!SDL_SetAudioStreamGetCallback(v.stream, repeatClip, it->second.get())) v.clear();
}

void SoundBank::stopLoop() {
    if (!looping()) return;
    auto& v = impl_->background;
    // Wait for any in-flight callback before releasing its source.
    SDL_SetAudioStreamGetCallback(v.stream, nullptr, nullptr);
    v.clear();
}

bool SoundBank::looping() const { return available() && impl_->background.clip; }
bool SoundBank::available() const { return impl_ && SDL_WasInit(SDL_INIT_AUDIO); }
void SoundBank::close() { impl_.reset(); }

std::size_t SoundBank::activeVoices() const {
    if (!available()) return 0;
    return std::count_if(impl_->shots.begin(), impl_->shots.end(),
        [](const Voice& v) { return SDL_GetAudioStreamQueued(v.stream) > 0; });
}

float Particles::randomUnit() {
    // Seeded per emitter, independent of gameplay randomness.
    randomState_ ^= randomState_ << 13;
    randomState_ ^= randomState_ >> 17;
    randomState_ ^= randomState_ << 5;
    return static_cast<float>(randomState_ >> 8) / 16777216.f;
}

void Particles::burst(Vec2 pos, Color color, int count, float strength) {
    if (count <= 0 || !std::isfinite(strength) || strength <= 0 ||
        !std::isfinite(pos.x) || !std::isfinite(pos.y) || !(color.a > 0)) return;
    count = (std::min)(count, static_cast<int>(capacity));
    strength = (std::min)(strength, 4.f);
    live_.reserve(capacity);
    const auto total = live_.size() + static_cast<std::size_t>(count);
    if (total > capacity) live_.erase(live_.begin(), live_.begin() + (total - capacity));

    if (count >= 8) {
        live_.push_back({pos, {}, color, Kind::Flash, 28.f * strength, .145f, 0});
        --count;
    }
    constexpr float tau = std::numbers::pi_v<float> * 2;
    const float start = randomUnit();
    const float step = 1.f / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const float a = tau * (start + (static_cast<float>(i) + randomUnit()) * step);
        const Vec2 dir{std::cos(a), std::sin(a)};
        const Kind kind = i % 2 == 0 ? Kind::Spark : i % 4 == 1 ? Kind::Shard : Kind::Ember;
        const bool fast = kind == Kind::Spark;
        const float speed = (fast ? 410.f : 255.f) * (.58f + .82f * randomUnit()) * strength;
        const float life = (fast ? .14f : .24f) + randomUnit() * (fast ? .12f : .24f);
        const float radius = (.85f + randomUnit()) * (fast ? 1.f : 1.9f) * std::sqrt(strength);
        live_.push_back({pos + dir * (2 + 6 * randomUnit()), dir * speed, color, kind,
                         radius, life, (randomUnit() - .5f) * 38.f});
    }
}

void Particles::update(float dt) {
    if (!(dt > 0) || !std::isfinite(dt)) return;
    for (auto& p : live_) {
        p.previous = p.age;
        p.age += dt;
    }
    std::erase_if(live_, [](const Particle& p) { return p.age >= p.duration; });
}

void Particles::draw(Canvas& c, float alpha) const {
    alpha = std::clamp(alpha, 0.f, 1.f);
    for (const auto& p : live_) {
        const float t = std::lerp(p.previous, p.age, alpha);
        const float progress = t / p.duration;
        const float fade = 1 - progress * progress;
        const float r = p.radius * (1 - .65f * progress);
        const Vec2 o = p.origin;
        const auto color = p.color;
        if (p.kind == Kind::Flash) {
            c.glow(o.x, o.y, p.radius * (1.25f + progress), tint(color, 0, .82f * fade));
            c.ring(o.x, o.y, p.radius * (.25f + progress), tint(color, .48f, .9f * fade), 2.2f * fade);
            c.circle(o.x, o.y, r * .38f, tint(color, .85f, fade * fade));
            continue;
        }
        // Evaluate damped trajectories at the interpolated age. Long and short
        // simulation steps produce the same curve and the same streak length.
        const float drag = std::exp(-4.8f * t);
        const float gravity = p.kind == Kind::Spark ? 0.f : 430.f;
        const Vec2 center = o + p.velocity * ((1 - drag) / 4.8f) + Vec2{0, gravity * t * t};
        if (p.kind == Kind::Spark) {
            const Vec2 tail = center - p.velocity * (.034f * drag * fade);
            c.line(tail.x, tail.y, center.x, center.y, tint(color, .12f, fade), r * 1.7f);
            c.circle(center.x, center.y, r, tint(color, .82f, fade));
        } else if (p.kind == Kind::Shard) {
            const float angle = p.spin * (t + .15f);
            const Vec2 d{r * std::cos(angle), r * std::sin(angle)};
            const Vec2 a = center - d, b = center + d;
            c.line(a.x, a.y, b.x, b.y, tint(color, .12f, fade), r * 1.3f);
            c.line(center.x, center.y, b.x, b.y, tint(color, .76f, fade), r * .68f);
        } else {
            c.glow(center.x, center.y, r * 3.8f, tint(color, 0, .74f * fade));
            c.circle(center.x, center.y, r * .72f, tint(color, .62f, fade));
        }
    }
}

void Particles::clear() {
    live_.clear();
    randomState_ = seed;
}

} // namespace fuya
