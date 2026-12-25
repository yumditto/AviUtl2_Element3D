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

// ピボットのまわりに rs を掛けて、at へ置く
CopyMatrix copy_matrix(const Mat3& rs, const Vec3& pivot, const Vec3& at) { return to_copy(text3d::make_transform(rs, at - rs * pivot)); }

std::string request_key(const CopyRequest& r) {
    std::string k;
    const ScatterSettings& s = r.settings;
    append_raw(k, static_cast<int>(s.area));
    append_raw(k, r.eps);
    append_mat(k, r.to);
    append_ops(k, r.ops);
    append_settings_key(k, s, r.pivot);
    if (r.surface) {
        append_surface_key(k, s, *r.surface);
        append_mat(k, r.surface->carry.value_or(Mat4{}));
    }
    return k;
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

void scatter_detail::append_settings_key(std::string& k, const ScatterSettings& s, const Vec3& pivot) {
    append_raw(k, scatter_target(s));  // 数・密度のどちらで決めたかは問わない
    append_raw(k, s.seed);
    if (!s.on_surface()) append_vec(k, s.size);
    for (const Vec3& v : {s.rotation, s.rotation_random, pivot}) append_vec(k, v);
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

int scatter_target(const ScatterSettings& s) {
    const double n = s.by_density ? scatter_density_count(s) : static_cast<double>(finite_or(s.count, 0.0f));
    return static_cast<int>(std::clamp(std::floor(n + 0.5), 0.0, static_cast<double>(kMaxCopies)));
}

std::vector<CopyMatrix> scatter_matrices(const ScatterSettings& s, const Vec3& pivot) {
    std::vector<CopyMatrix> out;
    if (s.on_surface()) return out;  // surface_matrices で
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
        out.push_back(copy_matrix(scaled(vary.rotation(i) * base, vary.scale(i)), pivot, pivot + at));
    }
    return out;
}

void deform_copies(std::span<CopyMatrix> copies, std::span<const DeformOp> ops, const Vec3& pivot, float eps) {
    if (ops.empty()) return;
    const float e = std::max(eps, 1e-3f), inv = 0.5f / e;
    for (CopyMatrix& c : copies) {
        const Vec3 at = copy_point(c, pivot);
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
        Mat3 rs;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) rs.m[i][j] = c.m[i][j];
        }
        c = copy_matrix(turn * rs, pivot, deform_point(ops, at));
    }
}

namespace {

// 最近作った並び。エディタの視点・サムネイル・本番の描画・当たり判定が同じものを使うので、覚えておく
template <class Make>
std::shared_ptr<const CopyList> recent_list(std::string key, Make&& make) {
    static Recent<std::shared_ptr<const CopyList>> recent(32);
    if (const auto found = recent.find(key)) return *found;
    auto list = std::make_shared<CopyList>();
    static std::atomic<std::uint64_t> last_serial{0};
    list->serial = ++last_serial;
    make(list->items);
    recent.put(std::move(key), list);
    return list;
}

}  // namespace

std::shared_ptr<const CopyList> make_copies(const CopyRequest& r) {
    return recent_list("S" + request_key(r), [&](std::vector<CopyMatrix>& items) {
        const std::optional<Mat4> from = inverse_transform(r.to);
        if (!from) return;  // 拡大率 0: 見えない
        Vec3 pivot = r.pivot;
        if (r.surface) {
            items = carried_surface_matrices(r.settings, *r.surface, r.pivot, &pivot);
        } else {
            items = scatter_matrices(r.settings, r.pivot);
        }
        deform_copies(items, r.ops, pivot, r.eps);
        for (CopyMatrix& c : items) c = to_copy(*from * to_mat4(c) * r.to);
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
