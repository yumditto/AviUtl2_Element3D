#include "env_loader.hpp"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cwctype>
#include <list>
#include <mutex>
#include <vector>

#include "d3d_renderer.hpp"

namespace text3d::win {

namespace {

using Microsoft::WRL::ComPtr;

struct FileStamp {
    std::wstring path;
    std::uint64_t write_time = 0;
    std::uint64_t size = 0;
    bool operator==(const FileStamp&) const = default;
};

struct CacheEntry {
    FileStamp stamp;
    std::shared_ptr<const EnvMips> env;
    std::wstring error;
    bool hdr = false;
};

std::mutex g_mutex;
std::list<CacheEntry> g_cache;  // 前ほど最近使った

bool stamp_of(const std::wstring& path, FileStamp& out) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return false;
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    out.path = path;
    out.write_time = (static_cast<std::uint64_t>(fa.ftLastWriteTime.dwHighDateTime) << 32) | fa.ftLastWriteTime.dwLowDateTime;
    out.size = (static_cast<std::uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
    return true;
}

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

bool ends_with_hdr(const std::wstring& path) {
    if (path.size() < 4) return false;
    std::wstring ext = path.substr(path.size() - 4);
    for (wchar_t& c : ext) c = static_cast<wchar_t>(std::towlower(c));
    return ext == L".hdr";
}

// WIC で 8 ビットの画像を読む。呼び出し側のスレッドで COM が使えるようにしてから呼ぶ
bool load_with_wic(const std::wstring& path, EnvImage& out, std::wstring& error) {
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) {
        error = L"WIC を使えません";
        return false;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    ComPtr<IWICBitmapFrameDecode> frame;
    if (SUCCEEDED(hr)) hr = decoder->GetFrame(0, &frame);
    ComPtr<IWICFormatConverter> conv;
    if (SUCCEEDED(hr)) hr = factory->CreateFormatConverter(&conv);
    if (SUCCEEDED(hr)) {
        hr = conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0,
                              WICBitmapPaletteTypeCustom);
    }
    UINT w = 0, h = 0;
    if (SUCCEEDED(hr)) hr = conv->GetSize(&w, &h);
    if (FAILED(hr) || w == 0 || h == 0) {
        error = L"画像を読めません (対応していない形式か、壊れています)";
        return false;
    }
    if (w > 16384 || h > 16384) {
        error = L"画像が大きすぎます (縦横 16384 まで)";
        return false;
    }
    std::vector<std::uint8_t> rgba(static_cast<size_t>(w) * h * 4);
    hr = conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(rgba.size()), rgba.data());
    if (FAILED(hr)) {
        error = L"画像の画素を読めません";
        return false;
    }
    out = environment_from_srgb8(rgba.data(), static_cast<int>(w), static_cast<int>(h), static_cast<int>(w * 4));
    expand_ldr_highlights(out, kLdrHighlightGain);
    return true;
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

CacheEntry load(const FileStamp& stamp) {
    CacheEntry e;
    e.stamp = stamp;
    EnvImage img;
    if (ends_with_hdr(stamp.path)) {
        e.hdr = true;
        std::vector<std::uint8_t> bytes;
        std::string err;
        if (!read_all(stamp.path, bytes)) {
            e.error = L"ファイルを読めません";
            return e;
        }
        if (!parse_radiance_hdr(bytes, img, &err)) {
            e.error = widen(err);
            return e;
        }
    } else {
        // 呼ばれるスレッドで COM が初期化済みとは限らない。済み (別のモード) ならそのまま使う
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool ok = load_with_wic(stamp.path, img, e.error);
        if (SUCCEEDED(co)) CoUninitialize();
        if (!ok) return e;
    }
    e.env = environment_from_image(img);
    if (!e.env) e.error = L"画像が空です";
    return e;
}

}  // namespace

EnvFileResult load_environment_file(const std::wstring& path) {
    EnvFileResult r;
    FileStamp stamp;
    if (path.empty() || !stamp_of(path, stamp)) {
        r.error = L"ファイルが見つかりません";
        return r;
    }
    const std::lock_guard lock(g_mutex);
    for (auto it = g_cache.begin(); it != g_cache.end(); ++it) {
        if (it->stamp == stamp) {
            g_cache.splice(g_cache.begin(), g_cache, it);
            r.env = it->env;
            r.error = it->error;
            r.high_dynamic_range = it->hdr;
            return r;
        }
    }
    // 読むのは数百 ms かかるが、同じファイルを 2 回読まないよう鍵をかけたまま読む
    const auto t0 = std::chrono::steady_clock::now();
    CacheEntry e = load(stamp);
    r.load_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    r.env = e.env;
    r.error = e.error;
    r.high_dynamic_range = e.hdr;
    // 同じパスの古い版は捨てる
    g_cache.remove_if([&](const CacheEntry& c) { return c.stamp.path == stamp.path; });
    g_cache.push_front(std::move(e));
    while (g_cache.size() > static_cast<size_t>(kEnvFileCacheSize)) g_cache.pop_back();
    return r;
}

}  // namespace text3d::win
