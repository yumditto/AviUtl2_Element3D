#include "text3d/outline.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace text3d {

namespace {

constexpr int kMaxSegments = 256;
// これより近い連続点は同じ点とみなす (px)
constexpr float kDuplicateEpsilon = 1e-4f;

bool is_finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

int segments_from_wang(float second_difference, float factor, float tolerance) {
    const float tol = std::max(tolerance, 1e-4f);
    if (!std::isfinite(second_difference)) return 1;
    const float n = std::ceil(std::sqrt(factor * second_difference / tol));
    if (!(n >= 1.0f)) return 1;
    return static_cast<int>(std::min(n, static_cast<float>(kMaxSegments)));
}

}  // namespace

float length(Vec2 a) { return std::sqrt(dot(a, a)); }

Contour remove_short_edges(const Contour& raw, float min_edge) {
    Contour c;
    c.reserve(raw.size());
    for (const auto& p : raw) {
        if (c.empty() || length(p - c.back()) >= min_edge) c.push_back(p);
    }
    while (c.size() > 1 && length(c.back() - c.front()) < min_edge) c.pop_back();
    return c;
}

Contour remove_collinear_points(const Contour& raw, float sin_epsilon) {
    Contour c = raw;
    bool changed = true;
    while (changed && c.size() > 3) {
        changed = false;
        Contour kept;
        kept.reserve(c.size());
        const size_t n = c.size();
        for (size_t i = 0; i < n; ++i) {
            const Vec2 prev = kept.empty() ? c[(i + n - 1) % n] : kept.back();
            const Vec2 cur = c[i];
            const Vec2 next = c[(i + 1) % n];
            const Vec2 a = cur - prev;
            const Vec2 b = next - cur;
            const float la = length(a);
            const float lb = length(b);
            const bool straight = la > 0.0f && lb > 0.0f && dot(a, b) > 0.0f &&
                                  std::abs(cross(a, b)) <= sin_epsilon * la * lb;
            if (straight && kept.size() + (n - i - 1) >= 3) {
                changed = true;
                continue;
            }
            kept.push_back(cur);
        }
        c = std::move(kept);
    }
    return c;
}

float signed_area(const Contour& c) {
    const size_t n = c.size();
    if (n < 3) return 0.0f;
    // 原点から遠い座標での桁落ちを避けるため、最初の点を基準にする
    double sum = 0.0;
    const Vec2 o = c[0];
    for (size_t i = 1; i + 1 < n; ++i) {
        sum += static_cast<double>(cross(c[i] - o, c[i + 1] - o));
    }
    return static_cast<float>(sum * 0.5);
}

int quad_segments(Vec2 p0, Vec2 control, Vec2 p1, float tolerance) {
    // 次数 n=2: 分割数 = sqrt(n(n-1)/8 * M / tol) = sqrt(M / (4 tol))
    const float m = length(p0 - control * 2.0f + p1);
    return segments_from_wang(m, 0.25f, tolerance);
}

int cubic_segments(Vec2 p0, Vec2 control1, Vec2 control2, Vec2 p1, float tolerance) {
    // 次数 n=3: 分割数 = sqrt(3/4 * M / tol)、M = 2階差分の最大長
    const float m = std::max(length(p0 - control1 * 2.0f + control2), length(control1 - control2 * 2.0f + p1));
    return segments_from_wang(m, 0.75f, tolerance);
}

OutlineBuilder::OutlineBuilder(float tolerance) : tolerance_(tolerance) {}

void OutlineBuilder::add_point(Vec2 p) {
    if (!is_finite(p)) return;
    if (!current_.empty() && length(p - current_.back()) <= kDuplicateEpsilon) return;
    current_.push_back(p);
}

void OutlineBuilder::move_to(Vec2 p) {
    close();
    pen_ = p;
    has_pen_ = true;
    add_point(p);
}

void OutlineBuilder::line_to(Vec2 p) {
    if (!has_pen_) move_to(pen_);
    add_point(p);
    pen_ = p;
}

void OutlineBuilder::quad_to(Vec2 control, Vec2 p) {
    if (!has_pen_) move_to(pen_);
    const Vec2 p0 = pen_;
    const int n = quad_segments(p0, control, p, tolerance_);
    for (int i = 1; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const float u = 1.0f - t;
        add_point(p0 * (u * u) + control * (2.0f * u * t) + p * (t * t));
    }
    pen_ = p;
}

void OutlineBuilder::cubic_to(Vec2 control1, Vec2 control2, Vec2 p) {
    if (!has_pen_) move_to(pen_);
    const Vec2 p0 = pen_;
    const int n = cubic_segments(p0, control1, control2, p, tolerance_);
    for (int i = 1; i <= n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const float u = 1.0f - t;
        add_point(p0 * (u * u * u) + control1 * (3.0f * u * u * t) + control2 * (3.0f * u * t * t) + p * (t * t * t));
    }
    pen_ = p;
}

void OutlineBuilder::close() {
    // 始点に戻ってきた終点は捨てる (輪郭は暗黙に閉じる)
    while (current_.size() > 1 && length(current_.back() - current_.front()) <= kDuplicateEpsilon) {
        current_.pop_back();
    }
    if (current_.size() >= 3) outline_.contours.push_back(std::move(current_));
    current_.clear();
    has_pen_ = false;
}

Outline OutlineBuilder::finish() {
    close();
    Outline result = std::move(outline_);
    outline_ = Outline{};
    return result;
}

//---------------------------------------------------------------------
//	CurveRecorder
//---------------------------------------------------------------------
void CurveRecorder::move_to(Vec2 p) {
    close();
    if (is_finite(p)) current_.push_back({p, {}, {}});
}

void CurveRecorder::line_to(Vec2 p) {
    if (!is_finite(p)) return;
    if (!current_.empty() && length(p - current_.back().p) <= kDuplicateEpsilon) return;
    current_.push_back({p, {}, {}});
}

void CurveRecorder::quad_to(Vec2 control, Vec2 p) {
    if (current_.empty()) return line_to(p);
    const Vec2 p0 = current_.back().p;
    cubic_to(p0 + (control - p0) * (2.0f / 3.0f), p + (control - p) * (2.0f / 3.0f), p);  // 同じ曲線の 3 次の形
}

void CurveRecorder::cubic_to(Vec2 control1, Vec2 control2, Vec2 p) {
    if (!is_finite(control1) || !is_finite(control2) || !is_finite(p)) return;
    if (current_.empty()) current_.push_back({p, {}, {}});
    BezierPoint& from = current_.back();
    if (length(control1 - from.p) + length(control2 - control1) + length(p - control2) <= kDuplicateEpsilon) return;
    from.out = control1 - from.p;
    current_.push_back({p, control2 - p, {}});
}

void CurveRecorder::close() {
    // 始点に戻ってきた終点は、始点に合わせる (入るハンドルは始点へ)
    if (current_.size() > 1 && length(current_.back().p - current_.front().p) <= kDuplicateEpsilon) {
        current_.front().in = current_.back().in;
        current_.pop_back();
    }
    if (current_.size() >= 2) contours_.push_back(std::move(current_));
    current_.clear();
}

std::vector<BezierContour> CurveRecorder::finish() {
    close();
    std::vector<BezierContour> out = std::move(contours_);
    contours_.clear();
    return out;
}

}  // namespace text3d
