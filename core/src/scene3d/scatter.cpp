#include "scene3d/scatter.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <utility>

#include "scatter_internal.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/scatter_surface.hpp"

namespace scene3d {

using namespace scatter_detail;
using text3d::Mat3;
using text3d::Mat4;
using text3d::to_copy;
using text3d::to_mat4;
using text3d::Vec3;

namespace {

constexpr float kTau = 6.28318530717958647692f;
constexpr float kDensityCell = 100.0f;  // 密度の 1 マス (px)

// 範囲の大きさ (0 以上)
Vec3 area_size(const ScatterSettings& s) {
    const Vec3 v = finite_or(s.size, {});
    return {std::max(v.x, 0.0f), std::max(v.y, 0.0f), std::max(v.z, 0.0f)};
}

// 範囲の真ん中からの場所
Vec3 place(const ScatterSettings& s, const Vec3& size, std::uint32_t index) {
    const float a = random01(s.seed, index, kPosX), b = random01(s.seed, index, kPosY), c = random01(s.seed, index, kPosZ);
    switch (s.area) {
    case ScatterArea::Box:
    case ScatterArea::Surface: break;
    case ScatterArea::Cylinder: {
        const float r = std::sqrt(a) * 0.5f, th = c * kTau;
        return {std::cos(th) * r * size.x, (b - 0.5f) * size.y, std::sin(th) * r * size.z};
    }
    case ScatterArea::Sphere: {
        const float r = std::cbrt(a) * 0.5f, th = c * kTau, y = 1.0f - 2.0f * b;
        const float flat = std::sqrt(std::max(1.0f - y * y, 0.0f));
        return {std::cos(th) * flat * r * size.x, y * r * size.y, std::sin(th) * flat * r * size.z};
    }
    }
    return {(a - 0.5f) * size.x, (b - 0.5f) * size.y, (c - 0.5f) * size.z};
}

}  // namespace

void scatter_detail::append_ops(std::string& k, std::span<const DeformOp> ops) {
    append_raw(k, ops.size());
    for (const DeformOp& op : ops) {
        append_raw(k, op.type);
        for (const Vec3& v : {op.axis, op.u, op.v, op.center}) append_vec(k, v);
        for (const float f : {op.lo, op.hi, op.base, op.length, op.amount, op.freq, op.phase}) append_raw(k, f);
    }
}

void scatter_detail::append_settings_key(std::string& k, const ScatterSettings& s) {
    append_raw(k, scatter_target(s));  // 数・密度のどちらで決めたかは問わない
    append_raw(k, s.seed);
    if (!s.on_surface()) {  // 表面に置くときの「回転」は、所でなく置く形の側に掛ける (SurfaceRequest::posed)
        append_vec(k, s.size);
        append_vec(k, s.rotation);
    }
    append_vec(k, s.rotation_random);
    for (const float f : {s.spacing, s.scale_min, s.scale_max}) append_raw(k, f);
}

const char* scatter_area_label(ScatterArea area) {
    switch (area) {
    case ScatterArea::Box: return "直方体";
    case ScatterArea::Cylinder: return "円柱";
    case ScatterArea::Sphere: return "球";
    case ScatterArea::Surface: return "オブジェクトの表面";
    }
    return "";
}

double scatter_density_count(const ScatterSettings& s) {
    if (s.on_surface()) return 0.0;
    const Vec3 size = area_size(s);
    double cells = 1.0;
    int thick = 0;
    for (const float v : {size.x, size.y, size.z}) {
        cells *= std::max(static_cast<double>(v) / kDensityCell, v > 0.0f ? 0.0 : 1.0);
        if (v > 0.0f) ++thick;
    }
    if (thick == 0) return 0.0;
    if (s.area == ScatterArea::Cylinder && size.x > 0.0f && size.z > 0.0f) cells *= 0.78539816;  // 円の面積 ÷ 囲む四角
    if (s.area == ScatterArea::Sphere) cells *= thick == 3 ? 0.52359878 : (thick == 2 ? 0.78539816 : 1.0);
    return cells * std::max(static_cast<double>(finite_or(s.density, 0.0f)), 0.0);
}

std::size_t preview_copy_count(float percent, std::size_t count) {
    const double part = std::clamp(static_cast<double>(finite_or(percent, 100.0f)), 0.0, 100.0) / 100.0;
    if (part >= 1.0 || count == 0) return count;
    return std::max<std::size_t>(static_cast<std::size_t>(std::ceil(static_cast<double>(count) * part - 1e-6)), 1);
}

int scatter_target(const ScatterSettings& s) {
    const double n = s.by_density ? scatter_density_count(s) : static_cast<double>(finite_or(s.count, 0.0f));
    return static_cast<int>(std::clamp(std::floor(n + 0.5), 0.0, static_cast<double>(kMaxCopies)));
}

namespace {

// 範囲の中の所
std::vector<CopySpot> area_spots(const ScatterSettings& s, const Vec3& center) {
    std::vector<CopySpot> out;
    const std::size_t want = static_cast<std::size_t>(scatter_target(s));
    out.reserve(want);
    const Vec3 size = area_size(s);
    const Vec3 turn = finite_or(s.rotation, {});
    const Mat3 base = text3d::rotation_xyz(turn.x, turn.y, turn.z);
    const CopyVariation vary(s);
    SpacingGrid grid(s.spacing);
    // 間隔に入らなかった番号は飛ばす (残った写しの回転・大きさは変わらない)
    int misses = 0;
    for (std::uint32_t i = 0; out.size() < want && misses < kMaxMisses; ++i) {
        const Vec3 at = place(s, size, i);
        if (!grid.add(at)) {
            ++misses;
            continue;
        }
        misses = 0;
        out.push_back({scaled(vary.rotation(i) * base, vary.scale(i)), center + at, i});
    }
    return out;
}

// 散布より後ろの変形で、所を動かす: 場所を移し、そこでの向きの変わり方に合わせて回し、体積の変わり方の分だけ拡大する
void deform_spots(std::vector<CopySpot>& spots, std::span<const DeformOp> ops, float eps) {
    if (ops.empty()) return;
    const float e = std::max(eps, 1e-3f), inv = 0.5f / e;
    for (CopySpot& c : spots) {
        const Vec3 at = c.at;
        const auto slope = [&](const Vec3& axis) { return (deform_point(ops, at + axis * e) - deform_point(ops, at - axis * e)) * inv; };
        const Vec3 dx = slope({1, 0, 0}), dy = slope({0, 1, 0}), dz = slope({0, 0, 1});
        // 縦の向きを合わせてから、横をそれに垂直にする (ゆがみは写しに掛けない)。大きさは体積の変わり方から
        const float volume = std::abs(dot(cross(dx, dy), dz));
        const float up = text3d::length(dy);
        const Vec3 y = up > 1e-6f ? dy * (1.0f / up) : Vec3{0, 1, 0};
        Vec3 x = dx - y * dot(dx, y);
        const float side = text3d::length(x);
        x = side > 1e-6f ? x * (1.0f / side) : text3d::normalize(cross(y, std::abs(y.z) < 0.9f ? Vec3{0, 0, 1} : Vec3{1, 0, 0}));
        const Vec3 z = cross(x, y);
        const float grow = std::cbrt(volume);
        Mat3 turn;
        const Vec3 cols[3] = {x, y, z};
        for (int j = 0; j < 3; ++j) {
            turn.m[0][j] = cols[j].x * grow;
            turn.m[1][j] = cols[j].y * grow;
            turn.m[2][j] = cols[j].z * grow;
        }
        c.turn = turn * c.turn;
        c.at = deform_point(ops, at);
    }
}

std::uint64_t next_serial() {
    static std::atomic<std::uint64_t> last{0};
    return ++last;
}

// 最近作った並び。エディタの視点・サムネイル・本番の描画・当たり判定が同じものを使うので、覚えておく。
// グループの散布は中の形の数だけ並びがあるので、合計 200 万個 (96 MB) までは多くても捨てない
template <class Make>
std::shared_ptr<const CopyList> recent_list(std::string key, Make&& make) {
    static Recent<std::shared_ptr<const CopyList>> recent(32, 2'000'000);
    if (const auto found = recent.find(key)) return *found;
    auto list = std::make_shared<CopyList>();
    list->serial = next_serial();
    make(list->items);
    recent.put(std::move(key), list, list->items.size());
    return list;
}

}  // namespace

std::shared_ptr<const SpotList> make_spots(const SpotRequest& r) {
    static Recent<std::shared_ptr<const SpotList>> recent(32);
    std::string key;
    append_raw(key, static_cast<int>(r.settings.area));
    append_raw(key, r.eps);
    append_vec(key, r.center);
    append_ops(key, r.ops);
    append_settings_key(key, r.settings);
    if (r.surface) {
        append_surface_key(key, r.settings, *r.surface);
        append_mat(key, r.surface->carry.value_or(Mat4{}));
    }
    if (const auto found = recent.find(key)) return *found;
    auto list = std::make_shared<SpotList>();
    list->serial = next_serial();
    if (r.settings.on_surface()) {
        if (r.surface) list->items = carried_surface_spots(r.settings, *r.surface);
    } else {
        list->items = area_spots(r.settings, r.center);
    }
    deform_spots(list->items, r.ops, r.eps);
    recent.put(std::move(key), list);
    return list;
}

std::shared_ptr<const CopyList> place_copies(const SpotList& spots, const CopyPlacement& p) {
    std::string key = "S";
    append_raw(key, spots.serial);
    append_mat(key, p.to);
    append_vec(key, p.anchor);
    for (const auto& row : p.posed.m) {
        for (const float v : row) append_raw(key, v);
    }
    for (const float v : {p.lowest, p.from, p.below}) append_raw(key, v);
    append_raw(key, p.seed);
    return recent_list(std::move(key), [&](std::vector<CopyMatrix>& items) {
        const std::optional<Mat4> back = inverse_transform(p.to);
        if (!back) return;  // 拡大率 0: 見えない
        const bool all = p.from <= 0.0f && p.below >= 1.0f;
        if (all) items.reserve(spots.items.size());
        for (const CopySpot& c : spots.items) {
            if (!all) {
                const float pick = random01(p.seed, c.number, kPick);
                if (pick < p.from || pick >= p.below) continue;
            }
            const Mat3 rs = c.turn * p.posed;
            const Vec3 at = c.at - c.turn * Vec3{0.0f, p.lowest, 0.0f} - rs * p.anchor;
            items.push_back(to_copy(*back * text3d::make_transform(rs, at) * p.to));
        }
    });
}

std::shared_ptr<const CopyList> nest_copies(const CopyList& outer, const CopyList& inner, std::size_t limit) {
    std::string key = "N";
    append_raw(key, outer.serial);
    append_raw(key, inner.serial);
    append_raw(key, limit);
    return recent_list(std::move(key), [&](std::vector<CopyMatrix>& items) {
        items.reserve(std::min(outer.items.size() * inner.items.size(), limit));
        for (const CopyMatrix& o : outer.items) {
            const Mat4 m = to_mat4(o);
            for (const CopyMatrix& i : inner.items) {
                if (items.size() >= limit) return;
                items.push_back(to_copy(m * to_mat4(i)));
            }
        }
    });
}

std::shared_ptr<const CopyList> first_copies(std::shared_ptr<const CopyList> copies, std::size_t count) {
    if (!copies || copies->items.size() <= count) return copies;
    std::string key = "F";
    append_raw(key, copies->serial);
    append_raw(key, count);
    return recent_list(std::move(key), [&](std::vector<CopyMatrix>& items) {
        items.assign(copies->items.begin(), copies->items.begin() + static_cast<std::ptrdiff_t>(count));
    });
}

}  // namespace scene3d
