#pragma once
// 散布 (M2-49・M2-50) で共通の部品 (core の中だけで使う): 番号ごとの乱数・間隔の升目・最近作ったものの作り置き
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scene3d/scatter.hpp"
#include "scene3d/scene.hpp"
#include "text3d/math.hpp"

namespace scene3d::scatter_detail {

// 写しの値の種類 (番号を変えると今までの並びが変わる。足すときは後ろへ)。表面に置くときは、
// kPosX = 面の上の場所 (面積の合計の何割目か)、kPosY・kPosZ = 三角形の中の場所
// kPick = グループの中のどれを置くか
enum Channel : std::uint32_t { kPosX, kPosY, kPosZ, kRotX, kRotY, kRotZ, kScale, kPick };

// 種・番号・値の種類 → 0 以上 1 未満 (PCG のかき混ぜ方。整数だけなので、どの CPU でも同じ)
inline std::uint32_t mix(std::uint32_t v) {
    v = v * 747796405u + 2891336453u;
    v = ((v >> ((v >> 28u) + 4u)) ^ v) * 277803737u;
    return (v >> 22u) ^ v;
}
inline float random01(int seed, std::uint32_t index, Channel channel) {
    const std::uint32_t h = mix(mix(mix(static_cast<std::uint32_t>(seed)) + index) + static_cast<std::uint32_t>(channel));
    return static_cast<float>(h >> 8u) * (1.0f / 16777216.0f);
}

inline float finite_or(float v, float other) { return std::isfinite(v) ? v : other; }
inline text3d::Vec3 finite_or(const text3d::Vec3& v, const text3d::Vec3& other) {
    return {finite_or(v.x, other.x), finite_or(v.y, other.y), finite_or(v.z, other.z)};
}

inline text3d::Mat3 scaled(text3d::Mat3 r, float s) {
    for (auto& row : r.m) {
        for (float& v : row) v *= s;
    }
    return r;
}

// 写しごとの回転 (±rotation_random) と拡大率 (scale_min〜scale_max)
class CopyVariation {
public:
    explicit CopyVariation(const ScatterSettings& s)
        : seed_(s.seed), spread_(finite_or(s.rotation_random, {})), lo_(std::max(finite_or(s.scale_min, 100.0f), 0.0f) / 100.0f),
          hi_(std::max(finite_or(s.scale_max, 100.0f), 0.0f) / 100.0f) {}
    text3d::Mat3 rotation(std::uint32_t i) const {
        const auto swing = [&](float range, Channel c) { return (random01(seed_, i, c) * 2.0f - 1.0f) * range; };
        return text3d::rotation_xyz(swing(spread_.x, kRotX), swing(spread_.y, kRotY), swing(spread_.z, kRotZ));
    }
    float scale(std::uint32_t i) const { return lo_ + (hi_ - lo_) * random01(seed_, i, kScale); }

private:
    int seed_;
    text3d::Vec3 spread_;
    float lo_, hi_;
};

// 間隔より近い所にもう写しがあるかを調べる升目。間隔が 0 なら何も調べない
class SpacingGrid {
public:
    explicit SpacingGrid(float spacing) : spacing_(std::max(finite_or(spacing, 0.0f), 0.0f)) {}
    // 近くに写しが無ければ置く
    bool add(const text3d::Vec3& p) {
        if (!(spacing_ > 0.0f)) return true;
        const std::int64_t x = cell(p.x), y = cell(p.y), z = cell(p.z);
        for (std::int64_t i = -1; i <= 1; ++i) {
            for (std::int64_t j = -1; j <= 1; ++j) {
                for (std::int64_t k = -1; k <= 1; ++k) {
                    const auto it = cells_.find(key(x + i, y + j, z + k));
                    if (it == cells_.end()) continue;
                    for (const text3d::Vec3& q : it->second) {
                        if (dot(p - q, p - q) < spacing_ * spacing_) return false;
                    }
                }
            }
        }
        cells_[key(x, y, z)].push_back(p);
        return true;
    }

private:
    std::int64_t cell(float v) const { return static_cast<std::int64_t>(std::floor(std::clamp(v / spacing_, -1.0e6f, 1.0e6f))); }
    static std::uint64_t key(std::int64_t x, std::int64_t y, std::int64_t z) {
        const auto part = [](std::int64_t v) { return static_cast<std::uint64_t>(v + (1 << 20)) & 0x1fffffu; };
        return part(x) | (part(y) << 21u) | (part(z) << 42u);
    }
    float spacing_;
    std::unordered_map<std::uint64_t, std::vector<text3d::Vec3>> cells_;
};
// 間隔のために続けてこの回数入らなければ、もう一杯とみなす
inline constexpr int kMaxMisses = 500;

// 鍵に値をそのまま足す
template <class T>
void append_raw(std::string& k, const T& v) {
    char b[sizeof v];
    std::memcpy(b, &v, sizeof v);
    k.append(b, sizeof v);
}
inline void append_vec(std::string& k, const text3d::Vec3& v) {
    for (const float f : {v.x, v.y, v.z}) append_raw(k, f);
}
inline void append_mat(std::string& k, const text3d::Mat4& m) {  // 上の 3 行
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) append_raw(k, m.m[i][j]);
    }
}
void append_ops(std::string& k, std::span<const DeformOp> ops);
void append_settings_key(std::string& k, const ScatterSettings& s);
// 置く座標での並びを決める値 (carry は入れない)
void append_surface_key(std::string& k, const ScatterSettings& s, const SurfaceRequest& r);

// 最近作ったもの。keep 個までと、それより多くても大きさの合計が budget を超えない間は覚えておく。どのスレッドからでも呼べる
template <class T>
class Recent {
public:
    explicit Recent(std::size_t keep, std::size_t budget = 0) : keep_(keep), budget_(budget) {}
    std::optional<T> find(const std::string& key) {
        const std::lock_guard lock(mutex_);
        const auto it = index_.find(key);
        if (it == index_.end()) return std::nullopt;
        list_.splice(list_.begin(), list_, it->second);
        return it->second->value;
    }
    void put(std::string key, const T& value, std::size_t size = 0) {
        const std::lock_guard lock(mutex_);
        if (index_.contains(key)) return;  // ほかのスレッドが先に作った
        list_.push_front({std::move(key), value, size});
        index_.emplace(list_.front().key, list_.begin());
        used_ += size;
        while (list_.size() > keep_ && (budget_ == 0 || used_ > budget_ || list_.size() > kMaxEntries)) {
            used_ -= list_.back().size;
            index_.erase(list_.back().key);
            list_.pop_back();
        }
    }

private:
    static constexpr std::size_t kMaxEntries = 4096;
    struct Entry {
        std::string key;
        T value;
        std::size_t size;
    };
    std::size_t keep_, budget_, used_ = 0;
    std::mutex mutex_;
    std::list<Entry> list_;  // 新しい順
    std::unordered_map<std::string_view, typename std::list<Entry>::iterator> index_;  // 鍵は list_ の中の文字列
};

// 親をたどる (scatter_surface.cpp)。値を変えた写しのオブジェクトも渡せるように、id で比べる。行列は px (モデルの見た目の大きさは掛けない)
const Object* parent_of(const Scene& scene, const Object& o, const SceneIds* ids);
bool is_inside(const Scene& scene, const Object& ancestor, const Object& o, const SceneIds* ids);  // o が ancestor の中 (自分は入れない)
text3d::Mat4 matrix_to(const Scene& scene, const Object& o, const Object* stop, const SceneIds* ids);  // o の座標 → 親 stop の座標 (null ならワールド)
text3d::Mat4 with_unit(text3d::Mat4 m, float s);  // 形の座標の大きさ (model_draw_scale) を先に掛ける
float draw_unit(const Object& o);                 // model_draw_scale。使えない値なら 1

}  // namespace scene3d::scatter_detail
