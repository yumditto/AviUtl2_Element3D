#pragma once
// 3Dテキスト コア: 被写界深度 (ピントの合っていない奥行きをぼかす, DOF)
//
// 描いた後の深度から画素ごとの「ぼけの半径」(錯乱円, CoC) を決め、縮小した画像の上で円盤状に集めてぼかす。
// 奥のぼけと手前のぼけを別の層に分ける (M2-25)。1 枚の絵のまま集めると、手前のぼけた物の輪郭が硬く残り、
// ピントの合った物の色が奥のぼけに混ざるため。
//   1. ぼけの半径: ピントの位置 ± 範囲/2 の中は 0。そこから falloff の奥行きで blur (出力の px) まで直線で増えるか、
//      レンズの式 (lens > 0) で増える
//   2. 縮小して 3 つに分ける: 奥の層・手前の層・ピントの合った所。層は「色 × 重み」と「重み・重み ÷ 半径」で持ち、
//      段々に縮めた絵 (ミップ) を作る。色 × 重み なので、縮めても隣の層と混ざらず、明るさの合計も変わらない。
//      縮めたときの半径は 1 ÷ 半径 の平均 (小さくぼける物の縁が、周りの大きいぼけにつられて広がらない)。
//      何もない所は、一番奥の透明な物として奥の層に入れる。画像の外は端で折り返した絵とみなす
//   3. 奥のぼけ: 自分の半径の円盤の中を集める。自分より手前の物 (半径が小さい) は「その物のぼけがここをどれだけ隠すか」で
//      上に重ね、残りを自分と同じか奥の色の平均で埋める。ピントの合った所の色は入らない
//   4. 手前のぼけ: ここまで届く一番大きい半径 (8 画素四方のタイルごとに広げて求める) の円盤の中を集め、色と「隠す割合」を出す
//   5. 元の大きさで重ねる: 元の画像 → 奥のぼけ (半径 0.5〜1.5 の間で切り替え) → 手前のぼけ。手前のぼけた物の裏に隠れて
//      分からない所は、周りの色 (手前の物を除いた絵を段々に縮めたもの) で埋める
// 円盤の点は輪に並べ、内側ほど細かくする (半径の違う物が混ざっても、小さいぼけの点が足りなくならない)。
// 輪の間隔に合わせたミップを読むので、半径が大きくても点のすき間が見えず、小さな光も均一な円になる。
//
// 高品質 (M2-25d): レンズを何十個かの区切りに分け、区切りごとに、その真ん中から見た絵を描き直して平均する。レンズの端から見た
// 絵には、手前の物の裏が本当に写っている。区切りの中のぼけ (元の約 1/6 の大きさ) だけを上のやり方で足すので、
// 回数が少なくても粒にならず、つなぎ合わせるとちょうど元の絞りの形になる (dof_lens_slabs・dof_lens_views)。
//
// B方式のシェーダ (plugin/render/shaders/dof.hlsl) はここの式を写したもの。変えるときは両方をそろえる。
#include <array>
#include <vector>

#include "text3d/bloom.hpp"
#include "text3d/outline.hpp"

namespace text3d {

inline constexpr int kDofMaxRings = 12;
inline constexpr int kDofPoints = 2 * kDofMaxRings * (kDofMaxRings + 1);  // 円盤の点の数 (輪 i に 4i 個)

// ぼけの形 (M2-25c): 絞りの穴の形。どの形も半径 1 の円に収め、面積の違いは濃さで補う (明るさの合計は変わらない)
struct DofShape {
    int blades = 0;           // 羽根の枚数 = 角の数。3 未満なら円
    float rotation_deg = 0.0f;  // 時計回り。0 なら角の 1 つが真上
    float roundness = 0.0f;   // 羽根の丸み。0 = まっすぐな辺、1 = 円
    float aspect = 1.0f;      // 幅 ÷ 高さ。1 より大きければ横長 (回転の後に掛ける)
    float rim = 0.0f;         // 縁の明るさ。0 = 一様、1 = 縁が明るい輪、-1 = 中心が明るく縁へ消える
};

struct DofParams {
    float blur = 0.0f;          // 一番ぼけた所のぼけの半径 (出力の px)。0 ならなし
    float focus_range = 20.0f;  // ピントが合っている奥行きの幅 (px)。この中はぼけない
    float falloff = 200.0f;     // ピントの範囲の端から、ぼけきるまでの奥行き (px)。0 なら範囲の外はすぐ blur
    // 0 より大きければレンズの式 (M2-25b): 半径 = lens × |1 ÷ ピントの範囲の端 − 1 ÷ 奥行き| (上限 blur)。falloff は使わない。
    // lens = レンズの有効な半径 (シーンの px) × 焦点距離 (出力の px)
    float lens = 0.0f;
    float near_scale = 1.0f;       // ピントより手前の半径に掛ける
    float limit = 200.0f;          // 掛けた後の半径の上限 (出力の px)
    DofShape shape;
    int rings = kDofMaxRings;      // 円盤の輪の数の上限 (描画品質)。少ないほど軽い
    // ぼけた絵へ切り替わる半径 (縮小の画素): sharp までは元の絵、sharp + soft からぼけた絵
    float sharp = 0.5f, soft = 1.0f;
    // 強い光が広がった所の不透明度を、明るさのどこまで上げるか。何枚も平均する絵 (高品質) では、平均してから 1 で止める
    float max_alpha = 1.0f;
    // 縮小の 1 画素の中で、小さくぼける画素ほど重く数える (混ざった縁が明るい粒にならない)。小さな光は少し明るくなる
    bool favor_small = true;
};
// ぼけるか
inline bool dof_enabled(const DofParams& p) { return p.blur > 0.0f; }

inline constexpr int kDofLightRings = 8;  // 描画品質「軽い」の輪の数
inline constexpr float kDofMaxBlur = 200.0f;  // blur の上限 (出力の px)
inline constexpr int kDofTile = 8;            // 手前のぼけの半径を調べるタイル (縮小の画素)
inline constexpr int kDofMips = 7;            // 層の段の数 (縮小した大きさも 1 段に数える)
inline constexpr int kDofPad = 1 << (kDofMips - 1);  // 層の縦横はこの倍数 (どの段も割り切れて、縮めても明るさが失われない)

// 視点からの奥行き view_z のぼけの半径 (出力の px)。focus_z = 視点からピントまでの距離
float dof_coc(float view_z, float focus_z, const DofParams& p);
// 何もない所 (無限に遠い) の半径と、どこよりも大きい半径 (出力の px)
float dof_empty_radius(float focus_z, const DofParams& p);
float dof_max_radius(const DofParams& p);
// ピントが合って見える奥行きの範囲: 半径が tolerance (出力の px) を超えない所。奥の端が無限なら to = 無限大
struct DofSharpRange {
    float from, to;
};
DofSharpRange dof_sharp_range(float focus_z, const DofParams& p, float tolerance);
// 縮小の倍率 (内部の画素 → ぼかす画像の画素)。scale = 高品質の縮小の倍率
int dof_downsample_factor(int scale);
// 縮小した画像の大きさ (切り上げ)
int dof_small_size(int full, int factor);
// 層の大きさ (縮小した大きさを kDofPad の倍数に切り上げ。余りには端で折り返した絵を入れる)
int dof_layer_size(int size);
// 端で折り返した位置 (0〜size の外 → 中)
float dof_mirror(float x, float size);

// 半径 r (縮小の画素) の円盤の輪の数
int dof_ring_count(float r, int max_rings = kDofMaxRings);
// 輪 ring (1〜rings)。半径 1 の円盤の中で、内側・外側の縁は ((ring - 1) / rings)^1.5・(ring / rings)^1.5、点は 4 ring 個
struct DofRing {
    float radius;  // 点を置く半径 (帯の面積を半分に分ける所)
    float inner, outer;
    float area;    // 点 1 つが受け持つ面積 (円盤全体が 1)
    int points;
};
DofRing dof_ring(int ring, int rings);
// 輪の j 番目の点の角度 (ラジアン)
float dof_ring_angle(int ring, int j, int points);

// 円盤の点の表: 輪 ring の j 番目は 2 ring (ring - 1) + j。x・y = 輪の半径 1 あたりの位置 (円なら単位円の上)、
// weight = 受け持つ面積の倍率 (輪ごとの平均が 1)。中心からの向きごとに形の縁までの長さで伸び縮みさせるので、
// 半径の比べ方 (どの輪まで届くか) は円と同じ式で済む
struct DofPoint {
    float x, y, weight;
};
std::array<DofPoint, kDofPoints> dof_shape_points(const DofShape& shape);
// 向き angle (ラジアン。右が 0、下が π/2) の、中心から縁までの長さ (縦横比を掛ける前)
float dof_shape_edge(const DofShape& shape, float angle);
// 縁の明るさ: ぼけの円盤の面積を内側から数えた割合 u0〜u1 (= (距離 ÷ 半径)²) の平均の濃さ。全体の平均は 1
float dof_rim_profile(float u0, float u1, float rim);

// ---- 高品質 (M2-25d) ----

// ぼけの半径を、奥行きの区切りごとに「offset + slope ÷ 奥行き」で表したもの (符号付き: 奥のぼけが正、手前が負)。
// この形なら、レンズの位置をずらした絵は区切りごとの透視投影で描ける (三角形の途中でもずれが正しい)。
// レンズの式はぴったり、ぼけの強さの指定 (奥行きに比例) は折れ線で近似する
// (差は 0.25 px ほど、手前から奥まで長く変わるときで 1 px ほど)。手前から奥の順で、すき間は無い
struct DofLensSlab {
    float from, to;  // 奥行きの範囲。最後の to は無限大
    float offset, slope;
    float radius(float view_z) const { return offset + slope / view_z; }
};
inline constexpr int kDofMaxLensSlabs = 12;
std::vector<DofLensSlab> dof_lens_slabs(float focus_z, const DofParams& p);
// 奥行き from〜to を通して 1 つの式で表す (両端で元の式と同じ)。視線を進んで描く物 (煙・雲。M2-55) に使う
DofLensSlab dof_lens_chord(const std::vector<DofLensSlab>& slabs, float from, float to);

// レンズの区切り 1 つ。位置 at (ぼけの半径 1 あたり。右・下が正) から見た絵に、区切りの形の小さなぼけを足し、weight で平均する。
// 奥の点は at の向きへ、手前の点は逆へずれる
struct DofLensView {
    Vec2 at;
    // 縁のギザギザを減らすために絵全体をずらす量 (出力の px)。at を 90 度回して 1 画素の大きさにしたもの。
    // at の 1 次式なので、ばらばらの向きにずらすのと違って、隣の区切りとの間にすき間や重なりができない。
    // 90 度なので、ぼけの半径がどんな値でもずれと打ち消し合わない
    Vec2 jitter;
    float size;    // 小さなぼけの半径 (元の半径に対する割合)
    float weight;  // 全部の合計が 1
    std::array<DofPoint, kDofPoints> points;  // 区切りの形 (at が中心、size が 1)
};
// 描く回数の種類。真ん中の 1 つを、6・12・18…個の輪が囲む
inline constexpr std::array<int, 4> kDofLensViewCounts = {19, 37, 61, 91};
inline constexpr int kDofLensViews = 37;  // 初めの値
inline constexpr int kDofViewRings = 6;   // 小さなぼけの輪の数の上限
// 絞りの形 shape を約 count 個 (1 + 3 m (m + 1) 個のうち count を超えない最大) に等しい面積で分ける。
// 外側から並べ、最後が真ん中 (ずれが無いので、深度はふつうに描いたときと同じになる)
std::vector<DofLensView> dof_lens_views(const DofShape& shape, int count);
// レイトレーシング (M2-34) で passes 回描くときの、レンズの区切りの数。同じ区切りを passes ÷ 区切りの数 (切り捨て) 回ずつ描く。
// 回数の 85% 以上を使える分け方のうち、一番細かいもの (16 回なら 7 × 2、64 回なら 61 × 1)
int dof_ray_lens_count(int passes);
// 区切りの中の小さなぼけの設定
DofParams dof_view_params(const DofParams& p, const DofLensView& view);

// 形の中心から縁までの長さ (縦横比も入れる)。右から時計回りに kDofEdges 方向。1 つの点のぼけを直接描く物 (浮遊物。M2-56) に使う
inline constexpr int kDofEdges = 128;
using DofEdges = std::array<float, kDofEdges>;
DofEdges dof_edges(const DofShape& shape);
DofEdges dof_edges(const DofLensView& view);  // 区切りの形 (at が中心、size が 1)
// 形と同じ面積の円の半径
float dof_edges_radius(const DofEdges& edges);

// 重み saturate(x)
inline float dof_saturate(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

// まとめて: img (内部の大きさ、HDR・乗算済みα) を深度 (z/w、何もない所は 1、img と同じ大きさ) からぼかす。
// near_z / far_z は投影のパラメータ、focus_z は視点からピントまでの距離、
// px_scale は出力の 1px が内部の何画素か (高品質の縮小の倍率など)、factor は dof_downsample_factor。
// view があれば、p の形の代わりに区切りの形でぼかす (p は dof_view_params の値)
void apply_depth_of_field(HdrImage& img, const std::vector<float>& depth, float near_z, float far_z, float focus_z,
                          const DofParams& p, float px_scale, int factor, const DofLensView* view = nullptr);

}  // namespace text3d
