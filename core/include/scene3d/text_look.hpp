#pragma once
// 3Dシーン core: メディアオブジェクトのダイアログで決める「文字」
//
// 文字 (テキスト・形・質感・縁取り・配置) は本体のダイアログで編集する (トラックバーのスクリプトや
// 本体の操作感をそのまま使うため。12/09 ゆむさんの方針)。シーンファイルはカメラ・環境・ライト・効果など
// 文字以外を持ち、描くときに「シーン + ダイアログの文字」を 1 つのシーンにまとめる。
// ここはダイアログの値 (windows.h なしの素の値) からシーンの Object と Material を作る部分。
#include <array>
#include <string>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

// ダイアログの文字の id (シーンの中で使う)。質感は kTextMaterialPrefix + "front" などになる
inline constexpr char kTextObjectId[] = "_text";
inline constexpr char kTextMaterialPrefix[] = "_text_";

struct BorderLook {
    float width = 6.0f;
    float step_back = 2.0f;
    float thickness = 0.0f;  // 0 = 文字と同じ
    float bevel = 2.0f;      // 0 = なし
    text3d::BevelProfile bevel_profile = text3d::BevelProfile::Round;
    text3d::MaterialPreset material = text3d::MaterialPreset::BlackPlastic;
    Vec3 color{1.0f, 1.0f, 1.0f};  // 質感に掛ける色 (リニア)
    float glow = 0.0f;             // 発光: 色 × この倍率で光る (ダイアログの % / 100)
    // グラデーション (縁取り 1〜4 だけ): color から gradient_color へ。オンなら質感の色を置き換え、発光もこの色になる
    bool gradient = false;
    Vec3 gradient_color{1.0f, 1.0f, 1.0f};  // リニア
    float gradient_angle = 0.0f;            // 0 = 上 → 下、90 = 左 → 右
};

// 文字の多色グラデーション (ダイアログ)。count が 0 ならなし
struct TextGradientLook {
    int count = 0;  // 色の数 (0 = なし、2〜4)
    std::array<Vec3, 4> colors{Vec3{1.0f, 0.85f, 0.3f}, Vec3{0.9f, 0.2f, 0.1f}, Vec3{0.3f, 0.1f, 0.8f},
                               Vec3{0.1f, 0.6f, 0.9f}};  // リニア
    float angle = 0.0f;
    text3d::GradientRange range = text3d::GradientRange::Whole;
    text3d::GradientTarget target = text3d::GradientTarget::TextFrontBevel;
    text3d::GradientBlend blend = text3d::GradientBlend::Replace;
};

struct TextLook {
    TextShape text;
    Bevel bevel;
    text3d::MaterialPreset face_material = text3d::MaterialPreset::Gold;  // 前面とベベル
    text3d::MaterialPreset side_material = text3d::MaterialPreset::Gold;  // 側面と背面
    float roughness_scale = 1.0f;  // プリセットの粗さに掛ける倍率
    Vec3 color{1.0f, 1.0f, 1.0f};  // 質感の色 (リニア)。「色のメタル」のときだけ掛ける
    TextGradientLook gradient;
    text3d::TextGlowParams glow;   // 文字本体の発光
    // 縁取りの厚みの分割 (縁取りの側面に等間隔の溝を入れる。text3d の側面の溝)
    int border_splits = 0;          // 0 ならなし
    float border_split_width = 4.0f;
    float border_split_depth = 2.0f;
    int border_count = 0;          // 使う縁取りの数 (0〜kMaxBorderLayers)
    text3d::BorderJoin border_join = text3d::BorderJoin::Round;
    std::array<BorderLook, text3d::kMaxBorderLayers> borders{};
    Transform transform;
};

// 質感のプリセット → 質感 (粗さに倍率を掛け、色を掛け、発光を足す)
Material make_preset_material(std::string id, text3d::MaterialPreset preset, float roughness_scale,
                              Vec3 tint = {1.0f, 1.0f, 1.0f}, Vec3 emission = {0.0f, 0.0f, 0.0f});

// ダイアログの文字 → シーンのオブジェクトと、それが使う質感
Object make_text_object(const TextLook& look);
// ダイアログの文字 → 質感の効果 (グラデーション・発光・縁取りの厚みの分割)
TextEffects make_text_effects(const TextLook& look);
// 質感の効果を比べるための文字列 (同じ値なら同じ文字列)
std::string text_effects_key(const TextEffects& e);
std::vector<Material> make_text_materials(const TextLook& look);

// シーン (文字以外) にダイアログの文字を入れたシーン。シーンの中の文字のオブジェクトは使わない
// (空のオブジェクトは親として残す)
Scene compose_text_scene(const Scene& stage, const TextLook& look);

}  // namespace scene3d
