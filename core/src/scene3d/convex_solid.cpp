#include "scene3d/convex_solid.hpp"

#include <algorithm>
#include <cmath>

namespace scene3d {

double length(DVec3 a) { return std::sqrt(dot(a, a)); }

DVec3 normalize(DVec3 a) {
    const double len = length(a);
    return len > 0.0 ? a * (1.0 / len) : a;
}

ConvexSolid::ConvexSolid(DVec3 lo, DVec3 hi, double eps) : eps_(eps) {
    for (int i = 0; i < 8; ++i) verts.push_back({(i & 1) ? hi.x : lo.x, (i & 2) ? hi.y : lo.y, (i & 4) ? hi.z : lo.z});
    faces = {{-1, {-1, 0, 0}, {0, 4, 6, 2}}, {-1, {1, 0, 0}, {1, 3, 7, 5}},  {-1, {0, -1, 0}, {0, 1, 5, 4}},
             {-1, {0, 1, 0}, {2, 6, 7, 3}},  {-1, {0, 0, -1}, {0, 2, 3, 1}}, {-1, {0, 0, 1}, {4, 5, 7, 6}}};
}

void ConvexSolid::cut(DVec3 n, double d, int id) {
    dist_.assign(verts.size(), 0.0);
    bool outside = false;
    for (const Face& f : faces) {
        for (const int v : f.loop) {
            const auto i = static_cast<std::size_t>(v);
            const double s = dot(n, verts[i]) - d;
            dist_[i] = std::abs(s) <= eps_ ? 0.0 : s;
            outside = outside || dist_[i] > 0.0;
        }
    }
    if (!outside) return;
    // 辺の途中の新しい頂点。辺を挟む 2 つの面で同じ番号を使う (切る辺は少ないので順に探す)
    split_.clear();
    const auto between = [&](int a, int b) {
        const int lo = std::min(a, b), hi = std::max(a, b);
        for (const Split& s : split_) {
            if (s.a == lo && s.b == hi) return s.at;
        }
        // 向きによらず同じ点になるように、番号の小さい方から測る
        const DVec3 p = verts[static_cast<std::size_t>(lo)], q = verts[static_cast<std::size_t>(hi)];
        const double dp = dist_[static_cast<std::size_t>(lo)], dq = dist_[static_cast<std::size_t>(hi)];
        const int at = static_cast<int>(verts.size());
        verts.push_back(p + (q - p) * (dp / (dp - dq)));
        dist_.push_back(0.0);
        split_.push_back({lo, hi, at});
        return at;
    };
    const auto dist = [&](int v) { return dist_[static_cast<std::size_t>(v)]; };
    next_.assign(verts.size(), -1);  // 切り口の輪 (残った面の辺の逆向き)
    int first = -1;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < faces.size(); ++i) {
        Face& f = faces[i];
        bool in = false, out = false;
        for (const int v : f.loop) {
            in = in || dist(v) < 0.0;
            out = out || dist(v) > 0.0;
        }
        if (!in) continue;  // 平面の上の点だけが残った面は捨てる (切り口の面に入る)
        if (out) {
            loop_.clear();
            for (std::size_t j = 0; j < f.loop.size(); ++j) {
                const int a = f.loop[j], b = f.loop[j + 1 < f.loop.size() ? j + 1 : 0];
                const double da = dist(a), db = dist(b);
                if (da <= 0.0) loop_.push_back(a);
                if ((da < 0.0 && db > 0.0) || (da > 0.0 && db < 0.0)) loop_.push_back(between(a, b));
            }
            if (loop_.size() < 3) continue;
            f.loop.assign(loop_.begin(), loop_.end());
        }
        if (next_.size() < verts.size()) next_.resize(verts.size(), -1);
        for (std::size_t j = 0; j < f.loop.size(); ++j) {
            const int a = f.loop[j], b = f.loop[j + 1 < f.loop.size() ? j + 1 : 0];
            if (dist(a) != 0.0 || dist(b) != 0.0) continue;
            next_[static_cast<std::size_t>(b)] = a;
            if (first < 0) first = b;
        }
        if (kept != i) faces[kept] = std::move(f);
        ++kept;
    }
    faces.resize(kept);
    if (faces.empty() || first < 0) return;
    Face cap{id, n, {}};
    for (int v = first; v >= 0 && cap.loop.size() <= verts.size();) {
        cap.loop.push_back(v);
        v = next_[static_cast<std::size_t>(v)];
        if (v == first) break;
    }
    if (cap.loop.size() >= 3) faces.push_back(std::move(cap));
}

void ConvexSolid::cut(DVec3 a, DVec3 b, DVec3 c, DVec3 inside, int id) {
    DVec3 n = cross(b - a, c - a);
    const double area = length(n);
    if (!(area > 1e-9)) return;
    n = n * (1.0 / area);
    const double side = dot(n, inside - a);
    if (std::abs(side) <= eps_) return;
    if (side > 0.0) n = n * -1.0;
    cut(n, dot(n, a), id);
}

void ConvexSolid::update_normals() {
    for (Face& f : faces) {
        DVec3 n;
        const DVec3 o = verts[static_cast<std::size_t>(f.loop[0])];
        for (std::size_t i = 1; i + 1 < f.loop.size(); ++i) {
            n = n + cross(verts[static_cast<std::size_t>(f.loop[i])] - o, verts[static_cast<std::size_t>(f.loop[i + 1])] - o);
        }
        f.normal = normalize(n);
    }
}

void triangulate_convex(const std::vector<DVec3>& points, const std::vector<int>& loop, std::vector<int>& out) {
    std::vector<int> rest = loop;
    const auto at = [&](std::size_t i) { return points[static_cast<std::size_t>(rest[i])]; };
    while (rest.size() > 3) {
        // 一番細長くない角 (面積 ÷ 一番長い辺の 2 乗が最大) から切り取る
        std::size_t best = 0;
        double best_quality = -1.0;
        const std::size_t n = rest.size();
        for (std::size_t i = 0; i < n; ++i) {
            const DVec3 a = at((i + n - 1) % n), b = at(i), c = at((i + 1) % n);
            const DVec3 ab = b - a, bc = c - b, ca = a - c;
            const double longest = std::max({dot(ab, ab), dot(bc, bc), dot(ca, ca)});
            const double quality = longest > 0.0 ? length(cross(ab, bc)) / longest : 0.0;
            if (quality > best_quality) {
                best_quality = quality;
                best = i;
            }
        }
        out.push_back(rest[(best + n - 1) % n]);
        out.push_back(rest[best]);
        out.push_back(rest[(best + 1) % n]);
        rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(best));
    }
    if (rest.size() == 3) out.insert(out.end(), rest.begin(), rest.end());
}

}  // namespace scene3d
