#include "scene3d/hierarchy.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/object_edit.hpp"

namespace scene3d {

namespace {

constexpr int kMaxDepth = 64;
constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg = 180.0 / kPi;

// 親子の値を直す計算は double で行う (何度も親を変えても値がずれていかないように)
struct D4 {
    double m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

D4 mul(const D4& a, const D4& b) {
    D4 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    }
    return r;
}

D4 from_mat4(const text3d::Mat4& f) {
    D4 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) r.m[i][j] = f.m[i][j];
    }
    return r;
}

text3d::Mat4 to_mat4(const D4& d) {
    text3d::Mat4 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) r.m[i][j] = static_cast<float>(d.m[i][j]);
    }
    return r;
}

double fin(float v, double fallback) { return std::isfinite(v) ? static_cast<double>(v) : fallback; }

// transform_matrix と同じ (double)
D4 local_d(const Transform& t) {
    const double rx = fin(t.rotation.x, 0.0) / kDeg, ry = fin(t.rotation.y, 0.0) / kDeg, rz = fin(t.rotation.z, 0.0) / kDeg;
    const double cx = std::cos(rx), sx = std::sin(rx), cy = std::cos(ry), sy = std::sin(ry), cz = std::cos(rz),
                 sz = std::sin(rz);
    // R = Rz * Ry * Rx
    const double r[3][3] = {{cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx},
                            {sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx},
                            {-sy, cy * sx, cy * cx}};
    const double s[3] = {fin(t.scale.x, 1.0), fin(t.scale.y, 1.0), fin(t.scale.z, 1.0)};
    const bool pf = std::isfinite(t.pivot.x) && std::isfinite(t.pivot.y) && std::isfinite(t.pivot.z);
    const double p[3] = {pf ? t.pivot.x : 0.0, pf ? t.pivot.y : 0.0, pf ? t.pivot.z : 0.0};
    const double pos[3] = {fin(t.position.x, 0.0), fin(t.position.y, 0.0), fin(t.position.z, 0.0)};
    D4 m;
    for (int i = 0; i < 3; ++i) {
        double rp = 0.0;
        for (int j = 0; j < 3; ++j) {
            m.m[i][j] = r[i][j] * s[j];
            rp += m.m[i][j] * p[j];
        }
        m.m[i][3] = pos[i] - rp;
    }
    return m;
}

// 親をたどったワールド行列 (world_matrix と同じ、double)
D4 world_d(const Scene& scene, const Object& object) {
    D4 m = local_d(object.transform);
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxDepth && !cur->parent.empty(); ++depth) {
        const Object* p = find_object(scene, cur->parent);
        if (!p || p == &object) break;
        m = mul(local_d(p->transform), m);
        cur = p;
    }
    return m;
}

// アフィン行列の逆。逆が無ければ単位行列
D4 inverse_affine(const D4& a) {
    const auto& m = a.m;
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (!(std::abs(det) > 1e-18)) return D4{};
    const double k = 1.0 / det;
    D4 r;
    r.m[0][0] = (m[1][1] * m[2][2] - m[1][2] * m[2][1]) * k;
    r.m[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * k;
    r.m[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * k;
    r.m[1][0] = (m[1][2] * m[2][0] - m[1][0] * m[2][2]) * k;
    r.m[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * k;
    r.m[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * k;
    r.m[2][0] = (m[1][0] * m[2][1] - m[1][1] * m[2][0]) * k;
    r.m[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * k;
    r.m[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * k;
    for (int i = 0; i < 3; ++i) {
        r.m[i][3] = -(r.m[i][0] * m[0][3] + r.m[i][1] * m[1][3] + r.m[i][2] * m[2][3]);
    }
    return r;
}

D4 parent_world_d(const Scene& scene, std::string_view parent) {
    if (parent.empty()) return D4{};
    const Object* p = find_object(scene, parent);
    return p ? world_d(scene, *p) : D4{};
}

// 角度 a を ref に一番近い 360° 違いの値に
double near_angle(double a, double ref) {
    if (!std::isfinite(ref)) return a;
    return a + 360.0 * std::round((ref - a) / 360.0);
}

using V3d = std::array<double, 3>;

// 回転行列 (Rz * Ry * Rx) → 角度 (度)。ref に一番近い組
V3d euler_of(const double r[3][3], const V3d& ref) {
    const double sb = std::clamp(-r[2][0], -1.0, 1.0);
    std::vector<V3d> candidates;
    if (std::abs(sb) < 0.9999999) {
        const double b = std::asin(sb) * kDeg;
        const double a = std::atan2(r[2][1], r[2][2]) * kDeg;
        const double c = std::atan2(r[1][0], r[0][0]) * kDeg;
        candidates.push_back({a, b, c});
        candidates.push_back({a + 180.0, 180.0 - b, c + 180.0});  // 同じ向きのもう 1 組
    } else {
        // Y が ±90°: X と Z が同じ軸まわりになる。X は ref のまま、残りを Z に
        const double a = ref[0];
        if (sb > 0.0) {
            const double d = std::atan2(r[0][1], r[0][2]) * kDeg;  // a - c
            candidates.push_back({a, 90.0, a - d});
        } else {
            const double d = std::atan2(-r[0][1], -r[0][2]) * kDeg;  // a + c
            candidates.push_back({a, -90.0, d - a});
        }
    }
    V3d best{};
    double best_cost = -1.0;
    for (V3d c : candidates) {
        double cost = 0.0;
        for (int i = 0; i < 3; ++i) {
            c[static_cast<std::size_t>(i)] = near_angle(c[static_cast<std::size_t>(i)], ref[static_cast<std::size_t>(i)]);
            cost += std::abs(c[static_cast<std::size_t>(i)] - ref[static_cast<std::size_t>(i)]);
        }
        if (best_cost < 0.0 || cost < best_cost) {
            best = c;
            best_cost = cost;
        }
    }
    return best;
}

Transform decompose_d(const D4& m, Vec3 pivot, const Transform& ref) {
    Transform out;
    out.pivot = pivot;
    const V3d ref_rot{fin(ref.rotation.x, 0.0), fin(ref.rotation.y, 0.0), fin(ref.rotation.z, 0.0)};
    const V3d ref_scale{fin(ref.scale.x, 1.0), fin(ref.scale.y, 1.0), fin(ref.scale.z, 1.0)};
    // 列 j = 回転の軸 j × 拡大率 j
    V3d col[3];
    double len[3];
    for (int j = 0; j < 3; ++j) {
        for (int i = 0; i < 3; ++i) col[j][static_cast<std::size_t>(i)] = m.m[i][j];
        len[j] = std::sqrt(col[j][0] * col[j][0] + col[j][1] * col[j][1] + col[j][2] * col[j][2]);
    }
    double rot[3][3];
    V3d s{};
    const auto dot = [](const V3d& a, const V3d& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
    if (len[0] < 1e-12 || len[1] < 1e-12 || len[2] < 1e-12) {
        // 拡大率 0 の軸がある: 回転は ref のまま、拡大率は ref の軸への長さ
        const D4 r = local_d(Transform{{}, ref.rotation, {1.0f, 1.0f, 1.0f}, {}});
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) rot[i][j] = r.m[i][j];
        }
        for (int j = 0; j < 3; ++j) {
            const V3d axis{rot[0][j], rot[1][j], rot[2][j]};
            s[static_cast<std::size_t>(j)] = dot(col[j], axis);
        }
    } else {
        // グラム・シュミット (X 軸を基準に)。せん断があれば X 軸を優先して直交させる
        V3d x{col[0][0] / len[0], col[0][1] / len[0], col[0][2] / len[0]};
        V3d y = col[1];
        const double xy = dot(y, x);
        for (int i = 0; i < 3; ++i) y[static_cast<std::size_t>(i)] -= xy * x[static_cast<std::size_t>(i)];
        double ly = std::sqrt(dot(y, y));
        if (ly < 1e-12) {
            // Y が X と平行 (せん断が強すぎる): 適当に直交する向き
            y = std::abs(x[0]) < 0.9 ? V3d{0.0, -x[2], x[1]} : V3d{-x[2], 0.0, x[0]};
            ly = std::sqrt(dot(y, y));
        }
        for (double& v : y) v /= ly;
        const V3d z{x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
        s = {dot(col[0], x), dot(col[1], y), dot(col[2], z)};
        V3d axes[3] = {x, y, z};
        // 拡大率の符号を ref に合わせる。2 つの軸の符号を一緒に変えるのは、残りの軸まわりの 180° 回転と同じ
        std::array<double, 3> flip{1.0, 1.0, 1.0};
        int differ = 0;
        for (std::size_t j = 0; j < 3; ++j) {
            if ((s[j] < 0.0) != (ref_scale[j] < 0.0)) flip[j] = -1.0, ++differ;
        }
        if (differ == 1 || differ == 3) {
            // 符号の数の偶奇が違う (鏡に映した向き) ので全部は合わせられない: 合わない軸を 1 つ残す
            for (std::size_t j = 3; j-- > 0;) {
                if (flip[j] < 0.0) {
                    flip[j] = 1.0;
                    break;
                }
            }
        }
        for (std::size_t j = 0; j < 3; ++j) {
            s[j] *= flip[j];
            for (double& v : axes[j]) v *= flip[j];
        }
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) rot[i][j] = axes[j][static_cast<std::size_t>(i)];
        }
    }
    const V3d e = euler_of(rot, ref_rot);
    out.rotation = {static_cast<float>(e[0]), static_cast<float>(e[1]), static_cast<float>(e[2])};
    out.scale = {static_cast<float>(s[0]), static_cast<float>(s[1]), static_cast<float>(s[2])};
    // 位置 = ピボットの置き場所 = M * pivot
    const double p[3] = {pivot.x, pivot.y, pivot.z};
    double pos[3];
    for (int i = 0; i < 3; ++i) pos[i] = m.m[i][0] * p[0] + m.m[i][1] * p[1] + m.m[i][2] * p[2] + m.m[i][3];
    out.position = {static_cast<float>(pos[0]), static_cast<float>(pos[1]), static_cast<float>(pos[2])};
    return out;
}

// 0 に近い小さな誤差を 0 に、整数に近い値を整数に (親を変えただけで 89.99999 のような値にならないように)
float tidy(float v) {
    const float r = std::round(v);
    return std::abs(v - r) < 1e-4f * std::max(1.0f, std::abs(r)) ? r : v;
}
Transform tidy(Transform t) {
    for (float* v : {&t.position.x, &t.position.y, &t.position.z, &t.rotation.x, &t.rotation.y, &t.rotation.z}) *v = tidy(*v);
    for (float* v : {&t.scale.x, &t.scale.y, &t.scale.z}) {
        const float r = std::round(*v * 1000.0f) / 1000.0f;
        if (std::abs(*v - r) < 1e-6f) *v = r;
    }
    return t;
}

Object* find_object_mut(Scene& scene, std::string_view id) {
    for (Object& o : scene.objects) {
        if (o.id == id) return &o;
    }
    return nullptr;
}

std::size_t index_of(const Scene& scene, std::string_view id) {
    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
        if (scene.objects[i].id == id) return i;
    }
    return scene.objects.size();
}

// その瞬間のシーン e で、id を parent の下に置いたときの値
std::optional<Transform> local_in(const Scene& e, std::string_view id, std::string_view parent) {
    const Object* o = find_object(e, id);
    if (!o) return std::nullopt;
    const D4 l = mul(inverse_affine(parent_world_d(e, parent)), world_d(e, *o));
    return tidy(decompose_d(l, o->transform.pivot, o->transform));
}

}  // namespace

bool is_group(const Object& object) { return object.type == ObjectType::Empty; }

std::optional<text3d::Mat4> inverse_transform(const text3d::Mat4& m) {
    const D4 d = from_mat4(m);
    const auto& a = d.m;
    const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                       a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (!(std::abs(det) > 1e-18)) return std::nullopt;  // inverse_affine と同じ下限
    return to_mat4(inverse_affine(d));
}

bool is_ancestor(const Scene& scene, std::string_view ancestor, std::string_view id) {
    if (ancestor.empty()) return false;
    const Object* cur = find_object(scene, id);
    for (int depth = 0; cur && depth < kMaxDepth && !cur->parent.empty(); ++depth) {
        if (cur->parent == ancestor) return true;
        cur = find_object(scene, cur->parent);
    }
    return false;
}

bool can_set_parent(const Scene& scene, std::string_view id, std::string_view parent) {
    if (!find_object(scene, id)) return false;
    if (parent.empty()) return true;
    if (parent == id || !find_object(scene, parent)) return false;
    return !is_ancestor(scene, id, parent);
}

bool is_locked(const Scene& scene, const Object& object) {
    const Object* cur = &object;
    for (int depth = 0; cur && depth < kMaxDepth; ++depth) {
        if (cur->locked) return true;
        if (cur->parent.empty()) return false;
        cur = find_object(scene, cur->parent);
    }
    return false;
}

std::vector<std::string> with_descendants(const Scene& scene, std::span<const std::string> ids) {
    std::vector<std::string> out;
    for (const Object& o : scene.objects) {
        bool in = std::find(ids.begin(), ids.end(), o.id) != ids.end();
        for (const std::string& id : ids) {
            if (in) break;
            in = is_ancestor(scene, id, o.id);
        }
        if (in) out.push_back(o.id);
    }
    return out;
}

std::vector<std::string> topmost(const Scene& scene, std::span<const std::string> ids) {
    std::vector<std::string> out;
    for (const std::string& id : ids) {
        if (!find_object(scene, id) || std::find(out.begin(), out.end(), id) != out.end()) continue;
        const bool covered = std::any_of(ids.begin(), ids.end(), [&](const std::string& a) { return is_ancestor(scene, a, id); });
        if (!covered) out.push_back(id);
    }
    return out;
}

std::vector<TreeRow> tree_rows(const Scene& scene, const std::function<bool(const std::string&)>& collapsed) {
    const std::size_t n = scene.objects.size();
    std::map<std::string_view, std::size_t> index;
    for (std::size_t i = 0; i < n; ++i) index.emplace(scene.objects[i].id, i);
    std::vector<std::vector<std::size_t>> children(n);
    std::vector<char> root(n, 1);
    for (std::size_t i = 0; i < n; ++i) {
        const std::string& p = scene.objects[i].parent;
        if (p.empty()) continue;
        const auto it = index.find(p);
        if (it == index.end() || it->second == i) continue;  // 無い親は一番上に
        children[it->second].push_back(i);
        root[i] = 0;
    }
    std::vector<TreeRow> rows;
    std::vector<char> seen(n, 0);
    const std::function<void(std::size_t, int, bool)> visit = [&](std::size_t i, int depth, bool shown) {
        if (seen[i]) return;
        seen[i] = 1;
        const bool open = !collapsed || !collapsed(scene.objects[i].id);
        if (shown) rows.push_back({i, depth, !children[i].empty()});
        for (std::size_t c : children[i]) visit(c, depth + 1, shown && open);
    };
    for (std::size_t i = 0; i < n; ++i) {
        if (root[i]) visit(i, 0, true);
    }
    // 輪になった親子 (どこからもたどれない): 一番上に出す
    for (std::size_t i = 0; i < n; ++i) {
        if (!seen[i]) visit(i, 0, true);
    }
    return rows;
}

std::vector<TreeRow> find_tree_rows(const Scene& scene, const std::function<bool(const Object&)>& match) {
    // 下の行から: 自分が合うか、中 (自分より深い、続きの行) に残す行があれば残す
    std::vector<TreeRow> rows = tree_rows(scene), out;
    int inside = 0;  // すぐ下に残した行の段 (その親まで残す)
    for (std::size_t i = rows.size(); i-- > 0;) {
        TreeRow& row = rows[i];
        const bool found = match(scene.objects[row.index]), holds = row.depth < inside;
        if (found || holds) {
            row.context = !found;
            out.push_back(row);
            inside = row.depth;
        }
    }
    std::reverse(out.begin(), out.end());
    return out;
}

ObjectKind object_kind(const Object& object) {
    switch (object.type) {
        case ObjectType::Camera: return ObjectKind::Camera;
        case ObjectType::Light: return ObjectKind::Light;
        case ObjectType::Empty: return object.boolean ? ObjectKind::BooleanGroup : ObjectKind::Group;
        default: return ObjectKind::Solid;
    }
}

std::vector<std::vector<TreeGuide>> tree_guides(std::span<const int> depths) {
    std::vector<std::vector<TreeGuide>> out(depths.size());
    // 下の行から: last[d] = 今の行より下で、同じ祖先の中に段 d の行がまだあるか
    std::vector<char> below;
    for (std::size_t i = depths.size(); i-- > 0;) {
        const std::size_t depth = static_cast<std::size_t>(std::max(depths[i], 0));
        below.resize(std::max(below.size(), depth + 1), 0);
        // 段 d の祖先の子は段 d + 1
        for (std::size_t d = 0; d < depth; ++d) {
            TreeGuide guide;
            guide.joins = d + 1 == depth;
            guide.continues = below[d + 1] != 0;
            if (guide.joins || guide.continues) out[i].push_back({d, guide.joins, guide.continues});
        }
        below[depth] = 1;
        std::fill(below.begin() + static_cast<std::ptrdiff_t>(depth) + 1, below.end(), char{0});
    }
    // 段 → 行の番号
    std::vector<std::size_t> path;
    for (std::size_t i = 0; i < depths.size(); ++i) {
        const std::size_t depth = static_cast<std::size_t>(std::max(depths[i], 0));
        path.resize(depth + 1, i);
        path[depth] = i;
        for (TreeGuide& guide : out[i]) guide.ancestor = path[guide.ancestor];
    }
    return out;
}

Transform decompose_transform(const text3d::Mat4& matrix, text3d::Vec3 pivot, const Transform& ref) {
    return decompose_d(from_mat4(matrix), pivot, ref);
}

text3d::Mat4 parent_world(const Scene& scene, const Object& object) {
    return to_mat4(parent_world_d(scene, object.parent));
}

std::optional<Transform> transform_in_parent(const Scene& scene, std::string_view id, std::string_view parent) {
    return local_in(scene, id, parent);
}

std::optional<Transform> transform_keeping_world(const Scene& from, const Scene& to, std::string_view id) {
    const Object* a = find_object(from, id);
    const Object* b = find_object(to, id);
    if (!a || !b) return std::nullopt;
    const D4 l = mul(inverse_affine(parent_world_d(to, b->parent)), world_d(from, *a));
    return tidy(decompose_d(l, a->transform.pivot, a->transform));
}

bool set_parent_keep_world(Scene& scene, std::string_view id_view, std::string_view parent_view, double time,
                           std::span<const float> controls) {
    const std::string id(id_view), parent(parent_view);
    if (!can_set_parent(scene, id, parent)) return false;
    if (find_object(scene, id)->parent == parent) return true;
    // 直す行列 C = 新しい親の逆 × 元の親 (time の時点)。After Effects・Blender と同じく、今の時刻で見た目を合わせ、
    // その後は新しい親の動きに付いていく (親が動いていれば、ほかの時刻の見た目は親の動いた分だけ変わる)
    const Scene now = evaluate(scene, time, controls);
    const Object* on = find_object(now, id);
    if (!on) return false;
    const D4 c = mul(inverse_affine(parent_world_d(now, parent)), parent_world_d(now, on->parent));
    const auto fixed = [&](const Object& o) { return tidy(decompose_d(mul(c, local_d(o.transform)), o.transform.pivot, o.transform)); };
    // アニメしている位置・回転・拡大率: キーの値も C で直す (全部求めてから書く。途中で書くと後のキーの計算が変わる)。
    // キーの時刻のほかの値 (位置のキーなら回転・拡大率) はその時刻の値を使う。回転は角度で補間するので、キーの間は近似
    struct KeyFix {
        std::size_t track = 0, key = 0;
        std::vector<float> v;
    };
    std::vector<KeyFix> fixes;
    static constexpr const char* kParts[3] = {"position", "rotation", "scale"};
    for (std::size_t ti = 0; ti < scene.animation.size(); ++ti) {
        const Track& tr = scene.animation[ti];
        for (int part = 0; part < 3; ++part) {
            if (tr.target != id + "." + kParts[part]) continue;
            for (std::size_t ki = 0; ki < tr.keys.size(); ++ki) {
                const Scene e = evaluate(scene, tr.keys[ki].t, controls);
                const Object* o = find_object(e, id);
                if (!o) continue;
                const Transform t = fixed(*o);
                const Vec3 v = part == 0 ? t.position : part == 1 ? t.rotation : t.scale;
                fixes.push_back({ti, ki, {v.x, v.y, v.z}});
            }
        }
    }
    for (KeyFix& f : fixes) {
        Key& k = scene.animation[f.track].keys[f.key];
        if (k.v.size() == f.v.size()) k.v = std::move(f.v);
    }
    const Transform t = fixed(*on);
    Object* o = find_object_mut(scene, id);
    // アニメしていない値は今の時刻の値から。アニメしている値の元の値は使われないが、同じく今の値にしておく
    o->transform.position = t.position;
    o->transform.rotation = t.rotation;
    o->transform.scale = t.scale;
    // 前の親のくり抜き・合体の段から外す (M2-46)
    if (Object* before = find_object_mut(scene, o->parent)) {
        std::erase_if(before->deforms, [&](const Deformer& d) { return d.combines() && d.object == id; });
    }
    o->parent = parent;
    return true;
}

std::string add_group(Scene& scene) {
    Object g;
    g.id = make_unique_id(scene, "o");
    g.type = ObjectType::Empty;
    g.name = "グループ";
    scene.objects.push_back(std::move(g));
    return scene.objects.back().id;
}

std::string group_objects(Scene& scene, std::span<const std::string> ids, text3d::Vec3 center, double time,
                          std::span<const float> controls) {
    const std::vector<std::string> members = topmost(scene, ids);
    if (members.empty()) return {};
    std::string parent = find_object(scene, members.front())->parent;
    for (const std::string& m : members) {
        if (find_object(scene, m)->parent != parent) {
            parent.clear();
            break;
        }
    }
    if (!parent.empty() && !find_object(scene, parent)) parent.clear();
    std::size_t at = scene.objects.size();
    for (const std::string& m : members) at = std::min(at, index_of(scene, m));
    Object g;
    g.id = make_unique_id(scene, "o");
    g.type = ObjectType::Empty;
    g.name = "グループ";
    g.parent = parent;
    // 原点はワールドの center (グループの親の座標に直す)
    const D4 inv = inverse_affine(parent_world_d(evaluate(scene, time, controls), parent));
    const double c[3] = {center.x, center.y, center.z};
    float* pos[3] = {&g.transform.position.x, &g.transform.position.y, &g.transform.position.z};
    for (int i = 0; i < 3; ++i) {
        *pos[i] = tidy(static_cast<float>(inv.m[i][0] * c[0] + inv.m[i][1] * c[1] + inv.m[i][2] * c[2] + inv.m[i][3]));
    }
    const std::string gid = g.id;
    scene.objects.insert(scene.objects.begin() + static_cast<std::ptrdiff_t>(at), std::move(g));
    for (const std::string& m : members) set_parent_keep_world(scene, m, gid, time, controls);
    return gid;
}

std::string add_boolean_group(Scene& scene) {
    const std::string id = add_group(scene);
    Object& g = scene.objects.back();
    g.boolean = true;
    g.name = "くり抜き・合体";
    return id;
}

std::string make_boolean_group(Scene& scene, std::span<const std::string> ids, BooleanOp op, text3d::Vec3 center,
                               double time, std::span<const float> controls) {
    const std::string gid = group_objects(scene, ids, center, time, controls);
    if (gid.empty()) return gid;
    for (Object& o : scene.objects) {
        if (o.id == gid) {
            o.boolean = true;
            o.name = "くり抜き・合体";
        } else if (o.parent == gid) {
            o.boolean_op = op;
        }
    }
    return gid;
}

bool move_among_siblings(Scene& scene, std::string_view id, int step) {
    if (step == 0) return false;
    const std::size_t i = index_of(scene, id);
    if (i >= scene.objects.size()) return false;
    const std::string parent = scene.objects[i].parent;
    std::size_t j = i;
    if (step < 0) {
        for (std::size_t k = i; k-- > 0;) {
            if (scene.objects[k].parent == parent) {
                j = k;
                break;
            }
        }
    } else {
        for (std::size_t k = i + 1; k < scene.objects.size(); ++k) {
            if (scene.objects[k].parent == parent) {
                j = k;
                break;
            }
        }
    }
    if (j == i) return false;
    Object moved = std::move(scene.objects[i]);
    scene.objects.erase(scene.objects.begin() + static_cast<std::ptrdiff_t>(i));
    // 前へ: 前の兄弟の場所へ。後ろへ: 後ろの兄弟のすぐ後へ (消した分だけ番号が 1 つ前にずれている)
    scene.objects.insert(scene.objects.begin() + static_cast<std::ptrdiff_t>(j), std::move(moved));
    return true;
}

bool move_objects(Scene& scene, std::span<const std::string> ids, std::string_view target_view, DropPlace place, double time,
                  std::span<const float> controls) {
    const std::string target(target_view);
    const Object* at = find_object(scene, target);
    if (!at) return false;
    for (const std::string& id : ids) {
        if (id == target || is_ancestor(scene, id, target)) return false;
    }
    const std::string parent = place == DropPlace::Into ? target : at->parent;
    // 一覧の並びの順にまとめて動かす (親が別の物も混ざるので、木の並びで)
    const std::vector<std::string> top = topmost(scene, ids);
    std::vector<std::string> order;
    for (const TreeRow& row : tree_rows(scene)) {
        const std::string& id = scene.objects[row.index].id;
        if (std::find(top.begin(), top.end(), id) != top.end()) order.push_back(id);
    }
    if (order.empty()) return false;
    const auto layout = [&] {
        std::vector<std::pair<std::string, std::string>> rows;  // 木の並びの (id, 親)
        for (const TreeRow& row : tree_rows(scene)) rows.emplace_back(scene.objects[row.index].id, scene.objects[row.index].parent);
        return rows;
    };
    const auto before = layout();
    for (const std::string& id : order) {
        if (find_object(scene, id)->parent != parent && !set_parent_keep_world(scene, id, parent, time, controls)) return false;
    }
    // 並び: 動かす物を抜いて、target の前・すぐ後ろ・(中なら) 一番後ろへ入れる
    std::vector<Object> moved;
    for (const std::string& id : order) {
        const auto it = scene.objects.begin() + static_cast<std::ptrdiff_t>(index_of(scene, id));
        moved.push_back(std::move(*it));
        scene.objects.erase(it);
    }
    std::size_t to = scene.objects.size();
    if (place != DropPlace::Into) to = index_of(scene, target) + (place == DropPlace::After ? 1 : 0);
    scene.objects.insert(scene.objects.begin() + static_cast<std::ptrdiff_t>(to), std::make_move_iterator(moved.begin()),
                         std::make_move_iterator(moved.end()));
    return layout() != before;
}

std::vector<std::string> ungroup(Scene& scene, std::string_view group_view, double time, std::span<const float> controls) {
    const std::string group(group_view);
    const Object* g = find_object(scene, group);
    if (!g || !is_group(*g)) return {};
    const std::string parent = g->parent;
    std::vector<std::string> children;
    for (const Object& o : scene.objects) {
        if (o.parent == group) children.push_back(o.id);
    }
    // 中身はグループのあった場所へ (並び)
    for (const std::string& c : children) set_parent_keep_world(scene, c, parent, time, controls);
    std::vector<Object> moved;
    for (const std::string& c : children) {
        const std::size_t i = index_of(scene, c);
        moved.push_back(std::move(scene.objects[i]));
        scene.objects.erase(scene.objects.begin() + static_cast<std::ptrdiff_t>(i));
    }
    const std::size_t gi = index_of(scene, group);
    scene.objects.insert(scene.objects.begin() + static_cast<std::ptrdiff_t>(gi), std::make_move_iterator(moved.begin()),
                         std::make_move_iterator(moved.end()));
    delete_object(scene, group);
    return children;
}

int delete_keep_children(Scene& scene, std::span<const std::string> ids, double time, std::span<const float> controls) {
    const std::set<std::string, std::less<>> doomed(ids.begin(), ids.end());
    // 消さない子を、消さない一番近い親へ
    std::vector<std::pair<std::string, std::string>> moves;
    for (const Object& o : scene.objects) {
        if (doomed.count(o.id) || o.parent.empty() || !doomed.count(o.parent)) continue;
        const Object* p = find_object(scene, o.parent);
        for (int depth = 0; p && depth < kMaxDepth && doomed.count(p->id); ++depth) {
            p = p->parent.empty() ? nullptr : find_object(scene, p->parent);
        }
        moves.emplace_back(o.id, p ? p->id : std::string());
    }
    for (const auto& [child, parent] : moves) set_parent_keep_world(scene, child, parent, time, controls);
    int removed = 0;
    for (const std::string& id : ids) removed += delete_object(scene, id) ? 1 : 0;
    return removed;
}

std::optional<text3d::Bounds> subtree_bounds(const Scene& scene, const Object& object,
                                             const std::function<const text3d::Bounds*(const Object&)>& bounds_of) {
    const D4 inv = inverse_affine(world_d(scene, object));
    const std::string root[1] = {object.id};
    std::optional<text3d::Bounds> out;
    for (const std::string& id : with_descendants(scene, root)) {
        const Object* o = find_object(scene, id);
        if (!o || (o != &object && !is_visible(scene, *o))) continue;
        const text3d::Bounds* b = bounds_of ? bounds_of(*o) : nullptr;
        if (!b) continue;
        const D4 m = o == &object ? D4{} : mul(inv, world_d(scene, *o));
        for (int c = 0; c < 8; ++c) {
            const double p[3] = {(c & 1) ? b->max.x : b->min.x, (c & 2) ? b->max.y : b->min.y, (c & 4) ? b->max.z : b->min.z};
            text3d::Vec3 q;
            float* qv[3] = {&q.x, &q.y, &q.z};
            for (int i = 0; i < 3; ++i) {
                *qv[i] = static_cast<float>(m.m[i][0] * p[0] + m.m[i][1] * p[1] + m.m[i][2] * p[2] + m.m[i][3]);
            }
            if (!out) {
                out = text3d::Bounds{q, q};
            } else {
                out->min = {std::min(out->min.x, q.x), std::min(out->min.y, q.y), std::min(out->min.z, q.z)};
                out->max = {std::max(out->max.x, q.x), std::max(out->max.y, q.y), std::max(out->max.z, q.z)};
            }
        }
    }
    return out;
}

std::string click_target(const Scene& scene, std::string_view hit, std::string_view active, bool deeper) {
    const Object* o = find_object(scene, hit);
    if (!o) return {};
    // 当たったものと、それを囲むグループ (外から順)
    std::vector<std::string> chain{o->id};
    const Object* cur = o;
    for (int depth = 0; depth < kMaxDepth && !cur->parent.empty(); ++depth) {
        cur = find_object(scene, cur->parent);
        if (!cur) break;
        if (is_group(*cur)) chain.insert(chain.begin(), cur->id);
    }
    // 今選んでいるものを囲むグループの中には入っている。ソロ表示で隠れた物の入っているグループも、開いたものとして中を選ぶ (M2-73)
    const auto holds_hidden = [&](const std::string& group) {
        return std::any_of(scene.objects.begin(), scene.objects.end(), [&](const Object& x) { return x.solo_hidden && is_ancestor(scene, group, x.id); });
    };
    std::size_t i = 0;
    while (i + 1 < chain.size() && (is_ancestor(scene, chain[i], active) || holds_hidden(chain[i]))) ++i;
    if (deeper && chain[i] == active && i + 1 < chain.size()) ++i;
    return chain[i];
}

std::vector<std::string> repair_parents(Scene& scene) {
    std::vector<std::string> fixed;
    for (Object& o : scene.objects) {
        if (!o.parent.empty() && (o.parent == o.id || !find_object(scene, o.parent))) {
            o.parent.clear();
            fixed.push_back(o.id);
        }
    }
    // 輪: たどって同じものに戻ったら、輪の中で並びが一番後ろのものの親を外す
    for (std::size_t start = 0; start < scene.objects.size(); ++start) {
        std::vector<std::size_t> path;
        std::size_t cur = start;
        while (true) {
            if (std::find(path.begin(), path.end(), cur) != path.end()) {
                const auto from = std::find(path.begin(), path.end(), cur);
                const std::size_t last = *std::max_element(from, path.end());
                scene.objects[last].parent.clear();
                fixed.push_back(scene.objects[last].id);
                break;
            }
            path.push_back(cur);
            const std::string& p = scene.objects[cur].parent;
            if (p.empty()) break;
            const std::size_t next = index_of(scene, p);
            if (next >= scene.objects.size()) break;
            cur = next;
        }
    }
    return fixed;
}

}  // namespace scene3d
