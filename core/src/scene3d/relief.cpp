#include "scene3d/relief.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <numeric>
#include <unordered_map>

#include "scene3d/deform.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/shape.hpp"
#include "text3d/parallel.hpp"

namespace scene3d {

using text3d::ExtrudedGlyph;
using text3d::MeshVertex;
using text3d::TextMesh;

namespace {

constexpr float kNoLimit = 1e9f;
constexpr std::size_t kMaxSides = 4;  // 1 つの点が、角の向こうの面をいくつまで見るか

template <class Fn>
void each_block(std::size_t count, Fn&& fn) {
    constexpr std::size_t kBlock = 2048;
    const std::size_t blocks = (count + kBlock - 1) / kBlock;
    text3d::parallel_for(blocks, [&](std::size_t b) { fn(b * kBlock, std::min(count, (b + 1) * kBlock)); });
}

float component(Vec3 p, int a) { return a == 0 ? p.x : (a == 1 ? p.y : p.z); }

int map_of(const ReliefFaces& f, const ExtrudedGlyph& g, const MeshVertex& v) {
    if (g.material != text3d::kNoGlyphMaterial && !f.of_material.empty()) {
        return g.material < f.of_material.size() ? f.of_material[g.material] : f.of_material.front();
    }
    return f.of_slot[static_cast<std::size_t>(text3d::mesh_material_slot(v.face))];
}

// 三角形ごとに fn(a, b, c)
template <class Fn>
void each_triangle(const ExtrudedGlyph& g, Fn&& fn) {
    if (g.indices.empty()) {
        for (std::size_t i = 0; i + 2 < g.walls.size(); i += 3) fn(g.walls[i], g.walls[i + 1], g.walls[i + 2]);
    } else {
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
            fn(g.walls[g.indices[i]], g.walls[g.indices[i + 1]], g.walls[g.indices[i + 2]]);
        }
    }
    for (std::size_t i = 0; i + 2 < g.caps.size(); i += 3) fn(g.caps[i], g.caps[i + 1], g.caps[i + 2]);
}

bool moves(const ReliefFaces& f, const ExtrudedGlyph& g) {
    bool any = false;
    each_triangle(g, [&](const MeshVertex& a, const MeshVertex&, const MeshVertex&) { any = any || map_of(f, g, a) >= 0; });
    return any;
}

// uv の拡大率の行列で、画像の面積が何分の 1 になるか (大きさの割合 = 1 / √|行列式|)
float matrix_shrink(const text3d::UvMatrix& m) {
    const float det = std::fabs(m.u0 * m.v1 - m.u1 * m.v0);
    return det > 1e-8f && std::isfinite(det) ? 1.0f / std::sqrt(det) : 0.0f;
}

float round_up_power(float v, float steps_per_octave) {
    return v > 0.0f && std::isfinite(v) ? std::exp2(std::ceil(std::log2(v) * steps_per_octave - 1e-4f) / steps_per_octave) : 0.0f;
}

text3d::UvMatrix height_matrix(const Material& m) {
    const TextureSlot& t = m.texture(TextureKind::Height);
    return text3d::texture_uv_matrix({{t.scale_x, t.scale_y}, {t.offset_x, t.offset_y}, t.rotation});
}

}  // namespace

//---------------------------------------------------------------------
//	画像・割り当て・細かさ
//---------------------------------------------------------------------
float HeightImage::sample(text3d::Vec2 uv, text3d::TextureWrap wrap) const {
    if (!values || width <= 0 || height <= 0 || !std::isfinite(uv.x) || !std::isfinite(uv.y)) return range.hi;
    // 画素の番号 2 つと、その間の割合
    const auto pick = [wrap](float t, int n, int& a, int& b) {
        float x;
        if (wrap == text3d::TextureWrap::Clamp) {
            x = std::clamp(t, 0.0f, 1.0f) * static_cast<float>(n) - 0.5f;
        } else if (wrap == text3d::TextureWrap::Mirror) {
            t = t * 0.5f;
            x = (t - std::floor(t)) * 2.0f * static_cast<float>(n) - 0.5f;
        } else {
            x = (t - std::floor(t)) * static_cast<float>(n) - 0.5f;
        }
        const float f = std::floor(x);
        const int i = static_cast<int>(f);
        const auto fold = [&](int k) {
            if (wrap == text3d::TextureWrap::Clamp) return std::clamp(k, 0, n - 1);
            if (wrap == text3d::TextureWrap::Mirror) {
                k = (k + 2 * n) % (2 * n);
                return k < n ? k : 2 * n - 1 - k;
            }
            return (k + n) % n;
        };
        a = fold(i);
        b = fold(i + 1);
        return x - f;
    };
    int x0, x1, y0, y1;
    const float fx = pick(uv.x, width, x0, x1), fy = pick(uv.y, height, y0, y1);
    const float* r0 = values->data() + static_cast<std::size_t>(y0) * static_cast<std::size_t>(width);
    const float* r1 = values->data() + static_cast<std::size_t>(y1) * static_cast<std::size_t>(width);
    const float top = r0[x0] + (r0[x1] - r0[x0]) * fx;
    const float bottom = r1[x0] + (r1[x1] - r1[x0]) * fx;
    return top + (bottom - top) * fy;
}

bool has_relief(const Material& m) {
    return m.relief && m.texture(TextureKind::Height).active() && std::isfinite(m.height_scale) && m.height_scale > 0.0f;
}

bool has_relief(const Scene& scene) {
    return std::any_of(scene.materials.begin(), scene.materials.end(), [](const Material& m) { return has_relief(m); });
}

ReliefFaces relief_faces(const Scene& scene, const Object& object) {
    ReliefFaces out;
    out.of_slot.fill(-1);
    // PbrMaterial::textures = Scene::materials の番号 + 1
    const auto add = [&](const text3d::PbrMaterial& m) -> std::int16_t {
        if (m.textures == 0 || m.textures > scene.materials.size()) return -1;
        const std::size_t at = m.textures - 1;
        if (!has_relief(scene.materials[at])) return -1;
        const auto it = std::find(out.materials.begin(), out.materials.end(), at);
        if (it != out.materials.end()) return static_cast<std::int16_t>(it - out.materials.begin());
        out.materials.push_back(at);
        return static_cast<std::int16_t>(out.materials.size() - 1);
    };
    const text3d::MeshMaterials mats = object_materials(scene, object);
    if (object.type == ObjectType::Model) {
        for (const text3d::PbrMaterial& m : model_materials(scene, object)) out.of_material.push_back(add(m));
        for (int i = 0; i < text3d::kMeshMaterialSlots; ++i) {
            const text3d::FaceId f = model_material_face(i);
            out.of_slot[static_cast<std::size_t>(text3d::mesh_material_slot(f))] = add(text3d::mesh_material(mats, f));
        }
    } else {
        constexpr text3d::FaceGroup kGroups[] = {text3d::FaceGroup::Front, text3d::FaceGroup::FrontBevel, text3d::FaceGroup::Side,
                                                 text3d::FaceGroup::Back};
        // 縁取りの枠は、ある縁の分だけ (無い縁の質感で細かさを決めない)
        const bool bordered = object.type == ObjectType::Text || object.type == ObjectType::Extrude;
        const int layers = 1 + (bordered ? static_cast<int>(std::min<std::size_t>(object.borders.size(), text3d::kMaxBorderLayers)) : 0);
        for (int layer = 0; layer < layers; ++layer) {
            for (const text3d::FaceGroup g : kGroups) {
                const text3d::FaceId f{g, 0, static_cast<std::uint8_t>(layer)};
                out.of_slot[static_cast<std::size_t>(text3d::mesh_material_slot(f))] = add(text3d::mesh_material(mats, f));
            }
        }
        out.layered = layers > 1;
    }
    if (const Object* host = boolean_host(scene, object)) {
        out.keep_open_edges = true;
        if (is_boolean_group(*host)) {
            const std::vector<const Object*> operands = boolean_operands(scene.objects, *host);
            out.outward = !operands.empty() && operands.front()->id != object.id && object.boolean_op == BooleanOp::Subtract;
        } else if (const int step = boolean_step_of(*host, object.id); step >= 0) {  // 形のモディファイア (M2-46)
            out.outward = host->deforms[static_cast<std::size_t>(step)].op == BooleanOp::Subtract;
        }
    } else if (has_boolean_steps(scene, object)) {
        out.keep_open_edges = true;
    }
    return out;
}

ReliefMeasure measure_relief(const TextMesh& mesh, const ReliefFaces& faces, const Scene& scene) {
    ReliefMeasure out;
    out.size = text3d::length(mesh.bounds.max - mesh.bounds.min);
    out.image_size.assign(faces.materials.size(), 0.0f);
    std::vector<double> area(faces.materials.size(), 0.0), uv_area(faces.materials.size(), 0.0);
    for (const auto* list : {&mesh.glyphs, &mesh.borders}) {
        for (const ExtrudedGlyph& g : *list) {
            double all = 0.0;
            bool any = false;
            each_triangle(g, [&](const MeshVertex& a, const MeshVertex& b, const MeshVertex& c) {
                const double s = 0.5 * static_cast<double>(length(cross(b.pos - a.pos, c.pos - a.pos)));
                all += s;
                const int m = map_of(faces, g, a);
                if (m < 0) return;
                any = true;
                const text3d::Vec2 p = b.uv - a.uv, q = c.uv - a.uv;
                area[static_cast<std::size_t>(m)] += s;
                uv_area[static_cast<std::size_t>(m)] += 0.5 * std::fabs(static_cast<double>(p.x) * q.y - static_cast<double>(p.y) * q.x);
            });
            if (any) out.area += all;
        }
    }
    const text3d::ProjectionFrame frame = text3d::projection_frame(text3d::projection_bounds(mesh));
    for (std::size_t i = 0; i < faces.materials.size(); ++i) {
        if (!(area[i] > 0.0)) continue;
        switch (scene.materials[faces.materials[i]].projection) {
            case UvProjection::Planar: out.image_size[i] = 1.0f / frame.inv_planar; break;
            case UvProjection::Box: out.image_size[i] = 1.0f / frame.inv_box; break;
            default:
                if (uv_area[i] > 1e-12) out.image_size[i] = static_cast<float>(std::sqrt(area[i] / uv_area[i]));
                break;
        }
    }
    return out;
}

ReliefPlan relief_plan(const ReliefMeasure& measure, const ReliefFaces& faces, const Scene& scene, int triangles) {
    ReliefPlan plan;
    plan.projections.resize(faces.materials.size());
    plan.image_sizes.assign(faces.materials.size(), 0);
    std::vector<float> sizes(faces.materials.size(), 0.0f);
    float finest = 0.0f, depth = 0.0f;
    for (std::size_t i = 0; i < faces.materials.size() && i < measure.image_size.size(); ++i) {
        const Material& m = scene.materials[faces.materials[i]];
        plan.projections[i] = m.projection;
        sizes[i] = measure.image_size[i] * matrix_shrink(height_matrix(m));
        if (!(sizes[i] > 0.0f)) continue;
        finest = finest > 0.0f ? std::min(finest, sizes[i]) : sizes[i];
        depth = std::max(depth, sizes[i] * std::min(m.height_scale, 1.0f));
    }
    if (!(finest > 0.0f) || !(depth > 0.0f) || !(measure.area > 0.0)) return plan;
    // 割り終わった三角形 1 つの広さは、辺の上限の 2 乗のおよそ 0.2 倍 (fit_edge と同じ)
    const auto budget = static_cast<float>(std::sqrt(measure.area / (0.2 * std::max(triangles, 1))));
    plan.max_edge = round_up_power(std::max({finest / kReliefSamples, budget, measure.size / 4096.0f}), 2.0f);
    plan.max_depth = round_up_power(depth, 1.0f);
    for (std::size_t i = 0; i < sizes.size(); ++i) {
        if (!(sizes[i] > 0.0f)) continue;
        plan.image_sizes[i] = static_cast<int>(std::clamp(round_up_power(sizes[i] / plan.max_edge, 1.0f), 4.0f, 2048.0f));
    }
    return plan;
}

void append_relief_key(std::string& key, const ReliefFaces& faces, const ReliefPlan& plan) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "|H%.9g,%.9g,%d%d%d", static_cast<double>(plan.max_edge), static_cast<double>(plan.max_depth),
                  faces.outward ? 1 : 0, faces.keep_open_edges ? 1 : 0, faces.layered ? 1 : 0);
    key += buf;
    for (const text3d::UvProjection p : plan.projections) key += "p" + std::to_string(static_cast<int>(p));
    key += ':';
    for (const std::int16_t s : faces.of_slot) key += s < 0 ? '-' : static_cast<char>('0' + std::min<int>(s, 60));
    for (const std::int16_t s : faces.of_material) key += "," + std::to_string(s);
}

void append_relief_key(std::string& key, const ReliefMap& map) {
    if (!map.image) {
        key += "|-";
        return;
    }
    char buf[160];
    std::snprintf(buf, sizeof(buf), "|%.6g,%.6g,%.6g,%.6g,%.6g,%.6g,%d,%.6g,", static_cast<double>(map.uv.u0),
                  static_cast<double>(map.uv.u1), static_cast<double>(map.uv.u2), static_cast<double>(map.uv.v0),
                  static_cast<double>(map.uv.v1), static_cast<double>(map.uv.v2), static_cast<int>(map.wrap),
                  static_cast<double>(map.scale));
    key += buf;
    key += map.image->key;
}

//---------------------------------------------------------------------
//	点を動かす量
//---------------------------------------------------------------------
namespace {

// 面 set[0..n) の全部にちょうど届く、一番短いずれ d = -Σ λ normal。面どうしがほぼ平行・押し戻す面 (λ < 0) があるなら false
bool touch_all(const CarvePlane* planes, const std::size_t* set, std::size_t n, float deepest, Vec3& d) {
    float a[3][4] = {};
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) a[i][j] = dot(planes[set[i]].normal, planes[set[j]].normal);
        a[i][3] = planes[set[i]].depth;
    }
    for (std::size_t c = 0; c < n; ++c) {
        // 対称で正の行列なので、対角から順に消せる
        if (a[c][c] < 1e-3f) return false;
        for (std::size_t r = 0; r < n; ++r) {
            if (r == c) continue;
            const float f = a[r][c] / a[c][c];
            for (std::size_t k = c; k < 4; ++k) a[r][k] -= f * a[c][k];
        }
    }
    d = {};
    for (std::size_t i = 0; i < n; ++i) {
        const float l = a[i][3] / a[i][i];
        if (l < -1e-4f * deepest) return false;
        d = d - planes[set[i]].normal * l;
    }
    return true;
}

}  // namespace

Vec3 carve_offset(const CarvePlane* planes, std::size_t count) {
    Vec3 d{};
    float deepest = 0.0f;
    for (std::size_t i = 0; i < count; ++i) deepest = std::max(deepest, planes[i].depth);
    if (!(deepest > 0.0f)) return d;
    const float tolerance = deepest * 1e-3f;
    // 一番足りない面を 1 つずつ足し、効いている面 (最大 3 つ) を選び直す
    std::array<std::size_t, 3> act{};
    std::size_t n = 0;
    for (int step = 0; step < 16; ++step) {
        std::size_t worst = count;
        float short_by = tolerance;
        for (std::size_t i = 0; i < count; ++i) {
            const float r = planes[i].depth + dot(planes[i].normal, d);
            if (r > short_by) {
                short_by = r;
                worst = i;
            }
        }
        if (worst == count) break;
        // 足した面は必ず効く。今まで効いていた面のうち、残すものの組を少ない順に試す
        bool found = false;
        for (std::size_t keep = 0; keep <= std::min<std::size_t>(n, 2) && !found; ++keep) {
            for (unsigned bits = 0; bits < (1u << n) && !found; ++bits) {
                std::size_t set[3] = {worst, 0, 0};
                std::size_t m = 1;
                for (std::size_t i = 0; i < n; ++i) {
                    if (((bits >> i) & 1u) != 0u && m <= keep) set[m++] = act[i];
                    else if (((bits >> i) & 1u) != 0u) m = 9;
                    if (m == 9) break;
                }
                if (m != keep + 1) continue;
                Vec3 next{};
                if (!touch_all(planes, set, m, deepest, next)) continue;
                bool fits = true;
                for (std::size_t i = 0; i < n; ++i) {
                    fits = fits && planes[act[i]].depth + dot(planes[act[i]].normal, next) <= tolerance;
                }
                if (!fits) continue;
                found = true;
                d = next;
                std::copy(set, set + m, act.begin());
                n = m;
            }
        }
        if (!found) break;  // 向かい合う面など、全部は満たせない
        // とがった縁 (向かい合いに近い面) では遠くへ飛ぶので、そこで止める
        const float len = length(d);
        if (len > deepest * 3.0f) return d * (deepest * 3.0f / len);
    }
    return d;
}

//---------------------------------------------------------------------
//	割って調べる
//---------------------------------------------------------------------
class ReliefMesh {
public:
    // 面と、そこに貼った高さの画像
    struct Plane {
        std::int16_t map = -1;    // ReliefFaces::materials の番号。-1 = 動かさない
        Vec3 pos;                 // 面の上の点 (下の coord の場所)
        Vec3 normal;              // 彫る向きの逆 (外へ動かすときは面の法線の逆)
        Vec3 cu, cv;              // 高さの画像の座標 (行列を掛ける前) が、面に沿って 1 px 動いたときに変わる量
        text3d::Vec2 coord;       // 高さの画像の座標 (行列を掛ける前)
        float size = 0.0f;        // 画像 1 枚の大きさ (px。拡大率 1 のとき)。0 = 画像が伸びきった面 (動かさない)
        float limit = kNoLimit;   // 彫る深さの上限 (px)。画像の一番深い所がこの深さになるように縮める
        float radius = kNoLimit;  // 丸い所の丸みの半径 (px)。これより深い所はこの深さで止める
    };
    // 動かす塊の頂点 (塊の順に並べたもの)。同じ位置でも、面の向き・uv が違えば別の頂点
    struct Corner : Plane {
        std::uint32_t point = 0;  // 位置の番号
        bool flat = false;        // 平らな (曲がりのゆるい) 三角形の頂点
        std::uint32_t surface = 0;  // なめらかに続く平らな面の番号 (同じ番号 = 1 つの面の続き)
        bool active = true;       // false: 表と裏が重なった面の裏 (表と一緒に動く)
        Vec3 uu, uv;              // 形の uv の、cu・cv と同じもの
    };
    // 角の向こうの面 (点の近くにある、向きの違う面)
    struct Side {
        std::uint32_t face = 0;   // faces の番号
        float limit = kNoLimit;   // その点の近くでの、彫る深さの上限
    };
    TextMesh mesh;  // 動かす塊は頂点を共有する形にして割ってある
    struct Piece {
        bool border = false;
        std::size_t index = 0;    // glyphs・borders の番号
        std::size_t first = 0;    // corners の先頭
    };
    std::vector<Piece> pieces;
    std::vector<Corner> corners;
    std::vector<Vec3> points;
    std::vector<std::uint32_t> first;    // 位置 → corner_of の先頭 (最後に全部の数)
    std::vector<std::uint32_t> corner_of;
    std::vector<std::uint32_t> tris;     // 三角形の 3 つの位置
    std::vector<std::uint32_t> first_tri, tri_of;  // 位置 → それを使う三角形
    std::vector<std::uint8_t> pinned;    // 動かさない位置
    std::vector<Plane> faces;            // 割る前の、平らな (曲がりのゆるい) 三角形
    std::vector<std::uint32_t> first_side;  // 位置 → sides の先頭 (最後に全部の数)
    std::vector<Side> sides;
    float edge = 1.0f;
    std::size_t maps = 0;
};

namespace {

// 三角形を引く木: 一番近い当たり (厚みを測る)・近くの三角形
class TriTree {
public:
    struct Tri {
        Vec3 a, u, v;
        bool moves = false;
    };
    explicit TriTree(std::vector<Tri> tris) : tris_(std::move(tris)) {
        if (tris_.empty()) return;
        order_.resize(tris_.size());
        std::iota(order_.begin(), order_.end(), 0u);
        nodes_.reserve(tris_.size());
        build(0, order_.size(), 0);
        std::vector<Tri> sorted;
        sorted.reserve(tris_.size());
        for (const std::uint32_t i : order_) sorted.push_back(tris_[i]);
        tris_ = std::move(sorted);
    }
    // p から d (長さ 1) へ、near〜far の間で一番近い面まで。無ければ false。moves: その面も動く
    bool hit(Vec3 p, Vec3 d, float near_t, float far_t, float& t, bool& moves) const {
        if (nodes_.empty()) return false;
        const auto inverse = [](float v) { return std::fabs(v) > 1e-12f ? 1.0f / v : (v < 0.0f ? -1e12f : 1e12f); };
        const Vec3 inv{inverse(d.x), inverse(d.y), inverse(d.z)};
        std::uint32_t stack[64];
        int top = 0;
        stack[top++] = 0;
        float best = far_t;
        bool found = false;
        while (top > 0) {
            const Node& n = nodes_[stack[--top]];
            float lo = near_t, hi = best;
            for (int a = 0; a < 3; ++a) {
                const float s = (component(n.lo, a) - component(p, a)) * component(inv, a);
                const float e = (component(n.hi, a) - component(p, a)) * component(inv, a);
                lo = std::max(lo, std::min(s, e));
                hi = std::min(hi, std::max(s, e));
            }
            if (lo > hi) continue;
            if (n.count == 0) {
                if (top + 2 <= 64) {
                    stack[top++] = n.left;
                    stack[top++] = n.first;  // 右
                }
                continue;
            }
            for (std::uint32_t i = n.first; i < n.first + n.count; ++i) {
                const Tri& tri = tris_[i];
                const Vec3 h = cross(d, tri.v);
                const float det = dot(tri.u, h);
                if (std::fabs(det) < 1e-12f) continue;
                const float f = 1.0f / det;
                const Vec3 s = p - tri.a;
                const float u = f * dot(s, h);
                if (u < 0.0f || u > 1.0f) continue;
                const Vec3 q = cross(s, tri.u);
                const float v = f * dot(d, q);
                if (v < 0.0f || u + v > 1.0f) continue;
                const float at = f * dot(tri.v, q);
                if (at <= near_t || at >= best) continue;
                best = at;
                moves = tri.moves;
                found = true;
            }
        }
        t = best;
        return found;
    }

    // p から radius の中に箱が掛かる三角形ごとに fn(作るときの番号, 三角形)
    template <class Fn>
    void near_tris(Vec3 p, float radius, Fn&& fn) const {
        if (nodes_.empty()) return;
        std::uint32_t stack[64];
        int top = 0;
        stack[top++] = 0;
        while (top > 0) {
            const Node& n = nodes_[stack[--top]];
            float d2 = 0.0f;
            for (int a = 0; a < 3; ++a) {
                const float v = std::max({component(n.lo, a) - component(p, a), component(p, a) - component(n.hi, a), 0.0f});
                d2 += v * v;
            }
            if (d2 > radius * radius) continue;
            if (n.count == 0) {
                if (top + 2 <= 64) {
                    stack[top++] = n.left;
                    stack[top++] = n.first;
                }
                continue;
            }
            for (std::uint32_t i = n.first; i < n.first + n.count; ++i) fn(order_[i], tris_[i]);
        }
    }

private:
    struct Node {
        Vec3 lo, hi;
        std::uint32_t first = 0, count = 0;  // 葉: 三角形の範囲。枝 (count = 0): first = 右の子
        std::uint32_t left = 0;
    };
    std::uint32_t build(std::size_t from, std::size_t to, int depth) {
        const auto at = static_cast<std::uint32_t>(nodes_.size());
        nodes_.emplace_back();
        Vec3 lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f}, clo = lo, chi = hi;
        const auto grow = [](Vec3& l, Vec3& h, Vec3 p) {
            l = {std::min(l.x, p.x), std::min(l.y, p.y), std::min(l.z, p.z)};
            h = {std::max(h.x, p.x), std::max(h.y, p.y), std::max(h.z, p.z)};
        };
        const auto center = [&](std::uint32_t i) { return tris_[i].a + (tris_[i].u + tris_[i].v) * (1.0f / 3.0f); };
        for (std::size_t i = from; i < to; ++i) {
            const Tri& t = tris_[order_[i]];
            grow(lo, hi, t.a);
            grow(lo, hi, t.a + t.u);
            grow(lo, hi, t.a + t.v);
            grow(clo, chi, center(order_[i]));
        }
        Node n;
        n.lo = lo;
        n.hi = hi;
        if (to - from <= 4 || depth > 48) {
            n.first = static_cast<std::uint32_t>(from);
            n.count = static_cast<std::uint32_t>(to - from);
            nodes_[at] = n;
            return at;
        }
        const Vec3 span = chi - clo;
        const int axis = span.x >= span.y && span.x >= span.z ? 0 : (span.y >= span.z ? 1 : 2);
        const std::size_t mid = (from + to) / 2;
        std::nth_element(order_.begin() + static_cast<std::ptrdiff_t>(from), order_.begin() + static_cast<std::ptrdiff_t>(mid),
                         order_.begin() + static_cast<std::ptrdiff_t>(to), [&](std::uint32_t a, std::uint32_t b) {
                             return component(center(a), axis) < component(center(b), axis);
                         });
        n.left = build(from, mid, depth + 1);
        n.first = build(mid, to, depth + 1);
        nodes_[at] = n;
        return at;
    }
    std::vector<Tri> tris_;
    std::vector<std::uint32_t> order_;
    std::vector<Node> nodes_;
};

std::uint64_t mix_bits(std::uint64_t h, float v) {
    if (v == 0.0f) v = 0.0f;  // -0 と 0 を同じにする
    std::uint32_t b;
    std::memcpy(&b, &v, sizeof b);
    return (h ^ b) * 0x9e3779b97f4a7c15ull;
}

bool same_corner(const MeshVertex& a, const MeshVertex& b) {
    const auto eq3 = [](Vec3 p, Vec3 q) { return p.x == q.x && p.y == q.y && p.z == q.z; };
    return eq3(a.pos, b.pos) && eq3(a.normal, b.normal) && a.uv.x == b.uv.x && a.uv.y == b.uv.y && eq3(a.rest, b.rest) &&
           a.face.group == b.face.group && a.face.segment == b.face.segment && a.face.layer == b.face.layer && a.letter == b.letter;
}

// 塊を、頂点を共有する形 (walls + indices) にする
void share_corners(ExtrudedGlyph& g) {
    text3d::TriangleList list;
    if (!g.indices.empty() && g.caps.empty()) return;
    text3d::append_triangles(g, list);
    std::size_t slots = 16;
    while (slots < list.size() * 2) slots *= 2;
    constexpr std::uint32_t kEmpty = 0xffffffffu;
    std::vector<std::uint32_t> table(slots, kEmpty);
    text3d::TriangleList unique;
    std::vector<std::uint32_t> indices(list.size());
    for (std::size_t i = 0; i < list.size(); ++i) {
        const MeshVertex& v = list[i];
        std::uint64_t h = 0;
        for (const float f : {v.pos.x, v.pos.y, v.pos.z, v.normal.x, v.normal.y, v.normal.z, v.uv.x, v.uv.y}) h = mix_bits(h, f);
        std::size_t at = static_cast<std::size_t>(h >> 20) & (slots - 1);
        while (table[at] != kEmpty && !same_corner(unique[table[at]], v)) at = (at + 1) & (slots - 1);
        if (table[at] == kEmpty) {
            table[at] = static_cast<std::uint32_t>(unique.size());
            unique.push_back(v);
        }
        indices[i] = table[at];
    }
    g.walls = std::move(unique);
    g.caps.clear();
    g.indices = std::move(indices);
}

Vec3 along_face(Vec3 v, Vec3 n) { return v - n * dot(v, n); }

// 三角形の中で p に一番近い点
Vec3 closest_point(const TriTree::Tri& t, Vec3 p) {
    const auto on_edge = [&](Vec3 a, Vec3 d) {
        const float l = dot(d, d);
        return a + d * (l > 0.0f ? std::clamp(dot(p - a, d) / l, 0.0f, 1.0f) : 0.0f);
    };
    const Vec3 n = cross(t.u, t.v), q = p - t.a;
    const float nn = dot(n, n);
    if (nn > 0.0f) {
        const float u = dot(cross(q, t.v), n) / nn, v = dot(cross(t.u, q), n) / nn;
        if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f) return t.a + t.u * u + t.v * v;
    }
    Vec3 best = on_edge(t.a, t.u);
    for (const Vec3 c : {on_edge(t.a, t.v), on_edge(t.a + t.u, t.v - t.u)}) {
        if (dot(c - p, c - p) < dot(best - p, best - p)) best = c;
    }
    return best;
}

// 面 plane の画像の座標 (projected_uv と同じ) と、その傾き・画像 1 枚の大きさを決める。uu・vv: 形の uv の傾き (面に沿った向き)
void set_image(ReliefMesh::Plane& plane, UvProjection projection, const text3d::ProjectionFrame& frame, text3d::Vec2 uv, Vec3 rest,
               Vec3 n, Vec3 uu, Vec3 vv) {
    plane.coord = text3d::projected_uv(projection, uv, rest, n, frame);
    if (projection == UvProjection::Uv) {
        plane.cu = uu;
        plane.cv = vv;
        const float area = length(cross(uu, vv));
        plane.size = area > 1e-16f && std::isfinite(area) ? 1.0f / std::sqrt(area) : 0.0f;
        return;
    }
    const text3d::Vec2 zero = text3d::projected_uv(projection, uv, frame.center, n, frame);
    const auto slope = [&](Vec3 axis) { return text3d::projected_uv(projection, uv, frame.center + axis, n, frame) - zero; };
    const text3d::Vec2 x = slope({1, 0, 0}), y = slope({0, 1, 0}), z = slope({0, 0, 1});
    plane.cu = along_face({x.x, y.x, z.x}, n);
    plane.cv = along_face({x.y, y.y, z.y}, n);
    if (projection == UvProjection::Planar) {
        // 平面: 横を向いた面ほど画像が奥行きへ伸びる。伸びきった面は動かさない
        const float facing = std::fabs(n.z);
        plane.size = std::clamp((facing - 0.02f) / 0.18f, 0.0f, 1.0f) / (frame.inv_planar * std::sqrt(std::max(facing, 0.25f)));
    } else {
        plane.size = 1.0f / (frame.inv_box * std::sqrt(std::max({std::fabs(n.x), std::fabs(n.y), std::fabs(n.z)})));
    }
}

// 三角形の面積の重みを付けた、uv の傾き (面に沿った向き)。len = 面積の 2 倍で割ると傾きになる
void uv_slope(const MeshVertex& a, const MeshVertex& b, const MeshVertex& c, Vec3 n, float len, Vec3& gu, Vec3& gv) {
    const Vec3 g1 = cross(c.pos - a.pos, n) * (1.0f / len), g2 = cross(n, b.pos - a.pos) * (1.0f / len);
    const text3d::Vec2 d1 = b.uv - a.uv, d2 = c.uv - a.uv;
    gu = g1 * d1.x + g2 * d2.x;
    gv = g1 * d1.y + g2 * d2.y;
}

}  // namespace

std::shared_ptr<const ReliefMesh> prepare_relief(const TextMesh& mesh, const ReliefFaces& faces, const ReliefPlan& plan) {
    auto out = std::make_shared<ReliefMesh>();
    out->maps = faces.materials.size();
    out->edge = plan.max_edge;
    // 動かす塊だけを割る
    TextMesh part;
    std::vector<std::pair<bool, std::size_t>> from;
    if (!plan.empty()) {
        for (const bool border : {false, true}) {
            const auto& list = border ? mesh.borders : mesh.glyphs;
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (!moves(faces, list[i])) continue;
                part.glyphs.push_back(list[i]);
                share_corners(part.glyphs.back());
                from.emplace_back(border, i);
            }
        }
    }
    const float outward = faces.outward ? -1.0f : 1.0f;
    const text3d::ProjectionFrame frame = text3d::projection_frame(text3d::projection_bounds(mesh));
    // これより急に曲がる所 (曲がりの半径が深さの 1.5 倍より小さい所) は、深く彫るとつぶれるので、角の続きとして扱う
    const float tight = 1.0f / (1.5f * std::max(plan.max_depth, 1e-6f));
    const auto is_flat = [&](const MeshVertex& a, const MeshVertex& b, const MeshVertex& c) {
        const auto sharp = [&](const MeshVertex& s, const MeshVertex& e) {
            const float turn = std::acos(std::clamp(dot(s.normal, e.normal), -1.0f, 1.0f));
            return turn > 0.01f && turn > length(e.pos - s.pos) * tight;
        };
        return !sharp(a, b) && !sharp(b, c) && !sharp(c, a);
    };
    // 割る前の平らな面 (角の近くの点が、角の向こうの面として見る)
    std::vector<TriTree::Tri> face_tris;
    std::vector<std::uint32_t> face_piece;
    std::vector<Vec3> face_normal;  // 1 つめの頂点の法線 (彫る向きの逆)
    std::vector<std::uint8_t> face_layer;
    for (std::size_t i = 0; i < part.glyphs.size(); ++i) {
        const ExtrudedGlyph& g = part.glyphs[i];
        each_triangle(g, [&](const MeshVertex& a, const MeshVertex& b, const MeshVertex& c) {
            const Vec3 cr = cross(b.pos - a.pos, c.pos - a.pos);
            const float len = length(cr);
            ReliefMesh::Plane f;
            f.map = static_cast<std::int16_t>(map_of(faces, g, a));
            if (f.map < 0 || !(len > 1e-9f) || !is_flat(a, b, c)) return;
            Vec3 n = cr * (1.0f / len);
            if (dot(n, a.normal) < 0.0f) n = -n;
            Vec3 gu, gv;
            uv_slope(a, b, c, cr, len, gu, gv);
            f.pos = a.pos;
            f.normal = n * outward;
            set_image(f, plan.projections[static_cast<std::size_t>(f.map)], frame, a.uv, a.rest, n, gu * (1.0f / len), gv * (1.0f / len));
            out->faces.push_back(f);
            face_tris.push_back({a.pos, b.pos - a.pos, c.pos - a.pos, true});
            face_piece.push_back(static_cast<std::uint32_t>(i));
            face_normal.push_back(text3d::normalize(a.normal) * outward);
            face_layer.push_back(a.face.layer);
        });
    }
    SlicePlan slice;
    slice.max_edge = plan.max_edge;
    part = slice_mesh(part, slice);
    out->mesh = mesh;
    std::size_t total = 0;
    for (std::size_t i = 0; i < from.size(); ++i) {
        out->pieces.push_back({from[i].first, from[i].second, total});
        total += part.glyphs[i].walls.size();
        auto& list = from[i].first ? out->mesh.borders : out->mesh.glyphs;
        list[from[i].second] = std::move(part.glyphs[i]);
    }
    std::size_t tris = 0;
    for (const auto* list : {&out->mesh.glyphs, &out->mesh.borders}) {
        for (const ExtrudedGlyph& g : *list) tris += text3d::triangle_count(g);
    }
    out->mesh.triangle_count = tris;
    std::vector<ReliefMesh::Corner>& corners = out->corners;
    corners.resize(total);
    if (total == 0) return out;
    const auto piece_glyph = [&](const ReliefMesh::Piece& p) -> const ExtrudedGlyph& {
        return p.border ? out->mesh.borders[p.index] : out->mesh.glyphs[p.index];
    };

    // 同じ位置の頂点をまとめる
    std::size_t slots = 16;
    while (slots < total * 2) slots *= 2;
    constexpr std::uint32_t kEmpty = 0xffffffffu;
    std::vector<std::uint32_t> table(slots, kEmpty);
    // 位置 q の番号が入る (入っている) 所
    const auto slot_of = [&](Vec3 q) {
        std::size_t at = static_cast<std::size_t>(mix_bits(mix_bits(mix_bits(0, q.x), q.y), q.z) >> 20) & (slots - 1);
        const auto same = [&](std::uint32_t i) {
            const Vec3 o = out->points[i];
            return o.x == q.x && o.y == q.y && o.z == q.z;
        };
        while (table[at] != kEmpty && !same(table[at])) at = (at + 1) & (slots - 1);
        return at;
    };
    {
        out->points.reserve(total);
        for (const ReliefMesh::Piece& p : out->pieces) {
            const ExtrudedGlyph& g = piece_glyph(p);
            for (std::size_t k = 0; k < g.walls.size(); ++k) {
                const Vec3 q = g.walls[k].pos;
                const std::size_t at = slot_of(q);
                if (table[at] == kEmpty) {
                    table[at] = static_cast<std::uint32_t>(out->points.size());
                    out->points.push_back(q);
                }
                corners[p.first + k].point = table[at];
            }
        }
    }
    const std::size_t points = out->points.size();

    // なめらかに続く面をまとめる (面の続きを「角の向こうの面」と間違えないように)
    std::vector<std::uint32_t> surface(total);
    std::iota(surface.begin(), surface.end(), 0u);
    const auto surface_of = [&](std::uint32_t i) {
        while (surface[i] != i) i = surface[i] = surface[surface[i]];
        return i;
    };
    const auto join = [&](std::uint32_t a, std::uint32_t b) { surface[surface_of(a)] = surface_of(b); };

    // 三角形から: uv の傾き・真ん中 (厚みを測る始点を面の中へ寄せる)・角
    std::vector<float> weight(total, 0.0f);
    std::vector<Vec3> middle(total);
    std::vector<float> uses(total, 0.0f);
    for (const ReliefMesh::Piece& p : out->pieces) {
        const ExtrudedGlyph& g = piece_glyph(p);
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
            const std::size_t id[3] = {g.indices[i], g.indices[i + 1], g.indices[i + 2]};
            const MeshVertex& a = g.walls[id[0]];
            const MeshVertex& b = g.walls[id[1]];
            const MeshVertex& c = g.walls[id[2]];
            const Vec3 n = cross(b.pos - a.pos, c.pos - a.pos);
            const float len = length(n);
            const Vec3 mid = (a.pos + b.pos + c.pos) * (1.0f / 3.0f);
            for (const std::size_t k : id) {
                middle[p.first + k] = middle[p.first + k] + mid;
                uses[p.first + k] += 1.0f;
            }
            if (len > 1e-12f) {
                Vec3 gu, gv;  // 面積の重み付き
                uv_slope(a, b, c, n, len, gu, gv);
                for (const std::size_t k : id) {
                    ReliefMesh::Corner& q = corners[p.first + k];
                    q.uu = q.uu + gu;
                    q.uv = q.uv + gv;
                    weight[p.first + k] += len;
                }
            }
            if (!is_flat(a, b, c)) continue;
            for (const std::size_t k : id) {
                corners[p.first + k].flat = true;
                join(static_cast<std::uint32_t>(p.first + k), static_cast<std::uint32_t>(p.first + id[0]));
            }
        }
    }

    std::vector<TriTree::Tri> all;
    for (const auto* list : {&mesh.glyphs, &mesh.borders}) {
        for (const ExtrudedGlyph& g : *list) {
            each_triangle(g, [&](const MeshVertex& a, const MeshVertex& b, const MeshVertex& c) {
                all.push_back({a.pos, b.pos - a.pos, c.pos - a.pos, map_of(faces, g, a) >= 0});
            });
        }
    }
    const TriTree rays(std::move(all));
    const float near_t = std::max(plan.max_edge * 1e-2f, length(mesh.bounds.max - mesh.bounds.min) * 1e-5f);
    const float far_t = plan.max_depth / kReliefThickness;
    const auto has_layer = [&](std::size_t layer) {
        if (!faces.layered || layer >= mesh.layer_bounds.size()) return false;
        const text3d::Bounds& b = mesh.layer_bounds[layer];
        return b.max.x > b.min.x && b.max.y > b.min.y;
    };
    // 面の上の点 pos で彫る深さの上限 (反対側の面までの厚み)。inside: 面の中のほうの点、normal: 彫る向きの逆
    const auto limit_at = [&](Vec3 pos, Vec3 inside, Vec3 normal, std::size_t layer) {
        float limit = kNoLimit, t = 0.0f;
        bool both = false;
        if (rays.hit(pos + (inside - pos) * 0.2f, -normal, near_t, far_t, t, both)) {
            limit = t * (both ? kReliefThickness : kReliefThicknessOneSide);
        }
        // 縁取りに隠れる所の側面は動かさない (縁取りとの間にすき間が見えないように)
        if (std::fabs(normal.z) < 0.9f && has_layer(layer + 1)) {
            const text3d::Bounds& b = mesh.layer_bounds[layer + 1];
            limit = std::min(limit, std::max({b.min.z - pos.z, pos.z - b.max.z, 0.0f}) * 0.5f);
        }
        return limit;
    };
    for (const ReliefMesh::Piece& p : out->pieces) {
        const ExtrudedGlyph& g = piece_glyph(p);
        each_block(g.walls.size(), [&](std::size_t begin, std::size_t end) {
            for (std::size_t k = begin; k < end; ++k) {
                const MeshVertex& v = g.walls[k];
                ReliefMesh::Corner& c = corners[p.first + k];
                const Vec3 n = text3d::normalize(v.normal);
                c.pos = v.pos;
                c.normal = n * outward;
                c.map = static_cast<std::int16_t>(map_of(faces, g, v));
                const float w = weight[p.first + k];
                c.uu = w > 0.0f ? along_face(c.uu * (1.0f / w), n) : Vec3{};
                c.uv = w > 0.0f ? along_face(c.uv * (1.0f / w), n) : Vec3{};
                if (c.map < 0) continue;
                set_image(c, plan.projections[static_cast<std::size_t>(c.map)], frame, v.uv, v.rest, n, c.uu, c.uv);
                const Vec3 inside = uses[p.first + k] > 0.0f ? middle[p.first + k] * (1.0f / uses[p.first + k]) : v.pos;
                c.limit = limit_at(v.pos, inside, c.normal, v.face.layer);
            }
        });
        // 丸い所を、丸みの中心より奥まで彫ると裏返るので、中心までにする
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
            for (std::size_t k = 0; k < 3; ++k) {
                ReliefMesh::Corner& a = corners[p.first + g.indices[i + k]];
                ReliefMesh::Corner& b = corners[p.first + g.indices[i + (k + 1) % 3]];
                if (a.map < 0 || b.map < 0) continue;
                const Vec3 turn = b.normal - a.normal, along = b.pos - a.pos;
                const float bend = dot(turn, along), len2 = dot(along, along);
                if (!(bend > 1e-3f * std::sqrt(len2))) continue;
                const float radius = len2 / bend;
                a.radius = std::min(a.radius, radius);
                b.radius = std::min(b.radius, radius);
            }
        }
        for (std::size_t k = 0; k < g.walls.size(); ++k) {
            if (corners[p.first + k].flat) corners[p.first + k].radius = kNoLimit;
        }
        // 上限が急に変わると段になるので、離れた分の 0.7 倍より急には変わらないようにする
        const auto relax = [&](std::size_t i) {
            for (int k = 0; k < 3; ++k) {
                const std::size_t a = p.first + g.indices[i + static_cast<std::size_t>(k)];
                const std::size_t b = p.first + g.indices[i + static_cast<std::size_t>((k + 1) % 3)];
                if (corners[a].map < 0 || corners[b].map < 0) continue;
                const float step = 0.7f * length(out->points[corners[a].point] - out->points[corners[b].point]);
                corners[a].limit = std::min(corners[a].limit, corners[b].limit + step);
                corners[b].limit = std::min(corners[b].limit, corners[a].limit + step);
            }
        };
        const std::size_t count = g.indices.size() / 3;
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t i = 0; i < count; ++i) relax(i * 3);
            for (std::size_t i = count; i-- > 0;) relax(i * 3);
        }
    }

    // 位置 → 頂点
    out->first.assign(points + 1, 0);
    for (const ReliefMesh::Corner& c : corners) ++out->first[c.point + 1];
    for (std::size_t i = 0; i < points; ++i) out->first[i + 1] += out->first[i];
    out->corner_of.resize(total);
    {
        std::vector<std::uint32_t> at(out->first.begin(), out->first.end() - 1);
        for (std::size_t i = 0; i < total; ++i) out->corner_of[at[corners[i].point]++] = static_cast<std::uint32_t>(i);
    }
    for (std::size_t i = 0; i < points; ++i) {
        for (std::uint32_t a = out->first[i]; a < out->first[i + 1]; ++a) {
            for (std::uint32_t b = a + 1; b < out->first[i + 1]; ++b) {
                const std::uint32_t p = out->corner_of[a], q = out->corner_of[b];
                if (corners[p].flat && corners[q].flat && dot(corners[p].normal, corners[q].normal) > 0.9999f) join(p, q);
            }
        }
    }
    for (std::size_t i = 0; i < total; ++i) corners[i].surface = surface_of(static_cast<std::uint32_t>(i));
    std::vector<std::uint8_t> back(total, 0);
    for (const ReliefMesh::Piece& p : out->pieces) {
        const ExtrudedGlyph& g = piece_glyph(p);
        for (std::size_t k = 0; k < g.walls.size(); ++k) back[p.first + k] = g.walls[k].face.group == text3d::FaceGroup::Back ? 1 : 0;
    }
    each_block(points, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            for (std::uint32_t a = out->first[i]; a < out->first[i + 1]; ++a) {
                ReliefMesh::Corner& p = corners[out->corner_of[a]];
                for (std::uint32_t b = a + 1; b < out->first[i + 1]; ++b) {
                    ReliefMesh::Corner& q = corners[out->corner_of[b]];
                    const float c = dot(p.normal, q.normal);
                    // 表と裏が重なった面 (厚みの無い板): 裏は表と一緒に動く
                    if (c < -0.9f && p.active && q.active) (back[out->corner_of[a]] && !back[out->corner_of[b]] ? p : q).active = false;
                }
            }
        }
    });

    // 角の向こうの面
    {
        const TriTree tree(face_tris);
        const float reach = plan.max_depth, eps = plan.max_depth * 1e-3f;
        std::vector<std::array<ReliefMesh::Side, kMaxSides>> found(points);
        std::vector<std::uint8_t> count(points, 0);
        std::vector<std::uint32_t> face_surface(out->faces.size(), kEmpty);
        for (std::size_t f = 0; f < face_surface.size(); ++f) {
            const std::uint32_t i = table[slot_of(face_tris[f].a)];
            if (i == kEmpty) continue;
            for (std::uint32_t k = out->first[i]; k < out->first[i + 1]; ++k) {
                const ReliefMesh::Corner& c = corners[out->corner_of[k]];
                if (c.flat && dot(c.normal, face_normal[f]) > 0.9999f) face_surface[f] = c.surface;
            }
        }
        std::vector<std::uint32_t> piece_of(total);
        for (std::size_t i = 0; i < out->pieces.size(); ++i) {
            const std::size_t end = i + 1 < out->pieces.size() ? out->pieces[i + 1].first : total;
            std::fill(piece_of.begin() + static_cast<std::ptrdiff_t>(out->pieces[i].first), piece_of.begin() + static_cast<std::ptrdiff_t>(end),
                      static_cast<std::uint32_t>(i));
        }
        each_block(points, [&](std::size_t begin, std::size_t end) {
            struct Near {
                std::uint32_t face = 0;
                Vec3 normal, at;      // at: 三角形の中で、点を面へ下ろした所に一番近い点
                float below = 0.0f;   // 点が面の何 px 奥にあるか
                float beside = 0.0f;  // 点を面へ下ろした所が、三角形の外へ何 px 出ているか
            };
            std::vector<Near> list;
            for (std::size_t i = begin; i < end; ++i) {
                const Vec3 p = out->points[i];
                const std::uint32_t from_c = out->first[i], to_c = out->first[i + 1];
                bool flat = false;
                for (std::uint32_t k = from_c; k < to_c; ++k) flat = flat || corners[out->corner_of[k]].flat;
                const float same_face = flat ? 0.985f : 0.9999f;
                list.clear();
                tree.near_tris(p, reach * 2.0f, [&](std::uint32_t f, const TriTree::Tri& t) {
                    const ReliefMesh::Plane& face = out->faces[f];
                    const float below = dot(face.normal, face.pos - p);
                    if (below < -eps || below >= reach) return;
                    bool same_piece = false;
                    for (std::uint32_t k = from_c; k < to_c; ++k) {
                        const std::uint32_t c = out->corner_of[k];
                        const float turn = dot(corners[c].normal, face.normal);
                        if (turn > same_face || turn < -0.9f) return;  // 自分の面の続き・反対側の面
                        if (corners[c].flat && corners[c].surface == face_surface[f]) return;
                        same_piece = same_piece || piece_of[c] == face_piece[f];
                    }
                    if (!same_piece) return;
                    const Vec3 foot = p + face.normal * below;
                    const Vec3 at = closest_point(t, foot);
                    const Near n{f, face.normal, at, below, length(at - foot)};
                    for (Near& o : list) {
                        if (dot(o.normal, n.normal) > 0.9999f && std::fabs(o.below - n.below) < eps) {
                            if (n.beside < o.beside) o = n;
                            return;
                        }
                    }
                    if (n.beside < reach * 2.0f) list.push_back(n);
                });
                if (list.empty()) continue;
                std::sort(list.begin(), list.end(), [&](const Near& a, const Near& b) {
                    const float x = std::max(a.beside, eps), y = std::max(b.beside, eps);
                    return x != y ? x < y : (a.below != b.below ? a.below < b.below : a.face < b.face);
                });
                const Near* taken[kMaxSides] = {};
                std::size_t n = 0;
                for (const Near& f : list) {
                    if (n == kMaxSides) break;
                    // 面の端をどこまで延ばして見るか: 彫ると角は、2 つの面の間の角度の半分の向きへ動く
                    const auto miter = [](float c) { return std::sqrt(std::max(1.0f - c, 0.0f) / std::max(1.0f + c, 0.05f)); };
                    float close = -1.0f;
                    for (std::uint32_t k = from_c; k < to_c; ++k) close = std::max(close, dot(corners[out->corner_of[k]].normal, f.normal));
                    float allow = 2.0f * reach * miter(close);
                    for (std::size_t j = 0; j < n; ++j) {
                        const bool convex = dot(f.normal, f.at - taken[j]->at) >= -eps && dot(taken[j]->normal, taken[j]->at - f.at) >= -eps;
                        allow = std::min(allow, convex ? reach * miter(dot(f.normal, taken[j]->normal)) : 0.0f);
                    }
                    if (f.beside > allow + eps) continue;
                    taken[n] = &f;
                    const TriTree::Tri& t = face_tris[f.face];
                    const Vec3 to_middle = t.a + (t.u + t.v) * (1.0f / 3.0f) - f.at;
                    const float far_away = std::max(length(to_middle) / plan.max_edge, 1.0f);  // 割った三角形の大きさだけ、面の中へ
                    found[i][n++] = {f.face, limit_at(f.at, f.at + to_middle * (1.0f / far_away), f.normal, face_layer[f.face])};
                }
                count[i] = static_cast<std::uint8_t>(n);
            }
        });
        out->first_side.assign(points + 1, 0);
        for (std::size_t i = 0; i < points; ++i) {
            out->sides.insert(out->sides.end(), found[i].begin(), found[i].begin() + count[i]);
            out->first_side[i + 1] = static_cast<std::uint32_t>(out->sides.size());
        }
    }

    // 位置 → 三角形 (つぶれた三角形は除く)
    out->tris.reserve(tris * 3);
    for (const ReliefMesh::Piece& p : out->pieces) {
        const ExtrudedGlyph& g = piece_glyph(p);
        for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
            const std::uint32_t t[3] = {corners[p.first + g.indices[i]].point, corners[p.first + g.indices[i + 1]].point,
                                        corners[p.first + g.indices[i + 2]].point};
            if (t[0] != t[1] && t[1] != t[2] && t[2] != t[0]) out->tris.insert(out->tris.end(), t, t + 3);
        }
    }
    out->first_tri.assign(points + 1, 0);
    for (const std::uint32_t i : out->tris) ++out->first_tri[i + 1];
    for (std::size_t i = 0; i < points; ++i) out->first_tri[i + 1] += out->first_tri[i];
    out->tri_of.resize(out->tris.size());
    {
        std::vector<std::uint32_t> at(out->first_tri.begin(), out->first_tri.end() - 1);
        for (std::size_t i = 0; i < out->tris.size(); ++i) out->tri_of[at[out->tris[i]]++] = static_cast<std::uint32_t>(i / 3);
    }

    // 開いた縁 (三角形が 1 つしか無い辺) の位置を留める
    out->pinned.assign(points, 0);
    if (faces.keep_open_edges) {
        std::vector<std::uint64_t> edges;
        edges.reserve(total * 6);
        for (const ReliefMesh::Piece& p : out->pieces) {
            const ExtrudedGlyph& g = piece_glyph(p);
            for (std::size_t i = 0; i + 2 < g.indices.size(); i += 3) {
                for (std::size_t k = 0; k < 3; ++k) {
                    const std::uint32_t a = corners[p.first + g.indices[i + k]].point, b = corners[p.first + g.indices[i + (k + 1) % 3]].point;
                    if (a != b) edges.push_back((std::uint64_t{std::min(a, b)} << 32) | std::max(a, b));
                }
            }
        }
        std::sort(edges.begin(), edges.end());
        for (std::size_t i = 0; i < edges.size();) {
            std::size_t j = i;
            while (j < edges.size() && edges[j] == edges[i]) ++j;
            if (j - i == 1) {
                out->pinned[static_cast<std::size_t>(edges[i] >> 32)] = 1;
                out->pinned[static_cast<std::size_t>(edges[i] & 0xffffffffu)] = 1;
            }
            i = j;
        }
    }
    return out;
}

//---------------------------------------------------------------------
//	動かす
//---------------------------------------------------------------------
namespace {

// 裏返った三角形 (深く彫って折り重なった所) の点を、まわりの点の動く量の平均へ寄せて、裏返りを減らす。
// 寄せて裏返りが減る点だけを動かすので、角へ集まった (つぶれた) 所や、きれいに彫れた所は変わらない
void untangle(const ReliefMesh& r, std::vector<Vec3>& move) {
    constexpr int kPasses = 10;
    const std::size_t count = r.tris.size() / 3;
    // 点 i を d だけ動かしたとき、まわりの三角形が裏返っている面積
    const auto turned = [&](std::uint32_t tri, std::uint32_t i, Vec3 d) {
        const std::uint32_t* t = &r.tris[tri * std::size_t{3}];
        Vec3 m[3];
        for (std::size_t k = 0; k < 3; ++k) m[k] = t[k] == i ? d : move[t[k]];
        const Vec3 e1 = r.points[t[1]] - r.points[t[0]], e2 = r.points[t[2]] - r.points[t[0]];
        const Vec3 before = cross(e1, e2);
        const float area2 = dot(before, before);
        if (!(area2 > 0.0f)) return 0.0f;
        return std::max(-dot(before, cross(e1 + m[1] - m[0], e2 + m[2] - m[0])) / std::sqrt(area2), 0.0f);
    };
    const auto cost = [&](std::uint32_t i, Vec3 d) {
        float sum = 0.0f;
        for (std::uint32_t k = r.first_tri[i]; k < r.first_tri[i + 1]; ++k) sum += turned(r.tri_of[k], i, d);
        return sum;
    };
    std::vector<std::uint8_t> bad(count, 0);
    each_block(count, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) bad[i] = turned(static_cast<std::uint32_t>(i), 0xffffffffu, {}) > 0.0f ? 1 : 0;
    });
    std::vector<std::uint32_t> now, next;
    std::vector<std::uint8_t> queued(r.points.size(), 0);
    const auto push = [&](std::vector<std::uint32_t>& list, std::uint32_t i) {
        if (queued[i] || r.pinned[i]) return;
        queued[i] = 1;
        list.push_back(i);
    };
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t k = 0; bad[i] && k < 3; ++k) push(now, r.tris[i * 3 + k]);
    }
    const float tiny = r.edge * r.edge * 1e-4f;
    for (int pass = 0; pass < kPasses && !now.empty(); ++pass) {
        for (const std::uint32_t i : now) queued[i] = 0;
        next.clear();
        for (const std::uint32_t i : now) {
            const float old = cost(i, move[i]);
            if (!(old > tiny)) continue;
            Vec3 mean{};
            for (std::uint32_t k = r.first_tri[i]; k < r.first_tri[i + 1]; ++k) {
                const std::uint32_t* t = &r.tris[r.tri_of[k] * std::size_t{3}];
                mean = mean + move[t[0]] + move[t[1]] + move[t[2]] - move[i];
            }
            mean = mean * (0.5f / static_cast<float>(r.first_tri[i + 1] - r.first_tri[i]));
            const Vec3 half = (mean + move[i]) * 0.5f;
            const float a = cost(i, mean), b = cost(i, half);
            if (std::min(a, b) > old * 0.99f) continue;
            move[i] = a <= b ? mean : half;
            for (std::uint32_t k = r.first_tri[i]; k < r.first_tri[i + 1]; ++k) {
                for (std::size_t c = 0; c < 3; ++c) push(next, r.tris[r.tri_of[k] * std::size_t{3} + c]);
            }
        }
        now.swap(next);
    }
}

}  // namespace

TextMesh apply_relief(const ReliefMesh& r, const std::vector<ReliefMap>& maps) {
    TextMesh out = r.mesh;
    if (r.corners.empty()) return out;
    struct MapValue {
        const HeightImage* image = nullptr;
        text3d::UvMatrix uv;
        text3d::TextureWrap wrap = text3d::TextureWrap::Repeat;
        float depth = 0.0f;  // 画像 1 枚の大きさに対する深さ
        float span = 0.0f, hi = 1.0f;
    };
    std::vector<MapValue> values(r.maps);
    for (std::size_t i = 0; i < values.size() && i < maps.size(); ++i) {
        const ReliefMap& m = maps[i];
        if (!m.image || !m.image->values || m.image->values->empty() || !(m.scale > 0.0f)) continue;
        const float span = m.image->range.hi - m.image->range.lo;
        if (!(span > 1e-4f)) continue;
        values[i] = {m.image.get(), m.uv, m.wrap, std::min(m.scale, 1.0f) * matrix_shrink(m.uv), span, m.image->range.hi};
    }
    // 面 q を、点 x の所 (面へ下ろした所) で彫る深さ
    const auto depth_at = [&](const ReliefMesh::Plane& q, float limit, Vec3 x) {
        if (q.map < 0) return 0.0f;
        const MapValue& m = values[static_cast<std::size_t>(q.map)];
        const float full = m.depth * q.size;
        if (!m.image || !(full > 0.0f)) return 0.0f;
        const Vec3 d = x - q.pos;
        const text3d::Vec2 at{q.coord.x + dot(q.cu, d), q.coord.y + dot(q.cv, d)};
        const float h = m.image->sample(text3d::transform_uv(m.uv, at), m.wrap);
        return std::min(std::max(m.hi - h, 0.0f) * std::min(full, limit / m.span), q.radius);
    };
    const std::size_t points = r.points.size();
    std::vector<Vec3> move(points);
    each_block(points, [&](std::size_t begin, std::size_t end) {
        // 点が従う面。below: 点が面の何 px 奥にあるか (自分の面なら 0)
        struct Rule {
            const ReliefMesh::Plane* plane;
            float limit, below;
            bool flat;
        };
        std::vector<Rule> rules, use;
        std::vector<CarvePlane> planes;
        // 彫った面どうしが出会う所へ、p を動かす量。面の高さは、動いた先で読む (画像は元の場所にとどまる)。
        // 向こうの面があるときは、2 つの面を延ばして交わらせた角から始める: 角へ寄る点が、どこから来ても同じ所に着くように
        const auto meet = [&](Vec3 p, const std::vector<Rule>& list) {
            Vec3 axes[3], start{};
            int n = 0;
            for (const Rule& q : list) {
                if (!q.flat || n == 3) continue;
                Vec3 a = q.plane->normal;
                for (int k = 0; k < n; ++k) a = a - axes[k] * dot(a, axes[k]);
                const float len = length(a);
                if (len < 0.15f) continue;
                axes[n] = a * (1.0f / len);
                start = start + axes[n] * ((q.below - dot(q.plane->normal, start)) / len);
                ++n;
            }
            Vec3 d = start;
            planes.resize(list.size());
            for (int pass = 0; pass < 8; ++pass) {
                float change = 0.0f;
                for (std::size_t k = 0; k < list.size(); ++k) {
                    const Rule& q = list[k];
                    float want = depth_at(*q.plane, q.limit, p + d) - q.below + dot(q.plane->normal, start);
                    if (pass > 2) want = 0.5f * (want + planes[k].depth);  // 行ったり来たりするときは間を取る
                    change = pass > 0 ? std::max(change, std::fabs(want - planes[k].depth)) : kNoLimit;
                    planes[k] = {q.plane->normal, want};
                }
                if (change < r.edge * 0.01f) break;
                d = start + carve_offset(planes.data(), planes.size());
            }
            return d;
        };
        for (std::size_t i = begin; i < end; ++i) {
            if (r.pinned[i]) continue;
            const Vec3 p = r.points[i];
            rules.clear();
            bool flat = false;
            for (std::uint32_t k = r.first[i]; k < r.first[i + 1]; ++k) {
                const ReliefMesh::Corner& c = r.corners[r.corner_of[k]];
                if (!c.active) continue;
                rules.push_back({&c, c.limit, 0.0f, c.flat});
                flat = flat || c.flat;
            }
            const std::size_t own = rules.size();
            for (std::uint32_t k = r.first_side[i]; k < r.first_side[i + 1]; ++k) {
                const ReliefMesh::Plane& f = r.faces[r.sides[k].face];
                rules.push_back({&f, r.sides[k].limit, dot(f.normal, f.pos - p), true});
            }
            if (rules.size() == own) {
                move[i] = meet(p, rules);
                continue;
            }
            use.assign(rules.begin(), rules.begin() + static_cast<std::ptrdiff_t>(own));
            if (!flat) {
                // 丸みの上: 自分だけで彫って向こうの面にぶつからなければ、角へは寄せない
                const Vec3 d = meet(p, use);
                bool free = true;
                for (std::size_t k = own; k < rules.size(); ++k) {
                    const Rule& q = rules[k];
                    free = free && q.below - dot(q.plane->normal, d) >= depth_at(*q.plane, q.limit, p + d) - r.edge * 0.01f;
                }
                if (free) {
                    move[i] = d;
                    continue;
                }
            }
            // 丸みが無くなるほど深く彫った所は、両側の平らな面が出会う角にそろえる
            use.assign(rules.begin() + (flat ? 0 : static_cast<std::ptrdiff_t>(own)), rules.end());
            const std::size_t keep = flat ? own : 0;
            for (;;) {
                const Vec3 d = meet(p, use);
                // 角より内側にある点は、その面には従わない
                const std::size_t before = use.size();
                for (std::size_t k = use.size(); k-- > keep;) {
                    if (dot(use[k].plane->normal, d) >= 0.0f) use.erase(use.begin() + static_cast<std::ptrdiff_t>(k));
                }
                if (use.size() == before || use.size() == keep) {
                    move[i] = use.size() == before ? d : (keep > 0 ? meet(p, use) : Vec3{});
                    break;
                }
            }
        }
    });
    untangle(r, move);
    for (const ReliefMesh::Piece& p : r.pieces) {
        ExtrudedGlyph& g = p.border ? out.borders[p.index] : out.glyphs[p.index];
        each_block(g.walls.size(), [&](std::size_t begin, std::size_t end) {
            for (std::size_t k = begin; k < end; ++k) {
                const ReliefMesh::Corner& c = r.corners[p.first + k];
                const Vec3 d = move[c.point];
                MeshVertex& v = g.walls[k];
                v.pos = v.pos + d;
                const Vec3 slide = along_face(d, c.normal);
                v.rest = v.rest + slide;
                v.uv = {v.uv.x + dot(c.uu, slide), v.uv.y + dot(c.uv, slide)};
            }
        });
    }
    return out;
}

}  // namespace scene3d
