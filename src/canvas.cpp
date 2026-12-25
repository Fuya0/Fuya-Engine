#include "fuya/canvas.hpp"

#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_5.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace fuya {
namespace {

using Microsoft::WRL::ComPtr;

struct GraphicsError : std::runtime_error {
    HRESULT code;

    GraphicsError(const char* operation, HRESULT result)
        : std::runtime_error(describe(operation, result)), code(result) {}

    static std::string describe(const char* operation, HRESULT result) {
        char hex[16]{};
        std::snprintf(hex, sizeof(hex), "0x%08lX", static_cast<unsigned long>(result));
        return std::string(operation) + " failed (" + hex + ")";
    }
};

void check(HRESULT hr, const char* operation) {
    if (FAILED(hr)) throw GraphicsError(operation, hr);
}

bool deviceLost(HRESULT hr) {
    return hr == D2DERR_RECREATE_TARGET || hr == DXGI_ERROR_DEVICE_REMOVED ||
           hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
           hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}

D2D1_COLOR_F rgba(Color c) {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

// Layouts are independent of the graphics device. Retain frequently repeated UI
// labels across frames and resizes, but bound the cost of constantly changing HUDs.
class Labels {
    struct Entry {
        std::wstring value;
        float w{}, h{}, size{};
        Align align{};
        bool bold{};
        ComPtr<IDWriteTextLayout> layout;
    };

    ComPtr<IDWriteFactory> factory_;
    ComPtr<IDWriteTextFormat> format_;
    std::array<Entry, 128> cache_{};
    size_t next_{};

public:
    Labels() {
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                  reinterpret_cast<IUnknown**>(factory_.GetAddressOf())),
              "DWriteCreateFactory");
        check(factory_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         16.f, L"zh-CN", &format_), "DirectWrite CreateTextFormat");
        check(format_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER), "Vertical alignment");
        check(format_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP), "Disable word wrapping");
    }

    IDWriteTextLayout* get(std::wstring_view s, float w, float h, float size, Align align, bool bold) {
        for (const auto& e : cache_) {
            if (e.w == w && e.h == h && e.size == size && e.align == align &&
                e.bold == bold && e.value == s) return e.layout.Get();
        }
        const DWRITE_TEXT_RANGE range{0, static_cast<UINT32>(s.size())};
        ComPtr<IDWriteTextLayout> layout;
        check(factory_->CreateTextLayout(s.data(), range.length, format_.Get(), w, h, &layout),
              "DirectWrite CreateTextLayout");
        check(layout->SetFontSize(size, range), "DirectWrite SetFontSize");
        if (bold) check(layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range), "DirectWrite SetFontWeight");
        auto alignment = DWRITE_TEXT_ALIGNMENT_LEADING;
        if (align == Align::Center) alignment = DWRITE_TEXT_ALIGNMENT_CENTER;
        if (align == Align::Right) alignment = DWRITE_TEXT_ALIGNMENT_TRAILING;
        check(layout->SetTextAlignment(alignment), "Horizontal alignment");
        auto& slot = cache_[next_++ % cache_.size()];
        slot = {std::wstring(s), w, h, size, align, bold, std::move(layout)};
        return slot.layout.Get();
    }
};

struct Halo {
    unsigned rgb{};
    ComPtr<ID2D1RadialGradientBrush> brush;
};

// All references to the swap chain and device-dependent art live together.
// A lost device can be replaced without invalidating gameplay or text layouts.
struct Surface {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID2D1DeviceContext> painter;
    ComPtr<ID2D1SolidColorBrush> solid;
    std::array<Halo, 64> halos{};
    size_t nextHalo{};
    UINT width{}, height{};
    UINT flags{};
    bool software{};

    Surface(HWND window, UINT w, UINT h, D3D_DRIVER_TYPE driver) {
        software = driver == D3D_DRIVER_TYPE_WARP;
        check(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &immediate),
              software ? "D3D11CreateDevice (WARP)" : "D3D11CreateDevice (GPU)");

        ComPtr<IDXGIDevice1> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        check(device.As(&dxgi), "Query IDXGIDevice1");
        check(dxgi->SetMaximumFrameLatency(1), "DXGI SetMaximumFrameLatency");
        check(dxgi->GetAdapter(&adapter), "DXGI GetAdapter");
        check(adapter->GetParent(IID_PPV_ARGS(&factory)), "Query DXGI factory");

        ComPtr<ID2D1Factory1> d2d;
        ComPtr<ID2D1Device> graphics;
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()),
              "D2D1CreateFactory");
        check(d2d->CreateDevice(dxgi.Get(), &graphics), "Direct2D CreateDevice");
        check(graphics->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &painter),
              "Direct2D CreateDeviceContext");
        painter->SetDpi(96.f, 96.f);
        painter->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        check(painter->CreateSolidColorBrush(D2D1::ColorF(0.f, 0.f, 0.f), &solid),
              "Direct2D CreateSolidColorBrush");

        ComPtr<IDXGIFactory5> modern;
        BOOL tearing = FALSE;
        if (SUCCEEDED(factory.As(&modern)) &&
            SUCCEEDED(modern->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                   &tearing, sizeof(tearing))) && tearing) {
            flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = w;
        desc.Height = h;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = flags;
        check(factory->CreateSwapChainForHwnd(device.Get(), window, &desc, nullptr, nullptr, &chain),
              "DXGI CreateSwapChainForHwnd");
        check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "DXGI MakeWindowAssociation");
        bind(w, h);
    }

    void bind(UINT w, UINT h) {
        ComPtr<IDXGISurface> back;
        ComPtr<ID2D1Bitmap1> target;
        check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "DXGI GetBuffer");
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.f, 96.f);
        check(painter->CreateBitmapFromDxgiSurface(back.Get(), &props, &target),
              "Direct2D CreateBitmapFromDxgiSurface");
        painter->SetTarget(target.Get());
        width = w;
        height = h;
    }

    void resize(UINT w, UINT h) {
        if (w == width && h == height) return;
        // DXGI requires every previous back-buffer reference to be released.
        painter->SetTarget(nullptr);
        immediate->ClearState();
        immediate->Flush();
        check(chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, flags), "DXGI ResizeBuffers");
        bind(w, h);
    }

    void present(bool vsync) {
        const UINT options = !vsync && flags ? DXGI_PRESENT_ALLOW_TEARING : 0;
        check(chain->Present(vsync ? 1 : 0, options), "DXGI Present");
    }

    ID2D1SolidColorBrush* color(Color c) {
        solid->SetColor(rgba(c));
        return solid.Get();
    }

    ID2D1RadialGradientBrush* halo(Color c) {
        // Alpha and radius vary per particle. Only hue affects gradient stops.
        const auto byte = [](float x) { return static_cast<unsigned>(std::clamp(x, 0.f, 1.f) * 255.f + .5f); };
        const unsigned rgb = (byte(c.r) << 16) | (byte(c.g) << 8) | byte(c.b);
        for (const auto& e : halos) {
            if (e.brush && e.rgb == rgb) return e.brush.Get();
        }
        const D2D1_GRADIENT_STOP stops[] = {
            {0.f, D2D1::ColorF(rgb, 1.f)}, {.25f, D2D1::ColorF(rgb, .68f)},
            {.6f, D2D1::ColorF(rgb, .19f)}, {1.f, D2D1::ColorF(rgb, 0.f)}
        };
        ComPtr<ID2D1GradientStopCollection> gradient;
        check(painter->CreateGradientStopCollection(stops, 4, &gradient),
              "Direct2D CreateGradientStopCollection");
        auto& e = halos[nextHalo++ % halos.size()];
        check(painter->CreateRadialGradientBrush(
                  D2D1::RadialGradientBrushProperties({0.f, 0.f}, {0.f, 0.f}, 1.f, 1.f),
                  gradient.Get(), e.brush.ReleaseAndGetAddressOf()), "Direct2D CreateRadialGradientBrush");
        e.rgb = rgb;
        return e.brush.Get();
    }

    void capture(std::wstring_view path);
};

void Surface::capture(std::wstring_view path) {
    check(painter->Flush(), "Direct2D Flush for PNG capture");
    ComPtr<ID3D11Texture2D> source, staging;
    check(chain->GetBuffer(0, IID_PPV_ARGS(&source)), "DXGI GetBuffer for PNG capture");
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    check(device->CreateTexture2D(&desc, nullptr, &staging), "D3D11 CreateTexture2D for PNG capture");
    immediate->CopyResource(staging.Get(), source.Get());

    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&wic)), "Create WIC imaging factory");
    check(wic->CreateStream(&stream), "WIC CreateStream");
    check(stream->InitializeFromFilename(std::wstring(path).c_str(), GENERIC_WRITE), "Open PNG output");
    check(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "WIC CreateEncoder (PNG)");
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "WIC Initialize encoder");
    check(encoder->CreateNewFrame(&frame, nullptr), "WIC CreateNewFrame");
    check(frame->Initialize(nullptr), "WIC Initialize frame");
    check(frame->SetSize(width, height), "WIC SetSize");
    // The window ignores alpha, so drop the unused fourth byte in each pixel.
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    check(frame->SetPixelFormat(&format), "WIC SetPixelFormat");
    {
        D3D11_MAPPED_SUBRESOURCE pixels{};
        check(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &pixels), "D3D11 Map for PNG capture");
        struct Unmap {
            ID3D11DeviceContext* context;
            ID3D11Texture2D* texture;
            ~Unmap() { context->Unmap(texture, 0); }
        } guard{immediate.Get(), staging.Get()};
        ComPtr<IWICBitmap> bitmap;
        ComPtr<IWICBitmapSource> converted;
        check(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGR,
                                          pixels.RowPitch, pixels.RowPitch * height,
                                          static_cast<BYTE*>(pixels.pData), &bitmap),
              "WIC CreateBitmapFromMemory");
        check(WICConvertBitmapSource(format, bitmap.Get(), &converted), "WIC Convert RGB");
        check(frame->WriteSource(converted.Get(), nullptr), "WIC WriteSource");
    }
    check(frame->Commit(), "WIC Commit frame");
    check(encoder->Commit(), "WIC Commit PNG");
}

} // namespace

struct Canvas::Impl {
    HWND window{};
    UINT width{}, height{};
    bool drawing{};
    unsigned clips{};
    std::unique_ptr<Surface> surface;
    Labels labels;

    void rebuild() {
        // Only one flip-model chain can be attached to this HWND at a time.
        surface.reset();
        try {
            surface = std::make_unique<Surface>(window, width, height, D3D_DRIVER_TYPE_HARDWARE);
        } catch (const GraphicsError& gpu) {
            try {
                surface = std::make_unique<Surface>(window, width, height, D3D_DRIVER_TYPE_WARP);
            } catch (const GraphicsError& warp) {
                throw std::runtime_error(std::string("GPU: ") + gpu.what() + " / WARP: " + warp.what());
            }
        }
    }

    Surface& frame() {
        if (!drawing) throw std::logic_error("Canvas drawing requires a successful begin()");
        return *surface;
    }
};

Canvas::Canvas() : impl_(std::make_unique<Impl>()) {}
Canvas::~Canvas() = default;

void Canvas::open(void* hwnd, int width, int height) {
    if (!hwnd) throw std::invalid_argument("Canvas::open requires a window handle");
    if (impl_->drawing) throw std::logic_error("Cannot reopen Canvas during a frame");
    impl_->window = static_cast<HWND>(hwnd);
    impl_->surface.reset();
    resize(width, height);
    if (impl_->width && impl_->height) impl_->rebuild();
}

void Canvas::resize(int width, int height) {
    // Coalesce WM_SIZE bursts. Zero dimensions suspend rendering on minimize.
    impl_->width = static_cast<UINT>(std::max(width, 0));
    impl_->height = static_cast<UINT>(std::max(height, 0));
}

bool Canvas::software() const {
    return impl_->surface && impl_->surface->software;
}

bool Canvas::begin(Color clear) {
    auto& state = *impl_;
    if (state.drawing) throw std::logic_error("Canvas::begin called twice");
    if (!state.window || !state.width || !state.height) return false;
    if (!state.surface) state.rebuild();
    try {
        state.surface->resize(state.width, state.height);
    } catch (const GraphicsError& error) {
        if (!deviceLost(error.code)) throw;
        state.rebuild();
    }
    auto* dc = state.surface->painter.Get();
    dc->BeginDraw();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(rgba(clear));
    state.drawing = true;
    return true;
}

void Canvas::end(bool vsync) {
    auto& frame = impl_->frame();
    while (impl_->clips) unclip();
    impl_->drawing = false;
    try {
        check(frame.painter->EndDraw(), "Direct2D EndDraw");
        frame.present(vsync);
    } catch (const GraphicsError& error) {
        if (!deviceLost(error.code)) throw;
        impl_->surface.reset(); // Recreate lazily on the next visible frame.
    }
}

void Canvas::transform(float scale, float dx, float dy) {
    impl_->frame().painter->SetTransform(D2D1::Matrix3x2F(scale, 0, 0, scale, dx, dy));
}

void Canvas::clip(float x, float y, float w, float h) {
    impl_->frame().painter->PushAxisAlignedClip(D2D1::RectF(x, y, x + w, y + h),
                                                D2D1_ANTIALIAS_MODE_ALIASED);
    ++impl_->clips;
}

void Canvas::unclip() {
    if (!impl_->clips) throw std::logic_error("Canvas::unclip without matching clip");
    impl_->frame().painter->PopAxisAlignedClip();
    --impl_->clips;
}

void Canvas::rect(float x, float y, float w, float h, Color c, float radius) {
    if (w <= 0 || h <= 0 || c.a <= 0) return;
    auto& f = impl_->frame();
    const auto bounds = D2D1::RectF(x, y, x + w, y + h);
    if (radius > 0) {
        f.painter->FillRoundedRectangle(D2D1::RoundedRect(bounds, radius, radius), f.color(c));
    } else {
        f.painter->FillRectangle(bounds, f.color(c));
    }
}

void Canvas::outline(float x, float y, float w, float h, Color c, float weight, float radius) {
    if (w <= 0 || h <= 0 || weight <= 0 || c.a <= 0) return;
    auto& f = impl_->frame();
    const auto bounds = D2D1::RectF(x, y, x + w, y + h);
    if (radius > 0) {
        f.painter->DrawRoundedRectangle(D2D1::RoundedRect(bounds, radius, radius), f.color(c), weight);
    } else {
        f.painter->DrawRectangle(bounds, f.color(c), weight);
    }
}

void Canvas::line(float x1, float y1, float x2, float y2, Color c, float weight) {
    if (weight <= 0 || c.a <= 0) return;
    auto& f = impl_->frame();
    f.painter->DrawLine({x1, y1}, {x2, y2}, f.color(c), weight);
}

void Canvas::circle(float x, float y, float radius, Color c) {
    if (radius <= 0 || c.a <= 0) return;
    auto& f = impl_->frame();
    f.painter->FillEllipse(D2D1::Ellipse({x, y}, radius, radius), f.color(c));
}

void Canvas::ring(float x, float y, float radius, Color c, float weight) {
    ellipse(x, y, radius, radius, c, weight);
}

void Canvas::ellipse(float x, float y, float rx, float ry, Color c, float weight, float degrees) {
    if (rx <= 0 || ry <= 0 || weight <= 0 || c.a <= 0) return;
    auto& f = impl_->frame();
    D2D1::Matrix3x2F previous;
    if (degrees != 0) {
        f.painter->GetTransform(&previous);
        f.painter->SetTransform(D2D1::Matrix3x2F::Rotation(degrees, {x, y}) * previous);
    }
    f.painter->DrawEllipse(D2D1::Ellipse({x, y}, rx, ry), f.color(c), weight);
    if (degrees != 0) f.painter->SetTransform(previous);
}

void Canvas::glow(float x, float y, float radius, Color center) {
    if (radius <= 0 || center.a <= 0) return;
    auto& f = impl_->frame();
    auto* brush = f.halo(center);
    brush->SetOpacity(center.a);
    brush->SetCenter({x, y});
    brush->SetRadiusX(radius);
    brush->SetRadiusY(radius);
    // Outside radius the gradient is fully transparent. A quad avoids tessellation.
    f.painter->FillRectangle(D2D1::RectF(x - radius, y - radius, x + radius, y + radius), brush);
}

void Canvas::text(std::wstring_view s, float x, float y, float w, float h, float size, Color c,
                  Align align, bool bold) {
    if (s.empty() || w <= 0 || h <= 0 || size <= 0 || c.a <= 0) return;
    auto& f = impl_->frame();
    auto* layout = impl_->labels.get(s, w, h, size, align, bold);
    f.painter->DrawTextLayout({x, y}, layout, f.color(c));
}

void Canvas::savePng(std::wstring_view path) {
    impl_->frame().capture(path);
}

} // namespace fuya
