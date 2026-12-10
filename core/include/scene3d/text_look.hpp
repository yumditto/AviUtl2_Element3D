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
    // 厚みの分割 (縁取り 1〜4 だけ): 側面に等間隔の溝。深さ 100% は底まで切り、底に別の質感を見せる
    int splits = 0;                 // 分割数 (0 ならなし)
    float split_width = 4.0f;       // 溝の幅 (px)
    float split_depth = 50.0f;      // 深さ (%)。100 で底まで切る
    int split_material = -1;        // 底の質感 (MaterialPreset)。負 = 1 つ内側 (縁取り 1 なら文字) の側面と同じ
    Vec3 split_color{1.0f, 1.0f, 1.0f};  // 底の質感に掛ける色 (リニア)
    float split_height = 0.0f;      // 底まで切ったとき、底の面を側面から外へ出す量 (px)。負なら内へ下げる (本物の段差)
};

// 文字の多色グラデーション (ダイアログ)。enabled が false か count が 0 ならなし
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

// 厚みの分割の底の高さの上限 (px)
inline constexpr float kMaxSplitHeight = 200.0f;

struct TextLook {
    TextShape text;
    Bevel bevel;
    text3d::MaterialPreset face_material = text3d::MaterialPreset::Gold;  // 前面とベベル
    text3d::MaterialPreset side_material = text3d::MaterialPreset::Gold;  // 側面と背面
    float roughness_scale = 1.0f;  // プリセットの粗さに掛ける倍率
    Vec3 color{1.0f, 1.0f, 1.0f};  // 質感の色 (リニア)。「色のメタル」のときだけ掛ける
    TextGradientLook gradient;
    text3d::TextGlowParams glow;   // 文字本体の発光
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
