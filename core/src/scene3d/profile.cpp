// モデリングの 2D の形 (S6-1)。角の丸め・枠は Clipper2 の offset で作る:
//   角の丸め = 内へ r 縮めて外へ r 戻す (出た角が半径 r の円弧になる) → 外へ r 広げて内へ r 戻す (凹んだ角も)
//   枠 = 外の輪郭から、内へ太さだけ縮めた輪郭を引く
// Clipper2 のヘッダは MSVC の /W4 で C4702 (到達しないコード) を出すので、include の範囲だけ止める (bevel.cpp と同じ)
#ifdef _MSC_VER
#pragma warning(push, 0)
#pragma warning(disable : 4702)
#endif
#include <clipper2/clipper.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include "scene3d/profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace scene3d {

namespace {

using text3d::Contour;
using text3d::Vec2;

constexpr float kPi = 3.14159265358979f;
constexpr int kClipperPrecision = 3;  // 0.001px (border.cpp と同じ)
constexpr float kMinSize = 0.1f;
constexpr float kMaxSize = 100000.0f;

float sane_size(float v, float fallback) {
    if (!std::isfinite(v)) return fallback;
    return std::clamp(std::abs(v), kMinSize, kMaxSize);
}

float sane_nonneg(float v) { return std::isfinite(v) ? std::max(v, 0.0f) : 0.0f; }

// 半径 r の円を tolerance 以内のずれで折れ線にするときの分割数
int circle_segments(float r, float tolerance) {
    const float tol = std::clamp(tolerance, 0.001f, std::max(r, 0.001f));
    const float c = std::clamp(1.0f - tol / std::max(r, 1e-3f), -1.0f, 1.0f);
    const float step = std::acos(c);  // 1 区間の半分の角
    const int n = step > 1e-6f ? static_cast<int>(std::ceil(kPi / step)) : 1024;
    return std::clamp(n, 12, 1024);
}

Contour rectangle(float hw, float hh) { return {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}}; }

Contour ellipse(float hw, float hh, float tolerance) {
    const int n = circle_segments(std::max(hw, hh), tolerance);
    Contour c;
    c.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(n);
        c.push_back({hw * std::sin(a), -hh * std::cos(a)});  // 真上から時計回り
    }
    return c;
}

// 多角形 (inner < 0) か星 (inner = 内側の半径の割合)。頂点は外接円 (楕円) の上、最初が真上
Contour polygon(float hw, float hh, int sides, float inner) {
    const bool star = inner >= 0.0f;
    const int n = star ? sides * 2 : sides;
    Contour c;
    c.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        const float a = 2.0f * kPi * static_cast<float>(i) / static_cast<float>(n);
        const float k = star && (i % 2) ? inner : 1.0f;
        c.push_back({hw * k * std::sin(a), -hh * k * std::cos(a)});
    }
    return c;
}

// ハート: 2 つの山と下の先。単位の形 (幅 2 × 高さ 2 程度) の 3 次ベジェを折れ線にし、外接矩形を幅 × 高さに合わせる
Contour heart(float hw, float hh, float tolerance) {
    // (始点, 制御 1, 制御 2, 終点) の並び。上の谷 → 右の山 → 下の先 → 左の山 → 上の谷
    static const Vec2 kPts[] = {
        {0.0f, -0.55f},
        {0.12f, -0.95f}, {0.55f, -1.05f}, {0.82f, -0.88f},
        {1.12f, -0.68f}, {1.05f, -0.15f}, {0.72f, 0.22f},
        {0.45f, 0.52f}, {0.15f, 0.72f}, {0.0f, 1.0f},
        {-0.15f, 0.72f}, {-0.45f, 0.52f}, {-0.72f, 0.22f},
        {-1.05f, -0.15f}, {-1.12f, -0.68f}, {-0.82f, -0.88f},
        {-0.55f, -1.05f}, {-0.12f, -0.95f}, {0.0f, -0.55f},
    };
    constexpr std::size_t kCount = sizeof(kPts) / sizeof(kPts[0]);
    const float s = std::max(hw, hh);  // 分割数を決める大きさ
    Contour c;
    for (std::size_t i = 0; i + 3 < kCount; i += 3) {
        const Vec2 p0 = kPts[i] * s, c1 = kPts[i + 1] * s, c2 = kPts[i + 2] * s, p1 = kPts[i + 3] * s;
        const int n = text3d::cubic_segments(p0, c1, c2, p1, tolerance);
        for (int k = 0; k < n; ++k) {  // 終点は次の区間の始点 (最後は最初の点) なので入れない
            const float t = static_cast<float>(k) / static_cast<float>(n);
            const float u = 1.0f - t;
            c.push_back(p0 * (u * u * u) + c1 * (3.0f * u * u * t) + c2 * (3.0f * u * t * t) + p1 * (t * t * t));
        }
    }
    // 外接矩形を幅 × 高さに合わせ、中心を原点へ
    Vec2 lo{1e30f, 1e30f}, hi{-1e30f, -1e30f};
    for (const Vec2& p : c) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    const Vec2 mid = (lo + hi) * 0.5f;
    const float sx = 2.0f * hw / std::max(hi.x - lo.x, 1e-6f), sy = 2.0f * hh / std::max(hi.y - lo.y, 1e-6f);
    for (Vec2& p : c) p = {(p.x - mid.x) * sx, (p.y - mid.y) * sy};
    return c;
}

Clipper2Lib::PathsD to_paths(const Contour& c) {
    Clipper2Lib::PathD p;
    p.reserve(c.size());
    for (const Vec2& v : c) p.emplace_back(v.x, v.y);
    return {p};
}

}  // namespace

bool profile_uses_sides(ProfileKind kind) { return kind == ProfileKind::Polygon || kind == ProfileKind::Star; }
bool profile_uses_inner(ProfileKind kind) { return kind == ProfileKind::Star; }
bool profile_uses_corner(ProfileKind kind) { return kind != ProfileKind::Ellipse; }

text3d::Outline build_profile_outline(const ProfileParams& params, float tolerance) {
    using namespace Clipper2Lib;
    const float hw = sane_size(params.width, 240.0f) * 0.5f;
    const float hh = sane_size(params.height, 240.0f) * 0.5f;
    const float tol = std::isfinite(tolerance) ? std::clamp(tolerance, 0.01f, 10.0f) : 0.1f;
    const int sides = std::clamp(params.sides, kMinProfileSides, kMaxProfileSides);
    Contour base;
    switch (params.kind) {
        case ProfileKind::Rectangle: base = rectangle(hw, hh); break;
        case ProfileKind::Ellipse: base = ellipse(hw, hh, tol); break;
        case ProfileKind::Polygon: base = polygon(hw, hh, sides, -1.0f); break;
        case ProfileKind::Star: {
            const float inner = std::isfinite(params.inner) ? std::clamp(params.inner, 1.0f, 100.0f) : 45.0f;
            base = polygon(hw, hh, sides, inner / 100.0f);
            break;
        }
        case ProfileKind::Heart: base = heart(hw, hh, tol); break;
    }
    PathsD region = to_paths(base);
    const double arc = static_cast<double>(tol);
    // 角の丸め (半径は形の短い方の半分まで)
    // (ちょうど半分だと内へ縮めたときに消えるので、ほんの少し小さくする)
    const float corner =
        profile_uses_corner(params.kind) ? std::min(sane_nonneg(params.corner), std::min(hw, hh) * 0.999f) : 0.0f;
    if (corner > 0.0f) {
        const double r = static_cast<double>(corner);
        PathsD opened = InflatePaths(region, -r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
        if (!opened.empty()) {
            opened = InflatePaths(opened, r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
            PathsD closed = InflatePaths(opened, r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
            closed = InflatePaths(closed, -r, JoinType::Round, EndType::Polygon, 2.0, kClipperPrecision, arc);
            // offset は折れ線の点ごとに小さな円弧を足すので、曲線 (ハート・楕円) の点が増える。ずれの許容の半分で間引く
            if (!closed.empty()) region = SimplifyPaths(closed, arc * 0.5, true);
        }
    }
    // 枠: 内へ縮めた形を引く (角を丸めていれば内側の角も丸く、そうでなければとがったまま)
    const float frame = sane_nonneg(params.frame);
    if (frame > 0.0f) {
        const PathsD hole = InflatePaths(region, -static_cast<double>(frame), corner > 0.0f ? JoinType::Round : JoinType::Miter,
                                         EndType::Polygon, 8.0, kClipperPrecision, arc);
        if (!hole.empty()) {
            region = Difference(region, SimplifyPaths(hole, arc * 0.5, true), FillRule::NonZero, kClipperPrecision);
        }
    }
    text3d::Outline out;
    out.fill_rule = text3d::FillRule::NonZero;
    for (const PathD& p : region) {
        if (p.size() < 3) continue;
        Contour c;
        c.reserve(p.size());
        for (const PointD& q : p) c.push_back({static_cast<float>(q.x), static_cast<float>(q.y)});
        out.contours.push_back(std::move(c));
    }
    if (out.contours.empty()) out.contours.push_back(base);  // 丸め・枠で消えたときは元の形
    return out;
}

text3d::Vec2 profile_half_extent(const text3d::Outline& outline) {
    Vec2 h{0.0f, 0.0f};
    for (const Contour& c : outline.contours) {
        for (const Vec2& p : c) h = {std::max(h.x, std::abs(p.x)), std::max(h.y, std::abs(p.y))};
    }
    return h;
}

void append_profile_key(std::string& key, const ProfileParams& p) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "P%d|%.9g|%.9g|%d|%.9g|%.9g|%.9g|", static_cast<int>(p.kind),
                  static_cast<double>(p.width), static_cast<double>(p.height), profile_uses_sides(p.kind) ? p.sides : 0,
                  static_cast<double>(profile_uses_inner(p.kind) ? p.inner : 0.0f),
                  static_cast<double>(profile_uses_corner(p.kind) ? p.corner : 0.0f), static_cast<double>(p.frame));
    key += buf;
}

}  // namespace scene3d
