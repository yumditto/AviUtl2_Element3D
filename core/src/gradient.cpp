#include "text3d/gradient.hpp"

#include <algorithm>
#include <cmath>

namespace text3d {

std::uint32_t gradient_slot_mask(GradientTarget target) {
    switch (target) {
        case GradientTarget::TextWithSide: return 0x7u;
        case GradientTarget::TextSide: return 0x4u;
        case GradientTarget::AllWithSide: {
            std::uint32_t m = 0;
            for (int layer = 0; layer <= kEffectBorderLayers; ++layer) m |= 0x7u << (layer * 4);
            return m;
        }
        default: return 0x3u;
    }
}

void sort_gradient_stops(ColorGradient& g) {
    g.count = std::clamp(g.count, 0, kMaxGradientStops);
    for (int i = 0; i < g.count; ++i) {
        GradientStop& s = g.stops[static_cast<std::size_t>(i)];
        s.position = std::isfinite(s.position) ? std::clamp(s.position, 0.0f, 1.0f) : 0.0f;
    }
    std::stable_sort(g.stops.begin(), g.stops.begin() + g.count,
                     [](const GradientStop& a, const GradientStop& b) { return a.position < b.position; });
}

Vec2 gradient_direction(float angle_deg) {
    const float a = (std::isfinite(angle_deg) ? angle_deg : 0.0f) * 3.14159265358979f / 180.0f;
    return {std::sin(a), std::cos(a)};
}

void gradient_extent(Vec2 lo, Vec2 hi, Vec2 dir, float& min_out, float& max_out) {
    const float xs[2] = {lo.x * dir.x, hi.x * dir.x};
    const float ys[2] = {lo.y * dir.y, hi.y * dir.y};
    min_out = std::min(xs[0], xs[1]) + std::min(ys[0], ys[1]);
    max_out = std::max(xs[0], xs[1]) + std::max(ys[0], ys[1]);
}

float gradient_param(Vec2 p, Vec2 dir, float min_proj, float max_proj) {
    const float span = max_proj - min_proj;
    if (!(span > 1e-6f)) return 0.5f;
    return std::clamp((dot(p, dir) - min_proj) / span, 0.0f, 1.0f);
}

Vec3 sample_gradient(const ColorGradient& g, float t) {
    const int n = std::clamp(g.count, 0, kMaxGradientStops);
    if (n == 0) return {1.0f, 1.0f, 1.0f};
    const auto& s = g.stops;
    if (t <= s[0].position) return s[0].color;
    for (int i = 1; i < n; ++i) {
        const GradientStop& a = s[static_cast<std::size_t>(i - 1)];
        const GradientStop& b = s[static_cast<std::size_t>(i)];
        if (t <= b.position) {
            const float span = b.position - a.position;
            const float k = span > 1e-6f ? (t - a.position) / span : 1.0f;
            return a.color + (b.color - a.color) * k;
        }
    }
    return s[static_cast<std::size_t>(n - 1)].color;
}

void apply_gradient(const ColorGradient& g, int slot, Vec3 rest, Vec2 box_lo, Vec2 box_hi, PbrMaterial& m) {
    if (!g.enabled || g.count <= 0 || slot < 0 || slot >= kMeshMaterialSlots || ((g.slot_mask >> effect_slot(slot)) & 1u) == 0u) return;
    const Vec2 dir = gradient_direction(g.angle_deg);
    float lo = 0.0f, hi = 0.0f;
    gradient_extent(box_lo, box_hi, dir, lo, hi);
    const Vec3 c = sample_gradient(g, gradient_param({rest.x, rest.y}, dir, lo, hi));
    if (g.blend == GradientBlend::Replace) {
        m.base_color = c;
    } else {
        m.base_color = {m.base_color.x * c.x, m.base_color.y * c.y, m.base_color.z * c.z};
    }
}

namespace {

// グラデーションが何か色を付けるか
bool gradient_active(const ColorGradient& g) { return g.enabled && g.count > 0; }

}  // namespace

std::uint32_t border_gradient_slot_mask(int layer, GradientTarget target) {
    if (layer < 1 || layer > kEffectBorderLayers) return 0u;
    std::uint32_t faces = 0x3u;
    if (target == GradientTarget::TextWithSide || target == GradientTarget::AllWithSide) faces = 0x7u;
    if (target == GradientTarget::TextSide) faces = 0x4u;
    return faces << (layer * 4);
}

std::uint32_t text_gradient_mask(const GradientSet& s) {
    std::uint32_t own = 0;
    for (const ColorGradient& b : s.borders) {
        if (gradient_active(b)) own |= b.slot_mask;
    }
    return s.text.slot_mask & ~own;
}

void apply_gradients(const GradientSet& s, int slot, Vec3 rest, Vec2 text_lo, Vec2 text_hi, Vec2 border_lo,
                     Vec2 border_hi, PbrMaterial& m) {
    if (slot < 0 || slot >= kMeshMaterialSlots) return;
    slot = effect_slot(slot);  // 5 本目以降の縁取りは 4 本目と同じ
    const int layer = slot / 4;
    if (layer >= 1 && layer <= kEffectBorderLayers) {
        const ColorGradient& b = s.borders[static_cast<std::size_t>(layer - 1)];
        if (gradient_active(b) && ((b.slot_mask >> slot) & 1u) != 0u) {
            apply_gradient(b, slot, rest, border_lo, border_hi, m);
            const float glow = s.border_glow[static_cast<std::size_t>(layer - 1)];
            if (glow > 0.0f) {
                const Vec2 dir = gradient_direction(b.angle_deg);
                float lo = 0.0f, hi = 0.0f;
                gradient_extent(border_lo, border_hi, dir, lo, hi);
                const Vec3 c = sample_gradient(b, gradient_param({rest.x, rest.y}, dir, lo, hi));
                if (b.blend == GradientBlend::Replace) {
                    m.emission = c * glow;
                } else {
                    m.emission = {m.emission.x * c.x, m.emission.y * c.y, m.emission.z * c.z};
                }
            }
            return;
        }
    }
    ColorGradient t = s.text;
    t.slot_mask = text_gradient_mask(s);
    apply_gradient(t, slot, rest, text_lo, text_hi, m);
}

}  // namespace text3d
