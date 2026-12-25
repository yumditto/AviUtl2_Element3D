#include "scene3d/scatter_surface.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <unordered_set>
#include <utility>

#include "scatter_internal.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/model.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/shadow.hpp"
#include "text3d/parallel.hpp"

namespace scene3d {

using namespace scatter_detail;
using text3d::Bounds;
using text3d::Mat3;
using text3d::Mat4;
using text3d::MeshVertex;
using text3d::Vec3;

namespace {

constexpr int kMaxDepth = 64;
constexpr double kDensityArea = 100.0 * 100.0;   // 密度の 1 マス (px²)
constexpr std::uint32_t kMaxTries = 400000;      // 面の向き・間隔に合わない番号を飛ばしながら試す回数の上限
constexpr std::uint32_t kGiveUp = 20000;         // 1 つも置けないまま、この回数でやめる (向きの合う面が無い)

Vec3 point_of(const Mat4& m, const Vec3& p) {
    return {m.m[0][0] * p.x + m.m[0][1] * p.y + m.m[0][2] * p.z + m.m[0][3], m.m[1][0] * p.x + m.m[1][1] * p.y + m.m[1][2] * p.z + m.m[1][3],
            m.m[2][0] * p.x + m.m[2][1] * p.y + m.m[2][2] * p.z + m.m[2][3]};
}
Mat3 linear_of(const Mat4& m) {
    Mat3 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) r.m[i][j] = m.m[i][j];
    }
    return r;
}
Vec3 row_of(const Mat3& m, int i) { return {m.m[i][0], m.m[i][1], m.m[i][2]}; }
Vec3 column_of(const Mat3& m, int j) { return {m.m[0][j], m.m[1][j], m.m[2][j]}; }
float determinant(const Mat3& m) { return dot(row_of(m, 0), cross(row_of(m, 1), row_of(m, 2))); }

// 面に垂直なまま移した法線 (外向きのまま。長さは 1 でない)
Vec3 turned_normal(const Mat3& m, const Vec3& n) {
    const Vec3 a = row_of(m, 0), b = row_of(m, 1), c = row_of(m, 2);
    const Vec3 out{dot(cross(b, c), n), dot(cross(c, a), n), dot(cross(a, b), n)};
    return dot(a, cross(b, c)) < 0.0f ? -out : out;  // 裏返す行列でも外向きに
}

// a を b に重ねる最小の回転 (どちらも単位ベクトル)。真逆なら side (a に垂直) のまわりに半回転
Mat3 shortest_turn(const Vec3& a, const Vec3& b, const Vec3& side) {
    const float c = dot(a, b);
    if (c < -0.99999f) {
        const Vec3 s = side;
        return {{{2.0f * s.x * s.x - 1.0f, 2.0f * s.x * s.y, 2.0f * s.x * s.z},
                 {2.0f * s.y * s.x, 2.0f * s.y * s.y - 1.0f, 2.0f * s.y * s.z},
                 {2.0f * s.z * s.x, 2.0f * s.z * s.y, 2.0f * s.z * s.z - 1.0f}}};
    }
    const Vec3 v = cross(a, b);
    const float k = 1.0f / (1.0f + c);
    return {{{v.x * v.x * k + c, v.x * v.y * k - v.z, v.x * v.z * k + v.y},
             {v.y * v.x * k + v.z, v.y * v.y * k + c, v.y * v.z * k - v.x},
             {v.z * v.x * k - v.y, v.z * v.y * k + v.x, v.z * v.z * k + c}}};
}

//---------------------------------------------------------------------
//	オブジェクトのつながり
//---------------------------------------------------------------------
const Object* parent_of(const Scene& scene, const Object& o, const SceneIds* ids) {
    return o.parent.empty() ? nullptr : find_object(scene, o.parent, ids);
}

bool is_inside(const Scene& scene, const Object& ancestor, const Object& o, const SceneIds* ids) {
    const Object* cur = parent_of(scene, o, ids);
    for (int depth = 0; cur && depth < kMaxDepth; ++depth, cur = parent_of(scene, *cur, ids)) {
        if (cur == &ancestor) return true;
    }
    return false;
}

// a と b の、一番近い共通の親 (自分も含む)。無ければ null (ワールド)
const Object* common_parent(const Scene& scene, const Object& a, const Object& b, const SceneIds* ids) {
    const Object* cur = &a;
    for (int depth = 0; cur && depth < kMaxDepth; ++depth, cur = parent_of(scene, *cur, ids)) {
        if (cur->id == b.id || is_inside(scene, *cur, b, ids)) return cur;
    }
    return nullptr;
}

// o の座標 → 親 stop の座標 (null ならワールド)。o が stop なら単位行列
Mat4 matrix_to(const Scene& scene, const Object& o, const Object* stop, const SceneIds* ids) {
    Mat4 m;
    const Object* cur = &o;
    for (int depth = 0; cur && cur != stop && depth < kMaxDepth; ++depth, cur = parent_of(scene, *cur, ids)) {
        m = cur == &o ? transform_matrix(cur->transform) : transform_matrix(cur->transform) * m;
    }
    return m;
}

// o の親の座標 → 親 stop の座標 (親が stop なら単位行列) と、その拡大率
struct ParentMatrix {
    Mat4 to;
    float scale = 1.0f;
};
ParentMatrix parent_matrix(const Scene& scene, const Object& o, const Object* stop, const SceneIds* ids) {
    ParentMatrix r;
    const Object* parent = &o == stop ? nullptr : parent_of(scene, o, ids);
    if (!parent || parent == stop) return r;
    r.to = matrix_to(scene, *parent, stop, ids);
    r.scale = finite_or(std::cbrt(std::abs(determinant(linear_of(r.to)))), 1.0f);
    return r;
}

Mat4 with_unit(Mat4 m, float s) {  // 形の座標の大きさ (model_draw_scale) を先に掛ける
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) m.m[i][j] *= s;
    }
    return m;
}

// 組み合わせの一番外 (組み合わせていなければ自分)
const Object& outermost(const Scene& scene, const Object& o, const SceneIds* ids) {
    const StackRoot root = stack_root(scene, o, ids);
    return root.object ? *root.object : o;
}

bool scattered(const Object& root) { return can_combine(root) && scatter_step(root); }

// target の表面になる形。中のものは、target より下で隠していないものだけ (target 自身は隠していてもよい)
std::vector<const Object*> surface_objects(const Scene& scene, const Object& target, const Object& host, const SceneIds* ids) {
    std::vector<const Object*> out;
    const Object* own = is_group(target) ? nullptr : stack_root(scene, target, ids).object;
    for (const Object& o : scene.objects) {
        if (!has_shape(o)) continue;
        const Object& root = outermost(scene, o, ids);
        if (&o != &target) {
            if (!is_inside(scene, target, o, ids)) continue;
            // 形の中のふつうの子は別のオブジェクト。組み合わせている形だけ
            if (!is_group(target) && (!own || &root != own)) continue;
            bool hidden = is_disabled_tool(scene, o, ids);
            const Object* cur = &o;
            for (int depth = 0; cur && cur != &target && depth < kMaxDepth; ++depth, cur = parent_of(scene, *cur, ids)) {
                hidden = hidden || !cur->visible || !cur->in_range;
            }
            if (hidden) continue;
        }
        if (root.id == host.id || scattered(root)) continue;
        out.push_back(&o);
    }
    return out;
}

//---------------------------------------------------------------------
//	三角形の表
//---------------------------------------------------------------------
// 形の三角形の並び (glyphs → borders、壁 → ふた)
struct TriangleRun {
    const text3d::TriangleList* list = nullptr;
    const std::vector<std::uint32_t>* indices = nullptr;  // 頂点を共有する形なら番号
    std::size_t first = 0;                                // 前の並びまでの三角形の数
    bool double_sided = false;

    std::size_t count() const { return (indices ? indices->size() : list->size()) / 3; }
    const MeshVertex& vertex(std::size_t triangle, std::size_t corner) const {
        const std::size_t i = triangle * 3 + corner;
        return (*list)[indices ? (*indices)[i] : i];
    }
};
std::vector<TriangleRun> triangle_runs(const text3d::TextMesh& mesh) {
    std::vector<TriangleRun> out;
    std::size_t n = 0;
    const auto add = [&](const text3d::TriangleList& list, const std::vector<std::uint32_t>* indices, bool both) {
        const TriangleRun run{&list, indices, n, both};
        if (run.count() == 0) return;
        n += run.count();
        out.push_back(run);
    };
    for (const auto* glyphs : {&mesh.glyphs, &mesh.borders}) {
        for (const text3d::ExtrudedGlyph& g : *glyphs) {
            add(g.walls, g.indices.empty() ? nullptr : &g.indices, g.double_sided);
            add(g.caps, nullptr, g.double_sided);
        }
    }
    return out;
}

// 面積の足し算の表 (sum[i] = i 番目の三角形までの合計)。stretch: 軸ごとの拡大率の比
using AreaTable = std::vector<double>;
std::shared_ptr<const AreaTable> area_table(const BuiltShape& shape, const std::vector<TriangleRun>& runs, const Vec3& stretch) {
    static Recent<std::shared_ptr<const AreaTable>> recent(8);
    std::string key;
    append_raw(key, shape.version);
    append_vec(key, stretch);
    if (const auto found = recent.find(key)) return *found;
    auto table = std::make_shared<AreaTable>();
    table->reserve(runs.empty() ? 0 : runs.back().first + runs.back().count());
    double sum = 0.0;
    const auto pull = [&](const Vec3& v) { return Vec3{v.x * stretch.x, v.y * stretch.y, v.z * stretch.z}; };
    for (const TriangleRun& run : runs) {
        for (std::size_t t = 0; t < run.count(); ++t) {
            const Vec3 a = run.vertex(t, 0).pos;
            const float area = text3d::length(cross(pull(run.vertex(t, 1).pos - a), pull(run.vertex(t, 2).pos - a))) * 0.5f;
            if (std::isfinite(area)) sum += static_cast<double>(area);
            table->push_back(sum);
        }
    }
    recent.put(std::move(key), table);
    return table;
}

// 置く面 1 つ分の、三角形を選ぶための値
struct PieceTable {
    const SurfacePiece* piece = nullptr;
    std::vector<TriangleRun> runs;
    std::shared_ptr<const AreaTable> areas;
    double area = 0.0;    // 置く座標での面積 (px²)
    double weight = 0.0;  // 選ぶときの重み (回しただけでは変わらないように丸めた面積)
    Mat3 linear;
};
std::vector<PieceTable> piece_tables(const SurfaceRequest& r) {
    std::vector<PieceTable> out;
    for (const SurfacePiece& p : r.pieces) {
        PieceTable t;
        t.piece = &p;
        t.runs = triangle_runs(*p.shape->mesh);
        t.linear = linear_of(p.to);
        const Vec3 size{text3d::length(column_of(t.linear, 0)), text3d::length(column_of(t.linear, 1)), text3d::length(column_of(t.linear, 2))};
        const float most = std::max({size.x, size.y, size.z});
        if (t.runs.empty() || !(most > 0.0f) || !std::isfinite(most)) continue;
        // 回転の計算の誤差で選ぶ三角形が変わらないように、比と大きさを丸める
        const auto ratio = [&](float v) { return std::round(v / most * 1024.0f) / 1024.0f; };
        t.areas = area_table(*p.shape, t.runs, {ratio(size.x), ratio(size.y), ratio(size.z)});
        if (t.areas->empty() || !(t.areas->back() > 0.0)) continue;
        t.area = t.areas->back() * static_cast<double>(most) * static_cast<double>(most);
        t.weight = t.areas->back() * std::exp2(std::round(std::log2(static_cast<double>(most)) * 256.0) / 128.0);
        out.push_back(std::move(t));
    }
    return out;
}

// 面の上の 1 点 (置く座標)。向きが合わなければ normal が 0
struct SurfacePoint {
    Vec3 at, normal;
};
// toward の向きから、傾きが limit (cos) の中の面だけ。toward が null なら全部
SurfacePoint surface_point(const std::vector<PieceTable>& tables, double total, float a, float b, float c, const Vec3* toward, float limit) {
    // どの面か → どの三角形か
    double left = static_cast<double>(a) * total;
    std::size_t k = 0;
    while (k + 1 < tables.size() && left >= tables[k].weight) left -= tables[k++].weight;
    const PieceTable& t = tables[k];
    const AreaTable& sum = *t.areas;
    const double want = left / t.weight * sum.back();
    const std::size_t found = std::min(static_cast<std::size_t>(std::upper_bound(sum.begin(), sum.end(), want) - sum.begin()), sum.size() - 1);
    const auto run = std::prev(std::upper_bound(t.runs.begin(), t.runs.end(), found, [](std::size_t i, const TriangleRun& r) { return i < r.first; }));
    // 三角形の中のどこか
    const float s = std::sqrt(b), w[3] = {1.0f - s, s * (1.0f - c), s * c};
    Vec3 rest, normal, corner[3];
    for (std::size_t i = 0; i < 3; ++i) {
        const MeshVertex& v = run->vertex(found - run->first, i);
        corner[i] = v.pos;
        rest = rest + v.pos * w[i];
        normal = normal + v.normal * w[i];
    }
    if (!(text3d::length(normal) > 1e-6f)) normal = cross(corner[1] - corner[0], corner[2] - corner[0]);
    t.piece->deform.vertex(rest, normal);
    SurfacePoint out;
    normal = text3d::normalize(turned_normal(t.linear, normal));
    if (toward) {
        const float along = dot(normal, *toward);
        if (run->double_sided && along < 0.0f) normal = -normal;  // 裏からも見える面は、向きの合う側へ
        if (!(dot(normal, *toward) >= limit - 1e-5f)) return out;
    }
    out.normal = normal;
    Vec3 at;  // 描く三角形の上の点
    for (std::size_t i = 0; i < 3; ++i) at = at + t.piece->deform.point(corner[i]) * w[i];
    out.at = point_of(t.piece->to, at);
    return out;
}

//---------------------------------------------------------------------
//	散らす物の、面に付ける所
//---------------------------------------------------------------------
// host の形の、向き down (ピボットの座標) に一番遠い所までの長さ (ピボットから)
float lowest_point(const Scene& scene, const Object& host, const Vec3& down, const Vec3& pivot, const ShapeLookup& shape_of, const SceneIds* ids) {
    struct Part {
        std::shared_ptr<const BuiltShape> shape;
        Mat4 to;
        DrawDeform deform;
    };
    std::vector<Part> parts;
    std::string key;
    append_vec(key, down);
    append_vec(key, pivot);
    float unit = model_draw_scale(host);
    if (!std::isfinite(unit) || unit <= 0.0f) unit = 1.0f;
    for (const Object& o : scene.objects) {
        if (!has_shape(o)) continue;
        const StackRoot root = stack_root(scene, o, ids);
        if (o.id != host.id && !(root.object && root.object->id == host.id)) continue;
        Part p;
        p.shape = shape_of(o);
        if (!p.shape || !p.shape->mesh || p.shape->mesh->empty()) continue;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 4; ++j) p.to.m[i][j] = (root.object ? root.to.m[i][j] : p.to.m[i][j]) * unit;
        }
        p.deform = draw_deform(scene, o, *p.shape->mesh, ids);
        append_raw(key, p.shape->version);
        append_mat(key, p.to);
        append_ops(key, p.deform.ops);
        parts.push_back(std::move(p));
    }
    static Recent<float> recent(16);
    if (const auto found = recent.find(key)) return *found;
    float most = -std::numeric_limits<float>::infinity();
    for (const Part& p : parts) {
        const Vec3 row{down.x * p.to.m[0][0] + down.y * p.to.m[1][0] + down.z * p.to.m[2][0],
                       down.x * p.to.m[0][1] + down.y * p.to.m[1][1] + down.z * p.to.m[2][1],
                       down.x * p.to.m[0][2] + down.y * p.to.m[1][2] + down.z * p.to.m[2][2]};
        const float base = down.x * p.to.m[0][3] + down.y * p.to.m[1][3] + down.z * p.to.m[2][3] - dot(down, pivot);
        for (const auto* glyphs : {&p.shape->mesh->glyphs, &p.shape->mesh->borders}) {
            for (const text3d::ExtrudedGlyph& g : *glyphs) {
                for (const text3d::TriangleList* list : {&g.walls, &g.caps}) {
                    if (p.deform.empty()) {
                        for (const MeshVertex& v : *list) most = std::max(most, dot(row, v.pos) + base);
                    } else {
                        text3d::TriangleList moved = *list;
                        p.deform.move(moved);
                        for (const MeshVertex& v : moved) most = std::max(most, dot(row, v.pos) + base);
                    }
                }
            }
        }
    }
    if (!std::isfinite(most)) most = 0.0f;
    recent.put(std::move(key), most);
    return most;
}

}  // namespace

const char* surface_facing_label(SurfaceFacing facing) {
    switch (facing) {
    case SurfaceFacing::All: return "すべて";
    case SurfaceFacing::Up: return "上";
    case SurfaceFacing::Front: return "正面";
    }
    return "";
}

const char* surface_contact_label(SurfaceContact contact) {
    switch (contact) {
    case SurfaceContact::Bottom: return "底";
    case SurfaceContact::Back: return "背面";
    case SurfaceContact::Pivot: return "ピボット";
    }
    return "";
}

bool can_scatter_on(const Scene& scene, const Object& host, const Object& target, const SceneIds* ids) {
    if (host.id == target.id || !(has_shape(target) || is_group(target))) return false;
    const Object& root = outermost(scene, target, ids);
    return root.id != host.id && !scattered(root);
}

const Object* scatter_surface_object(const Scene& scene, const Object& host, const ScatterSettings& s, const SceneIds* ids) {
    if (!s.on_surface() || s.surface.empty()) return nullptr;
    const Object* target = find_object(scene, s.surface, ids);
    return target && can_scatter_on(scene, host, *target, ids) ? target : nullptr;
}

std::vector<std::string> scatter_surface_choices(const Scene& scene, const Object& host) {
    std::vector<std::string> out;
    const SceneIds ids(scene);
    for (const Object& o : scene.objects) {
        if (can_scatter_on(scene, host, o, &ids)) out.push_back(o.id);
    }
    return out;
}

std::vector<std::string_view> scatter_surface_ids(const Scene& scene) {
    std::vector<std::string_view> out;
    for (const Object& o : scene.objects) {
        const Deformer* step = can_combine(o) ? scatter_step(o) : nullptr;
        if (step && step->scatter.on_surface() && !step->scatter.surface.empty()) out.push_back(step->scatter.surface);
    }
    return out;
}

std::shared_ptr<const SurfaceRequest> make_surface_request(const Scene& scene, const Object& host, const ScatterSettings& s,
                                                           const Object& target, const ShapeLookup& shape_of, const SceneIds* ids) {
    auto r = std::make_shared<SurfaceRequest>();
    const Object* base = common_parent(scene, target, host, ids);
    // 置くオブジェクトの行列を、拡大率 (置く座標にも掛ける) と、位置・回転 (carry だけに掛ける) に分ける
    Transform size, place;
    Mat4 to_base;  // 置く座標 → 共通の親の座標
    if (&target != base) {
        const ParentMatrix above = parent_matrix(scene, target, base, ids);
        size.pivot = target.transform.pivot;
        size.scale = finite_or(target.transform.scale, {1.0f, 1.0f, 1.0f}) * above.scale;
        place.position = target.transform.position;
        place.rotation = target.transform.rotation;
        const float back = above.scale > 0.0f ? 1.0f / above.scale : 1.0f;
        place.scale = {back, back, back};
        to_base = above.to * transform_matrix(place);
    }
    const Mat4 sized = &target != base ? transform_matrix(size) : Mat4{};
    for (const Object* o : surface_objects(scene, target, host, ids)) {
        SurfacePiece p;
        p.shape = shape_of(*o);
        if (!p.shape || !p.shape->mesh || p.shape->mesh->empty()) continue;
        p.to = with_unit(o == &target ? sized : sized * matrix_to(scene, *o, &target, ids), model_draw_scale(*o));
        p.deform = draw_deform(scene, *o, *p.shape->mesh, ids);
        r->pieces.push_back(std::move(p));
    }
    const bool host_is_base = base && base->id == host.id;
    if (const std::optional<Mat4> from = host_is_base ? Mat4{} : inverse_transform(matrix_to(scene, host, base, ids))) r->carry = *from * to_base;
    if (const Vec3 front = turned_normal(linear_of(sized), {0.0f, 0.0f, -1.0f}); text3d::length(front) > 0.0f) r->front = text3d::normalize(front);
    // ワールドの上。回転の計算の誤差で毎回作り直さないように丸める
    if (const std::optional<Mat4> from = inverse_transform(base ? world_matrix(scene, *base, ids) * to_base : to_base)) {
        const Vec3 up = text3d::normalize(linear_of(*from) * Vec3{0.0f, -1.0f, 0.0f});
        const auto coarse = [](float v) { return std::round(v * 8192.0f) / 8192.0f + 0.0f; };  // + 0: -0 を 0 にそろえる
        r->up = text3d::normalize({coarse(up.x), coarse(up.y), coarse(up.z)});
    }
    // 立てた向き: 散布の「回転」→ 散らす物の拡大率・回転 → 背面を付けるなら、背面を下へ
    const Transform& t = host.transform;
    const Vec3 turn = finite_or(t.rotation, {}), more = finite_or(s.rotation, {});
    const Vec3 grow = finite_or(t.scale, {1.0f, 1.0f, 1.0f}) * (host_is_base ? 1.0f : parent_matrix(scene, host, base, ids).scale);
    Mat3 own = text3d::rotation_xyz(turn.x, turn.y, turn.z);
    for (auto& row : own.m) {
        row[0] *= grow.x;
        row[1] *= grow.y;
        row[2] *= grow.z;
    }
    r->posed = own * text3d::rotation_xyz(more.x, more.y, more.z);
    if (s.contact == SurfaceContact::Back) r->posed = Mat3{{{1, 0, 0}, {0, 0, 1}, {0, -1, 0}}} * r->posed;  // 奥 (+z) → 下 (+y)
    if (s.contact != SurfaceContact::Pivot) r->lowest = lowest_point(scene, host, row_of(r->posed, 1), finite_or(t.pivot, {}), shape_of, ids);
    return r;
}

std::optional<Bounds> surface_bounds(const SurfaceRequest& r) {
    std::optional<Bounds> out;
    if (!r.carry) return out;
    for (const SurfacePiece& p : r.pieces) {
        const Bounds b = transform_bounds(p.deform.shape_box(p.shape->mesh->bounds), *r.carry * p.to);
        if (!out) {
            out = b;
            continue;
        }
        out->min = {std::min(out->min.x, b.min.x), std::min(out->min.y, b.min.y), std::min(out->min.z, b.min.z)};
        out->max = {std::max(out->max.x, b.max.x), std::max(out->max.y, b.max.y), std::max(out->max.z, b.max.z)};
    }
    return out;
}

void scatter_detail::append_surface_key(std::string& k, const ScatterSettings& s, const SurfaceRequest& r) {
    append_raw(k, s.by_density ? 1 : 0);
    if (s.by_density) append_raw(k, s.density);
    append_raw(k, static_cast<int>(s.facing));
    if (s.facing != SurfaceFacing::All) append_raw(k, s.slope);
    if (s.facing == SurfaceFacing::Front) append_vec(k, r.front);
    if (s.facing == SurfaceFacing::Up || s.align < 100.0f) append_vec(k, r.up);
    for (const float f : {s.align, s.lift, r.lowest}) append_raw(k, f);
    for (int i = 0; i < 3; ++i) append_vec(k, row_of(r.posed, i));
    for (const SurfacePiece& p : r.pieces) {
        append_raw(k, p.shape->version);
        append_mat(k, p.to);
        append_ops(k, p.deform.ops);
        if (p.deform.in_group) append_mat(k, p.deform.to);
    }
}

std::vector<CopyMatrix> surface_matrices(const ScatterSettings& s, const SurfaceRequest& r, const Vec3& pivot) {
    std::vector<CopyMatrix> out;
    const std::vector<PieceTable> tables = piece_tables(r);
    double area = 0.0, total = 0.0;
    for (const PieceTable& t : tables) {
        area += t.area;
        total += t.weight;
    }
    if (!(total > 0.0)) return out;
    // 密度: 面の全部の広さ分の番号を試し、向きの合う所だけに置く (向きの合う面の広さに比例する)
    const std::size_t want = static_cast<std::size_t>(s.by_density ? kMaxCopies : scatter_target(s));
    const double count = area / kDensityArea * std::max(static_cast<double>(finite_or(s.density, 0.0f)), 0.0);
    const std::uint32_t tries = s.by_density ? static_cast<std::uint32_t>(std::min(std::floor(count + 0.5), static_cast<double>(kMaxTries))) : kMaxTries;
    const float limit = std::cos(text3d::degrees_to_radians(std::clamp(finite_or(s.slope, 180.0f), 0.0f, 180.0f)));
    const Vec3* const toward = s.facing == SurfaceFacing::All ? nullptr : (s.facing == SurfaceFacing::Front ? &r.front : &r.up);
    const float align = std::clamp(finite_or(s.align, 100.0f), 0.0f, 100.0f) / 100.0f, lift = finite_or(s.lift, 0.0f);
    const CopyVariation vary(s);
    SpacingGrid grid(s.spacing);
    int misses = 0;
    // 場所は、まとめて (並べて) 計算してから、番号の順に置く
    std::vector<SurfacePoint> points;
    std::size_t block = 0;  // 向きの合う面が少ないときのために、続けるほど多くまとめる
    for (std::uint32_t first = 0; first < tries && out.size() < want && misses < kMaxMisses && !(out.empty() && first >= kGiveUp);) {
        block = std::clamp<std::size_t>(std::max((want - out.size()) * 5 / 4, block * 2), 256, 16384);
        points.assign(std::min<std::size_t>(block, tries - first), {});
        constexpr std::size_t kPart = 256;
        const auto find = [&](std::size_t part) {
            for (std::size_t k = part * kPart; k < std::min(points.size(), (part + 1) * kPart); ++k) {
                const std::uint32_t i = first + static_cast<std::uint32_t>(k);
                points[k] = surface_point(tables, total, random01(s.seed, i, kPosX), random01(s.seed, i, kPosY), random01(s.seed, i, kPosZ), toward, limit);
            }
        };
        const std::size_t parts = (points.size() + kPart - 1) / kPart;
        if (parts > 1) {
            text3d::parallel_for(parts, find);
        } else {
            find(0);
        }
        for (std::size_t k = 0; k < points.size() && out.size() < want && misses < kMaxMisses; ++k) {
            const SurfacePoint& p = points[k];
            if (!(dot(p.normal, p.normal) > 0.5f)) continue;
            if (!grid.add(p.at)) {
                ++misses;
                continue;
            }
            misses = 0;
            // 面に垂直に起こしてから、上へ戻す
            Mat3 frame = shortest_turn({0.0f, -1.0f, 0.0f}, p.normal, {1.0f, 0.0f, 0.0f});
            if (align < 1.0f) {
                const Vec3 stand = r.up * (1.0f - align) + p.normal * align;
                if (text3d::length(stand) > 1e-4f) frame = shortest_turn(p.normal, text3d::normalize(stand), column_of(frame, 0)) * frame;
            }
            const std::uint32_t i = first + static_cast<std::uint32_t>(k);
            const Mat3 spin = frame * scaled(vary.rotation(i), vary.scale(i));
            const Mat3 rs = spin * r.posed;
            const Vec3 at = p.at + p.normal * lift - spin * Vec3{0.0f, r.lowest, 0.0f};
            out.push_back(text3d::to_copy(text3d::make_transform(rs, at - rs * pivot)));
        }
        first += static_cast<std::uint32_t>(points.size());
    }
    return out;
}

std::vector<CopyMatrix> carried_surface_matrices(const ScatterSettings& s, const SurfaceRequest& r, const Vec3& pivot, Vec3* anchor) {
    const std::optional<Mat4> unposed = inverse_transform(text3d::make_transform(r.posed, {}));
    if (!r.carry || !unposed) return {};  // 拡大率 0: 見えない
    if (anchor) *anchor = pivot + linear_of(*unposed) * Vec3{0.0f, r.lowest, 0.0f};
    static Recent<std::shared_ptr<const std::vector<CopyMatrix>>> recent(8);
    std::string key;
    append_settings_key(key, s, pivot);
    append_surface_key(key, s, r);
    std::shared_ptr<const std::vector<CopyMatrix>> placed;
    if (const auto found = recent.find(key)) {
        placed = *found;
    } else {
        placed = std::make_shared<const std::vector<CopyMatrix>>(surface_matrices(s, r, pivot));
        recent.put(std::move(key), placed);
    }
    std::vector<CopyMatrix> out;
    out.reserve(placed->size());
    for (const CopyMatrix& c : *placed) out.push_back(text3d::to_copy(*r.carry * text3d::to_mat4(c)));
    return out;
}

}  // namespace scene3d
