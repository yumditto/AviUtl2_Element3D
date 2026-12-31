#pragma once
// 3Dシーン core: メディアオブジェクトのダイアログで決める「文字」
//
// 文字 (テキスト・形・質感・縁取り・配置) は本体のダイアログで編集する (トラックバーのスクリプトや
// 本体の操作感をそのまま使うため。12/09 ゆむさんの方針)。シーンファイルはカメラ・環境・ライト・効果など
// 文字以外を持ち、描くときに「シーン + ダイアログの文字」を 1 つのシーンにまとめる。
// ここはダイアログの値 (windows.h なしの素の値) からシーンの Object と Material を作る部分。
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/text_effects.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

// ダイアログの文字の id (シーンの中で使う)。質感は kTextMaterialPrefix + "front" などになる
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

// シャイン (文字の上を流れる光の帯。text3d の ShineParams)。strength 0 ならなし
struct ShineLook {
    float strength = 0.0f;  // 明るさ (ダイアログの % / 100)
    float position = 0.5f;  // 位置 (0〜1 で文字の上を通る)。duration が 0 のときに使う
    float duration = 0.0f;  // 流れる時間 (秒)。0 なら position で指定 (トラックバーで動かす)
    float delay = 0.0f;     // 開始 (秒)
    float interval = 0.0f;  // 間隔 (秒)。0 なら 1 回だけ
    float angle = 30.0f;
    float width = 60.0f;
    float softness = 0.6f;  // ぼかし 0〜1
    Vec3 color{1.0f, 1.0f, 1.0f};  // リニア
    text3d::ShineTarget target = text3d::ShineTarget::TextFrontBevel;
};

// 傷や模様 (text3d の SurfacePattern)。type None ならなし
struct PatternLook {
    text3d::PatternType type = text3d::PatternType::None;
    text3d::PatternTarget target = text3d::PatternTarget::TextFront;
    float strength = 0.5f;  // 0〜1
    float scale = 8.0f;     // 大きさ (px)
    float angle = 0.0f;
    Vec3 color{0.015f, 0.015f, 0.015f};  // 柄の色 (リニア)
};

// 文字アニメ (3Dtext の「文字アニメ」と同じ項目)。enabled でなければ動かさない
struct TextAnimLook {
    bool enabled = false;
    // 時間 (秒): 正なら登場 (オブジェクトの始まり + timing から)、負なら退場 (終わり - timing で動き終わる)、0 なら動かさない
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
    // resolve_text_anim が入れる: その時間に動かすか・向き・進み具合
    bool active = false;
    text3d::AnimDirection direction = text3d::AnimDirection::In;
    float progress = 1.0f;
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
    ShineLook shine;
    int pattern_count = 0;  // 使う模様の数 (0〜kMaxSurfacePatterns)。縁取りと同じく数で増やす
    std::array<PatternLook, text3d::kMaxSurfacePatterns> patterns{};
    TextAnimLook anim;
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
// 文字 1 つの効果 → 描画に渡す効果 1 組 (M2-79)。位置で決まる値 (帯の中心・グラデーションの範囲・側面の奥行き) は、その文字の形から
text3d::TextEffectParams text_effect_params(const TextEffects& effects, const text3d::TextMesh& mesh);
// 「流れる時間」が 0 でなければ、シャインの位置をオブジェクトの時間 (秒) で決めて position に入れる
void resolve_shine_time(TextLook& look, double object_time);
// 文字アニメの時間を決める: オブジェクトの時間・長さ (秒) から、動かすか・向き・進み具合を anim に入れる
void resolve_text_anim(TextLook& look, double object_time, double total_time);
// 質感の効果を比べるための文字列 (同じ値なら同じ文字列)
std::string text_effects_key(const TextEffects& e);
// 文字アニメだけの文字列 (使わないなら空)。動かした頂点の作り置きを比べるのに使う
std::string text_anim_key(const TextAnimation& a);
std::vector<Material> make_text_materials(const TextLook& look);
// ダイアログの文字の見た目を比べるための文字列 (形・配置・質感・効果。同じ値なら同じ文字列)。
// 本体が描いたときに「エディタへ知らせる見た目が変わったか」を決めるのに使う
std::string text_look_key(const TextLook& look);

// シーンの文字アニメ (エディタで作る、text_animators) を time (シーン時間) で決め、shown の文字のオブジェクトの
// effects.anim.layers に入れる。base はキーのあるシーン (evaluate する前)、shown は evaluate と compose_text_scene の後。
// ディレイは base のキーを単位ごとに遅れた時刻で読む
void apply_text_animators(const Scene& base, double time, Scene& shown);

// ゆらぎ: units 個の単位の、時刻 time (シーン時間、秒) での変形 (揺れ幅は a.position・a.rotation・a.wiggle_scale)
std::vector<text3d::AnimTransform> wiggle_transforms(const TextAnimator& a, std::size_t units, double time);
// 波: 順番 r の単位は sin(2π (揺れ / 秒 × time - r / 波長)) × 揺れ幅 (位置・回転・拡大率)
std::vector<text3d::AnimTransform> wave_transforms(const TextAnimator& a, std::size_t units, double time);
// ばらつき: 単位 r ごとに乱数で決まった -1〜1 × 幅のずれ (時間で変わらない)。不透明度は 100% から下げる向きだけ
std::vector<text3d::AnimTransform> scatter_transforms(const TextAnimator& a, std::size_t units);
// タイプライター: 順番 r の単位は start + r / type_speed 秒に出る (type_fade 秒かけて不透明に)。退場なら同じ時刻に消える
std::vector<text3d::AnimTransform> typewriter_transforms(const TextAnimator& a, std::size_t units, double time);

// 文字アニメ (ダイアログのもの → エディタのものを上から順に) を重ねてかけた、描く並び
text3d::AnimatedTextMesh animate_text(const text3d::TextMesh& mesh, std::u32string_view text, const TextAnimation& anim);

// ---- 一覧の質感の割り当て (M1-10。docs/m1-material-design.md 4.20) ----
// 項目 _text の materials と borders[i].material に、エディタで割り当てた一覧の質感を持つ (borders のほかの値は使わない)。
// 割り当てた枠はダイアログの質感より優先する。割り当てていない枠: 前面・縁取り = ダイアログの質感、
// ベベル・側面 = 前面と同じ、背面 = 側面と同じ (押し出しと同じ決まり。ダイアログの質感は全部の面で 1 つなので見た目も同じ)

// 項目 slot の borders を、ダイアログの縁取りの数 count まで増やす (枠に割り当てられるように)。減らしはしない
// (ダイアログの数をいったん減らしても割り当てが残る)
void reserve_text_borders(Object& slot, int count);
// ダイアログの質感 (枠 slot = MaterialSlot の番号) と同じ値の質感 (id は空)。「ダイアログの質感から作る」。無い枠なら空
std::optional<Material> text_look_material(const TextLook& look, int slot);

// シーン (文字以外) にダイアログの文字を入れたシーン。項目 _text の名前・親・表示・ロック・ピボットはシーンのもの。
// シーンの中の文字のオブジェクトは使わない
// (空のオブジェクトは親として残す)。stage は値で受け取る (evaluate の結果などをそのまま渡せば写さない。S4-8)
Scene compose_text_scene(Scene stage, const TextLook& look);

}  // namespace scene3d
