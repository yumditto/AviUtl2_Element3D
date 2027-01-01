// 見た目のテスト (S4 の WARP 画像比較。docs/s4-warp.md)
//
// D3D11 の WARP (CPU で描くソフトウェアの D3D11。GPU の無い CI でも同じ結果になる) で代表的なシーンを描き、
// 基準画像 (plugin/render_test/baseline/*.png) と許容差つきで比べる。見た目が変わる変更を CI で見つけるため。
//
//   scene3d_render_test.exe [--out DIR] [--baseline DIR] [--assets DIR] [--only NAME] [--update]
//   scene3d_render_test.exe --shaders
//   scene3d_render_test.exe --perf [--gpu]
//     --out      描いた画像・差の画像・結果 (result.txt) を書く所 (既定: 今のフォルダの render_test_out)
//     --baseline 基準画像のフォルダ (既定: ソースの plugin/render_test/baseline)
//     --assets   モデルのファイルのフォルダ (既定: ソースの plugin/render_test/assets)
//     --only     名前がこれのシーンだけ
//     --update   比べずに、描いた画像を基準画像として書く (見た目を変えた変更で、新しい見た目が正しいと確かめた後)
//     --shaders  描かずに、一覧 (plugin/render/shaders.cmake) のシェーダを 1 つずつ実行時にコンパイルして時間を出し、
//                ビルド時に作ったものが全部入っているかを確かめる (M2-58)
//     --perf     描いた画像を比べずに、プラグインの「計測」と同じ計測をして表を出す (M2-59。docs/performance.md)。
//                WARP なので小さく・少ない回数で描く。--gpu を付けると、GPU で、プラグインと同じ大きさと回数で測る
//     --view-frame  基準画像と比べずに、エディタの視点と同じ「出力の枠の外まで描いた絵」の枠の中を、枠の大きさだけで描いた絵と
//                比べて表を出す (M2-66。docs/m3-ui.md の「PR 5」)
//
// 終了コード: 0 = 全部が許容差の中、1 = 違うシーンか基準画像の無いシーンがある、2 = 描けない (WARP を作れないなど)
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "common.hpp"
#include "dwrite_glyph_source.hpp"
#include "glyph_factory.hpp"
#include "height_images.hpp"
#include "grid_overlay.hpp"
#include "picture_keeper.hpp"
#include "image_io.hpp"
#include "perf_run.hpp"
#include "plugin_state.hpp"
#include "scene3d/play_ahead.hpp"
#include "scene_renderer.hpp"
#include "scenes.hpp"
#include "text_items_check.hpp"
#include "shader_code.hpp"

namespace {

using Microsoft::WRL::ComPtr;
using scene3d::render_test::Image;
using scene3d::render_test::TestScene;
using scene3d::render_test::Tolerance;
namespace fs = std::filesystem;

// 透ける所 (αが 1 未満) を重ねる背景の色 (0〜1、ガンマ済み)。画像は乗算済みαなので 色 + 背景 × (1 - α)
constexpr float kBackground = 0.19f;

std::string narrow(const std::wstring& s) { return scene3d::plugin::to_utf8(s); }

void print(const std::string& s) {
    std::fwrite(s.data(), 1, s.size(), stdout);
    std::fflush(stdout);
}

std::string format(const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return buf;
}

std::string hr_text(const char* what, HRESULT hr) {
    return format("%s (0x%08lX)", what, static_cast<unsigned long>(hr));
}

float half_to_float(std::uint16_t h) {
    const std::uint32_t sign = (h >> 15) & 1u;
    const std::uint32_t exp = (h >> 10) & 0x1Fu;
    const std::uint32_t mant = h & 0x3FFu;
    float v = 0.0f;
    if (exp == 0) {
        v = std::ldexp(static_cast<float>(mant), -24);
    } else if (exp == 31) {
        v = mant ? 0.0f : 65504.0f;  // 無限大は一番大きな値に、NaN は 0 に
    } else {
        v = std::ldexp(static_cast<float>(mant | 0x400u), static_cast<int>(exp) - 25);
    }
    return sign ? -v : v;
}

std::uint8_t to_byte(float v) {
    if (!(v > 0.0f)) return 0;
    if (v >= 1.0f) return 255;
    return static_cast<std::uint8_t>(std::lround(v * 255.0f));
}

// 描いた画像 (R16G16B16A16_FLOAT、乗算済みα・ガンマ済み) を CPU へ読み、背景に重ねて 8 ビットの RGB にする
// target の画素を、そのままの形 (RGBA16F か BGRA8) で読む。1 行は 幅 * 画素の大きさ (余白なし)
bool read_pixels(ID3D11Device* device, ID3D11Texture2D* target, D3D11_TEXTURE2D_DESC& desc, std::vector<std::uint8_t>& out, std::string& error) {
    target->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    HRESULT hr = device->CreateTexture2D(&desc, nullptr, &staging);
    if (FAILED(hr)) {
        error = hr_text("読み戻しのテクスチャを作れません", hr);
        return false;
    }
    ComPtr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(&ctx);
    ctx->CopyResource(staging.Get(), target);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    hr = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) {
        error = hr_text("読み戻せません", hr);
        return false;
    }
    const std::size_t line = std::size_t{desc.Width} * (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM ? 4 : 8);
    out.resize(line * desc.Height);
    for (UINT y = 0; y < desc.Height; ++y) {
        std::memcpy(out.data() + line * y, static_cast<const std::uint8_t*>(mapped.pData) + std::size_t{mapped.RowPitch} * y, line);
    }
    ctx->Unmap(staging.Get(), 0);
    return true;
}

bool read_back(ID3D11Device* device, ID3D11Texture2D* target, Image& out, std::string& error) {
    D3D11_TEXTURE2D_DESC desc{};
    std::vector<std::uint8_t> pixels;
    if (!read_pixels(device, target, desc, pixels, error)) return false;
    out.width = static_cast<int>(desc.Width);
    out.height = static_cast<int>(desc.Height);
    out.rgb.assign(static_cast<std::size_t>(desc.Width) * desc.Height * 3, 0);
    const bool bytes = desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM;
    for (std::size_t i = 0; i < std::size_t{desc.Width} * desc.Height; ++i) {
        float p[4];  // RGBA
        if (bytes) {
            const std::uint8_t* b = pixels.data() + i * 4;
            for (int c = 0; c < 4; ++c) p[c] = static_cast<float>(b[c == 3 ? 3 : 2 - c]) / 255.0f;
        } else {
            std::uint16_t h[4];
            std::memcpy(h, pixels.data() + i * 8, sizeof(h));
            for (int c = 0; c < 4; ++c) p[c] = half_to_float(h[c]);
        }
        const float a = std::clamp(p[3], 0.0f, 1.0f);
        for (std::size_t c = 0; c < 3; ++c) out.rgb[i * 3 + c] = to_byte(p[c] + kBackground * (1.0f - a));
    }
    return true;
}

struct Diff {
    bool same_size = false;
    int max = 0;                // 一番大きな画素の差
    std::size_t over = 0;       // 許容差 (Tolerance::pixel) を超えた画素の数
    double fraction = 0.0;      // その割合
    double mean = 0.0;          // 差の平均 (全画素・全チャンネル)
    Image image;                // 差を見やすくした画像 (違う所を赤、少しの差を灰色で)
};

Diff compare(const Image& actual, const Image& expected, const Tolerance& tol) {
    Diff d;
    if (actual.width != expected.width || actual.height != expected.height) return d;
    d.same_size = true;
    d.image.width = actual.width;
    d.image.height = actual.height;
    d.image.rgb.assign(actual.rgb.size(), 0);
    const std::size_t pixels = static_cast<std::size_t>(actual.width) * static_cast<std::size_t>(actual.height);
    double sum = 0.0;
    for (std::size_t i = 0; i < pixels; ++i) {
        int m = 0;
        for (std::size_t c = 0; c < 3; ++c) {
            const int e = std::abs(static_cast<int>(actual.rgb[i * 3 + c]) - static_cast<int>(expected.rgb[i * 3 + c]));
            m = std::max(m, e);
            sum += e;
        }
        d.max = std::max(d.max, m);
        // 下地は基準画像を暗くしたもの。許容差を超えた所は赤、超えない差は差の大きさの灰色
        const std::uint8_t base = static_cast<std::uint8_t>(expected.rgb[i * 3 + 1] / 4);
        if (m > tol.pixel) {
            ++d.over;
            d.image.rgb[i * 3 + 0] = 255;
            d.image.rgb[i * 3 + 1] = base;
            d.image.rgb[i * 3 + 2] = base;
        } else {
            const auto g = static_cast<std::uint8_t>(std::min(255, base + m * 24));
            d.image.rgb[i * 3 + 0] = g;
            d.image.rgb[i * 3 + 1] = g;
            d.image.rgb[i * 3 + 2] = g;
        }
    }
    d.fraction = pixels ? static_cast<double>(d.over) / static_cast<double>(pixels) : 0.0;
    d.mean = pixels ? sum / static_cast<double>(pixels * 3) : 0.0;
    return d;
}

bool identical(const Image& a, const Image& b) { return a.width == b.width && a.height == b.height && a.rgb == b.rgb; }

// 読み込まれている DLL の版 (基準画像と合わなくなったとき、WARP やシェーダのコンパイラが変わったせいかを見分けるため)
std::string dll_version(const wchar_t* name) {
    HMODULE m = GetModuleHandleW(name);
    if (!m) return "不明";
    wchar_t path[MAX_PATH] = {};
    if (!GetModuleFileNameW(m, path, MAX_PATH)) return "不明";
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &handle);
    if (!size) return "不明";
    std::vector<std::uint8_t> data(size);
    if (!GetFileVersionInfoW(path, 0, size, data.data())) return "不明";
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info) return "不明";
    return format("%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                  HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
}

struct Options {
    fs::path out = L"render_test_out";
    fs::path baseline = fs::path(SCENE3D_RENDER_TEST_DIR) / L"baseline";
    fs::path assets = fs::path(SCENE3D_RENDER_TEST_DIR) / L"assets";
    std::wstring only;
    bool update = false;
    bool shaders = false;
    bool perf = false;
    bool gpu = false;
    bool view_frame = false;
};

bool parse_options(Options& o) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    bool ok = true;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const bool has_value = i + 1 < argc;
        if (a == L"--update") {
            o.update = true;
        } else if (a == L"--shaders") {
            o.shaders = true;
        } else if (a == L"--perf") {
            o.perf = true;
        } else if (a == L"--gpu") {
            o.gpu = true;
        } else if (a == L"--view-frame") {
            o.view_frame = true;
        } else if (a == L"--out" && has_value) {
            o.out = argv[++i];
        } else if (a == L"--baseline" && has_value) {
            o.baseline = argv[++i];
        } else if (a == L"--assets" && has_value) {
            o.assets = argv[++i];
        } else if (a == L"--only" && has_value) {
            o.only = argv[++i];
        } else {
            print("分からない引数: " + narrow(a) + "\n");
            ok = false;
        }
    }
    LocalFree(argv);
    return ok;
}

struct Result {
    std::string name;
    std::string about;
    std::string status;  // OK / 違う / 基準なし / 更新 / 失敗
    bool failed = false;
    double first_ms = 0.0;   // 1 回目 (形を作る・頂点を GPU へ送る・シェーダを作るを含む)
    double second_ms = 0.0;  // 2 回目 (作り置きを使う)
    bool stable = true;      // 2 回描いて同じ画素になった
    Diff diff;
    bool compared = false;
    std::string note;
};

// 一覧のシェーダを 1 つずつ実行時にコンパイルする (--shaders)。ビルド時に作ったものがあれば、中身も比べる
int check_shaders() {
    const text3d::win::ShaderCodeStatus status = text3d::win::shader_code_status();
    print("シェーダ: " + narrow(status.note) + "\n");
    int failed = 0, missing = 0, same = 0;
    double total_ms = 0.0;
    std::size_t total_bytes = 0;
    for (const text3d::win::ShaderVariant& v : text3d::win::shader_variants()) {
        const std::string name = std::string(v.file) + "." + v.entry + (*v.defines ? std::string(" (") + v.defines + ")" : std::string());
        ComPtr<ID3DBlob> code;
        std::wstring error;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = text3d::win::compile_shader(v, code, error);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        total_ms += ms;
        if (!ok) {
            print("失敗 " + name + ": " + narrow(error) + "\n");
            ++failed;
            continue;
        }
        std::string note;
        if (status.built_in) {
            const ComPtr<ID3DBlob> built = text3d::win::built_shader(v);
            const bool equal = built && built->GetBufferSize() == code->GetBufferSize() &&
                               std::memcmp(built->GetBufferPointer(), code->GetBufferPointer(), code->GetBufferSize()) == 0;
            if (equal) ++same;
            if (!built) ++missing;
            note = !built ? "、ビルド時のものが無い" : equal ? "、ビルド時と同じ" : format("、ビルド時と違う (%zu バイト)", static_cast<std::size_t>(built->GetBufferSize()));
        }
        total_bytes += code->GetBufferSize();
        print(format("compile %s: %.0f ms、%zu バイト", name.c_str(), ms, static_cast<std::size_t>(code->GetBufferSize())) + note + "\n");
    }
    const std::size_t count = text3d::win::shader_variants().size();
    print(format("合計 %zu 個: %.0f ms、%.2f MB (d3dcompiler_47.dll %s)\n", count, total_ms, static_cast<double>(total_bytes) / 1048576.0,
                 dll_version(L"d3dcompiler_47.dll").c_str()));
    if (status.built_in) print(format("ビルド時に作ったもの: 同じ中身 %d 個、違う中身 %d 個、無い %d 個\n", same, static_cast<int>(count) - failed - missing - same, missing));
    return failed > 0 || missing > 0 ? 1 : 0;
}

// 表をログと、CI ならジョブの概要にも出す
void print_summary(const std::string& text) {
    print("\n" + text);
    wchar_t summary[MAX_PATH * 2] = {};
    const DWORD len = GetEnvironmentVariableW(L"GITHUB_STEP_SUMMARY", summary, static_cast<DWORD>(std::size(summary)));
    if (len > 0 && len < std::size(summary)) {
        std::ofstream f(fs::path(summary), std::ios::binary | std::ios::app);
        f << "## " << text << "\n";
    }
}

// プラグインの「計測」(--perf)。1 つでも描けない場面があれば失敗
int run_perf_scenes(bool gpu) {
    scene3d::plugin::PerfOptions options;
    if (!gpu) {  // CPU で描くので 1 回が長い
        options.warp = true;
        options.width = scene3d::render_test::kImageWidth;
        options.height = scene3d::render_test::kImageHeight;
        options.warm_frames = 1;
        options.warm_seconds = 0.0;
        options.frames = 5;
        options.min_frames = 3;
        options.max_seconds = 20.0;
    }
    int percent = -1;
    const scene3d::plugin::PerfResult r = scene3d::plugin::run_perf(options, [&](const scene3d::plugin::PerfProgress& p) {
        if (p.percent / 20 != percent / 20 || percent < 0) print(format("計測 %d%%\n", p.percent));
        percent = p.percent;
        return true;
    });
    if (!r.error.empty()) {
        print(narrow(r.error) + "\n");
        return 2;
    }
    print_summary(std::string("重さの計測 (") + (gpu ? "GPU" : "WARP = CPU で描いた時間。実機の値とは比べない") + ")\n\n" +
                  scene3d::perf_table(r.machine, r.scenes));
    const bool ok = std::all_of(r.scenes.begin(), r.scenes.end(), [&](const scene3d::PerfSceneResult& s) {
        return s.frames >= options.min_frames && s.gpu_ms.count == s.frames && s.triangles > 0;
    });
    return ok && r.scenes.size() == static_cast<std::size_t>(scene3d::kPerfSceneCount) ? 0 : 1;
}

// format: 本体の画像 (HF64) と同じ RGBA16F か、エディタの視点と同じ BGRA8
ComPtr<ID3D11Texture2D> make_target(ID3D11Device* device, int width, int height, DXGI_FORMAT format = DXGI_FORMAT_R16G16B16A16_FLOAT) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> target;
    device->CreateTexture2D(&td, nullptr, &target);
    return target;
}

// 残した奥行きは 1 段が 0.07% なので、グリッドの線が隠れ始める境目だけは違ってよい (画素の数。480x270 の 0.02%)
constexpr std::size_t kKeptGridPixels = 25;

// 絵 b を (dx, dy) px ずらしたときの、絵 a との平均の差 (0〜255)。端の 2 px は比べない
double mean_difference(const std::vector<std::uint8_t>& a, const std::vector<std::uint8_t>& b, int width, int height, int dx, int dy) {
    double sum = 0.0;
    for (int y = 2; y < height - 2; ++y) {
        for (int x = 2; x < width - 2; ++x) {
            const std::uint8_t *p = a.data() + (y * width + x) * 4, *q = b.data() + ((y + dy) * width + x + dx) * 4;
            for (int c = 0; c < 4; ++c) sum += std::abs(int{p[c]} - int{q[c]});
        }
    }
    return sum / (4.0 * (width - 4) * (height - 4));
}

// 先読み (M2-76) と同じく target (BGRA8) を残し、戻した絵に入れ替える。グリッドと背景も重ねた絵にする。
// 直接描いた絵と 1 画素でも違うか、重ねた後に kKeptGridPixels より多く違えば false (error に理由)。
// half: 縦横半分に描いた絵 (M2-78。renderer が最後に描いた絵)。target の代わりにこれを残し、広げて戻す。
// ぼやけるので画素は違ってよいが、直接描いた絵と 1 px でもずれているか、kHalfDifference より大きく違えば false
bool replace_with_kept(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* target, const scene3d::plugin::SceneRenderer& renderer,
                       const TestScene& t, ID3D11Texture2D* half, std::string& note, std::string& error) {
    constexpr int kW = scene3d::render_test::kImageWidth, kH = scene3d::render_test::kImageHeight;
    constexpr double kHalfDifference = 4.0;
    scene3d::plugin::PictureKeeper keeper;
    std::optional<scene3d::plugin::PictureKeeper::Depth> depth;
    if (t.view_grid) {
        const scene3d::FrameCamera camera = scene3d::render_test::overlay_camera(t, kW, kH);
        depth = {renderer.depth_view(), camera.near_z, camera.far_z};
    }
    const ComPtr<ID3D11Texture2D> direct = make_target(device, kW, kH, DXGI_FORMAT_B8G8R8A8_UNORM);
    if (!direct || !keeper.capture(context, half ? half : target, depth, 0, {})) {
        error = "絵を残せません";
        return false;
    }
    context->CopyResource(direct.Get(), target);
    const float black[4] = {};
    ComPtr<ID3D11RenderTargetView> rtv;
    if (SUCCEEDED(device->CreateRenderTargetView(target, nullptr, &rtv))) context->ClearRenderTargetView(rtv.Get(), black);
    const auto kept = keeper.take(context, true);
    if (!kept || !keeper.show(context, kept->picture, target)) {
        error = "残した絵を戻せません";
        return false;
    }
    note = format("残した大きさ 絵 %.0f KB・奥行き %.0f KB ", static_cast<double>(kept->picture.color.memory()) / 1024.0, static_cast<double>(kept->picture.depth.memory()) / 1024.0);
    if (half) {
        D3D11_TEXTURE2D_DESC desc{};
        std::vector<std::uint8_t> a, b;
        if (!read_pixels(device, direct.Get(), desc, a, error) || !read_pixels(device, target, desc, b, error)) return false;
        const double here = mean_difference(a, b, kW, kH, 0, 0);
        double shifted = 255.0;
        for (const auto& [dx, dy] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) shifted = std::min(shifted, mean_difference(a, b, kW, kH, dx, dy));
        note += format("直接描いた絵との平均の差 %.2f (1 px ずらすと %.2f) ", here, shifted);
        if (here > kHalfDifference || here >= shifted) {
            error = "半分の大きさから広げた絵が、直接描いた絵と合わない";
            return false;
        }
        return scene3d::render_test::overlay_view(device, context, target, keeper.grid_depth(), t, error);
    }
    // 重ねる前 (α も) と後の、2 回比べる
    for (const bool overlaid : {false, true}) {
        if (overlaid && (!scene3d::render_test::overlay_view(device, context, direct.Get(), {renderer.depth_view(), false}, t, error) ||
                         !scene3d::render_test::overlay_view(device, context, target, keeper.grid_depth(), t, error))) {
            return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        std::vector<std::uint8_t> a, b;
        if (!read_pixels(device, direct.Get(), desc, a, error) || !read_pixels(device, target, desc, b, error)) return false;
        std::size_t wrong = 0;
        for (std::size_t i = 0; i < a.size(); i += 4) wrong += std::memcmp(a.data() + i, b.data() + i, 4) != 0;
        if (overlaid) note += format("重ねた後に違う画素 %zu ", wrong);
        if (wrong > (overlaid ? kKeptGridPixels : 0)) {
            error = format("残して戻した絵%sが、直接描いた絵と %zu 画素違う", overlaid ? "に重ねたもの" : "", wrong);
            return false;
        }
    }
    return true;
}

// 出力の枠の外まで描いた絵の、枠の中の差 (--view-frame)。レイトレーシングはエディタの視点では使わない
int check_view_frame(ID3D11Device* device, const std::vector<TestScene>& scenes, const Options& opt) {
    constexpr int kW = scene3d::render_test::kImageWidth, kH = scene3d::render_test::kImageHeight, kX = scene3d::kViewFrameStep * 4, kY = scene3d::kViewFrameStep * 3;
    const ComPtr<ID3D11Texture2D> alone = make_target(device, kW, kH), wide = make_target(device, kW + kX * 2, kH + kY * 2);
    if (!alone || !wide) return 2;
    std::string table = "| シーン | 違う画素 | 最大の差 | 平均の差 | 枠だけ | 外まで |\n|---|---|---|---|---|---|\n";
    int same = 0, count = 0;
    for (const TestScene& t : scenes) {
        if ((!opt.only.empty() && scene3d::plugin::from_utf8(t.name) != opt.only) || t.quality.ray_passes > 0) continue;
        auto& state = scene3d::plugin::state();
        scene3d::ShapeBuilder shapes{&state.shapes};
        shapes.project_file = scene3d::plugin::project_file();
        shapes.heights = &scene3d::plugin::height_images();
        scene3d::plugin::DWriteGlyphFactory glyphs{state.dwrite.Get()};
        const scene3d::SceneIds scene_ids(t.scene);
        scene3d::SceneShapes scene_shapes(shapes, t.scene, scene3d::ShapeQuality::Final, glyphs, &scene_ids);
        scene3d::plugin::SceneRenderer renderer;
        scene3d::plugin::SceneRenderInput in;
        in.scene = &t.scene;
        in.owner = &renderer;
        in.quality = t.quality;
        in.uv_checker = t.uv_checker;
        in.shape_of = [&](const scene3d::Object& o) { return scene_shapes.get(o); };
        Image image[2], cut;
        double ms[2] = {};
        for (int k = 0; k < 2; ++k) {
            const ComPtr<ID3D11Texture2D>& target = k == 0 ? alone : wide;
            if (k == 1) in.frame = {kX, kY, kW, kH, true};
            for (int pass = 0; pass < 2; ++pass) {  // 1 回目は作り置きを作る
                scene3d::plugin::SceneRenderReport report;
                std::string error;
                const auto t0 = std::chrono::steady_clock::now();
                if (!renderer.render(target.Get(), in, report) || !read_back(device, target.Get(), image[k], error)) {
                    print(t.name + ": 描けません " + narrow(report.render.error) + error + "\n");
                    return 2;
                }
                ms[k] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            }
        }
        cut.width = kW;
        cut.height = kH;
        for (int y = 0; y < kH; ++y) {
            const auto row = image[1].rgb.begin() + ((y + kY) * image[1].width + kX) * 3;
            cut.rgb.insert(cut.rgb.end(), row, row + kW * 3);
        }
        const Diff d = compare(cut, image[0], t.tolerance);
        ++count;
        same += d.max == 0 ? 1 : 0;
        const std::string line = format("| %s | %zu (%.3f%%) | %d | %.3f | %.0f ms | %.0f ms |\n", t.name.c_str(), d.over, d.fraction * 100.0, d.max, d.mean, ms[0], ms[1]);
        print(line);
        if (d.max > 0) table += line;
        std::wstring ignored;
        const std::wstring name = scene3d::plugin::from_utf8(t.name);
        scene3d::render_test::write_png((opt.out / (name + L".wide.png")).wstring(), image[1], ignored);
        if (d.max > 0) scene3d::render_test::write_png((opt.out / (name + L".frame-diff.png")).wstring(), d.image, ignored);
    }
    print_summary(format("出力の枠の外まで描いた絵の、枠の中の差 (%d シーン中 %d は同じ画素。違うものだけの表)\n\n", count, same) + table);
    return count > 0 ? 0 : 2;
}

int run() {
    Options opt;
    if (!parse_options(opt)) return 2;
    if (opt.shaders) return check_shaders();
    if (opt.perf) return run_perf_scenes(opt.gpu);
    std::error_code ec;
    fs::create_directories(opt.out, ec);
    if (opt.update) fs::create_directories(opt.baseline, ec);

    // WARP の D3D11 (本体と同じ機能レベル 11 以上。BGRA は DirectWrite と合わせるため本体と同じく付ける)
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device, nullptr, &context);
    if (FAILED(hr)) {
        print(hr_text("WARP の D3D11 を作れません", hr) + "\n");
        return 2;
    }
    std::string adapter = "?";
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> dxgi_adapter;
    DXGI_ADAPTER_DESC adapter_desc{};
    if (SUCCEEDED(device.As(&dxgi_device)) && SUCCEEDED(dxgi_device->GetAdapter(&dxgi_adapter)) &&
        SUCCEEDED(dxgi_adapter->GetDesc(&adapter_desc))) {
        adapter = narrow(adapter_desc.Description);
    }
    const std::string warp = dll_version(L"d3d10warp.dll");
    print(format("描画: %s / WARP %s / 機能レベル 0x%X\n", adapter.c_str(), warp.c_str(),
                 static_cast<unsigned>(device->GetFeatureLevel())));

    auto& state = scene3d::plugin::state();
    state.dwrite = text3d::win::create_dwrite_factory();
    if (!state.dwrite) {
        print("DirectWrite を作れません\n");
        return 2;
    }
    // モデルはプロジェクトファイルのフォルダからの相対で探す (assets にプロジェクトがあることにする)
    const fs::path project = fs::absolute(opt.assets / L"render_test.aup2", ec);
    scene3d::plugin::set_project_file(project.wstring());

    // 文字の項目の読み書き (M2-82)。描かないので、いつも確かめる
    const std::vector<std::string> item_errors = scene3d::render_test::check_text_items();
    for (const std::string& e : item_errors) print("文字の項目: " + e + "\n");

    std::vector<TestScene> scenes;
    try {
        scenes = scene3d::render_test::make_test_scenes(narrow(fs::absolute(opt.assets, ec).wstring()));
    } catch (const std::exception& e) {
        print(std::string("シーンを作れません: ") + e.what() + "\n");
        return 2;
    }

    if (opt.view_frame) return check_view_frame(device.Get(), scenes, opt);

    std::vector<Result> results;
    for (const TestScene& t : scenes) {
        if (!opt.only.empty() && scene3d::plugin::from_utf8(t.name) != opt.only) continue;
        Result r;
        r.name = t.name;
        r.about = t.about;

        const ComPtr<ID3D11Texture2D> target = make_target(device.Get(), scene3d::render_test::kImageWidth, scene3d::render_test::kImageHeight,
                                                             t.kept ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R16G16B16A16_FLOAT);
        if (!target) {
            print("描く先を作れません\n");
            return 2;
        }

        // 本体のメディアオブジェクトと同じ: 形を先に揃えてから描く
        scene3d::ShapeBuilder shapes{&state.shapes};
        shapes.project_file = scene3d::plugin::project_file();
        shapes.heights = &scene3d::plugin::height_images();
        scene3d::plugin::DWriteGlyphFactory glyphs{state.dwrite.Get()};
        scene3d::plugin::SceneRenderer renderer;
        scene3d::plugin::SceneRenderInput in;
        in.scene = &t.scene;
        in.owner = &renderer;
        in.quality = t.quality;
        in.uv_checker = t.uv_checker;
        in.frame = {t.frame.x, t.frame.y, t.frame.width, t.frame.height, true};
        const scene3d::SceneIds scene_ids(t.scene);
        scene3d::SceneShapes scene_shapes(shapes, t.scene, scene3d::ShapeQuality::Final, glyphs, &scene_ids);
        in.shape_of = [&](const scene3d::Object& o) { return scene_shapes.get(o); };

        Image first, second;
        bool ok = true;
        int caustics = 0;  // 集光模様を作ったライトの数
        for (int pass_no = 0; pass_no < 2 && ok; ++pass_no) {
            const auto t0 = std::chrono::steady_clock::now();
            for (const scene3d::Object& o : t.scene.objects) {
                if (!scene3d::has_shape(o)) continue;
                const auto s = scene_shapes.get(o);
                if (pass_no == 0 && s && !s->error.empty() && o.model.file.path != "missing.obj") {
                    r.note += o.name + ": " + s->error + " ";
                }
                if (pass_no == 0 && o.type == scene3d::ObjectType::Text && (!s || !s->mesh || s->mesh->glyphs.empty())) {
                    r.note += "文字の形を作れません (フォント " + o.text.font + ") ";
                }
            }
            if (pass_no == 1) {
                // 描く先に前の絵が残っていても、全部上書きすることを確かめる (M2-20。エディタの視点・本体は同じ画像に描き続ける)
                ComPtr<ID3D11RenderTargetView> rtv;
                const float junk[4] = {1.0f, 0.0f, 1.0f, 1.0f};
                if (SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &rtv))) context->ClearRenderTargetView(rtv.Get(), junk);
            }
            scene3d::plugin::SceneRenderReport report;
            if (!renderer.render(target.Get(), in, report)) {
                r.note += "描けません: " + narrow(report.render.error) + " ";
                ok = false;
                break;
            }
            if (!report.env_error.empty()) r.note += "環境: " + narrow(report.env_error) + " ";
            if (!report.light_error.empty()) r.note += "配光: " + narrow(report.light_error) + " ";
            // 質感の画像 (M1-5)。わざと無いファイル・読めないファイルにしたもの (missing.png・unsupported_*) 以外の失敗を出す
            for (const auto& e : report.texture_errors) {
                const scene3d::Material* m = scene3d::find_material(t.scene, e.material);
                const std::string file = m ? m->texture(e.kind).file.path : std::string();
                if (pass_no == 0 && file != "missing.png" && !file.starts_with("unsupported_")) {
                    r.note += "画像: " + narrow(e.reason) + " ";
                }
            }
            if (pass_no == 0 && report.render.textures > 0) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "画像 %d (読み込み %d、%.0f ms) ", report.render.textures,
                              report.render.texture_stats.decoded, report.render.texture_stats.load_ms);
                r.note += buf;
            }
            // 文字の質感の効果 (M2-79)。文字ごとに自分の組を使い、同じシーンの 2 回目は送り直さない
            if ((t.text_effects >= 0 && report.render.text_effects != t.text_effects) || (pass_no == 1 && report.render.text_effect_uploads > 0)) {
                r.note += format("文字の効果の組が違うか、使い回せません: %d 組 (送り直し %d) ", report.render.text_effects, report.render.text_effect_uploads);
                ok = false;
                break;
            }
            // 同じシーンの 2 回目は、影の画像を描き直さない (M2-24)
            if (pass_no == 1 && report.render.shadow_reused > 0) {
                r.note += "影の使い回し " + std::to_string(report.render.shadow_reused) + " 枚 ";
            }
            if (pass_no == 1 && report.render.scene_copies > 0) {
                char buf[96];
                std::snprintf(buf, sizeof(buf), "屈折の写し %d 回 ", report.render.scene_copies);
                r.note += buf;
            }
            // レイトレーシング (M2-34)。使えずに今までの描き方に戻ったら、基準画像と比べるまでもなく失敗
            if (t.quality.ray_passes > 0) {
                if (!report.render.ray_error.empty() || report.render.ray_passes == 0) {
                    r.note += "レイトレーシングで描けません: " + narrow(report.render.ray_error) + " ";
                    ok = false;
                    break;
                }
                if (pass_no == 0) {
                    const auto& rays = report.render.ray_scene;
                    r.note += format("光線 %d 回、%zu 三角形 (木 %.0f ms、%.1f MB) ", report.render.ray_passes, rays.triangles, rays.build_ms,
                                     static_cast<double>(rays.bytes) / 1048576.0);
                } else {
                    r.note += format("1 回 %.0f ms ", report.render.ray_pass_ms);
                }
            }
            // クリスタル (M2-35)。シェーダを作れずに表面だけの描き方に戻ったら失敗
            if (t.quality.crystal != scene3d::CrystalQuality::Light) {
                if (!report.render.crystal_error.empty() || report.render.crystals == 0) {
                    r.note += "クリスタルの中の光を描けません: " + narrow(report.render.crystal_error) + " ";
                    ok = false;
                    break;
                }
                if (pass_no == 0) r.note += format("クリスタル %d 個 ", report.render.crystals);
                // 集光模様 (M2-37)。同じシーンの 2 回目は、光の絵を描き直さない
                if (!report.render.caustic_error.empty() || (pass_no == 1 && report.render.caustics_drawn > 0)) {
                    r.note += "集光模様を描けないか、使い回せません: " + narrow(report.render.caustic_error) + " ";
                    ok = false;
                    break;
                }
                caustics = report.render.caustics;
            }
            // 映り込み (M2-39)。環境だけの描き方に戻ったら失敗
            if (t.quality.reflection != scene3d::ReflectionQuality::Off) {
                if (!report.render.reflection_error.empty() || report.render.reflections == 0) {
                    r.note += "映り込みを描けません: " + narrow(report.render.reflection_error) + " ";
                    ok = false;
                    break;
                }
                if (pass_no == 0) r.note += format("映り込み %d 回 ", report.render.reflections);
            }
            // 霧 (M2-54)。霧なしの描き方に戻ったら失敗
            if (t.scene.fog.enabled) {
                if (!report.render.fog_error.empty() || report.render.fog_cells == 0) {
                    r.note += "霧を描けません: " + narrow(report.render.fog_error) + " ";
                    ok = false;
                    break;
                }
                if (pass_no == 0) r.note += format("霧 %d 万升 ", (report.render.fog_cells + 5000) / 10000);
            }
            // 煙・雲 (M2-55)。同じシーンの 2 回目は、濃さの格子を作り直さない
            if (std::any_of(t.scene.objects.begin(), t.scene.objects.end(), [](const scene3d::Object& o) { return o.type == scene3d::ObjectType::Volume && !o.solo_hidden; })) {
                if (!report.render.volume_error.empty() || report.render.volumes == 0 || (pass_no == 1 && report.render.volumes_built > 0)) {
                    r.note += "煙・雲を描けないか、使い回せません: " + narrow(report.render.volume_error) + " ";
                    ok = false;
                    break;
                }
                if (pass_no == 0) r.note += format("煙・雲 %d 個 ", report.render.volumes);
            }
            // 空気中の浮遊物 (M2-56)
            if (std::any_of(t.scene.objects.begin(), t.scene.objects.end(), [](const scene3d::Object& o) { return o.type == scene3d::ObjectType::Motes && !o.solo_hidden; })) {
                if (!report.render.motes_error.empty() || report.render.motes == 0) {
                    r.note += "浮遊物を描けません: " + narrow(report.render.motes_error) + " ";
                    ok = false;
                    break;
                }
                if (pass_no == 0) r.note += format("浮遊物 %d 粒 ", report.render.motes);
            }
            std::string error;
            std::string kept_note;
            ComPtr<ID3D11Texture2D> half;
            if (t.kept_half) {
                // エディタの view_render と同じ: 出力の枠も半分にする
                scene3d::plugin::SceneRenderInput half_in = in;
                half_in.frame = {t.frame.x / 2, t.frame.y / 2, t.frame.width / 2, t.frame.height / 2, true};
                half = make_target(device.Get(), scene3d::half_of(scene3d::render_test::kImageWidth), scene3d::half_of(scene3d::render_test::kImageHeight), DXGI_FORMAT_B8G8R8A8_UNORM);
                if (!half || !renderer.render(half.Get(), half_in, report)) {
                    r.note += "半分の大きさで描けません: " + narrow(report.render.error) + " ";
                    ok = false;
                    break;
                }
            }
            const bool overlaid = t.kept ? replace_with_kept(device.Get(), context.Get(), target.Get(), renderer, t, half.Get(), kept_note, error)
                                         : !(t.view_grid || t.background) || scene3d::render_test::overlay_view(device.Get(), context.Get(), target.Get(),
                                                                                                                {renderer.depth_view(), false}, t, error);
            if (pass_no == 0) r.note += kept_note;
            if (!overlaid) {
                r.note += error + " ";
                ok = false;
                break;
            }
            if (!read_back(device.Get(), target.Get(), pass_no == 0 ? first : second, error)) {
                r.note += error + " ";
                ok = false;
                break;
            }
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            (pass_no == 0 ? r.first_ms : r.second_ms) = ms;
        }
        if (!ok) {
            r.status = "失敗";
            r.failed = true;
            results.push_back(std::move(r));
            continue;
        }
        r.stable = identical(first, second);

        // 質感の画像 (M1-5) の重さ: 同じシーンを画像あり / なしで描いた時間 (3 回の一番速いもの。WARP なので CPU の時間)
        // 環境の解像度を上げたシーンは、同じように 1024 と比べる (M1-5b)。環境を背景に出すシーンは、出さないときと比べる (M2-20)
        const bool textures = std::any_of(t.scene.materials.begin(), t.scene.materials.end(),
                                          [](const scene3d::Material& m) { return scene3d::has_textures(m); });
        const bool backdrop = t.scene.environment.background.show;
        const bool measured = t.quality.ray_passes == 0;  // レイトレーシングのシーンは長いので計らない
        if (measured && (textures || backdrop || t.scene.environment.resolution != scene3d::Environment{}.resolution)) {
            scene3d::Scene plain = t.scene;
            if (backdrop) {
                plain.environment.background.show = false;
            } else {
                for (scene3d::Material& m : plain.materials) m.textures = {};
                plain.environment.resolution = scene3d::Environment{}.resolution;
            }
            double best[2] = {1e9, 1e9};
            for (int k = 0; k < 6; ++k) {  // 3 回ずつ続けて描く (交互だと、環境を GPU へ送り直す時間が入る)
                const int side = k / 3;
                in.scene = side == 0 ? &t.scene : &plain;
                Image scratch;
                std::string error;
                scene3d::plugin::SceneRenderReport report;
                const auto t0 = std::chrono::steady_clock::now();
                if (!renderer.render(target.Get(), in, report) || !read_back(device.Get(), target.Get(), scratch, error)) break;
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                best[side] = std::min(best[side], ms);
                if (k == 5) {  // 比べる用に、画像なし (環境は 1024)・背景なしの絵も成果物に残す
                    std::wstring ignored;
                    scene3d::render_test::write_png((opt.out / (scene3d::plugin::from_utf8(t.name) + L".plain.png")).wstring(),
                                                    scratch, ignored);
                }
            }
            char buf[96];
            std::snprintf(buf, sizeof(buf), backdrop   ? "背景あり %.1f ms / なし %.1f ms "
                                            : textures ? "画像あり %.0f ms / なし %.0f ms "
                                                       : "環境の解像度あり %.0f ms / 1024 %.0f ms ",
                          best[0], best[1]);
            r.note += buf;
        }

        // 集光模様の重さ (M2-37): 光の絵を描き直すとき (光る所の大きさを少しずつ変える) と、使い回すときの時間 (3 回の一番速いもの)
        bool caustics_steady = true;
        if (caustics > 0) {
            scene3d::Scene moved = t.scene;
            double best[2] = {1e9, 1e9};
            for (int k = 0; k < 6; ++k) {
                for (scene3d::Object& o : moved.objects) {
                    if (k < 3 && o.type == scene3d::ObjectType::Light) o.light.shadow_diffusion += 0.01f;
                }
                in.scene = &moved;
                Image scratch;
                std::string error;
                scene3d::plugin::SceneRenderReport report;
                const auto t0 = std::chrono::steady_clock::now();
                if (!renderer.render(target.Get(), in, report) || !read_back(device.Get(), target.Get(), scratch, error)) break;
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                best[k / 3] = std::min(best[k / 3], ms);
            }
            r.note += format("集光模様 ライト %d (描き直し %.0f ms / 使い回し %.0f ms) ", caustics, best[0], best[1]);
            // 元のシーンに戻して描き直すと、初めと同じ絵になる (動く場面でちらつかない)
            in.scene = &t.scene;
            Image again;
            std::string error;
            scene3d::plugin::SceneRenderReport report;
            caustics_steady = renderer.render(target.Get(), in, report) && read_back(device.Get(), target.Get(), again, error) &&
                              report.render.caustics_drawn == caustics && compare(again, first, t.tolerance).max <= 1;
        }

        // もう 1 つの作り方の場面 (M2-80) を描いて、同じ絵かを比べる
        bool same = true;
        if (t.same) {
            const scene3d::SceneIds same_ids(*t.same);
            scene3d::SceneShapes same_shapes(shapes, *t.same, scene3d::ShapeQuality::Final, glyphs, &same_ids);
            in.scene = &*t.same;
            in.shape_of = [&](const scene3d::Object& o) { return same_shapes.get(o); };
            Image other;
            std::string error;
            scene3d::plugin::SceneRenderReport report;
            if (!renderer.render(target.Get(), in, report) || !read_back(device.Get(), target.Get(), other, error)) {
                same = false;
            } else {
                const Diff d = compare(other, first, t.tolerance);
                // 効果の組の数も同じはず (1文字ずつに分けても、文字列の効果は 1 組のまま。M2-83)
                const bool same_effects = t.text_effects < 0 || report.render.text_effects == t.text_effects;
                if (!same_effects) r.note += format("もう 1 つの作り方の効果の組 %d ", report.render.text_effects);
                same = same_effects && d.same_size && d.fraction <= t.tolerance.fraction && d.mean <= t.tolerance.mean;
                r.note += format("もう 1 つの作り方との差 %zu 画素 (最大 %d) ", d.over, d.max);
                std::wstring ignored;
                if (!same) scene3d::render_test::write_png((opt.out / (scene3d::plugin::from_utf8(t.name) + L".same.png")).wstring(), other, ignored);
            }
        }

        std::wstring werror;
        const fs::path actual_path = opt.out / (scene3d::plugin::from_utf8(t.name) + L".png");
        if (!scene3d::render_test::write_png(actual_path.wstring(), first, werror)) {
            r.note += "画像を書けません: " + narrow(werror) + " ";
        }
        const fs::path baseline_path = opt.baseline / (scene3d::plugin::from_utf8(t.name) + L".png");
        if (opt.update) {
            if (scene3d::render_test::write_png(baseline_path.wstring(), first, werror)) {
                r.status = "更新";
            } else {
                r.status = "失敗";
                r.failed = true;
                r.note += "基準画像を書けません: " + narrow(werror) + " ";
            }
        } else {
            Image expected;
            if (!fs::exists(baseline_path)) {
                r.status = "基準なし";
                r.failed = true;
            } else if (!scene3d::render_test::read_png(baseline_path.wstring(), expected, werror)) {
                r.status = "失敗";
                r.failed = true;
                r.note += "基準画像を読めません: " + narrow(werror) + " ";
            } else {
                r.diff = compare(first, expected, t.tolerance);
                r.compared = true;
                const bool pass = r.diff.same_size && r.diff.fraction <= t.tolerance.fraction && r.diff.mean <= t.tolerance.mean;
                r.status = pass ? "OK" : "違う";
                r.failed = !pass;
                if (!r.diff.same_size) r.note += "大きさが違う ";
                if (r.diff.same_size && r.diff.max > 0) {
                    const fs::path diff_path = opt.out / (scene3d::plugin::from_utf8(t.name) + L".diff.png");
                    scene3d::render_test::write_png(diff_path.wstring(), r.diff.image, werror);
                }
            }
        }
        if (!same) {
            r.status = "失敗";
            r.failed = true;
            r.note += "もう 1 つの作り方で描くと、絵が違う ";
        }
        if (!caustics_steady) {
            r.status = "失敗";
            r.failed = true;
            r.note += "集光模様を描き直すと絵が変わる ";
        }
        if (!r.stable) {
            const Diff twice = compare(second, first, t.tolerance);
            if (!twice.same_size || twice.fraction > t.tolerance.fraction || twice.mean > t.tolerance.mean) {
                r.status = "失敗";
                r.failed = true;
                r.note += "2 回目の絵が違う (前の絵か描く状態が残っている) ";
                scene3d::render_test::write_png((opt.out / (scene3d::plugin::from_utf8(t.name) + L".second.png")).wstring(), second,
                                                werror);
            } else {
                r.note += "2 回描いて画素が違った (WARP が毎回同じでない) ";
            }
        }
        results.push_back(std::move(r));
    }

    // 結果の表 (ログと、CI ならジョブの概要にも)
    std::string table = "| シーン | 結果 | 違う画素 | 最大の差 | 平均の差 | 1 回目 | 2 回目 | 確かめること | メモ |\n"
                        "|---|---|---|---|---|---|---|---|---|\n";
    bool failed = false;
    for (const Result& r : results) {
        failed = failed || r.failed;
        const std::string over = r.compared ? format("%zu (%.3f%%)", r.diff.over, r.diff.fraction * 100.0) : "-";
        const std::string max = r.compared ? format("%d", r.diff.max) : "-";
        const std::string mean = r.compared ? format("%.3f", r.diff.mean) : "-";
        table += format("| %s | %s | %s | %s | %s | %.0f ms | %.0f ms | ", r.name.c_str(), r.status.c_str(), over.c_str(),
                        max.c_str(), mean.c_str(), r.first_ms, r.second_ms) +
                 r.about + " | " + r.note + " |\n";
    }
    if (results.empty()) {
        print("描くシーンがありません\n");
        return 2;
    }
    // ビルド時に作ったシェーダを使うはずなのに、実行時にコンパイルしたものがあれば失敗 (一覧への足し忘れ・入れ忘れ)
    const text3d::win::ShaderCodeStatus shaders = text3d::win::shader_code_status();
    const bool shaders_ok = shaders.unlisted == 0 && !(shaders.built_in && shaders.compiled > 0);
    failed = failed || !shaders_ok || !item_errors.empty();
    const std::string header = format("見た目のテスト (WARP %s、%dx%d、許容差: 画素の差 %d を超える画素が %.1f%% まで・平均の差 %.1f まで)\n\n", warp.c_str(),
                                      scene3d::render_test::kImageWidth, scene3d::render_test::kImageHeight,
                                      Tolerance{}.pixel, Tolerance{}.fraction * 100.0, Tolerance{}.mean);
    std::string footer = "\nシェーダ: " + narrow(shaders.note) + format("。使った数: ビルド時 %d 個、実行時 %d 個 (一覧に無い %d 個)\n",
                                                                       shaders.loaded, shaders.compiled, shaders.unlisted);
    footer += item_errors.empty() ? "文字の項目の読み書き: OK\n" : format("失敗: 文字の項目の読み書きが %d か所合いません (この表の上に出ています)。text_items.cpp の link_look を見てください。\n", static_cast<int>(item_errors.size()));
    if (!shaders_ok) footer += "失敗: ビルド時に作っていないシェーダを使いました。plugin/render/shaders.cmake の一覧に足してください。\n";
    if (failed && !opt.update) {
        footer += "\n違うシーンは、描いた画像 (name.png) と差の画像 (name.diff.png。許容差を超えた所が赤) を見てください。"
                 "見た目を変える変更で、新しい見た目が正しければ基準画像を更新します (docs/s4-warp.md)。\n";
    }
    print_summary(header + table + footer);
    {
        std::ofstream f(opt.out / L"result.txt", std::ios::binary);
        f << (failed ? "fail\n" : "pass\n");
    }
    return failed ? 1 : 0;
}

}  // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);  // WIC (PNG・環境の画像)
    int code = 2;
    try {
        code = run();
    } catch (const std::exception& e) {
        print(std::string("例外: ") + e.what() + "\n");
        code = 2;
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return code;
}
