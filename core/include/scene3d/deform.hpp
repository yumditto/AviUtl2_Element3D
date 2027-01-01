#pragma once
// 3Dシーン core: 変形 (S6-5。曲げ・ねじり・先細り・波打ち・ノイズ)
//
// オブジェクトの形 (形の座標) を、上から順に重ねた変形で歪める。変形そのものは描くときに頂点シェーダで掛ける
// (deform.hlsl の apply_deform はここの apply_deform を写したもの。式を変えるときは両方をそろえる)。
// 値 (角度・振幅など) にキーを打って動かしても形は作り直さない。
//
// 頂点シェーダは頂点しか動かせないので、長い三角形 (文字の前面・箱の面など) はそのままでは曲がらない。
// そこで変形の軸ごとに、形を軸に垂直な等間隔の面で切っておく (slice_mesh)。切る細かさは形の大きさと軸・波長
// (2 の累乗に丸める) だけで決まるので、角度などを動かしても切り直さない。切った形は作り置く (ShapeBuilder)。
//
// 変形の範囲・中心は「形の外接直方体」(変形する前・文字アニメで動かす前) で決める (range_lo・range_hi があれば、その分だけ広げた箱。
// 文字列から分けた文字が、元の文字列の一部として曲がるように。M2-83)。重ねても、どの変形も同じ外接直方体を使う
// (前の変形で動いた形の外接直方体にすると、角度を動かすたびに後の変形の中心がずれるため)。
//   t = 軸の向きの座標 (外接直方体の中心から)、L = 外接直方体の軸の向きの長さ、基点 = 範囲の中の % (0 = 始め、100 = 終わり)
//   曲げ: 基点から両端までで、合わせて amount 度曲げる (円弧)。両端が「向き」の側へ曲がる。範囲の外 (文字アニメで出た所) はまっすぐ伸ばす
//   ねじり: 基点からの距離に比例して軸のまわりに回す。端から端までで amount 度
//   先細り: 基点から離れるほど (両側とも) 軸に垂直な向きに縮める。基点から L 離れた所で amount % 縮む (0 より小さくはしない。負なら太る)
//   波打ち: 「向き」へ amount px ずらす。ずらす量は t の正弦波 (波長 px・位相 度)
//   ノイズ (M2-28): 位置で決まる立体の模様 (text3d::vector_noise) の分だけ、X・Y・Z へずらす。軸・基点・外接直方体は使わない
// 向き (曲げ・波打ち): 軸に垂直な面の角度。0 度 = 軸 X・Z では上 (-Y)、軸 Y では右 (+X)。90 度 = 軸 X・Y では奥 (+Z)、軸 Z では右
// (deform_frame)。ねじりの正の向きは 0 度の向きから 90 度の向きへ回る向き。
#include <array>
#include <span>
#include <string>
#include <vector>

#include "scene3d/boolean.hpp"
#include "scene3d/scatter.hpp"
#include "text3d/camera.hpp"
#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/noise.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

// Boolean (M2-46) と Scatter (M2-49) は歪めるのではなく、くり抜き・合体と散布の段 (modifiers.hpp)。同じ並びに入れて、上から順に掛ける
enum class DeformType { Bend, Twist, Taper, Wave, Noise, Boolean, Scatter };
inline constexpr int kDeformTypeCount = 7;
enum class DeformAxis { X, Y, Z };
inline constexpr int kMaxDeformers = 8;  // 1 つのオブジェクトに重ねられる数 (シェーダの配列の大きさ。M2-45 で 4 から増やした)
inline constexpr int kMaxBooleanSteps = 16;  // くり抜き・合体の段の数 (変形とは別に数える)
inline constexpr int kMaxScatterSteps = 1;   // 散布の段の数

// 変形 1 つ (Object::deforms、上から順に掛ける)。id はオブジェクトの中で一意 ("d1" など)。キーは "<オブジェクト>.deform.<id>.<名前>"
struct Deformer {
    std::string id;
    DeformType type = DeformType::Bend;
    DeformAxis axis = DeformAxis::X;
    bool enabled = true;
    float amount = 90.0f;      // 曲げ・ねじり: 度、先細り: %、波打ち: 振幅 (px)、ノイズ: 強さ (px)
    float direction = 0.0f;    // 曲げ・波打ちの向き (度)
    float base = 50.0f;        // 基点 (範囲の %。0 = 始め、50 = 中心、100 = 終わり)
    float wavelength = 200.0f; // 波打ちの波長 (px)、ノイズの模様の大きさ (px)
    float phase = 0.0f;        // 波打ちの位相・ノイズの変化 (度)
    // ノイズだけ
    text3d::NoiseKind noise = text3d::NoiseKind::Smooth;
    int detail = 2;                               // 細かさ (1〜text3d::kMaxNoiseDetail)
    text3d::Vec3 axes{100.0f, 100.0f, 100.0f};    // 軸ごとの強さ (%)
    text3d::Vec3 offset;                          // 模様をずらす量 (px)
    // くり抜き・合体だけ: 組み合わせる形 (オブジェクトの id。このオブジェクトの直接の子) と、組み合わせ方
    std::string object;
    BooleanOp op = BooleanOp::Subtract;
    ScatterSettings scatter;  // 散布だけ
    // 範囲 (形の外接直方体) を広げる量 (px。M2-83)。文字列から分けた文字で、元の文字列の範囲にする。0 なら形の範囲のまま
    text3d::Vec3 range_lo, range_hi;
    bool widened() const { return deforms() && (text3d::length(range_lo) > 0.0f || text3d::length(range_hi) > 0.0f); }
    bool deforms() const { return type != DeformType::Boolean && type != DeformType::Scatter; }  // 形を歪めるもの
    bool combines() const { return type == DeformType::Boolean; }                                // 形を組み合わせるもの
    bool scatters() const { return type == DeformType::Scatter; }                                // 写しを並べるもの
};

// 種類ごとの初めの値 (エディタで足したとき)。id は呼ぶ側が付ける
Deformer make_deformer(DeformType type);
// オブジェクトの中で使っていない id ("d1", "d2", ...)
std::string next_deformer_id(std::span<const Deformer> list);
const char* deform_type_label(DeformType type);  // 曲げ・ねじり・先細り・波打ち・ノイズ・くり抜き・合体・散布
const char* deform_type_name(DeformType type);   // シーンファイルの名前 bend / twist / taper / wave / noise / boolean / scatter
bool deform_type_from_name(std::string_view name, DeformType& out);

// 変形を、形の外接直方体から決めた値 (形の座標)。描くとき (シェーダの定数) と、当たり判定・外接直方体に使う。
// ノイズは置き場所を使い回す: axis = 軸ごとの強さ (px)、u = 模様をずらす量 (大きさ = 1)、hi = 細かさ、base = 種類、
// freq = 1 / 模様の大きさ、phase = 変化 (rad)
struct DeformOp {
    int type = 0;           // DeformType
    text3d::Vec3 axis;      // 軸 (単位ベクトル)
    text3d::Vec3 u;         // 向き (軸に垂直な単位ベクトル。曲げ・波打ちはこちらへ)
    text3d::Vec3 v;         // u から 90 度 (ねじり・先細りの 2 つめの向き)
    text3d::Vec3 center;    // 外接直方体の中心
    float lo = 0.0f;        // 範囲 (center からの t)
    float hi = 0.0f;
    float base = 0.0f;      // 基点の t
    float length = 1.0f;    // L (hi - lo。0 にはしない)
    float amount = 0.0f;    // 曲げ・ねじり: rad、先細り: 割合 (1 = 100%)、波打ち: px
    float freq = 0.0f;      // 波打ち: 2π / 波長 (rad/px)
    float phase = 0.0f;     // 波打ち: rad
};

// 0 度・90 度の向き (軸に垂直)
void deform_frame(DeformAxis axis, text3d::Vec3& u0, text3d::Vec3& v0);
// 有効な変形 (enabled・値が有限。くり抜き・合体と散布の段は除く) を最大 kMaxDeformers 個。rest: 形の外接直方体
std::vector<DeformOp> resolve_deforms(std::span<const Deformer> list, const text3d::Bounds& rest);
// 変形 1 つを掛けた点
text3d::Vec3 apply_deform(const DeformOp& op, text3d::Vec3 p);
// 変形した点 (上から順に掛ける)
text3d::Vec3 deform_point(std::span<const DeformOp> ops, text3d::Vec3 p);
// 変形を決める範囲: rest と、広げた変形 (Deformer::widened) の範囲を、全部囲む箱
text3d::Bounds deform_range(std::span<const Deformer> list, const text3d::Bounds& rest);
// 変形した法線 (点の近くの 2 つの接線を変形して外積で求める。シェーダと同じ)。eps = deform_epsilon
text3d::Vec3 deform_normal(std::span<const DeformOp> ops, text3d::Vec3 p, text3d::Vec3 n, float eps);
// 法線を求めるときにずらす距離 (形の大きさの 1/1000。ノイズがあれば、一番細かい模様の 1/32 まで)
// rest は deform_range
float deform_epsilon(std::span<const DeformOp> ops, const text3d::Bounds& rest);
// 変形した box (形の座標) を囲む外接直方体 (面の上の点を細かく変形して、少し広げる。影の範囲・選んだものの枠に使う)
text3d::Bounds deformed_bounds(std::span<const DeformOp> ops, const text3d::Bounds& box);

// 描くときに形に掛ける変形 (shape.hpp の draw_deform が作る)。描画・当たり判定・外接直方体で使う。
// ふつうは形の座標で掛ける。くり抜き・合体のグループの変形 (M2-17) はグループの座標で掛けるので、形の点を to で移して
// 変形し、from で形の座標へ戻す (残った面は子ごとに分かれていて、それぞれ子の座標のまま描くため)
struct DrawDeform {
    std::vector<DeformOp> ops;
    float eps = 1.0f;  // 法線を求めるときにずらす距離 (掛ける座標)
    bool in_group = false;
    text3d::Mat4 to, from;  // in_group のとき: 形の座標 → グループの座標、その逆
    bool empty() const { return ops.empty(); }
    text3d::Vec3 point(text3d::Vec3 p) const;  // 変形した点 (形の座標 → 形の座標)
    void vertex(text3d::Vec3& p, text3d::Vec3& n) const;  // 頂点の位置と法線を変形する (頂点シェーダ vsmain と同じ)
    void move(text3d::TriangleList& list) const;  // 頂点の位置を全部変形する (法線はそのまま。多いときは並べて計算する)
    // 変形した box (形の座標) を囲む外接直方体。掛ける座標で返すので、行列 box_matrix(形の行列) と組で使う
    // (形の座標へ戻すと回転の分だけ大きくなるため)
    text3d::Bounds box(const text3d::Bounds& shape_box) const;
    text3d::Mat4 box_matrix(const text3d::Mat4& shape_matrix) const { return in_group && !ops.empty() ? shape_matrix * from : shape_matrix; }
    // box を形の座標で囲んだもの (box_matrix を使えない所で)
    text3d::Bounds shape_box(const text3d::Bounds& shape_box) const;
    // 画面の外の写しを省くとき (M2-52) に見る箱。変形した形が必ず入るように、shape_box を広げる: shape_box は面の上の点から決めるので、
    // 強い変形を重ねると形が少しはみ出すことがある (影の範囲や枠では困らないが、省くと画面の縁で欠ける)
    text3d::Bounds cull_box(const text3d::Bounds& shape_box) const;
};

// 変形のために形を切る細かさ。count[軸] = 外接直方体をその軸の向きに何等分するか (0 なら切らない)。
// ノイズは軸が無いので、面で切る代わりに max_edge (px) より長い辺を等分する (0 なら割らない)
struct SlicePlan {
    std::array<int, 3> count{};
    text3d::Bounds bounds;
    float max_edge = 0.0f;
    int max_triangles = 0;  // 割った後の三角形の数の目安 (fit_edge)
    bool empty() const { return count[0] == 0 && count[1] == 0 && count[2] == 0 && !(max_edge > 0.0f); }
};
inline constexpr int kSliceCount = 64;        // 曲げ・ねじり・先細り (本番)。曲げ 360 度で 1 区間 5.6 度
inline constexpr int kDraftSliceCount = 16;   // 粗い形 (ドラッグ中)
inline constexpr int kMaxSliceCount = 512;    // 波打ちの波長が短いとき (1 波長を 12 区間) の上限
// ノイズで割るとき、およそこの数の三角形に収まるように辺を長くする
inline constexpr int kNoiseTriangles = 150000;
inline constexpr int kDraftNoiseTriangles = 20000;
// draft: 粗い形。切る細かさは 2 の累乗に丸める (波長・模様の大きさを動かしても、たまにしか切り直さない)
SlicePlan slice_plan(std::span<const Deformer> list, const text3d::Bounds& rest, bool draft);
// 形の鍵に足す (切り方が同じなら同じ)
void append_slice_key(std::string& key, const SlicePlan& plan);
// 面積 area (切る座標の px²) の形を割ったときに max_triangles に収まるよう、max_edge を長くしたもの。
// 面でつながる形 (くり抜き・合体の部分) は、合わせた面積で決めた同じ長さで割る (境目のすき間を作らないため)
SlicePlan fit_edge(SlicePlan plan, double area);
// 表面積 (px²)。to を渡すと、移した座標で
double mesh_area(const text3d::TextMesh& mesh, const text3d::Mat4* to = nullptr);
// 形を軸に垂直な面で切る (三角形を面ごとの多角形に分けて扇に分ける)。隣り合う三角形の同じ辺は同じ点で切るので、すき間はできない。
// その後、max_edge より長い辺を 2 の累乗個に等分する (割り方は辺の両端だけで決まるので、こちらもすき間はできない)。
// 頂点の値 (位置・法線・rest など) は辺の上で補間する。頂点を共有する形は共有したまま切る
text3d::TextMesh slice_mesh(const text3d::TextMesh& mesh, const SlicePlan& plan);
// 同じく、形の座標 → 切る座標 (plan.bounds の座標) の行列 to で移した所で切る (グループの変形 M2-17)。結果は形の座標
text3d::TextMesh slice_mesh(const text3d::TextMesh& mesh, const SlicePlan& plan, const text3d::Mat4& to,
                            const text3d::Mat4& from);

// 変形を CPU で形に掛けた写し (くり抜き・合体 S6-6 で、変形した形どうしを組み合わせるため)。範囲は mesh.bounds (変形する前)。
// 位置と法線だけを動かす (rest は動かさないので模様・グラデーションは形に貼り付いたまま)。bounds は変形した後のもの
text3d::TextMesh deform_mesh(const text3d::TextMesh& mesh, std::span<const Deformer> list);
// 同じく、範囲を rest にして (途中の形を歪めるとき。M2-46)
text3d::TextMesh deform_mesh(const text3d::TextMesh& mesh, std::span<const Deformer> list, const text3d::Bounds& rest);

}  // namespace scene3d
