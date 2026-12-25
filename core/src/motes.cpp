#include "text3d/motes.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

#include "text3d/parallel.hpp"
#include "text3d/surface_pattern.hpp"

namespace text3d {

namespace {
constexpr float kPi = 3.14159265358979f;
constexpr float kMinEdge = 0.02f;      // 縁のぼかしが 0 でも、回り込む粒が急に消えないように
constexpr float kSeen = 1.0f / 1024.0f;  // これより薄い粒は描かない
constexpr std::size_t kChunk = 1024;     // 1 つのスレッドがまとめて行う粒の数

// 乱数の使い道 (同じ粒でも別の値になるように)
enum Use : int { kPlaceX, kPlaceY, kPlaceZ, kSize, kSpeed, kTwinkle, kTwinkleSpeed, kSway };

// ゆらぎ (-1〜1)。速さの違う 2 つの波を足す
float wave(float phase, float a, float b) {
    return 0.65f * std::sin(phase * (0.7f + 0.6f * a) + 2.0f * kPi * b) + 0.35f * std::sin(phase * (1.4f + 0.9f * b) + 2.0f * kPi * a);
}

// 範囲の形が、それを囲む箱の中で占める割合
float box_share(VolumeShape shape) {
    return shape == VolumeShape::Sphere ? kPi / 6.0f : shape == VolumeShape::Cylinder ? kPi / 4.0f : 1.0f;
}
}  // namespace

std::vector<Mote> make_motes(const MotesParams& m) {
    const int wanted = std::clamp(m.count, 0, kMaxMotes);
    // 箱の中に散らして、形の外の粒は消す。その分だけ多く作って、範囲の中の数をそろえる
    const auto total = static_cast<std::size_t>(std::lround(static_cast<float>(wanted) / box_share(m.shape)));
    std::vector<Mote> all(total);
    VolumeParams body;
    body.shape = m.shape;
    body.half = m.half;
    body.edge = std::max(m.edge, kMinEdge);
    const auto one = [&](std::size_t index) {
        Mote& o = all[index];
        const auto random = [&](int use) { return pattern_hash(static_cast<int>(index), use, m.seed); };
        const float speed = 1.0f + m.move_random * (2.0f * random(kSpeed) - 1.0f);
        const auto axis = [&](int i, float half, float moved) {
            float at = moved * speed;
            if (m.sway > 0.0f) at += m.sway * wave(m.sway_phase, random(kSway + 2 * i), random(kSway + 2 * i + 1));
            // 端まで行ったら反対側から入る
            const double u = static_cast<double>(random(kPlaceX + i)) + static_cast<double>(at) / (2.0 * static_cast<double>(half));
            return static_cast<float>(u - std::floor(u) - 0.5) * 2.0f * half;
        };
        o.position = {axis(0, m.half.x, m.moved.x), axis(1, m.half.y, m.moved.y), axis(2, m.half.z, m.moved.z)};
        o.size = m.size * std::max(1.0f + m.size_random * (2.0f * random(kSize) - 1.0f), 0.05f);
        o.alpha = m.opacity * volume_body(body, o.position);
        if (m.twinkle > 0.0f && o.alpha > 0.0f) {
            const float phase = m.twinkle_phase * (0.6f + 0.8f * random(kTwinkleSpeed)) + 2.0f * kPi * random(kTwinkle);
            o.alpha *= 1.0f - m.twinkle * (0.5f - 0.5f * std::sin(phase));
        }
    };
    parallel_for((total + kChunk - 1) / kChunk, [&](std::size_t chunk) {
        for (std::size_t i = chunk * kChunk; i < std::min((chunk + 1) * kChunk, total); ++i) one(i);
    });
    std::erase_if(all, [](const Mote& o) { return !(o.alpha >= kSeen); });
    return all;
}

void place_motes(const std::vector<Mote>& motes, const Mat4& world, const MoteView& view, std::uint32_t look, std::vector<MoteDot>& dots) {
    const auto row = [](const Mat4& m, int r) { return Vec3{m.m[r][0], m.m[r][1], m.m[r][2]}; };
    // 大きさは拡大率の平均
    const float scale = std::cbrt(std::abs(dot(row(world, 0), cross(row(world, 1), row(world, 2)))));
    // 奥行き 1 の所の長さ 1 が、画面の半分の何倍に写るか
    const float wide = length(row(view.view_proj, 0)), tall = length(row(view.view_proj, 1));
    const float px_x = 2.0f / std::max(view.width, 1.0f), px_y = 2.0f / std::max(view.height, 1.0f);
    for (const Mote& m : motes) {
        const Vec4 p = world * Vec4{m.position.x, m.position.y, m.position.z, 1.0f};
        const Vec4 c = view.view_proj * p;
        const float size = m.size * scale;
        if (!(c.w > 0.0f) || !(c.z >= 0.0f) || !(size > 0.0f)) continue;
        // 視点に近すぎる粒は、画面を覆う前に消す
        const float alpha = m.alpha * std::clamp((c.w / size - 2.0f) / 4.0f, 0.0f, 1.0f);
        if (alpha < kSeen) continue;
        const float blur = dof_coc(c.w, view.focus_z, view.dof);
        const float half = 0.5f * size, reach = blur + 1.0f;
        if (std::abs(c.x) > c.w * (1.0f + reach * px_x) + half * wide || std::abs(c.y) > c.w * (1.0f + reach * px_y) + half * tall) continue;
        dots.push_back({{p.x, p.y, p.z}, half, alpha, c.w, c.w < view.focus_z ? -blur : blur, look});
    }
}

void sort_motes(std::vector<MoteDot>& dots) {
    std::vector<std::pair<float, std::uint32_t>> order(dots.size());
    for (std::size_t i = 0; i < dots.size(); ++i) order[i] = {-dots[i].depth, static_cast<std::uint32_t>(i)};
    std::sort(order.begin(), order.end());
    std::vector<MoteDot> sorted;
    sorted.reserve(dots.size());
    for (const auto& [depth, i] : order) sorted.push_back(dots[i]);
    dots = std::move(sorted);
}

std::size_t air_before(std::span<const AirItem> items, std::size_t item_count, float depth) {
    const auto nearer = std::find_if(items.begin(), items.end(), [&](const AirItem& s) { return s.depth < depth; });
    return nearer == items.end() ? item_count : nearer->index;
}

std::vector<AirPass> air_passes(std::span<const AirVolume> volumes, std::span<const MoteDot> dots, std::span<const AirItem> items, std::size_t item_count) {
    std::vector<std::size_t> order(volumes.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        const AirVolume &x = volumes[a], &y = volumes[b];
        return x.before != y.before ? x.before < y.before : x.depth > y.depth;
    });
    std::vector<AirPass> out;
    std::size_t next = 0;
    const auto volumes_until = [&](std::size_t before, float depth) {  // 粒 (before・depth) より先に描く煙・雲
        for (; next < order.size(); ++next) {
            const AirVolume& v = volumes[order[next]];
            if (v.before > before || (v.before == before && v.depth < depth)) return;
            out.push_back({v.before, static_cast<int>(order[next])});
        }
    };
    for (std::size_t i = 0; i < dots.size(); ++i) {
        const std::size_t before = air_before(items, item_count, dots[i].depth);
        volumes_until(before, dots[i].depth);
        if (out.empty() || out.back().volume >= 0 || out.back().before != before) out.push_back({before, -1, static_cast<std::uint32_t>(i), 0});
        ++out.back().count;
    }
    for (; next < order.size(); ++next) out.push_back({volumes[order[next]].before, static_cast<int>(order[next])});
    return out;
}

}  // namespace text3d
