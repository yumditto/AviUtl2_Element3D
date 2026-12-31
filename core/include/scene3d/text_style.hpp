#pragma once
// 3Dシーン core: 文字の見た目の値 (M2-80。docs/m3-text.md の「PR 2」)
//
// ダイアログの文字 (TextLook) と、シーンの文字 (Object) が、同じ形で持つ値。描く値 (TextEffects・Material) には、どちらも
// text_look.hpp の同じ関数で直す。ここに持つのは「項目の値」で、並べ直しや範囲の収めは、直すときにする。
// 値を足すときは、text_style_fields.hpp の表 (保存・キー) と、picture_key.cpp (先読みの鍵) にも足す。
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "text3d/gradient.hpp"
#include "text3d/math.hpp"
#include "text3d/pbr.hpp"
#include "text3d/shine.hpp"
#include "text3d/surface_pattern.hpp"
#include "text3d/text_animator.hpp"
#include "text3d/text_glow.hpp"

namespace scene3d {

// 文字の多色グラデーション。enabled が false か count が 0 ならなし
struct TextGradientLook {
    bool enabled = false;
    int count = 3;  // 色の数 (1〜kMaxGradientStops)
    // 色 (リニア) と位置 (0〜1)。並びは自由 (make_text_effects で位置の順に並べる)
    std::array<text3d::GradientStop, text3d::kMaxGradientStops> stops{
        text3d::GradientStop{{1.0f, 0.63f, 0.05f}, 0.0f}, text3d::GradientStop{{0.87f, 0.08f, 0.01f}, 0.5f},
        text3d::GradientStop{{0.28f, 0.03f, 0.75f}, 1.0f}};
    float angle = 0.0f;
    text3d::GradientRange range = text3d::GradientRange::Whole;
    text3d::GradientTarget target = text3d::GradientTarget::TextFrontBevel;
    text3d::GradientBlend blend = text3d::GradientBlend::Replace;
};

// シャイン (文字の上を流れる光の帯。text3d の ShineParams)。strength 0 ならなし
struct ShineLook {
    float strength = 0.0f;  // 明るさ (ダイアログの % / 100)
    float position = 0.5f;  // 位置 (0〜1 で文字の上を通る)。duration が 0 のときに使う
    float duration = 0.0f;  // 流れる時間 (秒)。0 なら position で指定 (トラックバーかキーで動かす)
    float delay = 0.0f;     // 開始 (秒)
    float interval = 0.0f;  // 間隔 (秒)。0 なら 1 回だけ
    float angle = 30.0f;
    float width = 60.0f;
    float softness = 0.6f;  // ぼかし 0〜1
    text3d::Vec3 color{1.0f, 1.0f, 1.0f};  // リニア
    text3d::ShineTarget target = text3d::ShineTarget::TextFrontBevel;
};

// 傷や模様 (text3d の SurfacePattern)。type None ならなし
struct PatternLook {
    text3d::PatternType type = text3d::PatternType::None;
    text3d::PatternTarget target = text3d::PatternTarget::TextFront;
    float strength = 0.5f;  // 0〜1
    float scale = 8.0f;     // 大きさ (px)
    float angle = 0.0f;
    text3d::Vec3 color{0.015f, 0.015f, 0.015f};  // 柄の色 (リニア)
};

// 文字アニメ (3Dtext の「文字アニメ」と同じ項目)。enabled でなければ動かさない
struct TextAnimLook {
    bool enabled = false;
    // 時間 (秒): 正なら登場 (始まり + timing から)、負なら退場 (終わり - timing で動き終わる)、0 なら動かさない。
    // 始まりと終わりは、ダイアログの文字なら本体のオブジェクト、シーンの文字なら出す範囲
    float duration = 1.0f;
    float timing = 0.0f;  // タイミング (秒)
    text3d::AnimUnit unit = text3d::AnimUnit::CharactersExcludingSpaces;
    text3d::AnimOrder order = text3d::AnimOrder::Forward;
    float overlap = 0.6f;  // 重なり 0〜1
    text3d::Easing easing = text3d::Easing::EaseOut;
    std::uint32_t seed = 1;
    // 重み 1 (動き始め) のときの変形。既定は 3Dtext と同じ (奥から Y 軸に 90 度回りながら大きくなって出る)
    text3d::AnimTransform transform{{0.0f, 0.0f, -300.0f}, {0.0f, 90.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 1.0f, {0.0f, 0.0f, 0.0f}};
    std::vector<float> custom_curve;  // easing が Custom のとき (時間制御のトラックバーの移動の形)
    // resolve_text_anim が入れる: その時間に動かすか・向き・進み具合。保存しない
    bool active = false;
    text3d::AnimDirection direction = text3d::AnimDirection::In;
    float progress = 1.0f;
};

// 縁取り 1 本の、形 (太さなど。scene.hpp の Border) 以外の見た目。値の意味は text_look.hpp の BorderLook と同じ
struct BorderStyle {
    // 質感のプリセット。無ければ文字の前面と同じ (このときは色と発光を掛けない)。一覧の質感を割り当てた縁取りは、そちらを使う
    std::optional<text3d::MaterialPreset> material;
    text3d::Vec3 color{1.0f, 1.0f, 1.0f};  // 質感に掛ける色 (リニア)
    float glow = 0.0f;
    bool gradient = false;
    text3d::Vec3 gradient_color{1.0f, 1.0f, 1.0f};  // リニア
    float gradient_angle = 0.0f;
    int splits = 0;
    float split_width = 4.0f;
    float split_depth = 50.0f;
    std::optional<text3d::MaterialPreset> split_material;  // 溝の底の質感。無ければ 1 つ内側の側面と同じ
    text3d::Vec3 split_color{1.0f, 1.0f, 1.0f};
    float split_height = 0.0f;
};

// シーンの文字の、形 (TextShape・Bevel・Border) 以外の見た目。値の意味は text_look.hpp の TextLook と同じ
struct TextStyle {
    // 質感のプリセット (前面とベベル・側面と背面)。初めは「なし」の白 (scene.hpp の kUnassignedLook)。
    // 一覧の質感を割り当てた面は、そちらを使う (FaceMaterialIds)
    text3d::MaterialPreset face_material = text3d::MaterialPreset::WhitePlastic;
    text3d::MaterialPreset side_material = text3d::MaterialPreset::WhitePlastic;
    float roughness_scale = 1.0f;
    text3d::Vec3 color{1.0f, 1.0f, 1.0f};  // リニア。「色のメタル」のときだけ掛ける
    TextGradientLook gradient;
    text3d::TextGlowParams glow;
    ShineLook shine;
    int pattern_count = 0;
    std::array<PatternLook, text3d::kMaxSurfacePatterns> patterns{};
    TextAnimLook anim;
};

}  // namespace scene3d
