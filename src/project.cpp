#include "fuya/project.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <bit>
#include <set>
#include <utility>

namespace fuya::studio {
namespace {
using Microsoft::WRL::ComPtr;
using View = std::string_view;

constexpr std::size_t MiB = 1024U * 1024;
constexpr std::size_t maxDocument = 8 * MiB, maxClip = 32 * MiB, maxAssets = 128 * MiB;
constexpr std::size_t maxPack = maxDocument + maxAssets + 4096;
constexpr unsigned maxEntities = 4096, maxFiles = 256, version = 1;
constexpr wchar_t resourceName[] = L"FUYA_GAME";

void require(bool valid, const std::string& why) {
    if (!valid) throw std::runtime_error(why);
}

template<class Operation>
bool attempt(std::string& error, Operation operation) {
    error.clear();
    try {
        operation();
        return true;
    } catch (const fs::filesystem_error& ex) {
        error = "文件系统操作失败，错误码 " + std::to_string(ex.code().value());
    } catch (const std::runtime_error& ex) {
        error = ex.what();
    } catch (const std::exception&) {
        error = "内存不足或数据无效";
    }
    return false;
}

std::string utf8(const fs::path& path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

int checkText(View text, std::size_t limit = 65536) {
    require(text.size() <= limit && text.find('\0') == View::npos, "文本过长或包含空字符");
    if (text.empty()) return 0;
    const auto n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                       static_cast<int>(text.size()), nullptr, 0);
    require(n > 0, "文本必须使用有效的 UTF-8 编码");
    return n;
}

struct IgnoreCase {
    bool operator()(const std::wstring& a, const std::wstring& b) const {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    }
};

void safeLeaf(const std::wstring& name) {
    require(!name.empty() && name.size() <= 255 && name.back() != L'.' && name.back() != L' ' &&
        name.find_first_of(L"<>:\"/\\|?*") == name.npos &&
        std::none_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; }),
        "文件名必须为有效的单个文件名，不能含路径或设备标记");
    auto stem = name.substr(0, name.find(L'.'));
    while (!stem.empty() && stem.back() == L' ') stem.pop_back();
    for (auto& c : stem) if (c >= L'a' && c <= L'z') c -= L'a' - L'A';
    const bool serial = stem.size() == 4 && (stem.starts_with(L"COM") || stem.starts_with(L"LPT")) &&
        std::wstring_view(L"0123456789¹²³").find(stem.back()) != View::npos;
    require(!stem.empty() && !serial && stem != L"CON" && stem != L"PRN" && stem != L"AUX" &&
            stem != L"NUL" && stem != L"CONIN$" && stem != L"CONOUT$", "文件名不能使用设备保留名");
}

std::wstring leaf(View name) {
    std::wstring result(checkText(name, 1024), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()),
                        result.data(), static_cast<int>(result.size()));
    safeLeaf(result);
    return result;
}

Kind fileKind(const fs::path& name) {
    const auto ext = name.extension().wstring();
    if (!_wcsicmp(ext.c_str(), L".png")) return Kind::Image;
    if (!_wcsicmp(ext.c_str(), L".wav")) return Kind::Audio;
    if (!_wcsicmp(ext.c_str(), L".lua")) return Kind::Lua;
    throw std::runtime_error("资源仅支持 PNG、PCM WAV 和 UTF-8 Lua");
}

fs::path location(const fs::path& path, const wchar_t* extension) {
    safeLeaf(path.filename().wstring());
    require(path.native().find(L'\0') == std::wstring::npos &&
            !_wcsicmp(path.extension().c_str(), extension), "项目文件须用 .fuya，可执行文件须用 .exe");
    return fs::absolute(path);
}

// The project directory is the chosen root. Neither its assets child nor the
// leaf files may redirect reads or writes via a symlink or junction.
bool present(const fs::path& path, bool directory = false) {
    const auto attrs = GetFileAttributesW(path.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        const auto code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) return false;
        throw std::runtime_error("无法访问 " + utf8(path) + "，错误码 " + std::to_string(code));
    }
    require(!(attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
            static_cast<bool>(attrs & FILE_ATTRIBUTE_DIRECTORY) == directory,
            "拒绝链接、联接或错误的文件类型 " + utf8(path));
    return true;
}

struct Handle {
    HANDLE value;
    ~Handle() { if (value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};

std::string readFile(const fs::path& path, std::size_t limit) {
    require(present(path), "找不到文件 " + utf8(path));
    Handle h{CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    LARGE_INTEGER n{};
    require(h.value != INVALID_HANDLE_VALUE && GetFileSizeEx(h.value, &n), "无法读取 " + utf8(path));
    require(n.QuadPart >= 0 && static_cast<std::size_t>(n.QuadPart) <= limit,
            "文件超过大小限制 " + utf8(path));
    std::string result(static_cast<std::size_t>(n.QuadPart), '\0');
    DWORD got{};
    require(ReadFile(h.value, result.data(), static_cast<DWORD>(result.size()), &got, nullptr) &&
            got == result.size(), "文件读取不完整 " + utf8(path));
    return result;
}

// Stage on the destination volume, so a failed write or resource update never
// truncates the user's document, a previous build, or the template executable.
class Staged {
public:
    fs::path path;
    Staged(const Staged&) = delete;
    Staged& operator=(const Staged&) = delete;

    explicit Staged(const fs::path& destination) {
        GUID token{};
        wchar_t id[40]{};
        require(SUCCEEDED(CoCreateGuid(&token)) && StringFromGUID2(token, id, 40), "创建临时文件名失败");
        path = destination.parent_path() / (std::wstring(L".fuya-") + id + L".tmp");
    }
    void write(View bytes) {
        Handle h{CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        require(h.value != INVALID_HANDLE_VALUE, "无法创建临时文件 " + utf8(path));
        owned_ = true;
        DWORD sent{};
        require(WriteFile(h.value, bytes.data(), static_cast<DWORD>(bytes.size()), &sent, nullptr) &&
                sent == bytes.size() && FlushFileBuffers(h.value), "临时文件写入失败，请检查剩余空间");
    }
    void commit(const fs::path& destination, bool replace) {
        require(MoveFileExW(path.c_str(), destination.c_str(),
                           MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0)),
                "无法提交文件，请关闭占用此文件的程序 " + utf8(destination));
        owned_ = false;
    }
    ~Staged() { if (owned_) DeleteFileW(path.c_str()); }
private:
    bool owned_{};
};

void checkPng(const std::string& data) {
    require(data.size() >= 45 && data.starts_with(View("\x89PNG\r\n\x1a\n", 8)) &&
            data.ends_with(View("\0\0\0\0IEND\xae\x42\x60\x82", 12)), "PNG 文件头或结束块无效");
    struct ComScope {
        HRESULT hr{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
        ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
    } com;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT w{}, h{};
    require(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<char*>(data.data())),
                                                   static_cast<DWORD>(data.size()))) &&
            SUCCEEDED(factory->CreateDecoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &decoder)) &&
            SUCCEEDED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)),
            "PNG 解码失败");
    require(w && h && w <= 4096 && h <= 4096, "PNG 宽高必须在 1 至 4096 像素之间");
    ComPtr<IWICBitmapSource> bitmap;
    require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, frame.Get(), &bitmap)),
            "无法转换 PNG 像素");
    std::vector<BYTE> rows(w * 4 * 16);
    for (UINT y = 0; y < h; y += 16) {
        WICRect block{0, static_cast<INT>(y), static_cast<INT>(w), static_cast<INT>(std::min(16U, h - y))};
        require(SUCCEEDED(bitmap->CopyPixels(&block, w * 4, static_cast<UINT>(rows.size()), rows.data())),
                "PNG 像素数据损坏");
    }
}

unsigned readLE(View data, std::size_t offset, int count = 4) {
    require(offset <= data.size() && data.size() - offset >= static_cast<std::size_t>(count),
            "数据不完整");
    unsigned value = 0;
    for (int i = 0; i < count; ++i)
        value |= static_cast<unsigned>(static_cast<unsigned char>(data[offset + i])) << (8 * i);
    return value;
}

void checkWav(View data) {
    require(data.size() >= 44 && data.starts_with("RIFF") && data.substr(8, 4) == "WAVE" &&
            readLE(data, 4) == data.size() - 8, "WAV 文件头或长度无效");
    unsigned align = 0, audio = 0;
    for (std::size_t i = 12; i < data.size();) {
        const auto id = data.substr(i, 4);
        const unsigned n = readLE(data, i + 4);
        i += 8;
        require(n <= data.size() - i && n + (n & 1) <= data.size() - i, "WAV 数据块越界");
        if (id == "fmt ") {
            require(!align && n >= 16 && readLE(data, i, 2) == 1, "WAV 仅支持未压缩 PCM 格式");
            const auto channels = readLE(data, i + 2, 2), rate = readLE(data, i + 4);
            const auto bits = readLE(data, i + 14, 2);
            align = channels * bits / 8;
            require((channels == 1 || channels == 2) && (bits == 8 || bits == 16) &&
                    rate >= 8000 && rate <= 96000 && readLE(data, i + 12, 2) == align &&
                    readLE(data, i + 8) == rate * align,
                    "WAV 需要 8–96 kHz、8 或 16 位的单声道或双声道 PCM");
        } else if (id == "data") {
            require(align && n && !audio && n % align == 0, "WAV 音频帧不完整或数据块重复");
            audio = n;
        }
        i += n + (n & 1);
    }
    require(audio > 0, "WAV 没有音频数据");
}

std::size_t limitFor(Kind kind) { return kind == Kind::Lua ? MiB : maxClip; }

void checkAsset(const Asset& a) {
    try {
        require(a.data.size() <= limitFor(a.kind), "资源超过大小限制");
        if (a.kind == Kind::Image) checkPng(a.data);
        else if (a.kind == Kind::Audio) checkWav(a.data);
        else checkText(a.data, MiB);
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(a.name + " — " + error.what());
    }
}

void validate(const Project& p) {
    checkText(p.title);
    require(p.width > 0 && p.height > 0 && p.width <= 16384 && p.height <= 16384 &&
            p.background <= 0xffffff && p.goal >= 0 && p.lives >= 0, "画布、颜色、目标或生命值无效");
    require(p.entities.size() <= maxEntities && p.assets.size() <= maxFiles, "实体或资源数量超过限制");
    std::set<std::wstring, IgnoreCase> names;
    for (auto& a : p.assets) {
        const auto name = leaf(a.name);
        require(fileKind(name) == a.kind, "资源扩展名与类型不一致 " + a.name);
        require(names.insert(name).second, "资源文件名重复 " + a.name);
    }
    std::set<int> ids;
    for (auto& e : p.entities) {
        require(e.id > 0 && e.id < INT_MAX && ids.insert(e.id).second, "实体 ID 无效或重复");
        require(e.color <= 0xffffff && e.shape >= Shape::Box && e.shape <= Shape::Spikes, "实体颜色或形状无效");
        for (const float value : {e.x, e.y, e.w, e.h, e.angle, e.vx, e.vy, e.gravity, e.speed})
            require(std::isfinite(value) && std::abs(value) <= 1e6f, "实体参数超出有效范围");
        require(e.w > 0 && e.h > 0, "实体宽高必须为正数");
        checkText(e.name);
        checkText(e.text);
        const auto reference = [&](const std::string& name, Kind expected) {
            if (name.empty()) return;
            checkText(name, 1024);
            const auto* a = p.asset(name);
            require(a && a->kind == expected, "缺失或类型不匹配的资源引用 " + name);
        };
        reference(e.image, Kind::Image);
        reference(e.sound, Kind::Audio);
        reference(e.script, Kind::Lua);
    }
}

// Version 1 uses fixed-width little-endian words and length-prefixed UTF-8.
// The asset manifest is independent of the file contents to permit live edits.
struct Writer {
    std::string data;
    void word(unsigned x) {
        for (int n = 0; n < 32; n += 8) data.push_back(static_cast<char>(x >> n));
    }
    void blob(View s) {
        word(static_cast<unsigned>(s.size()));
        data.append(s);
    }
    void real(float value) { word(std::bit_cast<unsigned>(value)); }
};

struct Reader {
    View rest;
    View take(std::size_t bytes) {
        require(bytes <= rest.size(), "项目数据截断");
        const auto s = rest.substr(0, bytes);
        rest.remove_prefix(bytes);
        return s;
    }
    unsigned word() { return readLE(take(4), 0); }
    unsigned count(unsigned limit) {
        const auto n = word();
        require(n <= limit, "项目字段或数量超出上限");
        return n;
    }
    int integer() { return static_cast<int>(count(INT_MAX)); }
    bool flag() { return count(1) != 0; }
    float real() { return std::bit_cast<float>(word()); }
    View blob(std::size_t limit) {
        const auto n = word();
        require(n <= limit, "项目数据段过大");
        return take(n);
    }
    std::string text() { return std::string(blob(65536)); }
    void header(View magic) {
        require(take(magic.size()) == magic, "无法识别 Fuya 文件");
        require(word() == version, "不支持此 Fuya 文件版本");
    }
    void end() const { require(rest.empty(), "项目包含多余数据"); }
};

std::string encode(const Project& p) {
    validate(p);
    Writer out{"FUYA"};
    out.word(version);
    out.blob(p.title); out.word(p.background);
    out.word(p.width); out.word(p.height); out.word(p.goal); out.word(p.lives);
    out.word(p.stars); out.word(p.hud);
    out.word(static_cast<unsigned>(p.entities.size()));
    for (auto& e : p.entities) {
        out.word(e.id); out.blob(e.name);
        out.real(e.x); out.real(e.y); out.real(e.w); out.real(e.h); out.real(e.angle);
        out.word(e.color); out.word(e.visible); out.word(static_cast<unsigned>(e.shape));
        out.blob(e.text); out.blob(e.image); out.blob(e.script); out.blob(e.sound);
        out.word(e.body); out.word(e.collider); out.word(e.control);
        out.word(e.pickup); out.word(e.hazard); out.word(e.bounce);
        out.real(e.vx); out.real(e.vy); out.real(e.gravity); out.real(e.speed);
        require(out.data.size() <= maxDocument, "项目文档超过 8 MiB");
    }
    out.word(static_cast<unsigned>(p.assets.size()));
    std::size_t total = 0;
    for (auto& a : p.assets) {
        total += a.data.size();
        require(total <= maxAssets, "资源总量超过 128 MiB");
        checkAsset(a);
        out.blob(a.name); out.word(static_cast<unsigned>(a.kind));
    }
    require(out.data.size() <= maxDocument, "项目文档超过 8 MiB");
    return std::move(out.data);
}

Project decode(View bytes) {
    Reader in{bytes};
    in.header("FUYA");
    Project p;
    p.title = in.text(); p.background = in.word();
    p.width = in.integer(); p.height = in.integer(); p.goal = in.integer(); p.lives = in.integer();
    p.stars = in.flag(); p.hud = in.flag();
    p.entities.resize(in.count(maxEntities));
    for (auto& e : p.entities) {
        e.id = in.integer(); e.name = in.text();
        e.x = in.real(); e.y = in.real(); e.w = in.real(); e.h = in.real(); e.angle = in.real();
        e.color = in.word(); e.visible = in.flag(); e.shape = static_cast<Shape>(in.word());
        e.text = in.text(); e.image = in.text(); e.script = in.text(); e.sound = in.text();
        e.body = in.flag(); e.collider = in.flag(); e.control = in.flag();
        e.pickup = in.flag(); e.hazard = in.flag(); e.bounce = in.flag();
        e.vx = in.real(); e.vy = in.real(); e.gravity = in.real(); e.speed = in.real();
    }
    p.assets.resize(in.count(maxFiles));
    for (auto& a : p.assets) {
        a.name = in.text(); a.kind = static_cast<Kind>(in.word());
    }
    in.end();
    validate(p); // Validate all leaf names and references before touching assets/.
    return p;
}

template<class Source>
void fillAssets(Project& p, Source source) {
    std::size_t left = maxAssets;
    for (auto& a : p.assets) {
        a.data = source(a, std::min(left, limitFor(a.kind)));
        left -= a.data.size();
        checkAsset(a);
    }
}

View resource(HMODULE module) {
    const auto entry = FindResourceW(module, resourceName, MAKEINTRESOURCEW(10)); // RT_RCDATA
    require(entry != nullptr, "未找到内嵌游戏，请从 Fuya Studio 导出游戏");
    const auto size = SizeofResource(module, entry);
    require(size > 0 && size <= maxPack, "内嵌游戏包大小无效");
    const auto data = LoadResource(module, entry);
    const auto* bytes = data ? static_cast<const char*>(LockResource(data)) : nullptr;
    require(bytes != nullptr, "无法读取内嵌游戏");
    return {bytes, size};
}

struct Mapping {
    HMODULE handle;
    explicit Mapping(const fs::path& file)
        : handle(LoadLibraryExW(file.c_str(), nullptr,
                                LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)) {}
    ~Mapping() { if (handle) FreeLibrary(handle); }
};

Project unpack(View bytes) {
    Reader in{bytes};
    in.header("FYPK");
    auto next = decode(in.blob(maxDocument));
    fillAssets(next, [&](const Asset&, std::size_t limit) { return std::string(in.blob(limit)); });
    in.end();
    return next;
}

void checkPreviousBuild(const fs::path& file) {
    const Mapping prior(file);
    try {
        require(prior.handle != nullptr, "无法读取文件");
        unpack(resource(prior.handle));
    } catch (const std::runtime_error&) {
        throw std::runtime_error("只能覆盖此前导出的同版本 Fuya 游戏，请另选文件名");
    }
}

void addResource(const fs::path& file, std::string& pack) {
    const auto update = BeginUpdateResourceW(file.c_str(), FALSE);
    require(update != nullptr, "无法打开播放器模板，请检查是否为有效的 Windows 程序");
    const BOOL added = UpdateResourceW(update, MAKEINTRESOURCEW(10), resourceName,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL), pack.data(), static_cast<DWORD>(pack.size()));
    const BOOL done = EndUpdateResourceW(update, !added);
    require(added && done, "写入游戏资源失败");
    // Map as data only. The template is never executed or loaded as a code module.
    const Mapping check(file);
    require(check.handle && resource(check.handle) == pack, "写入后校验内嵌资源失败");
}
} // namespace

bool importAsset(Project& p, const fs::path& source, std::string& error) {
    return attempt(error, [&] {
        require(p.assets.size() < maxFiles, "单个项目最多包含 256 个资源");
        const auto name = source.filename();
        safeLeaf(name.wstring());
        require(source.native().find(L'\0') == std::wstring::npos, "资源路径包含空字符");
        Asset asset{utf8(name), fileKind(name), {}};
        std::size_t left = maxAssets;
        for (auto& a : p.assets) {
            const auto old = leaf(a.name);
            require(CompareStringOrdinal(old.c_str(), -1, name.c_str(), -1, TRUE) != CSTR_EQUAL,
                    "同名资源已存在，请先重命名 " + asset.name);
            require(a.data.size() <= left, "资源总量超过 128 MiB");
            left -= a.data.size();
        }
        asset.data = readFile(source, std::min(left, limitFor(asset.kind)));
        checkAsset(asset);
        p.assets.push_back(std::move(asset));
    });
}

bool saveProject(const Project& p, const fs::path& document, std::string& error) {
    return attempt(error, [&] {
        const auto path = location(document, L".fuya");
        const auto manifest = encode(p);
        const auto dir = path.parent_path() / L"assets";
        fs::create_directories(path.parent_path());
        const bool replace = present(path);
        if (replace) decode(readFile(path, maxDocument)); // Protect unrelated or newer files.
        if (!p.assets.empty() && !present(dir, true))
            require(fs::create_directory(dir), "无法创建 assets 目录");
        std::vector<const Asset*> missing;
        for (auto& a : p.assets) {
            const auto file = dir / leaf(a.name);
            if (!present(file)) missing.push_back(&a);
            else require(readFile(file, limitFor(a.kind)) == a.data,
                         "资源文件已有不同内容，请重新载入或重命名 " + a.name);
        }

        Staged next(path);
        next.write(manifest);
        // Assets are additive. Commit the document last, after all required files exist.
        for (const auto* a : missing) {
            const auto file = dir / leaf(a->name);
            Staged asset(file);
            asset.write(a->data);
            asset.commit(file, false);
        }
        next.commit(path, replace);
    });
}

bool loadProject(Project& p, const fs::path& document, std::string& error) {
    return attempt(error, [&] {
        const auto path = location(document, L".fuya");
        auto next = decode(readFile(path, maxDocument));
        const auto dir = path.parent_path() / L"assets";
        if (!next.assets.empty()) require(present(dir, true), "项目缺少 assets 目录");
        fillAssets(next, [&](const Asset& a, std::size_t limit) {
            return readFile(dir / leaf(a.name), limit);
        });
        p = std::move(next);
    });
}

bool exportGame(const Project& p, const fs::path& player, const fs::path& output, std::string& error) {
    return attempt(error, [&] {
        const auto base = location(player, L".exe"), target = location(output, L".exe");
        require(present(base), "找不到播放器 " + utf8(base));
        const bool replace = present(target);
        require(!replace || !fs::equivalent(base, target), "不能覆盖播放器模板，请另选导出文件名");
        if (replace) checkPreviousBuild(target);
        Writer pack{"FYPK"};
        pack.word(version);
        pack.blob(encode(p));
        for (auto& a : p.assets) pack.blob(a.data);

        fs::create_directories(target.parent_path());
        Staged result(target);
        result.write(readFile(base, 64 * MiB));
        addResource(result.path, pack.data);
        result.commit(target, replace);
    });
}

bool embeddedProject(Project& p, std::string& error) {
    return attempt(error, [&] {
        p = unpack(resource(GetModuleHandleW(nullptr)));
    });
}

} // namespace fuya::studio
