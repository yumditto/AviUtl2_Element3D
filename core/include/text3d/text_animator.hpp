#pragma once
// 3Dテキスト コア: 文字ごとのアニメーション (テキストアニメーター)
//
// 文字・単語・行などの「単位」に順番を付け、全体の進み具合 (progress, 0〜1) から単位ごとの重み (0〜1) を出し、
// 重みに応じて文字ごとの位置・回転・拡大・不透明度を変える。After Effects のテキストアニメーターや
// AviUtl のテキストアニメーションスクリプトと同じ考え方で、変形は本物の 3D (メッシュの頂点) にかける。
//
//   単位の順番 (rank) と重なり (overlap) から、単位 i が動く区間 [start_i, start_i + d] を決める:
//     d = 1 / (1 + (n - 1) * (1 - overlap))、start_i = rank_i * d * (1 - overlap)
//   overlap = 1 なら全単位が同時、0 なら前の単位が終わってから次が動く。
//   区間の中の進み具合をカーブ (easing) にかけ、
//     登場 (In):  重み = 1 - カーブ(t)  (最初は変形した状態、最後は元の位置)
//     退場 (Out): 重み = カーブ(t)       (最初は元の位置、最後は変形した状態)
//
// 時間 → progress の変換 (開始のずれ・長さ) はプラグイン側で行う。
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string_view>
#include <vector>

#include "text3d/math.hpp"
#include "text3d/mesh.hpp"
#include "text3d/pieces.hpp"
#include "text3d/text_part.hpp"

namespace text3d {

// 動かす単位
enum class AnimUnit : std::uint8_t {
    Characters = 0,               // 文字 (空白も 1 文字に数える)
    CharactersExcludingSpaces = 1,  // 空白を除いた文字
    Words = 2,                    // 単語 (空白・改行で区切る)
    Lines = 3,                    // 行
    Whole = 4,                    // 全体をまとめて
};

// 単位が動く順番
enum class AnimOrder : std::uint8_t {
    Forward = 0,    // 先頭から
    Reverse = 1,    // 末尾から
    Random = 2,     // ランダム (seed で決まる)
    CenterOut = 3,  // 真ん中から外へ
    OutsideIn = 4,  // 外から真ん中へ
};

enum class AnimDirection : std::uint8_t {
    In = 0,   // 登場: 変形した状態 → 元の位置
    Out = 1,  // 退場: 元の位置 → 変形した状態
};

// 区間の中の進み方
enum class Easing : std::uint8_t {
    Linear = 0,
    EaseIn = 1,      // 加速 (3次)
    EaseOut = 2,     // 減速 (3次)
    EaseInOut = 3,   // 加速して減速 (3次)
    BackOut = 4,     // 行き過ぎて戻る
    ElasticOut = 5,  // ばねのように揺れて止まる
    BounceOut = 6,   // 跳ねて止まる
    Custom = 7,      // 時間制御: TextAnimParams::custom_curve の折れ線 (トラックバーの移動の形を写したもの)
    Hold = 8,        // 止める: 終わりまで 0 のままで、終わりで 1 に切り替わる (3Dシーンのエディタの文字アニメ。ダイアログには出さない)
};

// 0〜1 の t をカーブにかける。0 → 0、1 → 1 (途中で 0〜1 を超えるカーブもある)
float apply_easing(Easing easing, float t);

// 重み 1 のときの変形 (重み 0 で元のまま)。回転・拡大は文字の中心 (+ pivot) を中心にかける
struct AnimTransform {
    Vec3 position{0.0f, 0.0f, 0.0f};      // 位置のずれ (px)
    Vec3 rotation_deg{0.0f, 0.0f, 0.0f};  // X→Y→Z の順の回転 (度)
    Vec3 scale{1.0f, 1.0f, 1.0f};         // 拡大率 (1 = 等倍)
    float opacity = 1.0f;                 // 不透明度 (1 = 不透明)
    Vec3 pivot{0.0f, 0.0f, 0.0f};         // 回転・拡大の中心を文字の中心からずらす量 (px)
};

struct TextAnimParams {
    AnimUnit unit = AnimUnit::Characters;
    AnimOrder order = AnimOrder::Forward;
    AnimDirection direction = AnimDirection::In;
    Easing easing = Easing::EaseOut;
    float overlap = 0.5f;  // 0〜1
    std::uint32_t seed = 1;
    AnimTransform transform;
    // Easing::Custom のときのカーブ: t = 0〜1 を等間隔に区切った点の値 (先頭 0、末尾 1 にそろえたもの)。
    // 2 点未満なら直線
    std::vector<float> custom_curve;
    PieceRule pieces;  // 文字分解 (M2-84)。オンなら、単位が文字のとき、文字のパーツを 1 単位に数える
};

// 区間の中の進み方 (Custom なら custom_curve を線形補間)
float apply_curve(const TextAnimParams& params, float t);

// 時間制御のカーブを作る: samples[i] = トラックバーの、オブジェクトの長さの i/(n-1) の位置の値。
// 先頭が 0、末尾が 1 になるようにそろえる (FlowType などと同じ)。先頭と末尾がほぼ同じ値なら空 (= 直線)
std::vector<float> normalize_custom_curve(const std::vector<float>& samples);

// 「時間」の符号で登場・退場を決める (テキストアニメーションスクリプト FlowType と同じ考え方)。
//   duration > 0: 登場。オブジェクトの始まり + offset から duration 秒で動き終わる
//   duration < 0: 退場。オブジェクトの終わり - offset で動き終わるよう、|duration| 秒前から動き始める
//   duration = 0: 動かさない
// 戻り値: 動かすなら true。direction と progress (0〜1) を返す
bool anim_progress_from_time(double duration, double offset, double time, double total_time, AnimDirection& direction,
                             float& progress);

// 単位の割り当て: text の各位置 (text_indices[k]) が何番目の単位か。count に単位の数を返す
std::vector<int> assign_anim_units(std::u32string_view text, const std::vector<std::size_t>& text_indices, AnimUnit unit,
                                   int& count);

// 単位ごとの順番 (rank)。rank[i] = 単位 i が何番目に動くか (0 から)
std::vector<int> anim_unit_ranks(int count, AnimOrder order, std::uint32_t seed);

// 文字列から分けた 1 文字 (TextMesh::part) の、単位 unit の番号と数。覚えていなければ count = 0
UnitPlace part_unit(const TextPart& part, AnimUnit unit);

// 文字列から分けた文字の、文字分解 (M2-84) のパーツの場所。分けたときに文字分解がオフで覚えていなければ、ほかの文字も自分と
// 同じ数のパーツとみなして決める。table は自分だけの表
PiecePlace part_pieces(const TextPart& part, const PieceTable& table);

// 単位の重み (0 = 元のまま、1 = 変形した状態)。progress は全体の進み具合 (0〜1、範囲外は端に止める)
float anim_unit_weight(int rank, int count, float progress, const TextAnimParams& params);

// 1 文字分の変形。v' = linear * (v - anchor) + anchor + offset
struct GlyphPose {
    Mat3 linear;      // 回転 × 拡大
    Mat3 normal;      // 法線用 (回転 × 拡大の逆数)。長さは描く側で 1 にそろえる
    Vec3 anchor;      // 回転・拡大の中心
    Vec3 offset;      // 位置のずれ
    float opacity = 1.0f;
    bool identity = true;  // 変形なし
};

// 文字分解 (M2-84) で数える単位か (単語・行・全体は変えない)
constexpr bool letter_unit(AnimUnit unit) { return unit == AnimUnit::Characters || unit == AnimUnit::CharactersExcludingSpaces; }

// 重み weight で transform を半分だけかけたような変形を作る。center は文字の中心
GlyphPose make_glyph_pose(const AnimTransform& transform, float weight, Vec3 center);

// 頂点に変形をかける (位置と法線)
void apply_glyph_pose(TriangleList& tris, const GlyphPose& pose);

struct TextMesh;

// 文字ごとに変形をかけた三角形 (concat_triangles() と同じ並び)。text は build_text_mesh() に渡した文字列。
// 全文字でつながった縁取り (TextMesh::borders) は動かさない (文字と一緒に動かすなら borders_per_glyph で作る)。
// opacities を渡すと、文字ごとの不透明度 (mesh.glyphs と同じ並び) を入れる
TriangleList animate_text_mesh(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                               float progress, std::vector<float>* opacities = nullptr);

// 不透明度がこれ以下の文字は描かない / これ以上 (1 - kOpacityEpsilon) は不透明として描く
inline constexpr float kOpacityEpsilon = 1.0f / 512.0f;

// 半透明の文字 1 つ分 (AnimatedTextMesh::triangles の中の範囲)
struct TranslucentGlyph {
    std::size_t first = 0;  // 先頭の頂点の位置
    std::size_t count = 0;  // 頂点の数 (3 の倍数)
    float opacity = 1.0f;
    Vec3 center;            // 動かした後の文字の中心 (描く側で奥から順に並べるため)
};

// 描くための並び: 先頭から opaque_count 個の頂点は不透明 (文字と、全文字でつながった縁取り)。
// その後ろに半透明の文字が 1 文字ずつ続く。不透明度がほぼ 0 の文字は入れない。
// 半透明の文字は、描く側で奥から順に「深度だけ書く → 同じ深度の所だけ色を重ねる」とすると、
// 文字の裏側 (自分の奥の面) が透けて見えず、文字全体が 1 枚の板のように薄くなる
struct AnimatedTextMesh {
    TriangleList triangles;
    std::size_t opaque_count = 0;
    std::vector<TranslucentGlyph> translucent;
};

AnimatedTextMesh animate_text_mesh_layered(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                                           float progress);

//---------------------------------------------------------------------
//	重ね掛けとディレイ (3Dシーンで追加)
//---------------------------------------------------------------------
// 文字ごとの変形 (mesh.glyphs と同じ並び)。単位「全体」は文字列 (縁取りを除く) の中心で回す
std::vector<GlyphPose> text_glyph_poses(const TextMesh& mesh, std::u32string_view text, const TextAnimParams& params,
                                        float progress);

// ディレイ: キーで作った動き (transform_at) を、単位の順番 rank ごとに rank * delay 秒遅らせてかける
struct DelayAnimParams {
    AnimUnit unit = AnimUnit::CharactersExcludingSpaces;
    AnimOrder order = AnimOrder::Forward;
    std::uint32_t seed = 1;
    float delay = 0.05f;  // 1 単位ごとの遅れ (秒)。負なら後ろの単位ほど先に動く
    PieceRule pieces;     // 文字分解 (M2-84)
};
// transform_at(t) は時刻 t の変形 (そのままかける。拡大率・不透明度も値そのもの)
std::vector<GlyphPose> delay_glyph_poses(const TextMesh& mesh, std::u32string_view text, const DelayAnimParams& params,
                                         double time, const std::function<AnimTransform(double)>& transform_at);

// 単位の順番 rank ごとの変形 (transform_of_rank(rank)、そのままかける) の文字ごとの変形
std::vector<GlyphPose> ranked_glyph_poses(const TextMesh& mesh, std::u32string_view text, AnimUnit unit, AnimOrder order,
                                          std::uint32_t seed, const std::function<AnimTransform(int)>& transform_of_rank,
                                          const PieceRule& pieces = {});

// 文字を弧 (円) に沿って並べる。文字列の中心 (+ pivot) を通り、文字列の幅を bend_deg の角度に曲げる。
// 文字は形を変えず、文字ごとに弧の上へ動かす (align なら弧の向きに回す)
struct ArcParams {
    float bend_deg = 0.0f;       // 文字列の幅で曲げる角度。0 でまっすぐ、360 で 1 周。負なら逆へ
    float direction_deg = 0.0f;  // 曲げる向き (X 軸まわり): 0 = 両端が奥へ (円柱)、90 = 下へ (虹の形)、-90 = 上へ、180 = 手前へ
    float rotate_deg = 0.0f;     // 弧に沿って文字を送る角度
    bool align = true;           // 文字の向きを弧に合わせる
    Vec3 pivot{0.0f, 0.0f, 0.0f};  // 弧の中心 (曲がらない所) を文字列の中心からずらす
};
// 曲げなし (bend_deg がほぼ 0) なら変形なし。曲げなしでも rotate_deg は効かない (送る角度なので)
bool arc_at_rest(const ArcParams& params);
std::vector<GlyphPose> arc_glyph_poses(const TextMesh& mesh, const ArcParams& params);

// ゆらぎ用のなめらかな乱数 (-1〜1)。t が 1 増えるごとに新しい値へなめらかに移る (値ノイズ、5 次のつなぎ)。
// seed・index (文字の番号)・channel (x/y/z など) ごとに別の揺れ。同じ引数なら同じ値
float wiggle_noise(std::uint32_t seed, std::uint32_t index, std::uint32_t channel, double t);

// 範囲: 単位の並び (順番 rank / 単位の数) のうち、始まり〜終わりの所だけに変形をかける (After Effects の範囲セレクター)。
// 単位 i は [rank/count, (rank+1)/count] を占め、範囲との重なりや形で重み (0〜1) が決まる
enum class RangeShape : std::uint8_t {
    Square = 0,    // 四角: 範囲の中は 1 (端の単位は重なっている割合)
    RampUp = 1,    // 上り: 始まりで 0 → 終わりで 1、終わりより後ろは 1
    RampDown = 2,  // 下り: 始まりで 1 → 終わりで 0、始まりより前は 1
    Triangle = 3,  // 三角: 真ん中で 1、両端で 0
    Round = 4,     // 丸: 半円
    Smooth = 5,    // なめらか: 真ん中で 1、両端へなめらかに 0
};
inline constexpr int kRangeShapeCount = 6;

struct RangeSelector {
    AnimUnit unit = AnimUnit::CharactersExcludingSpaces;
    AnimOrder order = AnimOrder::Forward;
    std::uint32_t seed = 1;
    float start = 0.0f;   // 0〜1 (単位の並びの割合)。終わりより大きければ入れ替える
    float end = 1.0f;
    float offset = 0.0f;  // 始まりと終わりを一緒にずらす (0〜1 の外も可。外へ出た所は選ばれない)
    RangeShape shape = RangeShape::Square;
    AnimTransform transform;  // 重み 1 の所の変形
    PieceRule pieces;         // 文字分解 (M2-84)。1文字ごとに始めからのときの割合は、その文字のパーツの数で決める
};

// 順番 rank の単位の重み (0 = かけない、1 = transform をそのまま)。count は単位の数
float range_unit_weight(int rank, int count, const RangeSelector& range);
// どの単位も動かない (変形が元のまま・範囲が空)
bool range_at_rest(const RangeSelector& range);
// 文字ごとの変形 (mesh.glyphs と同じ並び)
std::vector<GlyphPose> range_glyph_poses(const TextMesh& mesh, std::u32string_view text, const RangeSelector& range);

// 変形を重み weight の分だけにした変形 (make_glyph_pose(t, weight) と make_glyph_pose(weighted_transform(t, weight), 1) は同じ)
AnimTransform weighted_transform(const AnimTransform& transform, float weight);

// first をかけたあとに then をかける変形。不透明度は掛け算
GlyphPose compose_glyph_pose(const GlyphPose& first, const GlyphPose& then);

// 変形 (mesh.glyphs と同じ並び) をかけた描く並び。whole_unit なら、つながった縁取りも poses[0] で動かす
// (単位がすべて「全体」のとき。どの文字も同じ変形)。poses の数が文字の数と違えば元の形
AnimatedTextMesh pose_text_mesh_layered(const TextMesh& mesh, const std::vector<GlyphPose>& poses, bool whole_unit);

}  // namespace text3d
