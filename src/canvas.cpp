#include "fuya/canvas.hpp"
#include "fuya/project.hpp"
#include "fuya/gltf.hpp"
#include <DirectXMath.h>
#include <cstring>
#include <filesystem>
#include <atomic>
#include <chrono>
#include <unordered_map>

#include <windows.h>
#include <bcrypt.h>
#if __has_include(<d3dkmthk.h>)
#include <d3dkmthk.h>
#endif
#include <thread>
#include <d2d1_2.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <d3d11on12.h>
#include <d3dcompiler.h>
#include <dwrite.h>
#include <dxgi1_5.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cwchar>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <functional>
#include <utility>
#include <vector>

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

    void trim() noexcept { cache_={};next_=0; }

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

class Rotation {
    ID2D1DeviceContext* painter_{};
    D2D1::Matrix3x2F previous_;

public:
    Rotation(ID2D1DeviceContext* painter, D2D1_POINT_2F center, float degrees) {
        if (degrees == 0) return;
        painter_ = painter;
        painter_->GetTransform(&previous_);
        painter_->SetTransform(D2D1::Matrix3x2F::Rotation(degrees, center) * previous_);
    }

    ~Rotation() {
        if (painter_) painter_->SetTransform(previous_);
    }
};

class Textures {
    struct Entry {
        ComPtr<ID2D1Bitmap1> bitmap;
        size_t bytes{};
        uint64_t used{};
    };
    ComPtr<IWICImagingFactory> factory_;
    std::map<std::wstring, Entry, std::less<>> cache_;
    size_t bytes_{};
    uint64_t clock_{};

    ComPtr<ID2D1Bitmap1> load(ID2D1DeviceContext* painter, const std::wstring& name,
                             const ImageView* image, unsigned tint) {
        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.f, 96.f);
        ComPtr<ID2D1Bitmap1> bitmap;
        if (image && (image->width || image->height)) {
            const auto w = image->width, h = image->height;
            if (!w || !h || w > painter->GetMaximumBitmapSize() || h > painter->GetMaximumBitmapSize() ||
                size_t(w) * h * 4 != image->data.size() || tint != 0xffffff) {
                throw std::invalid_argument("Raw texture requires BGRA8 data and neutral tint");
            }
            check(painter->CreateBitmap(D2D1::SizeU(w, h), image->data.data(), w * 4, &props, &bitmap),
                  "Direct2D upload BGRA texture");
            return bitmap;
        }
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> converted;
        if (image) {
            if (image->data.empty() || image->data.size() > UINT_MAX)
                throw std::invalid_argument("Invalid PNG data length");
            check(wic()->CreateStream(&stream), "WIC CreateStream for PNG");
            // WIC's memory stream accepts a mutable pointer. The decoder only
            // reads, and all stream references die before this call returns.
            auto* data = reinterpret_cast<BYTE*>(const_cast<char*>(image->data.data()));
            check(stream->InitializeFromMemory(data, static_cast<DWORD>(image->data.size())),
                  "WIC InitializeFromMemory");
            check(wic()->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad,
                                                  &decoder), "WIC decode embedded PNG");
        } else {
            check(wic()->CreateDecoderFromFilename(name.c_str(), nullptr, GENERIC_READ,
                                                   WICDecodeMetadataCacheOnLoad, &decoder),
                  "WIC open sprite");
        }
        check(decoder->GetFrame(0, &frame), "WIC decode sprite frame");
        check(wic()->CreateFormatConverter(&converted), "WIC CreateFormatConverter");
        check(converted->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
                                    nullptr, 0, WICBitmapPaletteTypeCustom), "WIC premultiply sprite");
        // Copy pixels before upload so neither Direct2D nor its deferred command
        // stream retains the WIC decoder's file handle.
        UINT width{}, height{};
        check(converted->GetSize(&width, &height), "WIC sprite dimensions");
        const UINT limit = painter->GetMaximumBitmapSize();
        if (!width || !height || width > limit || height > limit ||
            size_t(width) * height > UINT_MAX / 4) {
            throw std::runtime_error("Sprite exceeds Direct2D texture size limit");
        }
        std::vector<BYTE> pixels(size_t(width) * height * 4);
        check(converted->CopyPixels(nullptr, width * 4, static_cast<UINT>(pixels.size()), pixels.data()),
              "WIC read sprite pixels");
        if (tint != 0xffffff) {
            for (size_t i = 0; i < pixels.size(); i += 4) {
                for (unsigned c = 0; c < 3; ++c) {
                    const auto channel = (tint >> (c * 8)) & 255u;
                    pixels[i + c] = static_cast<BYTE>((pixels[i + c] * channel + 127) / 255);
                }
            }
        }
        check(painter->CreateBitmap(D2D1::SizeU(width, height), pixels.data(), width * 4, &props, &bitmap),
              "Direct2D upload sprite");
        return bitmap;
    }

public:
    void trim() noexcept { cache_.clear();bytes_=0;clock_=0; }
    std::uint64_t bytes() const noexcept {return bytes_;}
    unsigned count() const noexcept {return unsigned(cache_.size());}

    IWICImagingFactory* wic() {
        if (!factory_) {
            check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&factory_)), "Create WIC imaging factory");
        }
        return factory_.Get();
    }

    ID2D1Bitmap1* get(ID2D1DeviceContext* painter, std::wstring_view path,
                     const ImageView* image = nullptr, unsigned tint = 0xffffff) {
        // Heterogeneous lookup lets a hot sprite draw reuse the caller's string view.
        if (auto it = cache_.find(path); it != cache_.end()) {
            it->second.used = ++clock_;
            return it->second.bitmap.Get();
        }
        if (path.empty() || path.find(L'\0') != path.npos) {
            throw std::invalid_argument("Canvas::sprite requires a valid filename");
        }
        std::wstring name(path);
        ComPtr<ID2D1Bitmap1> bitmap;
        try {
            bitmap = load(painter, name, image, tint);
        } catch (const GraphicsError& error) {
            if (deviceLost(error.code)) throw;
            const int length = static_cast<int>(name.size());
            const int count = WideCharToMultiByte(CP_UTF8, 0, name.data(), length, nullptr, 0, nullptr, nullptr);
            std::string file(count, '\0');
            WideCharToMultiByte(CP_UTF8, 0, name.data(), length, file.data(), count, nullptr, nullptr);
            throw std::runtime_error(file + ": " + error.what());
        }
        const auto size = bitmap->GetPixelSize();
        const size_t bytes = size_t(size.width) * size.height * 4;
        // Soft budget: a single large atlas can occupy the cache on its own.
        constexpr size_t budget = 256u * 1024u * 1024u;
        // Tiny animated sprites can otherwise retain millions of COM handles
        // before the pixel budget is reached. Bound both dimensions.
        constexpr size_t maxSprites = 4096;
        while (!cache_.empty() && (cache_.size() >= maxSprites || bytes_ + bytes > budget)) {
            auto oldest = std::min_element(cache_.begin(), cache_.end(), [](const auto& a, const auto& b) {
                return a.second.used < b.second.used;
            });
            bytes_ -= oldest->second.bytes;
            cache_.erase(oldest);
        }
        auto it = cache_.emplace(std::move(name), Entry{std::move(bitmap), bytes, ++clock_}).first;
        bytes_ += bytes;
        return it->second.bitmap.Get();
    }
};

class Paths {
    struct Entry {
        std::vector<Vec2> points;
        ComPtr<ID2D1PathGeometry> geometry;
        bool closed{};
        uint64_t used{};
    };
    std::array<Entry, 48> cache_{};
    uint64_t clock_{};
    ComPtr<ID2D1Factory> factory_;
    ComPtr<ID2D1StrokeStyle> rounded_;
    // A long track is often rendered in several widths every frame. Retain
    // the tessellated strokes as well as the original control points.
    struct Stroke {
        ComPtr<ID2D1PathGeometry> path;
        float thickness{};
        ComPtr<ID2D1GeometryRealization> mesh;
    };
    std::array<Stroke, 24> strokes_{};
    size_t nextStroke_{};
    ComPtr<ID2D1DeviceContext1> accelerated_;

public:
    void trim() noexcept {
        strokes_={};cache_={};clock_=0;nextStroke_=0;
    }

    void init(ID2D1Factory* factory, ID2D1DeviceContext* painter) {
        painter->QueryInterface(IID_PPV_ARGS(&accelerated_));
        factory_ = factory;
        auto style = D2D1::StrokeStyleProperties();
        style.startCap = style.endCap = D2D1_CAP_STYLE_ROUND;
        style.lineJoin = D2D1_LINE_JOIN_ROUND;
        check(factory_->CreateStrokeStyle(style, nullptr, 0, &rounded_), "Direct2D CreateStrokeStyle");
    }

    void stroke(ID2D1DeviceContext* painter, std::span<const Vec2> points,
                ID2D1Brush* brush, float thickness) {
        auto* path = get(points, false);
        if (accelerated_ && points.size() >= 128) {
            for (const auto& e : strokes_) {
                if (e.path.Get() == path && e.thickness == thickness) {
                    accelerated_->DrawGeometryRealization(e.mesh.Get(), brush);
                    return;
                }
            }
            ComPtr<ID2D1GeometryRealization> mesh;
            if (SUCCEEDED(accelerated_->CreateStrokedGeometryRealization(
                    path, .125f, thickness, rounded_.Get(), &mesh))) {
                auto& e = strokes_[nextStroke_++ % strokes_.size()];
                e.path = path;
                e.thickness = thickness;
                e.mesh = std::move(mesh);
                accelerated_->DrawGeometryRealization(e.mesh.Get(), brush);
                return;
            }
        }
        painter->DrawGeometry(path, brush, thickness, rounded_.Get());
    }

    ID2D1PathGeometry* get(std::span<const Vec2> points, bool closed) {
        // Compare values, never the address of game memory. Recoloring or changing
        // stroke width reuses the geometry; editing any point in place invalidates it.
        auto* oldest = &cache_.front();
        for (auto& e : cache_) {
            if (e.used < oldest->used) oldest = &e;
            if (e.closed != closed || e.points.size() != points.size()) continue;
            if (std::equal(points.begin(), points.end(), e.points.begin(), [](Vec2 a, Vec2 b) {
                    return a.x == b.x && a.y == b.y;
                })) {
                e.used = ++clock_;
                return e.geometry.Get();
            }
        }
        ComPtr<ID2D1PathGeometry> geometry;
        ComPtr<ID2D1GeometrySink> sink;
        check(factory_->CreatePathGeometry(&geometry), "Direct2D CreatePathGeometry");
        check(geometry->Open(&sink), "Direct2D Open geometry");
        sink->BeginFigure({points.front().x, points.front().y},
                          closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
        for (auto p : points.subspan(1)) sink->AddLine({p.x, p.y});
        sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
        check(sink->Close(), "Direct2D Close geometry");
        oldest->points.assign(points.begin(), points.end());
        oldest->geometry = std::move(geometry);
        oldest->closed = closed;
        oldest->used = ++clock_;
        return oldest->geometry.Get();
    }
};

// D3D11On12 can retain heap entries for every FinishCommandList until
// device destruction, even for an empty list. Issue these commands on the
// render thread instead. A reusable, private state keeps Direct2D and ImGui
// bindings intact across spatial and material passes, including exceptions.
// Ordinary D3D11 drivers still use deferred contexts and worker recording.
struct DrawStream {
    ID3D11DeviceContext* gpu{};
    FramePacing* bridge{};
    ComPtr<ID3D11DeviceContext1> direct;
    ComPtr<ID3DDeviceContextState> state;

    void init(ID3D11Device* device,ID3D11DeviceContext* immediate,FramePacing* pacing){
        gpu=immediate;
        bridge=pacing;
        if(!bridge)return;
        ComPtr<ID3D11Device1> extended;
        check(device->QueryInterface(IID_PPV_ARGS(&extended)),"Query state isolation device");
        check(gpu->QueryInterface(IID_PPV_ARGS(&direct)),"Query state isolation context");
        auto level=device->GetFeatureLevel();
        check(extended->CreateDeviceContextState(0,&level,1,D3D11_SDK_VERSION,__uuidof(ID3D11Device),
                                                 nullptr,&state),"Create isolated draw state");
    }
    struct Scope {
        DrawStream& stream;
        ComPtr<ID3DDeviceContextState> previous;
        explicit Scope(DrawStream& s):stream(s){
            if(s.direct){
                if(s.bridge)++s.bridge->bridgeScopes;
                s.direct->SwapDeviceContextState(s.state.Get(),&previous);
            }
        }
        Scope(const Scope&)=delete;
        Scope& operator=(const Scope&)=delete;
        ~Scope(){
            if(!stream.direct)return;
            // Unbind targets and release any cached SRVs before handing them
            // to D2D, reusing the private state or trimming the scene cache.
            stream.direct->ClearState();
            stream.direct->SwapDeviceContextState(previous.Get(),nullptr);
        }
    };
    void finish(ID3D11DeviceContext* dc,ID3D11CommandList** out,const char* operation) const{
        if(bridge)++bridge->bridgeLists;
        check(dc->FinishCommandList(FALSE,out),operation);
    }
};

#include "materials.inl"
#include "gpu_query.inl"
#include "dx_bridge.inl"
#include "dx_hud.inl"
#include "spatial.inl"

struct Halo {
    unsigned rgb{};
    ComPtr<ID2D1RadialGradientBrush> brush;
};

// All references to the swap chain and device-dependent art live together.
// A lost device can be replaced without invalidating gameplay or text layouts.
struct Surface {
    std::unique_ptr<DxBridge> dx;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    DrawStream drawStream;
    ComPtr<IDXGISwapChain1> chain;
    ComPtr<ID2D1DeviceContext> painter;
    ComPtr<ID2D1SolidColorBrush> solid;
    std::array<Halo, 64> halos{};
    size_t nextHalo{};
    UINT width{}, height{};
    UINT flags{};
    bool software{};
    bool lost{};
    struct Layer {
        UINT width{}, height{};
        ComPtr<ID2D1Bitmap1> target;
        ComPtr<ID3D11ShaderResourceView> srv;
    };
    std::map<unsigned,Layer> layers;
    ComPtr<ID3D11RenderTargetView> screen;
    GpuQueries counters;
    NativeHud hud;
    SpatialPass spatial;
    Materials materials;
    Textures textures;
    Paths paths;

    Surface* nextRetired{};
    Surface(HWND window, UINT w, UINT h, D3D_DRIVER_TYPE driver, bool modernBackend=false) {
        software = driver == D3D_DRIVER_TYPE_WARP;
        if(modernBackend){
            dx=std::make_unique<DxBridge>();
            dx->init(&device,&immediate);
        }else check(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &immediate),
              software ? "D3D11CreateDevice (WARP)" : "D3D11CreateDevice (GPU)");

        drawStream.init(device.Get(),immediate.Get(),dx?&dx->pacing:nullptr);
        ComPtr<IDXGIDevice1> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        check(device.As(&dxgi), "Query IDXGIDevice1");
        if(!dx)check(dxgi->SetMaximumFrameLatency(1), "DXGI SetMaximumFrameLatency");
        check(dxgi->GetAdapter(&adapter), "DXGI GetAdapter");
        if(!software)counters.monitor.attach(adapter.Get());
        check(adapter->GetParent(IID_PPV_ARGS(&factory)), "Query DXGI factory");

        ComPtr<ID2D1Factory1> d2d;
        ComPtr<ID2D1Device> graphics;
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf()),
              "D2D1CreateFactory");
        check(d2d->CreateDevice(dxgi.Get(), &graphics), "Direct2D CreateDevice");
        check(graphics->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &painter),
              "Direct2D CreateDeviceContext");
        paths.init(d2d.Get(), painter.Get());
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
        desc.BufferCount = dx?dx->chooseBuffers(adapter.Get(),window,w,h):2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        desc.Flags = flags;
        IUnknown* producer=device.Get();
        if(dx)producer=dx->queue.Get();
        auto result=factory->CreateSwapChainForHwnd(producer,window,&desc,nullptr,nullptr,&chain);
        if(FAILED(result)&&desc.BufferCount==3&&!deviceLost(result)){
            chain.Reset();
            desc.BufferCount=2;
            result=factory->CreateSwapChainForHwnd(producer,window,&desc,nullptr,nullptr,&chain);
        }
        check(result,"DXGI CreateSwapChainForHwnd");
        if(dx)dx->backCount=desc.BufferCount;
        check(factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER), "DXGI MakeWindowAssociation");
        bind(w, h);
    }

    void bind(UINT w, UINT h) {
        ComPtr<IDXGISurface> back;
        ComPtr<ID2D1Bitmap1> target;

        const auto props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.f, 96.f);
        if(dx)dx->bind(chain.Get(),device.Get(),painter.Get(),props);
        else{
            check(chain->GetBuffer(0, IID_PPV_ARGS(&back)), "DXGI GetBuffer");
            check(painter->CreateBitmapFromDxgiSurface(back.Get(), &props, &target),
                  "Direct2D CreateBitmapFromDxgiSurface");
            painter->SetTarget(target.Get());
        }
        width = w;
        height = h;
    }

    bool prepare(UINT w,UINT h,unsigned waitMs) {
        // A resize may supersede an outstanding admission request. Signal
        // only one drain, then bind the latest size even if the host changed
        // its mind while waiting. Keep all old buffer handles until retirement.
        const bool pending=dx&&dx->draining;
        const bool resize=pending||w!=width||h!=height;
        if(resize&&!pending){
            painter->SetTarget(nullptr);
            screen.Reset();
            immediate->ClearState();
            immediate->Flush();
            if(dx)dx->startDrain();
        }
        if(dx&&!dx->admit(waitMs))return false;
        if(resize){
            if(dx)dx->finishDrain();
            check(chain->ResizeBuffers(0,w,h,DXGI_FORMAT_UNKNOWN,flags),"DXGI ResizeBuffers");
            bind(w,h);
        }
        return true;
    }

    void present(bool vsync,ID3D12GraphicsCommandList* tail) {
        const UINT options = !vsync && flags ? DXGI_PRESENT_ALLOW_TEARING : 0;
        if(dx)dx->release(tail);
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
    void captureNative(std::wstring_view path);
    void writePng(std::wstring_view path,BYTE* data,UINT stride);
};

void Surface::capture(std::wstring_view path) {
    check(painter->Flush(), "Direct2D Flush for PNG capture");
    ComPtr<ID3D11Texture2D> source, staging;
    if(dx)source=dx->active->back;
    else check(chain->GetBuffer(0, IID_PPV_ARGS(&source)), "DXGI GetBuffer for PNG capture");
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    check(device->CreateTexture2D(&desc, nullptr, &staging), "D3D11 CreateTexture2D for PNG capture");
    immediate->CopyResource(staging.Get(), source.Get());

    D3D11_MAPPED_SUBRESOURCE pixels{};
    check(immediate->Map(staging.Get(),0,D3D11_MAP_READ,0,&pixels),"D3D11 Map for PNG capture");
    struct Unmap {
        ID3D11DeviceContext* context;
        ID3D11Texture2D* texture;
        ~Unmap(){context->Unmap(texture,0);}
    } guard{immediate.Get(),staging.Get()};
    writePng(path,static_cast<BYTE*>(pixels.pData),pixels.RowPitch);
}

// Explicit PNG requests are synchronous, unlike presentation. Capture the
// actual swap target after HUD blending and leave it usable by later draws.
void Surface::captureNative(std::wstring_view path){
    auto* back=dx->active->target12.Get();
    const auto source=back->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
    dx->device->GetCopyableFootprints(&source,0,1,0,&layout,nullptr,nullptr,nullptr);
    const UINT64 size=UINT64(layout.Footprint.RowPitch)*height;
    if(layout.Offset||size>UINT_MAX||!size)throw GraphicsError("PNG footprint",E_INVALIDARG);
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type=D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC buffer{};
    buffer.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;buffer.Width=size;
    buffer.Height=buffer.SampleDesc.Count=1;
    buffer.DepthOrArraySize=buffer.MipLevels=1;
    buffer.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> staging;
    check(dx->device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&buffer,
          D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&staging)),"Create native capture buffer");
    // On timeout, the frame owns the readback until deferred retirement.
    dx->slot->retained.emplace_back(staging);
    try{
        auto* cmd=dx->slot->record(dx->device.Get(),6);
        if(hud.pending())hud.record(*dx,cmd);
        D3D12_RESOURCE_BARRIER transition{};
        transition.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        transition.Transition={back,0,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_SOURCE};
        cmd->ResourceBarrier(1,&transition);
        D3D12_TEXTURE_COPY_LOCATION src{},dst{};
        src.pResource=back;src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource=staging.Get();dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint=layout;
        cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
        std::swap(transition.Transition.StateBefore,transition.Transition.StateAfter);
        cmd->ResourceBarrier(1,&transition);
        check(cmd->Close(),"Close native capture");
        dx->submit(cmd);
        check(dx->queue->Signal(dx->fence.Get(),++dx->sequence),"Signal native capture");
        dx->wait(dx->sequence);
    }catch(...){
        lost=true;
        throw;
    }
    dx->slot->retained.pop_back();
    D3D12_RANGE range{0,SIZE_T(size)};
    BYTE* pixels{};
    check(staging->Map(0,&range,reinterpret_cast<void**>(&pixels)),"Map native capture");
    struct Unmap {
        ID3D12Resource* buffer;
        ~Unmap(){D3D12_RANGE noWrite{};buffer->Unmap(0,&noWrite);}
    } guard{staging.Get()};
    writePng(path,pixels,layout.Footprint.RowPitch);
}

void Surface::writePng(std::wstring_view path,BYTE* data,UINT stride){
    auto* wic = textures.wic();
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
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
        ComPtr<IWICBitmap> bitmap;
        ComPtr<IWICBitmapSource> converted;
        check(wic->CreateBitmapFromMemory(width, height, GUID_WICPixelFormat32bppBGR,
                                          stride, stride * height, data, &bitmap),
              "WIC CreateBitmapFromMemory");
        check(WICConvertBitmapSource(format, bitmap.Get(), &converted), "WIC Convert RGB");
        check(frame->WriteSource(converted.Get(), nullptr), "WIC WriteSource");
    }
    check(frame->Commit(), "WIC Commit frame");
    check(encoder->Commit(), "WIC Commit PNG");
}

// D2D has a single-threaded factory. Poll incomplete shutdowns on the
// creating render thread. Reserve space while creating each modern surface,
// so a failing driver cannot cause unbounded growth or allocate in a deleter.
// Even if a drain fails, retain the complete surface including the swap chain.
// At thread exit an unretired surface must stay alive for OS process cleanup.
struct SurfaceRetirement {
    static constexpr unsigned capacity=16;
    inline static thread_local unsigned occupied{};
    inline static thread_local Surface* head{};
    void operator()(Surface* surface)const noexcept{
        if(surface->dx){
            if(!surface->dx->retire(500)){
                surface->nextRetired=head;
                head=surface;
                return;
            }
            --occupied;
        }
        delete surface;
    }
    static void collect()noexcept{
        auto** link=&head;
        while(auto* item=*link){
            if(!item->dx->retire(0)){
                link=&item->nextRetired;
                continue;
            }
            *link=item->nextRetired;
            --occupied;
            delete item;
        }
    }
};

} // namespace

struct Canvas::Impl {
    HWND window{};
    UINT width{}, height{};
    bool drawing{}, profile{}, legacy{};
    std::uint64_t serial{};
    unsigned spatialLimit{};
    SpatialOptions spatialOverrides{};
    unsigned clips{};
    struct PendingClip {D2D1_RECT_F box;D2D1_MATRIX_3X2_F transform;};
    std::vector<PendingClip> pendingClips;
    Color clearColor{};
    bool painting{};
    bool covers(float viewWidth,float viewHeight) const{
        auto full=[&](const D2D1_MATRIX_3X2_F& tr,float x,float y,float w,float h){
            return FramePacing::covers(surface->width,surface->height,x,y,w,h,
                tr._11,tr._22,tr._12,tr._21,tr._31,tr._32);
        };
        D2D1_MATRIX_3X2_F tr;
        surface->painter->GetTransform(&tr);
        if(!full(tr,0,0,viewWidth,viewHeight))return false;
        for(auto& clip:pendingClips){
            auto b=clip.box;
            if(!full(clip.transform,b.left,b.top,b.right-b.left,b.bottom-b.top))return false;
        }
        return true;
    }
    std::vector<D2D1_MATRIX_3X2_F> transforms;
    std::unique_ptr<Surface,SurfaceRetirement> surface;
    Labels labels;

    void rebuild() {
        // Only one flip-model chain can be attached to this HWND at a time.
        surface.reset();
        SurfaceRetirement::collect();
        if(!legacy&&!DxBridge::setting(L"FUYA_BACKEND",L"11")&&
           SurfaceRetirement::occupied<SurfaceRetirement::capacity){
            try{
                surface.reset(new Surface(window,width,height,D3D_DRIVER_TYPE_HARDWARE,true));
                ++SurfaceRetirement::occupied;
                return;
            }catch(const GraphicsError& e){
                OutputDebugStringA(e.what());legacy=true;
            }
        }
        // An explicit device selection must never silently benchmark another GPU.
        if(DxBridge::requestedAdapter()!=~0u)throw std::runtime_error("Requested DX12 adapter unavailable");
        try {
            surface.reset(new Surface(window,width,height,D3D_DRIVER_TYPE_HARDWARE));
        } catch (const GraphicsError& gpu) {
            try {
                surface.reset(new Surface(window,width,height,D3D_DRIVER_TYPE_WARP));
            } catch (const GraphicsError& warp) {
                throw std::runtime_error(std::string("GPU: ") + gpu.what() + " / WARP: " + warp.what());
            }
        }
    }

    NativeHud* hud(){
        auto& f=frame(false);
        if(!painting&&!f.lost&&f.dx&&f.dx->pacing.nativePresent&&
           f.hud.prepare(*f.dx,f.painter.Get(),pendingClips))return &f.hud;
        return nullptr;
    }
    Surface& frame(bool paint=true) {
        if (!drawing) throw std::logic_error("Canvas drawing requires a successful begin()");
        if(paint&&!painting){
            // Delay acquiring the wrapped back buffer until a real 2D draw.
            // A full, opaque native view needs neither the clear nor DrawBitmap.
            auto& f=*surface;
            // Preserve ordering if the caller switches to an unsupported
            // effect, a second view, an editor layer or the PNG reader.
            if(f.hud.pending()){
                auto& dx=*f.dx;
                auto* list=dx.slot->record(dx.device.Get(),5);
                f.hud.record(dx,list);
                check(list->Close(),"Close HUD before interop");
                dx.submit(list);
            }
            if(f.dx)f.dx->acquire(f.painter.Get());
            f.counters.compatibility(f.immediate.Get(),f.device.Get());
            auto* dc=f.painter.Get();
            D2D1_MATRIX_3X2_F tr;
            dc->GetTransform(&tr);
            dc->BeginDraw();
            if(!f.dx||!f.dx->pacing.nativePresent)dc->Clear(rgba(clearColor));
            for(auto& clip:pendingClips){
                dc->SetTransform(clip.transform);
                dc->PushAxisAlignedClip(clip.box,D2D1_ANTIALIAS_MODE_ALIASED);
            }
            pendingClips.clear();
            dc->SetTransform(tr);
            painting=true;
        }
        return *surface;
    }
};

Canvas::Canvas() : impl_(std::make_unique<Impl>()) {}
Canvas::~Canvas() = default;

std::vector<Canvas::Adapter> Canvas::adapters(){
    ComPtr<IDXGIFactory4> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(&factory)),"Probe graphics adapters");
    std::vector<Adapter> result;
    for(UINT i=0;;++i){
        ComPtr<IDXGIAdapter1> adapter;
        auto hr=factory->EnumAdapters1(i,&adapter);
        if(hr==DXGI_ERROR_NOT_FOUND)break;
        check(hr,"Enumerate graphics adapters");
        DXGI_ADAPTER_DESC1 desc{};
        check(adapter->GetDesc1(&desc),"Probe graphics adapter");
        const bool software=(desc.Flags&DXGI_ADAPTER_FLAG_SOFTWARE)!=0;
        const bool native=!software&&SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,
                                                                 __uuidof(ID3D12Device),nullptr));
        result.push_back({i,desc.VendorId,desc.DeviceId,desc.SubSysId,desc.Revision,
                          desc.DedicatedVideoMemory>>20,software,native});
    }
    return result;
}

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

unsigned Canvas::skinnedInstances() const {return impl_->surface?impl_->surface->spatial.skinCount:0;}
unsigned Canvas::texturedDraws() const {return impl_->surface?impl_->surface->spatial.textureCount:0;}
unsigned Canvas::activeLights() const {return impl_->surface?impl_->surface->spatial.lightCount:0;}

bool Canvas::d3d12() const {return impl_->surface&&impl_->surface->dx;}
double Canvas::paceInput(double renderMs,int pending,double& requestedMs){
    requestedMs=0;
    if(impl_->drawing||!d3d12())return 0;
    return impl_->surface->dx->paceInput(renderMs,pending,requestedMs);
}
FramePacing Canvas::framePacing() const {
    return d3d12()?impl_->surface->dx->pacing:FramePacing{};
}
bool Canvas::dxrSupported() const {return d3d12()&&impl_->surface->dx->supported;}
bool Canvas::dxrActive() const {return d3d12()&&impl_->surface->dx->dxr;}
bool Canvas::computeRays() const {return d3d12()&&impl_->surface->dx->compute;}
bool Canvas::rayReuse() const {return d3d12()&&impl_->surface->dx->reuse;}

bool Canvas::software() const {
    return impl_->surface && impl_->surface->software;
}

bool Canvas::begin(Color clear) {
    // Existing synchronous clients retain their ten-second ceiling. Timeout
    // leaves the live surface intact. Interactive clients use tryBegin.
    const auto start=std::chrono::steady_clock::now();
    do {
        auto status=tryBegin(clear,16);
        if(status!=FrameStart::Deferred)return status==FrameStart::Ready;
    }while(std::chrono::steady_clock::now()-start<std::chrono::milliseconds(FramePacing::timeoutMs));
    return false;
}

FrameStart Canvas::tryBegin(Color clear,unsigned waitMs) {
    auto& state = *impl_;
    if (state.drawing) throw std::logic_error("Canvas::begin called twice");
    SurfaceRetirement::collect();
    if (!state.window || !state.width || !state.height) return FrameStart::Suspended;
    if (!state.surface) state.rebuild();
    try {
        if(!state.surface->prepare(state.width,state.height,waitMs))return FrameStart::Deferred;
        if(state.surface->dx)state.surface->dx->begin(state.serial+1);
    } catch (const GraphicsError& error) {
        if (!deviceLost(error.code)) throw;
        if(state.surface->dx)state.legacy=true;
        state.rebuild();
    }
    auto* dc = state.surface->painter.Get();
    auto& f=*state.surface;
    const bool defer=f.dx&&!f.dx->blocked&&f.dx->allowDirect;
    f.counters.begin(f.device.Get(),f.immediate.Get(),++state.serial,state.profile,f.software,
                     defer,f.dx?f.dx->pacing.fenceAfter:0);
    f.materials.begin();
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    state.clearColor=clear;
    state.painting=false;
    state.drawing=true;
    if(!defer)state.frame();
    return FrameStart::Ready;
}

void Canvas::end(bool vsync) {
    auto& frame=impl_->frame(false);
    if(!impl_->painting&&(!frame.dx||!frame.dx->pacing.nativePresent))impl_->frame();
    while (impl_->clips) unclip();
    impl_->transforms.clear();
    impl_->drawing = false;
    try {
        if(impl_->painting)check(frame.painter->EndDraw(),"Direct2D EndDraw");
        ID3D12GraphicsCommandList* tail=nullptr;
        if(frame.counters.directActive()||frame.hud.pending()){
            auto& dx=*frame.dx;
            tail=dx.slot->record(dx.device.Get(),4);
            if(frame.hud.pending())frame.hud.record(dx,tail);
            frame.counters.end(frame.immediate.Get(),tail,dx.sequence+1);
            check(tail->Close(),"Close native HUD and timestamp resolve");
        }else frame.counters.end(frame.immediate.Get());
        if (frame.lost) {
            if(frame.dx)impl_->legacy=true;
            impl_->surface.reset();
        }
        else frame.present(vsync,tail);
    } catch (const GraphicsError& error) {
        // A failed Signal can leave submitted work without a slot fence.
        // Never admit another frame on this surface, even after a caller
        // catches a failure unrelated to device removal.
        const bool lost=deviceLost(error.code);
        if(lost&&frame.dx)impl_->legacy=true;
        impl_->surface.reset();
        if(!lost)throw;
    }catch(...){
        impl_->surface.reset();
        throw;
    }
}

bool Canvas::finishStartup(unsigned waitMs) {
    if(impl_->drawing)throw std::logic_error("Finish startup before Canvas::end");
    if(!d3d12())return true;
    auto& dx=*impl_->surface->dx;
    if(!dx.slot||!dx.slot->pending)return true;
    // This is the signal from release(), after all copy dependencies and
    // mip generation. No additional signal, queue flush, or slot rotation.
    const auto target=dx.slot->pending;
    try{
        return dx.completedValue()>=target||
               dx.waitSlice(target,FramePacing::slice(waitMs))>=target;
    }catch(const GraphicsError& error){
        if(!deviceLost(error.code))throw;
        impl_->legacy=true;
        impl_->surface.reset();
        return true;
    }
}

void Canvas::transform(float scale, float dx, float dy) {
    impl_->frame(false).painter->SetTransform(D2D1::Matrix3x2F(scale, 0, 0, scale, dx, dy));
}

void Canvas::pushTransform(float x, float y, float degrees, float sx, float sy) {
    auto* dc = impl_->frame(false).painter.Get();
    D2D1::Matrix3x2F parent;
    dc->GetTransform(&parent);
    impl_->transforms.push_back(parent);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Rotation(degrees) *
                     D2D1::Matrix3x2F::Translation(x, y) * parent);
}

void Canvas::popTransform() {
    if (impl_->transforms.empty()) throw std::logic_error("Missing Canvas::pushTransform");
    impl_->frame(false).painter->SetTransform(impl_->transforms.back());
    impl_->transforms.pop_back();
}

void Canvas::clip(float x, float y, float w, float h) {
    auto* dc=impl_->frame(false).painter.Get();
    auto box=D2D1::RectF(x,y,x+w,y+h);
    if(impl_->painting)dc->PushAxisAlignedClip(box,D2D1_ANTIALIAS_MODE_ALIASED);
    else{
        D2D1_MATRIX_3X2_F tr;
        dc->GetTransform(&tr);
        impl_->pendingClips.push_back({box,tr});
    }
    ++impl_->clips;
}

void Canvas::unclip() {
    if (!impl_->clips) throw std::logic_error("Canvas::unclip without matching clip");
    if(impl_->painting)impl_->frame().painter->PopAxisAlignedClip();
    else impl_->pendingClips.pop_back();
    --impl_->clips;
}

void Canvas::rect(float x, float y, float w, float h, Color c, float radius) {
    if (w <= 0 || h <= 0 || c.a <= 0) return;
    if(auto* hud=impl_->hud();hud&&hud->rect(x,y,w,h,c,radius))return;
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
    if(auto* hud=impl_->hud();hud&&hud->rect(x,y,w,h,c,radius,weight))return;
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
    if(auto* hud=impl_->hud();hud&&hud->line(x1,y1,x2,y2,c,weight))return;
    auto& f = impl_->frame();
    f.painter->DrawLine({x1, y1}, {x2, y2}, f.color(c), weight);
}

void Canvas::circle(float x, float y, float radius, Color c) {
    if (radius <= 0 || c.a <= 0) return;
    if(auto* hud=impl_->hud();hud&&hud->circle(x,y,radius,c))return;
    auto& f = impl_->frame();
    f.painter->FillEllipse(D2D1::Ellipse({x, y}, radius, radius), f.color(c));
}

void Canvas::ring(float x, float y, float radius, Color c, float weight) {
    ellipse(x, y, radius, radius, c, weight);
}

void Canvas::ellipse(float x, float y, float rx, float ry, Color c, float weight, float degrees) {
    if (rx <= 0 || ry <= 0 || weight <= 0 || c.a <= 0) return;
    if(auto* hud=impl_->hud();rx==ry&&hud&&hud->circle(x,y,rx,c,weight))return;
    auto& f = impl_->frame();
    Rotation rotation(f.painter.Get(), {x, y}, degrees);
    f.painter->DrawEllipse(D2D1::Ellipse({x, y}, rx, ry), f.color(c), weight);
}

void Canvas::glow(float x, float y, float radius, Color center) {
    if (radius <= 0 || center.a <= 0) return;
    if(auto* hud=impl_->hud();hud&&hud->circle(x,y,radius,center,0,true))return;
    auto& f = impl_->frame();
    auto* brush = f.halo(center);
    brush->SetOpacity(center.a);
    brush->SetCenter({x, y});
    brush->SetRadiusX(radius);
    brush->SetRadiusY(radius);
    // Outside radius the gradient is fully transparent. A quad avoids tessellation.
    f.painter->FillRectangle(D2D1::RectF(x - radius, y - radius, x + radius, y + radius), brush);
}

void Canvas::path(std::span<const Vec2> points, Color color, float thickness) {
    if (points.size() < 2 || color.a <= 0 || thickness <= 0) return;
    auto& f = impl_->frame();
    f.paths.stroke(f.painter.Get(), points, f.color(color), thickness);
}

void Canvas::fillPath(std::span<const Vec2> points, Color color) {
    if (points.size() < 3 || color.a <= 0) return;
    if(auto* hud=impl_->hud();hud&&hud->polygon(points,color))return;
    auto& f = impl_->frame();
    f.painter->FillGeometry(f.paths.get(points, true), f.color(color));
}

void Canvas::sprite(std::wstring_view path, float x, float y, float w, float h,
                    float degrees, float opacity, SpriteRect src) {
    if (w <= 0 || h <= 0 || opacity <= 0) return;
    auto& f = impl_->frame();
    if (f.lost) return;
    ID2D1Bitmap1* bitmap{};
    try {
        bitmap = f.textures.get(f.painter.Get(), path);
    } catch (const GraphicsError& error) {
        if (!deviceLost(error.code)) throw;
        f.lost = true; // End the draw cleanly; next frame reuploads visible assets.
        return;
    }
    const auto size = bitmap->GetSize();
    if (src.x == 0 && src.y == 0 && src.w == 0 && src.h == 0) {
        src = {0, 0, size.width, size.height};
    }
    if (!(src.x >= 0 && src.y >= 0 && src.w > 0 && src.h > 0 &&
          src.x + src.w <= size.width && src.y + src.h <= size.height)) {
        throw std::out_of_range("Canvas::sprite source rectangle outside texture");
    }
    const auto source = D2D1::RectF(src.x, src.y, src.x + src.w, src.y + src.h);
    const auto target = D2D1::RectF(x, y, x + w, y + h);
    Rotation rotation(f.painter.Get(), {x + w * .5f, y + h * .5f}, degrees);
    // Preserve detail when shrinking a sprite. Avoid sampling adjacent atlas
    // cells when stretching a subrectangle along either axis.
    const bool full = src.w == size.width && src.h == size.height;
    const bool shrinking = src.w > w && src.h > h;
    const auto filter = (full || shrinking) ? D2D1_INTERPOLATION_MODE_LINEAR
                                            : D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
    f.painter->DrawBitmap(bitmap, &target, std::min(1.f, opacity), filter, &source, nullptr);
}

void Canvas::sprite(ImageView image, float x, float y, float w, float h, unsigned tint) {
    if (w <= 0 || h <= 0) return;
    auto& f = impl_->frame();
    if (f.lost) return;
    // Leading colon separates this cache namespace from Windows filenames.
    wchar_t name[48]{};
    std::swprintf(name, std::size(name), L":image:%llu:%06X", image.id, tint);
    try {
        auto* bitmap = f.textures.get(f.painter.Get(), name, &image, tint);
        const auto target = D2D1::RectF(x, y, x + w, y + h);
        f.painter->DrawBitmap(bitmap, &target, 1.f, D2D1_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
    } catch (const GraphicsError& error) {
        if (!deviceLost(error.code)) throw;
        f.lost = true;
    }
}

void Canvas::text(std::wstring_view s, float x, float y, float w, float h, float size, Color c,
                  Align align, bool bold) {
    if (s.empty() || w <= 0 || h <= 0 || size <= 0 || c.a <= 0) return;
    auto& f = impl_->frame(false);
    auto* layout = impl_->labels.get(s, w, h, size, align, bold);
    if(auto* hud=impl_->hud();hud&&hud->text(f.textures.wic(),layout,x,y,c))return;
    impl_->frame();
    f.painter->DrawTextLayout({x, y}, layout, f.color(c));
}

bool Canvas::validateShader(std::string_view expression,std::string& error) {
    error.clear();
    return compileMaterial(expression,false,error)!=nullptr;
}

bool Canvas::material(float x,float y,float w,float h,unsigned shader,unsigned rgb,
                      bool circle,float time,float emission,float roughness,std::string_view expression) {
    if(shader==0||shader>4||!(w>0&&h>0&&w<=1e7f&&h<=1e7f)||
       !std::isfinite(time)||!std::isfinite(roughness)||!std::isfinite(emission))return false;
    auto& f=impl_->frame();
    if(f.lost)return false;
    try {
        auto* image=f.materials.render(f.device.Get(),f.drawStream,f.painter.Get(),w,h,shader,rgb,
                                      circle,time,std::clamp(emission,0.f,4.f),
                                      std::clamp(roughness,0.f,1.f),expression);
        if(!image)return false;
        const auto box=D2D1::RectF(x,y,x+w,y+h);
        f.painter->DrawBitmap(image,&box,1.f,D2D1_INTERPOLATION_MODE_LINEAR,nullptr,nullptr);
        return true;
    } catch(const GraphicsError& error) {
        if(deviceLost(error.code))f.lost=true;
        return false;
    }
}

void Canvas::trimDrawingCache(){
    if(impl_->drawing)throw std::logic_error("Trim drawing resources between frames");
    impl_->labels.trim();
    if(auto& frame=impl_->surface){
        frame->hud.trim();
        frame->textures.trim();
        frame->paths.trim();
    }
}

void Canvas::trimSpatialCache(){
    if(impl_->drawing)throw std::logic_error("Trim spatial resources between frames");
    if(!impl_->surface)return;
    auto& frame=*impl_->surface;
    // This is an explicit unload, never part of normal per-frame eviction.
    // Get the previous scene's work off the queue before admitting its
    // replacement. Keep the swap chain and the editor's layer handles alive.
    try{
        if(frame.dx){
            auto& dx=*frame.dx;
            dx.wait(dx.sequence);
            // After an explicit unload, release all retired scene references.
            // Retry native rendering next project after a scene budget failure.
            for(auto& slot:dx.pool){
                slot.retained.clear();
                slot.owners.clear();
            }
            dx.blocked=!dx.sharing||DxBridge::setting(L"FUYA_NATIVE",L"0");
        }
        frame.immediate->ClearState();
        frame.spatial.trim();
        frame.immediate->Flush(); // process deferred D3D11 object destruction
        ComPtr<IDXGIDevice3> dxgi;
        if(SUCCEEDED(frame.device.As(&dxgi)))dxgi->Trim();
    }catch(const GraphicsError& error){
        if(!deviceLost(error.code))throw;
        if(frame.dx)impl_->legacy=true;
        impl_->surface.reset();
    }
}

std::uint64_t Canvas::spriteCacheBytes() const {
    return impl_->surface?impl_->surface->textures.bytes():0;
}
unsigned Canvas::spriteCount() const {
    return impl_->surface?impl_->surface->textures.count():0;
}

void Canvas::profileGpu(bool enable) {impl_->profile=enable;}
void Canvas::spatialOptions(SpatialOptions options) {
    if(options.shadowEdge)options.shadowEdge=std::clamp(options.shadowEdge,512u,2048u);
    impl_->spatialOverrides=options;
}
void Canvas::spatialBudget(unsigned edge) {
    impl_->spatialLimit=edge?std::clamp(edge,640u,2048u):0u;
}
unsigned Canvas::reconstructedResolution() const {
    return impl_->surface?impl_->surface->spatial.displayEdge:0u;
}
unsigned Canvas::spatialResolution() const {
    return impl_->surface?impl_->surface->spatial.resolution:0u;
}

GpuTiming Canvas::gpuTiming() const {
    return impl_->surface ? impl_->surface->counters.current() : GpuTiming{};
}

std::span<const GpuTiming> Canvas::resolvedTimings() const {
    if(!impl_->surface)return {};
    return impl_->surface->counters.results();
}

void Canvas::spatial(const studio::Project& project,const studio::Space& space,float time,int selected) {
    auto& f=impl_->frame(false);
    if(f.lost||project.width<=0||project.height<=0)return;
    try {
        bool direct=f.dx&&f.dx->allowDirect&&!impl_->painting&&!f.dx->pacing.nativePresent&&
            impl_->covers(float(project.width),float(project.height));
        if(!direct)impl_->frame();
        if(f.dx)f.dx->directOutput=direct;
        RayScope scope(f.dx.get());
        auto* bitmap=f.spatial.render(f.device.Get(),f.drawStream,f.painter.Get(),f.counters,
                                      project,space,time,selected,f.software,impl_->spatialLimit,impl_->spatialOverrides);
        if(!bitmap&&direct&&f.dx->pacing.nativePresent)return;
        impl_->frame();
        const auto box=D2D1::RectF(0,0,float(project.width),float(project.height));
        f.painter->DrawBitmap(bitmap,&box,1.f,D2D1_INTERPOLATION_MODE_LINEAR,nullptr,nullptr);
    } catch(const GraphicsError& error) {
        if(deviceLost(error.code))f.lost=true;
        else throw;
    }
}

void* Canvas::device() const {
    return impl_->surface ? impl_->surface->device.Get() : nullptr;
}

void* Canvas::renderLayer(unsigned slot, unsigned width, unsigned height, Color clear,
                          const std::function<void()>& draw) {
    auto& f=impl_->frame();
    if(!width||!height||width>8192||height>8192||slot>8191)
        throw std::invalid_argument("Invalid render layer size or slot");
    auto& layer=f.layers[slot];
    if(width!=layer.width||height!=layer.height) {
        Surface::Layer next;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=width;desc.Height=height;desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        ComPtr<ID3D11Texture2D> texture;
        check(f.device->CreateTexture2D(&desc,nullptr,&texture),"Create viewport texture");
        check(f.device->CreateShaderResourceView(texture.Get(),nullptr,&next.srv),"Create viewport SRV");
        ComPtr<IDXGISurface> surface;
        check(texture.As(&surface),"Query viewport surface");
        auto props=D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET|D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(desc.Format,D2D1_ALPHA_MODE_PREMULTIPLIED),96,96);
        check(f.painter->CreateBitmapFromDxgiSurface(surface.Get(),&props,&next.target),"Bind viewport");
        next.width=width;next.height=height;
        layer=std::move(next);
    }
    auto* dc=f.painter.Get();
    ComPtr<ID2D1Image> previous;
    dc->GetTarget(&previous);
    D2D1_MATRIX_3X2_F transform;
    dc->GetTransform(&transform);
    dc->SetTarget(layer.target.Get());
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    dc->Clear(rgba(clear));
    draw();
    dc->SetTarget(previous.Get());
    dc->SetTransform(transform);
    return layer.srv.Get();
}

void Canvas::overlay(const std::function<void()>& draw) {
    auto& f=impl_->frame();
    // Finish Direct2D work before sampling the previews on this same device.
    if(f.lost)return;
    const auto flushed=f.painter->EndDraw();
    struct Restore {
        Surface& surface;
        bool bound{};
        ~Restore(){
            if(bound){
                surface.counters.ui(surface.immediate.Get(),false);
                surface.immediate->OMSetRenderTargets(0,nullptr,nullptr);
            }
            // Canvas::end must always have a matching BeginDraw, including
            // after a failed flush and exceptions from the UI callback.
            surface.painter->BeginDraw();
        }
    } restore{f};
    try{
        check(flushed,"Flush editor layers");
        if(f.dx)f.screen=f.dx->active->overlay;
        else if(!f.screen){
            ComPtr<ID3D11Texture2D> back;
            check(f.chain->GetBuffer(0,IID_PPV_ARGS(&back)),"Get editor backbuffer");
            check(f.device->CreateRenderTargetView(back.Get(),nullptr,&f.screen),"Create editor RTV");
        }
        ID3D11RenderTargetView* target=f.screen.Get();
        f.immediate->OMSetRenderTargets(1,&target,nullptr);
        restore.bound=true;
        f.counters.ui(f.immediate.Get(),true);
        draw();
    }catch(const GraphicsError& error){
        if(!deviceLost(error.code))throw;
        f.lost=true;
    }
}

void Canvas::savePng(std::wstring_view path) {
    auto& f=impl_->frame(false);
    if(f.dx&&f.dx->pacing.nativePresent&&!impl_->painting&&!f.lost)f.captureNative(path);
    else impl_->frame().capture(path);
}

} // namespace fuya
