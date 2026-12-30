#include "image_file.hpp"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <optional>
#include <string>
#include <utility>

#include "scene3d/model_image.hpp"
#include "text3d/builtin_image.hpp"
#include "text3d/image_decode.hpp"

namespace text3d::win {

namespace {

using Microsoft::WRL::ComPtr;

bool read_all(const std::wstring& path, std::vector<std::uint8_t>& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (1ll << 30);
    if (ok) {
        out.resize(static_cast<size_t>(size.QuadPart));
        size_t done = 0;
        while (ok && done < out.size()) {
            DWORD got = 0;
            const DWORD want = static_cast<DWORD>(std::min<size_t>(out.size() - done, 1u << 24));
            ok = ReadFile(h, out.data() + done, want, &got, nullptr) && got > 0;
            done += got;
        }
    }
    CloseHandle(h);
    return ok;
}

// 画素の形式の 1 チャンネルのビット数と、浮動小数か (分からなければ 8 ビットの整数とみなす)
void format_depth(IWICImagingFactory* factory, const WICPixelFormatGUID& format, UINT& bits, bool& is_float) {
    bits = 8;
    is_float = false;
    ComPtr<IWICComponentInfo> info;
    ComPtr<IWICPixelFormatInfo2> pixel;
    if (FAILED(factory->CreateComponentInfo(format, &info)) || FAILED(info.As(&pixel))) return;
    UINT total = 0, channels = 0;
    WICPixelFormatNumericRepresentation kind = WICPixelFormatNumericRepresentationUnspecified;
    if (FAILED(pixel->GetBitsPerPixel(&total)) || FAILED(pixel->GetChannelCount(&channels)) || channels == 0) return;
    if (SUCCEEDED(pixel->GetNumericRepresentation(&kind))) is_float = kind == WICPixelFormatNumericRepresentationFloat;
    bits = kind == WICPixelFormatNumericRepresentationIndexed ? 8 : total / channels;
}

// 呼び出し側のスレッドで COM が使えるようにしてから呼ぶ。memory があればファイルの代わりにその中身を読む (形式は中身で決まる)
bool load_with_wic(const std::wstring& path, std::vector<std::uint8_t>* memory, const ImageReadOptions& options, ImageData& out,
                   std::wstring& error) {
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        error = L"WIC を使えません";
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICStream> stream;
    if (memory) {
        hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) hr = stream->InitializeFromMemory(memory->data(), static_cast<DWORD>(memory->size()));
        if (SUCCEEDED(hr)) hr = factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    } else {
        hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    WICPixelFormatGUID source{};
    if (SUCCEEDED(hr)) hr = frame->GetPixelFormat(&source);
    UINT bits = 8;
    bool is_float = false;
    if (SUCCEEDED(hr)) format_depth(factory.Get(), source, bits, is_float);
    const bool wide = options.keep_16bit && !is_float && bits > 8;
    // 縮めながら読む。JPG は縮小を直接読めるので、画素を直す前に掛ける (元の画像のままより何倍も速い)。できなければ元の大きさで
    ComPtr<IWICBitmapSource> pixels = frame;
    UINT full_w = 0, full_h = 0;
    if (SUCCEEDED(hr) && options.max_side > 0 && SUCCEEDED(frame->GetSize(&full_w, &full_h))) {
        const UINT side = std::max(full_w, full_h), want = static_cast<UINT>(options.max_side);
        ComPtr<IWICBitmapScaler> scaler;
        if (side > want && side <= kMaxImageSize && SUCCEEDED(factory->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(frame.Get(), std::max(full_w * want / side, 1u), std::max(full_h * want / side, 1u), WICBitmapInterpolationModeFant))) {
            pixels = scaler;
        }
    }
    ComPtr<IWICFormatConverter> conv;
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) {
        // 浮動小数はリニアのまま読む (整数へ直すと sRGB のカーブが掛かるため)
        hr = conv->Initialize(pixels.Get(),
                              is_float ? GUID_WICPixelFormat128bppRGBAFloat
                              : wide   ? GUID_WICPixelFormat64bppRGBA
                                       : GUID_WICPixelFormat32bppRGBA,
                              WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    }
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = conv->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0) {
        error = L"画像を読めません (対応していない形式か、壊れています)";
        return false;
    }
    if (w > kMaxImageSize || h > kMaxImageSize) {
        error = L"画像が大きすぎます (縦横 16384 まで)";
        return false;
    }
    const int width = static_cast<int>(w), height = static_cast<int>(h);
    const size_t count = static_cast<size_t>(w) * h;
    if (is_float) {
        // CopyPixels が 1 回で渡せるのは 4GB までなので、1 行ずつ読む
        EnvImage img{width, height, std::vector<Vec3>(count)};
        std::vector<float> row(static_cast<size_t>(w) * 4);
        for (int y = 0; SUCCEEDED(hr) && y < height; ++y) {
            const WICRect rect{0, y, width, 1};
            hr = conv->CopyPixels(&rect, w * 16, w * 16, reinterpret_cast<BYTE*>(row.data()));
            for (size_t x = 0; SUCCEEDED(hr) && x < w; ++x) {
                const auto value = [&](size_t c) { return row[x * 4 + c] > 0.0f ? std::min(row[x * 4 + c], 65504.0f) : 0.0f; };
                img.texels[static_cast<size_t>(y) * w + x] = {value(0), value(1), value(2)};
            }
        }
        out = std::move(img);
    } else if (wide) {
        Rgba16Image img{width, height, std::vector<std::uint16_t>(count * 4)};
        hr = conv->CopyPixels(nullptr, w * 8, static_cast<UINT>(count * 8), reinterpret_cast<BYTE*>(img.pixels.data()));
        out = std::move(img);
    } else {
        Rgba8Image img{width, height, std::vector<std::uint8_t>(count * 4)};
        hr = conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(count * 4), img.pixels.data());
        out = std::move(img);
    }
    if (FAILED(hr)) {
        error = L"画像の画素を読めません";
        return false;
    }
    return true;
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(std::max(n, 0)), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// 内蔵の画像 (ファイルではなく計算で作る。M1-8)。名前は ASCII
std::optional<BuiltinImage> builtin_of(const std::wstring& path) {
    std::string name;
    for (const wchar_t c : path) {
        if (c >= 0x80) return std::nullopt;
        name += static_cast<char>(c);
    }
    return find_builtin_image(name);
}

}  // namespace

bool stamp_of(const std::wstring& path, FileStamp& out) {
    if (builtin_of(path)) {
        out = FileStamp{path, 0, 0};
        return true;
    }
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    out.path = path;
    out.write_time = (static_cast<std::uint64_t>(fa.ftLastWriteTime.dwHighDateTime) << 32) | fa.ftLastWriteTime.dwLowDateTime;
    out.size = (static_cast<std::uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    return true;
}

bool read_image_file(const std::wstring& path, const ImageReadOptions& options, ImageData& out, std::wstring& error) {
    if (const auto image = builtin_of(path)) {
        out = make_builtin_image(*image);
        return true;
    }
    std::vector<std::uint8_t> embedded;
    if (options.image >= 0) {
        std::string why;
        if (!scene3d::read_gltf_image(narrow(path), options.image, embedded, why)) {
            error = widen(why);
            return false;
        }
    }
    const size_t dot = path.find_last_of(L'.');
    std::wstring ext = dot == std::wstring::npos ? std::wstring() : path.substr(dot);
    for (wchar_t& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    if (ext == L".hdr" || ext == L".exr" || ext == L".tga") {
        std::vector<std::uint8_t> bytes;
        if (!read_all(path, bytes)) {
            error = L"ファイルを読めません";
            return false;
        }
        std::string why;
        bool ok = false;
        int width = 0, height = 0;
        if (ext == L".tga") {
            Rgba8Image img;
            ok = parse_tga(bytes, img, &why);
            width = img.width;
            height = img.height;
            out = std::move(img);
        } else {
            EnvImage img;
            ok = ext == L".exr" ? parse_exr(bytes, img, &why, options.shrink_width)
                                : parse_radiance_hdr(bytes, img, &why, options.shrink_width);
            width = img.width;
            height = img.height;
            out = std::move(img);
        }
        if (!ok) {
            error = widen(why);
            return false;
        }
        if (width > static_cast<int>(kMaxImageSize) || height > static_cast<int>(kMaxImageSize)) {
            error = L"画像が大きすぎます (縦横 16384 まで)";
            return false;
        }
        return true;
    }
    // 呼ばれるスレッドで COM が初期化済みとは限らない。済み (別のモード) ならそのまま使う
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    try {
        ok = load_with_wic(path, options.image >= 0 ? &embedded : nullptr, options, out, error);
    } catch (...) {
        if (SUCCEEDED(co)) CoUninitialize();
        throw;
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return ok;
}

}  // namespace text3d::win
