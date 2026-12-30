#include "fuya/gltf.hpp"
#include "fuya/project.hpp"
#include "fuya/rigid.hpp"
#include "fuya/dynamics.hpp"
#include "fuya/prefab3d.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <json.hpp>
#include <wrl/client.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <cstring>

#include <bit>
#include <cstdint>
#include <set>
#include <map>
#include <utility>

namespace fuya::studio {
std::string fbxToObj(std::string_view bytes);
namespace {
using Microsoft::WRL::ComPtr;
using View = std::string_view;

constexpr std::size_t MiB = 1024U * 1024;
constexpr std::size_t maxDocument = 8 * MiB, maxClip = 32 * MiB, maxAssets = 512 * MiB;
constexpr std::size_t maxPack = maxDocument + maxAssets + 4 * 4096 + 16;
constexpr unsigned maxEntities = 4096, maxFiles = 4096, version = 20;
constexpr unsigned maxBehaviors = 16, maxBehaviorParams = 32, maxParamKey = 40, maxFunctions = 16;
constexpr unsigned maxScenes = 64, maxPrefabs = 512, maxTotal = 16384, maxKeys = 64;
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
    if (!_wcsicmp(ext.c_str(), L".obj") || !_wcsicmp(ext.c_str(), L".glb") || !_wcsicmp(ext.c_str(), L".gltf")) return Kind::Mesh;
    throw std::runtime_error("资源支持 PNG、JPEG、BMP、TIFF、PCM WAV、MP3、OBJ、FBX、glTF/GLB 和 UTF-8 Lua");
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

// Resolve only explicit local dependencies at import time. Pack them into the
// document so runtime loading never follows a URL or walks the file system.
std::string localGltf(const fs::path& source, std::string bytes, size_t limit) {
    using Json=nlohmann::json;
    try {
        auto doc=Json::parse(bytes,[](int depth,Json::parse_event_t,Json&){
            require(depth<96,"glTF 层级过深");return true;
        });
        require(doc.is_object(),"无效的 glTF 文档");
        bool changed=false;
        size_t reserved=bytes.size();
        for(auto key:{"buffers","images"}) {
            if(!doc.contains(key)) continue;
            const bool texture=std::string_view(key)=="images";
            auto& entries=doc.at(key);
            require(entries.is_array()&&entries.size()<=(texture?128u:256u),"glTF 外部依赖数量超限");
            for(auto& e:entries){
                if(!e.contains("uri"))continue;
                const auto& uri=e.at("uri").get_ref<const std::string&>();
                if(uri.starts_with("data:"))continue;
                require(!uri.empty()&&uri.size()<=2048,"无效的 glTF 路径");
                std::string decoded;
                auto digit=[](char c)->int{
                    if(c>='0'&&c<='9')return c-'0';
                    if(c>='A'&&c<='F')return 10+c-'A';
                    if(c>='a'&&c<='f')return 10+c-'a';
                    throw std::runtime_error("glTF 路径转义无效");
                };
                for(size_t i=0;i<uri.size();++i){
                    if(uri[i]!='%')decoded+=uri[i];
                    else{
                        require(i+2<uri.size(),"glTF 路径转义不完整");
                        decoded+=char(digit(uri[i+1])*16+digit(uri[i+2]));i+=2;
                    }
                }
                fs::path target=fs::absolute(source).parent_path();
                std::string_view rest=decoded;
                while(true){
                    auto slash=rest.find_first_of("/\\");
                    auto part=rest.substr(0,slash);
                    require(!part.empty()&&part!="..","glTF 依赖须在模型所在目录内");
                    if(part!=".")target/=leaf(part);
                    if(slash==rest.npos)break;
                    require(present(target,true),"缺少 glTF 目录 "+utf8(target));
                    rest.remove_prefix(slash+1);
                }
                const auto ext=target.extension().wstring();
                const bool png=!_wcsicmp(ext.c_str(),L".png");
                const bool jpg=!_wcsicmp(ext.c_str(),L".jpg")||!_wcsicmp(ext.c_str(),L".jpeg");
                require(texture?(png||jpg):!_wcsicmp(ext.c_str(),L".bin"),
                        "glTF 仅可引用本地 BIN、PNG 或 JPEG 文件");
                require(reserved<limit,"glTF 打包后超过资源容量");
                const auto raw=readFile(target,limit-reserved);
                require(!raw.empty(),"glTF 依赖为空 "+utf8(target));
                if(!texture)require(raw.size()==e.at("byteLength").get<size_t>(),"glTF BIN 文件大小与声明不符");
                std::string prefix=texture?(png?"data:image/png;base64,":"data:image/jpeg;base64,"):"data:application/octet-stream;base64,";
                DWORD size=DWORD(4*((raw.size()+2)/3)+1);
                require(size+prefix.size()<=limit-reserved+uri.size()+1,"glTF 打包后超过 32 MiB 或项目剩余容量");
                std::string encoded(size,'\0');
                require(CryptBinaryToStringA(reinterpret_cast<const BYTE*>(raw.data()),DWORD(raw.size()),
                    CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,encoded.data(),&size)!=0,"glTF 依赖编码失败");
                encoded.resize(size);
                reserved=reserved-uri.size()+prefix.size()+encoded.size();
                e["uri"]=prefix+encoded;
                changed=true;
            }
        }
        if(changed)return doc.dump();
        return bytes;
    }catch(const Json::exception&){
        throw std::runtime_error("glTF 文档或依赖描述无效");
    }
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


// A save in place is the only operation that migrates an older document.
// Preserve the original manifest, never the new serialization. Assets are
// additive and still resolve beside the original project after a restore.
void retainManifest(const fs::path& document, unsigned revision, View original) {
    auto directory=document.parent_path();
    const auto label=L"project-v"+std::to_wstring(revision);
    for(const auto* name:{L".codex",L"migrations",label.c_str()}){
        directory/=name;
        if(!present(directory,true)){
            fs::create_directory(directory);
            require(present(directory,true),"无法创建升级备份目录，请另存项目");
        }
    }
    const auto target=directory/document.filename();
    if(present(target)){
        require(readFile(target,maxDocument)==original,"同名的旧版项目备份内容不同，请另存项目");
        return;
    }
    Staged copy(target);
    copy.write(original);
    copy.commit(target,false);
}

struct ComScope {
    HRESULT hr{CoInitializeEx(nullptr, COINIT_MULTITHREADED)};
    ~ComScope() { if (SUCCEEDED(hr)) CoUninitialize(); }
};

const GUID* imageContainer(const fs::path& file) {
    const auto ext = file.extension().wstring();
    if (!_wcsicmp(ext.c_str(), L".jpg") || !_wcsicmp(ext.c_str(), L".jpeg")) return &GUID_ContainerFormatJpeg;
    if (!_wcsicmp(ext.c_str(), L".bmp")) return &GUID_ContainerFormatBmp;
    if (!_wcsicmp(ext.c_str(), L".tif") || !_wcsicmp(ext.c_str(), L".tiff")) return &GUID_ContainerFormatTiff;
    return nullptr;
}

// Convert once, at import. Never ask a decoder to reopen a path or fetch a URL.
std::string encodePng(std::string& bytes, const GUID& container, std::size_t limit) {
    ComScope com;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT count{}, w{}, h{};
    if (container == GUID_ContainerFormatJpeg)
        require(bytes.starts_with("\xff\xd8\xff"), "JPEG 文件头无效");
    require(!bytes.empty() &&
            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->CreateStream(&stream)) &&
            SUCCEEDED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) &&
            SUCCEEDED(factory->CreateDecoder(container, &GUID_VendorMicrosoft, &decoder)) &&
            SUCCEEDED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) &&
            SUCCEEDED(decoder->GetFrameCount(&count)) && count &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && SUCCEEDED(frame->GetSize(&w, &h)),
            "无法解码图片，请检查文件格式和扩展名");
    require(count == 1, "请先将多页 TIFF 拆分为单页图片");
    require(w && h && w <= 4096 && h <= 4096, "图片宽高必须在 1 至 4096 像素之间");

    // Bake camera orientation before discarding metadata in the game texture.
    ComPtr<IWICBitmapSource> bitmap;
    require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &bitmap)),
            "无法转换图片色彩格式");
    ComPtr<IWICMetadataQueryReader> metadata;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&metadata))) {
        PROPVARIANT orientation{};
        const auto key = container == GUID_ContainerFormatJpeg ? L"/app1/ifd/{ushort=274}" : L"/ifd/{ushort=274}";
        metadata->GetMetadataByName(key, &orientation);
        const unsigned value = orientation.vt == VT_UI2 ? orientation.uiVal : 1;
        PropVariantClear(&orientation);
        if (value >= 2 && value <= 8) {
            constexpr unsigned ops[]{0, 0, WICBitmapTransformFlipHorizontal, WICBitmapTransformRotate180,
                WICBitmapTransformFlipVertical, WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal,
                WICBitmapTransformRotate90, WICBitmapTransformRotate90 | WICBitmapTransformFlipVertical,
                WICBitmapTransformRotate270};
            ComPtr<IWICBitmapFlipRotator> rotated;
            require(SUCCEEDED(factory->CreateBitmapFlipRotator(&rotated)) &&
                    SUCCEEDED(rotated->Initialize(bitmap.Get(), static_cast<WICBitmapTransformOptions>(ops[value]))) &&
                    SUCCEEDED(rotated->GetSize(&w, &h)), "无法应用图片方向信息");
            bitmap = rotated;
        }
    }
    ComPtr<IStream> output;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> target;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    STATSTG stat{};
    require(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &output)) &&
            SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft, &encoder)) &&
            SUCCEEDED(encoder->Initialize(output.Get(), WICBitmapEncoderNoCache)) &&
            SUCCEEDED(encoder->CreateNewFrame(&target, nullptr)) && SUCCEEDED(target->Initialize(nullptr)) &&
            SUCCEEDED(target->SetSize(w, h)) && SUCCEEDED(target->SetPixelFormat(&format)) &&
            SUCCEEDED(target->WriteSource(bitmap.Get(), nullptr)) && SUCCEEDED(target->Commit()) &&
            SUCCEEDED(encoder->Commit()) && SUCCEEDED(output->Stat(&stat, STATFLAG_NONAME)),
            "无法生成 PNG 贴图");
    require(stat.cbSize.QuadPart <= limit, "转换后的 PNG 超过单文件 32 MiB 或项目剩余容量");
    std::string png(static_cast<std::size_t>(stat.cbSize.QuadPart), '\0');
    ULONG got{};
    require(SUCCEEDED(output->Seek({}, STREAM_SEEK_SET, nullptr)) &&
            SUCCEEDED(output->Read(png.data(), static_cast<ULONG>(png.size()), &got)) && got == png.size(),
            "无法读取转换后的 PNG");
    return png;
}

std::string decodeMp3(View bytes, std::size_t limit) {
    require(bytes.size() >= 4 && (bytes.starts_with("ID3") ||
            (static_cast<unsigned char>(bytes[0]) == 0xff && (bytes[1] & 0xe6) == 0xe2)),
            "MP3 文件头无效");
    ComScope com;
    struct MediaScope {
        HRESULT hr{MFStartup(MF_VERSION, MFSTARTUP_LITE)};
        ~MediaScope() { if (SUCCEEDED(hr)) MFShutdown(); }
    } media;
    require(SUCCEEDED(media.hr), "无法启动 Windows 媒体组件，请改用 PCM WAV");
    ComPtr<IStream> stream;
    ComPtr<IMFByteStream> input;
    ComPtr<IMFAttributes> props;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> native, request, actual;
    constexpr DWORD track = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    GUID subtype{};
    ULONG written{};
    require(SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) &&
            SUCCEEDED(stream->Write(bytes.data(), static_cast<ULONG>(bytes.size()), &written)) &&
            written == bytes.size() && SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)) &&
            SUCCEEDED(MFCreateMFByteStreamOnStream(stream.Get(), &input)) && SUCCEEDED(input.As(&props)) &&
            SUCCEEDED(props->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"audio/mpeg")) &&
            SUCCEEDED(MFCreateSourceReaderFromByteStream(input.Get(), nullptr, &reader)) &&
            SUCCEEDED(reader->GetNativeMediaType(track, 0, &native)) &&
            SUCCEEDED(native->GetGUID(MF_MT_SUBTYPE, &subtype)) && subtype == MFAudioFormat_MP3,
            "无法识别 MP3 音频，请检查编码");
    require(SUCCEEDED(MFCreateMediaType(&request)) &&
            SUCCEEDED(request->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio)) &&
            SUCCEEDED(request->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM)) &&
            SUCCEEDED(request->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16)) &&
            SUCCEEDED(reader->SetCurrentMediaType(track, nullptr, request.Get())) &&
            SUCCEEDED(reader->GetCurrentMediaType(track, &actual)), "无法将 MP3 转为 16 位 PCM");
    const unsigned channels = MFGetAttributeUINT32(actual.Get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
    const unsigned rate = MFGetAttributeUINT32(actual.Get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    require((channels == 1 || channels == 2) && rate >= 8000 && rate <= 96000 &&
            MFGetAttributeUINT32(actual.Get(), MF_MT_AUDIO_BITS_PER_SAMPLE, 0) == 16, "MP3 声道或采样率无效");
    const unsigned align = channels * 2;
    std::string wav(44, '\0');
    unsigned empty{};
    for (;;) {
        ComPtr<IMFSample> sample;
        DWORD flags{};
        require(SUCCEEDED(reader->ReadSample(track, 0, nullptr, &flags, nullptr, &sample)) &&
                !(flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)),
                "MP3 解码失败或中途切换了音频格式");
        if (sample) {
            ComPtr<IMFMediaBuffer> buffer;
            DWORD n{};
            require(SUCCEEDED(sample->ConvertToContiguousBuffer(&buffer)) &&
                    SUCCEEDED(buffer->GetCurrentLength(&n)) && n && n % align == 0,
                    "解码后的 PCM 帧不完整");
            require(wav.size() + n <= limit, "解码后的 WAV 超过单文件 32 MiB 或项目剩余容量，请缩短音效");
            const auto offset = wav.size();
            wav.resize(offset + n);
            BYTE* pcm{};
            require(SUCCEEDED(buffer->Lock(&pcm, nullptr, nullptr)), "无法读取解码音频");
            std::memcpy(wav.data() + offset, pcm, n);
            buffer->Unlock();
            empty = 0;
        } else {
            require(++empty <= 32, "音频流没有输出有效采样");
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    require(wav.size() > 44, "MP3 未包含音频采样");
    const auto size = static_cast<unsigned>(wav.size());
    auto put = [&](unsigned at, unsigned value, unsigned n = 4) {
        for (unsigned i = 0; i < n; ++i) wav[at + i] = static_cast<char>(value >> (8 * i));
    };
    wav.replace(0, 4, "RIFF"); put(4, size - 8); wav.replace(8, 8, "WAVEfmt ");
    put(16, 16); put(20, 1, 2); put(22, channels, 2); put(24, rate); put(28, rate * align);
    put(32, align, 2); put(34, 16, 2); wav.replace(36, 4, "data"); put(40, size - 44);
    return wav;
}

void checkPng(const std::string& data, Asset* prepared, std::size_t* remaining) {
    require(data.size() >= 45 && data.starts_with(View("\x89PNG\r\n\x1a\n", 8)) &&
            data.ends_with(View("\0\0\0\0IEND\xae\x42\x60\x82", 12)), "PNG 文件头或结束块无效");
    ComScope com;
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
    const std::size_t size=std::size_t(w)*h*4;
    if (prepared && remaining && size<=*remaining) {
        auto image=std::make_shared<ImagePixels>();
        image->width=w;
        image->height=h;
        image->rgba.resize(size);
        require(SUCCEEDED(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA,frame.Get(),&bitmap)) &&
                SUCCEEDED(bitmap->CopyPixels(nullptr,w*4,static_cast<UINT>(size),image->rgba.data())),
                "PNG 像素数据损坏");
        *remaining-=size;
        prepared->decoded=std::move(image);
        return;
    }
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

void checkAsset(const Asset& a, Asset* prepared=nullptr, std::size_t* remaining=nullptr) {
    try {
        require(a.data.size() <= limitFor(a.kind), "资源超过大小限制");
        if (a.kind == Kind::Image) checkPng(a.data,prepared,remaining);
        else if (a.kind == Kind::Audio) checkWav(a.data);
        else if(a.kind==Kind::Mesh){
            std::vector<Vertex3D> vertices;std::string error;
            if(gltfName(a.name)){
                GltfModel model;
                if(!parseGltf(a.data,model,error))throw std::runtime_error(error);
                if (prepared) prepared->parsedGltf=std::make_shared<GltfModel>(std::move(model));
            } else {
                if(!parseObj(a.data,vertices,error))throw std::runtime_error(error);
                if (prepared) prepared->parsedObj=std::make_shared<std::vector<Vertex3D>>(std::move(vertices));
            }
        }else checkText(a.data, MiB);
    } catch (const std::runtime_error& error) {
        throw std::runtime_error(a.name + " — " + error.what());
    }
}

bool validId(int id) {
    return id > 0 && id < INT_MAX;
}

bool finiteValue(float value) {
    return std::isfinite(value) && std::abs(value) <= 1e6f;
}

bool validParamKey(View key) {
    constexpr View letters = "_ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    return !key.empty() && key.size() <= maxParamKey && letters.find(key.front()) != View::npos &&
           key.find_first_not_of("_ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789") == View::npos;
}

// Bound the decoded representation as well as the compact on-disk bytes.
// Shared across scenes and prefabs; charge before allocating each container.
struct ComponentBudget {
    std::size_t components{65536}, nodes{65536}, parameters{262144}, functions{16384};
    void take(std::size_t& left, std::size_t count) {
        require(count <= left, "工程的组件、参数或逻辑节点总数超过限制");
        left -= count;
    }
};

void validate(const Project& p) {
    checkText(p.title);
    require(p.width > 0 && p.height > 0 && p.width <= 16384 && p.height <= 16384, "画布尺寸无效");
    require(p.scenes.size() < maxScenes && p.prefabs.size() <= maxPrefabs &&
            p.assets.size() <= maxFiles, "场景、预制体或资源数量超过限制");
    std::set<std::wstring, IgnoreCase> names;
    std::map<View,const Asset*> byName;
    auto resolve=[&](View key)->const Asset*{
        auto it=byName.find(key);return it==byName.end()?nullptr:it->second;
    };
    for (auto& a : p.assets) {
        byName.emplace(a.name,&a);
        const auto name = leaf(a.name);
        require(fileKind(name) == a.kind, "资源扩展名与类型不一致 " + a.name);
        require(names.insert(name).second, "资源文件名重复 " + a.name);
    }

    // Scene links can form cycles (e.g. menu -> finish -> menu). Gather all
    // IDs before checking the references, without traversing the graph.
    std::set<int> scenes, prefabs;
    const auto registerScene = [&](const Scene& s) {
        require(validId(s.sceneId) && scenes.insert(s.sceneId).second, "场景 ID 无效或重复");
    };
    registerScene(p);
    for (auto& s : p.scenes) registerScene(s);
    require(scenes.contains(p.entry), "启动场景不存在");
    const auto checkLink = [&](int id) {
        require(!id || scenes.contains(id), "目标场景不存在 " + std::to_string(id));
    };
    ComponentBudget budget;
    const auto checkComponents = [&](const auto& owner,int dimension) {
        const auto& components = owner.behaviors;
        if (components.empty()) return;
        budget.take(budget.components, components.size());
        std::string reason;
        if (!validateComponents(components, reason, dimension)) throw std::runtime_error(owner.name + " • " + reason);
        for (const auto& b : components) {
            budget.take(budget.parameters, b.params.size());
            budget.take(budget.functions, b.functions.size());
            checkText(b.channel, 256);
            if (b.kind == ComponentKind::Script) {
                checkText(b.script, 1024);
                const auto* script = resolve(b.script);
                require(script && script->kind == Kind::Lua, owner.name + " 缺少 Lua 脚本 " + b.script);
            }
            for (const auto& parameter : b.params)
                require(validParamKey(parameter.first), owner.name + " 组件参数名无效");
            const auto checkGraph = [&](const LogicGraph& graph) {
                budget.take(budget.nodes, graph.nodes.size());
                for (const auto& node : graph.nodes) {
                    checkText(node.text, 255);
                    checkText(node.input, 255);
                    if (node.op == LogicOp::Sound && !node.text.empty()) {
                        const auto* clip = resolve(node.text);
                        require(clip && clip->kind == Kind::Audio, owner.name + " 缺少节点音效 " + node.text);
                    }
                    if (node.op == LogicOp::SwitchScene) {
                        require(node.value >= 0 && double(node.value) < INT_MAX &&
                                std::trunc(node.value) == node.value, "切换场景节点的目标编号无效");
                        checkLink(static_cast<int>(node.value));
                    }
                }
            };
            checkGraph(b.logic);
            require(b.functions.size() <= maxFunctions, "每个逻辑组件最多 16 个子图");
            for (const auto& fn : b.functions) {
                checkText(fn.name, 255);
                checkGraph(fn.graph);
            }
        }
    };
    const auto checkEntity = [&](const Entity& e) {
        require(e.color <= 0xffffff && e.shape >= Shape::Box && e.shape <= Shape::Button, "实体颜色或形状无效");
        for (const float value : {e.x, e.y, e.w, e.h, e.angle, e.vx, e.vy, e.gravity, e.speed})
            require(finiteValue(value), "实体参数超出有效范围");
        require(e.w > 0 && e.h > 0, "实体宽高必须为正数");
        require(e.motion >= Motion::None && e.motion <= Motion::Keys &&
                e.period >= 0.1f && e.period <= 120 && std::abs(e.amount) <= 3600, "动画参数无效");
        require(e.keys.size() <= maxKeys && (e.motion == Motion::Keys || e.keys.empty()), "关键帧轨道无效");
        float last = -1;
        for (const auto& key : e.keys) {
            require(key.t >= 0 && key.t <= 1 && key.t > last, "关键帧时间必须在 0 到 1 之间并严格递增");
            require(std::abs(key.dx) <= 65535 && std::abs(key.dy) <= 65535 &&
                    std::abs(key.angle) <= 3600 && key.scale >= 0.05f && key.scale <= 10, "关键帧变换无效");
            last = key.t;
        }
        require(e.rigid>=Rigid::Off && e.rigid<=Rigid::Dynamic && e.mass>=.05f && e.mass<=1000 &&
                e.friction>=0 && e.friction<=2 && e.restitution>=0 && e.restitution<=1 &&
                std::abs(e.spin)<=3600, "刚体或物理材料参数无效");
        require(e.launchPower>=1 && e.launchPower<=30 && e.radius>=1 && e.radius<=4096 &&
                e.blast>=0 && e.blast<=5000 && e.threshold>=1 && e.threshold<=5000 &&
                (!e.launcher || (e.rigid==Rigid::Dynamic&&!e.explosive)), "弹射或爆破参数无效");
        require(e.surface>=Surface::Flat && e.surface<=Surface::Glass &&
                e.emission>=0 && e.emission<=4 && e.roughness>=0 && e.roughness<=1,
                "表面材质参数无效");
        checkText(e.shader,192);
        require(e.emitter>=Emitter::Off && e.emitter<=Emitter::Mist && e.burst>=0 && e.burst<=512 &&
                e.rate>=0 && e.rate<=1000 && e.lifetime>=.05f && e.lifetime<=10 &&
                e.spread>=0 && e.spread<=5000 && e.particleColor<=0xffffff, "粒子参数无效");
        checkLink(e.target);
        checkText(e.name);
        checkText(e.text);
        const auto reference = [&](const std::string& name, Kind expected) {
            if (name.empty()) return;
            checkText(name, 1024);
            const auto* a = resolve(name);
            require(a && a->kind == expected, "缺失或类型不匹配的资源引用 " + name);
        };
        reference(e.image, Kind::Image);
        reference(e.sound, Kind::Audio);
        reference(e.script, Kind::Lua);
        checkComponents(e,2);
    };
    for (auto& e : p.prefabs) {
        require(!e.parent,"预制体不能引用场景中的父对象");
        require(validId(e.id) && prefabs.insert(e.id).second && !e.prefab, "预制体 ID 无效、重复或嵌套引用");
        checkEntity(e);
    }
    std::size_t left = maxTotal;
    const auto checkScene = [&](const Scene& s) {
        require(checkText(s.sceneName) > 0, "场景名称不能为空");
        require(s.background <= 0xffffff && s.goal >= 0 && s.lives >= 0, "颜色、目标或生命值无效");
        require(s.zoom >= 1 && s.zoom <= 4 && finiteValue(s.camX) && finiteValue(s.camY), "摄像机参数无效");
        require(std::abs(s.acceleration)<=5000 && s.ammo>=0 && s.ammo<=999,"场景重力或弹数无效");
        int count=0,launchers=0;
        for(const auto& e:s.entities) {
            if(e.rigid!=Rigid::Off)++count;
            if(!s.space.enabled&&(e.rigid!=Rigid::Off||screenSpace(e)))
                for(const auto& c:e.behaviors)
                    require(!c.enabled||c.kind!=ComponentKind::Body,"物理体只能挂在未启用旧刚体的场景实体上");
            if(e.launcher)++launchers;
        }
        require(count<=int(rigid::maxBodies) && launchers<=1,"每个场景最多 256 个刚体、一个弹射器");
        std::string reason;
        if(!physics::checkCapacity(s,reason))throw std::runtime_error(s.sceneName+" • "+reason);
        auto& story=s.story;
        require(story.nodes.size()<=64&&(!story.entry||story.find(story.entry)),"剧情入口无效或任务超过64个");
        require(!story.automaticCycle(),"剧情自动条件循环，请加入对话或选择节点");
        if(story.boss){
            auto* boss=s.space.find(story.boss);
            require(boss&&boss->role==Role3D::Enemy,"剧情的首领必须指向本关敌人");
        }
        for(auto& q:story.nodes){
            require(validId(q.id)&&story.find(q.id)==&q&&std::abs(q.x)<=10000&&std::abs(q.y)<=10000,
                    "剧情节点标识重复或坐标超界");
            require(unsigned(q.trigger)<=unsigned(Trigger::Cast)&&unsigned(q.prize)<=unsigned(Prize::Heal)&&
                    q.count>=0&&q.count<=1000000&&(!q.next||story.find(q.next))&&(!q.alt||story.find(q.alt)),
                    "任务条件、奖励或连线无效");
            checkText(q.speaker,64);checkText(q.text,360);
        }
        if(!validateGraph(s.graph,reason))throw std::runtime_error(s.sceneName+" • "+reason);
        for(auto& key:graphSounds(s.graph)){
            auto* clip=resolve(key);
            require(clip&&clip->kind==Kind::Audio,"逻辑图引用的音效不存在 "+key);
        }
        const auto& m=s.space;const auto& c=m.camera;
        auto vectorOK=[](V3 v){return finiteValue(v.x)&&finiteValue(v.y)&&finiteValue(v.z);};
        require(!m.scripted || (m.enabled && !m.adventure), "脚本模式仅支持未启用冒险玩法的三维场景");
        require(m.objects.size()<=physics::maxBodies&&m.theme>=0&&m.theme<=(m.frontier.enabled?3:2)&&vectorOK(m.sun)&&
            m.light>=0&&m.light<=6&&m.gravity>=1&&m.gravity<=120&&m.speed>=.1f&&m.speed<=50&&
            m.jump>=0&&m.jump<=50&&finiteValue(m.fall),"3D 场景参数无效");
        require(vectorOK(c.target)&&finiteValue(c.yaw)&&std::abs(c.pitch)<=89&&c.distance>=.5f&&
            c.distance<=500&&c.fov>=15&&c.fov<=110,"透视相机参数无效");
        std::set<int> objectIds;
        auto texture=[&](const std::string& name){
            if(!name.empty()){
                auto* asset=resolve(name);
                require(asset&&asset->kind==Kind::Image,"贴图丢失或格式不符 "+name);
            }
        };
        const auto& t=m.terrain;
        require((t.valid()&&m.enabled&&(m.adventure||m.scripted))||(!t.n&&t.heights.empty()&&t.paint.empty()),"地形尺寸或图层错误");
        require(t.mud.empty()||t.mud.size()==t.heights.size(),"泥地图层与地形尺寸不符");
        require(!t.deformable||(m.scripted&&t.valid()&&!t.endless&&!m.paging),"可变形地表需要有限的自由 3D 场景");
        require(t.softness>=0&&t.softness<=4&&t.maxRut>=.01f&&t.maxRut<=1&&
                t.flow>=0&&t.flow<=2,"地面松软度、最大车辙深度或泥浆流速超出范围");
        require(t.rut.empty()&&t.wet.empty(),"请先停止试驾再保存地表");
        require(t.span>=16&&t.span<=2048,"地形边长无效");
        for(float h:t.heights)require(h>=-120&&h<=120,"地形高度无效");
        require(t.foliage.empty()||(t.n&&t.foliage.size()==t.heights.size()&&
            std::all_of(t.foliage.begin(),t.foliage.end(),[](auto mask){return mask<=1||(mask>=16&&mask<80);})),"植被图层无效");
        const auto& fx=m.post;
        require(fx.bloom>=0&&fx.bloom<=2&&std::abs(fx.exposure)<=2&&fx.contrast>=.5f&&fx.contrast<=1.5f&&
            fx.saturation>=0&&fx.saturation<=2&&fx.vignette>=0&&fx.vignette<=1&&fx.antialias>=0&&fx.antialias<=1,"后处理参数越界");
        const auto& w=m.weather;
        require(w.turbidity>=1&&w.turbidity<=8&&w.cloudCover>=0&&w.cloudCover<=1&&
            w.mist>=.05f&&w.mist<=3&&w.wind>=0&&w.wind<=4&&w.waveHeight>=0&&w.waveHeight<=.45f&&
            w.clarity>=0&&w.clarity<=1,"大气或水面参数越界");
        require(m.pageRange>=32&&m.pageRange<=320&&m.marks.size()<=24,"地形分页或机位数量无效");
        for(auto& mark:m.marks){
            auto& v=mark.camera;
            require(checkText(mark.name,128)>0&&vectorOK(v.target)&&finiteValue(v.yaw)&&std::abs(v.pitch)<=89&&
                v.distance>=.5f&&v.distance<=4096&&v.fov>=15&&v.fov<=110,"相机书签无效");
        }
        require(m.coordinates.valid()&&(!m.coordinates.enabled||(m.adventure&&t.endless))&&
                !t.offsetX&&!t.offsetZ,"大世界坐标需要连续外域，或原点参数超出范围");
        require(validLighting(m.lighting),"场景光照参数无效");
        require(t.wildSeed>=0&&t.wildSeed<=999999&&t.rings>=3&&t.rings<=7&&t.relief>=.2f&&t.relief<=1.6f,
                "荒野分块参数越界");
        require(t.trailPins.size()<=64&&t.trailWidth>=1&&t.trailWidth<=32,"外域道路无效");
        for(auto& v:t.trailPins)require(vectorOK(v)&&v.y>=-100&&v.y<=100,"外域控制点越界");
        require(t.patches.size()<=WildLayer::limit,"外域笔刷数据过大");
        if(t.patches.data)for(auto& [key,layer]:*t.patches.data){
            auto [x,z]=key;
            require(t.valid()&&x>=-2000000&&x<=2000000&&z>=-2000000&&z<=2000000&&
                    (x<0||z<0||x>=t.n||z>=t.n),"外域笔刷坐标无效");
            require(layer.height>=-120&&layer.height<=120&&layer.road>=-1&&layer.road<=255&&
                    (layer.flora==0||layer.flora==1||(layer.flora>=16&&layer.flora<=79)),"外域笔刷数值无效");
        }
        require(!t.endless||(m.frontier.enabled&&m.paging&&t.valid()&&t.step()>=1.f),"连续地形需要分区和至少 1 米的采样间距");
        require(validSurfaces(m.surfaces),"材质节点图无效");
        for(const auto& graph:m.surfaces)checkText(graph.name,96);
        const auto& grid=m.frontier;
        require(!grid.enabled||t.valid(),"世界分区需要有效地形");
        require(grid.seed>=0&&grid.seed<=999999&&grid.density>=0&&grid.density<=60&&grid.radius>=1&&grid.radius<=4,"世界分区参数无效");
        if(!grid.canopy.empty()){
            auto* a=resolve(grid.canopy);
            require(a&&a->kind==Kind::Mesh,"缺少树冠模型 "+grid.canopy);
        }
        texture(t.grass);texture(t.rock);
        int players=0,enemies=0;
        require(m.prototypes.size()<=1024&&validPrefabs(m),"三维预制体成员无效");
        for(auto* list:{&m.objects,&m.prototypes}){
          objectIds.clear();
          for(auto& o:*list){
            checkText(o.prefab.label,96);
            checkComponents(o,3);
            if(m.adventure&&list==&m.objects&&!validateAdventureBody(o,reason))
                throw std::runtime_error(o.name+" • "+reason);
            require(validDetail(o.detail),"模型细节参数无效");
            require(validMatcher(o.matching),"运动匹配参数无效");
            require(validId(o.id)&&objectIds.insert(o.id).second&&checkText(o.name)>0,"3D 对象标识无效或重复");
            require(o.shape>=Mesh3D::Box&&o.shape<=Mesh3D::Pilot&&o.role>=Role3D::Decor&&o.role<=Role3D::Light&&
                o.color<=0xffffff&&o.glow>=0&&o.glow<=10&&o.roughness>=0&&o.roughness<=1,"3D 材质或类型无效");
            require(vectorOK(o.pos)&&vectorOK(o.rotation)&&vectorOK(o.travel)&&o.period>=.1f&&o.period<=120,"3D 变换或周期无效");
            for(float f:{o.size.x,o.size.y,o.size.z})require(f>=.01f&&f<=1000,"网格尺寸无效");
            require(o.metallic>=0&&o.metallic<=1&&o.mass>=.05f&&o.mass<=5000&&o.friction>=0&&o.friction<=2&&
                    o.restitution>=0&&o.restitution<=1&&o.animationSpeed>=0&&o.animationSpeed<=8,"3D 材质、质量或播放速率无效");
            require(o.health>=1&&o.health<=100000&&o.damage>=0&&o.damage<=10000&&o.pace>=0&&o.pace<=30&&
                    o.awareness>=0&&o.awareness<=150&&o.reach>=.1f&&o.reach<=20,"角色战斗参数无效");
            checkText(o.clip,1024);
            for(auto* key:{&o.albedoMap,&o.normalMap,&o.metalRoughMap,&o.aoMap,&o.emissiveMap})texture(*key);
            require(o.uvScale>=.01f&&o.uvScale<=256&&o.intensity>=0&&o.intensity<=500&&o.radius>=.1f&&o.radius<=250&&
                o.pulse>=0&&o.pulse<=20&&o.cone>=0&&o.cone<=89,"贴图或光源参数无效");
            require(o.memory>=0&&o.memory<=120&&o.vision>=1&&o.vision<=360&&o.patrol>=0&&o.patrol<=256&&o.brain.size()<=16,
                "行为参数无效");
            for(auto& b:o.brain)require(unsigned(b.when)<8&&unsigned(b.task)<8,"行为树节点无效");
            require(validFootRig(o.footing),"足部 IK 配置无效");
            require(validBodyRig(o.body),"全身 IK 配置无效");
            checkText(o.body.source,1024);checkText(o.body.clip,1024);
            if(!o.body.source.empty()){
                auto* donor=resolve(o.body.source);
                require(donor&&donor->kind==Kind::Mesh&&gltfName(o.body.source),"动作源模型无效 "+o.body.source);
            }
            require(o.liveSurface<=m.surfaces.size(),"实时材质索引无效");
            require(validTracks(o.tracks),"动画分层轨道无效 "+o.name);
            for(auto& track:o.tracks){
                checkText(track.layer,1024);
                for(auto& event:track.events){
                    checkText(event.sound,1024);
                    if(event.kind==3)require(resolve(event.sound)&&resolve(event.sound)->kind==Kind::Audio,"未找到动画音效 "+event.sound);
                }
            }
            for(auto& st:o.states){
                checkText(st.name,1024);
                require(st.fade>=0&&st.fade<=3&&st.rate>=0&&st.rate<=8,"状态机参数无效");
            }
            if(o.shape==Mesh3D::Model){
                auto* asset=resolve(o.mesh);
                require(asset&&asset->kind==Kind::Mesh,"找不到三维模型 "+o.mesh);
            }else require(o.mesh.empty(),"基础网格不能引用外部模型");
            if(list==&m.objects&&o.visible){
                if(o.role==Role3D::Player)++players;
                if(o.role==Role3D::Enemy)++enemies;
            }
          }
        }
        require(players<=1,"每个 3D 场景只能启用一个玩家");
        require(!m.adventure||enemies<=64,"每个冒险场景最多启用 64 个敌人");
        checkLink(s.onWin);
        checkLink(s.onLose);
        require(s.entities.size() <= maxEntities && s.entities.size() <= left, "场景或项目的实体过多");
        left -= s.entities.size();
        std::set<int> ids;
        for (auto& e : s.entities) {
            require(validId(e.id) && ids.insert(e.id).second, "实体 ID 无效或重复");
            require(!e.prefab || prefabs.contains(e.prefab), "预制体不存在 " + std::to_string(e.prefab));
            checkEntity(e);
        }
        std::vector<ParentLink> order;
        const auto error=hierarchyOrder(s.entities,order);
        require(error.empty(),error);
    };
    checkScene(p);
    for (auto& s : p.scenes) checkScene(s);
}

// All versions use little-endian words and length-prefixed UTF-8. In v2
// canvas and assets are shared. The first scene is the editor selection,
// independent from the entry ID used to start a game.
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
    ComponentBudget budget{};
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
    unsigned header(View magic) {
        require(take(magic.size()) == magic, "无法识别 Fuya 文件");
        const auto number = word();
        require(number!=0,"Fuya 文件版本号无效");
        if(number>version)throw std::runtime_error("文件版本 v"+std::to_string(number)+
            " 超过当前支持的 v"+std::to_string(version)+"，请使用更新的 Fuya Engine");
        return number;
    }
    void end() const { require(rest.empty(), "项目包含多余数据"); }
};

// v17 appends the optional input binding, debug flag and application point
// to each node. Subgraphs use exactly the same record as the main graph.
void writeLogic(Writer& out, const LogicGraph& graph) {
    out.word(static_cast<unsigned>(graph.nodes.size()));
    for (const auto& node : graph.nodes) {
        out.word(node.id); out.word(static_cast<unsigned>(node.op));
        out.real(node.x); out.real(node.y); out.real(node.value);
        out.real(node.a); out.real(node.b); out.real(node.c);
        out.blob(node.text); out.word(std::bit_cast<unsigned>(node.target));
        out.word(node.next); out.word(node.other);
        out.blob(node.input); out.word(node.breakpoint);
        out.real(node.px); out.real(node.py); out.real(node.pz);
    }
}

void readLogic(Reader& in, LogicGraph& graph, unsigned format) {
    const auto nodes = in.count(maxGraphNodes);
    in.budget.take(in.budget.nodes, nodes);
    graph.nodes.resize(nodes);
    const auto limit = format == 16 ? static_cast<unsigned>(LogicOp::SetValue) :
                                     format <= 18 ? static_cast<unsigned>(LogicOp::PointImpulse) :
                                     format == 19 ? static_cast<unsigned>(LogicOp::Winch) :
                                     static_cast<unsigned>(LogicOp::Count) - 1;
    for (auto& node : graph.nodes) {
        node.id = in.integer(); node.op = static_cast<LogicOp>(in.count(limit));
        node.x = in.real(); node.y = in.real(); node.value = in.real();
        node.a = in.real(); node.b = in.real(); node.c = in.real();
        node.text = in.blob(255); node.target = std::bit_cast<int>(in.word());
        node.next = in.integer(); node.other = in.integer();
        if (format >= 17) {
            node.input = in.blob(255); node.breakpoint = in.flag();
            node.px = in.real(); node.py = in.real(); node.pz = in.real();
        }
    }
}

// v16 uses the same component record for both world dimensions and all
// prefabs. Its prefix preserves the v15 script and double-precision parameters.
void writeComponents(Writer& out, const std::vector<Component>& components) {
    out.word(static_cast<unsigned>(components.size()));
    for (const auto& b : components) {
        out.blob(b.script);
        out.word(b.enabled);
        out.word(static_cast<unsigned>(b.params.size()));
        for (const auto& [key, value] : b.params) {
            out.blob(key);
            const auto bits = std::bit_cast<std::uint64_t>(value);
            out.word(static_cast<unsigned>(bits));
            out.word(static_cast<unsigned>(bits >> 32));
        }
        out.word(static_cast<unsigned>(b.kind));
        out.blob(b.channel);
        writeLogic(out, b.logic);
        out.word(static_cast<unsigned>(b.functions.size()));
        for (const auto& fn : b.functions) {
            out.blob(fn.name);
            writeLogic(out, fn.graph);
        }
        out.word(static_cast<unsigned>(b.hull.size()));
        for(auto& v:b.hull){out.real(v.x);out.real(v.y);out.real(v.z);}
        require(out.data.size() <= maxDocument, "项目文档超过 8 MiB");
    }
}

void readComponents(Reader& in, std::vector<Component>& components, unsigned format) {
    auto& budget = in.budget;
    const auto count = in.count(maxBehaviors);
    budget.take(budget.components, count);
    components.resize(count);
    for (auto& b : components) {
        b.script = in.blob(1024);
        b.enabled = in.flag();
        const unsigned n = in.count(maxBehaviorParams);
        budget.take(budget.parameters, n);
        for (unsigned i = 0; i < n; ++i) {
            std::string key(in.blob(maxParamKey));
            std::uint64_t bits = in.word();
            bits |= std::uint64_t(in.word()) << 32;
            require(b.params.emplace(std::move(key), std::bit_cast<double>(bits)).second,
                    "组件参数名重复");
        }
        if (format == 15) continue;
        const auto kindLimit = format == 16 ? static_cast<unsigned>(ComponentKind::Label) :
                               format == 17 ? static_cast<unsigned>(ComponentKind::Joint) :
                                             static_cast<unsigned>(ComponentKind::Count) - 1;
        b.kind = static_cast<ComponentKind>(in.count(kindLimit));
        b.channel = in.blob(256);
        readLogic(in, b.logic, format);
        if (format >= 17) {
            const auto functions = in.count(maxFunctions);
            budget.take(budget.functions, functions);
            b.functions.resize(functions);
            for (auto& fn : b.functions) {
                fn.name = in.blob(255);
                readLogic(in, fn.graph, format);
            }
        }
        if(format>=18){
            b.hull.resize(in.count(24));
            for(auto& v:b.hull){v.x=in.real();v.y=in.real();v.z=in.real();}
        }
    }
}

void writeEntities(Writer& out, const std::vector<Entity>& entities) {
    out.word(static_cast<unsigned>(entities.size()));
    for (auto& e : entities) {
        out.word(e.id); out.blob(e.name);
        out.real(e.x); out.real(e.y); out.real(e.w); out.real(e.h); out.real(e.angle);
        out.word(e.color); out.word(e.visible); out.word(static_cast<unsigned>(e.shape));
        out.blob(e.text); out.blob(e.image); out.blob(e.script); out.blob(e.sound);
        out.word(e.body); out.word(e.collider); out.word(e.control);
        out.word(e.pickup); out.word(e.hazard); out.word(e.bounce);
        out.real(e.vx); out.real(e.vy); out.real(e.gravity); out.real(e.speed);
        out.word(e.prefab); out.word(e.target); out.word(e.ui); out.word(e.resetRun);
        out.word(static_cast<unsigned>(e.motion)); out.real(e.amount); out.real(e.period);
        if (e.motion == Motion::Keys) {
            out.word(static_cast<unsigned>(e.keys.size()));
            for (const auto& key : e.keys) {
                out.real(key.t); out.real(key.dx); out.real(key.dy); out.real(key.angle); out.real(key.scale);
            }
        }
        out.word(static_cast<unsigned>(e.rigid));
        out.real(e.mass);out.real(e.friction);out.real(e.restitution);out.real(e.spin);
        out.word(e.launcher);out.word(e.explosive);out.real(e.launchPower);
        out.real(e.radius);out.real(e.blast);out.real(e.threshold);
        out.word(static_cast<unsigned>(e.surface));out.real(e.roughness);out.real(e.emission);out.blob(e.shader);
        out.word(static_cast<unsigned>(e.emitter));out.word(e.burst);out.real(e.rate);
        out.real(e.lifetime);out.real(e.spread);out.word(e.particleColor);
        out.word(e.parent);
        writeComponents(out, e.behaviors);
        require(out.data.size() <= maxDocument, "项目文档超过 8 MiB");
    }
}

void writeScene(Writer& out, const Scene& s) {
    out.word(s.sceneId); out.blob(s.sceneName);
    out.word(s.background); out.word(s.goal); out.word(s.lives);
    out.word(s.stars); out.word(s.hud); out.word(s.onWin); out.word(s.onLose);
    out.real(s.zoom); out.real(s.camX); out.real(s.camY); out.word(s.follow); out.word(s.cinematic);
    out.word(s.industrial);out.real(s.acceleration);out.word(s.ammo);
    writeEntities(out, s.entities);
    out.blob(encodeGraph(s.graph));
    const auto& m=s.space;const auto& c=m.camera;
    auto vec=[&](V3 v){out.real(v.x);out.real(v.y);out.real(v.z);};
    out.word(m.enabled);out.word(m.adventure);out.word(m.clearEnemies);out.word(m.theme);vec(c.target);out.real(c.yaw);out.real(c.pitch);
    out.real(c.distance);out.real(c.fov);out.word(c.follow);vec(m.sun);
    out.real(m.light);out.real(m.gravity);out.real(m.speed);out.real(m.jump);out.real(m.fall);
    for(auto* list:{&m.objects,&m.prototypes}){
      out.word(unsigned(list->size()));
      for(auto& o:*list){
        writePrefabLink(out,o.prefab);
        out.word(o.id);out.blob(o.name);out.word(unsigned(o.shape));out.word(unsigned(o.role));
        vec(o.pos);vec(o.size);vec(o.rotation);out.word(o.color);out.real(o.glow);out.real(o.roughness);
        out.word(o.visible);out.blob(o.mesh);vec(o.travel);out.real(o.period);
        out.real(o.metallic);out.word(o.authoredMaterial);out.blob(o.clip);out.real(o.animationSpeed);
        out.real(o.mass);out.real(o.friction);out.real(o.restitution);out.word(o.health);out.word(o.damage);
        out.real(o.pace);out.real(o.awareness);out.real(o.reach);
        for(auto* key:{&o.albedoMap,&o.normalMap,&o.metalRoughMap,&o.aoMap,&o.emissiveMap})out.blob(*key);
        out.real(o.uvScale);out.real(o.intensity);out.real(o.radius);out.real(o.cone);out.real(o.pulse);
        for(auto& st:o.states){out.blob(st.name);out.real(st.fade);out.real(st.rate);}
        writeTracks(out,o.tracks);out.word(o.streamed);writeFootRig(out,o.footing);
        writeBodyRig(out,o.body);out.word(o.liveSurface);writeMatcher(out,o.matching);writeDetail(out,o.detail);out.word(o.lightMarker);
        out.real(o.patrol);out.real(o.memory);out.real(o.vision);
        out.word(unsigned(o.brain.size()));
        for(auto& b:o.brain){out.word(unsigned(b.when));out.word(unsigned(b.task));}
      }
    }
    const auto& t=m.terrain;
    out.word(t.n);out.real(t.span);out.blob(t.grass);out.blob(t.rock);
    for(float h:t.heights)out.real(h);
    if(t.n){
        out.blob(View(reinterpret_cast<const char*>(t.paint.data()),t.paint.size()));
        out.word(t.deformable);out.real(t.softness);out.real(t.maxRut);out.real(t.flow);
        out.blob(t.mud.empty()?View{}:View(reinterpret_cast<const char*>(t.mud.data()),t.mud.size()));
    }
    const auto& grid=m.frontier;
    out.word(grid.enabled);out.word(grid.seed);out.word(grid.density);out.word(grid.radius);out.blob(grid.canopy);out.word(grid.lake);
    const auto& fx=m.post;
    out.word(fx.enabled);out.real(fx.bloom);out.real(fx.exposure);out.real(fx.contrast);
    out.real(fx.saturation);out.real(fx.vignette);out.real(fx.antialias);
    out.blob(t.foliage.empty()?View{}:View(reinterpret_cast<const char*>(t.foliage.data()),t.foliage.size()));
    writeSurfaces(out,m.surfaces);
    const auto& w=m.weather;
    out.word(w.enabled);out.real(w.turbidity);out.real(w.cloudCover);out.real(w.mist);
    out.real(w.wind);out.real(w.waveHeight);out.real(w.clarity);
    out.word(m.paging);out.word(m.pageRange);out.word(unsigned(m.marks.size()));
    for(const auto& mark:m.marks){
        auto& v=mark.camera;
        out.blob(mark.name);vec(v.target);out.real(v.yaw);out.real(v.pitch);
        out.real(v.distance);out.real(v.fov);out.word(v.follow);
    }
    writeLighting(out,m.lighting);writeLighting15(out,m.lighting);
    writeCoordinates(out,m.coordinates);
    out.word(m.virtualGeometry);out.word(m.virtualTextures);out.word(m.temporal);out.word(m.closeFocus);
    out.word(t.endless);out.word(t.wildSeed);out.word(t.rings);out.real(t.relief);
    out.real(t.trailWidth);out.word(unsigned(t.trailPins.size()));
    for(auto& pin:t.trailPins)vec(pin);
    out.word(unsigned(t.patches.size()));
    if(t.patches.data)for(auto& [key,layer]:*t.patches.data){
        out.word(unsigned(key.first+2000000));out.word(unsigned(key.second+2000000));
        out.real(layer.height);out.word(layer.raised);out.word(layer.road+1);out.word(layer.flora);
    }
    out.word(s.story.entry);out.word(s.story.boss);out.word(unsigned(s.story.nodes.size()));
    for(auto& q:s.story.nodes){
        out.word(q.id);out.real(q.x);out.real(q.y);out.word(unsigned(q.trigger));out.word(q.count);
        out.blob(q.speaker);out.blob(q.text);out.word(unsigned(q.prize));out.word(q.next);out.word(q.alt);
    }
    // Keep the v15 tail position for spatial objects and their prototypes.
    out.word(m.scripted);
    for (const auto* list : {&m.objects, &m.prototypes})
        for (const auto& obj : *list) writeComponents(out, obj.behaviors);
}

std::string encode(const Project& p) {
    validate(p);
    Writer out{"FUYA"};
    out.word(version);
    out.blob(p.title); out.word(p.width); out.word(p.height); out.word(p.entry);
    writeEntities(out, p.prefabs);
    out.word(static_cast<unsigned>(p.scenes.size() + 1));
    writeScene(out, p);
    for (auto& scene : p.scenes) writeScene(out, scene);
    out.word(static_cast<unsigned>(p.assets.size()));
    std::size_t total = 0;
    for (auto& a : p.assets) {
        total += a.data.size();
        require(total <= maxAssets, "资源总量超过 512 MiB");
        checkAsset(a);
        out.blob(a.name); out.word(static_cast<unsigned>(a.kind));
    }
    require(out.data.size() <= maxDocument, "项目文档超过 8 MiB");
    return std::move(out.data);
}

void readEntities(Reader& in, std::vector<Entity>& entities, unsigned limit, unsigned format) {
    const bool legacy=format==1;
    entities.resize(in.count(limit));
    for (auto& e : entities) {
        e.id = in.integer(); e.name = in.text();
        e.x = in.real(); e.y = in.real(); e.w = in.real(); e.h = in.real(); e.angle = in.real();
        e.color = in.word(); e.visible = in.flag();
        e.shape = static_cast<Shape>(in.count(static_cast<unsigned>(legacy ? Shape::Spikes : Shape::Button)));
        e.text = in.text(); e.image = in.text(); e.script = in.text(); e.sound = in.text();
        e.body = in.flag(); e.collider = in.flag(); e.control = in.flag();
        e.pickup = in.flag(); e.hazard = in.flag(); e.bounce = in.flag();
        e.vx = in.real(); e.vy = in.real(); e.gravity = in.real(); e.speed = in.real();
        if (legacy) continue;
        e.prefab = in.integer(); e.target = in.integer(); e.ui = in.flag(); e.resetRun = in.flag();
        e.motion = static_cast<Motion>(in.count(static_cast<unsigned>(Motion::Keys)));
        e.amount = in.real(); e.period = in.real();
        if (e.motion == Motion::Keys) {
            e.keys.resize(in.count(maxKeys));
            for (auto& key : e.keys) {
                key.t = in.real(); key.dx = in.real(); key.dy = in.real();
                key.angle = in.real(); key.scale = in.real();
            }
        }
        if(format>=3) {
            e.rigid=static_cast<Rigid>(in.count(2));
            e.mass=in.real();e.friction=in.real();e.restitution=in.real();e.spin=in.real();
            e.launcher=in.flag();e.explosive=in.flag();e.launchPower=in.real();
            e.radius=in.real();e.blast=in.real();e.threshold=in.real();
            e.surface=static_cast<Surface>(in.count(4));e.roughness=in.real();e.emission=in.real();e.shader=in.blob(192);
            e.emitter=static_cast<Emitter>(in.count(3));e.burst=in.integer();e.rate=in.real();
            e.lifetime=in.real();e.spread=in.real();e.particleColor=in.word();
        }
        if(format>=4)e.parent=in.integer();
        if(format>=16)readComponents(in,e.behaviors,format);
    }
}

void readScene(Reader& in, Scene& s, unsigned& left,unsigned format) {
    s.sceneId = in.integer(); s.sceneName = in.text();
    s.background = in.word(); s.goal = in.integer(); s.lives = in.integer();
    s.stars = in.flag(); s.hud = in.flag(); s.onWin = in.integer(); s.onLose = in.integer();
    s.zoom = in.real(); s.camX = in.real(); s.camY = in.real(); s.follow = in.flag(); s.cinematic = in.flag();
    if(format>=3){s.industrial=in.flag();s.acceleration=in.real();s.ammo=in.integer();}
    readEntities(in, s.entities, std::min(left, maxEntities),format);
    if(format>=5){
        std::string reason;
        if(!decodeGraph(in.blob(65536),s.graph,reason))throw std::runtime_error(reason);
        auto& m=s.space;auto& c=m.camera;
        auto vec=[&](){return V3{in.real(),in.real(),in.real()};};
        m.enabled=in.flag();
        if(format>=6){m.adventure=in.flag();m.clearEnemies=in.flag();}
        m.theme=in.integer();c.target=vec();c.yaw=in.real();c.pitch=in.real();
        c.distance=in.real();c.fov=in.real();c.follow=in.flag();m.sun=vec();
        m.light=in.real();m.gravity=in.real();m.speed=in.real();m.jump=in.real();m.fall=in.real();
        for(auto* list:{&m.objects,&m.prototypes}){
          if(format<12&&list==&m.prototypes)break;
          list->resize(in.count(1024));
          for(auto& o:*list){
            if(format>=12)readPrefabLink(in,o.prefab);
            o.id=in.integer();o.name=in.text();o.shape=static_cast<Mesh3D>(in.count(7));o.role=static_cast<Role3D>(in.count(format>=7?13:format>=6?12:7));
            o.pos=vec();o.size=vec();o.rotation=vec();o.color=in.word();o.glow=in.real();o.roughness=in.real();
            o.visible=in.flag();o.mesh=in.text();o.travel=vec();o.period=in.real();
            if(format>=6){
                o.metallic=in.real();o.authoredMaterial=in.flag();o.clip=in.text();o.animationSpeed=in.real();
                o.mass=in.real();o.friction=in.real();o.restitution=in.real();o.health=in.integer();o.damage=in.integer();
                o.pace=in.real();o.awareness=in.real();o.reach=in.real();
            }
            if(format>=7){
                for(auto* key:{&o.albedoMap,&o.normalMap,&o.metalRoughMap,&o.aoMap,&o.emissiveMap})*key=in.text();
                o.uvScale=in.real();o.intensity=in.real();o.radius=in.real();o.cone=in.real();o.pulse=in.real();
                for(auto& st:o.states){st.name=in.text();st.fade=in.real();st.rate=in.real();}
                if(format>=9){readTracks(in,o.tracks);o.streamed=in.flag();}
                if(format>=10)readFootRig(in,o.footing);
                if(format>=11){readBodyRig(in,o.body);o.liveSurface=in.count(surfaceLimit);}
                if(format>=12)readMatcher(in,o.matching);
                if(format>=13){readDetail(in,o.detail);o.lightMarker=in.flag();}else o.detail.enabled=false;
                o.patrol=in.real();o.memory=in.real();o.vision=in.real();
                o.brain.resize(in.count(16));
                for(auto& b:o.brain){b.when=Condition3D(in.count(7));b.task=Task3D(in.count(7));}
            }
          }
        }
        if(format>=7){
            auto& t=m.terrain;t.n=in.count(257);t.span=in.real();t.grass=in.text();t.rock=in.text();
            t.heights.resize(t.n*t.n);
            for(float& h:t.heights)h=in.real();
            if(t.n){
                auto bytes=in.blob(t.heights.size());
                require(bytes.size()==t.heights.size(),"地形图层长度不匹配");
                t.paint.assign(bytes.begin(),bytes.end());
                if(format>=20){
                    t.deformable=in.flag();t.softness=in.real();t.maxRut=in.real();t.flow=in.real();
                    auto soil=in.blob(t.heights.size());
                    require(soil.empty()||soil.size()==t.heights.size(),"泥地数据长度错误");
                    t.mud.assign(soil.begin(),soil.end());
                }
            }
        }
    }
    if(format>=9){
        auto& grid=s.space.frontier;
        grid.enabled=in.flag();grid.seed=in.integer();grid.density=in.integer();grid.radius=in.integer();grid.canopy=in.text();grid.lake=in.flag();
    }
    if(format>=10){
        auto& fx=s.space.post;
        fx.enabled=in.flag();fx.bloom=in.real();fx.exposure=in.real();fx.contrast=in.real();
        fx.saturation=in.real();fx.vignette=in.real();fx.antialias=in.real();
        auto& terrain=s.space.terrain;
        auto mask=in.blob(terrain.heights.size());
        terrain.foliage.assign(mask.begin(),mask.end());
        readSurfaces(in,s.space.surfaces,format);
    }
    if(format>=11){
        auto& m=s.space;auto& w=m.weather;
        w.enabled=in.flag();w.turbidity=in.real();w.cloudCover=in.real();w.mist=in.real();
        w.wind=in.real();w.waveHeight=in.real();w.clarity=in.real();
        m.paging=in.flag();m.pageRange=in.integer();m.marks.resize(in.count(24));
        for(auto& mark:m.marks){
            auto& v=mark.camera;
            mark.name=in.text();v.target={in.real(),in.real(),in.real()};v.yaw=in.real();v.pitch=in.real();
            v.distance=in.real();v.fov=in.real();v.follow=in.flag();
        }
    }
    if(format>=12){
        readLighting(in,s.space.lighting);
        if(format>=13){readLighting15(in,s.space.lighting);readCoordinates(in,s.space.coordinates);}
        if(format>=14){
            s.space.virtualGeometry=in.flag();s.space.virtualTextures=in.flag();s.space.temporal=in.flag();s.space.closeFocus=in.flag();
        }
        auto& t=s.space.terrain;
        t.endless=in.flag();t.wildSeed=in.integer();t.rings=in.integer();t.relief=in.real();
        t.trailWidth=in.real();t.trailPins.resize(in.count(64));
        for(auto& pin:t.trailPins)pin={in.real(),in.real(),in.real()};
        if(unsigned count=in.count(WildLayer::limit)){
            auto grid=std::make_shared<WildLayer::Grid>();
            for(unsigned i=0;i<count;++i){
                int x=int(in.count(4000000))-2000000,z=int(in.count(4000000))-2000000;
                WildVertex v;v.height=in.real();v.raised=in.flag();v.road=int(in.count(256))-1;v.flora=in.count(79);
                require(grid->emplace(std::pair{x,z},v).second,"外域笔刷坐标重复");
            }
            t.patches.data=std::move(grid);
        }
    }
    if(format>=8){
        s.story.entry=in.integer();s.story.boss=in.integer();s.story.nodes.resize(in.count(64));
        for(auto& q:s.story.nodes){
            q.id=in.integer();q.x=in.real();q.y=in.real();q.trigger=Trigger(in.count(7));q.count=in.count(1000000);
            q.speaker=in.blob(64);q.text=in.blob(360);q.prize=Prize(in.count(5));q.next=in.integer();q.alt=in.integer();
        }
    }
    if (format >= 15) {
        auto& m = s.space;
        m.scripted = in.flag();
        for (auto* list : {&m.objects, &m.prototypes})
            for (auto& obj : *list) readComponents(in, obj.behaviors, format);
    }
    left -= static_cast<unsigned>(s.entities.size());
}

Project decode(View bytes, unsigned packVersion = 0) {
    Reader in{bytes};
    const auto format = in.header("FUYA");
    require(!packVersion || format == packVersion, "游戏包与项目版本不一致");
    Project p;
    p.title = in.text();
    if (format == 1) {
        // v0.3 had one implicit scene and no separate entry, camera or UI.
        p.background = in.word();
        p.width = in.integer(); p.height = in.integer(); p.goal = in.integer(); p.lives = in.integer();
        p.stars = in.flag(); p.hud = in.flag();
        p.camX = p.width * 0.5f; p.camY = p.height * 0.5f;
        readEntities(in, p.entities, maxEntities, format);
    } else {
        p.width = in.integer(); p.height = in.integer(); p.entry = in.integer();
        readEntities(in, p.prefabs, maxPrefabs, format);
        const auto count = in.count(maxScenes);
        require(count > 0, "项目必须包含至少一个场景");
        auto left = maxTotal;
        readScene(in, p, left,format);
        p.scenes.resize(count - 1);
        for (auto& scene : p.scenes) readScene(in, scene, left,format);
    }
    p.assets.resize(in.count(maxFiles));
    for (auto& a : p.assets) {
        a.name = in.text(); a.kind = static_cast<Kind>(in.count(static_cast<unsigned>(format>=5?Kind::Mesh:Kind::Lua)));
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

Project unpack(View bytes, bool fromExecutable=false) {
    Reader in{bytes};
    const auto format = in.header("FYPK");
    auto next = decode(in.blob(maxDocument), format);
    // The running module remains mapped for the lifetime of the process. A
    // temporary data-file mapping (e.g. export overwrite check) must never escape.
    std::size_t remaining=maxAssets;
    for (auto& a:next.assets) {
        const auto blob=in.blob(std::min(remaining,limitFor(a.kind)));
        remaining-=blob.size();
        if (fromExecutable && (a.kind==Kind::Image || a.kind==Kind::Mesh)) {
            require(!blob.empty(),"内嵌图片或模型为空");
            a.mapped=blob; // Validate and decode on the first scene that uses it.
            a.mappedRevision=std::make_shared<const std::string_view>(blob);
        } else {
            a.data.assign(blob);
            checkAsset(a);
        }
    }
    in.end();
    return next;
}

void checkPreviousBuild(const fs::path& file) {
    const Mapping prior(file);
    try {
        require(prior.handle != nullptr, "无法读取文件");
        unpack(resource(prior.handle));
    } catch (const std::runtime_error&) {
        throw std::runtime_error("只能覆盖此前导出的兼容版本 Fuya 游戏，请另选文件名");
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

// The stream owns this copy. Neither the mutable editor document nor the
// executable's immutable asset directory is changed by background preparation.
void prepareStreamAsset(Asset& asset, std::size_t& remaining) {
    // Copies may have acquired edited data or a different mapping. Never
    // transfer the original EXE revision to such a view, even at equal size.
    if(asset.mappedRevision&&(!asset.data.empty()||asset.mapped.data()!=asset.mappedRevision->data()||
                              asset.mapped.size()!=asset.mappedRevision->size()))
        asset.mappedRevision.reset();
    if (!asset.mapped.empty()) {
        if(asset.data.empty())asset.data.assign(asset.mapped);
        asset.mapped={};
    }
    checkAsset(asset,&asset,&remaining);
}

fs::path importedAssetName(const fs::path& source) {
    auto name = source.filename();
    if (imageContainer(name)) name.replace_extension(L".png");
    else if (!_wcsicmp(name.extension().c_str(), L".mp3")) name.replace_extension(L".wav");
    else if (!_wcsicmp(name.extension().c_str(), L".fbx")) name.replace_extension(L".obj");
    return name;
}

bool importAsset(Project& p, const fs::path& source, std::string& error) {
    return attempt(error, [&] {
        require(p.assets.size() < maxFiles, "单个项目最多包含 4096 个资源");
        const auto name = importedAssetName(source);
        safeLeaf(source.filename().wstring());
        safeLeaf(name.wstring());
        require(source.native().find(L'\0') == std::wstring::npos, "资源路径包含空字符");
        Asset asset{utf8(name), fileKind(name), {}};
        std::size_t left = maxAssets;
        for (auto& a : p.assets) {
            const auto old = leaf(a.name);
            require(CompareStringOrdinal(old.c_str(), -1, name.c_str(), -1, TRUE) != CSTR_EQUAL,
                    "同名资源已存在，请先重命名 " + asset.name);
            require(a.data.size() <= left, "资源总量超过 512 MiB");
            left -= a.data.size();
        }
        const auto limit = std::min(left, limitFor(asset.kind));
        auto data = readFile(source, limitFor(asset.kind));
        if (const auto* container = imageContainer(source)) asset.data = encodePng(data, *container, limit);
        else if (!_wcsicmp(source.extension().c_str(), L".mp3")) asset.data = decodeMp3(data, limit);
        else if (!_wcsicmp(source.extension().c_str(), L".fbx")) asset.data = fbxToObj(data);
        else if (!_wcsicmp(source.extension().c_str(), L".gltf")) asset.data = localGltf(source,std::move(data),limit);
        else asset.data = std::move(data);
        require(asset.data.size() <= limit, "资源超过单文件限制或项目剩余容量");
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
        const auto previous=replace?readFile(path,maxDocument):std::string{};
        if(replace)decode(previous); // Reject unrelated, malformed and newer files before any writes.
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
        if(replace){
            const auto revision=readLE(previous,4);
            if(revision<version)retainManifest(path,revision,previous);
        }
        // Assets are additive. Commit the document last, after all required files exist.
        for (const auto* a : missing) {
            const auto file = dir / leaf(a->name);
            Staged asset(file);
            asset.write(a->data);
            asset.commit(file, false);
        }
        if(replace)require(readFile(path,maxDocument)==previous,
                           "保存期间磁盘上的工程已发生变化，请重新载入或另存");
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

bool embeddedProject(Project& p, std::string& error, bool streamVisuals) {
    return attempt(error, [&] {
        p = unpack(resource(GetModuleHandleW(nullptr)),streamVisuals);
    });
}

} // namespace fuya::studio
