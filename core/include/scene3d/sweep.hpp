#pragma once
// 3Dシーン core: スイープ (S6-4)
//
// 断面のパス (profile.hpp の ProfilePath) を、レールのパス (正面の平面 = XY に描いた線) に沿わせて動かした形を作る
// (管・リボン・縁の付いた線・枠など)。座標は文字と同じ x 右・y 下・z 奥 (px)。レールは z = 0 の平面の上、描いた px のまま。
//
// 断面の置き方: 断面の原点がレールの上の点。断面の x = レールの進む向きの右 (y 下の画面で、進む向きを時計回りに 90 度)、
// 断面の y (下) = 奥 (+z)。断面を上 (-y) へ描くと手前へ出る。
//   閉じた輪郭: 中の詰まった管 (重なった輪郭は穴 = 偶奇)。レールの端 (開いた線・範囲で切った所) にはふた (切り口)
//   開いた輪郭: 厚みの無い帯。表と裏の 2 枚。表 = 原点から外を向く側 (外とも言えないときは上 = 手前を向く側)
// レールは開いた線でも閉じた輪郭 (輪) でもよい。複数の線はそれぞれに沿わせる。
// レールの折れる所 (30 度より大きく曲がる点) は角 (断面を曲がる角の二等分の面に置き、法線を分ける)。
// 範囲 (start〜end、レールの長さの %)・ねじり・終わりの大きさは線ごとの長さに対して (伸ばしても形は変わらない)。
//
// 面: 表 = FaceGroup::Front、裏 (開いた断面の裏側) = FaceGroup::Back、切り口 = FaceGroup::Side。縁 0。
// 頂点は共有する形 (ExtrudedGlyph::indices。S4-8) で作る (glyphs[0] = まわりの面、glyphs[1] = 切り口)。
#include <string>

#include "scene3d/profile.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

inline constexpr float kSweepSmoothAngle = 30.0f;  // 度 (押し出しの側面・回転体と同じ)
inline constexpr float kMaxSweepMiter = 4.0f;      // 鋭い角で断面を広げる上限 (倍)
inline constexpr float kSweepTwistStep = 4.0f;     // ねじるときの 1 区間の角度の上限 (度)
inline constexpr float kMinSweepTwistStep = 1.0f;  // 同じく下限 (度。細い断面でも細かくしすぎない)
inline constexpr float kMinSweepRadius = 0.1f;     // 円の断面の半径の下限 (px)
inline constexpr float kMaxSweepTurns = 100.0f;    // 巻き数の上限 (12/22 螺旋)
inline constexpr float kMaxSweepCoil = 1000.0f;    // 巻き始め・巻き終わりの半径の上限 (%。M2-16)
inline constexpr float kMinSweepCoilRange = 1.0f;  // 半径が変わる長さの下限 (%)

struct SweepParams {
    ProfilePath section;
    ProfilePath rail;
    float start = 0.0f;    // %
    float end = 100.0f;    // %
    float twist = 0.0f;    // 度
    float scale = 100.0f;  // 終わりの大きさ (%)
    SweepSectionKind section_kind = SweepSectionKind::Path;  // Circle なら section を使わず半径 radius の円 (M2-7)
    float radius = 24.0f;    // px
    bool round_ends = false;  // 端を丸める (M2-7)
    float depth = 0.0f;  // レール 1 周 (開いた線は全体) で奥へ進む量 (px。12/22 螺旋)
    float turns = 1.0f;  // 閉じたレールを何周するか (開いた線では使わない)
    // 巻く半径 (M2-16。閉じたレールだけ。どれも %): 始め・終わりの半径と、そこから描いた大きさに戻るまでの長さ
    float coil_start = 100.0f;
    float coil_end = 100.0f;
    float coil_start_range = 50.0f;
    float coil_end_range = 50.0f;
};

// スイープの形。tolerance: 曲線を折れ線にするときの最大のずれ (px)。
// 断面かレールが無い・範囲が空 (start >= end) なら空
text3d::TextMesh build_sweep_mesh(const SweepParams& params, float tolerance);

// 巻く半径の倍率 (M2-16)。u: 巻いた全体のどこか (0〜1)。閉じたレールを中心からこの倍率で縮める (広げる)。
// 巻き始めの値から coil_start_range % の所で 1 になり、終わりの coil_end_range % で巻き終わりの値になる (間は比例)。
// 2 つの範囲が重なる所は掛け合わせる
float sweep_coil_factor(const SweepParams& params, float u);

// 形の鍵に足す (値が同じなら同じ形)
void append_sweep_key(std::string& key, const SweepParams& params);

// 端を丸める (round_ends) とき: レールの端 (開いた線・範囲で切った所) の切り口の代わりに、断面を縮めながら
// 進む向きへ断面の半径 (原点から一番遠い点) の分だけ出した丸い頭を付ける (円の断面なら半球。カプセルの形)。
// 断面が 1 つの閉じた輪郭 (穴なし) のときだけ。穴・複数の輪郭のときは平らな切り口のまま。開いた断面 (帯) には効かない

// 半径 radius の円の断面 (原点が中心。4 点のベジェ。初めの断面と同じ形)
ProfilePath sweep_circle_section(float radius);

// スイープを足したときの初めの断面 (半径 24px の円) とレール (横に流れる S 字の開いた線)
ProfilePath default_sweep_section();
ProfilePath default_sweep_rail();

}  // namespace scene3d
