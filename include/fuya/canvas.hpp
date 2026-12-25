#pragma once

#include <memory>
#include <string_view>

namespace fuya {

struct Color {
    float r, g, b, a = 1.f; // Straight (unpremultiplied) channels in [0, 1].
};

enum class Align { Left, Center, Right };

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

    // Replaces the current transform. Screen = logical * scale + offset.
    void transform(float scale, float dx, float dy);
    void clip(float x, float y, float w, float h);
    void unclip();

    void rect(float x, float y, float w, float h, Color c, float radius = 0);
    void outline(float x, float y, float w, float h, Color c, float weight = 1, float radius = 0);
    void line(float x1, float y1, float x2, float y2, Color c, float weight = 1);
    void circle(float x, float y, float radius, Color c);
    void ring(float x, float y, float radius, Color c, float weight = 1);
    void ellipse(float x, float y, float rx, float ry, Color c, float weight = 1, float degrees = 0);
    void glow(float x, float y, float radius, Color center);
    void text(std::wstring_view s, float x, float y, float w, float h, float size, Color c,
              Align align = Align::Left, bool bold = false);

    // Synchronous capture of the current frame, before end(). Requires COM.
    void savePng(std::wstring_view path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fuya
