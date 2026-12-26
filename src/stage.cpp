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

struct Texture {
    std::uint64_t id{};
    std::string bytes;
};

} // namespace

struct Stage::Impl {
    Sky sky;
    Cosmos cosmos;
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

    void entity(Canvas& c, const Entity& e, const Scene& scene, const World* world, float time) const {
        if (!e.visible || !(e.w > 0 && e.h > 0)) return;
        if (e.shape==Shape::Label || e.shape==Shape::Panel || e.shape==Shape::Button) {
            widget(c,e,scene,world,time);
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
            if (scene.cinematic && scene.stars && e.shape==Shape::Ship) plume(c,rgb(e.color),time);
            shape(c,e,time + e.id * .26f);
        }
    }
};

Stage::Stage() : impl_(std::make_unique<Impl>()) {}
Stage::~Stage() = default;

void Stage::load(const Project& project) {
    stop();
    impl_->feedback.reset();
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

void Stage::draw(Canvas& canvas, const Project& p, const World* world, float time) {
    if (p.width<=0 || p.height<=0) return;
    const auto* active=world?p.scene(world->sceneId):&p;
    if(!active) return;
    const Scene& scene=*active;
    const auto& entities=world?world->entities:scene.entities;
    const Vec2 half{p.width*.5f,p.height*.5f};
    const Vec2 center=world?cameraCenter(scene,p.width,p.height,entities):half;
    const float zoom=world?scene.zoom:1;
    if (scene.stars && scene.cinematic) impl_->cosmos.draw(canvas,p,scene,time,center-half);
    else if(scene.stars) impl_->sky.draw(canvas,p,scene.background,time);
    else canvas.rect(0,0,float(p.width),float(p.height),rgb(scene.background));

    auto& fx=impl_->feedback;
    const bool cinematic=world && scene.stars && scene.cinematic;
    if(cinematic) fx.sample(*world);
    else fx.reset();
    auto drawLayer=[&](bool ui) {
        for (const auto& e:entities) {
            if (!e.visible || screenSpace(e)!=ui) continue;
            if(e.motion==Motion::None) impl_->entity(canvas,e,scene,world,time);
            else impl_->entity(canvas,pose(e,time),scene,world,time);
        }
    };
    // Only world entities inherit the camera. The editing canvas stays at
    // identity, and the same screen-space pass handles UI in every viewport.
    {
        const auto offset=toScreen({},center,zoom,p.width,p.height);
        Local camera(canvas,offset.x,offset.y,0,zoom,zoom);
        drawLayer(false);
        if(cinematic) fx.draw(canvas);
    }
    if(cinematic) fx.alert(canvas,float(p.width),float(p.height));
    if(world && scene.hud) hud(canvas,p,scene,*world);
    drawLayer(true);
    if(!world) return;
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
