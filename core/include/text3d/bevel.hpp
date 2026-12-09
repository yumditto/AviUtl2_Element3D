#pragma once
// 3Dテキスト コア: ベベル (面取り) の断面形状と、段ごとの輪郭・帯の三角形分割
//
// 作り方:
//   1. 断面 (プロファイル) を segments 段に分け、各段の境目で「輪郭からの内側への距離 (inset)」と
//      「側面の端から前面へ向かう高さ (rise)」を決める (sample_bevel_profile)
//   2. 文字の境界輪郭を各 inset だけ内側へずらした輪郭 (段の輪郭) を Clipper2 で作る。
//      細い線で輪郭が自己交差・消滅しても Clipper2 が正しく処理する。深く凹んだ角 (「3」「8」の真ん中のくびれなど) は
//      角を伸ばさず、角を中心とする円弧でつなぐ (輪郭からの距離が等しい線)
//   3. 隣り合う段の輪郭の間 (帯) を三角形に分割し、各頂点がどの段に乗るかを記録する。
//      外側と内側の輪郭が 1 対 1 に対応する所は、2 本の輪郭を順に (ジッパーのように) 結ぶ
//      (帯に沿って細長い三角形ができず、曲線や角で法線が乱れない)。線が細くて輪郭が分かれた・消えた所だけ libtess2 で分割する
//   4. 押し出し (extrude) で段ごとの z と法線を与えて 3D にする
//
// 1〜3 は 2D だけで決まるので文字ごとに1回作ってキャッシュでき、奥行きを変えても作り直さない。
// 線の太さの半分より大きい幅を指定すると、その部分は途中の段で平らに切れる (台形の山になる)。
#include <cstdint>
#include <vector>

#include "text3d/outline.hpp"
#include "text3d/tessellate.hpp"

namespace text3d {

enum class BevelSides {
    None = 0,
    Front = 1,  // 前面側だけ
    Both = 2,   // 前面側と背面側
};

enum class BevelProfile {
    Flat = 0,     // 平らな面取り (45度など一定の傾き)
    Round = 1,    // 丸み (外に膨らむ 1/4 円。側面・前面となめらかにつながる)
    Concave = 2,  // くぼみ (内にへこむ 1/4 円)
    // ここから下は B4d で追加。角のある形 (Step/Double/Groove) は面ごとに法線を分け、角がくっきり見える
    Step = 3,     // 階段 (段数 = segments、最大 8 段)
    Double = 4,   // 二段面取り (外側が急、内側がゆるい 2 面)
    Ogee = 5,     // S字 (ゆるい → 急 → ゆるい。segments で細かさ)
    Groove = 6,   // 溝 (途中に V 字の溝)
    Bead = 7,     // 玉縁 (平らな面取りの途中に丸い山。segments で細かさ)
    Count,
};
inline constexpr int kBevelProfileCount = static_cast<int>(BevelProfile::Count);
inline constexpr int kMaxBevelSteps = 8;  // 階段の段数の上限 (角ごとに点を 2 つ使うため)

inline constexpr int kMaxBevelSegments = 32;

// ベベルの精度 (段数を「自動」にしたときの細かさと、文字の曲線を折れ線にする細かさ)
enum class BevelQuality {
    Standard = 0,  // 従来どおり (曲線の許容誤差 0.25px、丸みは 4 段程度)
    High = 1,      // 曲線 0.1px、丸みの 1 段あたりの曲がりを 9 度まで
    Highest = 2,   // 曲線 0.04px、1 段あたり 6 度まで
    Count,
};
// 文字の曲線を折れ線にするときの最大のずれ (px)
float bevel_quality_curve_tolerance(BevelQuality quality);
// 段数を自動で決める。断面の曲がりを 1 段あたりの角度で割った数を、1 段の長さが kMinAutoSegmentLength px 以上に
// なるよう (細い・浅いベベルで段を増やしすぎないよう) 抑え、1〜kMaxBevelSegments に丸める。
// 平らは 1、角のある形 (階段・二段・溝) は形で決まるので fallback をそのまま返す
inline constexpr float kMinAutoSegmentLength = 0.4f;
int auto_bevel_segments(BevelProfile profile, float width, float depth, BevelQuality quality, int fallback);

// 深く凹んだ角 (「3」「8」の真ん中のくびれなど) のベベルの形
enum class BevelNotch : std::uint8_t {
    Round = 0,  // 円弧でつなぐ (輪郭からの距離が等しい線。なめらかな入り江になる)
    Sharp = 1,  // 角を伸ばす (角の二等分線に沿ったくっきりした折り目。彫った文字のような V 字の谷)
    Count,
};

struct BevelParams {
    BevelSides sides = BevelSides::None;
    BevelProfile profile = BevelProfile::Flat;
    float width = 0.0f;  // 輪郭から内側へ削る幅 (px)
    float depth = 0.0f;  // 奥行き方向の長さ (px)。押し出しの奥行きの中から取る
    int segments = 1;    // 段数 (1〜kMaxBevelSegments に丸める)
    BevelNotch notch = BevelNotch::Round;
};

// 断面の段の境目の1点。index 0 が側面とつながる外周、最後が前面とつながる内側
struct BevelProfilePoint {
    float inset = 0.0f;       // 輪郭から内側への距離 (px)
    float rise = 0.0f;        // 側面の端から前面へ向かう高さ (px)
    float normal_out = 0.0f;  // 法線の「輪郭の外向き」成分 (溝の内側の壁などは負)
    float normal_up = 1.0f;   // 法線の「前面の向き」成分 (normal_out^2 + normal_up^2 = 1)
};

// width・depth が負なら 0 として扱う。点の数は形と segments だけで決まる (幅・深さによらない):
//   Flat/Round/Concave/Ogee/Bead: segments + 1 個。法線は断面の接線に垂直な向き (段の境目で共有してなめらかにつなぐ)
//   Step/Double/Groove: 面 1 枚につき 2 点 (面の両端、同じ法線)。面と面の間はごく細い (幅の 1% 以下) 帯で
//   法線が切り替わるので、角がくっきり見える。inset は常に増えていく (build_bevel_shape の約束)
std::vector<BevelProfilePoint> sample_bevel_profile(BevelProfile profile, int segments, float width, float depth);
// 点の数 (幅・深さによらない)
int bevel_profile_point_count(BevelProfile profile, int segments);

// ベベルの帯の三角形の1頂点
struct BevelCorner {
    Vec2 pos;
    std::uint16_t level = 0;  // 断面の何番目の点に乗るか (0 = 外周)
    Vec2 outward;             // 輪郭の外向き単位法線 (角では、その三角形が接する辺のもの)。0 なら平らな三角形 (前面の向き)
};

struct BevelShape {
    // 帯の三角形。3 個ずつで 1 枚、y 下向きの画面で時計回り (前面側から見て表)
    std::vector<BevelCorner> band;
    std::vector<std::uint8_t> band_segment;  // 三角形ごとの段番号 (外側の段の番号)
    // 最も内側の段の輪郭で作った面 (前面・背面のキャップ)。線が細くて途中で消えた場合は空
    FlatShape face;
    int levels = 0;  // 断面の点の数 (= 段数 + 1)。ベベルが無ければ 0

    bool empty() const { return band.empty(); }
};

// shape の境界輪郭を insets[i] ずつ内側へずらし、隣り合う段の間を三角形で埋める。
// insets: 断面の各点の inset (insets[0] = 0、単調増加)。間隔が 0.01px 未満の段は飛ばす
// smooth_angle_deg: 輪郭の角の折れ曲がりがこれ以下なら法線を平均し、より鋭ければ辺ごとに分ける
// 失敗・幅 0 の場合は空の BevelShape を返す (例外は投げない)
// notch: 深く凹んだ角を円弧でつなぐか、角を伸ばすか (浅い角は どちらでも角を伸ばす)
BevelShape build_bevel_shape(const FlatShape& shape, const std::vector<float>& insets, float smooth_angle_deg,
                             BevelNotch notch = BevelNotch::Round);

}  // namespace text3d
