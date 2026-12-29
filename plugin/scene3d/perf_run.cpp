#include "perf_run.hpp"

#include <windows.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <utility>

#include "common.hpp"
#include "dwrite_glyph_source.hpp"
#include "glyph_factory.hpp"
#include "height_images.hpp"
#include "scene3d/shape.hpp"
#include "scene_renderer.hpp"

// 計測したプラグインを見分ける印 (CI の PR の番号とコミット)。CMakeLists.txt がこのファイルにだけ渡す
#ifndef SCENE3D_BUILD_ID
#define SCENE3D_BUILD_ID "local"
#endif

namespace scene3d::plugin {

namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;

constexpr double kMegabyte = 1024.0 * 1024.0;
constexpr int kGpuWaitMs = 20000;  // 1 回の GPU を待つ時間の上限 (遅い PC でも測れるように、ふだんの 500 ms より長く)
constexpr auto kNotifyInterval = std::chrono::milliseconds(500);  // 画面を描き直すと計測の邪魔になるので間引く

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

std::wstring hr_text(const wchar_t* what, HRESULT hr) { return format(L"%ls (0x%08lX)", what, static_cast<unsigned long>(hr)); }

struct Device {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
};

// エディタと同じ作り方 (GPU で作れなければ WARP)
HRESULT create_device(bool warp, Device& out) {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = E_FAIL;
    for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (warp && type == D3D_DRIVER_TYPE_HARDWARE) continue;
        hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, static_cast<UINT>(std::size(levels)),
                               D3D11_SDK_VERSION, &out.device, nullptr, &out.context);
        if (SUCCEEDED(hr)) break;
    }
    return hr;
}

ComPtr<IDXGIAdapter> adapter_of(ID3D11Device* device) {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))) dxgi->GetAdapter(&adapter);
    return adapter;
}

// このプロセスが使っている GPU メモリ (専用メモリ。内蔵 GPU では共有メモリ)。取れなければ負
double memory_mb(IDXGIAdapter3* adapter) {
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (!adapter || FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) return -1.0;
    return static_cast<double>(info.CurrentUsage) / kMegabyte;
}

// 前の場面のメモリは少し遅れて解放されるので、減り終わるまで待ってから、場面の始まりの量にする
double settled_memory_mb(IDXGIAdapter3* adapter) {
    double last = memory_mb(adapter);
    if (last < 0.0) return last;
    int same = 0;
    for (int i = 0; i < 60 && same < 5; ++i) {
        Sleep(30);
        const double now = memory_mb(adapter);
        same = now > last - 1.0 && now < last + 1.0 ? same + 1 : 0;
        last = now;
    }
    return last;
}

PerfMachine describe(IDXGIAdapter* adapter, const PerfOptions& options) {
    PerfMachine m;
    m.width = options.width;
    m.height = options.height;
    m.gpu = m.driver = "不明";
    DXGI_ADAPTER_DESC desc{};
    if (adapter && SUCCEEDED(adapter->GetDesc(&desc))) m.gpu = to_utf8(desc.Description);
    LARGE_INTEGER v{};
    if (adapter && SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v))) {
        const auto high = static_cast<DWORD>(v.HighPart);
        m.driver = to_utf8(format(L"%u.%u.%u.%u", static_cast<unsigned>(HIWORD(high)), static_cast<unsigned>(LOWORD(high)),
                                  static_cast<unsigned>(HIWORD(v.LowPart)), static_cast<unsigned>(LOWORD(v.LowPart))));
    }
    m.version = to_utf8(kVersionText) + " " SCENE3D_BUILD_ID;
    SYSTEMTIME t{};
    GetLocalTime(&t);
    m.date = to_utf8(format(L"%04u-%02u-%02u %02u:%02u", static_cast<unsigned>(t.wYear), static_cast<unsigned>(t.wMonth),
                            static_cast<unsigned>(t.wDay), static_cast<unsigned>(t.wHour), static_cast<unsigned>(t.wMinute)));
    return m;
}

// 描けずに軽い描き方へ戻った物 (そのまま測ると、軽くなったように見える)。無ければ空
std::wstring missing_parts(const Scene& scene, const RenderQuality& quality, const SceneRenderReport& report) {
    const text3d::win::RenderReport& r = report.render;
    std::wstring out;
    const auto add = [&](const wchar_t* what, bool drawn, const std::wstring& reason) {
        if (drawn && reason.empty()) return;
        out += std::wstring(out.empty() ? L"" : L"、") + what + L"を描けません" + (reason.empty() ? L"" : L" (" + reason + L")");
    };
    if (quality.crystal != CrystalQuality::Light) {
        add(L"クリスタル", r.crystals > 0, r.crystal_error);
        add(L"集光模様", r.caustics > 0, r.caustic_error);
    }
    if (quality.reflection != ReflectionQuality::Off) add(L"映り込み", r.reflections > 0, r.reflection_error);
    if (scene.fog.enabled) add(L"霧", r.fog_cells > 0, r.fog_error);
    const bool volumes = std::any_of(scene.objects.begin(), scene.objects.end(), [](const Object& o) { return o.type == ObjectType::Volume; });
    if (volumes) add(L"煙", r.volumes > 0, r.volume_error);
    if (!report.texture_errors.empty()) add(L"画像", false, report.texture_error_text(scene));
    return out;
}

void add_note(PerfSceneResult& result, const std::wstring& note) {
    if (note.empty()) return;
    if (!result.note.empty()) result.note += "、";
    result.note += to_utf8(note);
}

// 1 つの場面。1 回描くごとに step(この場面の進み具合 0〜1) を呼ぶ。false なら中止
bool measure_scene(PerfScene id, const PerfOptions& options, IDWriteFactory2* dwrite, IDXGIAdapter3* adapter,
                   const std::function<bool(double)>& step, PerfSceneResult& result) {
    result.label = perf_scene_label(id);
    const Scene base = load_perf_scene(id);
    const double memory_before = settled_memory_mb(adapter);

    Device d;
    HRESULT hr = create_device(options.warp, d);
    if (FAILED(hr)) {
        add_note(result, hr_text(L"デバイスを作れません", hr));
        return true;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(options.width);
    desc.Height = static_cast<UINT>(options.height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;  // 本体の画像と同じ (HF64)
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> target;
    hr = d.device->CreateTexture2D(&desc, nullptr, &target);
    if (FAILED(hr)) {
        add_note(result, hr_text(L"描く先を作れません", hr));
        return true;
    }

    // 作り置きはこの場面だけのもの (前の場面・エディタの作り置きで初回が速くならないように)
    ShapeBuilder shapes;
    shapes.heights = &height_images();
    DWriteGlyphFactory glyphs{dwrite};
    SceneRenderer renderer;
    const RenderQuality quality = base.render.final;

    // 1 フレーム。本体のメディアオブジェクトの「ログ出力」の合計と同じ範囲を測る
    double total_ms = 0.0;
    SceneRenderReport report;
    const auto draw = [&](int frame) {
        const auto t0 = Clock::now();
        const Scene scene = perf_scene_frame(id, base, frame % kPerfFrames);
        const SceneIds ids(scene);
        SceneShapes scene_shapes(shapes, scene, ShapeQuality::Final, glyphs, &ids);
        for (const Object& o : scene.objects) {
            if (has_shape(o)) scene_shapes.get(o);
        }
        SceneRenderInput in;
        in.scene = &scene;
        in.owner = &renderer;
        in.quality = quality;
        in.shape_of = [&](const Object& o) { return scene_shapes.get(o); };
        in.measure_gpu = true;
        in.measure_wait_ms = kGpuWaitMs;
        report = {};
        const bool ok = renderer.render(target.Get(), in, report);
        total_ms = ms_since(t0);
        if (!ok) {
            add_note(result, L"描けません: " + report.render.error);
        } else if (const std::wstring missing = missing_parts(scene, quality, report); !missing.empty()) {
            add_note(result, missing);
            return false;
        }
        return ok;
    };

    const auto start = Clock::now();
    const auto seconds = [&] { return ms_since(start) / 1000.0; };
    // 慣らし。1 回目の時間は「初回」として残す
    for (int i = 0; i < options.warm_frames || seconds() < options.warm_seconds; ++i) {
        if (!draw(i)) return true;
        if (i == 0) result.first_ms = total_ms;
        if (!step(0.0)) return false;
        if (seconds() > options.max_seconds * 0.5) break;
    }
    std::vector<double> gpu, total, memory;
    for (int i = 0; i < options.frames; ++i) {
        if (i >= options.min_frames && seconds() > options.max_seconds) break;
        if (!draw(i)) return true;
        gpu.push_back(report.render.gpu_ms);
        total.push_back(total_ms);
        const double now = memory_before >= 0.0 ? memory_mb(adapter) : -1.0;
        memory.push_back(now >= 0.0 ? std::max(now - memory_before, 0.0) : -1.0);
        result.triangles = std::max(result.triangles, report.render.triangles);
        ++result.frames;
        if (!step(static_cast<double>(i + 1) / options.frames)) return false;
    }
    result.gpu_ms = perf_stat(std::move(gpu));
    result.total_ms = perf_stat(std::move(total));
    result.memory_mb = perf_stat(std::move(memory));
    if (result.memory_mb.max <= 0.0) result.memory_mb = {};  // 少しも増えないのは、量を数えない環境 (WARP など)
    if (result.gpu_ms.count < result.frames) add_note(result, format(L"GPU 時間を測れなかった回 %d", result.frames - result.gpu_ms.count));
    return true;
}

}  // namespace

PerfResult run_perf(const PerfOptions& options, const std::function<bool(const PerfProgress&)>& step) {
    PerfResult out;
    // GPU を調べるための仮のデバイス。アダプタは残しておき、場面ごとのメモリの量を見る
    ComPtr<IDXGIAdapter> adapter;
    {
        Device probe;
        const HRESULT hr = create_device(options.warp, probe);
        if (FAILED(hr)) {
            out.error = hr_text(L"計測のデバイスを作れません", hr);
            return out;
        }
        adapter = adapter_of(probe.device.Get());
    }
    ComPtr<IDXGIAdapter3> adapter3;
    if (adapter) adapter.As(&adapter3);
    out.machine = describe(adapter.Get(), options);
    const ComPtr<IDWriteFactory2> dwrite = text3d::win::create_dwrite_factory();
    if (!dwrite) {
        out.error = L"計測の文字を作れません (DirectWrite)";
        return out;
    }
    for (int i = 0; i < kPerfSceneCount && !out.cancelled; ++i) {
        const auto progress = [&](double part) {
            return step(PerfProgress{i, static_cast<int>((i + part) * 100.0 / kPerfSceneCount)});
        };
        if (!progress(0.0)) {
            out.cancelled = true;
            break;
        }
        PerfSceneResult r;
        out.cancelled = !measure_scene(static_cast<PerfScene>(i), options, dwrite.Get(), adapter3.Get(), progress, r);
        if (!out.cancelled) out.scenes.push_back(std::move(r));
    }
    return out;
}

void PerfJob::start(const PerfOptions& options, std::function<void()> changed) {
    stop();
    {
        const std::lock_guard lock(mutex_);
        progress_ = {};
        result_.reset();
    }
    cancel_ = false;
    running_ = true;
    try {
        thread_ = std::thread([this, options, changed = std::move(changed)] {
            const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            auto result = std::make_shared<PerfResult>();
            try {
                auto last = Clock::now() - kNotifyInterval;
                int scene = -1;
                *result = run_perf(options, [&](const PerfProgress& p) {
                    {
                        const std::lock_guard lock(mutex_);
                        progress_ = p;
                    }
                    if (p.scene != scene || Clock::now() - last >= kNotifyInterval) {
                        scene = p.scene;
                        last = Clock::now();
                        changed();
                    }
                    return !cancel_.load();
                });
            } catch (const std::exception& e) {
                result->error = L"計測中に例外が発生しました: " + from_utf8(e.what());
            } catch (...) {
                result->error = L"計測中に例外が発生しました";
            }
            if (SUCCEEDED(co)) CoUninitialize();
            {
                const std::lock_guard lock(mutex_);
                result_ = std::move(result);
            }
            running_ = false;
            changed();
        });
    } catch (...) {
        running_ = false;
        auto failed = std::make_shared<PerfResult>();
        failed->error = L"計測のスレッドを作れません";
        const std::lock_guard lock(mutex_);
        result_ = std::move(failed);
    }
}

void PerfJob::stop() {
    cancel_ = true;
    if (thread_.joinable()) thread_.join();
    running_ = false;
}

PerfProgress PerfJob::progress() const {
    const std::lock_guard lock(mutex_);
    return progress_;
}

std::shared_ptr<const PerfResult> PerfJob::result() const {
    const std::lock_guard lock(mutex_);
    return result_;
}

}  // namespace scene3d::plugin
