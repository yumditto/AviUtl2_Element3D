#include "scene_renderer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <optional>
#include <utility>

#include "common.hpp"
#include "env_loader.hpp"
#include "plugin_state.hpp"
#include "scene3d/effect_switch.hpp"
#include "scene3d/fog.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/light.hpp"
#include "scene3d/light_caustics.hpp"
#include "scene3d/relief.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/shadow.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/volume.hpp"
#include "text3d/crystal_light.hpp"
#include "text3d/reflection.hpp"
#include "text3d/ray_sampling.hpp"
#include "text3d/refraction.hpp"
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

// 高さの画像で彫った形 (M2-29) は、彫った質感の画像の組を、視差なしのもの (後ろの半分) に替える。
// 急な段を深く彫った所は三角形が裏返ることがあり、裏を描かないと穴に見えるので、両面を描く
// (透ける質感は、奥の裏の面まで見えてしまうので今まで通り)
void use_relief_textures(const Scene& scene, FrameObject& object) {
    const auto change = [&](text3d::PbrMaterial& m) {
        const std::size_t n = scene.materials.size();
        if (m.textures >= 1 && m.textures <= n && has_relief(scene.materials[m.textures - 1])) {
            m.textures += static_cast<std::uint32_t>(n);
            if (m.alpha_mode != text3d::AlphaMode::Blend && !(m.transmission > 0.0f) && !(m.see_through > 0.0f)) m.double_sided = true;
        }
    };
    const auto change_faces = [&](text3d::FaceMaterials& f) {
        for (text3d::PbrMaterial* m : {&f.front, &f.bevel, &f.side, &f.back}) change(*m);
    };
    change_faces(object.materials.text);
    for (text3d::FaceMaterials& f : object.materials.borders) change_faces(f);
    for (text3d::PbrMaterial& m : object.model_materials) change(m);
}

// 光が通る質感 (クリスタル・ガラス) がある物か。影だけの物は自分を描かないので除く
bool has_glass(const DrawItem& item, const FrameParams& params) {
    if (item.shadow_only) return false;
    const auto glass = [](const text3d::PbrMaterial& m) { return text3d::light_passes(m); };
    const auto faces = [&](const text3d::FaceMaterials& f) { return glass(f.front) || glass(f.bevel) || glass(f.side) || glass(f.back); };
    if (item.materials && (faces(item.materials->text) || std::any_of(item.materials->borders.begin(), item.materials->borders.end(), faces))) return true;
    if (item.range_materials && std::any_of(item.range_materials->begin(), item.range_materials->end(), glass)) return true;
    // 底まで切った溝の底
    for (std::size_t i = 0; item.text_effects && i < params.side_grooves.size(); ++i) {
        if (params.side_grooves[i].count > 0 && params.side_grooves[i].cut && glass(params.groove_inlays[i].material)) return true;
    }
    return false;
}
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
// 裏からも見える質感があるか (モデルの三角形の範囲ごとの両面は別に見る)
bool has_two_sided(const FrameObject& fo) {
    const auto face = [](const text3d::FaceMaterials& f) {
        return f.front.double_sided || f.bevel.double_sided || f.side.double_sided || f.back.double_sided;
    };
    if (face(fo.materials.text) || std::any_of(fo.materials.borders.begin(), fo.materials.borders.end(), face)) return true;
    return std::any_of(fo.model_materials.begin(), fo.model_materials.end(), [](const text3d::PbrMaterial& m) { return m.double_sided; });
}
}  // namespace

std::string preloaded_key(const AssetPath& file, TextureKind kind) {
    return (text3d::texture_is_color(kind) ? "c:" : "d:") + std::to_string(file.image) + ":" + file.path;
}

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

    const float scene_h = static_cast<float>(scene.settings.height > 0 ? scene.settings.height : out_h);
    const bool framed = input.frame.width > 0 && input.frame.height > 0;  // 出力の枠の外まで描く (M2-66)
    const int frame_w = framed ? input.frame.width : out_w, frame_h = framed ? input.frame.height : out_h;
    const float view_scale = static_cast<float>(frame_h) / scene_h;  // 出力の大きさ / シーンの大きさ
    const std::optional<Camera> view = input.camera ? std::optional<Camera>(*input.camera) : active_camera(scene);
    // 被写界深度: ぼけの半径は出力の px (エディタは縮める)
    text3d::DofParams dof;
    if (view) dof = camera_dof_params(*view, static_cast<float>(frame_w) / view_scale, scene_h, view_scale);
    dof.rings = input.quality.dof == DofQuality::Light ? text3d::kDofLightRings : text3d::kDofMaxRings;
    if (input.uv_checker) dof.blur = 0.0f;
    // 高品質 (M2-25d): レンズの位置と一緒に縁もずらして何十回も描くので、アンチエイリアスと高品質の縮小は要らない
    const bool lens = input.quality.dof == DofQuality::High && text3d::dof_max_radius(dof) >= 1.0f;
    // レイトレーシング (M2-34) も同じように、縁をずらして何十回も描く
    const int rays = input.uv_checker ? 0 : std::clamp(input.quality.ray_passes, 0, text3d::kMaxRayPasses);
    // クリスタルの中を通る光 (M2-35)。レイトレーシングは自分で中をたどる
    static_assert(static_cast<int>(CrystalQuality::Standard) == text3d::kCrystalStandard && static_cast<int>(CrystalQuality::High) == text3d::kCrystalHigh);
    const int crystal = input.uv_checker || rays > 0 ? text3d::kCrystalOff : static_cast<int>(input.quality.crystal);
    // 映り込み (M2-39)。レイトレーシングは映り込みも光線で追う
    static_assert(static_cast<int>(ReflectionQuality::Standard) == text3d::kReflectionStandard && static_cast<int>(ReflectionQuality::High) == text3d::kReflectionHigh);
    const int reflection = input.uv_checker || rays > 0 ? text3d::kReflectionOff : static_cast<int>(input.quality.reflection);
    // 高品質の縮小: 内部は縦横 k 倍で描く (大きすぎるときは core が k を下げる)
    const int ssaa = lens || rays > 0 ? 1 : text3d::supersample_scale(input.quality.ssaa, out_w, out_h, text3d::win::kMaxTextureSize);
    const FrameCamera cam = make_frame_camera(view, static_cast<float>(out_w * ssaa),
                                              static_cast<float>(out_h * ssaa), scene_h,
                                              view_scale * static_cast<float>(ssaa));

    FrameParams p;
    p.frame = input.frame;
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
        p.textures.resize(scene.materials.size() * 2);  // 後ろの半分 = 高さの画像で彫った形に使う組 (M2-29。視差なし)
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
                if (input.textures) {
                    if (const auto it = input.textures->find(preloaded_key(m.textures[k].file, static_cast<TextureKind>(k))); it != input.textures->end()) {
                        t.files[k].loaded = it->second;
                        continue;
                    }
                }
                for (const std::string& c : asset_candidates(m.textures[k].file, project)) t.files[k].paths.push_back(from_utf8(c));
            }
            text3d::TextureMap& height = t.maps[static_cast<std::size_t>(TextureKind::Height)];
            if (height.relief) p.textures[scene.materials.size() + i] = t;
            height.relief = false;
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
        g.fog = l.fog;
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
    // 空気中の粒 (霧・煙・雲) に周りから来る光 = 環境の平均の色 + 環境光
    const auto environment_color = [&] {
        const text3d::EnvMips& env = p.environment ? *p.environment : text3d::win::default_environment();
        const text3d::EnvAdjust adjust = text3d::sanitized(p.env_adjust);
        if (env_mean_.id != env.id || !(env_mean_.adjust == adjust)) env_mean_ = {env.id, adjust, text3d::environment_mean(env, adjust)};
        return env_mean_.color * (p.env_intensity * adjust.diffuse);
    };
    // 霧と光の筋 (M2-54)
    if (scene.fog.enabled && !input.uv_checker) {
        p.fog.params = fog_params(scene.fog, environment_color(), rig.ambient);
        p.fog.quality = input.moving ? text3d::FogQuality::Light : input.quality.fog;
        p.fog.backdrop = input.geometry == nullptr;  // 3D配置 では、本体の物の手前に何も無い所の霧を敷かない
    }
    // 効果: 露出・ブルーム・グリント (値の意味は 3Dtext のダイアログと同じ。グリントの長さ・間隔は画像の高さに対する割合)
    const Effects fx = active_effects(scene.effects);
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
    p.dof = dof;  // 被写界深度。ピントまでの奥行きは world_camera が決めている
    p.dof_views = lens ? std::clamp(input.quality.dof_views, text3d::kDofLensViewCounts.front(), text3d::kDofLensViewCounts.back()) : 0;
    if (input.uv_checker) {
        // 模様の色をそのまま見せる (光・効果は掛けない)
        p.view_mode = 3;
        p.exposure = 1.0f;
        p.bloom.intensity = 0.0f;
        p.glint.intensity = 0.0f;
        p.ao.strength = 0.0f;
    }
    p.msaa = lens ? 1 : input.quality.msaa;
    p.ssaa = ssaa;
    p.ray_passes = rays;
    p.crystal = crystal;
    p.reflection = reflection;
    p.crystal_moving = input.moving;
    p.wait_crystal = input.wait_shaders;
    p.guard = input.guard;
    p.measure_gpu = input.measure_gpu;
    p.measure_wait_ms = input.measure_wait_ms;

    // 形 → GPU の頂点 (作り置きに無い形だけ作る)
    const std::uint64_t tick = ++tick_;
    std::vector<FrameObject> objects = frame_objects(scene);
    const SceneIds scene_ids(scene);
    std::vector<std::shared_ptr<const BuiltShape>> shapes(objects.size());
    std::vector<text3d::Vec3> centers(objects.size());
    std::vector<std::uint8_t> two_sided(objects.size(), 0);  // 裏からも見える質感がある
    for (std::size_t i = 0; i < objects.size(); ++i) {
        shapes[i] = input.shape_of ? input.shape_of(*objects[i].object) : nullptr;
        if (shapes[i] && shapes[i]->mesh) {
            const text3d::Bounds& b = shapes[i]->mesh->bounds;
            centers[i] = (b.min + b.max) * 0.5f;
        }
        two_sided[i] = has_two_sided(objects[i]) ? 1 : 0;
        if (shapes[i] && shapes[i]->relief) use_relief_textures(scene, objects[i]);
    }
    // 文字アニメ: 動いている間は文字ごとに動かした頂点 (半透明の文字は後ろに並べて奥から描く)
    // (くり抜き・合体に入っている文字は動かす前の形で組み合わせるので動かさない。S6-6・M2-46)
    std::vector<AnimMesh*> moving(objects.size(), nullptr);
    std::vector<std::uint8_t> fading(objects.size(), 0);  // 半透明の文字がある
    for (std::size_t i = 0; i < objects.size(); ++i) {
        const Object& object = *objects[i].object;
        const auto& shape = shapes[i];
        const TextAnimation& anim = object.effects.anim;
        if (!shape || !shape->mesh || object.type != ObjectType::Text || text_anim_at_rest(anim) || stack_root(scene, object, &scene_ids).object) continue;
        AnimMesh& am = anims_[{input.owner, object.id}];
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
        moving[i] = &am;
        if (rays == 0 && !am.translucent.empty()) {  // レイトレーシングは順によらないので、くじが変わらないように並べ替えない
            fading[i] = 1;
            centers[i] = (am.bounds.min + am.bounds.max) * 0.5f;
        }
    }
    // 散布 (M2-49) の写し
    std::vector<std::shared_ptr<const CopyList>> copies(objects.size());
    std::size_t copied_triangles = 0;
    SceneCopies scattered(scene, input.shape_of, &scene_ids);
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (!shapes[i] || !shapes[i]->mesh || shapes[i]->mesh->empty()) continue;
        copies[i] = scattered.get(*objects[i].object, *shapes[i]->mesh);
        if (copies[i]) copied_triangles += copies[i]->items.size() * shapes[i]->mesh->triangle_count;
    }
    // 3D配置では形を 1 枚ずつ本体へ渡すので、三角形の合計を抑える。どの散布も同じ割合で減らす (組み合わせた形の部分どうしは写しの数が同じなので、そろったまま)
    const bool too_many = input.geometry && copied_triangles > kHostCopyTriangles;
    const double keep = too_many ? static_cast<double>(kHostCopyTriangles) / static_cast<double>(copied_triangles) : 1.0;
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (!copies[i]) continue;
        const std::size_t want = copies[i]->items.size();
        if (too_many) copies[i] = first_copies(copies[i], std::max<std::size_t>(static_cast<std::size_t>(static_cast<double>(want) * keep), 1));
        report.copies += copies[i]->items.size();
        report.copies_left_out += want - copies[i]->items.size();
        const text3d::Bounds all = copies_bounds(*copies[i], moving[i] ? moving[i]->bounds : shapes[i]->mesh->bounds);
        centers[i] = (all.min + all.max) * 0.5f;
    }
    // 不透明なものを先に、後ろが透ける質感のもの・フェード中の文字を後に奥から (透けて後ろのオブジェクトが見えるように)
    const std::vector<std::size_t> order = draw_order(objects, centers, cam, fading);
    std::vector<text3d::AirItem> see_through;  // 後ろが透ける物の、items の番号と奥行き (draw_order と同じ測り方)
    const auto depth_of = [&](const text3d::Mat4& world, text3d::Vec3 c) { return (cam.view_proj * (world * text3d::Vec4{c.x, c.y, c.z, 1.0f})).w; };
    std::vector<DrawItem> items;
    items.reserve(objects.size());
    std::vector<ShadowItem> shadow_items;  // items と同じ並び (ライトの影)
    std::vector<const Object*> item_objects;
    for (const std::size_t index : order) {
        const FrameObject& fo = objects[index];
        const auto& shape = shapes[index];
        if (!shape || !shape->mesh || (copies[index] && copies[index]->items.empty())) continue;
        auto [it, inserted] = meshes_.try_emplace(shape->version);
        GpuMesh& gm = it->second;
        if (inserted) {
            const auto t0 = std::chrono::steady_clock::now();
            // つなげた写しを作らずに (大きなモデルで速い)。読み込んだモデルは頂点を共有したまま (番号で描く。S4-8)。
            // 読み込んだモデルは質感ごとの範囲も (M1-2)
            gm.vertices = text3d::win::to_gpu_vertices(*shape->mesh, gm.indices, gm.ranges);
            // 変形のために切った形は、頂点シェーダの変形の計算を減らすために頂点をまとめる
            if (!shape->uncut_key.empty()) text3d::win::share_vertices(gm.vertices, gm.indices);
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
        if (AnimMesh* am = moving[index]) {
            item.vertices = &am->vertices;
            item.indices = nullptr;  // 文字アニメの頂点は 3 頂点ずつ
            item.ranges = nullptr;
            item.version = am->version;
            item.cache_key = am;
            item.translucent = &am->translucent;
            local = am->bounds;
        }
        const DrawDeform deform = draw_deform(scene, *fo.object, *shape->mesh, &scene_ids);
        // 変形 (S6-5): 範囲は変形する前の形の外接直方体で決め、頂点シェーダで掛ける。影の範囲は変形した外接直方体
        if (!deform.empty()) {
            static_assert(kMaxDeformers == text3d::win::kMaxMeshDeforms, "core とシェーダの、重ねられる数を合わせる");
            item.deform_count = static_cast<int>(std::min<std::size_t>(deform.ops.size(), text3d::win::kMaxMeshDeforms));
            item.deform_eps = deform.eps;
            item.deform_in_group = deform.in_group;  // くり抜き・合体のグループの変形 (M2-17)
            item.deform_to = deform.to;
            item.deform_from = deform.from;
            if (rays > 0 || crystal > text3d::kCrystalOff || reflection > text3d::kReflectionOff) item.deform_vertex = [deform](text3d::Vec3& at, text3d::Vec3& n) { deform.vertex(at, n); };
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
        if (copies[index]) {
            item.copies = copies[index];
            const text3d::Bounds box = deform.shape_box(local);
            item.copy_box = deform.cull_box(local);
            shadow_items.push_back(make_shadow_item(copies_bounds(*item.copies, box), fo.world));
        } else {
            shadow_items.push_back(make_shadow_item(deform.box(local), deform.box_matrix(fo.world)));
        }
        if (!deform.empty() || item.copies) shadow_items.back().flat = false;  // 曲げた平面は自分にも、写しは写しどうしで影を落とす
        item.bounds = shadow_items.back().bounds;
        item_objects.push_back(fo.object);
        if (item.blend || fading[index]) see_through.push_back({items.size(), depth_of(fo.world, centers[index])});
        if (input.geometry) {
            const bool both = two_sided[index] || (item.ranges && std::any_of(item.ranges->begin(), item.ranges->end(),
                                                                              [](const text3d::MaterialRange& r) { return r.double_sided; }));
            input.geometry->push_back({item.vertices, item.indices, fo.world, deform, both, item.copies});
        }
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
    // 煙・雲 (M2-55) と浮遊物 (M2-56): 後ろが透ける物の間に、奥から順に挟む。3D配置 では出さない (本体の物との前後が決まらない)
    if (!input.uv_checker && !input.geometry) {
        std::vector<text3d::AirVolume> volumes;
        for (const Object& o : scene.objects) {
            if (o.type != ObjectType::Volume || !is_visible(scene, o, &scene_ids)) continue;
            const VolumeLook look = volume_look(o.volume, environment_color(), rig.ambient);
            const text3d::Mat4 world = world_matrix(scene, o, &scene_ids);
            const std::optional<text3d::Mat4> local = inverse_transform(world);
            if (!look.visible() || !local) continue;
            text3d::win::SceneVolume v;
            v.params = look.params;
            v.world = world;
            v.local = *local;
            v.color = look.color;
            v.light = look.light;
            v.anisotropy = look.anisotropy;
            v.shadow = look.shadow;
            v.ambient = look.ambient;
            v.glow = look.glow;
            const float depth = depth_of(world, {});
            volumes.push_back({text3d::air_before(see_through, items.size(), depth), depth});
            p.volumes.push_back(v);
        }
        p.volume_quality = input.moving ? text3d::FogQuality::Light : input.quality.fog;
        const auto t0 = std::chrono::steady_clock::now();
        text3d::MoteView seen;
        seen.view_proj = p.view_proj;
        seen.width = static_cast<float>(out_w);
        seen.height = static_cast<float>(out_h);
        seen.focus_z = p.dof_focus_z;
        seen.dof = p.dof;
        for (const Object& o : scene.objects) {
            if (o.type != ObjectType::Motes || !is_visible(scene, o, &scene_ids)) continue;
            const MotesLook look = motes_look(o.motes, environment_color(), rig.ambient);
            if (!look.visible()) continue;
            text3d::place_motes(text3d::make_motes(look.params), world_matrix(scene, o, &scene_ids), seen, static_cast<std::uint32_t>(p.mote_looks.size()), p.motes);
            p.mote_looks.push_back({look.color, look.light, look.ambient, look.anisotropy, look.glow, look.soft});
        }
        text3d::sort_motes(p.motes);
        p.airs = text3d::air_passes(volumes, p.motes, see_through, items.size());
        if (!p.motes.empty()) report.motes_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    // ライトの影 (S4-6): 影を落とす物の範囲に合わせてスライスを決め、物ごとにどのスライスへ描くかを決める
    ShadowPlan shadows;
    {
        for (std::size_t i = 0; i < items.size(); ++i) {
            const ShadowFlags& f = item_objects[i]->shadow;
            shadow_items[i].casts = f.cast;
            shadow_items[i].receives = f.receive || f.only;
        }
        shadows = plan_shadows(rig, shadow_items, input.quality.shadow_map, p.fog.params.visible() || !p.airs.empty());
        const ShadowPlan& plan = shadows;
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
        }
        // 平らな物は、影が落ちる先が無ければどのスライスにも描かない
        for (std::size_t i = 0; i < items.size(); ++i) items[i].shadow_slices = plan.item_slices[i];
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
    // クリスタルを通ったライトの光 (M2-37): ライトごとに、クリスタルとその周りを写す範囲を決める
    if (crystal > text3d::kCrystalOff) {
        std::vector<bool> glass(items.size());
        for (std::size_t i = 0; i < items.size(); ++i) glass[i] = has_glass(items[i], p);
        const CausticPlan plan = plan_caustics(rig, shadow_items, glass, shadows);
        for (std::size_t li = 0; li < plan.first.size(); ++li) {
            if (plan.first[li] < 0) continue;
            p.caustics.push_back({plan.frames[static_cast<std::size_t>(plan.first[li])], static_cast<int>(li), rig.lights[li].caustics});
        }
    }
    report.prepare_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t_prepare).count();
    const bool ok = renderer_.render(target, items, p, report.render);
    for (const text3d::win::RenderReport::TextureError& e : report.render.texture_errors) {
        report.texture_errors.push_back({scene.materials[e.set % scene.materials.size()].id, e.kind, e.reason});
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
