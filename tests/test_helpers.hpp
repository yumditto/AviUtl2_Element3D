#pragma once
// テスト共通の補助関数
#include <doctest.h>

#include <cmath>
#include <map>
#include <tuple>

#include "text3d/mesh.hpp"
#include "text3d/outline.hpp"

namespace text3d::test {

// 正方形の輪郭 (y 下向きの画面で時計回り = 外側の規約)
inline Contour square(float x, float y, float size) {
    return {{x, y}, {x + size, y}, {x + size, y + size}, {x, y + size}};
}

inline Contour reversed(Contour c) { return Contour(c.rbegin(), c.rend()); }

// 全三角形の頂点順が規約どおり (winding_normal が頂点法線の逆向き) か
inline void check_triangle_winding(const TriangleList& t) {
    REQUIRE(t.size() % 3 == 0);
    for (size_t i = 0; i < t.size(); i += 3) {
        const Vec3 w = triangle_winding_normal(&t[i]);
        if (length(w) < 1e-6f) continue;
        const Vec3 n = t[i].normal + t[i + 1].normal + t[i + 2].normal;
        CHECK(dot(w, n) < 0.0f);
    }
}

// 閉じた多様体か: すべての有向辺に、逆向きの辺がちょうど1つ対応する
// (= 隙間・T字接合・向きの不一致が無い)
inline bool is_closed_manifold(const TriangleList& t) {
    using Key = std::tuple<float, float, float>;
    auto key = [](Vec3 p) { return Key{p.x, p.y, p.z}; };
    std::map<std::pair<Key, Key>, int> edges;
    for (size_t i = 0; i < t.size(); i += 3) {
        for (int k = 0; k < 3; ++k) {
            const Key a = key(t[i + static_cast<size_t>(k)].pos);
            const Key b = key(t[i + static_cast<size_t>((k + 1) % 3)].pos);
            ++edges[{a, b}];
        }
    }
    for (const auto& [e, count] : edges) {
        if (count != 1) return false;
        const auto it = edges.find({e.second, e.first});
        if (it == edges.end() || it->second != 1) return false;
    }
    return true;
}

// 符号付き体積。SDK の規約 (外から見て時計回り) の閉じたメッシュでは負になる
inline double signed_volume(const TriangleList& t) {
    double v = 0.0;
    for (size_t i = 0; i < t.size(); i += 3) {
        v += static_cast<double>(dot(t[i].pos, cross(t[i + 1].pos, t[i + 2].pos))) / 6.0;
    }
    return v;
}

inline double cap_area(const TriangleList& t, float z) {
    double a = 0.0;
    for (size_t i = 0; i < t.size(); i += 3) {
        if (std::abs(t[i].pos.z - z) > 1e-5f || std::abs(t[i].normal.z) < 0.5f) continue;
        const Vec3 w = triangle_winding_normal(&t[i]);
        a += static_cast<double>(length(w)) * 0.5;
    }
    return a;
}

}  // namespace text3d::test
