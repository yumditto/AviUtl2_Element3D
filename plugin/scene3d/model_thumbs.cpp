#include "model_thumbs.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <exception>
#include <utility>

#include "scene3d/model_preview.hpp"

namespace scene3d::plugin {

namespace {

constexpr std::size_t kMaxReady = 2;  // 描くのを待つ形の数 (大きなモデルを何個もメモリに持たない)

// モデルの形には字形が要らない
class NoGlyphs final : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

}  // namespace

ModelThumbnails::Thumb ModelThumbnails::request(const std::string& key, const Scene* preset, int size) {
    const auto [it, added] = entries_.try_emplace(key);
    Entry& e = it->second;
    size = std::max(size, 1);
    if (added) e.stamp = stat_file(key);
    // 一覧の「大きさ」を大きく変えたときだけ描き直す (少しなら今の絵を伸び縮みさせる)
    const bool resize = e.size > 0 && e.error.empty() && (size * 4 > e.size * 5 || size * 2 < e.size);
    if (!e.waiting && (added || resize)) {
        e.size = size;
        e.waiting = true;
        ++waiting_;
        {
            const std::lock_guard lock(mutex_);
            jobs_.push_back({key, preset ? *preset : Scene{}, preset != nullptr});
            if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
        }
        wake_.notify_one();
    }
    return {e.srv ? static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(e.srv.Get())) : ImTextureID{}, e.error};
}

ModelThumbnails::Done ModelThumbnails::build(Job job) {
    Done d;
    d.key = std::move(job.key);
    try {
        SharedShapeCache cache(1);  // 読んだファイルを、質感を作るのと形を作るので使い回す
        if (!job.preset) {
            const std::optional<FileStamp> stamp = stat_file(d.key);
            if (!stamp) {
                d.error = "ファイルが見つかりません";
                return d;
            }
            add_model(job.scene, make_asset_path(d.key, {}), *cache.models.get(*stamp));
        }
        ShapeBuilder builder(&cache);
        NoGlyphs glyphs;
        for (const Object& o : job.scene.objects) {
            if (o.type != ObjectType::Model) continue;
            std::shared_ptr<const BuiltShape> shape = builder.get(o, ShapeQuality::Final, glyphs);
            if (!shape) continue;
            if (!shape->error.empty()) {
                d.error = shape->error;
                return d;
            }
            d.shapes[o.id] = std::move(shape);
        }
        d.scene = make_model_preview_scene(job.scene, [&](const Object& o) -> const BuiltShape* {
            const auto it = d.shapes.find(o.id);
            return it == d.shapes.end() ? nullptr : it->second.get();
        });
        if (d.scene.objects.empty()) d.error = "描ける形がありません";
    } catch (const std::exception&) {
        d.error = "メモリが足りません";
    }
    return d;
}

void ModelThumbnails::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || (!jobs_.empty() && done_.size() < kMaxReady); });
            if (stop_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        Done d = build(std::move(job));
        const std::lock_guard lock(mutex_);
        done_.push_back(std::move(d));
    }
}

bool ModelThumbnails::draw(ID3D11Device* device, const Done& done, Entry& e) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = static_cast<UINT>(e.size);
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &tex)) || FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, &srv))) return false;
    SceneRenderInput in;
    in.scene = &done.scene;
    in.owner = this;
    in.quality.msaa = 4;
    in.quality.ssaa = 2;  // 小さな絵なので縮小で縁をなめらかに
    in.quality.shadow_map = 1024;
    in.guard = text3d::win::StateGuard::Manual;  // エディタのデバイス
    in.shape_of = [&](const Object& o) -> std::shared_ptr<const BuiltShape> {
        const auto it = done.shapes.find(o.id);
        return it == done.shapes.end() ? nullptr : it->second;
    };
    SceneRenderReport report;
    renderer_used_ = true;
    if (!renderer_.render(tex.Get(), in, report)) return false;
    e.tex = std::move(tex);
    e.srv = std::move(srv);
    return true;
}

bool ModelThumbnails::render_pending(ID3D11Device* device, double budget_ms) {
    if (!device || waiting_ == 0) return false;
    const auto t0 = std::chrono::steady_clock::now();
    bool changed = false;
    for (;;) {
        Done d;
        {
            const std::lock_guard lock(mutex_);
            if (done_.empty()) break;
            d = std::move(done_.front());
            done_.pop_front();
        }
        wake_.notify_one();
        --waiting_;
        changed = true;
        if (const auto it = entries_.find(d.key); it != entries_.end()) {
            Entry& e = it->second;
            e.waiting = false;
            e.error = std::move(d.error);
            if (e.error.empty() && !draw(device, d, e)) e.error = "描けません";
        }
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() > budget_ms) break;
    }
    // 全部描き終わったら、GPU に送った頂点を放す
    if (waiting_ == 0 && renderer_used_) {
        renderer_.reset();
        renderer_used_ = false;
    }
    return changed;
}

void ModelThumbnails::refresh() {
    std::erase_if(entries_, [](const auto& kv) { return !kv.second.waiting && stat_file(kv.first) != kv.second.stamp; });
}

void ModelThumbnails::reset() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
        jobs_.clear();
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    stop_ = false;
    done_.clear();
    entries_.clear();
    renderer_.reset();
    renderer_used_ = false;
    waiting_ = 0;
}

}  // namespace scene3d::plugin
