#pragma once
// 3Dシーン core: キーフレームの計算 (設計たたき台「アニメの持たせ方」)
//
// 「シーン・時間・コントロールの値 → その瞬間のシーン」を返す純粋な関数 evaluate() が中心。
// 本体の時間からシーン時間への変換 (scene_time) もここに置く。
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d {

//---------------------------------------------------------------------
//	プロパティ
//---------------------------------------------------------------------
// アニメ・コントロールで動かせるプロパティ。target = "<id>.<名前>"
//   オブジェクト: position / rotation / scale (3)、text.size / text.depth / text.letter_spacing /
//                 text.line_spacing / bevel.width / bevel.depth / borders.<番号>.width (1、形が変わる)
//   シーンの文字 (ダイアログの文字 _text 以外。M2-80): text.string (1、文字列の番号。「止める」だけ)、
//                 borders.<番号>.step_back / thickness / bevel / split_width / split_depth / split_height (1、形が変わる)・
//                 glow / gradient_angle (1)・color / gradient_color / split_color (3)、
//                 look.<名前> (text_style_fields.hpp の表の、数値 (1) と色・位置など (3))
//   カメラ: position / target (3)、fov / focus / aperture (1)
//   ライト: color / position / direction (3)、intensity / cone (1)
//   質感: base_color / emission (3)、metallic / roughness (1)
//   環境: "environment.intensity" / "environment.rotation" / "environment.background.blur" / ".brightness" / ".opacity" (1)
//         "environment.tilt_x" / "environment.tilt_z" / "environment.reflection" / "environment.diffuse" /
//         "environment.saturation" / "environment.contrast" (1)、"environment.color" (3)
//         "environment.atmosphere.sun_elevation / sun_size / sun_intensity / air / dust / ozone" (1)、
//         "environment.atmosphere.ground" (3)
//   霧: "fog.density / start / range / height_base / height_fade / noise / noise_size / noise_change / light / anisotropy /
//        ambient / glow" (1)、"fog.color" / "fog.noise_speed" (3)
//   煙・雲: "volume.size / color / noise_speed / glow_color" (3)、"volume.density / edge / noise / noise_size / puff / noise_change /
//        light / anisotropy / ambient / shadow / glow" (1)
//   浮遊物: "motes.size / color / flow / glow_color" (3)、"motes.edge / count / mote_size / size_random / opacity / soft /
//        flow_random / sway / sway_speed / twinkle / twinkle_speed / light / anisotropy / ambient / glow" (1)
//   効果: "effects.exposure"、"effects.bloom.intensity / threshold / scatter"、
//         "effects.glint.intensity / threshold / angle / length / spacing" (1)
inline constexpr int kMaxPropertyDims = 3;

struct PropertyInfo {
    int dims = 0;
    // 形を作り直す値 (文字の大きさ・奥行き・ベベル・縁の太さ)。アニメさせると毎フレーム形を作り直すので、
    // エディタでは「重い」印を付けて知らせる
    bool affects_shape = false;
    // 間の値が無い (文字列の番号)。キーの動き方は、どれも「止める」として読む
    bool hold_only = false;
};

// 書き込み先。成分ごとのポインタ (Vec3 の x, y, z は別のメンバなので、1 つのポインタからは辿らない)
struct PropertyRef {
    std::array<float*, kMaxPropertyDims> components{};
    PropertyInfo info;
    explicit operator bool() const { return info.dims > 0; }
};

// 無いプロパティなら dims == 0
PropertyRef find_property(Scene& scene, std::string_view target);
// ids (scene と同じ並びの表) で探す版。null なら上と同じ
PropertyRef find_property(Scene& scene, std::string_view target, const SceneIds* ids);
PropertyInfo property_info(const Scene& scene, std::string_view target);
// シーンにある動かせるプロパティの target をすべて (環境・効果・カメラ・ライト・質感・オブジェクトの順)
std::vector<std::string> list_properties(const Scene& scene);

//---------------------------------------------------------------------
//	イージングとキーフレーム
//---------------------------------------------------------------------
// t (0〜1) の進み具合をイージングで変える。Hold は 1 未満なら 0
float apply_ease(Ease ease, float t, const std::array<float, 4>& bezier);

// CSS の cubic-bezier(x1, y1, x2, y2) の値。x1, x2 は 0〜1 に収める
float cubic_bezier(float x1, float y1, float x2, float y2, float t);

// 中継点のあるベジェ曲線 (ends = Key::bezier、mids = Key::curve) の t (0〜1) での進み具合。
// 区間ごとの 3 次ベジェで、ハンドルの横位置はその区間に収めて計算する (時間が戻らないように)
float bezier_curve(const std::array<float, 4>& ends, std::span<const CurvePoint> mids, float t);
// Elastic・Bounce の進み具合 (0 → 0、1 → 1)
float elastic_ease(const ElasticShape& shape, float t);
float bounce_ease(const BounceShape& shape, float t);
// 動き方の進み具合 (ease と bezier・curve・elastic・bounce・reverse から)
float apply_ease_curve(const EaseCurve& curve, float t);
// キーから次のキーまでの進み具合
inline float apply_key_ease(const Key& key, float t) { return apply_ease_curve(key, t); }

// トラックの time での値を out に入れる (out はキーの値の次元数にそろえる)。
// 最初のキーより前は最初の値、最後のキーより後は最後の値。キーが無ければ false。hold_only なら全部のキーを「止める」として読む
bool sample_track(const Track& track, double time, std::vector<float>& out, bool hold_only = false);
// トラックの値を 0 秒から time まで足した値 (速さ → 進んだ量)。キーが無ければ false
bool integrate_track(const Track& track, double time, std::vector<double>& out);

//---------------------------------------------------------------------
//	その瞬間のシーン
//---------------------------------------------------------------------
struct EvaluateReport {
    int unknown_targets = 0;   // 無いプロパティを指していたトラック・結び付けの数 (飛ばす)
    bool shape_animated = false;  // 形が変わるプロパティを動かした (値が元と違う)
};

// base のアニメーションを time (シーン時間、秒) で計算し、コントロールの値を当てはめたシーンを返す。
// controls[i] は base.controls[i] の値 (足りなければ既定値)。値は min〜max に収める。
// コントロールはキーフレームの後に当てはめる (同じプロパティならコントロールが勝つ)
Scene evaluate(const Scene& base, double time, std::span<const float> controls = {}, EvaluateReport* report = nullptr);
// 描くための evaluate (S4-8): 値は evaluate と同じだが、結果に animation (キー) を写さない (copy_without_animation)。
// 本体の 1 フレームの描画で使う。キーの多いシーンで、毎フレーム全部のキーを写すのを避ける
Scene evaluate_frame(const Scene& base, double time, std::span<const float> controls = {}, EvaluateReport* report = nullptr);

//---------------------------------------------------------------------
//	本体の時間 → シーン時間
//---------------------------------------------------------------------
enum class TimeMode {
    Elapsed,  // 経過時間: 開始のずらし + オブジェクトの時間 × 速さ
    Direct,   // 直接指定: 本体のトラック「シーン時間」の値をそのまま使う
    Loop,     // 繰り返し: 経過時間をシーンの長さで繰り返す
};

// object_time: オブジェクトの先頭からの秒。offset: シーンの何秒目から始めるか。speed_percent: 100 で等速。
// duration <= 0 なら Loop は Elapsed と同じ
double scene_time(TimeMode mode, double object_time, double offset, double speed_percent, double direct_time,
                  double duration);

}  // namespace scene3d
