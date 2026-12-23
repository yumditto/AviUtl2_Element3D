#include "scene_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "common.hpp"
#include "env_loader.hpp"
#include "plugin_state.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/light.hpp"
#include "scene3d/shadow.hpp"
#include "scene3d/text_look.hpp"
#include "text3d/supersample.hpp"

namespace scene3d::plugin {

using text3d::win::DrawItem;
using text3d::win::FrameParams;

void warm_up_environment() { text3d::win::default_environment(); }

namespace {
text3d::Bounds vertex_bounds(const text3d::win::GpuVertices& vs) {
    if (vs.empty()) return {};
    text3d::Bounds b{{vs[0].px, vs[0].py, vs[0].pz}, {vs[0].px, vs[0].py, vs[0].pz}};
    for (const auto& v : vs) {
        b.min = {std::min(b.min.x, v.px), std::min(b.min.y, v.py), std::min(b.min.z, v.pz)};
        b.max = {std::max(b.max.x, v.px), std::max(b.max.y, v.py), std::max(b.max.z, v.pz)};
    }
    return b;
}

// 頂点の作り置きの上限 (頂点の数の合計)。GpuVertex は 68 バイトなので、およそ 100MB (GPU 側も同じだけ)。
// 長い文字列 (9 文字・縁 1 本・精度 最高) で 30 万頂点ほど
constexpr std::size_t kMaxCachedVertices = 1'500'000;
}  // namespace

void SceneRenderer::forget(const void*) {}

// 今回 (keep_tick) 使っていないものを、古い順に上限まで捨てる
void SceneRenderer::evict(std::uint64_t keep_tick) {
    std::size_t total = 0;
    // 番号 (4 バイト) も頂点 (68 バイト) に直して数える
    const auto size_of = [](const GpuMesh& m) { return m.vertices.size() + m.indices.size() / 17; };
    for (const auto& [v, m] : meshes_) total += size_of(m);
    while (total > kMaxCachedVertices) {
        auto oldest = meshes_.end();
        for (auto it = meshes_.begin(); it != meshes_.end(); ++it) {
            if (it->second.last_used >= keep_tick) continue;
            if (oldest == meshes_.end() || it->second.last_used < oldest->second.last_used) oldest = it;
        }
        if (oldest == meshes_.end()) break;
        total -= size_of(oldest->second);
        renderer_.forget(&oldest->second);
        meshes_.erase(oldest);
    }
}

const text3d::EnvMips* SceneRenderer::environment(const Scene& scene, const std::string& project_file,
                                                  std::wstring& error) {
    const Environment& e = scene.environment;
    if (!e.file.empty()) {
        // プロジェクトからの相対 → 予備の絶対パスの順に探す (見つからないものはすぐ飛ばす)
        std::wstring why;
        for (const std::string& candidate : asset_candidates(e.file, project_file)) {
            const std::wstring path = from_utf8(candidate);
            const text3d::win::EnvFileResult r = text3d::win::load_environment_file(path, e.resolution);
            if (r.env) {
                env_ = r.env;
                atmosphere_.reset();
                return env_.get();
            }
            // 見つかったが読めなかった理由を優先して出す
            if (why.empty() || r.error != L"ファイルが見つかりません") why = r.error + L": " + path;
        }
        error = why.empty() ? L"ファイルが見つかりません: " + from_utf8(e.file.path) : why;
    }
    if (e.preset == text3d::EnvPreset::Atmosphere) {  // 値から計算で作る (M2-22)。画像を読めなかったときも同じ
        env_.reset();
        atmosphere_ = text3d::shared_atmosphere_environment(e.sky());
        return &atmosphere_->mips;
    }
    env_.reset();
    atmosphere_.reset();
    const int preset = std::clamp(static_cast<int>(e.preset), 0, text3d::kEnvPresetCount - 1);
    return &text3d::win::preset_environment(static_cast<text3d::EnvPreset>(preset));
}

std::wstring SceneRenderReport::texture_error_text(const Scene& scene) const {
    std::wstring line;
    for (const TextureError& e : texture_errors) {
        const Material* m = find_material(scene, e.material);
        if (!line.empty()) line += L" / ";
        line += from_utf8((m && !m->name.empty() ? m->name : e.material) + "・" + std::string(texture_label(e.kind)) + ": ") + e.reason;
        if (m) line += L" (" + from_utf8(asset_shown_path(m->texture(e.kind).file)) + L")";
    }
    return line;
}

namespace {
// 裏からも見える質感があるか (描画が裏面カリングをしない所)
bool has_two_sided(const FrameObject& fo, const std::vector<text3d::MaterialRange>* ranges) {
    const auto face = [](const text3d::FaceMaterials& f) {
        return f.front.double_sided || f.bevel.double_sided || f.side.double_sided || f.back.double_sided;
    };
    if (face(fo.materials.text) || std::any_of(fo.materials.borders.begin(), fo.materials.borders.end(), face)) return true;
    if (std::any_of(fo.model_materials.begin(), fo.model_materials.end(), [](const text3d::PbrMaterial& m) { return m.double_sided; })) {
        return true;
    }
    return ranges && std::any_of(ranges->begin(), ranges->end(), [](const text3d::MaterialRange& r) { return r.double_sided; });
}
}  // namespace

bool SceneRenderer::render(ID3D11Texture2D* target, const SceneRenderInput& input, SceneRenderReport& report) {
    if (!target || !input.scene) {
        report.render.error = L"描く先かシーンがありません";
        return false;
    }
    const Scene& scene = *input.scene;
    const auto t_prepare = std::chrono::steady_clock::now();
    D3D11_TEXTURE2D_DESC desc{};
    target->GetDesc(&desc);
    const int out_w = static_cast<int>(desc.Width);
    const int out_h = static_cast<int>(desc.Height);

    // 高品質の縮小: 内部は縦横 k 倍で描く (大きすぎるときは core が k を下げる)
    const int ssaa = text3d::supersample_scale(input.quality.ssaa, out_w, out_h, text3d::win::kMaxTextureSize);
    const float scene_h = static_cast<float>(scene.settings.height > 0 ? scene.settings.height : out_h);
    const float view_scale = static_cast<float>(out_h) / scene_h;  // 出力の大きさ / シーンの大きさ
    const std::optional<Camera> view = input.camera ? std::optional<Camera>(*input.camera) : active_camera(scene);
    const FrameCamera cam = make_frame_camera(view, static_cast<float>(out_w * ssaa),
                                              static_cast<float>(out_h * ssaa), scene_h,
                                              view_scale * static_cast<float>(ssaa));

    FrameParams p;
    p.view_proj = cam.view_proj;
    p.eye = cam.eye;
    p.proj_focal_px = cam.focal_px;
    p.proj_near = cam.near_z;
    p.proj_far = cam.far_z;
    p.dof_focus_z = cam.focus_distance;
    p.environment = environment(scene, project_file(), report.env_error);
    p.env_intensity = std::max(scene.environment.intensity, 0.0f);
    p.env_rotation_deg = scene.environment.rotation;
    p.env_adjust = scene.environment.adjust;
    p.env_adjust.tint = text3d::srgb_to_linear(scene.environment.adjust.tint);
    // 環境を背景に (M2-20)
    if (const EnvironmentBackground& bg = scene.environment.background; bg.show) {
        p.background = {bg.blur, bg.brightness, bg.opacity, {}, atmosphere_ ? &atmosphere_->sky : nullptr};
        if (env_) {  // 画像の環境 (用意してある環境なら、environment をそのまま描く)
            for (const std::string& f : asset_candidates(scene.environment.file, project_file())) p.background.files.push_back(from_utf8(f));
        }
    }
    // 質感の画像 (M1-5): シーンの質感の順 (frame.cpp が PbrMaterial::textures に番号 + 1 を入れる)。読むのは描く物が使う分だけ
    if (std::any_of(scene.materials.begin(), scene.materials.end(), [](const Material& m) { return has_textures(m); })) {
        const std::string project = project_file();
        p.textures.resize(scene.materials.size());
        for (std::size_t i = 0; i < scene.materials.size(); ++i) {
            const Material& m = scene.materials[i];
            if (!has_textures(m)) continue;
            text3d::win::MaterialTextures& t = p.textures[i];
            const text3d::PbrMaterial v = resolve_material(m);
            t.maps = resolve_texture_maps(m);
            t.alpha_mode = v.alpha_mode;
            t.opacity = v.opacity;
            t.alpha_cutoff = v.alpha_cutoff;
            t.projection = v.projection;
            for (std::size_t k = 0; k < m.textures.size(); ++k) {
                if (!t.maps[k].on) continue;
                t.files[k].image = m.textures[k].file.image;
                for (const std::string& c : asset_candidates(m.textures[k].file, project)) t.files[k].paths.push_back(from_utf8(c));
            }
        }
    }
    // ライト (S4-5): 見えるライト (最大 8)。ライトが無ければ既定のキーライト
    const LightRig rig = resolve_lights(scene);
    light_profiles_.clear();
    for (const ShadeLight& l : rig.lights) {
        text3d::win::SceneLight g;
        g.type = static_cast<int>(l.type);
        g.radiance = l.radiance;
        g.position = l.position;
        g.forward = l.forward;
        g.half_right = l.half_right;
        g.half_up = l.half_up;
        g.disc = l.disc;
        g.falloff = static_cast<int>(l.falloff);
        g.radius = l.radius;
        g.falloff_distance = l.falloff_distance;
        g.cos_outer = l.cos_outer;
        g.cos_inner = l.cos_inner;
        g.shadow_darkness = l.shadow_darkness;
        g.source_radius = l.source_radius;
        if (const std::shared_ptr<const LightProfile> profile = load_light_profile(l.ies, project_file())) {  // 配光 (M2-23)
            if (profile->ok()) {
                auto it = std::find(light_profiles_.begin(), light_profiles_.end(), profile);
                if (it == light_profiles_.end()) {
                    p.light_profiles.push_back({profile->id, LightProfile::kColumns, LightProfile::kRows, profile->table.data()});
                    it = light_profiles_.insert(it, profile);
                }
                g.profile = static_cast<int>(it - light_profiles_.begin());
            } else {
                report.light_error = from_utf8(profile->error + ": " + l.ies.path);
            }
        }
        p.lights.push_back(g);
    }
    p.ambient = rig.ambient;
    // 効果: 露出・ブルーム・グリント (値の意味は 3Dtext のダイアログと同じ。グリントの長さ・間隔は画像の高さに対する割合)
    const Effects& fx = scene.effects;
    p.exposure = std::isfinite(fx.exposure) ? std::max(fx.exposure, 0.0f) : 1.0f;
    p.bloom.intensity = std::max(fx.bloom.intensity, 0.0f);
    p.bloom.threshold = std::max(fx.bloom.threshold, 0.0f);
    p.bloom.scatter = std::clamp(fx.bloom.scatter, 0.0f, 1.0f);
    p.glint.intensity = std::max(fx.glint.intensity, 0.0f);
    p.glint.threshold = std::max(fx.glint.threshold, 0.0f);
    p.glint.rays = std::clamp(fx.glint.rays, 2, text3d::kMaxGlintRays);
    p.glint.angle_deg = fx.glint.angle;
    p.glint.length = std::clamp(fx.glint.length, 0.0f, 0.5f);
    p.glint.spacing = std::clamp(fx.glint.spacing, 0.0f, 0.12f);
    // すき間の陰り (半径はシーンの単位なので、描く大きさによらない)
    p.ao.strength = std::isfinite(fx.ao.strength) ? std::clamp(fx.ao.strength, 0.0f, 1.0f) : 0.0f;
    p.ao.radius = std::isfinite(fx.ao.radius) ? std::clamp(fx.ao.radius, 1.0f, 1000.0f) : 24.0f;
    // 被写界深度: ぼけの半径は出力の px (エディタは縮める)。ピントの距離は make_frame_camera が決める
    if (const std::optional<Camera>& c = view) {
        const float blur = std::isfinite(c->aperture) ? std::clamp(c->aperture, 0.0f, text3d::kDofMaxBlur) : 0.0f;
        p.dof.blur = blur * view_scale;
        p.dof.focus_offset = 0.0f;
        p.dof.focus_range = std::isfinite(c->focus_range) ? std::max(c->focus_range, 0.0f) : 20.0f;
        p.dof.falloff = std::isfinite(c->focus_falloff) ? std::max(c->focus_falloff, 0.0f) : 200.0f;
    }
    if (input.uv_checker) {
        // 模様の色をそのまま見せる (光・効果は掛けない)
        p.view_mode = 3;
        p.exposure = 1.0f;
        p.bloom.intensity = 0.0f;
        p.glint.intensity = 0.0f;
        p.ao.strength = 0.0f;
        p.dof.blur = 0.0f;
    }
    p.msaa = input.quality.msaa;
    p.ssaa = ssaa;
    p.guard = input.guard;
    p.measure_gpu = input.measure_gpu;

    // 形 → GPU の頂点 (作り置きに無い形だけ作る)
    const std::uint64_t tick = ++tick_;
    const std::vector<FrameObject> objects = frame_objects(scene);
    const SceneIds scene_ids(scene);
    std::vector<std::shared_ptr<const BuiltShape>> shapes(objects.size());
    std::vector<text3d::Vec3> centers(objects.size());
    for (std::size_t i = 0; i < objects.size(); ++i) {
        shapes[i] = input.shape_of ? input.shape_of(*objects[i].object) : nullptr;
        if (shapes[i] && shapes[i]->mesh) {
            const text3d::Bounds& b = shapes[i]->mesh->bounds;
            centers[i] = (b.min + b.max) * 0.5f;
        }
    }
    // 不透明なものを先に、後ろが透ける質感のものを後に奥から (透けて後ろのオブジェクトが見えるように)
    const std::vector<std::size_t> order = draw_order(objects, centers, cam);
    std::vector<DrawItem> items;
    items.reserve(objects.size());
    std::vector<text3d::Bounds> item_bounds;  // items と同じ並び (ワールド)
    std::vector<const Object*> item_objects;
    for (const std::size_t index : order) {
        const FrameObject& fo = objects[index];
        const auto& shape = shapes[index];
        if (!shape || !shape->mesh) continue;
        auto [it, inserted] = meshes_.try_emplace(shape->version);
        GpuMesh& gm = it->second;
        if (inserted) {
            const auto t0 = std::chrono::steady_clock::now();
            // つなげた写しを作らずに (大きなモデルで速い)。読み込んだモデルは頂点を共有したまま (番号で描く。S4-8)。
            // 読み込んだモデルは質感ごとの範囲も (M1-2)
            gm.vertices = text3d::win::to_gpu_vertices(*shape->mesh, gm.indices, gm.ranges);
            report.convert_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ++report.meshes_converted;
        }
        gm.last_used = tick;
        DrawItem item;
        item.vertices = &gm.vertices;
        item.indices = &gm.indices;
        if (!gm.ranges.empty() && !fo.model_materials.empty()) {
            item.ranges = &gm.ranges;
            item.range_materials = &fo.model_materials;  // objects は render が終わるまで残る
        }
        item.version = shape->version;
        item.cache_key = &gm;
        text3d::Bounds local = shape->mesh->bounds;  // 影の範囲を決める外接直方体 (形の座標。fo.world で変える)
        // 文字アニメ: 動いている間は文字ごとに動かした頂点 (半透明の文字は後ろに並べて奥から描く)
        // (くり抜き・合体の中の文字は動かす前の形で組み合わせるので動かさない。S6-6)
        const TextAnimation& anim = fo.object->effects.anim;
        const DrawDeform deform = draw_deform(scene, *fo.object, *shape->mesh, &scene_ids);
        const bool operand = is_boolean_operand(scene, *fo.object, &scene_ids);
        if (fo.object->type == ObjectType::Text && !text_anim_at_rest(anim) && !operand) {
            AnimMesh& am = anims_[{input.owner, fo.object->id}];
            std::string key = text_anim_key(anim);
            if (am.shape_version != shape->version || am.key != key || am.version == 0) {
                const auto t0 = std::chrono::steady_clock::now();
                am.vertices = text3d::win::to_gpu_vertices(animate_text(*shape->mesh, shape->text, anim), am.translucent);
                am.bounds = vertex_bounds(am.vertices);
                am.shape_version = shape->version;
                am.key = std::move(key);
                am.version = ++anim_version_;
                report.anim_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ++report.anims_built;
            }
            am.last_used = tick;
            item.vertices = &am.vertices;
            item.indices = nullptr;  // 文字アニメの頂点は 3 頂点ずつ
            item.ranges = nullptr;
            item.version = am.version;
            item.cache_key = &am;
            item.translucent = &am.translucent;
            local = am.bounds;
        }
        // 変形 (S6-5): 範囲は変形する前の形の外接直方体で決め、頂点シェーダで掛ける。影の範囲は変形した外接直方体
        if (!deform.empty()) {
            item.deform_count = static_cast<int>(std::min<std::size_t>(deform.ops.size(), text3d::win::kMaxMeshDeforms));
            item.deform_eps = deform.eps;
            item.deform_in_group = deform.in_group;  // くり抜き・合体のグループの変形 (M2-17)
            item.deform_to = deform.to;
            item.deform_from = deform.from;
            for (int k = 0; k < item.deform_count; ++k) {
                const DeformOp& op = deform.ops[static_cast<std::size_t>(k)];
                text3d::win::MeshDeform& d = item.deforms[static_cast<std::size_t>(k)];
                d.type = op.type;
                d.axis = op.axis;
                d.u = op.u;
                d.v = op.v;
                d.center = op.center;
                d.lo = op.lo;
                d.hi = op.hi;
                d.base = op.base;
                d.length = op.length;
                d.amount = op.amount;
                d.freq = op.freq;
                d.phase = op.phase;
            }
        }
        item.projection = text3d::projection_frame(text3d::projection_bounds(*shape->mesh));  // 動かす・変形する前の形 (M1-4)
        item.world = fo.world;
        item.materials = &fo.materials;  // objects は render が終わるまで残る
        item.text_effects = fo.object->type == ObjectType::Text;
        item.blend = has_translucent(fo);  // 透けて見える割合か半透明 (M1-2) の質感
        // ライトの影 (S4-6)。影だけのものは自分を描かず、受けた影だけを出す
        item.receive_shadows = fo.object->shadow.receive;
        item.shadow_only = fo.object->shadow.only;
        item.bounds = transform_bounds(deform.box(local), deform.box_matrix(fo.world));
        item_bounds.push_back(item.bounds);
        item_objects.push_back(fo.object);
        if (input.geometry) input.geometry->push_back({item.vertices, item.indices, fo.world, deform, has_two_sided(fo, item.ranges)});
        items.push_back(item);
    }
    evict(tick);
    // 文字アニメの頂点: しばらく (約 10 秒分のフレーム) 使っていないものを捨てる (動き終わった・消えたオブジェクト)
    for (auto it = anims_.begin(); it != anims_.end();) {
        if (it->second.last_used + 600 < tick) {
            renderer_.forget(&it->second);
            it = anims_.erase(it);
        } else {
            ++it;
        }
    }
    report.objects = static_cast<int>(items.size());
    // ライトの影 (S4-6): 影を落とす物の範囲に合わせてスライスを決め、物ごとにどのスライスへ描くかを決める
    {
        std::vector<text3d::Bounds> casters;
        text3d::Bounds receivers{};
        bool has_receivers = false;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ShadowFlags& f = item_objects[i]->shadow;
            if (f.cast) casters.push_back(item_bounds[i]);
            if (!f.receive && !f.only) continue;
            const text3d::Bounds& b = item_bounds[i];
            if (!has_receivers) {
                receivers = b;
                has_receivers = true;
            } else {
                receivers.min = {std::min(receivers.min.x, b.min.x), std::min(receivers.min.y, b.min.y),
                                 std::min(receivers.min.z, b.min.z)};
                receivers.max = {std::max(receivers.max.x, b.max.x), std::max(receivers.max.y, b.max.y),
                                 std::max(receivers.max.z, b.max.z)};
            }
        }
        const ShadowPlan plan = plan_shadows(rig, casters, receivers, has_receivers, input.quality.shadow_map);
        p.shadow_resolution = plan.resolution;
        for (std::size_t li = 0; li < p.lights.size() && li < plan.first.size(); ++li) {
            p.lights[li].shadow_first = plan.first[li];
            if (plan.first[li] >= 0) ++report.shadow_lights;
        }
        const std::size_t n = std::min<std::size_t>(plan.slices.size(), text3d::win::kMaxShadowSlices);
        for (std::size_t si = 0; si < n; ++si) {
            const ShadowSlice& sl = plan.slices[si];
            text3d::win::SceneShadowSlice g;
            g.view_proj = sl.view_proj;
            g.near_z = sl.near_z;
            g.far_z = sl.far_z;
            g.scale = sl.scale;
            g.ortho = sl.ortho;
            g.empty = sl.empty;
            p.shadow_slices.push_back(g);
            if (sl.empty) continue;
            for (std::size_t i = 0; i < items.size(); ++i) {
                if (item_objects[i]->shadow.cast && !outside_clip(sl.view_proj, item_bounds[i])) {
                    items[i].shadow_slices |= std::uint64_t{1} << si;
                }
            }
        }
    }
    // 文字の質感の効果: 描画の部品は 1 組しか持てないので、最初に描く文字のものを使う
    for (const FrameObject& fo : objects) {
        if (fo.object->type != ObjectType::Text) continue;
        const auto shape = input.shape_of ? input.shape_of(*fo.object) : nullptr;
        if (!shape || !shape->mesh) continue;
        const TextEffects& e = fo.object->effects;
        const text3d::TextMesh& mesh = *shape->mesh;
        p.gradient = e.gradient;
        p.gradient_lo = {mesh.letters_bounds.min.x, mesh.letters_bounds.min.y};
        p.gradient_hi = {mesh.letters_bounds.max.x, mesh.letters_bounds.max.y};
        p.border_gradients = e.border_gradients;
        p.border_glow = e.border_glow;
        for (std::size_t i = 0; i < p.border_gradient_lo.size(); ++i) {
            const text3d::Bounds& b = mesh.layer_bounds[i + 1];
            p.border_gradient_lo[i] = {b.min.x, b.min.y};
            p.border_gradient_hi[i] = {b.max.x, b.max.y};
        }
        p.text_glow = e.glow;
        p.side_grooves = e.grooves;
        p.groove_inlays = e.inlays;
        p.side_z = mesh.side_z;
        p.shine = e.shine;
        if (e.shine.strength > 0.0f) p.shine_center = text3d::shine_center(mesh.bounds, e.shine);
        p.patterns = e.patterns;
        break;
    }
    report.prepare_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_prepare).count();
    const bool ok = renderer_.render(target, items, p, report.render);
    for (const text3d::win::RenderReport::TextureError& e : report.render.texture_errors) {
        report.texture_errors.push_back({scene.materials[e.set].id, e.kind, e.reason});
    }
    return ok;
}

void SceneRenderer::reset() {
    renderer_.reset();
    meshes_.clear();
    anims_.clear();
    env_.reset();
    atmosphere_.reset();
}

}  // namespace scene3d::plugin
