#include "fuya/stage.hpp"

#include <windows.h>
#include <xaudio2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <numbers>
#include <string>
#include <utility>

namespace fuya::studio {
namespace {

constexpr float pi = std::numbers::pi_v<float>;

std::uint64_t nextId() {
    static std::atomic_uint64_t id{1};
    return id++;
}

float saturate(float v) { return std::clamp(v, 0.f, 1.f); }

Color rgb(unsigned c, float alpha = 1) {
    return {float((c >> 16) & 255) / 255, float((c >> 8) & 255) / 255, float(c & 255) / 255, alpha};
}

Color mix(Color a, unsigned b, float t) {
    const Color end = rgb(b);
    return {std::lerp(a.r, end.r, t), std::lerp(a.g, end.g, t), std::lerp(a.b, end.b, t), a.a};
}

Color alpha(Color c, float opacity) { c.a = opacity; return c; }

std::wstring wide(std::string_view s) {
    if (s.empty()) return {};
    const int bytes = static_cast<int>(s.size());
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s.data(), bytes, nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), bytes, out.data(), static_cast<int>(out.size()));
    return out;
}

struct Local {
    Canvas& c;
    Local(Canvas& canvas, float x, float y, float angle = 0, float sx = 1, float sy = 1) : c(canvas) {
        c.pushTransform(x, y, angle, sx, sy);
    }
    ~Local() { c.popTransform(); }
};

void face(Canvas& c, Color color, std::initializer_list<Vec2> points) {
    c.fillPath({points.begin(), points.size()}, color);
}

// A repeatable field of smooth value noise. Only static celestial scenery is
// rasterized on the CPU. Animated points of light stay separate from the texture.
struct Noise {
    std::array<float, 256 * 256> table{};
    Noise() {
        unsigned seed = 734681;
        for (auto& v : table) {
            seed = 1664525u * seed + 1013904223u;
            v = float(seed >> 8) / 16777216.f;
        }
    }

    float operator()(float x, float y) const {
        int ix = int(std::floor(x)), iy = int(std::floor(y));
        x -= ix;
        y -= iy;
        x *= x * (3 - 2 * x);
        y *= y * (3 - 2 * y);
        auto value = [&](int i, int j) { return table[(i & 255) + 256 * (j & 255)]; };
        const float a = value(ix, iy), b = value(ix, iy + 1);
        const float tx = a + x * (value(ix + 1, iy) - a);
        const float bx = b + x * (value(ix + 1, iy + 1) - b);
        return tx + y * (bx - tx);
    }

    float clouds(float x, float y) const {
        float n = 0, amp = .52f;
        for (int i = 0; i < 5; ++i) {
            n += (*this)(x, y) * amp;
            const float a = x * 1.74f - y * 1.12f;
            y = y * 1.74f + x * 1.12f;
            x = a;
            amp *= .5f;
        }
        return n;
    }
};

struct Light {
    float r, g, b;
    Light operator*(float f) const { return {r * f, g * f, b * f}; }
    Light operator+(Light p) const { return {r + p.r, g + p.g, b + p.b}; }
    std::uint32_t pixel() const {
        auto channel = [](float v) { return unsigned(std::clamp(v, 0.f, 255.f)); };
        return 0xff000000u | (channel(r) << 16) | (channel(g) << 8) | channel(b);
    }
};

float falloff(float v) { return 1.f / (1.f + v * v); }

Light ringedPlanet(const Noise& noise, Light sky, float dx, float dy) {
    const float u = .932f * dx - .362f * dy, v = .362f * dx + .932f * dy;
    const float d2 = u * u + v * v;
    if (d2 > 5) return sky;
    const float band = std::sqrt(u * u + v * v * 14.2f);
    if (d2 < 1) {
        const float z = std::sqrt(1 - d2);
        const float angle = saturate(-u * .64f - v * .72f - z * .31f + .14f);
        const float y = v - .21f * z + .042f * noise(u * 9, v * 8);
        const float gas = noise(y * 19, 0) * .4f + noise(y * 108, 21) * .17f;
        const float shadow = (v < 0 && band > 1.22f && band < 1.79f) ? .67f : 1;
        sky = Light{10, 15, 45} + Light{114, 80, 154} * (angle * (.57f + gas) * shadow)
              + Light{137, 165, 239} * (falloff(z * 5) * (.21f + angle));
    } else {
        sky = sky + Light{71, 75, 160} * (falloff((d2 - 1) * 5) * .44f);
    }
    if ((v > 0 || d2 > 1) && band > 1.22f && band < 1.94f) {
        float level = (.29f + .42f * noise(band * 92, 0)) * saturate(1.8f - band);
        if (band > 1.57f && band < 1.64f) level *= .17f;
        level += .21f * falloff((band - 1.84f) * 105) + .3f * falloff((band - 1.42f) * 62);
        if (u > .68f && u < 1.28f && v < 0) level *= .22f;
        sky = sky + Light{179, 150, 208} * level;
    }
    return sky;
}

struct Sky {
    unsigned background{}, width{}, height{};
    std::uint64_t id{};
    std::vector<std::uint32_t> pixels;

    void prepare(const Project& project) {
        const float scale = std::min(1440.f / project.width, 960.f / project.height);
        const unsigned w = std::max(1u, unsigned(project.width * scale + .5f));
        const unsigned h = std::max(1u, unsigned(project.height * scale + .5f));
        if (w == width && h == height && background == project.background) return;

        static const Noise noise;
        width = w;
        height = h;
        background = project.background;
        id = nextId();
        pixels.resize(size_t(w) * h);
        const auto base = rgb(background);
        const Light dark{base.r * 172, base.g * 136, base.b * 154};
        const float aspect = float(w) / h;
        for (unsigned row = 0; row < h; ++row) {
            const float v = (row + .5f) / h;
            for (unsigned col = 0; col < w; ++col) {
                const float u = (col + .5f) / w;
                const float x = u * aspect;
                const float dust = noise.clouds(x * 4.9f, v * 4.9f);
                const float curl = noise.clouds(8 * x + dust, 7 * v - dust);
                const float ribbon = v - .05f - .74f * u + .47f * (dust - .5f);
                const float blue = falloff((ribbon + .14f * curl) * 8) * curl * curl;
                const float violet = falloff((ribbon - .19f * curl) * 5) * dust * dust;
                Light color = dark * (.72f + dust * .5f) + Light{12, 98, 174} * blue
                            + Light{94, 28, 127} * violet;
                color = color + Light{16, 39, 78} * (falloff(8 * (v - .7f)) * (.75f - u * .6f));
                const float dx = (u - .865f) * aspect, dy = v - .245f;
                const float planet = std::min(.122f, .155f * aspect);
                color = ringedPlanet(noise, color, dx / planet, dy / planet);

                // A much closer world's terminator crosses the lower left corner.
                const float earthX = x + .07f, earthY = v - 1.69f;
                const float altitude = std::sqrt(earthX * earthX + earthY * earthY) - .976f;
                if (altitude < 0) {
                    const float fog = noise.clouds(earthX * 22, altitude * 102);
                    color = Light{3, 9, 24} + Light{6, 49, 88} * ((fog + .22f) * falloff(altitude * 7));
                    color = color + Light{9, 60, 121} * (falloff(altitude * 53) * (.48f + curl));
                }
                const float rim = falloff(altitude * 193) * .74f + falloff(altitude * 32) * .37f;
                color = color + Light{53, 146, 238} * (rim * (.42f + dust));
                const float speck = noise.table[(w * row + col) & 65535] * 3.f;
                pixels[size_t(row) * w + col] = (color + Light{speck,speck,speck}).pixel();
            }
        }
    }

    void draw(Canvas& c, const Project& project, float t) {
        prepare(project);
        const float w = float(project.width), h = float(project.height);
        const auto* data = reinterpret_cast<const char*>(pixels.data());
        c.sprite(ImageView{id, {data, pixels.size() * 4}, width, height}, 0, 0, w, h);
        const float scale = std::max(.55f, h / 540);
        unsigned seed = 31415;
        auto unit = [&] { seed = 1664525u * seed + 1013904223u; return (seed >> 8) / 16777216.f; };
        for (int i = 0; i < 980; ++i) {
            const float x = w * unit(), y = h * unit();
            const Vec2 star{x, y};
            if (length(star - Vec2{w * .865f,h * .245f}) < std::min(h * .122f,w * .155f) ||
                length(star - Vec2{-h * .07f,h * 1.69f}) < h * .976f) continue;
            const float pulse = .77f + .23f * std::sin(1.7f * t + i * 1.524f);
            const Color tone = rgb(i % 7 == 0 ? 0xffddae : (i % 3 ? 0xc3ddff : 0x9bb7ff));
            if (i % 41 == 0) {
                const float r = (2 + unit() * 3) * scale * pulse;
                c.glow(x, y, r * 3.4f, alpha(tone, .23f));
                c.line(x, y - r * 1.45f, x, y + r * 1.45f, alpha(tone, .7f), .62f * scale);
                c.line(x - r, y, x + r, y, alpha(tone, .61f), .62f * scale);
                c.circle(x, y, .98f * scale, tone);
            } else {
                c.circle(x, y, (.29f + unit() * .72f) * scale, alpha(tone, pulse * (.15f + .78f * unit())));
            }
        }
    }
};

void glint(Canvas& c, float x, float y, float size) {
    Local frame(c, x, y, 0, size, size);
    c.glow(0, 0, 1.3f, rgb(0xffffbc, .5f));
    face(c, rgb(0xffffff), {{0,-1},{.11f,-.12f},{.78f,0},{.11f,.12f},
                            {0,1},{-.11f,.12f},{-.78f,0},{-.11f,-.12f}});
}

void gem(Canvas& c, Color color, float t) {
    const auto white = mix(color, 0xffffff, .72f);
    const auto mid = mix(color, 0xff7910, .34f);
    const auto dark = mix(color, 0x651026, .54f);
    c.glow(0, 0, 103, alpha(color, .28f));
    face(c, dark, {{-50,-13},{-29,-43},{29,-43},{50,-13},{0,50}});
    face(c, mid, {{-50,-13},{50,-13},{0,50}});
    face(c, color, {{-28,-41},{28,-41},{47,-13},{-47,-13}});
    face(c, white, {{-47,-13},{-28,-41},{-19,-13}});
    face(c, white, {{-19,-13},{0,-41},{19,-13}});
    face(c, mid, {{-28,-41},{0,-41},{-19,-13}});
    face(c, mid, {{19,-13},{28,-41},{47,-13}});
    face(c, mix(color, 0xffffff, .34f), {{-19,-13},{19,-13},{0,47}});
    face(c, color, {{0,-13},{19,-13},{0,47}});
    face(c, dark, {{19,-13},{47,-13},{0,47}});
    c.line(-47,-13,47,-13,white,3);
    c.line(-28,-41,28,-41,white,3);
    glint(c,-26,-32,10 + 4 * std::sin(t * 3));
}

void ship(Canvas& c, Color color, float t) {
    constexpr unsigned night = 0x082341;
    const auto armor = mix(color, 0xffffff, .79f);
    const auto dark = mix(color, night, .68f);
    const float blast = 11 * std::sin(t * 32) + 6 * std::sin(t * 61);
    c.glow(0,28,99,alpha(color,.35f));
    c.glow(0,58,43,alpha(color,.46f));
    face(c,alpha(color,.46f),{{-11,30},{11,30},{0,89 + blast}});
    face(c,color,{{-7,30},{7,30},{0,73 + blast}});
    face(c,rgb(0xffffff),{{-4,31},{4,31},{0,58 + .5f * blast}});
    for (int side : {-1, 1}) {
        Local mirror(c, 0, 0, 0, float(side), 1);
        c.glow(29,37,19,alpha(color,.69f));
        face(c,color,{{24,31},{33,33},{28,56 + blast * .49f}});
        face(c,rgb(0xffffff),{{26,34},{31,34},{28,44 + blast * .2f}});
        face(c,rgb(night),{{0,-51},{13,-10},{35,9},{39,2},{50,45},{18,29},{10,39},{0,39}});
        face(c,color,{{9,-14},{37,14},{40,8},{49,42},{13,22}});
        face(c,armor,{{13,-7},{39,19},{46,37},{15,12}});
        face(c,dark,{{16,5},{41,29},{22,21},{17,33}});
        face(c,rgb(night),{{24,13},{33,19},{34,34},{22,32}});
        c.line(24,31,32,32,color,3);
        face(c,dark,{{0,-48},{16,6},{12,33},{0,37}});
        face(c,armor,{{0,-48},{13,-3},{10,13},{0,19}});
        face(c,color,{{0,-48},{4,-25},{0,-15}});
        c.line(13,11,10,24,color,2);
    }
    face(c,rgb(0x061630),{{0,-31},{9,1},{0,13},{-9,1}});
    face(c,mix(color,0x0479be,.4f),{{0,-24},{6,-2},{0,6},{-6,-2}});
    face(c,armor,{{0,-22},{-4,-4},{-1,-8}});
    face(c,color,{{-9,18},{0,24},{9,18},{5,29},{-5,29}});
    c.line(-7,35,7,35,armor,3);
}

void mine(Canvas& c, Color color, float t) {
    const auto dark = mix(color,0x290f30,.63f);
    const auto white = mix(color,0xffffff,.55f);
    const float pulse = .5f + .5f * std::sin(t * 3);
    c.glow(0,0,95,alpha(color,.18f + pulse * .14f));
    for (int i = 0; i < 8; ++i) {
        Local turn(c,0,0,i * 45.f);
        face(c,dark,{{-13,-22},{0,-50},{13,-22}});
        face(c,color,{{-11,-23},{0,-50},{0,-24}});
        c.line(-5,-38,0,-49,white,1.6f);
    }
    c.circle(0,0,32,rgb(0x270e28));
    c.ring(0,0,30,color,4);
    c.ring(0,0,23,dark,3);
    c.glow(0,0,23,alpha(color,.63f));
    c.circle(0,0,10 + 2 * pulse,color);
    c.circle(-2,-2,5,white);
    for (int i = 0; i < 4; ++i) {
        Local turn(c,0,0,22.5f + 90.f * i);
        c.circle(0,-25,2.6f,white);
    }
}

void star(Canvas& c, Color color) {
    c.glow(0,0,84,alpha(color,.26f));
    for (int i = 0; i < 5; ++i) {
        Local turn(c,0,0,72.f * i);
        face(c,mix(color,0xffffff,.45f),{{0,-50},{-14,-19.27f},{0,0}});
        face(c,color,{{0,-50},{14,-19.27f},{0,0}});
    }
}

void shape(Canvas& c, const Entity& e, float t) {
    const Color tone = rgb(e.color);
    switch (e.shape) {
    case Shape::Ship: ship(c,tone,t); break;
    case Shape::Spikes: mine(c,tone,t); break;
    case Shape::Gem: gem(c,tone,t); break;
    case Shape::Star: star(c,tone); break;
    case Shape::Ball:
        c.glow(0,0,79,alpha(tone,.23f));
        c.circle(0,0,50,mix(tone,0x091339,.59f));
        c.circle(-2,-4,45,tone);
        c.glow(-16,-22,44,rgb(0xffffff,.52f));
        c.circle(-18,-25,8,rgb(0xffffff,.83f));
        c.ring(0,0,48,mix(tone,0xffffff,.38f),3);
        break;
    case Shape::Box:
        c.rect(-50,-50,100,100,mix(tone,0x071329,.47f),10);
        c.rect(-49,-49,98,90,tone,9);
        c.outline(-48,-48,96,96,mix(tone,0xffffff,.46f),3,8);
        c.line(-38,-40,38,-40,rgb(0xffffff,.19f),3);
        break;
    case Shape::Label:
    case Shape::Sprite: break;
    }
}

void heart(Canvas& c, float x, float y, bool full) {
    Local frame(c,x,y);
    const auto tone = rgb(full ? 0xff566b : 0x354162);
    c.circle(-4,-2,5.8f,tone);
    c.circle(4,-2,5.8f,tone);
    face(c,tone,{{-9.6f,0},{9.6f,0},{0,10}});
    if (full) c.line(-6,-4,-3,-5,rgb(0xffc0be),2);
}

void hud(Canvas& c, const Project& p, const World& world) {
    const float s = std::min(p.width / 960.f,p.height / 540.f);
    const float w = p.width / s;
    Local layout(c,0,0,0,s,s);
    const auto surface = rgb(0x060e25,.78f), edge = rgb(0x8ebafa,.24f);
    std::wstring points = std::to_wstring(world.score);
    if (p.goal > 0) points += L" / " + std::to_wstring(p.goal);
    const float panel = 63.f + points.size() * 11.f;
    c.rect(16,13,panel,36,surface,11);
    c.outline(16,13,panel,36,edge,1,11);
    {
        Local icon(c,37,31,0,.215f,.215f);
        gem(c,rgb(0xffc454),0);
    }
    c.text(points,56,12,panel - 46,36,17,rgb(0xffedcb),Align::Left,true);
    const int lives = std::max(0,world.lives);
    const int total = std::max(lives,p.lives);
    const float width = total > 6 ? 107.f : 20.f + 27 * total;
    if (total <= 0) return;
    const float left = w - width - 16;
    c.rect(left,13,width,36,surface,11);
    c.outline(left,13,width,36,edge,1,11);
    if (total <= 6) {
        for (int i = 0; i < total; ++i) heart(c,left + 24 + i * 27,31,i < lives);
    } else {
        heart(c,left + 21,31,true);
        c.text(std::to_wstring(lives),left + 38,12,62,36,17,rgb(0xffe5e7),Align::Left,true);
    }
}

void result(Canvas& c, const Project& p, Phase phase) {
    const bool won = phase == Phase::Won;
    const float w = float(p.width), h = float(p.height);
    c.rect(0,0,w,h,rgb(0x020a1b,.74f));
    const float size = std::min(w / 960,h / 540);
    Local layout(c,w * .5f,h * .5f,0,size,size);
    const Color tone = rgb(won ? 0x66f2cd : 0xff7581);
    c.glow(0,-18,240,alpha(tone,.18f));
    c.text(won ? L"挑战成功" : L"挑战结束",-240,-51,480,69,42,tone,Align::Center,true);
    c.text(L"按 R 重新开始",-200,30,400,34,18,rgb(0xf4f8ff),Align::Center);
}

// Parse RIFF chunks with their mandatory even-byte padding. Source voices only
// reference owned PCM data, so project reloads can replace the original assets.
struct Sound {
    WAVEFORMATEX format{};
    std::string pcm;
};

Sound decode(std::string_view bytes) {
    if (bytes.size() < 12 || bytes.substr(0,4) != "RIFF" || bytes.substr(8,4) != "WAVE") return {};
    auto word = [&](size_t i) {
        std::uint32_t value;
        std::memcpy(&value, bytes.data() + i, sizeof(value));
        return value;
    };
    const size_t end = size_t(word(4)) + 8;
    if (end > bytes.size()) return {};
    Sound sound;
    std::string_view data;
    for (size_t i = 12; i + 8 <= end;) {
        const auto tag = bytes.substr(i,4);
        const size_t n = word(i + 4);
        i += 8;
        if (n > end - i) return {};
        if (tag == "fmt " && n >= 16) std::memcpy(&sound.format, bytes.data() + i, 16);
        if (tag == "data") data = bytes.substr(i,n);
        i += n + (n & 1);
    }
    const auto& f = sound.format;
    if (data.empty() || data.size() > XAUDIO2_MAX_BUFFER_BYTES || f.wFormatTag != WAVE_FORMAT_PCM ||
        !f.nChannels || f.nChannels > 2 || !f.nBlockAlign || data.size() % f.nBlockAlign ||
        f.wBitsPerSample == 0 || f.wBitsPerSample > 32 || f.wBitsPerSample % 8 ||
        f.nBlockAlign != f.nChannels * f.wBitsPerSample / 8 ||
        f.nSamplesPerSec < XAUDIO2_MIN_SAMPLE_RATE || f.nSamplesPerSec > XAUDIO2_MAX_SAMPLE_RATE ||
        f.nAvgBytesPerSec != f.nSamplesPerSec * f.nBlockAlign) return {};
    sound.pcm.assign(data);
    return sound;
}

struct Texture {
    std::uint64_t id{};
    std::string bytes;
};

} // namespace

struct Stage::Impl {
    Sky sky;
    std::map<std::string, Texture, std::less<>> images;
    std::map<std::string, Sound, std::less<>> audio;
    Microsoft::WRL::ComPtr<IXAudio2> mixer;
    IXAudio2MasteringVoice* master{};
    std::array<IXAudio2SourceVoice*, 16> voices{};
    size_t next{};

    ~Impl() {
        stop();
        if (master) master->DestroyVoice();
    }

    void stop() {
        for (auto& voice : voices) {
            if (voice) voice->DestroyVoice();
            voice = nullptr;
        }
        next = 0;
    }

    void play(const Sound& sound) {
        if (sound.pcm.empty()) return;
        if (!mixer) {
            if (FAILED(XAudio2Create(&mixer))) return;
            if (FAILED(mixer->CreateMasteringVoice(&master))) {
                mixer.Reset();
                return;
            }
        }
        auto& voice = voices[next++ % voices.size()];
        if (voice) voice->DestroyVoice();
        voice = nullptr;
        if (FAILED(mixer->CreateSourceVoice(&voice, &sound.format))) return;
        XAUDIO2_BUFFER buffer{};
        buffer.Flags = XAUDIO2_END_OF_STREAM;
        buffer.AudioBytes = static_cast<UINT32>(sound.pcm.size());
        buffer.pAudioData = reinterpret_cast<const BYTE*>(sound.pcm.data());
        if (SUCCEEDED(voice->SubmitSourceBuffer(&buffer))) voice->Start();
    }

    void entity(Canvas& c, const Entity& e, float time) const {
        if (!e.visible || !(e.w > 0 && e.h > 0)) return;
        if (e.shape == Shape::Label) {
            Local frame(c,e.x,e.y,e.angle);
            const auto label = wide(e.text);
            float units = 0;
            for (wchar_t ch : label) units += ch < 128 ? .63f : 1.f;
            const float size = std::min(e.h * .73f, e.w / std::max(1.f,units));
            c.text(label,-e.w*.5f,-e.h*.5f,e.w,e.h,size,rgb(e.color),Align::Center,true);
            return;
        }
        Local frame(c,e.x,e.y,e.angle,e.w * .01f,e.h * .01f);
        if (e.shape == Shape::Sprite) {
            auto it = images.find(e.image);
            if (it == images.end() || it->second.bytes.empty()) {
                c.outline(-49,-49,98,98,rgb(0xff6794),2);
                c.line(-49,-49,49,49,rgb(0xff6794),2);
                c.line(-49,49,49,-49,rgb(0xff6794),2);
            } else {
                const auto& img = it->second;
                c.sprite(ImageView{img.id,img.bytes},-50,-50,100,100,e.color);
            }
        } else {
            shape(c,e,time + e.id * .26f);
        }
    }
};

Stage::Stage() : impl_(std::make_unique<Impl>()) {}
Stage::~Stage() = default;

void Stage::load(const Project& project) {
    stop();
    auto old = std::move(impl_->images);
    impl_->images.clear();
    impl_->audio.clear();
    for (const auto& asset : project.assets) {
        if (asset.kind == Kind::Image) {
            auto it = old.find(asset.name);
            if (it != old.end() && it->second.bytes == asset.data) {
                impl_->images.emplace(asset.name, std::move(it->second));
            } else {
                impl_->images.emplace(asset.name, Texture{nextId(),asset.data});
            }
        } else if (asset.kind == Kind::Audio) {
            impl_->audio.emplace(asset.name,decode(asset.data));
        }
    }
}

void Stage::draw(Canvas& canvas, const Project& project, const World* world, float time) {
    if (project.width <= 0 || project.height <= 0) return;
    if (project.stars) impl_->sky.draw(canvas,project,time);
    else canvas.rect(0,0,float(project.width),float(project.height),rgb(project.background));
    for (const auto& e : world ? world->entities : project.entities) impl_->entity(canvas,e,time);
    if (!world) return;
    if (project.hud) hud(canvas,project,*world);
    if (world->phase != Phase::Playing) result(canvas,project,world->phase);
}

void Stage::play(std::string_view asset) {
    if (auto it = impl_->audio.find(asset); it != impl_->audio.end()) impl_->play(it->second);
}

void Stage::stop() { impl_->stop(); }

} // namespace fuya::studio
