#include "scene3d/modifiers.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scatter_surface.hpp"
#include "scene3d/shape.hpp"

namespace scene3d {

using text3d::Bounds;
using text3d::Mat4;
using text3d::TextMesh;
using text3d::TriangleList;
using text3d::Vec3;

//---------------------------------------------------------------------
//	どの形がどの段で使われるか
//---------------------------------------------------------------------
namespace {

// 組み合わせに使える子か (隠した形・出す範囲の外の形は「無いもの」)
bool usable_tool(const Object& host, const Object& tool) {
    return tool.parent == host.id && tool.id != host.id && tool.visible && tool.in_range && can_combine(tool);
}

constexpr int kMaxDepth = 16;  // 組み合わせの中の組み合わせの深さ

Mat4 scaled(Mat4 m, float s) {
    if (s == 1.0f) return m;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 3; ++c) m.m[r][c] *= s;
    }
    return m;
}

}  // namespace

bool can_combine(const Object& object) { return has_shape(object) || is_boolean_group(object); }

int boolean_step_of(const Object& host, std::string_view tool) {
    for (std::size_t i = 0; i < host.deforms.size(); ++i) {
        const Deformer& d = host.deforms[i];
        if (d.combines() && d.object == tool) return static_cast<int>(i);
    }
    return -1;
}

std::vector<BooleanStep> boolean_steps(const Scene& scene, const Object& host, const SceneIds* ids) {
    std::vector<BooleanStep> out;
    if (!can_combine(host)) return out;
    for (std::size_t i = 0; i < host.deforms.size(); ++i) {
        const Deformer& d = host.deforms[i];
        if (!d.combines() || !d.enabled || boolean_step_of(host, d.object) != static_cast<int>(i)) continue;
        const Object* tool = find_object(scene, d.object, ids);
        if (tool && usable_tool(host, *tool)) out.push_back({i, tool});
    }
    return out;
}

bool has_boolean_steps(const Scene& scene, const Object& host, const SceneIds* ids) {
    return !boolean_steps(scene, host, ids).empty();
}

bool is_disabled_tool(const Scene& scene, const Object& object, const SceneIds* ids) {
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxDepth && !cur->parent.empty(); ++depth) {
        const Object* host = find_object(scene, cur->parent, ids);
        if (!host || !can_combine(*host) || !can_combine(*cur)) return false;
        const int i = boolean_step_of(*host, cur->id);
        if (i < 0 && !(is_boolean_group(*host) && has_shape(*cur))) return false;  // 組み合わせに使わない、ふつうの子
        if (i >= 0 && !host->deforms[static_cast<std::size_t>(i)].enabled) return true;
        cur = host;  // 組み合わせる形・グループの中の形も、一緒に消える
    }
    return false;
}

const Object* boolean_host(const Scene& scene, const Object& object, const SceneIds* ids) {
    if (object.parent.empty() || !can_combine(object)) return nullptr;
    const Object* host = find_object(scene, object.parent, ids);
    if (!host || !can_combine(*host) || !usable_tool(*host, object)) return nullptr;
    if (const int i = boolean_step_of(*host, object.id); i >= 0) return host->deforms[static_cast<std::size_t>(i)].enabled ? host : nullptr;
    return is_boolean_group(*host) && has_shape(object) ? host : nullptr;  // グループの中の形 (グループの中のグループは、段で使うときだけ)
}

Mat4 tool_matrix(const Object& host, const Object& tool) {
    Mat4 m = scaled(transform_matrix(tool.transform), model_draw_scale(tool));
    // モデルを元にしたとき: 組み合わせる座標は見た目の大きさを掛ける前なので、その分を戻す
    if (const float s = model_draw_scale(host); s != 1.0f && s != 0.0f && std::isfinite(s)) {
        for (int r = 0; r < 3; ++r) {
            for (int c = 0; c < 4; ++c) m.m[r][c] /= s;
        }
    }
    return m;
}

StackRoot stack_root(const Scene& scene, const Object& object, const SceneIds* ids) {
    StackRoot r;
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxDepth; ++depth) {
        const Object* host = boolean_host(scene, *cur, ids);
        if (!host) break;
        const Mat4 m = tool_matrix(*host, *cur);
        r.to = depth == 0 ? m : m * r.to;
        r.object = cur = host;
    }
    if (!r.object && (is_boolean_group(object) || has_boolean_steps(scene, object, ids))) r.object = &object;
    return r;
}

std::string add_boolean_step(Scene& scene, std::string_view host_id, std::string_view tool_id, BooleanOp op) {
    const auto host = std::find_if(scene.objects.begin(), scene.objects.end(), [&](const Object& o) { return o.id == host_id; });
    const Object* tool = find_object(scene, tool_id);
    if (host == scene.objects.end() || !tool || !can_combine(*host) || !can_combine(*tool) || tool->parent != host->id) return {};
    if (boolean_step_of(*host, tool_id) >= 0) return {};
    if (boolean_step_count(*host) >= kMaxBooleanSteps) return {};
    Deformer d = make_deformer(DeformType::Boolean);
    d.id = next_deformer_id(host->deforms);
    d.object = tool->id;
    d.op = op;
    // 散布があれば、そのすぐ前へ
    host->deforms.insert(std::find_if(host->deforms.begin(), host->deforms.end(), [](const Deformer& x) { return x.scatters(); }), d);
    return d.id;
}

int deform_count(const Object& host) {
    return static_cast<int>(std::count_if(host.deforms.begin(), host.deforms.end(), [](const Deformer& d) { return d.deforms(); }));
}

int boolean_step_count(const Object& host) {
    return static_cast<int>(std::count_if(host.deforms.begin(), host.deforms.end(), [](const Deformer& d) { return d.combines(); }));
}

int scatter_step_count(const Object& host) {
    return static_cast<int>(std::count_if(host.deforms.begin(), host.deforms.end(), [](const Deformer& d) { return d.scatters(); }));
}

const Deformer* scatter_step(const Object& root) {
    const auto it = std::find_if(root.deforms.begin(), root.deforms.end(), [](const Deformer& d) { return d.scatters() && d.enabled; });
    return it == root.deforms.end() ? nullptr : &*it;
}

std::span<const Deformer> shape_deforms(const Object& root) {
    const std::span<const Deformer> all = root.deforms;
    const Deformer* s = scatter_step(root);
    return s ? all.first(static_cast<std::size_t>(s - all.data())) : all;
}

bool can_move_step(const Object& host, std::size_t index, int step) {
    const std::size_t upper = step < 0 ? index - 1 : index;  // 入れかわる 2 つの、上の段
    if ((step < 0 && index == 0) || upper + 1 >= host.deforms.size()) return false;
    return !(host.deforms[upper].combines() && host.deforms[upper + 1].scatters());
}

bool order_scatter_step(Object& host) {
    std::vector<Deformer>& list = host.deforms;
    const auto at = std::find_if(list.begin(), list.end(), [](const Deformer& d) { return d.scatters(); });
    const auto last = std::find_if(list.rbegin(), list.rend(), [](const Deformer& d) { return d.combines(); }).base();
    if (at >= last) return false;
    std::rotate(at, at + 1, last);
    return true;
}

std::string add_scatter_step(Object& host) {
    if (!can_combine(host) || scatter_step_count(host) >= kMaxScatterSteps) return {};
    Deformer d = make_deformer(DeformType::Scatter);
    d.id = next_deformer_id(host.deforms);
    host.deforms.push_back(d);
    return d.id;
}

std::vector<std::string> boolean_tool_choices(const Scene& scene, const Object& host) {
    std::vector<std::string> out;
    const std::vector<const Object*> operands = boolean_operands(scene.objects, host);  // 形なら空
    for (const Object& o : scene.objects) {
        if (!can_combine(o) || boolean_step_of(host, o.id) >= 0 || !can_set_parent(scene, o.id, host.id)) continue;
        if (operands.size() == 1 && operands.front() == &o) continue;
        out.push_back(o.id);
    }
    return out;
}

std::string add_boolean_object(Scene& scene, std::string_view host, std::string_view tool, BooleanOp op, double time,
                               std::span<const float> controls) {
    const Object* h = find_object(scene, host);
    const Object* t = find_object(scene, tool);
    if (!h || !t || !can_combine(*h) || !can_combine(*t) || boolean_step_of(*h, tool) >= 0 || boolean_step_count(*h) >= kMaxBooleanSteps) return {};
    if (!set_parent_keep_world(scene, tool, host, time, controls)) return {};
    return add_boolean_step(scene, host, tool, op);
}

std::string add_boolean_shape(Scene& scene, std::string_view host_id, BasicShapeKind kind, BooleanOp op, const Bounds& range) {
    const Object* host = find_object(scene, host_id);
    if (kind == BasicShapeKind::Plane || !host || !can_combine(*host) || boolean_step_count(*host) >= kMaxBooleanSteps) return {};
    const std::string parent = host->id;
    const std::vector<const Object*> operands = boolean_operands(scene.objects, *host);
    const FaceMaterialIds& faces = operands.empty() ? host->materials : operands.front()->materials;
    const std::string material = faces.side.empty() ? faces.front : faces.side;
    const std::string id = add_shape(scene, kind);
    Object& tool = scene.objects.back();
    tool.parent = parent;
    tool.materials.front = material;
    const Vec3 size = range.max - range.min;
    const float across = std::min(size.x, size.y) * 0.5f;  // 見える大きさ: 元の短いほうの半分
    if (across > 0.0f) {
        const float through = std::max(size.z * 1.25f, 1.0f);  // 手前と奥に少しはみ出して、必ず貫く
        Vec3& s = tool.shape.size;
        switch (kind) {
            case BasicShapeKind::Box: s = {across, across, through}; break;
            case BasicShapeKind::Cylinder:
            case BasicShapeKind::Cone:  // 縦の軸を奥行きへ寝かせる (円錐は手前が広い)
                s = {across, through, across};
                tool.transform.rotation.x = -90.0f;
                break;
            default: s = s * (across / std::max(s.x, s.y)); break;
        }
    }
    const bool pierces = kind == BasicShapeKind::Box || kind == BasicShapeKind::Cylinder || kind == BasicShapeKind::Cone;
    tool.transform.position = {(range.min.x + range.max.x) * 0.5f, (range.min.y + range.max.y) * 0.5f,
                               pierces ? (range.min.z + range.max.z) * 0.5f : range.min.z};
    return add_boolean_step(scene, parent, id, op).empty() ? std::string() : id;
}

int prune_boolean_steps(Scene& scene) {
    int removed = 0;
    for (Object& host : scene.objects) {
        if (std::none_of(host.deforms.begin(), host.deforms.end(), [](const Deformer& d) { return d.combines(); })) continue;
        std::vector<Deformer> kept;
        for (std::size_t i = 0; i < host.deforms.size(); ++i) {
            const Deformer& d = host.deforms[i];
            if (d.combines()) {
                const Object* tool = find_object(scene, d.object);
                if (!tool || tool->parent != host.id || boolean_step_of(host, d.object) != static_cast<int>(i)) {
                    ++removed;
                    continue;
                }
            }
            kept.push_back(d);
        }
        if (kept.size() != host.deforms.size()) host.deforms = std::move(kept);
    }
    return removed;
}

//---------------------------------------------------------------------
//	くり抜き・合体のグループ (S6-6)
//---------------------------------------------------------------------
std::vector<const Object*> boolean_operands(std::span<const Object> objects, const Object& group) {
    std::vector<const Object*> out;
    if (!is_boolean_group(group)) return out;
    for (const Object& o : objects) {
        if (o.parent == group.id && o.visible && o.in_range && has_shape(o) && boolean_step_of(group, o.id) < 0) out.push_back(&o);
    }
    return out;
}

bool is_boolean_operand(const Scene& scene, const Object& object, const SceneIds* ids) {
    if (object.parent.empty() || !object.visible || !object.in_range || !has_shape(object)) return false;
    const Object* parent = find_object(scene, object.parent, ids);
    return parent && is_boolean_group(*parent) && boolean_step_of(*parent, object.id) < 0;
}

const std::shared_ptr<const BuiltShape>* BooleanShapes::find(std::string_view id) const {
    for (std::size_t i = 0; i < ids.size() && i < parts.size(); ++i) {
        if (ids[i] == id) return &parts[i];
    }
    return nullptr;
}

bool BooleanShapes::is_closed(std::string_view id) const {
    for (std::size_t i = 0; i < ids.size() && i < closed.size(); ++i) {
        if (ids[i] == id) return closed[i];
    }
    return true;
}

//---------------------------------------------------------------------
//	描くときに掛ける変形
//---------------------------------------------------------------------
namespace {

// まだ形に掛けていない変形 (散布より後ろは、形ではなく写しに掛けるので除く)
std::vector<Deformer> remaining_deforms(const Object& root, const TextMesh& mesh) {
    std::vector<Deformer> out;
    for (const Deformer& d : shape_deforms(root)) {
        if (!d.deforms()) continue;
        if (std::find(mesh.baked_deforms.begin(), mesh.baked_deforms.end(), d.id) != mesh.baked_deforms.end()) continue;
        out.push_back(d);
    }
    return out;
}

}  // namespace

DrawDeform draw_deform(const Scene& scene, const Object& object, const TextMesh& mesh, const SceneIds* ids) {
    DrawDeform d;
    const StackRoot root = stack_root(scene, object, ids);
    // 自分が一番外 (段が無くなった直後で、まだ前の形を描いているときも、もう掛けた変形は掛けない)
    if (!root.object || root.object == &object) {
        if (object.deforms.empty()) return d;
        const Bounds& range = root.object && mesh.group_bounds ? *mesh.group_bounds : mesh.bounds;
        d.ops = mesh.baked_deforms.empty() ? resolve_deforms(shape_deforms(object), range) : resolve_deforms(remaining_deforms(object, mesh), range);
        d.eps = deform_epsilon(d.ops, range);
        return d;
    }
    if (root.object->deforms.empty() || !mesh.group_bounds) return d;
    const std::optional<Mat4> from = inverse_transform(root.to);
    if (!from) return d;  // 拡大率 0: 見えない
    d.to = root.to;
    d.from = *from;
    d.in_group = true;
    d.ops = resolve_deforms(remaining_deforms(*root.object, mesh), *mesh.group_bounds);
    d.eps = deform_epsilon(d.ops, *mesh.group_bounds);
    return d;
}

namespace {

// 一番外の形かグループ host の散布の写し。range: host の変形の範囲 (組み合わせる座標)、to: 写しを返す座標 → 組み合わせる座標
std::shared_ptr<const CopyList> host_copies(const Scene& scene, const Object& host, const Bounds& range, const Mat4& to,
                                            const ShapeLookup& shape_of, const SceneIds* ids) {
    const Deformer* step = can_combine(host) ? scatter_step(host) : nullptr;
    if (!step) return nullptr;
    // 散らす範囲・ピボット・後ろの変形は px。モデルの組み合わせる座標は、見た目の大きさを掛ける前
    float unit = model_draw_scale(host);
    if (!std::isfinite(unit) || unit <= 0.0f) unit = 1.0f;
    CopyRequest r;
    r.settings = step->scatter;
    const Vec3 pivot = host.transform.pivot;
    r.pivot = std::isfinite(pivot.x) && std::isfinite(pivot.y) && std::isfinite(pivot.z) ? pivot : Vec3{};
    r.to = to;
    for (int i = 0; i < 3; ++i) {
        for (float& v : r.to.m[i]) v *= unit;
    }
    // ほかのオブジェクトの表面に置く (M2-50)。置けるオブジェクトが無ければ、元の 1 つだけを描く
    if (step->scatter.on_surface()) {
        const Object* target = shape_of ? scatter_surface_object(scene, host, step->scatter, ids) : nullptr;
        if (!target) return nullptr;
        r.surface = make_surface_request(scene, host, step->scatter, *target, shape_of, ids);
    }
    const std::span<const Deformer> after = std::span<const Deformer>(host.deforms).subspan(shape_deforms(host).size() + 1);
    if (!after.empty()) {
        // 後ろの変形の範囲: 変形する前の形を、散らす範囲の分だけ広げた箱 (種や数を変えても動かない)
        const auto half = [](float v) { return std::isfinite(v) ? std::max(v, 0.0f) * 0.5f : 0.0f; };
        const Vec3 around{half(r.settings.size.x), half(r.settings.size.y), half(r.settings.size.z)};
        Bounds field{range.min * unit - around, range.max * unit + around};
        if (r.surface) {  // 置く面を、形の大きさの分だけ広げた箱
            const Vec3 half_size = (range.max - range.min) * (unit * 0.5f);
            const Bounds b = surface_bounds(*r.surface).value_or(Bounds{r.pivot, r.pivot});
            field = {b.min - half_size, b.max + half_size};
        }
        r.ops = resolve_deforms(after, field);
        r.eps = deform_epsilon(r.ops, field);
    }
    return make_copies(r);
}

}  // namespace

std::shared_ptr<const CopyList> draw_copies(const Scene& scene, const Object& object, const TextMesh& mesh, const ShapeLookup& shape_of,
                                            const SceneIds* ids) {
    const StackRoot root = stack_root(scene, object, ids);
    if (!root.object) return host_copies(scene, object, mesh.bounds, {}, shape_of, ids);
    return host_copies(scene, *root.object, mesh.group_bounds ? *mesh.group_bounds : mesh.bounds, root.to, shape_of, ids);
}

Bounds drawn_bounds(const Scene& scene, const Object& object, const TextMesh& mesh, const ShapeLookup& shape_of, const SceneIds* ids) {
    const Bounds box = draw_deform(scene, object, mesh, ids).shape_box(mesh.bounds);
    const std::shared_ptr<const CopyList> copies = draw_copies(scene, object, mesh, shape_of, ids);
    return copies ? copies_bounds(*copies, box) : box;
}

std::optional<Bounds> deformed_stack_bounds(const Scene& scene, const Object& root, const BooleanShapes* shapes, const ShapeLookup& shape_of,
                                            bool scattered) {
    if (!shapes) return std::nullopt;
    for (const auto& p : shapes->parts) {
        if (!p || !p->mesh || !p->mesh->group_bounds) continue;
        const std::vector<DeformOp> ops = resolve_deforms(remaining_deforms(root, *p->mesh), *p->mesh->group_bounds);
        const std::shared_ptr<const CopyList> copies = scattered ? host_copies(scene, root, *p->mesh->group_bounds, {}, shape_of, nullptr) : nullptr;
        if (ops.empty() && !copies) return std::nullopt;
        const Bounds box = deformed_bounds(ops, *p->mesh->group_bounds);
        return copies ? copies_bounds(*copies, box) : box;
    }
    return std::nullopt;
}

//---------------------------------------------------------------------
//	段の計算
//---------------------------------------------------------------------
namespace {

constexpr char kOpenSolidError[] = "閉じた立体ではないので、くり抜き・合体に使えません";

// 面の持ち主
struct StackOwner {
    std::string id;
    Mat4 to;                                  // 形の座標 → 組み合わせる座標
    std::shared_ptr<const BuiltShape> base;  // 元の形 (null なら形が無い)
};

// 組み合わせず、そのまま描く形
struct LooseShape {
    StackOwner owner;
    std::shared_ptr<const TextMesh> mesh;  // 持ち主の形の座標
    bool closed = false;                   // 閉じた立体ではあった (相手が使えなかった)
};

}  // namespace

// ある段まで掛けた形。鍵 = 上からここまでの値全部。形は outcome・parts・mesh のどれか 1 つ
struct StackState {
    std::string key;
    std::vector<StackOwner> owners;                    // 組み合わせた形の面の持ち主 (outcome・parts の番号の順)
    std::shared_ptr<const TextMesh> mesh;              // 形 1 つのまま (その形の座標)
    std::vector<TriangleList> parts;                   // 組み合わせた後で変形した面 (組み合わせる座標)
    std::shared_ptr<const BooleanOutcome> outcome;     // 組み合わせた結果
    std::shared_ptr<const BooleanSolid> solid;         // mesh・parts を閉じた立体にしたもの
    std::optional<Bounds> range;                       // 変形の範囲 (組み合わせる座標。グループは、組み合わせるまで無い)
    std::vector<std::string> baked;                    // もう掛けた変形の id
    std::vector<LooseShape> loose;
    bool failed = false;                               // 閉じた立体でなくなった (これより後ろは組み合わせない)

    bool usable() const { return solid && is_closed(*solid); }
};

namespace {

void append_bits(std::string& k, float v) {
    char b[sizeof v];
    std::memcpy(b, &v, sizeof v);
    k.append(b, sizeof v);
}

void append_matrix(std::string& k, const Mat4& m) {
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 4; ++c) append_bits(k, m.m[r][c]);
    }
}

void append_deform_key(std::string& k, const Deformer& d) {
    k += "|d";
    k += static_cast<char>('0' + static_cast<int>(d.type));
    k += static_cast<char>('0' + static_cast<int>(d.axis));
    for (const float v : {d.amount, d.direction, d.base, d.wavelength, d.phase}) append_bits(k, v);
    k += d.id;  // どの変形を掛けたか (baked) も同じになるように
    if (d.type != DeformType::Noise) return;
    k += static_cast<char>('0' + static_cast<int>(d.noise));
    k += static_cast<char>('0' + std::clamp(d.detail, 0, 9));
    for (const float v : {d.axes.x, d.axes.y, d.axes.z, d.offset.x, d.offset.y, d.offset.z}) append_bits(k, v);
}

// 形を動かす変形か (強さ 0 なら形は変わらないので、段を分けない)
bool has_effect(const Deformer& d) { return d.deforms() && d.enabled && d.amount != 0.0f; }

void grow(std::optional<Bounds>& b, const Vec3& p) {
    if (!b) b = Bounds{p, p};
    b->min = {std::min(b->min.x, p.x), std::min(b->min.y, p.y), std::min(b->min.z, p.z)};
    b->max = {std::max(b->max.x, p.x), std::max(b->max.y, p.y), std::max(b->max.z, p.z)};
}

void grow(std::optional<Bounds>& b, const TriangleList& list, const Mat4& to) {
    for (const text3d::MeshVertex& v : list) {
        const text3d::Vec4 q = to * text3d::Vec4{v.pos.x, v.pos.y, v.pos.z, 1.0f};
        grow(b, {q.x, q.y, q.z});
    }
}

void grow(std::optional<Bounds>& b, const TextMesh& mesh, const Mat4& to) {
    for (const auto* list : {&mesh.glyphs, &mesh.borders}) {
        for (const text3d::ExtrudedGlyph& g : *list) {
            grow(b, g.walls, to);
            grow(b, g.caps, to);
        }
    }
}

// 形の無い途中の面の座標を、持ち主の形の座標へ移す (from = 組み合わせる座標 → 形の座標、to = その逆)
TriangleList to_owner(TriangleList list, const Mat4& to, const Mat4& from) {
    const auto& m = to.m;
    const float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                      m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    for (text3d::MeshVertex& v : list) {
        const text3d::Vec4 q = from * text3d::Vec4{v.pos.x, v.pos.y, v.pos.z, 1.0f};
        v.pos = {q.x, q.y, q.z};
        const Vec3 n = v.normal;  // 法線は from の逆転置 = to の転置
        v.normal = text3d::normalize(Vec3{m[0][0] * n.x + m[1][0] * n.y + m[2][0] * n.z, m[0][1] * n.x + m[1][1] * n.y + m[2][1] * n.z,
                                          m[0][2] * n.x + m[1][2] * n.y + m[2][2] * n.z});
    }
    if (det < 0.0f) {
        for (std::size_t i = 0; i + 2 < list.size(); i += 3) std::swap(list[i + 1], list[i + 2]);
    }
    return list;
}

// 組み合わせていない状態の、持ち主 k の面 (持ち主の形の座標)。無ければ null
std::shared_ptr<const TextMesh> owner_mesh(const StackState& s, std::size_t k) {
    const StackOwner& o = s.owners[k];
    if (s.mesh || k >= s.parts.size() || !o.base || !o.base->mesh) return s.mesh;
    const std::optional<Mat4> back = inverse_transform(o.to);
    return std::make_shared<TextMesh>(make_boolean_part(*o.base->mesh, to_owner(s.parts[k], o.to, back ? *back : Mat4{})));
}

}  // namespace

class StackEval {
public:
    StackEval(ShapeBuilder& builder, const Scene& scene, const BaseShapes& base_of, const SceneIds* ids)
        : builder_(builder), scene_(scene), base_of_(base_of), ids_(ids) {}

    std::shared_ptr<const BooleanShapes> combine(const Object& root);

private:
    using State = std::shared_ptr<const StackState>;
    // 組み合わせに入れる形 1 つ (変形・くり抜きを全部掛けたもの)
    struct Input {
        State state;
        Mat4 matrix;
        BooleanOp op = BooleanOp::Subtract;
    };
    // 計算しないで分かること
    struct Info {
        std::string key;        // host だけの形の鍵
        std::shared_ptr<const BuiltShape> base;
        bool draft = false;     // 中に粗い形がある
    };
    Info& info(const Object& host, int depth);
    void stack_key(std::string& k, const Object& host, bool all, int depth);
    State eval(const Object& host, bool all, int depth);
    std::shared_ptr<const BooleanShapes> shapes_of(const StackState& state, const Object& root);
    std::shared_ptr<const BooleanShapes> cut(const Object& root, std::shared_ptr<const BooleanShapes> base, bool draft);

    StackState joined(const StackState& from, const std::vector<Input>& run) const;
    StackState deformed(const StackState& from, const std::vector<Deformer>& list, bool draft) const;

    ShapeBuilder& builder_;
    const Scene& scene_;
    const BaseShapes& base_of_;
    const SceneIds* ids_;
    std::unordered_map<std::string, Info> infos_;
    std::vector<std::string> order_;  // 面の持ち主の並び (元が先、組み合わせる順)
    bool shareable_ = true;           // 共有の作り置きに置ける
};

StackEval::Info& StackEval::info(const Object& host, int depth) {
    const auto [it, added] = infos_.try_emplace(host.id);
    Info& out = it->second;
    if (!added) return out;
    if (has_shape(host)) {
        out.base = base_of_(host);
        if (!out.base || !out.base->mesh) {
            out.key = "-";
        } else {
            const bool stable = out.base->ok && !out.base->key.empty();
            out.key = stable ? out.base->key : "#v" + std::to_string(out.base->version);
            shareable_ = shareable_ && stable;
            out.draft = out.base->quality == ShapeQuality::Draft;
        }
    }
    if (depth >= kMaxDepth) return out;
    if (is_boolean_group(host)) {
        for (const Object* o : boolean_operands(scene_.objects, host)) out.draft = info(*o, depth + 1).draft || out.draft;
    }
    for (const BooleanStep& s : boolean_steps(scene_, host, ids_)) out.draft = info(*s.tool, depth + 1).draft || out.draft;
    return out;
}

// 形を決める値全部 (all: 最後の変形も掛ける = 組み合わせに入れる形)
void StackEval::stack_key(std::string& k, const Object& host, bool all, int depth) {
    k += host.id;
    k += '=';
    k += info(host, depth).key;
    if (has_shape(host)) order_.push_back(host.id);
    if (depth >= kMaxDepth) return;
    const auto add = [&](const Object& tool, BooleanOp op) {
        k += "(";
        k += static_cast<char>('0' + static_cast<int>(op));
        append_matrix(k, tool_matrix(host, tool));
        stack_key(k, tool, true, depth + 1);
        k += ")";
    };
    if (is_boolean_group(host)) {
        bool first = true;
        for (const Object* o : boolean_operands(scene_.objects, host)) {
            add(*o, first ? BooleanOp::Union : o->boolean_op);  // 1 つめ (元) の組み合わせ方は使わない
            first = false;
        }
    }
    const std::vector<BooleanStep> steps = boolean_steps(scene_, host, ids_);
    std::size_t next = 0;
    for (std::size_t i = 0; i < host.deforms.size(); ++i) {
        const Deformer& d = host.deforms[i];
        if (next < steps.size() && steps[next].index == i) {
            add(*steps[next].tool, d.op);
            ++next;
        } else if (has_effect(d) && (all || next < steps.size())) {
            append_deform_key(k, d);
        }
    }
}

// from に run を順に組み合わせる
StackState StackEval::joined(const StackState& from, const std::vector<Input>& run) const {
    StackState out = from;
    std::vector<BooleanOperand> operands;
    std::vector<StackOwner> owners;
    const auto add = [&](const Input& in) {
        operands.push_back({in.state->solid, in.matrix, in.op});
        for (const StackOwner& o : in.state->owners) owners.push_back({o.id, in.matrix * o.to, o.base});
    };
    // そのまま描く形にする
    const auto leave = [&](const Input& in, bool pieces) {
        const StackState& s = *in.state;
        for (const LooseShape& l : s.loose) out.loose.push_back({{l.owner.id, in.matrix * l.owner.to, l.owner.base}, l.mesh, l.closed});
        if (!pieces) return;
        for (std::size_t k = 0; k < s.owners.size(); ++k) {
            const StackOwner& o = s.owners[k];
            out.loose.push_back({{o.id, in.matrix * o.to, o.base}, owner_mesh(s, k), s.usable()});
        }
    };
    std::size_t first = 0;
    bool ok = !from.failed;
    if (from.owners.empty()) {  // グループ: 1 つめが元
        ok = ok && run.front().state->usable();
        if (ok) add(run.front());
        leave(run.front(), !ok);
        first = 1;
    } else {
        ok = ok && from.usable();
        operands.push_back({from.solid, {}, BooleanOp::Subtract});
        owners = from.owners;
    }
    for (std::size_t i = first; i < run.size(); ++i) {
        const bool use = ok && run[i].state->usable();
        if (use) add(run[i]);
        leave(run[i], !use);
    }
    const std::shared_ptr<const BooleanOutcome> outcome = ok ? combine_solids(operands) : nullptr;
    if (!outcome) {
        if (ok) {  // 組み合わせられなかった (ふつうは起きない): 入れなかったことにする
            out.loose = from.loose;
            for (const Input& in : run) leave(in, true);
        }
        out.failed = true;
        return out;
    }
    out.outcome = outcome;
    out.owners = std::move(owners);
    out.mesh = nullptr;
    out.parts.clear();
    out.solid = nullptr;
    // 足した形の分だけ、変形の範囲を広げる
    for (const Input& in : run) {
        if (in.op != BooleanOp::Union || !out.range || !in.state->usable()) continue;
        if (in.state->mesh) grow(out.range, *in.state->mesh, in.matrix);
        for (const TriangleList& p : in.state->parts) grow(out.range, p, in.matrix);
    }
    return out;
}

// from に変形 list を掛けて、閉じた立体にする
StackState StackEval::deformed(const StackState& from, const std::vector<Deformer>& list, bool draft) const {
    StackState out = from;
    for (const Deformer& d : list) out.baked.push_back(d.id);
    if (from.mesh) {
        const Bounds range = from.range.value_or(from.mesh->bounds);
        if (!list.empty()) {
            // 形はもう変形の分だけ切ってある (ShapeBuilder::get)。途中で組み合わせられなくなったときだけ、残りの変形の分も切る
            const TextMesh& mesh = *from.mesh;
            out.mesh = std::make_shared<const TextMesh>(
                from.failed ? deform_mesh(slice_mesh(mesh, fit_edge(slice_plan(list, range, draft), mesh_area(mesh))), list, range)
                            : deform_mesh(mesh, list, range));
        }
        // 板 (厚み 0) は立体でない。ねじると、表と裏の三角形の分け方の違いで薄い立体に見えてしまうので、変形する前に見る
        const Vec3 size = from.mesh->bounds.max - from.mesh->bounds.min;
        out.solid = std::min({size.x, size.y, size.z}) > 1e-3f ? make_boolean_solid(*out.mesh) : nullptr;
        return out;
    }
    if (from.outcome) out.parts = boolean_triangles(*from.outcome);
    out.outcome = nullptr;
    if (!out.range) {
        for (const TriangleList& p : out.parts) grow(out.range, p, Mat4{});
    }
    if (!list.empty() && out.range) {
        SlicePlan plan = slice_plan(list, *out.range, draft);
        std::vector<TextMesh> pieces(out.parts.size());
        double area = 0.0;
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            if (out.parts[k].empty()) continue;
            pieces[k].glyphs.resize(1);
            pieces[k].glyphs[0].walls = std::move(out.parts[k]);
            if (plan.max_edge > 0.0f) area += mesh_area(pieces[k]);
        }
        plan = fit_edge(plan, area);
        // どの持ち主の面も同じ平面・同じ長さで切るので、合わせ目の点は同じになる
        for (std::size_t k = 0; k < pieces.size(); ++k) {
            if (pieces[k].glyphs.empty()) continue;
            TextMesh m = deform_mesh(slice_mesh(pieces[k], plan), list, *out.range);
            out.parts[k] = std::move(m.glyphs[0].walls);
        }
    }
    out.solid = make_boolean_solid(out.parts);
    return out;
}

StackEval::State StackEval::eval(const Object& host, bool all, int depth) {
    const Info& about = info(host, depth);
    std::vector<State>& stages = builder_.stacks_[host.id].stages[about.draft ? 1 : 0];
    std::size_t at = 0;
    // at 番目の段。鍵が前と同じなら作り置き
    const auto stage = [&](std::string key, const auto& make) -> State {
        if (at < stages.size() && stages[at] && stages[at]->key == key) return stages[at++];
        StackState next = make();
        next.key = std::move(key);
        if (stages.size() <= at) stages.resize(at + 1);
        ++builder_.stages;
        return stages[at++] = std::make_shared<const StackState>(std::move(next));
    };
    std::vector<Input> run;          // 次にまとめて組み合わせるもの
    std::vector<Deformer> waiting;   // まだ掛けていない変形
    State s;
    const auto join = [&] {
        if (run.empty()) return;
        // 元を立体にしたものは別の段にする (組み合わせる形だけを動かしたとき、作り直さないように)
        if (s->mesh && !s->solid && !s->failed) s = stage(s->key + "|S", [&] { return deformed(*s, {}, about.draft); });
        std::string key = s->key + "|B";
        for (const Input& in : run) {
            key += static_cast<char>('0' + static_cast<int>(in.op));
            append_matrix(key, in.matrix);
            key += in.state->key;
            key += ';';
        }
        s = stage(std::move(key), [&] { return joined(*s, run); });
        run.clear();
    };
    const auto deform = [&](std::string_view tag) {
        std::string key = s->key;
        key += tag;
        for (const Deformer& d : waiting) append_deform_key(key, d);
        return stage(std::move(key), [&] { return deformed(*s, waiting, about.draft); });
    };

    if (has_shape(host)) {
        s = stage(host.id + "=" + about.key, [&] {
            StackState b;
            b.owners.push_back({host.id, {}, about.base});
            if (about.base && about.base->mesh) b.mesh = about.base->mesh;
            b.failed = !b.mesh || b.mesh->empty();
            if (b.mesh) b.range = b.mesh->bounds;
            return b;
        });
    } else {
        s = stage(host.id + "=", [] { return StackState{}; });
        if (depth < kMaxDepth) {
            for (const Object* o : boolean_operands(scene_.objects, host)) run.push_back({eval(*o, true, depth + 1), tool_matrix(host, *o), o->boolean_op});
        }
    }
    const std::vector<BooleanStep> steps = depth < kMaxDepth ? boolean_steps(scene_, host, ids_) : std::vector<BooleanStep>{};
    std::size_t next = 0;
    for (std::size_t i = 0; i < host.deforms.size(); ++i) {
        const Deformer& d = host.deforms[i];
        if (has_effect(d)) waiting.push_back(d);
        if (next >= steps.size() || steps[next].index != i) continue;
        const Object& tool = *steps[next++].tool;
        if (!waiting.empty()) {
            join();
            if (!s->failed) {
                const State after = deform("|D");
                if (after->usable()) {
                    s = after;
                    waiting.clear();
                } else {  // 変形すると閉じた立体でなくなる: ここから後ろは組み合わせず、変形は描くときに掛ける
                    s = stage(s->key + "|F", [&] {
                        StackState f = *s;
                        f.failed = true;
                        return f;
                    });
                }
            }
        }
        run.push_back({eval(tool, true, depth + 1), tool_matrix(host, tool), d.op});
    }
    join();
    if (all && (!waiting.empty() || !s->solid)) s = deform("|A");
    stages.resize(at);
    return s;
}

std::shared_ptr<const BooleanShapes> StackEval::shapes_of(const StackState& state, const Object& root) {
    auto out = std::make_shared<BooleanShapes>();
    struct Entry {
        const StackOwner* owner = nullptr;
        std::shared_ptr<const TextMesh> mesh;
        bool closed = false;
    };
    std::vector<Entry> entries;
    if (state.outcome) {
        std::vector<Mat4> to;
        for (const StackOwner& o : state.owners) to.push_back(o.to);
        std::vector<TriangleList> tris = boolean_triangles(*state.outcome, to);
        static const TextMesh kNone;
        for (std::size_t k = 0; k < state.owners.size(); ++k) {
            const StackOwner& o = state.owners[k];
            const TextMesh& source = o.base && o.base->mesh ? *o.base->mesh : kNone;
            entries.push_back({&o, std::make_shared<TextMesh>(make_boolean_part(source, std::move(tris[k]))), true});
        }
    } else {
        for (std::size_t k = 0; k < state.owners.size(); ++k) entries.push_back({&state.owners[k], owner_mesh(state, k), state.usable()});
    }
    for (const LooseShape& l : state.loose) entries.push_back({&l.owner, l.mesh, l.closed});
    const auto rank = [&](const Entry& e) { return std::find(order_.begin(), order_.end(), e.owner->id) - order_.begin(); };
    std::stable_sort(entries.begin(), entries.end(), [&](const Entry& a, const Entry& b) { return rank(a) < rank(b); });

    std::optional<Bounds> range = state.range;
    if (!range) {  // グループ: 残った面全部を囲む
        for (const Entry& e : entries) {
            if (e.mesh) grow(range, *e.mesh, e.owner->to);
        }
    }
    out->ok = state.outcome != nullptr;
    for (const Entry& e : entries) {
        out->ids.push_back(e.owner->id);
        out->matrices.push_back(e.owner->to);
        out->closed.push_back(e.closed);
        if (!e.owner->base || !e.mesh) {
            out->parts.push_back(nullptr);
            continue;
        }
        auto mesh = std::make_shared<TextMesh>(*e.mesh);
        mesh->group_bounds = range;
        mesh->baked_deforms = e.owner->id == root.id || state.outcome ? state.baked : std::vector<std::string>{};
        auto part = std::make_shared<BuiltShape>(*e.owner->base);
        out->triangles += mesh->triangle_count;
        part->mesh = std::move(mesh);
        part->uncut_key = e.owner->base->base_key();
        part->version = next_shape_version();
        if (!e.closed) part->error = kOpenSolidError;
        out->parts.push_back(std::move(part));
    }
    return out;
}

std::shared_ptr<const BooleanShapes> StackEval::combine(const Object& root) {
    ShapeBuilder::StackEntry& entry = builder_.stacks_[root.id];
    std::string key = "B|";
    stack_key(key, root, false, 0);
    const bool draft = info(root, 0).draft;
    if (!entry.result || entry.result->key != key) {
        SharedShapeCache* shared = shareable_ && !draft ? builder_.shared_ : nullptr;
        // 共有の作り置き (エディタが作った本番の結果をメディアオブジェクトが使う)
        entry.result = shared ? shared->find_boolean(key) : nullptr;
        if (entry.result) {
            ++builder_.shared_hits;
        } else {
            const auto t0 = std::chrono::steady_clock::now();
            const State s = eval(root, false, 0);
            auto made = std::const_pointer_cast<BooleanShapes>(shapes_of(*s, root));
            made->key = key;
            made->build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            for (std::size_t i = 0; i < made->parts.size(); ++i) {
                if (!made->parts[i]) continue;
                auto part = std::const_pointer_cast<BuiltShape>(made->parts[i]);
                part->key = key + "#" + std::to_string(i);
                part->build_ms = made->build_ms;
            }
            entry.result = std::move(made);
            ++builder_.built;
            if (shared) shared->put_boolean(key, entry.result);
        }
    }
    return cut(root, entry.result, draft);
}

// 残りの変形 (描くときに掛ける) のために、変形の軸に垂直な面で切る
std::shared_ptr<const BooleanShapes> StackEval::cut(const Object& root, std::shared_ptr<const BooleanShapes> base, bool draft) {
    ShapeBuilder::StackEntry& entry = builder_.stacks_[root.id];
    const TextMesh* any = nullptr;
    for (const auto& p : base->parts) {
        if (p && p->mesh && p->mesh->group_bounds && !any) any = p->mesh.get();
    }
    const SlicePlan plan = any && !root.deforms.empty() ? slice_plan(remaining_deforms(root, *any), *any->group_bounds, draft) : SlicePlan{};
    if (plan.empty()) {
        entry.cut = nullptr;
        return base;
    }
    std::string key = base->key;
    append_slice_key(key, plan);
    // 元の部分の版も見る (同じ鍵でも作り直したら切り直す)
    std::string local_key = key;
    for (const auto& p : base->parts) local_key += "#" + std::to_string(p ? p->version : 0);
    if (entry.cut && entry.cut->key == local_key) return entry.cut;
    SharedShapeCache* shared = shareable_ && !draft ? builder_.shared_ : nullptr;
    if (shared) {
        if (auto hit = shared->find_boolean(local_key)) {
            ++builder_.shared_hits;
            return entry.cut = std::move(hit);
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    auto out = std::make_shared<BooleanShapes>(*base);
    out->key = local_key;
    out->triangles = 0;
    SlicePlan fitted = plan;
    if (plan.max_edge > 0.0f) {
        double area = 0.0;
        for (std::size_t i = 0; i < base->parts.size(); ++i) {
            if (base->parts[i] && base->parts[i]->mesh) area += mesh_area(*base->parts[i]->mesh, &base->matrices[i]);
        }
        fitted = fit_edge(plan, area);
    }
    for (std::size_t i = 0; i < out->parts.size(); ++i) {
        const auto& p = base->parts[i];
        if (!p || !p->mesh) continue;
        const std::optional<Mat4> from = inverse_transform(base->matrices[i]);
        if (!from) continue;
        auto part = std::make_shared<BuiltShape>(*p);
        part->mesh = std::make_shared<const TextMesh>(slice_mesh(*p->mesh, fitted, base->matrices[i], *from));
        part->key = key + "#" + std::to_string(i);
        part->version = next_shape_version();
        out->triangles += part->mesh->triangle_count;
        out->parts[i] = std::move(part);
    }
    out->build_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    entry.cut = std::move(out);
    if (shared) shared->put_boolean(local_key, entry.cut);
    return entry.cut;
}

std::shared_ptr<const BooleanShapes> ShapeBuilder::combine(const Scene& scene, const Object& root, const BaseShapes& base_of,
                                                           const SceneIds* ids) {
    return StackEval(*this, scene, base_of, ids).combine(root);
}

std::shared_ptr<const BuiltShape> ShapeBuilder::get_in_scene(const Scene& scene, const Object& object, ShapeQuality quality,
                                                             GlyphSourceFactory& factory, const SceneIds* ids) {
    return SceneShapes(*this, scene, quality, factory, ids).get(object);
}

std::shared_ptr<const BuiltShape> SceneShapes::get(const Object& object) {
    const StackRoot root = stack_root(scene_, object, ids_);
    if (root.object) {
        std::shared_ptr<const BooleanShapes>& shapes = stacks_[root.object->id];
        if (!shapes) {
            shapes = builder_.combine(scene_, *root.object,
                                      [this](const Object& o) { return builder_.get(o, quality_, factory_, &scene_, ids_); }, ids_);
        }
        if (const auto* p = shapes->find(object.id); p && *p) return *p;
    }
    return builder_.get(object, quality_, factory_, &scene_, ids_);
}

}  // namespace scene3d
