#include "fuya/stage.hpp"

#include <windows.h>
#include <xaudio2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <numbers>
#include <string>
#include <utility>
#include <thread>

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

    void prepare(const Project& project, unsigned skyColor) {
        const float scale = std::min(1440.f / project.width, 960.f / project.height);
        const unsigned w = std::max(1u, unsigned(project.width * scale + .5f));
        const unsigned h = std::max(1u, unsigned(project.height * scale + .5f));
        if (w == width && h == height && background == skyColor) return;

        static const Noise noise;
        width = w;
        height = h;
        background = skyColor;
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

    void draw(Canvas& c, const Project& project, unsigned color, float t) {
        prepare(project,color);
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


// A second sky for cinematic scenes. The rings are a tilted annulus in 3D:
// the near half overlaps the planet, the far half is occluded by it.
// Coordinates are normalized to screen height, so the planet stays round.
Light sunrise(const Noise& noise, Light space, float x, float y) {
    constexpr float tilt = .315f;
    const float u = .9523f * x - .3051f * y, v = .3051f * x + .9523f * y;
    const float d = std::sqrt(u*u + v*v);
    const float r = std::sqrt(u*u + v*v / (tilt*tilt));
    const float light = -.85f*u - .54f*v;
    const Light sun{255,170,90}, edge{105,100,210};
    const float back = saturate(.25f + .77f*light);
    space = space + sun * (.39f * back * falloff(6*(d-1)))
                  + edge * (.7f * falloff(18*(d-1)));
    if (d <= 1) {
        const float z = std::sqrt(1 - d*d);
        // Curl the latitudes toward the viewer and give each belt its own eddies.
        const float band = v - tilt*z;
        const float wind = noise.clouds(4*u,14*band);
        const float lat = band + .054f*wind + .012f*noise(15*u,60*v);
        const float gas = noise(2*u,lat*21)*.64f + noise(6*u,lat*140)*.23f +
                          noise(38*u,lat*350)*.13f;
        const float lit = saturate(light - z * .38f + .35f);
        const Light day = Light{195,77,18} + Light{108,132,84} * (gas+.2f*wind);
        const Light night = Light{13,18,50} + Light{48,26,71} * gas;
        const float penumbra = saturate(6*(.42f+lat-.06f*u));
        const float shade = 1 - .42f * penumbra * saturate(24*(-.24f - lat + .065f*u));
        space = night + day * (lit*shade*(.63f+.38f*gas));
        space = space + sun * (falloff(z*3) * lit * .89f) + edge * (.44f * falloff(z*4));
    }
    space = space + Light{245,232,194} * (falloff(116*(d-1)) * (.17f + 1.8f * back));
    if (r > 1.27f && r < 2.42f && (v > 0 || d > 1)) {
        const float band = noise(54*r,0)*.3f + noise(172*r,1)*.47f + noise(450*r,0)*.23f;
        float opacity = .45f * saturate((r-1.27f)*5) * saturate((2.25f-r)*1.8f);
        opacity += .28f * falloff(9*(r-1.67f)) + .42f * falloff(96*(r-2.02f));
        if ((r>1.71f && r<1.75f) || (r>1.89f && r<1.99f)) opacity *= .22f;
        opacity += .45f*falloff(188*(r-2.17f))+.27f*falloff(120*(r-2.38f));
        if (u > .5f && u < 1.45f && v < 0) opacity *= .3f;
        const float rim = falloff((r-1.8f)*8);
        const Light dust = Light{255,171,111} * (1.1f - .19f * u) + Light{100,122,166} * rim;
        space = space * (1 - .74f*opacity) + dust * (opacity * (.43f + band));
    }
    // Grazing sunlight at the edge of the planetary limb.
    const float a = x+.95f, b = y+.31f;
    const float glare = .88f*falloff(51*std::sqrt(a*a+b*b)) + .29f*falloff(212*b)*falloff(8*a);
    return space + Light{254,217,141} * glare;
}

Light aurora(const Noise& n, float u, float v, float aspect) {
    const float x = u*aspect;
    const float a = n.clouds(3.1f*x,4*v), b = n.clouds(x*5.6f+a,7*v-a);
    const float curl = n.clouds(31*x+6*b, 27*v+3*a);
    const float k = a + .21f * b + .085f*curl;
    // A filament of ionized dust. The left side stays quiet for menu type.
    const float y = v - 1.41f + 1.15f*u + .94f*(k-.6f);
    const float cloud = falloff(y*4.8f)*saturate((u-.06f)*1.48f);
    const float flecks = saturate(3*(b-.28f)+.29f*(curl-.5f));
    const float warm = falloff(5*(y+.17f)) * flecks * k;
    Light color = Light{7,11,32} + Light{16,29,56}*(a*a*.87f) +
                  Light{78,28,163}*(cloud*(.27f+b)) +
                  Light{24,128,213}*(falloff(9*(y-.16f))*cloud*(.5f+flecks)) +
                  Light{136,52,104}*(warm*cloud);
    color = color + Light{77,177,255}*(falloff(34*(y-.07f))*cloud*flecks*.54f);
    const float veil = .26f + .74f*saturate((u-.15f)*3.8f);
    color = color * veil + Light{6,10,25} * (1-veil);
    const float radius = std::min(.258f, .195f*aspect);
    color = sunrise(n,color,(x-.854f*aspect)/radius,(v-.215f)/radius);

    // Night-side horizon with lit clouds and scattered city lights.
    const float dx = x-1.15f*aspect, dy = v-2.82f;
    const float h = std::sqrt(dx*dx+dy*dy) - 2.18f;
    const float rim = falloff(175*h)*.9f + falloff(30*h)*.45f + falloff(8*h)*.18f;
    if (h<0) {
        const float wisps = n.clouds(x*13+b,h*136);
        const float towns = saturate((n(x*299,h*911) + .46f*a + .52f*wisps - 1.33f)*6.7f);
        color = Light{4,10,23} + Light{19,70,152} * (falloff(16*h)*(.2f+wisps*wisps)) +
                Light{255,163,61} * (towns*towns*.85f);
    }
    return color + Light{49,156,255} * (rim*(.49f+b+.26f*curl)) +
                   Light{132,212,242} * (.55f*falloff(507*h));
}

struct Cosmos {
    unsigned width{},height{};
    std::uint64_t id{};
    std::vector<std::uint32_t> pixels;

    // Share one cached backing texture across all scenes of a game. Ambient
    // coloration, particles, streaks and parallax stay dynamic.
    void prepare(const Project& p) {
        const float s = std::min(1536.f/p.width, 960.f/p.height);
        const unsigned w = std::max(1u,unsigned(s*p.width+.5f));
        const unsigned h = std::max(1u,unsigned(s*p.height+.5f));
        if (w == width && h == height) return;
        width=w; height=h; id=nextId();
        pixels.resize(size_t(w)*h);
        const float aspect = float(w)/h;
        static const Noise n;
        // Independent row strips let the first menu draw warm up quickly.
        // jthread joins before the canvas can consume the shared texture.
        const unsigned count=std::clamp(std::thread::hardware_concurrency(),1u,4u);
        auto raster=[&](unsigned tile) {
            for (unsigned j=h*tile/count;j<h*(tile+1)/count;++j) {
                for (unsigned i=0;i<w;++i) {
                    Light px=aurora(n,(i+.5f)/w,(j+.5f)/h,aspect);
                    const float grain = (n.table[(j*w+i)&65535]-.5f)*5.7f;
                    pixels[size_t(j)*w+i]=(px+Light{grain,grain,grain}).pixel();
                }
            }
        };
        std::vector<std::jthread> workers;
        for(unsigned tile=1;tile<count;++tile) workers.emplace_back(raster,tile);
        raster(0);
    }

    void draw(Canvas& c, const Project& p, const Scene& scene, float t, Vec2 offset) {
        prepare(p);
        const float w=float(p.width), h=float(p.height);
        // Allow slow, bounded camera parallax without exposing texture borders.
        const float padX=std::min(w*.02f, std::abs(offset.x)*.08f);
        const float padY=std::min(h*.02f, std::abs(offset.y)*.08f);
        const float pad=scene.zoom>1.f ? .015f : 0.f;
        const auto* data=reinterpret_cast<const char*>(pixels.data());
        c.sprite(ImageView{id,{data,pixels.size()*4},width,height},
                 -pad*w-std::copysign(std::min(pad*w,padX),offset.x),
                 -pad*h-std::copysign(std::min(pad*h,padY),offset.y),w*(1+2*pad),h*(1+2*pad));

        const float s=std::min(h/540,w/960);
        unsigned seed=92019;
        auto unit=[&]{seed=1664525u*seed+1013904223u;return (seed>>8)/16777216.f;};
        auto wrap=[](float x,float bound){return x-std::floor(x/bound)*bound;};
        for (int i=0;i<1320;++i) {
            const float depth=unit(), tint=unit();
            const float x=wrap(w*unit()-offset.x*depth*.27f+t*depth*.78f,w);
            const float y=wrap(h*unit()-offset.y*depth*.27f+t*depth*1.32f,h);
            const Vec2 q{x,y};
            if (length(q-Vec2{w*.854f,h*.215f})<std::min(h*.267f,w*.202f) ||
                length(q-Vec2{w*1.15f,h*2.82f})<h*2.17f) continue;
            const float blink=.74f+.26f*std::sin(t*2.2f+13*tint);
            const Color col=rgb(i%7==0?0xfed999:(i%3?0xd2efff:0x78aeff));
            const float a=blink*(.23f+.69f*tint)*(.43f+.57f*saturate(4*(x/w-.28f)));
            const float r=(.27f+.89f*depth*depth)*s;
            if (i%51==0) {
                c.glow(x,y,14*s,alpha(col,.44f*a));
                c.line(x,y-6*r,x,y+6*r,alpha(col,a),.9f*s);
                c.line(x-4*r,y,x+4*r,y,alpha(col,a),.9f*s);
            }
            c.circle(x,y,r,alpha(col,a));
        }
        // Light trails slant through several depth planes in front of the sky.
        for(int i=0;i<32;++i) {
            const float z=unit(), span=(11+z*z*68)*s;
            const float x=wrap(w*unit()-t*(25+z*106)*s-.35f*offset.x,w+2*span)-span;
            const float y=wrap(h*unit()+t*(14+z*59)*s-.35f*offset.y,h+2*span)-span;
            const float opacity=saturate(x/w*1.9f-.48f)*z*z*.57f;
            const Color color=rgb(i%4 ? 0x7ddded : 0xffca87);
            c.line(x,y,x+span,y-span*.56f,alpha(color,opacity*.48f),s);
            c.line(x,y,x+span*.27f,y-span*.15f,alpha(color,opacity),1.5f*s);
            c.glow(x,y,7*s,alpha(color,opacity));
        }
        c.rect(0,0,w,h,rgb(scene.background, scene.hud ? .48f : .1f));
        if(scene.hud) {
            // Subtle light reflected by the stage color, without rerasterizing
            // any scenery as the camera travels between worlds.
            const auto tint=rgb(scene.background);
            const float red=tint.r*tint.r,green=tint.g*tint.g,blue=tint.b*tint.b;
            const float strength=.8f/std::max({red,green,blue*.26f,.001f});
            c.glow(.13f*w,.28f*h,.66f*w,{red*strength, green*strength, blue*.26f*strength, .23f});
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
    case Shape::Panel:
    case Shape::Button:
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

void hud(Canvas& c, const Project& p, const Scene& scene, const World& world) {
    const float s = std::min(p.width / 960.f,p.height / 540.f);
    const float w = p.width / s;
    Local layout(c,0,0,0,s,s);
    const auto surface = rgb(0x060e25,.78f), edge = rgb(0x8ebafa,.24f);
    std::wstring points = std::to_wstring(world.score);
    if (scene.goal > 0) points += L" / " + std::to_wstring(scene.goal);
    const float panel = 63.f + points.size() * 11.f;
    c.rect(16,13,panel,36,surface,11);
    c.outline(16,13,panel,36,edge,1,11);
    {
        Local icon(c,37,31,0,.215f,.215f);
        gem(c,rgb(0xffc454),0);
    }
    c.text(points,56,12,panel - 46,36,17,rgb(0xffedcb),Align::Left,true);
    const int lives = std::max(0,world.lives);
    const int total = std::max(lives,scene.lives);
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


// Expand text once. A scene name containing a placeholder remains literal.
// The bound also prevents repeated placeholder expansion exhausting memory.
std::wstring caption(const Entity& e, const Scene& scene, const World* world) {
    constexpr size_t limit=4096;
    std::string out;
    const std::string_view text=e.text;
    for(size_t i=0;i<text.size() && out.size()<limit;) {
        if (text[i]=='{') {
            const auto s=text.substr(i);
            if (s.starts_with("{scene}")) {
                out.append(scene.sceneName,0,limit-out.size());i+=7;continue;
            }
            if (s.starts_with("{score}")) {
                out+=std::to_string(world?world->totalScore:0);i+=7;continue;
            }
            if (s.starts_with("{lives}")) {
                out+=std::to_string(world?world->lives:scene.lives);i+=7;continue;
            }
            if (s.starts_with("{time}")) {
                const auto tenths=std::llround((world?world->totalTime:0)*10.);
                out+=std::to_string(tenths/10)+"."+std::to_string(tenths%10);i+=6;continue;
            }
        }
        out+=text[i++];
    }
    return wide(out);
}

void widget(Canvas& c, const Entity& e, const Scene& scene, const World* world, float time) {
    const bool button=e.shape==Shape::Button, panel=e.shape==Shape::Panel;
    const bool hovered=button && world && world->hovered==e.id;
    Local frame(c,e.x,e.y,e.angle);
    const float l=-.5f*e.w,t=-.5f*e.h;
    const Color tone=rgb(e.color);
    Color ink=tone;
    if (panel || button) {
        const float r=std::min({e.w*.5f,e.h*.5f,button?12.f:18.f});
        const bool light=tone.r*.2126f+tone.g*.7152f+tone.b*.0722f>.59f;
        ink=rgb(light?0x061e28:0xf1f8ff);
        if(button) {
            const auto fill=mix(tone,0xffffff,hovered?.24f:0.f);
            const float pulse=.5f+.5f*std::sin(time*4);
            const Color edge=mix(tone,0xffffff,.52f);
            c.rect(l,t+4,e.w,e.h,mix(tone,0x011127,.58f),r);
            c.rect(l,t,e.w,e.h,fill,r);
            c.outline(l,t,e.w,e.h,alpha(edge,.74f),1.25f,r);
            c.line(l+r,t+1,-l-r,t+1,alpha(edge,.54f),1);
            if(hovered) c.outline(l-4,t-4,e.w+8,e.h+8,alpha(edge,.55f+.4f*pulse),1.5f,r+4);
        } else {
            c.rect(l,t,e.w,e.h,alpha(tone,.87f),r);
            c.outline(l,t,e.w,e.h,alpha(mix(tone,0xcbebff,.64f),.42f),1,r);
        }
    }
    if(e.text.empty()) return;
    const auto label=caption(e,scene,world);
    float units=0;
    for(wchar_t ch:label) units+=ch<128?.63f:1.f;
    const float fit=button?.42f:panel?.5f:.73f;
    const float pad=button?.81f:panel?.92f:1;
    const float size=std::min(e.h*fit,e.w*pad/std::max(1.f,units));
    if (!button && !panel && screenSpace(e)) {
        c.text(label,l,t+std::max(1.f,size*.048f),e.w,e.h,size,rgb(0x020519,.62f),Align::Center,true);
    }
    c.text(label,l,t,e.w,e.h,size,ink,Align::Center,true);
}

void plume(Canvas& c, Color tone, float t) {
    for (int i=0;i<15;++i) {
        const float x=(i-7)*1.62f, y=34+std::fmod(t*(93+(i%4)*11)+i*39,135.f);
        const float end=y+26+i%5*6;
        c.line(x*y/80,y,x*end/80,end,alpha(tone,.36f*saturate((169-y)/103)),.7f);
    }
    for (int side:{-1,1}) {
        const float x=28.f*side;
        face(c,alpha(tone,.17f),{{x-4,32},{x+4,32},{x*1.42f,139}});
        c.line(x,34,x*1.31f,110,alpha(tone,.23f),.8f);
    }
    face(c,alpha(tone,.18f),{{-8,36},{8,36},{0,226}});
    c.line(0,47,0,157,alpha(tone,.44f),.8f);
}


// Transient effects use scene time so pausing freezes them. The renderer
// compares presented states rather than consuming gameplay or audio events.
struct Feedback {
    struct Spark {
        Vec2 at;
        Color color;
        float when{};
    };
    std::array<Spark,16> bursts{};
    std::vector<bool> pickups;
    size_t cursor{};
    int scene{},score{},lives{};
    float last{},damage{-1};

    void reset() {
        scene=0;cursor=0;damage=-1;
        pickups.clear();
    }
    void sample(const World& w) {
        if(scene!=w.sceneId || last>w.time || pickups.size()!=w.entities.size()) reset();
        const bool fresh=scene==0;
        pickups.resize(w.entities.size());
        for(size_t i=0;i<w.entities.size();++i) {
            const auto& e=w.entities[i];
            if(!fresh && w.score>score && pickups[i] && !e.visible) {
                const Entity p=pose(e,w.time);
                bursts[cursor++%bursts.size()]={{p.x,p.y},rgb(e.color),w.time};
            }
            pickups[i]=e.visible && e.pickup && !screenSpace(e);
        }
        if(!fresh && w.lives<lives) damage=w.time;
        scene=w.sceneId;score=w.score;lives=w.lives;last=w.time;
    }
    void draw(Canvas& c) const {
        for(size_t i=0;i<std::min(cursor,bursts.size());++i) {
            const Spark& burst=bursts[i];
            const float age=(last-burst.when)/.39f;
            if(age<0 || age>=1) continue;
            const float fade=1-age, r=1-fade*fade;
            Local transform(c,burst.at.x,burst.at.y);
            c.glow(0,0,61,alpha(burst.color,fade*fade*.6f));
            c.ring(0,0,11+31*r,alpha(burst.color,fade*fade),2);
            for (int k=0;k<11;++k) {
                const float a=2*pi*k/11;
                const float travel=13+r*(22+7*(k%4));
                const Vec2 dir{std::cos(a),std::sin(a)};
                const Vec2 at=dir*travel;
                const Vec2 tail=dir*(travel-11*fade);
                c.line(tail.x,tail.y,at.x,at.y,alpha(burst.color,fade),2*fade);
                c.circle(at.x,at.y,1.9f*fade,rgb(0xfff4ca,fade));
            }
        }
    }
    void alert(Canvas& c,float w,float h) const {
        const float fade=1-(last-damage)/.43f;
        if(fade<=0) return;
        const auto color=rgb(0xff3754,.44f*fade*fade);
        c.glow(0,h*.5f,h*.82f,color);
        c.glow(w,h*.5f,h*.82f,color);
        c.outline(0,0,w,h,color,8);
    }
};


// A baked atmosphere and three layers of moving geometry keep the scene
// independent of level layout and dynamic-body coordinates.
struct Foundry {
    static constexpr unsigned width=1728, height=972;
    std::uint64_t id{};
    std::vector<std::uint32_t> pixels;

    static Light landscape(const Noise& n,float x,float y,float ridge,float front) {
        const float dx=x-398, dy=y-148;
        const float d=std::sqrt(dx*dx+dy*dy);
        const float mist=falloff((y-282)*.008f);
        const float rim=falloff((x-408)*.005f);
        const float sun=mist*rim;
        const float h=n.clouds(.004f*x,.008f*y);
        const float cloud=n.clouds(.008f*x+h*.78f,.016f*y+h*.67f);
        const float strand=n.clouds(.019f*x,.041f*y+cloud);
        const float ragged=saturate((cloud*.62f+.31f*h+.13f*strand-.42f)*5);
        const float rays=(.35f+n(.058f*(x+.46f*y),4)*.48f+n(.20f*(x+.46f*y),3)*.17f);
        Light sky=Light{10,19,45}+Light{13,64,93}*(mist+.17f*h)+
                  Light{38,103,123}*(rim*.56f+sun*.6f)+Light{82,57,28}*sun;
        // The satellite's terminator is shaded from a 3D surface normal.
        const float dist=d/54;
        if(dist<1) {
            const float z=std::sqrt(1-dist*dist);
            const float edge=saturate((-.86f*dx-.46f*dy)/54-.85f*z);
            const float dust=n.clouds(x*.06f+strand,y*.07f);
            sky=sky*.71f + Light{128,188,207}*(edge*edge*(.34f+dust))+
                Light{28,73,85}*falloff(6*z);
        }
        const float halo=falloff(3.7f*(dist-1))*.43f+falloff(55*(dist-1))*.69f;
        sky=sky+Light{71,174,195}*(halo*saturate(.56f-.009f*dx-.006f*dy));
        const float bank=ragged*ragged*saturate(1.2f-.77f*mist);
        const float silver=falloff((.5f-cloud)*11)*cloud;
        sky=sky*(1.f-bank*.77f)+Light{14,20,40}*bank+
            Light{31,54,65}*((.23f+silver)*(.4f+mist)*strand)+Light{65,92,108}*(sun*rays*(1-.53f*bank));
        sky=sky+Light{110,54,4}*(falloff((y-281)*.054f)*rim);
        if (y>ridge) {
            const float light=saturate(1-(y-ridge)/65.f)*(strand*.55f+.28f*h);
            sky=sky*.46f+Light{9,20,32}+Light{25,68,91}*light;
        }
        if (y>front) {
            const float dusty=saturate((y-front)*.016f)*strand;
            sky=sky*.20f+Light{8,19,40} + Light{12,54,66}*(h+dusty);
        }
        const float base=falloff((y-329)*.021f);
        sky=sky+Light{32,84,99}*(base*(strand+.66f*cloud)*(.42f+.48f*rim));
        const float brightness=.28f+.72f*falloff((x-470)*.00191f)*saturate(y*.004f+.46f);
        return sky*brightness+Light{2,4,12};
    }

    void prepare() {
        if(id) return;
        static const Noise n;
        id=nextId();
        pixels.resize(size_t(width)*height);
        const auto count=std::clamp(std::thread::hardware_concurrency(),1u,4u);
        std::array<float,width> ridge{},front{};
        for(unsigned i=0;i<width;++i) {
            const float x=960.f*i/width;
            float a=0,b=0;
            for (int k=0;k<7;++k) {
                const float f=float(1<<k);
                a+=std::abs(n(x*.004f*f,42)-.56f)/std::pow(f,.81f);
                b+=std::abs(n(x*.0036f*f,17)-.45f)/std::pow(f,.8f);
            }
            ridge[i]=289-103*a-std::abs(x-410)*.116f;
            front[i]=331-79*b-std::abs(x-510)*.095f;
        }
        auto bake=[&](unsigned tile) {
            for(unsigned j=height*tile/count;j<height*(tile+1)/count;++j)
                for(unsigned i=0;i<width;++i) {
                    const float x=960.f*(i+.5f)/width,y=540.f*(j+.5f)/height;
                    const float grain=(n.table[(i+1117*j)&65535]-.5f)*4.f;
                    pixels[size_t(j)*width+i]=(landscape(n,x,y,ridge[i],front[i])+
                                              Light{grain,grain,grain}).pixel();
                }
        };
        std::vector<std::jthread> workers;
        for(unsigned i=1;i<count;++i) workers.emplace_back(bake,i);
        bake(0);
    }

    static void beacon(Canvas& c,float x,float y,float t,float scale=1) {
        const float intensity=.6f+.37f*std::cos(t*2.6f+x);
        c.glow(x,y,18*scale,rgb(0xff5723,.7f*intensity));
        c.line(x-6*scale,y,x+6*scale,y,rgb(0xff8450,.56f*intensity),scale*.7f);
        c.circle(x,y,1.65f*scale,rgb(0xff6c35,intensity));
        c.circle(x,y,.9f*scale,rgb(0xffedb0,intensity));
    }

    static void wire(Canvas& c,Vec2 a,Vec2 b,float sag,Color color,float thick) {
        std::array<Vec2,33> points{};
        for(size_t i=0;i<points.size();++i) {
            const float u=float(i)/(points.size()-1);
            points[i]=lerp(a,b,u)+Vec2{0,4*sag*u*(1-u)};
        }
        c.path(points,color,thick);
    }

    static void truss(Canvas& c,float x,float y,int bays,float step,Color color) {
        const float end=x+bays*step;
        c.line(x,y,end,y,color,step*.19f);
        c.line(x,y+step,end,y+step,color,step*.22f);
        for(int k=0;k<bays;++k) {
            const float l=x+k*step,r=l+step;
            c.line(l,y,r,y+step,color,step*.12f);
            c.line(l,y+step,r,y,color,step*.12f);
            c.line(l,y,l,y+step,color,step*.12f);
        }
    }

    static void crane(Canvas& c,float x,float y,float size,float t,Color tone) {
        Local frame(c,x,y,0,size,std::abs(size));
        c.rect(-10,89,20,270,tone);
        c.rect(-19,89,39,71,tone);
        c.rect(-25,99,49,46,tone);
        truss(c,-56,77,19,11,tone);
        c.rect(-51,67,41,18,tone);
        c.rect(-56,70,11,32,tone);
        c.rect(-2,54,21,36,tone);
        c.rect(11,62,16,14,tone);
        c.rect(13,63,10,1.6f,rgb(0x89c2d3,.5f));
        for (int k=0;k<3;++k)c.rect(-22,106+9.f*k,14,1.6f,rgb(0x6892a3,.3f));
        face(c,tone,{{-12,77},{-5,14},{-2,14},{-4,77}});
        c.line(-3,17,17,76,tone,4);
        c.line(-4,18,-49,73,tone,2);
        c.line(-4,18,145,77,tone,2);
        c.line(-4,18,92,77,tone,1.25f);
        c.line(-4,18,-4,1,tone,1.1f);
        c.line(121,86,121,147,tone,1.45f);
        c.line(127,86,127,147,tone,1.4f);
        c.rect(119,142,11,11,tone);
        c.line(124,152,124,161,tone,2.5f);
        c.line(124,161,129,158,tone,2);
        beacon(c,-4,1,t,1.3f);
        beacon(c,150,77,t,.94f);
    }

    static void stacks(Canvas& c,float x,float y,float size,float t) {
        Local frame(c,x,y,0,size,size);
        const auto shade=rgb(0x152d43);
        for(int i=0;i<3;++i) {
            const float m=26.f*i,top=13.f*i;
            face(c,shade,{{m-7,top},{m+7,top},{m+12,210},{m-10,210}});
            c.line(m-6,top,m-8,167,rgb(0x30536b),2);
            for(int j=0;j<3;++j)c.rect(m-7,top+j*17+3,14,7,rgb(0x324860));
            c.rect(m-9,top-2,18,4,shade);
            c.rect(m-11,top+47,22,4,shade);
            c.rect(m-11,top+42,22,1,shade);
            c.rect(m+3,top-7,1.5f,10,shade);
            beacon(c,m+3,top-7,t,.9f);
            // Exhaust dissolves into the cloud deck, drifting crosswind.
            for(int j=0;j<18;++j) {
                const float u=std::fmod(.12f*t+(j+3*i)/18.f,1.f);
                const float a=m+70*u*u+8*u*std::sin(9*u+t*1.2f+i);
                c.glow(a,top-u*103,12+29*u,rgb(0x1b3446,.34f*(1-u)));
            }
        }
        c.rect(-16,110,78,100,shade);
        c.rect(-18,126,85,13,shade);
        for (int i=0;i<12;++i)c.rect(-7+i*5.f,132,3,2,rgb(i%4?0x7f8f93:0xff925f,.73f));
    }

    static void dock(Canvas& c,float t) {
        const auto shadow=rgb(0x0b1728),edge=rgb(0x28455e);
        c.rect(-100,15,148,475,shadow);
        c.rect(21,-24,32,276,rgb(0x122035));
        c.rect(19,96,38,44,shadow);
        c.rect(52,129,3,326,edge);
        c.line(35,142,35,212,rgb(0x455676),3);
        c.rect(40,151,3,54,rgb(0x43677e));
        c.rect(22,141,8,102,rgb(0x05101f));
        for(int i=0;i<6;++i) c.rect(30,154+13.f*i,18,2,shadow);
        truss(c,-58,69,14,14,shadow);
        c.line(-20,-35,138,69,shadow,6);
        c.line(-22,-58,110,69,shadow,2.5f);
        c.line(51,168,112,83,shadow,9);
        c.line(48,161,104,80,edge,3);
        float hook=122+2.7f*std::sin(t*.66f);
        c.line(124,84,hook,191,shadow,1.7f);
        c.line(131,84,hook+6,191,shadow,1.5f);
        c.rect(hook-4,187,14,14,shadow,2);
        c.rect(hook-2,190,10,4,rgb(0x946644));
        c.line(hook+3,200,hook+3,211,shadow,3);
        c.line(hook+3,211,hook+8,207,shadow,3);
        beacon(c,138,68,t);
        wire(c,{33,53},{496,-64},136,rgb(0x101c2f,.9f),1.2f);
        wire(c,{38,64},{463,-64},105,rgb(0x101c2f),2.4f);
        wire(c,{39,35},{359,-64},117,rgb(0x101c2f),1.f);
        wire(c,{35,81},{182,-59},128,shadow,4.2f);
        wire(c,{35,81},{200,-59},119,shadow,1.9f);
        c.rect(-33,234,113,38,shadow);
        c.rect(32,240,46,3,edge);
        truss(c,-63,269,9,16,shadow);
        c.rect(-10,217,89,2,shadow);
        for(int k=0;k<7;++k)c.rect(2+12.f*k,217,1,18,shadow);
        c.circle(78,220,1,rgb(0xabe6f4));
        c.glow(78,220,39,rgb(0x5ec9ff,.31f));
        c.line(33,285,78,285,edge,1.2f);
        c.line(3,288,73,288,shadow,2.3f);
        c.line(53,289,53,472,shadow,5);
        c.line(41,307,41,452,edge,2);
        c.rect(-12,362,57,86,rgb(0x0f2033));
        for(int k=0;k<3;++k)c.rect(-5,385+k*7.f,47,2,rgb(0x385269));
    }

    void draw(Canvas& c,const Project& p,float t,Vec2 offset) {
        prepare();
        const float w=float(p.width),h=float(p.height);
        Local stage(c,0,0,0,w/960,h/540);
        const float a=offset.x/w,b=offset.y/h;
        const auto* bytes=reinterpret_cast<const char*>(pixels.data());
        c.sprite(ImageView{id,{bytes,pixels.size()*4},width,height},-9-13*a,-6-9*b,978,552);
        unsigned rng=1177;
        auto rnd=[&]{rng=rng*1664525u+1013904223u;return (rng>>8)/16777216.f;};
        {
            Local vista(c,-28*a,-17*b);
            for (int layer=0;layer<3;++layer) {
                const float size=layer*.56f+.6f;
                const auto base=rgb(layer==0?0x254b61:layer==1?0x19374d:0x10263b);
                for(float l=-48;l<996;) {
                    const float y=282+layer*58.f+(rnd()-.5f)*84-std::abs(l-428)*.067f;
                    const float width0=(5+27*rnd())*size;
                    c.rect(l,y,width0,560-y,base);
                    c.rect(l,y-5,width0*.6f,11,base);
                    if(rnd()<.25f){
                        c.rect(l+2,y-17,width0*.23f,22,base);
                        const float h0=rnd()*41;
                        c.line(l+3,y-16-h0,l+3,y-16,base,1.2f);
                        if(rnd()<.41f)beacon(c,l+3,y-16-h0,t,.52f);
                    }
                    c.rect(l,y,1,67,rgb(0x7297a9,.39f));
                    const float y0=y+rnd()*34;
                    for(int k=0;k<4;++k)
                        if(rnd()<.64f)c.rect(l+width0*(.1f+.2f*k),y0,width0*.09f,1.5f,
                                    rgb(k%3?0x83cfde:0xff9254,rnd()*.64f+.21f));
                    l+=width0+1;
                }
                if(layer==0) {
                    crane(c,487,162,-.63f,t,rgb(0x24495e));
                    crane(c,585,185,.54f,t,rgb(0x24495e));
                    stacks(c,285,182,.73f,t);
                }
                if(layer==1) {
                    truss(c,-80,321,82,14,rgb(0x193549));
                    for(int k=0;k<11;++k) c.rect(k*93.f,336,11,115,rgb(0x172e41));
                    crane(c,795,64,-1.11f,t,rgb(0x142d43));
                    stacks(c,178,237,.79f,t);
                }
                const float y=327+52.f*layer;
                for(int k=-1;k<12;++k) {
                    float x=k*91.f+std::fmod(9*t,91.f);
                    c.glow(x,y+21*std::sin(3.2f*k),155,
                           rgb(k%4==0?0x4b92b8:0x357a95,.17f+.06f*layer));
                }
            }
        }
        {
            Local close(c,-61*a,-37*b);
            dock(c,t);
            c.rect(-45,489,1060,94,rgb(0x081628));
            c.rect(87,334,7,105,rgb(0x0b192b));
            c.rect(462,356,8,81,rgb(0x0d1b2b));
            beacon(c,90,334,t,.64f);
            wire(c,{90,344},{465,364},43,rgb(0x0b1b30),1.6f);
            wire(c,{90,346},{465,370},47,rgb(0x102030),1.1f);
            truss(c,-33,436,56,19,rgb(0x0a1627));
            c.line(-40,434,1000,434,rgb(0x21405d),2);
            c.line(-40,426,1000,426,rgb(0x0c1b2c),1);
            for(int k=-1;k<53;++k)c.rect(k*20.f,426,1.2f,9,rgb(0x0b1b31));
            for(int k=-1;k<15;++k) {
                const float x=k*80.f;
                c.rect(x,454,19,108,rgb(0x091323));
                c.line(x,455,x+35,487,rgb(0x0b1424),6);
                c.rect(x+5,438,8,2,rgb(0xff9a52,.89f));
                c.glow(x+9,440,16,rgb(0xff7222,.29f));
            }
            Local mirror(c,960,0,0,-1,1);
            const auto shade=rgb(0x0a1426);
            wire(c,{-5,53},{244,-55},98,shade,3);
            wire(c,{-5,49},{221,-64},90,shade,1);
            wire(c,{-5,53},{198,-30},111,shade,1.2f);
            wire(c,{26,104},{157,145},42,shade,1.4f);
            wire(c,{26,104},{157,144},54,shade,1.25f);
            c.rect(-60,65,91,460,shade);
            c.rect(31,187,21,275,shade);
            truss(c,-28,149,7,15,shade);
            c.line(66,163,19,232,shade,6);
            c.line(66,163,19,232,rgb(0x273951),1.2f);
            c.line(26,98,73,148,shade,5);
            c.rect(-16,319,82,121,shade);
            c.line(46,198,46,305,rgb(0x304460),1.6f);
            c.rect(37,211,5,89,rgb(0x182b46));
            c.rect(33,176,15,14,rgb(0x243444));
            c.rect(-12,309,80,10,rgb(0x11243a));
            for(int i=0;i<3;++i)c.rect(16,330+9.f*i,42,4,rgb(0x1b3854));
            c.rect(46,316,17,2,rgb(0xff7948));
            c.glow(54,316,18,rgb(0xff6c24,.5f));
            beacon(c,72,150,t);
        }
        // Dust crosses the silhouette and disappears into the edge haze.
        for(int i=0;i<103;++i) {
            const float x=std::fmod(1040*rnd()+t*(7+14*rnd()),1040.f)-43;
            const float y=std::fmod(540*rnd()-t*(3+7*rnd()),540.f);
            const float f=.35f+.27f*std::cos(3*t+i);
            const auto color=rgb(i%8?0xaadaf1:0xffaf62,f);
            c.circle(x,y>0?y:y+540,.25f+rnd()*.86f,color);
        }
        c.glow(0,536,222,rgb(0x020619,.82f));
        c.glow(965,504,188,rgb(0x030820,.71f));
    }
};

constexpr auto ice=0x64eeffu, orange=0xff9040u, shell=0x101b2cu;

void hazardMarks(Canvas& c,float x,float y,int count,float height) {
    for (int i=0;i<count;++i) {
        const float u=x+i*height*1.42f;
        face(c,rgb(0xffad40),{{u,y},{u+height*.7f,y},{u+height*.04f,y+height},{u-height*.66f,y+height}});
    }
}

// A modular trim fits the top edge of long floor bodies. All details are
// drawn in object space and follow the slab, including its rotation.
void deck(Canvas& c,const Entity& e) {
    const float l=-.5f*e.w,r=.5f*e.w,y=-.5f*e.h;
    c.rect(l,y,e.w,17,rgb(0x0a1825));
    c.line(l,y,r,y,rgb(0x91dffe),2);
    c.line(l,y+3,r,y+3,rgb(0x325774),2);
    c.line(l,y+16,r,y+16,rgb(0x537695),1);
    int sections=std::clamp(int(e.w/111),1,48);
    float step=e.w/sections;
    for(int i=0;i<sections;++i) {
        float a=l+step*i;
        c.rect(a+2,y+5,step-4,8,rgb(0x1b3246));
        c.rect(a+6,y+6,step-12,5,rgb(0x07101b));
        if(i%3==0)hazardMarks(c,a+16,y+6,10,5);
        else {
            c.glow(a+.5f*step,y+8,27,rgb(ice,.26f));
            c.rect(a+step*.29f,y+7,step*.42f,3,rgb(0x40bcde));
            c.rect(a+step*.3f,y+7,step*.4f,1,rgb(0xdaffff));
        }
        for(float d:{9.f,step-9})c.circle(a+d,y+8.5f,1.5f,rgb(0x8ba9bf));
    }
}

void baseUnit(Canvas& c,float h) {
    if(h<49||h>280)return;
    Local local(c,0,0,0,1,h/114);
    const auto black=rgb(0x06101b),steel=rgb(0x375773),edge=rgb(0x6696ac);
    c.glow(0,83,82,rgb(0x0b253b,.78f));
    c.rect(-13,25,26,80,black,3);
    c.rect(-8,37,16,59,rgb(0x1c3347),4);
    c.rect(-2,34,4,57,rgb(0x4eebff));
    c.glow(0,71,36,rgb(ice,.47f));
    for(int side:{-1,1}){
        Local mirror(c,0,0,0,float(side),1);
        c.line(15,25,37,104,black,14);
        c.line(15,25,37,104,steel,8);
        c.line(14,25,36,104,edge,2);
        c.line(29,61,41,100,black,14);
        c.line(29,60,41,100,edge,7);
        c.line(31,71,39,100,rgb(0x162e42),10);
        c.circle(29,60,5,black);
        c.circle(29,60,3,edge);
        c.rect(7,37,11,50,black,4);
        c.line(10,40,10,80,edge,1);
        c.rect(8,45,7,27,steel);
        c.line(12,49,12,68,rgb(ice),2);
        face(c,black,{{0,82},{23,82},{40,95},{54,95},{64,107},{64,114},{0,114}});
        face(c,steel,{{0,85},{20,85},{39,99},{52,99},{59,106},{0,106}});
        face(c,rgb(0x15283c),{{0,88},{19,88},{33,100},{0,100}});
        c.line(21,87,35,98,edge,1);
        c.circle(49,103,2.6f,black);
        c.circle(49,103,1.35f,edge);
        c.line(23,109,57,109,edge,2);
        c.rect(46,109,12,2,rgb(ice));
    }
    c.rect(-23,92,46,20,black,3);
    c.outline(-22,93,44,18,steel,1,3);
    hazardMarks(c,-13,99,4,6);
}

bool forecastHit(const std::vector<Entity>& entities,const Entity& ball,Vec2 at,float r) {
    for(const auto& other:entities) {
        if(other.id==ball.id||other.rigid==Rigid::Off||!other.visible||screenSpace(other))continue;
        const auto d=at-Vec2{other.x,other.y};
        if(std::abs(d.x)+std::abs(d.y)>other.w+other.h+2*r)continue;
        if(other.shape==Shape::Ball){
            if(length(d)<=r+std::min(other.w,other.h)*.5f)return true;
        }else{
            const float a=other.angle*pi/180, co=std::cos(a),si=std::sin(a);
            const float u=std::max(0.f,std::abs(co*d.x+si*d.y)-other.w*.5f);
            const float v=std::max(0.f,std::abs(si*d.x-co*d.y)-other.h*.5f);
            if(u*u+v*v<=r*r)return true;
        }
    }
    return false;
}

void arc(Canvas& c,const Entity& e,const World& world,float acceleration) {
    if(!world.aiming || length(world.launchVelocity)<1)return;
    const Vec2 start{e.x,e.y};
    const float r=std::min(e.w,e.h)*.5f;
    Vec2 last=start;
    float along=0;
    for(int i=1;i<=360;++i) {
        float t=i/120.f;
        Vec2 p=start+world.launchVelocity*t+Vec2{0,.5f*acceleration*t*t};
        along+=length(p-last);
        if(forecastHit(world.entities,e,p,r)){
            c.glow(p.x,p.y,31,rgb(orange,.5f));
            c.ring(p.x,p.y,10,rgb(0xffdda2),1.5f);
            c.line(p.x-6,p.y,p.x+6,p.y,rgb(orange),1.4f);
            c.line(p.x,p.y-6,p.x,p.y+6,rgb(orange),1.4f);
            break;
        }
        if(along>17) {
            along-=17;
            const auto f=1.f-.64f*t/3;
            c.circle(p.x,p.y,3.55f*f,rgb(0x031326,.61f));
            c.circle(p.x,p.y,2.36f*f,rgb(0xe4fcff,f));
            c.glow(p.x,p.y,9,rgb(ice,f*.32f));
        }
        last=p;
    }
}

// Launch hardware is visual only. Its socket is fixed at the saved spawn,
// even while the projectile is being pulled or travelling through the level.
void launcher(Canvas& c,const Entity& e,const Scene& scene,const World* world,float t) {
    const Vec2 origin=world?world->anchor:Vec2{e.x,e.y};
    const bool active=!world||(!world->inFlight&&e.visible);
    const bool aim=world&&world->aiming;
    const Vec2 ball{e.x,e.y};
    const float pulse=.5f+.5f*std::cos(t*4);
    const auto tone=rgb(active?ice:0x517087);
    const float rim=std::max(32.f,e.w*.5f+11.f);
    const float factor=rim/33;
    Local moving(c,origin.x,origin.y);
    if(scene.industrial) {
        float below=10000;
        for(auto& b:scene.entities)if(b.rigid==Rigid::Static&&b.visible&&std::abs(origin.x-b.x)<b.w*.5f&&
          b.y-b.h*.5f>origin.y) below=std::min(below,b.y-b.h*.5f-origin.y);
        baseUnit(c,below);
    }
    if(aim) {
        auto v=ball-origin;
        if(length(v)>1) {
            Vec2 n=Vec2{-v.y,v.x}*(rim*.78f/length(v));
            for(const float side:{-1.f,1.f}) {
                auto a=n*side,b=v+a*.3f;
                c.line(a.x,a.y,b.x,b.y,rgb(0x012c51,.8f),6);
                c.line(a.x,a.y,b.x,b.y,rgb(0x22deff,.76f),3);
                c.line(a.x,a.y,b.x,b.y,rgb(0xd4fdff),1);
            }
        }
    }
    {
        const float angle=aim?std::atan2(world->launchVelocity.y,world->launchVelocity.x)*180/pi:-21;
        Local ring(c,0,0,angle,factor,factor);
        c.glow(0,0,94,alpha(tone,active?.20f+.11f*pulse:.06f));
        c.circle(0,0,35,rgb(0x071421));
        c.ring(0,0,31,rgb(0x36506e),5);
        c.ring(0,0,34,rgb(0x79abc2),1);
        c.ring(0,0,26,tone,1.5f);
        if(active)c.ring(0,0,39+4*pulse,alpha(tone,.45f-.34f*pulse),1.1f);
        for(int k=0;k<12;++k) {
            Local turn(c,0,0,30.f*k);
            c.line(-6,31,6,31,rgb(0x162d44),4);
            if(k%3)c.line(-5,31,5,31,tone,2.2f);
        }
        for(int side:{-1,1}) {
            Local mirror(c,0,0,0,1,float(side));
            face(c,rgb(shell),{{-18,22},{15,20},{34,16},{52,12},{46,27},{26,34},{-19,34}});
            face(c,rgb(0x5d819d),{{-14,26},{23,22},{48,16},{44,24},{24,31},{-15,31}});
            c.line(-13,25,30,21,rgb(0x8cb8d4),1.2f);
            c.line(9,25,44,18,rgb(shell),4.3f);
            c.line(10,25,43,18,tone,1.6f);
            c.circle(-7,28,3.5f,rgb(0x0d2234));
            c.circle(-7,28,1.7f,rgb(0xc0d6de));
            c.glow(43,18,18,alpha(tone,.46f));
        }
        c.circle(0,0,8,rgb(0x1c354a));
        c.ring(0,0,12,alpha(tone,.44f),1);
        c.circle(0,0,3,tone);
    }
    if(aim) {
        float pull=saturate(length(origin-ball)*.01f);
        c.rect(-46,-64,92,14,rgb(0x081326,.9f),4);
        for(int i=0;i<14;++i)
            c.rect(-41.f+i*6,-60,4,6,rgb((i+.5f)/14>pull?0x294257:i>=12?orange:ice),.8f);
    }
}

// Particle position, velocity and lifetime belong to simulation. Only
// visual falloff and sprite assembly run in the renderer.
void particles(Canvas& c,const World& world) {
    for(int pass:{0,1}) for(auto& p:world.particles) {
        if(p.life<=0 || (pass==0)!=(p.kind==2||p.kind==5))continue;
        const float f=saturate(p.life/std::max(.001f,p.duration));
        const float age=1-f,r=p.size,x=p.pos.x,y=p.pos.y;
        const auto tint=rgb(p.color);
        switch(p.kind) {
        case 0: {
            const Vec2 end=p.pos-p.vel*(.028f+.029f*f);
            c.line(x,y,end.x,end.y,alpha(tint,.26f*f),r*2.8f);
            c.line(x,y,end.x,end.y,alpha(tint,f),r);
            c.circle(x,y,r*.72f,rgb(0xfff7d0,f));
            break;
        }
        case 1: {
            c.glow(x,y,r*(2.4f+2*f),alpha(tint,f*.77f));
            c.circle(x,y,r*f,mix(alpha(tint,.72f*f),0xffeba8,f*f));
            c.glow(x,y,r*1.65f,rgb(0xffed9f,f*f));
            c.circle(x,y,r*.67f*f*f,rgb(0xfffbde,f));
            break;
        }
        case 2: {
            const float opacity=saturate(age*7)*f;
            c.glow(x,y,r*(2.7f-f),alpha(tint,.87f*opacity));
            c.glow(x,y-r*.45f,r,alpha(mix(tint,0x9aabba,.33f),opacity*.48f));
            break;
        }
        case 3: {
            const float wave=(1-f*f*f)*r,fade=f*f;
            c.glow(x,y,r*.98f,alpha(tint,fade*.94f));
            c.ring(x,y,wave,rgb(0xff8b38,fade*.32f),22*fade);
            c.ring(x,y,wave,rgb(0xffe199,.94f*fade),4*f+.8f);
            c.ring(x,y,wave+6,rgb(0xfff9ca,fade),1.15f);
            c.ring(x,y,wave*.69f,rgb(0xffd692,fade*.68f),1.25f);
            c.ellipse(x,y,wave*1.22f,wave*.29f,alpha(tint,fade*.72f),2*f);
            for(int i=0;i<17;++i) {
                Local ray(c,x,y,360.f*i/17);
                float a=wave*(.54f+.041f*(i%6));
                c.line(a,0,wave+17*(i%4),0,rgb(0xffdf96,fade*.68f),.85f);
            }
            c.glow(x,y,r*.62f,rgb(0xfff8cc,fade));
            c.circle(x,y,r*.23f*fade,rgb(0xffffff,fade));
            break;
        }
        case 4:{
            Local bit(c,x,y,age*564+x*2);
            c.rect(-r,-r*.51f,r*2,r,alpha(mix(tint,0x0e1221,.66f),saturate(f*4)),.5f);
            c.line(-r,-r*.51f,r,-r*.51f,alpha(tint,f),1);
            break;
        }
        case 5:
            c.glow(x,y,r*3,alpha(tint,.73f*f));
            c.circle(x,y,r*f,alpha(mix(tint,0xffffff,.48f),f*.87f));
            break;
        }
    }
}

void debugShapes(Canvas& c,const std::vector<Entity>& objects,const World* world) {
    for(auto& e:objects) {
        if(!e.visible||screenSpace(e)||e.rigid==Rigid::Off)continue;
        auto col=rgb(e.rigid==Rigid::Static?0x70bfff:0x79ffb6);
        if(e.explosive)c.ring(e.x,e.y,e.radius,rgb(orange,.6f),1.25f);
        {
            Local frame(c,e.x,e.y,e.angle);
            if(e.shape==Shape::Ball)c.ring(0,0,std::min(e.w,e.h)*.5f,col,1.65f);
            else c.outline(-e.w*.5f,-e.h*.5f,e.w,e.h,col,1.65f);
            c.line(-5,0,5,0,col,1.6f);
            c.line(0,-5,0,5,col,1.6f);
        }
        if(e.vx*e.vx+e.vy*e.vy>4)c.line(e.x,e.y,e.x+.09f*e.vx,e.y+.09f*e.vy,col,2);
    }
    if(!world)return;
    for(auto& contact:world->contacts) {
        Vec2 p=contact.pos,n=contact.normal;
        Vec2 q=p+n*(15.f+std::min(35.f,contact.impulse*.04f));
        c.line(p.x,p.y,q.x,q.y,rgb(0xffcf58),1.8f);
        c.circle(p.x,p.y,3.5f,rgb(0xff542f));
        c.circle(p.x,p.y,1.9f,rgb(0xffedd4));
    }
}

void rangeHud(Canvas& c,const Project& p,const Scene& scene,const World* world) {
    const float s=std::min(p.width/960.f,p.height/540.f);
    const float w=p.width/s,h=p.height/s;
    Local frame(c,0,0,0,s,s);
    const int goal=scene.goal;
    const int score=world?world->score:0;
    const int count=scene.ammo>0?std::max(0,scene.ammo-(world?world->shots:0)):-1;
    auto plate=[&](float x,unsigned accent){
        c.rect(x,15,158,39,rgb(0x050f22,.86f),7);
        c.outline(x,15,158,39,rgb(accent,.38f),1,7);
        c.rect(x+13,22,2,25,rgb(accent),1);
    };
    if(goal>0) {
        plate(21,orange);
        c.ring(57,34,10,rgb(orange),2);
        c.circle(57,34,4,rgb(orange));
        c.glow(57,34,16,rgb(orange,.4f));
        c.text(L"目标",76,15,44,39,15,rgb(0xd5e1ee),Align::Left,true);
        c.text(std::to_wstring(score)+L" / "+std::to_wstring(goal),113,15,55,39,17,rgb(0xffdb9d),Align::Right,true);
    }
    const bool hasPad=std::any_of(scene.entities.begin(),scene.entities.end(),[](const auto& e){return e.launcher;});
    if(!hasPad)return;
    const float x=w-179;
    plate(x,ice);
    c.text(L"弹药",x+28,15,44,39,15,rgb(0xd5e1ee),Align::Left,true);
    if(scene.ammo>0&&scene.ammo<=5) {
        const float stride=scene.ammo==5?15.f:18.f;
        for(int j=0;j<scene.ammo;++j){
            float a=x+139-(scene.ammo-1-j)*stride;
            c.ring(a,34,6,rgb(j<count?ice:0x304760),1.25f);
            if(j<count) {
                c.circle(a,34,4,rgb(ice));
                c.circle(a-1,33,1.6f,rgb(0xffffff));
                c.glow(a,34,12,rgb(ice,.45f));
            }
        }
    } else c.text(count<0?L"∞":std::to_wstring(count),x+76,15,62,39,18,rgb(ice),Align::Right,true);
    const bool flying=world&&world->inFlight;
    auto tip=flying?L"空格  回收弹体      /      R  重新开始":L"向后拖动能量球，松开发射      /      R  重新开始";
    c.rect(w*.5f-198,h-40,396,33,rgb(0x061324,.94f),7);
    c.outline(w*.5f-198,h-40,396,33,rgb(0x51758e,.82f),1,7);
    c.text(tip,w*.5f-198,h-40,396,33,15,rgb(0xc8e6fa),Align::Center,true);
}

void castShadow(Canvas& c,const Entity& e) {
    if(!e.visible||e.rigid==Rigid::Off||screenSpace(e))return;
    Local frame(c,e.x+3,e.y+5,e.angle);
    if(e.shape==Shape::Ball)c.circle(0,0,std::min(e.w,e.h)*.51f,rgb(0x020812,.47f));
    else c.rect(-e.w*.5f-1,-e.h*.5f-1,e.w+2,e.h+2,rgb(0x020812,.50f),2);
}

bool shaded(Canvas& c,const Entity& e,float time) {
    if(e.surface==Surface::Flat || (e.shape!=Shape::Box&&e.shape!=Shape::Ball))return false;
    if(e.surface==Surface::Plasma || e.surface==Surface::Reactor || e.surface==Surface::Glass) {
        const float r=std::min(e.w,e.h);
        const float k=e.surface==Surface::Glass?.18f:.63f;
        const float pulse=.92f+.08f*std::cos(time*4.4f);
        const auto color=rgb(e.color,saturate(k*e.emission*pulse));
        c.glow(e.x,e.y,r*1.62f,color);
        c.glow(e.x,e.y,r*.92f,color);
    }
    Local frame(c,e.x,e.y,e.angle);
    if(!c.material(-e.w*.5f,-e.h*.5f,e.w,e.h,static_cast<unsigned>(e.surface),e.color,
                   e.shape==Shape::Ball,time,e.emission,e.roughness,e.shader))return false;
    return true;
}

struct Texture {
    std::uint64_t id{};
    std::string bytes;
};

} // namespace

struct Stage::Impl {
    SceneStream stream{StreamBudget{.borrowMapped=true}};
    Sky sky;
    Cosmos cosmos;
    Foundry foundry;
    Feedback feedback;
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

    void entity(Canvas& c, const Entity& e, const Scene& scene, const World* world, float time,
                const Project& visuals) const {
        if (!e.visible || !(e.w > 0 && e.h > 0)) return;
        if (e.shape==Shape::Label || e.shape==Shape::Panel || e.shape==Shape::Button) {
            widget(c,e,scene,world,time);
            return;
        }
        if(shaded(c,e,time)) {
            if(scene.industrial&&e.rigid==Rigid::Static&&e.shape==Shape::Box&&e.w>=500&&e.h>=18) {
                Local framing(c,e.x,e.y,e.angle);
                deck(c,e);
            }
            return;
        }
        Local frame(c,e.x,e.y,e.angle,e.w * .01f,e.h * .01f);
        if (e.shape == Shape::Sprite) {
            auto it = images.find(e.image);
            const auto* image=visuals.asset(e.image);
            const std::string_view pixels=image ? image->payload()
                : it==images.end() ? std::string_view{} : std::string_view(it->second.bytes);
            if (it == images.end() || pixels.empty()) {
                c.outline(-49,-49,98,98,rgb(0xff6794),2);
                c.line(-49,-49,49,49,rgb(0xff6794),2);
                c.line(-49,49,49,-49,rgb(0xff6794),2);
            } else {
                const auto& img = it->second;
                c.sprite(ImageView{img.id,pixels},-50,-50,100,100,e.color);
            }
        } else {
            if (scene.cinematic && scene.stars && e.shape==Shape::Ship) plume(c,rgb(e.color),time);
            shape(c,e,time + e.id * .26f);
        }
    }
};

Stage::Stage() : impl_(std::make_unique<Impl>()) {}
Stage::~Stage() = default;

bool Stage::tryAdopt(Stage& prepared) {
    if(this==&prepared)return false;
    const auto state=prepared.streaming();
    if(state.pending||!state.readyBytes||state.prefetchFailures)return false;
    if(releasing_.valid()){
        if(releasing_.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
        releasing_.get();
    }
    impl_.swap(prepared.impl_);
    releasing_=prepared.impl_->stream.unloadAsync();
    return true;
}

void Stage::load(const Project& project) {
    stop();
    impl_->feedback.reset();
    impl_->stream.reset(project);
    // A timeline preview can use a scene-only document without any assets.
    // Retain its authored sprite fallbacks, but never duplicate 3D maps.
    auto sprite=[](const Scene& scene,const std::string& name) {
        return std::any_of(scene.entities.begin(),scene.entities.end(),
            [&](const Entity& e){return e.image==name;});
    };
    auto old = std::move(impl_->images);
    impl_->images.clear();
    impl_->audio.clear();
    for (const auto& asset : project.assets) {
        if (asset.kind == Kind::Image) {
            auto it = old.find(asset.name);
            if (it != old.end() && it->second.bytes == asset.data) {
                impl_->images.emplace(asset.name, std::move(it->second));
            } else {
                bool fallback=!asset.data.empty() && (sprite(project,asset.name) ||
                    std::any_of(project.scenes.begin(),project.scenes.end(),
                        [&](const Scene& scene){return sprite(scene,asset.name);}));
                impl_->images.emplace(asset.name, Texture{nextId(),fallback?asset.data:std::string{}});
            }
        } else if (asset.kind == Kind::Audio) {
            impl_->audio.emplace(asset.name,decode(asset.data));
        }
    }
}

bool Stage::beginLoad(const Project& project,int sceneId) {
    const auto* scene=project.scene(sceneId);
    return scene&&impl_->stream.beginLoad(project,*scene);
}

StreamProfile Stage::streaming() const { return impl_->stream.profile(); }

#include "expedition_hud.inl"

void Stage::draw(Canvas& canvas, const Project& p, const World* world, float time, bool debug, bool preview) {
    if (p.width<=0 || p.height<=0) return;
    const auto* active=world?p.scene(world->sceneId):&p;
    if(!active) return;
    const Scene& scene=*active;
    const auto& entities=world?world->entities:scene.entities;
    const Vec2 half{p.width*.5f,p.height*.5f};
    const Vec2 center=world?cameraCenter(scene,p.width,p.height,entities):half;
    const float zoom=world?scene.zoom:1;
    // The static editor preview owns its prepared terrain and lists all authored objects.
    const Project& visuals=world&&!preview ? impl_->stream.view(p,scene,world->space,world->space.camera.target) : p;
    if(scene.space.enabled) canvas.spatial(visuals,world&&world->space.enabled?world->space:scene.space,time);
    else if (scene.industrial) impl_->foundry.draw(canvas,p,time,center-half);
    else if (scene.stars && scene.cinematic) impl_->cosmos.draw(canvas,p,scene,time,center-half);
    else if(scene.stars) impl_->sky.draw(canvas,p,scene.background,time);
    else canvas.rect(0,0,float(p.width),float(p.height),rgb(scene.background));

    auto& fx=impl_->feedback;
    const bool cinematic=world && scene.stars && scene.cinematic && !scene.industrial;
    if(cinematic) fx.sample(*world);
    else fx.reset();
    auto drawLayer=[&](bool ui) {
        for (const auto& e:entities) {
            if (!e.visible || screenSpace(e)!=ui) continue;
            if(e.motion==Motion::None) impl_->entity(canvas,e,scene,world,time,visuals);
            else impl_->entity(canvas,pose(e,time),scene,world,time,visuals);
        }
    };
    // Only world entities inherit the camera. The editing canvas stays at
    // identity, and the same screen-space pass handles UI in every viewport.
    {
        auto offset=toScreen({},center,zoom,p.width,p.height);
        if(world&&world->shake>0)
            offset+=Vec2{std::sin(137*time),std::cos(171*time)}*(5.f*saturate(world->shake));
        Local camera(canvas,offset.x,offset.y,0,zoom,zoom);
        const Entity* shot=nullptr;
        for(const auto& e:entities) {
            castShadow(canvas,e);
            if(e.launcher&&!screenSpace(e)&&!shot)shot=&e;
        }
        if(shot)launcher(canvas,*shot,scene,world,time);
        drawLayer(false);
        if(cinematic) fx.draw(canvas);
        if(world){
            particles(canvas,*world);
            if(shot&&world->aiming)arc(canvas,*shot,*world,scene.acceleration+shot->gravity);
        }
        if(debug)debugShapes(canvas,entities,world);
    }
    if(cinematic) fx.alert(canvas,float(p.width),float(p.height));
    if(scene.hud&&scene.space.enabled&&scene.space.adventure)expeditionHud(canvas,p,scene,world,debug);
    else if(scene.hud&&scene.space.enabled&&!scene.space.scripted){
        auto& c=canvas;
        float k=std::min(p.width/960.f,p.height/540.f);
        Local frame(c,0,0,0,k,k);
        float width=p.width/k,height=p.height/k;
        auto ink=rgb(0x0a2137,.86f),accent=rgb(0x85fff0);
        c.rect(20,18,196,44,ink,12);
        c.rect(32,31,4,18,accent,2);
        c.text(wide(scene.sceneName),44,18,165,44,18,rgb(0xfcfcff),Align::Left,true);
        const auto score=world?world->score:0;
        c.rect(width-162,18,142,44,ink,12);
        {Local icon(c,width-136,40,0,.27f,.27f);gem(c,rgb(0xffbf39),time*60);}
        c.text(std::to_wstring(score)+L"   /   "+std::to_wstring(scene.goal),width-116,18,90,44,20,
            score>=scene.goal?accent:rgb(0xffe7ab),Align::Center,true);
        bool hint=world&&world->messageClock>0;
        std::wstring tip=hint?wide(world->hint):score>=scene.goal?L"星门已开启    ·    进入光环":
            L"W A S D   移动       /       空格   跳跃";
        if(world&&world->finishClock>0)tip=world->success?L"穿越星门":L"偏离航道";
        c.rect(width*.5f-166,height-55,332,36,ink,18);
        c.text(tip,width*.5f-158,height-55,316,36,15,hint?accent:rgb(0xf0fbff),Align::Center,true);
    }else if(scene.hud&&scene.industrial)rangeHud(canvas,p,scene,world);
    else if(world&&scene.hud&&!scene.space.scripted)hud(canvas,p,scene,*world);
    if(!world||!world->atlas)drawLayer(true);
    if(!world) return;
    for(const auto& item:world->overlay) if(item.visible){
        const auto ink=rgb(item.color,item.alpha);
        if(item.panel)canvas.rect(item.x,item.y,item.w,item.h,ink,item.radius);
        else canvas.text(wide(item.text),item.x,item.y,item.w,item.h,item.size,ink,
            item.align==1?Align::Center:item.align==2?Align::Right:Align::Left,item.bold);
    }
    if(!world->expedition.player&&world->journal.available&&scene.sceneId==p.entry){
        canvas.rect(p.width-232.f,p.height-58.f,209,37,rgb(0x0b1927,.92f),8);
        canvas.text(L"C    继续上次旅程",p.width-229.f,p.height-58.f,203,37,15,rgb(0x7eecd3),Align::Center,true);
    }
    if(!world->expedition.player&&world->journal.noticeTime>0){
        canvas.rect(p.width-265.f,18,246,37,rgb(0x0b1927,.92f),8);
        canvas.text(wide(world->journal.notice),p.width-262.f,18,240,37,14,rgb(0xffcf78),Align::Center,true);
    }
    if((!world->space.enabled||world->space.scripted)&&world->messageClock>0&&!world->hint.empty()){
        float width=std::min(600.f,float(p.width)-40.f);
        float left=(p.width-width)*.5f;
        canvas.rect(left,p.height-105.f,width,48,rgb(0x0c1b30,.91f),10);
        canvas.text(wide(world->hint),left+10,p.height-105.f,width-20,48,20,rgb(0xffdd7c),Align::Center,true);
    }
    if(world->phase!=Phase::Playing) result(canvas,p,world->phase);
    else if(!p.scenes.empty() && time<.25f) {
        const float fade=saturate(1-4*time);
        canvas.rect(0,0,float(p.width),float(p.height),rgb(0x04091f,fade*fade*.87f));
    }
}

void Stage::play(std::string_view asset) {
    if (auto it = impl_->audio.find(asset); it != impl_->audio.end()) impl_->play(it->second);
}

void Stage::stop() { impl_->stop(); }

} // namespace fuya::studio
