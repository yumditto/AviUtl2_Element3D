#pragma once
// 3Dテキスト コア: 複数の縁取り (文字の外側に重ねる立体の縁。パチンコの遊技文字の黒・紫・緑の縁など)
//
// 作り方:
//   1. 並べた全文字の境界輪郭を合わせ (Clipper2 の Union)、縁ごとに太さぶん外へ広げる (InflatePaths)。
//      k 番目の縁の外形は、1 つ内側 (k-1 番目。0 番目 = 文字) の外形をさらに広げたもの。
//      角が丸い縁 (内側もすべて丸い) は、文字の外形から太さの合計だけ一度に広げる (円で広げるのは足し算できるので
//      形は同じ。広げ直すたびに丸い角の点が増えて重くなるのを防ぐ)。内側の外形と合わせて、はみ出さないようにする
//      隣の文字の縁は 1 つにつながる (遊技文字の縁取りと同じ)
//   2. 広げた外形を三角形分割して押し出す。縁ごとにベベルも付けられる
//   3. 縁の前面は 1 つ内側の前面から「奥ずらし」だけ奥に置く。
//      内側の立体に隠れる部分の前面・背面は作らず、見える輪 (外形 - 内側の外形) だけにする。
//      前面がそろっても面が重ならないのでちらつかず、内側のベベルは溝として見える。
//      内側のベベルで削れた分は「溝の壁」(内側を向いた側面) でふさぎ、斜めから見ても中が見えないようにする
//
// 面の種類 (FaceId) は文字と同じ前面/ベベル/側面/背面で、FaceId::layer に縁の番号 (1〜) が入る。
#include <cstdint>
#include <vector>

#include "text3d/bevel.hpp"
#include "text3d/extrude.hpp"
#include "text3d/outline.hpp"
#include "text3d/side_groove.hpp"

namespace text3d {

// 外へ広げたときの角の形
enum class BorderJoin : std::uint8_t {
    Round = 0,   // 丸い角 (太い縁でも形が崩れにくい。遊技文字の既定)
    Miter = 1,   // とがった角 (鋭すぎる角は平らに切る)
    Square = 2,  // 角を平らに切る
};

// これより細い縁は作らない (px)
inline constexpr float kMinBorderWidth = 0.01f;

struct BorderLayerParams {
    float width = 4.0f;      // 太さ: 内側の外形からさらに外へ広げる量 (px)
    float thickness = 0.0f;  // 厚み (z 方向、px)。0 以下なら文字の奥行きと同じ
    float step_back = 2.0f;  // 奥ずらし: 内側の前面からこの縁の前面までの距離 (px)。負は 0 とみなす
    BorderJoin join = BorderJoin::Round;
    BevelParams bevel;       // この縁のベベル (深さは厚みの中から取る)
    SideStepParams steps;    // 側面の段 (帯を外へ出す・内へ下げる)。3Dシーンで追加
};

struct BorderParams {
    std::vector<BorderLayerParams> layers;  // 内側から順。kMaxBorderLayers を超えた分は使わない
    float smooth_angle_deg = 30.0f;         // 側面・ベベルの角を滑らかにする角度 (ExtrudeParams と同じ意味)
};

// 縁の土台 (文字そのもの)
struct BorderBase {
    // 並べた位置での文字の境界輪郭 (FlatShape::boundaries と同じ向きの規約)。文字どうしが重なっていてもよい
    std::vector<Contour> boundaries;
    // 文字の押し出しの z の範囲 (extrude_z_range() の結果)
    ExtrudeZ z;
};

struct BorderLayerMesh {
    int layer = 0;  // 1 から
    ExtrudedGlyph mesh;
    std::vector<Contour> footprint;  // この縁の外形 (次の縁の土台)
    ExtrudeZ z;                      // この縁の z の範囲
};

// 領域 (向きの規約どおりの輪郭の集まり、重なり可) を distance だけ外へ広げる (負なら内へ縮める)。
// 結果は重なりのない輪郭で、外周は signed_area() > 0、穴は < 0。distance = 0 なら重なりを合わせるだけ
std::vector<Contour> offset_region(const std::vector<Contour>& region, float distance, BorderJoin join);

// 領域 a から領域 b を引いた輪郭
std::vector<Contour> subtract_region(const std::vector<Contour>& a, const std::vector<Contour>& b);

// build_borders() の作り置き。パラメーターを少しずつ変えて何度も作るとき (プラグインの調整中) に渡すと、
// 変わっていない縁は前回の結果を使い、変わった縁とその外側の縁だけ作り直す。
//   - 2D (外形・三角形分割・ベベルの 2D): 内側の外形・太さ・角・ベベルの形/幅/段数が同じなら使い回す
//   - 3D (押し出し・見える輪・溝の壁): 2D に加えて厚み・奥ずらし・ベベルの深さ・内側の z が同じなら使い回す
// 比べるのは値そのもの (輪郭は全点) なので、結果は作り置きなしと同じ
struct BorderBuildCache {
    struct Layer {
        bool has_2d = false;
        std::vector<Contour> inner;  // この縁の土台にした外形
        float from_base = -1.0f;     // 文字の外形から直接広げた量 (丸い角の縁)。内側の外形から広げたなら負
        BorderLayerParams params;
        float smooth_angle_deg = 0.0f;
        std::vector<Contour> footprint;
        FlatShape shape;
        BevelShape bevel;
        // 見える輪 (外形 - 内側の外形) の三角形分割 (0 = 外形、1 = ベベルの内側の面)。z によらない
        bool has_ring[2] = {false, false};
        FlatShape ring[2];
        // 側面の段: 外形を段の高さだけ広げた (縮めた) 輪郭と、外形との間の輪の三角形分割。z によらない
        bool has_step = false;
        float step_height = 0.0f;
        std::vector<Contour> step_contours;
        FlatShape step_ring;
        bool has_3d = false;
        float base_depth = 0.0f;
        ExtrudeZ inner_z;
        BorderLayerMesh result;
    };
    bool has_base = false;
    std::vector<Contour> base_boundaries;
    std::vector<Contour> merged;  // base_boundaries を合わせた外形
    std::vector<Layer> layers;    // 縁の番号 - 1 ごと
    // 直近の build_borders() で作り直した数 (テスト・ログ用)
    int rebuilt_2d = 0;
    int rebuilt_3d = 0;
};

// 縁を内側から順に作る。太さが kMinBorderWidth 未満の縁は飛ばす (layer の番号は詰めない)
// cache を渡すと、前回から変わっていない部分を使い回す (結果は渡さないときと同じ)
std::vector<BorderLayerMesh> build_borders(const BorderBase& base, const BorderParams& params,
                                           BorderBuildCache* cache = nullptr);

//---------------------------------------------------------------------
//	パーツごとの縁取り (3Dシーンの M2-84、文字分解)
//---------------------------------------------------------------------
// 1 文字をパーツに分けて動かすとき、縁もパーツごとに全部の幅で作る。隣のパーツの縁は重なるので、
//   1. 重なる相手どうしは、縁の奥行きをずらす (step)。同じ奥行きの面どうしがちらつかない
//   2. 隣のパーツの文字 (縁 2 からは、隣の 1 つ内側の縁) の所は、縁の前面をそのベベルの裾より奥へ下げる (受け皿)。
//      下げないと、こちらの縁が隣のベベルの角を隠し、分ける前と違う絵になる
// どちらも形に入れておくので、動き出すときに縁の見え方は変わらない
struct PieceBorderMesh {
    std::vector<BorderLayerMesh> layers;  // 縁ごと。奥行きのずれは入っていない
    int step = 0;                         // 奥へずらす段 (0〜)。重なる相手どうしは違う段
};
// 直前の結果。値 (全点) が同じなら作り直さない
struct PieceBorderCache {
    bool ready = false;
    std::vector<std::vector<Contour>> pieces;
    ExtrudeZ z;
    BorderParams params;
    std::vector<PieceBorderMesh> result;
};
// 1 段のずれ (px)。隣の文字のパーツとも違う奥行きになるように、偶数番目の文字は 0・1.5・2.5…、奇数番目の文字は 1・2・3… 段
// (段 0 は、分けない文字の縁取りと同じ奥行き。kGlyphBorderParityGap)
inline constexpr float kPieceBorderGap = 0.25f;
constexpr int piece_border_step(int step, bool odd_letter) {
    return odd_letter ? step * 2 + 2 : (step == 0 ? 0 : step * 2 + 1);
}  // 半段ずつの番号
constexpr float piece_border_shift(int half_steps) { return kPieceBorderGap * 0.5f * static_cast<float>(half_steps); }
// 1 文字のパーツごとの輪郭 pieces から、段だけを決める (パーツずつに分けるとき)
std::vector<int> piece_border_steps(const std::vector<std::vector<Contour>>& pieces, const std::vector<BorderLayerParams>& layers);
// pieces: 1 文字のパーツごとの輪郭。戻り値は pieces と同じ並び
const std::vector<PieceBorderMesh>& build_piece_borders(const std::vector<std::vector<Contour>>& pieces, const ExtrudeZ& z,
                                                        const BorderParams& params, PieceBorderCache& cache);

// 輪郭の集まりが全点まで同じか
bool same_contours(const std::vector<Contour>& a, const std::vector<Contour>& b);

}  // namespace text3d
