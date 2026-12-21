#pragma once
// 3Dシーン core: モデリングの 2D の形 (押し出しの元。S6-1)
//
// 長方形・楕円・多角形・星・ハートを値で作り、角の丸め・枠 (中を抜く) をかけた平らな輪郭にする。
// 座標は文字と同じ x 右・y 下 (px)、形の中心が原点。
//   長方形・楕円・ハート: 幅 × 高さに収まる (外接矩形 = 幅 × 高さ)
//   多角形・星: 頂点が「幅 × 高さの楕円」(外接円) の上に乗る。最初の頂点が真上。回したときに形の中心で回るように、
//               外接矩形ではなく外接円の中心を原点にする (5 角形なら下側が少し短い)
// 角の丸め: 出た角も凹んだ角も、その半径の円弧にする (半径より細い所は丸く削れる)。
// 枠: 外の輪郭から内側へその太さだけ残し、中を抜く (額縁・リング)。0 なら中まで塗る。
// パス (S6-2): エディタで描いた 3 次ベジェの閉じた輪郭。座標はそのまま (px、原点も描いた所)。重なった所は穴 (偶奇)
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "text3d/outline.hpp"

namespace scene3d {

enum class ProfileKind : std::uint8_t { Rectangle, Ellipse, Polygon, Star, Heart, Path };
inline constexpr int kProfileKindCount = 6;

inline constexpr int kMinProfileSides = 3;
inline constexpr int kMaxProfileSides = 64;

// パスの点 (S6-2)。in / out = 入る・出るハンドル (位置からの差。0 ならその側は直線)。
// smooth = なめらかな点 (ハンドルを一直線に連動させる。編集の決まりで、形には使わない)
struct PathPoint {
    text3d::Vec2 p;
    text3d::Vec2 in;
    text3d::Vec2 out;
    bool smooth = false;
};
// 輪郭 1 つ。closed なら最後の点から最初の点へ閉じる。開いた輪郭 (closed = false) は回転体 (S6-3) の断面だけで使う
// (押し出しはいつも閉じて塗る)
struct PathContour {
    std::vector<PathPoint> points;
    bool closed = true;
};
using ProfilePath = std::vector<PathContour>;

// スイープ (S6-4) の断面の種類 (M2-7)。Path = 描いたパス、Circle = 半径の円 (パスを描かずに管を作る)
enum class SweepSectionKind { Path, Circle };
inline constexpr int kSweepSectionKindCount = 2;
inline constexpr int kMaxPathContours = 256;
inline constexpr int kMaxPathPoints = 4096;  // 輪郭 1 つの点の数

struct ProfileParams {
    ProfileKind kind = ProfileKind::Star;
    float width = 240.0f;
    float height = 240.0f;
    int sides = 5;         // 多角形の辺の数・星の角の数
    float inner = 45.0f;   // 星の内側の半径 (外側に対する %)
    float corner = 0.0f;   // 角の丸めの半径 (px)
    float frame = 0.0f;    // 枠の太さ (px)。0 なら中まで塗る
    ProfilePath path;      // パスのときだけ使う (幅・高さは使わない)
};

// その形で使う値か (エディタで使わない項目を薄くするため)
bool profile_uses_sides(ProfileKind kind);
bool profile_uses_inner(ProfileKind kind);
bool profile_uses_corner(ProfileKind kind);

bool profile_uses_size(ProfileKind kind);  // 幅・高さを使う (パスは描いた大きさのまま)

// 平らな輪郭 (外は時計回り、穴は反時計回り。塗りは NonZero)。tolerance: 曲線・円弧を折れ線にするときの最大のずれ (px)。
// 大きさが無い・値が壊れているときは、ある程度の大きさに直して作る (空は返さない)。
// パスだけは、面積のある輪郭が無ければ空を返す (点を全部消したとき)
text3d::Outline build_profile_outline(const ProfileParams& params, float tolerance);

//---------------------------------------------------------------------
// パス (S6-2)。エディタの操作も、ここで値だけで行う (テストできるように)
//---------------------------------------------------------------------
// パスを足したときの初めの形 (盾の形: 上の 2 つの角と、下へ丸く絞った先)
ProfilePath default_profile_path();

// 区間 segment (点 segment → 次の点。閉じた輪郭の最後は最初の点へ戻る) の t (0〜1) の位置
text3d::Vec2 path_segment_point(const PathContour& c, std::size_t segment, float t);
// 区間の数 (閉じた輪郭は点の数、開いた輪郭は点の数 - 1。点が 2 つ未満なら 0)
std::size_t path_segment_count(const PathContour& c);

// 輪郭 1 つを折れ線にする (S6-3)。閉じた輪郭は最初の点を繰り返さない。開いた輪郭は最初の点から最後の点まで
text3d::Contour flatten_path_contour(const PathContour& c, float tolerance);

// 曲線を折れ線にした輪郭 (塗りは EvenOdd。点が 2 つ未満の輪郭は入れない。開いた輪郭も閉じて塗る)
text3d::Outline flatten_profile_path(const ProfilePath& path, float tolerance);

// q に一番近い区間の上の点
struct PathHit {
    int contour = -1;
    int segment = -1;
    float t = 0.0f;
    float distance = std::numeric_limits<float>::infinity();
};
PathHit nearest_path_segment(const ProfilePath& path, text3d::Vec2 q);

// 区間を t で 2 つに分けて点を足す (形は変わらない)。足した点の番号 (segment + 1) を返す
std::size_t insert_path_point(PathContour& c, std::size_t segment, float t);

// なめらかな点にする (ハンドルが無ければ前後の点の向きから作る。開いた輪郭の端は片側だけ) / 角にする (ハンドルを消す)
void set_path_point_smooth(PathContour& c, std::size_t index, bool smooth);

// ハンドルを動かす (out: 出るハンドル)。なめらかな点なら反対のハンドルを一直線に (長さはそのまま)
void move_path_handle(PathPoint& p, bool out, text3d::Vec2 offset);

// パスの外接矩形 (点とハンドルではなく、曲線そのもの)。空なら false
bool path_bounds(const ProfilePath& path, text3d::Vec2& lo, text3d::Vec2& hi);

// 輪郭の、原点から一番遠い x・y (外接矩形を原点で対称にした半分の大きさ)
text3d::Vec2 profile_half_extent(const text3d::Outline& outline);

// 形の鍵に足す (値が同じなら同じ輪郭)
void append_profile_key(std::string& key, const ProfileParams& params);

}  // namespace scene3d
