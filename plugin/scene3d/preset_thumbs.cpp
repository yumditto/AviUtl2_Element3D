#include "preset_thumbs.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <optional>
#include <utility>
#include <variant>

#include "common.hpp"
#include "image_file.hpp"
#include "plugin_state.hpp"
#include "preset_hub.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/model_preview.hpp"
#include "scene3d/scene_io.hpp"
#include "text3d/environment_thumbnail.hpp"

namespace scene3d::plugin {

namespace {

using Microsoft::WRL::ComPtr;

constexpr const char* kLookVersion = "1";     // 絵の作り方を変えたら増やす (残したファイルを作り直す)
constexpr int kEnvironmentWidth = 256;        // 環境の絵の横 (縦は半分)
constexpr std::size_t kMaxPictures = 2;       // 描くのを待つ形の数 (大きなモデルを何個もメモリに持たない)
constexpr std::size_t kMaxOnGpu = 400;        // GPU に持つ絵の数

// モデルの形には字形が要らない
class NoGlyphs final : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

std::string stamp_text(const std::string& path) {
    const std::optional<FileStamp> s = stat_file(path);
    return s ? "|" + std::to_string(s->time) + "," + std::to_string(s->size) : std::string("|?");
}

text3d::Rgba8Image environment_picture(const std::string& path, const text3d::EnvAdjust& adjust, std::string& error) {
    text3d::win::ImageReadOptions options;
    options.shrink_width = kEnvironmentWidth;
    options.max_side = kEnvironmentWidth * 2;
    text3d::win::ImageData data;
    std::wstring why;
    if (!text3d::win::read_image_file(from_utf8(path), options, data, why)) {
        error = to_utf8(why);
        return {};
    }
    if (const auto* hdr = std::get_if<text3d::EnvImage>(&data)) return text3d::environment_thumbnail(*hdr, kEnvironmentWidth, adjust);
    if (const auto* rgba = std::get_if<text3d::Rgba8Image>(&data)) {
        return text3d::environment_thumbnail(text3d::environment_from_srgb8(rgba->pixels.data(), rgba->width, rgba->height, rgba->width * 4),
                                             kEnvironmentWidth, adjust);
    }
    return {};
}

ComPtr<ID3D11ShaderResourceView> upload(ID3D11Device* device, const text3d::Rgba8Image& image) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(image.width);
    td.Height = static_cast<UINT>(image.height);
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    const D3D11_SUBRESOURCE_DATA init{image.pixels.data(), td.Width * 4, 0};
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    if (SUCCEEDED(device->CreateTexture2D(&td, &init, &tex))) device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
    return srv;
}

}  // namespace

// 裏のスレッドごとの、質感のプレビューの形の作り置き (形ごとに 1 つ。id はどれも同じ)
struct PresetThumbnails::Builders {
    ShapeBuilder of[4];
    ShapeBuilder& get(const Object& o) {
        return of[o.type == ObjectType::Text ? 2 : o.shape.kind == BasicShapeKind::Box ? 1 : o.shape.kind == BasicShapeKind::Gem ? 3 : 0];
    }
};

PresetThumbnails::PresetThumbnails(int workers) : workers_(std::max(workers, 1)) {}

//---------------------------------------------------------------------
//	頼む (画面を作る間)
//---------------------------------------------------------------------
PresetThumbnails::Thumb PresetThumbnails::environment(text3d::EnvPreset preset) {
    Environment e;
    e.preset = preset;
    e.atmosphere = {};
    return environment(e, {});
}

PresetThumbnails::Thumb PresetThumbnails::environment(const std::string& path) { return environment(Environment{}, path); }

PresetThumbnails::Thumb PresetThumbnails::environment(const Environment& environment, const std::string& path) {
    Job job;
    job.kind = Kind::Environment;
    job.path = path;
    job.scene.environment.preset = environment.preset;
    // 絵に効く値を並べて鍵にする
    char buf[256];
    const text3d::EnvAdjust& a = environment.adjust;
    job.want = path.empty() ? "preset:" + std::to_string(static_cast<int>(environment.preset)) : path;
    if (a.colors()) {
        job.scene.environment.adjust = a;
        std::snprintf(buf, sizeof(buf), "|c%g,%g,%g,%g,%g", a.tint.x, a.tint.y, a.tint.z, a.saturation, a.contrast);
        job.want += buf;
    }
    if (path.empty() && environment.preset == text3d::EnvPreset::Atmosphere) {
        job.scene.environment.atmosphere = environment.atmosphere;
        const text3d::Atmosphere s = environment.sky();
        std::snprintf(buf, sizeof(buf), "|s%g,%g,%g,%g,%g,%g,%g,%g", s.sun_elevation, s.sun_size, s.air, s.dust, s.ozone, s.ground.x, s.ground.y,
                      s.ground.z);
        job.want += buf;
    }
    job.slot = job.want;
    job.size = kEnvironmentWidth;
    job.keep = !path.empty() || environment.preset == text3d::EnvPreset::Atmosphere;  // 用意された景色はすぐ作れる
    return request(std::move(job));
}

PresetThumbnails::Thumb PresetThumbnails::model(const StoredPreset& preset, int size) {
    Job job;
    job.kind = Kind::ModelPreset;
    job.slot = job.path = preset.path;
    job.scene = preset.scene;
    job.size = size;
    return request(std::move(job));
}

PresetThumbnails::Thumb PresetThumbnails::model(const std::string& file, int size) {
    Job job;
    job.kind = Kind::Model;
    job.slot = job.path = file;
    job.size = size;
    return request(std::move(job));
}

PresetThumbnails::Thumb PresetThumbnails::material(const std::string& slot, const Scene& preview, const MaterialLook& look) {
    Job job;
    job.kind = Kind::Material;
    job.slot = slot;
    job.want = material_preview_key(preview);
    job.scene = preview;
    job.size = look.size;
    job.texture_size = look.texture_size;
    job.keep = look.keep;
    job.glyphs = look.glyphs;
    return request(std::move(job));
}

PresetThumbnails::Thumb PresetThumbnails::request(Job job) {
    Entry& e = entries_[job.slot];
    e.used = frame_;
    job.size = std::max(job.size, 1);
    const bool fresh = e.size == 0;
    // モデルは描き直すのが重いので、一覧の「大きさ」を大きく変えたときだけ (少しなら今の絵を伸び縮みさせる)
    const bool model = job.kind == Kind::Model || job.kind == Kind::ModelPreset;
    const bool resize = !fresh && (model ? e.error.empty() && (job.size * 4 > e.size * 5 || job.size * 2 < e.size) : job.size != e.size);
    if (!e.waiting && (fresh || e.check || resize || e.want != job.want) && !(hold_ && e.srv)) {
        if (!fresh && !resize && model) job.size = e.size;
        e.size = job.size;
        e.want = job.want;
        e.check = false;
        e.waiting = true;
        ++waiting_;
        job.have = e.key;
        enqueue(std::move(job));
    }
    return {e.srv ? static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(e.srv.Get())) : ImTextureID{}, e.error};
}

void PresetThumbnails::enqueue(Job job) {
    {
        const std::lock_guard lock(mutex_);
        jobs_.push_back(std::move(job));
    }
    while (static_cast<int>(threads_.size()) < workers_) {
        threads_.push_back(std::make_unique<IoThread>());
        threads_.back()->start([this] { run(); });
    }
    wake_.notify_one();
}

//---------------------------------------------------------------------
//	裏のスレッド
//---------------------------------------------------------------------
std::string PresetThumbnails::stamped_key(const Job& job) {
    std::string key = std::string(kLookVersion) + "|" + std::to_string(static_cast<int>(job.kind)) + "|" + std::to_string(job.size) + "|" + job.want;
    if (!job.path.empty()) key += "|" + job.path + stamp_text(job.path);
    if (job.kind == Kind::ModelPreset || job.kind == Kind::Material) {
        if (job.kind == Kind::Material) key += "|" + std::to_string(job.texture_size);
        const std::string project = project_file();
        for (const AssetPath& a : scene_assets(job.scene)) {
            // シーンの環境の画像は、プロジェクトからの相対のことがある
            std::string found = "?";
            for (const std::string& c : asset_candidates(a, project)) {
                if (const std::optional<FileStamp> s = stat_file(c)) {
                    found = c + "," + std::to_string(s->time) + "," + std::to_string(s->size);
                    break;
                }
            }
            key += "|" + found;
        }
    }
    return key;
}

void PresetThumbnails::make(Job& job, Builders& builders, Done& d) {
    if (job.kind == Kind::Environment) {
        const Environment& e = job.scene.environment;
        text3d::EnvAdjust adjust = e.adjust;
        adjust.tint = text3d::srgb_to_linear(adjust.tint);
        if (job.path.empty()) {
            d.image = text3d::environment_thumbnail(e.preset == text3d::EnvPreset::Atmosphere ? text3d::make_atmosphere_environment(e.sky(), kEnvironmentWidth)
                                                                                              : text3d::make_preset_environment(e.preset, kEnvironmentWidth),
                                                    kEnvironmentWidth, adjust);
        } else {
            d.image = environment_picture(job.path, adjust, d.error);
        }
        if (d.image.empty() && d.error.empty()) d.error = "画像が空です";
        if (d.error.empty() && job.keep) thumb_cache().store(d.key, d.image);
        return;
    }
    auto p = std::make_shared<Picture>();
    p->keep = job.keep;
    NoGlyphs none;
    if (job.kind == Kind::Material) {
        p->material = true;
        for (const Object& o : job.scene.objects) {
            if (std::shared_ptr<const BuiltShape> shape = builders.get(o).get(o, ShapeQuality::Final, job.glyphs ? *job.glyphs : none)) p->shapes[o.id] = shape;
        }
        for (const Material& m : job.scene.materials) {
            for (std::size_t k = 0; k < m.textures.size(); ++k) {
                const AssetPath& file = m.textures[k].file;
                if (file.empty()) continue;
                const auto kind = static_cast<TextureKind>(k);
                std::shared_ptr<const text3d::win::TextureRequest>& slot = p->textures[preloaded_key(file, kind)];
                if (slot) continue;
                auto request = std::make_shared<text3d::win::TextureRequest>();
                for (const std::string& c : asset_candidates(file, {})) request->paths.push_back(from_utf8(c));
                request->color = text3d::texture_is_color(kind);
                request->image = file.image;
                request->max_size = job.texture_size;
                text3d::win::preload_texture(*request);
                if (!request->pixels) request->paths.clear();  // 見つからなかった。画面のスレッドでもう一度探さない
                slot = std::move(request);
            }
        }
        p->scene = std::move(job.scene);
    } else {
        SharedShapeCache cache(1);  // 読んだファイルを、質感を作るのと形を作るので使い回す
        if (job.kind == Kind::Model) {
            const std::optional<FileStamp> stamp = stat_file(job.path);
            if (!stamp) {
                d.error = "ファイルが見つかりません";
                return;
            }
            add_model(job.scene, make_asset_path(job.path, {}), *cache.models.get(*stamp));
        }
        ShapeBuilder builder(&cache);
        for (const Object& o : job.scene.objects) {
            if (o.type != ObjectType::Model) continue;
            std::shared_ptr<const BuiltShape> shape = builder.get(o, ShapeQuality::Final, none);
            if (!shape) continue;
            if (!shape->error.empty()) {
                d.error = shape->error;
                return;
            }
            p->shapes[o.id] = std::move(shape);
        }
        p->scene = make_model_preview_scene(job.scene, [&](const Object& o) -> const BuiltShape* {
            const auto it = p->shapes.find(o.id);
            return it == p->shapes.end() ? nullptr : it->second.get();
        });
        if (p->scene.objects.empty()) d.error = "描ける形がありません";
    }
    if (d.error.empty()) d.picture = std::move(p);
}

void PresetThumbnails::run() {
    Builders builders;
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || (!jobs_.empty() && pictures_ < kMaxPictures); });
            if (stop_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        if (!job.store.empty()) {
            thumb_cache().store(job.want, job.store);
            continue;
        }
        Done d;
        d.slot = job.slot;
        d.want = job.want;
        try {
            d.key = stamped_key(job);
            if (d.key == job.have) {
                d.same = true;
            } else if (std::optional<text3d::Rgba8Image> image = job.keep ? thumb_cache().load(d.key) : std::nullopt) {
                d.image = std::move(*image);
            } else {
                make(job, builders, d);
            }
        } catch (const std::exception&) {
            d.error = "メモリが足りません";
        }
        const std::lock_guard lock(mutex_);
        if (stop_) return;
        if (d.picture) ++pictures_;
        done_.push_back(std::move(d));
    }
}

//---------------------------------------------------------------------
//	描く (フレームの初め)
//---------------------------------------------------------------------
bool PresetThumbnails::draw(ID3D11Device* device, const Picture& picture, Entry& e, bool& crystal_pending) {
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = static_cast<UINT>(e.size);
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    if (FAILED(device->CreateTexture2D(&td, nullptr, &tex)) || FAILED(device->CreateShaderResourceView(tex.Get(), nullptr, &srv))) return false;
    SceneRenderInput in;
    in.scene = &picture.scene;
    in.owner = this;
    in.quality.msaa = 4;
    in.quality.ssaa = 2;  // 小さな絵なので縮小で縁をなめらかに
    in.quality.shadow_map = 1024;
    if (picture.material) in.quality.crystal = picture.scene.render.preview.crystal;
    in.wait_shaders = false;
    in.guard = text3d::win::StateGuard::Manual;  // エディタのデバイス
    in.textures = &picture.textures;
    in.shape_of = [&](const Object& o) -> std::shared_ptr<const BuiltShape> {
        const auto it = picture.shapes.find(o.id);
        return it == picture.shapes.end() ? nullptr : it->second;
    };
    SceneRenderReport report;
    renderer_used_ = true;
    if (!renderer_.render(tex.Get(), in, report)) return false;
    crystal_pending = report.render.crystal_pending;
    e.tex = std::move(tex);
    e.srv = std::move(srv);
    return true;
}

bool PresetThumbnails::update(ID3D11Device* device, double budget_ms) {
    ++frame_;
    if (!device) return false;
    drop_unseen();
    if (!pending()) return false;
    read_back(device);
    const auto t0 = std::chrono::steady_clock::now();
    bool changed = false;
    const auto draw_now = [&](Entry& e, std::shared_ptr<Picture> picture) {
        bool crystal_pending = false;
        if (!draw(device, *picture, e, crystal_pending)) {
            e.error = "描けません";
            return;
        }
        if (crystal_pending) {
            e.crystal = std::move(picture);
        } else if (picture->keep) {
            // GPU の仕事が終わってから読む (この場では待たない)
            D3D11_TEXTURE2D_DESC td{};
            e.tex->GetDesc(&td);
            td.Usage = D3D11_USAGE_STAGING;
            td.BindFlags = 0;
            td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            Readback r{e.key, nullptr};
            if (SUCCEEDED(device->CreateTexture2D(&td, nullptr, &r.staging))) {
                ComPtr<ID3D11DeviceContext> ctx;
                device->GetImmediateContext(&ctx);
                ctx->CopyResource(r.staging.Get(), e.tex.Get());
                readbacks_.push_back(std::move(r));
            }
        }
    };
    if (crystal_wait_ && text3d::win::crystal_shaders_ready()) {
        crystal_wait_ = false;
        for (auto& [slot, e] : entries_) {
            if (std::shared_ptr<Picture> p = std::exchange(e.crystal, nullptr)) {
                draw_now(e, std::move(p));
                changed = true;
            }
        }
    }
    for (;;) {
        Done d;
        {
            const std::lock_guard lock(mutex_);
            if (done_.empty()) break;
            d = std::move(done_.front());
            done_.pop_front();
            if (d.picture) --pictures_;
        }
        wake_.notify_one();
        --waiting_;
        const auto it = entries_.find(d.slot);
        if (it == entries_.end()) continue;
        Entry& e = it->second;
        e.waiting = false;
        if (d.same) continue;
        changed = true;
        e.key = std::move(d.key);
        e.error = std::move(d.error);
        e.crystal.reset();
        if (!d.image.empty()) {
            e.tex.Reset();
            e.srv = upload(device, d.image);
        } else if (d.picture) {
            draw_now(e, std::move(d.picture));
            if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() > budget_ms) break;
        } else {
            e.tex.Reset();
            e.srv.Reset();
        }
    }
    crystal_wait_ = std::any_of(entries_.begin(), entries_.end(), [](const auto& kv) { return kv.second.crystal != nullptr; });
    trim();
    // 全部描き終わったら、GPU に送った頂点を放す
    if (waiting_ == 0 && !crystal_wait_ && renderer_used_) {
        renderer_.reset();
        renderer_used_ = false;
    }
    return changed;
}

void PresetThumbnails::read_back(ID3D11Device* device) {
    ComPtr<ID3D11DeviceContext> ctx;
    device->GetImmediateContext(&ctx);
    while (!readbacks_.empty()) {
        const Readback& r = readbacks_.front();
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr = ctx->Map(r.staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
        if (SUCCEEDED(hr)) {
            D3D11_TEXTURE2D_DESC td{};
            r.staging->GetDesc(&td);
            Job job;
            job.want = r.key;
            job.store = {static_cast<int>(td.Width), static_cast<int>(td.Height), std::vector<std::uint8_t>(std::size_t{td.Width} * td.Height * 4)};
            for (UINT y = 0; y < td.Height; ++y) {
                const auto* from = static_cast<const std::uint8_t*>(mapped.pData) + std::size_t{y} * mapped.RowPitch;
                std::uint8_t* to = job.store.pixels.data() + std::size_t{y} * td.Width * 4;
                for (UINT x = 0; x < td.Width; ++x, from += 4, to += 4) {  // BGRA → RGBA
                    to[0] = from[2];
                    to[1] = from[1];
                    to[2] = from[0];
                    to[3] = from[3];
                }
            }
            ctx->Unmap(r.staging.Get(), 0);
            enqueue(std::move(job));
        }
        readbacks_.pop_front();
    }
}

// 見えなくなったマスの頼みを取り下げる (流し読みで通り過ぎた分を作らない)
void PresetThumbnails::drop_unseen() {
    const std::lock_guard lock(mutex_);
    std::erase_if(jobs_, [&](const Job& job) {
        if (!job.store.empty()) return false;
        const auto it = entries_.find(job.slot);
        if (it != entries_.end() && it->second.used + 2 >= frame_) return false;
        if (it != entries_.end()) entries_.erase(it);
        --waiting_;
        return true;
    });
}

void PresetThumbnails::trim() {
    if (entries_.size() <= kMaxOnGpu) return;
    std::vector<std::pair<std::uint64_t, std::string>> old;
    for (const auto& [slot, e] : entries_) {
        if (!e.waiting && e.used + 2 < frame_) old.emplace_back(e.used, slot);
    }
    std::sort(old.begin(), old.end());
    const std::size_t extra = std::min(entries_.size() - kMaxOnGpu, old.size());
    for (std::size_t i = 0; i < extra; ++i) entries_.erase(old[i].second);
}

void PresetThumbnails::recheck() {
    for (auto& [slot, e] : entries_) e.check = true;
}

void PresetThumbnails::reset() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
        // 描いた絵を残すのは、時間が掛からないので済ませてから
        std::erase_if(jobs_, [](const Job& job) { return job.store.empty(); });
    }
    wake_.notify_all();
    for (const auto& t : threads_) t->join();
    threads_.clear();
    for (const Job& job : jobs_) thumb_cache().store(job.want, job.store);
    stop_ = false;
    jobs_.clear();
    done_.clear();
    readbacks_.clear();
    entries_.clear();
    renderer_.reset();
    renderer_used_ = crystal_wait_ = false;
    waiting_ = 0;
    pictures_ = 0;
}

}  // namespace scene3d::plugin
