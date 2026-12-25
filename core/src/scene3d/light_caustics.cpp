#include "scene3d/light_caustics.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace scene3d {

namespace {

using text3d::Bounds;
using text3d::Mat4;
using text3d::Vec2;
using text3d::Vec4;

constexpr float kInf = std::numeric_limits<float>::infinity();
constexpr float kWidest = 3.7f;     // 透視の画角の半分の上限 (tan 75°)
constexpr float kEdgeRoom = 1.12f;  // 絵の端は光を消していく (caustics.cpp の kFadeEdge) ので、その分だけ広く写す

std::array<Vec3, 8> corners(const Bounds& b) {
    std::array<Vec3, 8> c;
    for (std::size_t i = 0; i < c.size(); ++i) c[i] = {(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z};
    return c;
}

Vec3 xform(const Mat4& m, Vec3 p) {
    const Vec4 r = m * Vec4{p.x, p.y, p.z, 1.0f};
    return {r.x, r.y, r.z};
}

struct Rect {
    Vec2 lo{kInf, kInf}, hi{-kInf, -kInf};
    void add(Vec2 p) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    void add(const Rect& r) {
        add(r.lo);
        add(r.hi);
    }
    Rect grown(float d) const { return {{lo.x - d, lo.y - d}, {hi.x + d, hi.y + d}}; }
    Rect within(const Rect& r) const { return {{std::max(lo.x, r.lo.x), std::max(lo.y, r.lo.y)}, {std::min(hi.x, r.hi.x), std::min(hi.y, r.hi.y)}}; }
    bool empty() const { return !(lo.x < hi.x && lo.y < hi.y); }
};

// 物が動いたときに、絵の細かさが少しずつ変わらないように、広さを 2 の 1/8 乗きざみで切り上げる
Rect stepped(const Rect& r) {
    const auto side = [](float lo, float hi) {
        const float half = 0.5f * std::exp2(std::ceil(std::log2(std::max((hi - lo) * kEdgeRoom, 1e-6f)) * 8.0f) / 8.0f), at = (lo + hi) * 0.5f;
        return Vec2{at - half, at + half};
    };
    const Vec2 x = side(r.lo.x, r.hi.x), y = side(r.lo.y, r.hi.y);
    return {{x.x, y.x}, {x.y, y.y}};
}

// 外接直方体の 3 辺の真ん中の長さ。横に長い文字の列でも、曲がった光が届くのは文字の高さくらいまで
float middle_side(const Bounds& b) {
    std::array<float, 3> s{b.max.x - b.min.x, b.max.y - b.min.y, b.max.z - b.min.z};
    std::sort(s.begin(), s.end());
    return s[1];
}

bool contains(const Bounds& b, Vec3 p) {
    return p.x >= b.min.x && p.y >= b.min.y && p.z >= b.min.z && p.x <= b.max.x && p.y <= b.max.y && p.z <= b.max.z;
}

bool finite(const Bounds& b) { return std::isfinite(b.min.x + b.min.y + b.min.z + b.max.x + b.max.y + b.max.z); }

}  // namespace

CausticPlan plan_caustics(const LightRig& rig, const std::vector<ShadowItem>& items, const std::vector<bool>& glass, const ShadowPlan& shadows) {
    CausticPlan plan;
    plan.first.assign(rig.lights.size(), -1);
    std::vector<const ShadowItem*> crystals;
    float reach = 0.0f;  // 曲がった光を写す、クリスタルの外側の幅
    Bounds all{{kInf, kInf, kInf}, {-kInf, -kInf, -kInf}};
    for (std::size_t i = 0; i < items.size() && i < glass.size(); ++i) {
        const Bounds& b = items[i].bounds;
        if (!glass[i] || !items[i].casts || !finite(b)) continue;
        crystals.push_back(&items[i]);
        reach = std::max(reach, middle_side(b));
        all.min = {std::min(all.min.x, b.min.x), std::min(all.min.y, b.min.y), std::min(all.min.z, b.min.z)};
        all.max = {std::max(all.max.x, b.max.x), std::max(all.max.y, b.max.y), std::max(all.max.z, b.max.z)};
    }
    if (crystals.empty()) return plan;
    for (std::size_t li = 0; li < rig.lights.size() && li < shadows.first.size(); ++li) {
        const ShadeLight& l = rig.lights[li];
        if (shadows.first[li] < 0 || !(l.caustics > 0.0f)) continue;
        const bool ortho = l.type == LightType::Directional;
        const Vec3 center = (all.min + all.max) * 0.5f, toward = center - l.position;
        if (!ortho && (contains(all, l.position) || text3d::length(toward) < 1.0f)) continue;  // クリスタルに囲まれたライト
        const Mat4 view = ortho ? text3d::look_at({}, l.forward) : text3d::look_at(l.position, l.position + toward);
        // 絵の面での範囲と、奥行きの範囲。透視で、ライトの横や後ろへ回り込む物は画角いっぱい
        const auto footprint = [&](const Bounds& b, float& nearest) {
            Rect r;
            for (const Vec3& p : corners(b)) {
                const Vec3 v = xform(view, p);
                nearest = std::min(nearest, v.z);
                if (ortho) r.add(Vec2{v.x, v.y});
                else if (v.z <= 1e-3f * text3d::length(p - l.position)) r.add(Rect{{-kWidest, -kWidest}, {kWidest, kWidest}});
                else r.add(Vec2{v.x / v.z, v.y / v.z});
            }
            return r;
        };
        Rect lit, seen;
        float near_z = kInf, far_z = -kInf, front = kInf;
        for (const ShadowItem* it : crystals) lit.add(footprint(it->bounds, near_z));
        for (const ShadowItem& it : items) {
            if (!finite(it.bounds) || (!it.receives && !it.casts)) continue;
            if (it.receives) seen.add(footprint(it.bounds, front));
            for (const Vec3& p : corners(it.bounds)) {
                const float z = ortho ? xform(view, p).z : text3d::length(p - l.position);
                far_z = std::max(far_z, z);
                if (ortho && it.casts) near_z = std::min(near_z, z);
            }
        }
        if (!(far_z > near_z)) continue;
        float room = reach;
        if (ortho) {
            const float margin = std::max((far_z - near_z) * 0.01f, 1.0f);
            near_z -= margin;
            far_z += margin;
            room += std::min(l.source_radius * (far_z - near_z), reach);
        } else {
            far_z = far_z * 1.02f + 1.0f;
            near_z = std::max(near_z * 0.5f, std::max(1.0f, far_z * 0.0005f));
            room = (reach + std::min(l.source_radius, reach)) / std::max(text3d::length(toward) - 0.5f * text3d::length(all.max - all.min), 0.25f * text3d::length(toward));
        }
        Rect area = lit.grown(room).within(seen);
        if (area.empty()) area = lit;
        area.add(lit);
        area = stepped(area);
        if (!ortho) {
            const Rect whole{{-kWidest, -kWidest}, {kWidest, kWidest}};
            area = area.within(whole);
            lit = lit.within(whole);
        }
        if (area.empty() || lit.empty() || !(near_z < far_z)) continue;
        plan.first[li] = static_cast<int>(plan.frames.size());
        plan.frames.push_back(text3d::make_caustic_frame(view, l.position, ortho, area.lo, area.hi, lit.lo, lit.hi, near_z, far_z));
    }
    return plan;
}

}  // namespace scene3d
