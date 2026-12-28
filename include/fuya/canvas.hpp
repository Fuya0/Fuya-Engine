#pragma once

#include "fuya/core.hpp"

#include <cstdint>
#include <memory>
#include <functional>
#include <span>
#include <string_view>
#include <string>

namespace fuya {
namespace studio { struct Project; struct Space; }

// GPU queue intervals, in milliseconds. A negative duration denotes no
// measurement, never a zero-duration draw. Results arrive asynchronously.
enum class GpuStatus { Disabled, Pending, Valid, Disjoint, Busy, Unsupported, Software };
struct GpuTiming {
    std::uint64_t frame{};
    float totalMs{-1}, viewMs{-1}, spatialMs{-1}, uiMs{-1};
    unsigned triangles{},draws{},passes{};
    GpuStatus status{GpuStatus::Disabled};
    // Packed instance records submitted across all views. Shared geometry
    // submitted to both sun and eye is counted only once per view.
    unsigned instances{},cachedInstances{},instanceBytes{},postPasses{};
    unsigned terrainPages{},pageUploads{},pageReleases{},terrainBytes{},pageDraws{};
    unsigned temporalViews{},historyFrames{};
    unsigned giBounces{},traceRays{},traceTriangles{},traceNodes{};
    unsigned shadowCascades{},shadowDraws{},probeCount{},fogSteps{};
    // Geometry transfer bytes this frame; texture payload bytes resident.
    unsigned clusterVisible{},clusterCulled{},clusterResident{},clusterUploads{},clusterFallbacks{},clusterBytes{};
    unsigned virtualPages{},virtualUploads{},virtualMisses{},virtualBytes{};
};

struct Color {
    float r, g, b, a = 1.f; // Straight (unpremultiplied) channels in [0, 1].
};

struct SpriteRect {
    float x{}, y{}, w{}, h{}; // Source pixels. An empty rectangle selects the entire image.
};

enum class Align { Left, Center, Right };

// An immutable in-memory texture. Change id whenever the data changes.
// Dimensions of zero indicate encoded PNG, otherwise supply premultiplied BGRA8.
struct ImageView {
    std::uint64_t id;
    std::string_view data;
    unsigned width{}, height{};
};

// Single-threaded canvas. Dimensions passed to open/resize are client pixels.
// Each successful begin() starts in pixel coordinates and requires one end().
class Canvas {
public:
    Canvas();
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    void open(void* hwnd, int width, int height);
    void resize(int width, int height);
    bool begin(Color clear);
    void end(bool vsync);
    bool software() const;
    bool d3d12() const;
    bool dxrSupported() const; // Advertised tier on the selected device.
    bool dxrActive() const;    // DXR-generated probe hits used this frame.
    bool computeRays() const;  // Hits from the D3D12 compute traversal.
    bool rayReuse() const;     // At least one viewport reused all its hits.
    void profileGpu(bool enable);
    GpuTiming gpuTiming() const;
    std::span<const GpuTiming> resolvedTimings() const;
    unsigned skinnedInstances() const;
    unsigned texturedDraws() const;
    unsigned activeLights() const;
    void spatial(const studio::Project&, const studio::Space&, float time, int selected=0);

    // Optional D3D11 editor interop. All native handles are borrowed for one frame.
    // Layers remain available until resized or the device is replaced.
    void* device() const;
    void* renderLayer(unsigned slot, unsigned width, unsigned height, Color clear,
                      const std::function<void()>& draw);
    void overlay(const std::function<void()>& draw);

    // Replaces the current transform. Screen = logical * scale + offset.
    void transform(float scale, float dx, float dy);
    // Compose local coordinates with the existing viewport, then restore it.
    void pushTransform(float x, float y, float degrees = 0, float sx = 1, float sy = 1);
    void popTransform();
    void clip(float x, float y, float w, float h);
    void unclip();

    void rect(float x, float y, float w, float h, Color c, float radius = 0);
    void outline(float x, float y, float w, float h, Color c, float weight = 1, float radius = 0);
    void line(float x1, float y1, float x2, float y2, Color c, float weight = 1);
    void circle(float x, float y, float radius, Color c);
    void ring(float x, float y, float radius, Color c, float weight = 1);
    void ellipse(float x, float y, float rx, float ry, Color c, float weight = 1, float degrees = 0);
    void glow(float x, float y, float radius, Color center);
    // Paths use logical points. Strokes have rounded caps, fills close automatically.
    void path(std::span<const Vec2> points, Color color, float thickness = 1);
    void fillPath(std::span<const Vec2> points, Color color);

    // Requires COM. A filename identifies a cached texture for this device.
    // Destination is top-left plus size. Positive degrees rotate clockwise about its center.
    void sprite(std::wstring_view path, float x, float y, float w, float h,
                float degrees = 0, float opacity = 1, SpriteRect src = {});

    void sprite(ImageView image, float x, float y, float w, float h, unsigned tint = 0xffffff);
    void text(std::wstring_view s, float x, float y, float w, float h, float size, Color c,
              Align align = Align::Left, bool bold = false);

    // Draw a premultiplied HLSL pass in the current transform and clip.
    // 1 alloy, 2 plasma, 3 reactor, 4 glass. On failure nothing is drawn,
    // so a host can use its regular shape renderer on unsupported devices.
    bool material(float x, float y, float w, float h, unsigned shader, unsigned rgb,
                  bool circle, float time, float emission, float roughness,
                  std::string_view expression = {});
    static bool validateShader(std::string_view expression, std::string& error);

    // Synchronous capture of the current frame, before end(). Requires COM.
    void savePng(std::wstring_view path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fuya
