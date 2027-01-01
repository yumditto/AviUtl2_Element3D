#include "scene3d/picture_key.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <optional>
#include <type_traits>

#include "scene3d/frame.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/relief.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/solo.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d {

namespace {

constexpr std::uint64_t kC1 = 0x87c37b91114253d5ull, kC2 = 0x4cf5ad432745937full;

std::uint64_t finish(std::uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdull;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ull;
    return k ^ (k >> 33);
}

}  // namespace

void KeyHash::block(std::uint64_t k1, std::uint64_t k2) {
    h1_ ^= std::rotl(k1 * kC1, 31) * kC2;
    h1_ = (std::rotl(h1_, 27) + h2_) * 5 + 0x52dce729;
    h2_ ^= std::rotl(k2 * kC2, 33) * kC1;
    h2_ = (std::rotl(h2_, 31) + h1_) * 5 + 0x38495ab5;
}

void KeyHash::word(std::uint64_t v) {
    if (count_++ % 2 == 0) first_ = v;
    else block(first_, v);
}

void KeyHash::text(std::string_view s) {
    word(s.size());
    for (std::size_t i = 0; i < s.size(); i += 8) {
        std::uint64_t v = 0;
        std::memcpy(&v, s.data() + i, std::min<std::size_t>(s.size() - i, 8));
        word(v);
    }
}

PictureKey KeyHash::result() const {
    KeyHash h = *this;
    if (h.count_ % 2 != 0) h.block(h.first_, 0);
    std::uint64_t a = h.h1_ ^ h.count_, b = h.h2_ ^ h.count_;
    a += b;
    b += a;
    a = finish(a);
    b = finish(b);
    a += b;
    b += a;
    return {a, b};
}

namespace {

// 何にでも変わる値。メンバーの数を数えるのに使う (基底のある構造体は、下の「全部のメンバー」の書き方ができないため)
struct Any {
    template <class T>
    operator T() const;
};
template <class T, class... A>
concept MadeOf = requires { T{std::declval<A>()...}; };

// シーンの値を鍵に入れる。
// 構造体は「const auto& [全部のメンバー] = o;」と受けてから、絵に効くものを渡す。メンバーを足すとここがコンパイルできなくなるので、
// 絵に効く値なら並びと all(...) の両方へ、効かない値なら並びだけに足す (効かない理由も書く)。テストは test_picture_key.cpp。
// 時間で変わる値の元 (速さ・出す範囲・キーなど) は、その時間の絵には要らないが、「どの時間でも同じ絵になるか」には要る。
// source_ のとき (source_key) だけ入れる
class SceneKey : public KeyHash {
public:
    explicit SceneKey(bool source = false) : source_(source) {}

    template <class... T>
    void all(const T&... v) {
        (add(v), ...);
    }

    template <class T>
        requires std::is_enum_v<T>
    void add(T v) { word(static_cast<std::uint64_t>(v)); }
    template <class T>
        requires std::is_integral_v<T>
    void add(T v) { word(static_cast<std::uint64_t>(v)); }
    void add(float v) { word(std::bit_cast<std::uint32_t>(v)); }
    void add(double v) { word(std::bit_cast<std::uint64_t>(v)); }
    void add(const std::string& v) { text(v); }
    template <class T>
    void add(const std::vector<T>& v) {
        word(v.size());
        for (const T& x : v) add(x);
    }
    template <class T, std::size_t N>
    void add(const std::array<T, N>& v) {
        for (const T& x : v) add(x);
    }
    void add(const PictureKey& v) { all(v.a, v.b); }

    //-----------------------------------------------------------------
    //	text3d の部品
    //-----------------------------------------------------------------
    void add(const text3d::Vec2& o) {
        const auto& [x, y] = o;
        all(x, y);
    }
    void add(const Vec3& o) {
        const auto& [x, y, z] = o;
        all(x, y, z);
    }
    void add(const text3d::Atmosphere& o) {
        const auto& [sun_elevation, sun_size, air, dust, ozone, ground] = o;
        all(sun_elevation, sun_size, air, dust, ozone, ground);
    }
    void add(const text3d::EnvAdjust& o) {
        const auto& [tilt_x, tilt_z, reflection, diffuse, tint, saturation, contrast] = o;
        all(tilt_x, tilt_z, reflection, diffuse, tint, saturation, contrast);
    }
    void add(const text3d::GradientStop& o) {
        const auto& [color, position] = o;
        all(color, position);
    }
    void add(const text3d::ColorGradient& o) {
        const auto& [enabled, stops, count, angle_deg, blend, range, slot_mask] = o;
        all(enabled, stops, count, angle_deg, blend, range, slot_mask);
    }
    void add(const text3d::TextGlowParams& o) {
        const auto& [strength, color, mode, slot_mask, pulse_speed, pulse_depth] = o;
        all(strength, color, mode, slot_mask, pulse_speed, pulse_depth);
    }
    void add(const text3d::SideGrooveParams& o) {
        const auto& [count, width, depth, darkness, slot_mask, cut] = o;
        all(count, width, depth, darkness, slot_mask, cut);
    }
    void add(const text3d::PbrMaterial& o) {
        const auto& [base_color, metallic, roughness, emission, transmission, ior, dispersion, see_through, iridescence, film_thickness, opacity,
                     specular, refraction, alpha_mode, alpha_cutoff, double_sided, projection, occlusion, textures, alpha_image, thickness,
                     emission_edge, shader, shader_color, shader_params] = o;
        all(base_color, metallic, roughness, emission, transmission, ior, dispersion, see_through, iridescence, film_thickness, opacity, specular,
            refraction, alpha_mode, alpha_cutoff, double_sided, projection, occlusion, textures, alpha_image, thickness, emission_edge, shader,
            shader_color, shader_params);
    }
    void add(const text3d::SideGrooveInlay& o) {
        const auto& [from_inner, material] = o;
        all(from_inner, material);
    }
    void add(const text3d::SideStepParams& o) {
        const auto& [count, width, height] = o;
        all(count, width, height);
    }
    void add(const text3d::ShineParams& o) {
        const auto& [strength, position, angle_deg, width, softness, color, slot_mask] = o;
        all(strength, position, angle_deg, width, softness, color, slot_mask);
    }
    void add(const text3d::SurfacePattern& o) {
        const auto& [type, slot_mask, strength, scale, angle_deg, color] = o;
        all(type, slot_mask, strength, scale, angle_deg, color);
    }
    void add(const text3d::UnitPlace& o) {
        const auto& [index, count] = o;
        all(index, count);
    }
    void add(const text3d::TextPart& o) {
        const auto& [lo, hi, letter, word, line, pieces, border_step] = o;
        all(lo, hi, letter, word, line, pieces, border_step);
    }
    void add(const text3d::PiecePlace& o) {
        const auto& [count, most, first, center, outside] = o;
        all(count, most, first, center, outside);
    }
    void add(const text3d::PieceRule& o) {
        const auto& [on, order, restart, letter_pivot, numbered, border_last] = o;
        all(on, order, restart, letter_pivot, numbered, border_last);
    }
    void add(const text3d::AnimTransform& o) {
        const auto& [position, rotation_deg, scale, opacity, pivot] = o;
        all(position, rotation_deg, scale, opacity, pivot);
    }
    void add(const text3d::ArcParams& o) {
        const auto& [bend_deg, direction_deg, rotate_deg, align, pivot] = o;
        all(bend_deg, direction_deg, rotate_deg, align, pivot);
    }
    void add(const text3d::RangeSelector& o) {
        const auto& [unit, order, seed, start, end, offset, shape, transform, pieces] = o;
        all(unit, order, seed, start, end, offset, shape, transform, pieces);
    }
    void add(const text3d::TextAnimParams& o) {
        const auto& [unit, order, direction, easing, overlap, seed, transform, custom_curve, pieces] = o;
        all(unit, order, direction, easing, overlap, seed, transform, custom_curve, pieces);
    }
    void add(const text3d::DelayAnimParams& o) {
        const auto& [unit, order, seed, delay, pieces] = o;
        all(unit, order, seed, delay, pieces);
    }

    //-----------------------------------------------------------------
    //	質感
    //-----------------------------------------------------------------
    void add(const AssetPath& o) {
        const auto& [path, absolute, image] = o;
        all(path, absolute, image);
    }
    void add(const TextureSlot& o) {
        const auto& [file, enabled, strength, scale_x, scale_y, offset_x, offset_y, rotation, wrap, channel, invert] = o;
        all(file, enabled, strength, scale_x, scale_y, offset_x, offset_y, rotation, wrap, channel, invert);
    }
    void add(const ToonShader& o) {
        const auto& [steps, border, softness, highlight, shadow_color] = o;
        all(steps, border, softness, highlight, shadow_color);
    }
    void add(const FresnelShader& o) {
        const auto& [color, brightness, strength, power] = o;
        all(color, brightness, strength, power);
    }
    void add(const VelvetShader& o) {
        const auto& [color, strength, roughness] = o;
        all(color, strength, roughness);
    }
    void add(const ClearcoatShader& o) {
        const auto& [color, strength, roughness] = o;
        all(color, strength, roughness);
    }
    void add(const HairlineShader& o) {
        const auto& [anisotropy, angle, streak, size, shape] = o;
        all(anisotropy, angle, streak, size, shape);
    }
    void add(const GlitterShader& o) {
        const auto& [color, density, size, strength, spread] = o;
        all(color, density, size, strength, spread);
    }
    void add(const SubsurfaceShader& o) {
        const auto& [color, strength, spread, through] = o;
        all(color, strength, spread, through);
    }
    void add(const HalftoneShader& o) {
        const auto& [color, size, angle, border, highlight] = o;
        all(color, size, angle, border, highlight);
    }
    void add(const Material& o) {
        // name・preset は画面の表示用
        const auto& [id, name, preset, base_color, opacity, metallic, roughness, specular, ior, occlusion, normal_scale, height_scale, relief,
                     transmission, refraction, dispersion, thickness, see_through, iridescence, film_thickness, emission, emission_strength,
                     emission_edge, alpha_mode, alpha_cutoff, double_sided, projection, textures, shader, toon, fresnel, velvet, clearcoat, hairline,
                     glitter, subsurface, halftone] = o;
        all(id, base_color, opacity, metallic, roughness, specular, ior, occlusion, normal_scale, height_scale, relief, transmission, refraction,
            dispersion, thickness, see_through, iridescence, film_thickness, emission, emission_strength, emission_edge, alpha_mode, alpha_cutoff,
            double_sided, projection, textures, shader, toon, fresnel, velvet, clearcoat, hairline, glitter, subsurface, halftone);
    }

    //-----------------------------------------------------------------
    //	形
    //-----------------------------------------------------------------
    void add(const Transform& o) {
        const auto& [position, rotation, scale, pivot] = o;
        all(position, rotation, scale, pivot);
    }
    void add(const PathPoint& o) {
        const auto& [p, in, out, smooth] = o;  // smooth はハンドルの動かし方 (形には出ない)
        all(p, in, out);
    }
    void add(const PathContour& o) {
        const auto& [points, closed] = o;
        all(points, closed);
    }
    void add(const GemShape& o) {
        const auto& [cut, table, crown, girdle] = o;
        all(cut, table, crown, girdle);
    }
    void add(const QuartzShape& o) {
        const auto& [sides, tip, double_ended, irregular, count, spread, seed] = o;
        all(sides, tip, double_ended, irregular, count, spread, seed);
    }
    void add(const BasicShape& o) {
        const auto& [kind, size, segments, rings, roundness, round_segments, size_link, gem, quartz] = o;  // size_link は値の動かし方
        all(kind, size, segments, rings, roundness, round_segments, gem, quartz);
    }
    void add(const MixWeight& o) {
        const auto& [object, weight] = o;
        all(object, weight);
    }
    void add(const ScatterSettings& o) {
        const auto& [area, size, by_density, count, density, spacing, seed, rotation, rotation_random, scale_min, scale_max, surface, facing, slope,
                     align, contact, lift, mix, weights, preview] = o;
        all(area, size, by_density, count, density, spacing, seed, rotation, rotation_random, scale_min, scale_max, surface, facing, slope, align,
            contact, lift, mix, weights, preview);
    }
    void add(const Deformer& o) {
        const auto& [id, type, axis, enabled, amount, direction, base, wavelength, phase, noise, detail, axes, offset, object, op, scatter,
                     range_lo, range_hi] = o;
        all(id, type, axis, enabled, amount, direction, base, wavelength, phase, noise, detail, axes, offset, object, op, range_lo, range_hi);
        if (o.scatters()) add(scatter);
    }
    void add(const TextShape& o) {
        // strings・string_index は、その時間の文字列 (string) になっている (compose_scene_texts。M2-80)
        const auto& [string, font, size, depth, letter_spacing, line_spacing, align, strings, string_index, offset] = o;
        all(string, font, size, depth, letter_spacing, line_spacing, align, offset);
        if (source_) all(strings, string_index);
    }
    void add(const LetterKern& o) {
        const auto& [id, index, x, y] = o;  // id はキーの行き先
        all(index, x, y);
    }
    void add(const Kerning& o) {
        const auto& [text, letters] = o;
        all(text, letters);
    }
    void add(const LetterGroups& o) {
        const auto& [index, groups] = o;
        all(index, groups);
    }
    void add(const TextPieces& o) {
        const auto& [enabled, order, restart, letter_pivot, letter_borders, merge, text, letters] = o;
        all(enabled, order, restart, letter_pivot, letter_borders, merge, text, letters);
    }
    void add(const Bevel& o) {
        const auto& [profile, sides, width, depth, segments, quality, notch] = o;
        all(profile, sides, width, depth, segments, quality, notch);
    }
    void add(const Border& o) {
        const auto& [width, step_back, thickness, bevel, bevel_profile, material, steps, style] = o;
        all(width, step_back, thickness, bevel, bevel_profile, material, steps);
        if (source_) add(style);  // 描く値は、文字の効果と質感と steps になっている (compose_scene_texts。M2-80)
    }
    void add(const FaceMaterialIds& o) {
        const auto& [front, bevel, side, back] = o;
        all(front, bevel, side, back);
    }
    void add(const ModelSlot& o) {
        const auto& [id, material] = o;
        all(id, material);
    }
    void add(const ModelMeshSlot& o) {
        const auto& [mesh, slot] = o;
        all(mesh, slot);
    }
    void add(const ModelProps& o) {
        const auto& [file, fit, size, units, double_sided, depth, materials, slots, meshes] = o;
        all(file, fit, size, units, double_sided, depth, materials, slots, meshes);
    }
    void add(const ExtrudeProps& o) {
        const auto& [kind, size, sides, inner, corner, frame, path] = o;
        all(kind, size, sides, inner, corner, frame, path);
    }
    void add(const RevolveProps& o) {
        const auto& [path, angle, segments] = o;
        all(path, angle, segments);
    }
    void add(const SweepProps& o) {
        const auto& [section, rail, start, end, twist, scale, section_kind, radius, round_ends, depth, turns, coil_start, coil_end, coil_start_range,
                     coil_end_range] = o;
        all(section, rail, start, end, twist, scale, section_kind, radius, round_ends, depth, turns, coil_start, coil_end, coil_start_range,
            coil_end_range);
    }

    //-----------------------------------------------------------------
    //	文字の効果・文字アニメ
    //-----------------------------------------------------------------
    void add(const TextAnimLayer& o) {
        const auto& [delay, arc, arc_params, range, range_params, params, progress, delay_params, by_rank, only_ranks] = o;
        all(delay, arc, arc_params, range, range_params, params, progress, delay_params, by_rank, only_ranks);
    }
    void add(const TextAnimation& o) {
        // pieces は、文字列・フォントと TextPieces から決まる
        const auto& [enabled, active, params, progress, layers, pieces] = o;
        all(enabled, active, params, progress, layers, pieces != nullptr);
    }
    void add(const TextEffects& o) {
        const auto& [gradient, border_gradients, border_glow, glow, grooves, inlays, shine, patterns, anim] = o;
        all(gradient, border_gradients, border_glow, glow, grooves, inlays, shine, patterns, anim);
    }

    //-----------------------------------------------------------------
    //	ライト・カメラ・煙・浮遊物
    //-----------------------------------------------------------------
    void add(const LightProps& o) {
        const auto& [type, color, intensity, cone, feather, area_shape, width, height, falloff, radius, falloff_distance, casts_shadows,
                     shadow_darkness, shadow_diffusion, caustics, fog, aim, target, ies] = o;
        all(type, color, intensity, cone, feather, area_shape, width, height, falloff, radius, falloff_distance, casts_shadows, shadow_darkness,
            shadow_diffusion, caustics, fog, aim, target, ies);
    }
    void add(const ShadowFlags& o) {
        const auto& [cast, receive, only] = o;
        all(cast, receive, only);
    }
    void add(const DofProps& o) {
        const auto& [dof, focus_target, focus, focus_object, focus_offset, focus_range, pull_target, pull_focus, pull_object, pull, blur_mode,
                     aperture, focus_falloff, f_stop, blur_max, blur_near, aperture_shape, blades, blade_rotation, blade_round, bokeh_aspect,
                     bokeh_rim] = o;
        all(dof, focus_target, focus, focus_object, focus_offset, focus_range, pull_target, pull_focus, pull_object, pull, blur_mode, aperture,
            focus_falloff, f_stop, blur_max, blur_near, aperture_shape, blades, blade_rotation, blade_round, bokeh_aspect, bokeh_rim);
    }
    void add(const CameraProps& o) {
        static_assert(MadeOf<CameraProps, DofProps, Any, Any, Any, Any> && !MadeOf<CameraProps, DofProps, Any, Any, Any, Any, Any>,
                      "CameraProps のメンバーが変わったら、下の並びも直す");
        add(static_cast<const DofProps&>(o));
        all(o.target, o.aim, o.fov, o.roll);
    }
    void add(const Camera& o) {
        static_assert(MadeOf<Camera, DofProps, Any, Any, Any, Any, Any, Any, Any> &&
                          !MadeOf<Camera, DofProps, Any, Any, Any, Any, Any, Any, Any, Any>,
                      "Camera のメンバーが変わったら、下の並びも直す");
        add(static_cast<const DofProps&>(o));
        all(o.position, o.target, o.fov, o.roll, o.focus_depth);  // id・name は絵に出ない
    }
    void add(const VolumeProps& o) {
        const auto& [shape, size, color, density, edge, noise, noise_size, detail, puff, noise_speed, noise_change, light, anisotropy, ambient, shadow,
                     glow_color, glow, noise_moved, noise_turned] = o;  // 速さは、流れた量 (noise_moved・noise_turned) に入っている
        if (source_) all(noise_speed, noise_change);
        all(shape, size, color, density, edge, noise, noise_size, detail, puff, light, anisotropy, ambient, shadow, glow_color, glow, noise_moved,
            noise_turned);
    }
    void add(const MotesProps& o) {
        const auto& [shape, size, edge, count, seed, mote_size, size_random, color, opacity, soft, flow, flow_random, sway, sway_speed, twinkle,
                     twinkle_speed, light, anisotropy, ambient, glow_color, glow, flow_moved, sway_turned, twinkle_turned] = o;  // 速さは同じく
        if (source_) all(flow, sway_speed, twinkle_speed);
        all(shape, size, edge, count, seed, mote_size, size_random, color, opacity, soft, flow_random, sway, twinkle, light, anisotropy, ambient,
            glow_color, glow, flow_moved, sway_turned, twinkle_turned);
    }

    //-----------------------------------------------------------------
    //	オブジェクト。種類ごとの値は、その種類のときだけ入れる (千個あるシーンで、毎フレーム全部を混ぜると重い)
    //-----------------------------------------------------------------
    void add(const Object& o) {
        // name・locked は一覧の表示と操作だけ。time_in・time_out は、その時間に出すか (in_range) になっている
        const auto& [id, name, type, parent, visible, locked, transform, text_shape, kerning, pieces, bevel, borders, border_join, materials, effects, style, part,
                     part_own, shape,
                     light, model, extrude, revolve, sweep, camera, volume, motes, shadow, deforms, boolean, boolean_op, time_in, time_out, in_range,
                     solo_hidden] = o;
        all(id, type, parent, visible, transform, materials, shadow, deforms, boolean, boolean_op, in_range, solo_hidden);
        if (source_) all(time_in, time_out);
        const auto extruded = [&] {
            all(bevel, borders, border_join, part_own, part.has_value());
            if (part) add(*part);
        };
        switch (type) {
            case ObjectType::Empty: break;
            case ObjectType::Text:
                all(text_shape, kerning, effects);
                if (pieces.enabled) add(pieces);
                if (source_) add(style);  // 縁取りの style と同じ
                extruded();
                break;
            case ObjectType::Shape: add(shape); break;
            case ObjectType::Light: add(light); break;
            case ObjectType::Model:
                add(model);
                extruded();  // SVG
                break;
            case ObjectType::Extrude:
                add(extrude);
                extruded();
                break;
            case ObjectType::Revolve: add(revolve); break;
            case ObjectType::Sweep: add(sweep); break;
            case ObjectType::Camera: add(camera); break;
            case ObjectType::Volume: add(volume); break;
            case ObjectType::Motes: add(motes); break;
        }
    }

    //-----------------------------------------------------------------
    //	シーン全体
    //-----------------------------------------------------------------
    void add(const Settings& o) {
        const auto& [width, height, fps, duration] = o;  // 大きさは写り方に効く。fps・長さは絵に出ない
        all(width, height);
        if (source_) all(fps, duration);
    }
    void add(const EnvironmentBackground& o) {
        const auto& [show, blur, brightness, opacity] = o;
        all(show, blur, brightness, opacity);
    }
    void add(const EnvironmentAtmosphere& o) {
        const auto& [sky, sun_light, sun_intensity, sun_shadows] = o;
        all(sky, sun_light, sun_intensity, sun_shadows);
    }
    void add(const Environment& o) {
        const auto& [preset, file, resolution, intensity, rotation, adjust, background, atmosphere] = o;
        all(preset, file, resolution, intensity, rotation, adjust, background, atmosphere);
    }
    void add(const Fog& o) {
        const auto& [enabled, color, density, start, range, height_base, height_fade, noise, noise_size, noise_speed, noise_change, light, anisotropy,
                     ambient, glow, noise_moved, noise_turned] = o;  // 速さは、流れた量に入っている
        if (source_) all(noise_speed, noise_change);
        all(enabled, color, density, start, range, height_base, height_fade, noise, noise_size, light, anisotropy, ambient, glow, noise_moved,
            noise_turned);
    }
    void add(const Bloom& o) {
        const auto& [enabled, intensity, threshold, scatter] = o;
        all(enabled, intensity, threshold, scatter);
    }
    void add(const Glint& o) {
        const auto& [enabled, intensity, threshold, rays, angle, length, spacing] = o;
        all(enabled, intensity, threshold, rays, angle, length, spacing);
    }
    void add(const AmbientOcclusion& o) {
        const auto& [enabled, strength, radius] = o;
        all(enabled, strength, radius);
    }
    void add(const Effects& o) {
        const auto& [exposure, bloom, glint, ao] = o;
        all(exposure, bloom, glint, ao);
    }
    void add(const RenderQuality& o) {
        const auto& [msaa, ssaa, shadow_map, dof, dof_views, ray_passes, crystal, reflection, fog] = o;
        all(msaa, ssaa, shadow_map, dof, dof_views, ray_passes, crystal, reflection, fog);
    }
    void add(const Scene& o) {
        // render は、描くときの品質 (PictureInput::quality) だけを使う。animation・controls・text_animators は、その時間の値になっている
        const auto& [settings, materials, objects, active_camera, environment, fog, effects, render, animation, controls, text_animators, next_id] = o;
        all(settings, materials, objects, active_camera, environment, fog, effects);
        if (source_) all(render.preview, animation, controls, text_animators);  // render.final は出力だけ
    }

    //-----------------------------------------------------------------
    //	時間で変わる値の元 (source_key だけが使う)
    //-----------------------------------------------------------------
    void add(const ElasticShape& o) {
        const auto& [peak, decay, amplitude] = o;
        all(peak, decay, amplitude);
    }
    void add(const BounceShape& o) {
        const auto& [x, y] = o;
        all(x, y);
    }
    void add(const CurvePoint& o) {
        const auto& [x, y, in_x, in_y, out_x, out_y, split] = o;  // split はハンドルの動かし方
        all(x, y, in_x, in_y, out_x, out_y);
    }
    void add(const EaseCurve& o) {
        const auto& [ease, bezier, curve, reverse, elastic, bounce] = o;
        all(ease, bezier, curve, reverse, elastic, bounce);
    }
    void add(const Key& o) {
        add(static_cast<const EaseCurve&>(o));
        all(o.t, o.v);
    }
    void add(const Track& o) {
        const auto& [target, keys] = o;
        all(target, keys);
    }
    void add(const ControlBinding& o) {
        const auto& [target, index, scale, offset] = o;
        all(target, index, scale, offset);
    }
    void add(const Control& o) {
        const auto& [id, name, default_value, min, max, bindings] = o;  // id・name は一覧の表示
        all(default_value, min, max, bindings);
    }
    void add(const TextAnimator& o) {
        const auto& [id, object, name, enabled, kind, unit, order, by_letter, seed, direction, start, duration, overlap, curve, delay, bend, bend_direction,
                     arc_rotate, arc_align, wiggle_speed, wiggle_correlation, wiggle_scale, wave_length, scatter_opacity, range_start, range_end, range_offset,
                     range_shape, type_speed, type_fade, position, rotation, scale, opacity, pivot] = o;
        all(id, object, enabled, kind, unit, order, by_letter, seed, direction, start, duration, overlap, curve, delay, bend, bend_direction, arc_rotate, arc_align,
            wiggle_speed, wiggle_correlation, wiggle_scale, wave_length, scatter_opacity, range_start, range_end, range_offset, range_shape, type_speed,
            type_fade, position, rotation, scale, opacity, pivot);  // id はキーの行き先
    }

    // ダイアログの文字。timed: 文字アニメとシャインの進み具合は、エディタの時間から決め直す (今入っている値は使わない)
    void add(const BorderLook& o) {
        const auto& [width, step_back, thickness, bevel, bevel_profile, material, same_as_text, color, glow, gradient, gradient_color, gradient_angle, splits,
                     split_width, split_depth, split_material, split_color, split_height] = o;
        all(width, step_back, thickness, bevel, bevel_profile, material, same_as_text, color, glow, gradient, gradient_color, gradient_angle, splits, split_width,
            split_depth, split_material, split_color, split_height);
    }
    void add(const TextGradientLook& o) {
        const auto& [enabled, count, stops, angle, range, target, blend] = o;
        all(enabled, count, stops, angle, range, target, blend);
    }
    void add(const PatternLook& o) {
        const auto& [type, target, strength, scale, angle, color] = o;
        all(type, target, strength, scale, angle, color);
    }
    void add_look(const TextLook& look, bool timed) {
        const auto& [shape, bevel, face_material, side_material, roughness_scale, color, gradient, glow, shine, pattern_count, patterns, anim,
                     border_count, border_join, borders, transform] = look;
        all(shape, bevel, face_material, side_material, roughness_scale, color, gradient, glow, pattern_count, patterns, border_count, border_join,
            borders, transform);
        add_shine(shine, timed);
        add_anim(anim, timed);
    }
    void add_shine(const ShineLook& o, bool timed) {
        const auto& [strength, position, duration, delay, interval, angle, width, softness, tint, target] = o;
        all(strength, duration, delay, interval, angle, width, softness, tint, target);
        if (!timed || !(duration > 0.0f)) add(position);  // resolve_shine_time と同じ条件
    }
    void add_anim(const TextAnimLook& o, bool timed) {
        const auto& [enabled, duration, timing, unit, order, overlap, easing, seed, moved, custom_curve, active, direction, progress] = o;
        all(enabled, duration, timing, unit, order, overlap, easing, seed, moved, custom_curve);
        if (!timed) all(active, direction, progress);
    }
    // シーンの文字の見た目の元の値 (M2-80)。source_ のときだけ
    void add(const std::optional<text3d::MaterialPreset>& v) { all(v.has_value(), v.value_or(text3d::MaterialPreset{})); }
    void add(const BorderStyle& o) {
        const auto& [material, color, glow, gradient, gradient_color, gradient_angle, splits, split_width, split_depth, split_material, split_color,
                     split_height] = o;
        all(material, color, glow, gradient, gradient_color, gradient_angle, splits, split_width, split_depth, split_material, split_color, split_height);
    }
    void add(const TextStyle& o) {
        const auto& [face_material, side_material, roughness_scale, color, gradient, glow, shine, pattern_count, patterns, anim] = o;
        all(face_material, side_material, roughness_scale, color, gradient, glow, pattern_count, patterns);
        add_shine(shine, false);  // 流れる時間は、キーで 0 になることがある
        add_anim(anim, true);
    }
    void add(const PixelRect& o) {
        const auto& [x, y, width, height] = o;
        all(x, y, width, height);
    }
    void add(const OutsideFile& o) {
        const auto& [path, found, write_time, size] = o;
        all(path, found, write_time, size);
    }
    void add(const PictureInput& o) {
        const auto& [scene, camera, width, height, frame, framed, uv_checker, moving, with_depth, quality, outside] = o;
        all(scene != nullptr, camera != nullptr);
        if (scene) add(*scene);
        if (camera) add(*camera);
        all(width, height, frame, framed, uv_checker, moving, with_depth, quality, outside);
    }

    // 形だけに効く値 (final_shape_key と model_shape_key に入るもの)
    void add_shape_of(const Object& o) {
        all(o.id, o.type);
        const auto extruded = [&] {
            add(o.bevel);
            word(o.borders.size());
            for (const Border& b : o.borders) all(b.width, b.step_back, b.thickness, b.bevel, b.bevel_profile, b.steps);
            add(o.border_join);
        };
        switch (o.type) {
            case ObjectType::Text:
                all(o.text, o.kerning, text_anim_per_glyph(o.effects.anim), o.effects.anim.pieces != nullptr);
                if (o.effects.anim.pieces) add(o.pieces);
                extruded();
                break;
            case ObjectType::Shape: add(o.shape); break;
            case ObjectType::Model:
                add(o.model);  // 質感の割り当ての数と、メッシュごとのスロットも形に入る
                extruded();
                break;
            case ObjectType::Extrude:
                add(o.extrude);
                extruded();
                break;
            case ObjectType::Revolve: add(o.revolve); break;
            case ObjectType::Sweep: add(o.sweep); break;
            case ObjectType::Empty:
            case ObjectType::Light:
            case ObjectType::Camera:
            case ObjectType::Volume:
            case ObjectType::Motes: break;
        }
        add(o.deforms);  // 変形の細かさに合わせて切った形になる
    }

private:
    bool source_;
};

}  // namespace

PictureKey picture_key(const PictureInput& input) {
    SceneKey k;
    k.add(input);
    return k.result();
}

PictureKey source_key(const PictureSource& s) {
    SceneKey k(true);
    k.all(s.scene != nullptr, s.look != nullptr, s.text_time.has_value(), s.camera != nullptr, s.host_camera, s.solo != nullptr);
    if (s.scene) k.add(*s.scene);
    if (s.look) {
        k.add_look(*s.look, s.text_time.has_value());
        k.add(s.text_pivot);
        if (s.text_time) {
            const PictureSource::TextTime& t = *s.text_time;
            k.all(t.mode, t.offset, t.speed, t.total);
            // 繰り返しのときは、本体のカーソルに近い周の時間になる
            const bool moves = s.look->anim.enabled || s.look->shine.duration > 0.0f;
            if (t.mode == TimeMode::Loop && moves) k.add(t.now);
        }
    }
    k.word(s.controls.size());
    for (const float v : s.controls) k.add(v);
    if (s.camera) k.add(*s.camera);
    if (s.solo) k.all(s.solo->lights, s.solo->ids);  // known は、足した物を見分けるだけ
    k.all(s.fps, s.width, s.height, s.frame, s.framed, s.uv_checker, s.with_depth, s.outside);
    return k.result();
}

PictureKey shape_key(const Scene& scene, const PictureKey& outside) {
    SceneKey k;
    k.add(outside);
    // 高さの画像で彫る形 (relief.hpp): 彫る質感と、その割り当て
    bool relief = false;
    for (std::size_t i = 0; i < scene.materials.size(); ++i) {
        if (!has_relief(scene.materials[i])) continue;
        relief = true;
        k.word(i);
        k.add(scene.materials[i]);
    }
    const bool combined = std::any_of(scene.objects.begin(), scene.objects.end(), [](const Object& o) {
        return is_boolean_group(o) || std::any_of(o.deforms.begin(), o.deforms.end(), [](const Deformer& d) { return d.type == DeformType::Boolean; });
    });
    std::optional<SceneIds> ids;
    if (combined) ids.emplace(scene);
    for (const Object& o : scene.objects) {
        const Object* root = ids ? stack_root(scene, o, &*ids).object : nullptr;
        if (root == &o) {
            // くり抜き・合体の一番外。全体を動かしても形は変わらない
            Object still = o;
            still.transform = {};
            k.word(is_visible(scene, o, &*ids) ? 1 : 0);
            k.add(still);
        } else if (root) {
            k.add(o);  // 組み合わせる場所も効く
        } else if (has_shape(o)) {
            k.add_shape_of(o);
            if (relief) k.add(o.materials);
        }
    }
    return k.result();
}

PictureKey outside_key(std::span<const OutsideFile> files, std::string_view project_file, std::uint64_t fonts) {
    SceneKey k;
    k.text(project_file);
    k.word(fonts);
    k.word(files.size());
    for (const OutsideFile& f : files) k.add(f);
    return k.result();
}

}  // namespace scene3d
