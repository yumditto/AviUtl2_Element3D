#include "scene3d/frame.hpp"

#include "scene3d/model.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/shape.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_map>

namespace scene3d {

namespace {

constexpr int kMaxParentDepth = 64;

text3d::PbrMaterial material_or(const Scene& scene, const std::string& id, const text3d::PbrMaterial& fallback,
                                const SceneIds* ids) {
    if (id.empty()) return fallback;
    const Material* m = find_material(scene, id, ids);
    if (!m) return fallback;
    text3d::PbrMaterial p = resolve_material(*m);
    // 画像の組の番号 = 質感の並びの番号 + 1 (描く側は scene.materials の順に画像を渡す。M1-5)
    if (has_textures(*m)) p.textures = static_cast<std::uint32_t>(m - scene.materials.data()) + 1;
    return p;
}

}  // namespace

FrameCamera make_frame_camera(const Camera* camera, float width, float height, float output_height, float focal_scale) {
    const Camera fallback{};
    const Camera& c = camera ? *camera : fallback;
    FrameCamera out;
    text3d::Camera cam;
    cam.eye = c.position;
    cam.target = c.target;
    cam.roll_deg = std::isfinite(c.roll) ? c.roll : 0.0f;
    // 視点と注視点が同じだと向きが決まらないので、少し手前に引く
    if (text3d::length(cam.target - cam.eye) < 1e-3f) cam.eye = cam.target + text3d::Vec3{0.0f, 0.0f, -1.0f};
    const float fov = std::clamp(std::isfinite(c.fov) ? c.fov : 40.0f, 1.0f, 170.0f);
    const float out_h = output_height > 0.0f ? output_height : height;
    const float scale = std::isfinite(focal_scale) && focal_scale > 0.0f ? focal_scale : 1.0f;
    cam.focal_px = text3d::focal_px_from_fov_y(out_h, fov) * scale;
    const float distance = text3d::length(cam.target - cam.eye);
    cam.near_z = 1.0f;
    cam.far_z = std::max(100000.0f, distance * 4.0f + 20000.0f);
    out.view_proj = text3d::perspective_px(std::max(width, 1.0f), std::max(height, 1.0f), cam.focal_px, cam.near_z,
                                           cam.far_z) *
                    text3d::view_matrix(cam);
    out.eye = cam.eye;
    out.target = cam.target;
    out.focal_px = cam.focal_px;
    out.near_z = cam.near_z;
    out.far_z = cam.far_z;
    if (c.focus_depth > 0.0f) {
        out.focus_distance = c.focus_depth;
    } else {
        out.focus_distance = c.focus_target == FocusTarget::Distance && std::isfinite(c.focus) && c.focus > 0.0f ? c.focus : distance;
    }
    return out;
}

text3d::Vec3 dolly_zoom_eye(text3d::Vec3 eye, text3d::Vec3 target, float fov_from_deg, float fov_to_deg) {
    const auto half_tan = [](float deg) {
        return std::tan(std::clamp(std::isfinite(deg) ? deg : 40.0f, 1.0f, 170.0f) * 0.5f * 3.14159265358979f / 180.0f);
    };
    // 注視点の面の 1 単位の写る大きさ = 焦点距離 / 距離、焦点距離 ∝ 1 / tan(画角 / 2)
    const float ratio = half_tan(fov_from_deg) / half_tan(fov_to_deg);
    return target + (eye - target) * ratio;
}

CameraBasis camera_basis(text3d::Vec3 eye, text3d::Vec3 target) {
    // look_at() の行 (right, down, forward) をそのまま取り出す
    const text3d::Mat4 v = text3d::look_at(eye, target);
    CameraBasis b;
    b.right = {v.m[0][0], v.m[0][1], v.m[0][2]};
    b.down = {v.m[1][0], v.m[1][1], v.m[1][2]};
    b.forward = {v.m[2][0], v.m[2][1], v.m[2][2]};
    return b;
}

float grid_spacing(float distance) {
    const float d = std::isfinite(distance) ? std::max(distance, 1.0f) : 1000.0f;
    return std::pow(10.0f, std::floor(std::log10(d * 0.5f)));
}

std::vector<GridLine> grid_lines(float center_x, float center_z, float spacing, int count) {
    std::vector<GridLine> out;
    if (!(spacing > 0.0f) || !std::isfinite(spacing) || count <= 0) return out;
    const float major = spacing * 10.0f;
    const float cx = std::isfinite(center_x) ? std::round(center_x / major) * major : 0.0f;
    const float cz = std::isfinite(center_z) ? std::round(center_z / major) * major : 0.0f;
    const float half = spacing * static_cast<float>(count);
    out.reserve(static_cast<std::size_t>(count * 2 + 1) * 2);
    for (int k = -count; k <= count; ++k) {
        const float fade = 1.0f - static_cast<float>(std::abs(k)) / static_cast<float>(count + 1);
        const bool is_major = k % 10 == 0;  // cx・cz は 10 セルの倍数なので、k が 10 の倍数の線が太い線
        // x が一定の線 (Z の向き)
        const float x = cx + spacing * static_cast<float>(k);
        GridLine lx;
        lx.a = {x, 0.0f, cz - half};
        lx.b = {x, 0.0f, cz + half};
        lx.axis = std::abs(x) < spacing * 1e-3f ? 2 : -1;
        lx.major = is_major;
        lx.fade = fade;
        out.push_back(lx);
        // z が一定の線 (X の向き)
        const float z = cz + spacing * static_cast<float>(k);
        GridLine lz;
        lz.a = {cx - half, 0.0f, z};
        lz.b = {cx + half, 0.0f, z};
        lz.axis = std::abs(z) < spacing * 1e-3f ? 0 : -1;
        lz.major = is_major;
        lz.fade = fade;
        out.push_back(lz);
    }
    return out;
}

bool project_segment(const text3d::Mat4& view_proj, text3d::Vec3 a, text3d::Vec3 b, float width, float height, float near,
                     text3d::ScreenPoint& out_a, text3d::ScreenPoint& out_b) {
    text3d::Vec4 ca = view_proj * text3d::Vec4{a.x, a.y, a.z, 1.0f};
    text3d::Vec4 cb = view_proj * text3d::Vec4{b.x, b.y, b.z, 1.0f};
    const float n = std::max(near, 1e-4f);
    if (ca.w < n && cb.w < n) return false;
    // 近くの面より後ろの端を、面の上まで縮める (w は視点からの奥行き)
    const auto cut = [n](text3d::Vec4& back, const text3d::Vec4& front) {
        const float t = (n - back.w) / (front.w - back.w);
        back = {back.x + (front.x - back.x) * t, back.y + (front.y - back.y) * t, back.z + (front.z - back.z) * t, n};
    };
    if (ca.w < n) cut(ca, cb);
    if (cb.w < n) cut(cb, ca);
    const auto to_screen = [&](const text3d::Vec4& c) {
        text3d::ScreenPoint p;
        p.visible = true;
        p.x = (c.x / c.w * 0.5f + 0.5f) * width;
        p.y = (0.5f - c.y / c.w * 0.5f) * height;
        p.depth = c.z / c.w;
        return p;
    };
    out_a = to_screen(ca);
    out_b = to_screen(cb);
    return true;
}

OrbitAngles orbit_angles(text3d::Vec3 target, text3d::Vec3 eye) {
    constexpr float kDeg = 180.0f / 3.14159265358979f;
    const text3d::Vec3 d = eye - target;
    OrbitAngles a;
    a.distance = text3d::length(d);
    if (a.distance <= 0.0f) return a;
    a.pitch_deg = std::asin(std::clamp(-d.y / a.distance, -1.0f, 1.0f)) * kDeg;
    a.yaw_deg = std::atan2(-d.x, -d.z) * kDeg;
    return a;
}

text3d::Mat4 transform_matrix(const Transform& t) {
    const text3d::Mat3 r = text3d::rotation_xyz(t.rotation.x, t.rotation.y, t.rotation.z);
    text3d::Mat3 rs = r;
    const float s[3] = {t.scale.x, t.scale.y, t.scale.z};
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) rs.m[i][j] = r.m[i][j] * (std::isfinite(s[j]) ? s[j] : 1.0f);
    }
    const text3d::Vec3 pivot = std::isfinite(t.pivot.x) && std::isfinite(t.pivot.y) && std::isfinite(t.pivot.z)
                                   ? t.pivot
                                   : text3d::Vec3{};
    return text3d::make_transform(rs, t.position - rs * pivot);
}

text3d::Mat4 world_matrix(const Scene& scene, const Object& object, const SceneIds* ids) {
    text3d::Mat4 m = transform_matrix(object.transform);
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxParentDepth && !cur->parent.empty(); ++depth) {
        const Object* parent = find_object(scene, cur->parent, ids);
        if (!parent || parent == &object) break;
        m = transform_matrix(parent->transform) * m;
        cur = parent;
    }
    return m;
}

bool is_visible(const Scene& scene, const Object& object, const SceneIds* ids) {
    const Object* cur = &object;
    for (int depth = 0; depth < kMaxParentDepth && cur; ++depth) {
        if (!cur->visible || !cur->in_range) return false;
        if (cur->parent.empty()) return true;
        cur = find_object(scene, cur->parent, ids);
    }
    return true;
}

bool is_shown(const Scene& scene, const Object& object, const SceneIds* ids) {
    return !object.solo_hidden && is_visible(scene, object, ids);
}

text3d::MeshMaterials object_materials(const Scene& scene, const Object& object, const SceneIds* table) {
    const text3d::PbrMaterial fallback = text3d::preset_material(kUnassignedLook);
    const FaceMaterialIds& mat = object.materials;
    text3d::MeshMaterials out;
    if (object.type == ObjectType::Model) {
        // モデル: 質感の番号ごとに枠を 1 つ使う (model_material_face)。無い番号は 1 つ目、それも無ければ既定の質感。
        // 37 個目以降は質感ごとの範囲で描く (model_materials)
        const std::vector<text3d::PbrMaterial> all = model_materials(scene, object, table);
        for (int i = 0; i < kMaxModelMaterials; ++i) {
            const std::size_t at = static_cast<std::size_t>(i);
            const text3d::PbrMaterial& m = at < all.size() ? all[at] : all.front();
            const text3d::FaceId f = model_material_face(i);
            text3d::FaceMaterials& fm = f.layer == 0 ? out.text : out.borders[f.layer - 1u];
            switch (i % 4) {
                case 0: fm.front = m; break;
                case 1: fm.bevel = m; break;
                case 2: fm.side = m; break;
                default: fm.back = m; break;
            }
        }
        return out;
    }
    const text3d::PbrMaterial front = material_or(scene, mat.front, fallback, table);
    out.text.front = front;
    out.text.bevel = material_or(scene, mat.bevel, front, table);
    out.text.side = material_or(scene, mat.side, front, table);
    // 背面は側面と同じ。回転体 (S6-3)・スイープ (S6-4) の裏は表と同じ
    const bool back_is_front = object.type == ObjectType::Revolve || object.type == ObjectType::Sweep;
    out.text.back = material_or(scene, mat.back, back_is_front ? front : out.text.side, table);
    for (std::size_t i = 0; i < out.borders.size(); ++i) {
        const std::string& id = i < object.borders.size() ? object.borders[i].material : std::string();
        out.borders[i] = text3d::uniform_face_materials(material_or(scene, id, front, table));
    }
    return out;
}

std::vector<text3d::PbrMaterial> model_materials(const Scene& scene, const Object& object, const SceneIds* table) {
    std::vector<text3d::PbrMaterial> out;
    if (object.type != ObjectType::Model) return out;
    const text3d::PbrMaterial fallback = text3d::preset_material(kUnassignedLook);
    const std::vector<std::string>& mids = object.model.materials;
    const text3d::PbrMaterial first = material_or(scene, mids.empty() ? std::string() : mids.front(), fallback, table);
    out.reserve(std::max<std::size_t>(mids.size(), 1));
    for (const std::string& id : mids) out.push_back(material_or(scene, id, first, table));
    // 追加した質感スロットはファイルの質感の後ろに続ける (M1-7。形の番号と同じ並び。plan_blocks)
    if (uses_model_slots(object.model)) {
        if (out.empty()) out.push_back(first);
        for (const ModelSlot& s : object.model.slots) out.push_back(material_or(scene, s.material, first, table));
    }
    if (out.empty()) out.push_back(first);
    return out;
}

namespace {

struct ScreenVertex {
    float x = 0.0f, y = 0.0f, w = 0.0f;
};

ScreenVertex to_screen(const text3d::Mat4& m, text3d::Vec3 p, float width, float height) {
    const text3d::Vec4 c = m * text3d::Vec4{p.x, p.y, p.z, 1.0f};
    ScreenVertex s;
    s.w = c.w;
    if (c.w <= 0.0f) return s;
    s.x = (c.x / c.w * 0.5f + 0.5f) * width;
    s.y = (0.5f - c.y / c.w * 0.5f) * height;
    return s;
}

// 形の外接直方体が点を覆うか (視点の後ろにかかるときは覆うとみなす)
bool bounds_may_hit(const text3d::Mat4& m, const text3d::Bounds& b, float width, float height, float x, float y) {
    float lo_x = 1e30f, lo_y = 1e30f, hi_x = -1e30f, hi_y = -1e30f;
    int behind = 0;
    for (int i = 0; i < 8; ++i) {
        const text3d::Vec3 p{(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z};
        const ScreenVertex s = to_screen(m, p, width, height);
        if (s.w <= 0.0f) {
            ++behind;
            continue;
        }
        lo_x = std::min(lo_x, s.x);
        lo_y = std::min(lo_y, s.y);
        hi_x = std::max(hi_x, s.x);
        hi_y = std::max(hi_y, s.y);
    }
    if (behind > 0) return behind < 8;  // 視点をまたぐものは調べる。全部後ろなら写らない
    return x >= lo_x && x <= hi_x && y >= lo_y && y <= hi_y;
}

// 三角形の並びで点に当たる一番手前の距離 (視点の奥行き w)。当たらなければ best のまま
// indices が空でなければ、tris は共有する頂点の並びで三角形は indices の 3 つずつ (読み込んだモデル)
// face: 当たった三角形の 1 つめの頂点の面の種類、corners: 3 つの頂点の番号 (どちらも best を縮めたときだけ書く)
void hit_triangles(const text3d::Mat4& m, const text3d::TriangleList& tris, const std::vector<std::uint32_t>& indices,
                   float width, float height, float x, float y, float& best, text3d::FaceId* face = nullptr,
                   std::array<std::size_t, 3>* corners = nullptr) {
    const bool indexed = !indices.empty();
    const std::size_t count = indexed ? indices.size() : tris.size();
    for (std::size_t i = 0; i + 2 < count; i += 3) {
        std::size_t k[3] = {i, i + 1, i + 2};
        if (indexed) {
            k[0] = indices[i];
            k[1] = indices[i + 1];
            k[2] = indices[i + 2];
            if (k[0] >= tris.size() || k[1] >= tris.size() || k[2] >= tris.size()) continue;
        }
        const ScreenVertex a = to_screen(m, tris[k[0]].pos, width, height);
        const ScreenVertex b = to_screen(m, tris[k[1]].pos, width, height);
        const ScreenVertex c = to_screen(m, tris[k[2]].pos, width, height);
        if (a.w <= 0.0f || b.w <= 0.0f || c.w <= 0.0f) continue;  // 視点の後ろにかかる三角形は見ない
        if (x < std::min({a.x, b.x, c.x}) || x > std::max({a.x, b.x, c.x}) || y < std::min({a.y, b.y, c.y}) ||
            y > std::max({a.y, b.y, c.y})) {
            continue;
        }
        const float d = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        if (std::abs(d) < 1e-12f) continue;
        const float u = ((b.x - x) * (c.y - y) - (c.x - x) * (b.y - y)) / d;
        const float v = ((c.x - x) * (a.y - y) - (a.x - x) * (c.y - y)) / d;
        const float t = 1.0f - u - v;
        if (u < 0.0f || v < 0.0f || t < 0.0f) continue;
        // 奥行きは 1/w を画面上で線形に補間する (透視で正しい補間)
        const float inv_w = u / a.w + v / b.w + t / c.w;
        if (inv_w <= 0.0f) continue;
        if (1.0f / inv_w < best) {
            best = 1.0f / inv_w;
            if (face) *face = tris[k[0]].face;
            if (corners) *corners = {k[0], k[1], k[2]};
        }
    }
}

// 形を描く行列ごとに fn(行列) を呼ぶ (散布があれば写しごとに。点の近くに無いものは飛ばす)
template <class Fn>
void each_place(const text3d::Mat4& m, const DrawDeform& deform, const CopyList* copies, const text3d::Bounds& bounds, float width,
                float height, float x, float y, Fn&& fn) {
    if (!copies) {
        if (bounds_may_hit(deform.box_matrix(m), deform.box(bounds), width, height, x, y)) fn(m);
        return;
    }
    const text3d::Bounds box = deform.shape_box(bounds);
    if (copies->items.empty() || !bounds_may_hit(m, copies_bounds(*copies, box), width, height, x, y)) return;
    for (const CopyMatrix& c : copies->items) {
        const text3d::Mat4 at = m * to_mat4(c);
        if (bounds_may_hit(at, box, width, height, x, y)) fn(at);
    }
}

// 形の面の頂点を変形したもの (変形が無ければ元のまま)。写しが多くても、変形は 1 回だけ
class MovedLists {
public:
    explicit MovedLists(const DrawDeform& deform) : deform_(deform) {}
    const text3d::TriangleList& operator()(const text3d::TriangleList& list) {
        if (deform_.empty()) return list;
        const auto [it, added] = lists_.try_emplace(&list);
        if (added) {
            it->second = list;
            deform_.move(it->second);
        }
        return it->second;
    }

private:
    const DrawDeform& deform_;
    std::unordered_map<const text3d::TriangleList*, text3d::TriangleList> lists_;
};

}  // namespace

bool has_see_through(const text3d::MeshMaterials& materials) {
    const auto see = [](const text3d::PbrMaterial& m) {
        return m.transmission > 0.0f && m.see_through > 0.0f && m.metallic < 1.0f;
    };
    const auto face = [&](const text3d::FaceMaterials& f) { return see(f.front) || see(f.bevel) || see(f.side) || see(f.back); };
    if (face(materials.text)) return true;
    for (const text3d::FaceMaterials& b : materials.borders) {
        if (face(b)) return true;
    }
    return false;
}

bool has_translucent(const text3d::MeshMaterials& materials) {
    const auto face = [](const text3d::FaceMaterials& f) {
        return text3d::is_translucent(f.front) || text3d::is_translucent(f.bevel) || text3d::is_translucent(f.side) ||
               text3d::is_translucent(f.back);
    };
    if (face(materials.text)) return true;
    for (const text3d::FaceMaterials& b : materials.borders) {
        if (face(b)) return true;
    }
    return false;
}

bool has_translucent(const FrameObject& object) {
    if (has_translucent(object.materials)) return true;
    for (const text3d::PbrMaterial& m : object.model_materials) {
        if (text3d::is_translucent(m)) return true;
    }
    return false;
}

std::vector<std::size_t> draw_order(const std::vector<FrameObject>& objects, const std::vector<text3d::Vec3>& centers,
                                    const FrameCamera& camera, std::span<const std::uint8_t> fading) {
    std::vector<std::size_t> order;
    std::vector<std::pair<float, std::size_t>> see;
    order.reserve(objects.size());
    for (std::size_t i = 0; i < objects.size(); ++i) {
        if (!has_translucent(objects[i]) && !(i < fading.size() && fading[i])) {
            order.push_back(i);
            continue;
        }
        const text3d::Vec3 c = i < centers.size() ? centers[i] : text3d::Vec3{};
        const text3d::Vec4 p = camera.view_proj * (objects[i].world * text3d::Vec4{c.x, c.y, c.z, 1.0f});
        see.emplace_back(p.w, i);
    }
    std::stable_sort(see.begin(), see.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& s : see) order.push_back(s.second);
    return order;
}

std::optional<SurfaceHit> pick_surface(const Scene& scene, const FrameCamera& camera, float width, float height, float x,
                                       float y, const std::function<const text3d::TextMesh*(const Object&)>& mesh_of, const ShapeLookup& shape_of) {
    std::optional<SurfaceHit> hit;
    float nearest = std::numeric_limits<float>::infinity();
    const SceneIds ids(scene);
    SceneCopies scattered(scene, shape_of, &ids);
    for (const FrameObject& fo : frame_objects(scene)) {
        const text3d::TextMesh* mesh = mesh_of ? mesh_of(*fo.object) : nullptr;
        if (!mesh || mesh->empty()) continue;
        // 変形 (S6-5) と散布 (M2-49): 描くときと同じく頂点を動かし、写しごとに当てる
        const DrawDeform deform = draw_deform(scene, *fo.object, *mesh, &ids);
        const std::shared_ptr<const CopyList> copies = scattered.get(*fo.object, *mesh);
        float best = nearest;
        text3d::FaceId face;
        std::uint32_t material = text3d::kNoGlyphMaterial;
        std::array<text3d::Vec3, 3> triangle{};
        std::array<std::size_t, 3> corners{};
        const auto keep = [&](const text3d::TriangleList& list) {
            for (std::size_t i = 0; i < 3; ++i) triangle[i] = list[corners[i]].pos;
        };
        MovedLists moved(deform);
        each_place(camera.view_proj * fo.world, deform, copies.get(), mesh->bounds, width, height, x, y, [&](const text3d::Mat4& m) {
            for (const auto* list : {&mesh->glyphs, &mesh->borders}) {
                for (const text3d::ExtrudedGlyph& g : *list) {
                    const float before = best;
                    hit_triangles(m, moved(g.walls), g.indices, width, height, x, y, best, &face, &corners);
                    const float walls = best;
                    if (walls < before) keep(g.walls);
                    hit_triangles(m, moved(g.caps), {}, width, height, x, y, best, &face, &corners);
                    if (best < walls) keep(g.caps);
                    if (best < before) material = g.material;
                }
            }
        });
        if (best < nearest) {
            nearest = best;
            hit = SurfaceHit{fo.object->id, face, material, best, triangle};
        }
    }
    return hit;
}

std::string pick_object(const Scene& scene, const FrameCamera& camera, float width, float height, float x, float y,
                        const std::function<const text3d::TextMesh*(const Object&)>& mesh_of, const ShapeLookup& shape_of) {
    const std::optional<SurfaceHit> hit = pick_surface(scene, camera, width, height, x, y, mesh_of, shape_of);
    return hit ? hit->id : std::string();
}

int pick_letter(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, const FrameCamera& camera,
                float width, float height, float x, float y, const ShapeLookup& shape_of) {
    if (mesh.glyphs.empty()) return -1;
    const SceneIds ids(scene);
    const DrawDeform deform = draw_deform(scene, object, mesh, &ids);
    const std::shared_ptr<const CopyList> copies = SceneCopies(scene, shape_of, &ids).get(object, mesh);
    MovedLists moved(deform);
    int hit = -1;
    float nearest = std::numeric_limits<float>::infinity();
    const text3d::Mat4 place = camera.view_proj * world_matrix(scene, object, &ids);
    each_place(place, deform, copies.get(), mesh.bounds, width, height, x, y, [&](const text3d::Mat4& m) {
        for (const text3d::ExtrudedGlyph& g : mesh.glyphs) {
            float best = nearest;
            hit_triangles(m, moved(g.walls), g.indices, width, height, x, y, best);
            hit_triangles(m, moved(g.caps), {}, width, height, x, y, best);
            if (best < nearest) {
                nearest = best;
                hit = static_cast<int>(g.text_index);
            }
        }
    });
    return hit;
}

std::optional<text3d::Bounds> letter_bounds(const text3d::TextMesh& mesh, std::size_t text_index) {
    std::optional<text3d::Bounds> out;
    for (const text3d::ExtrudedGlyph& g : mesh.glyphs) {
        if (g.text_index != text_index) continue;
        for (const text3d::TriangleList* list : {&g.walls, &g.caps}) {
            for (const text3d::MeshVertex& v : *list) {
                if (!out) {
                    out = text3d::Bounds{v.pos, v.pos};
                    continue;
                }
                out->min = {std::min(out->min.x, v.pos.x), std::min(out->min.y, v.pos.y), std::min(out->min.z, v.pos.z)};
                out->max = {std::max(out->max.x, v.pos.x), std::max(out->max.y, v.pos.y), std::max(out->max.z, v.pos.z)};
            }
        }
    }
    return out;
}

std::vector<FrameObject> frame_objects(const Scene& scene) {
    std::vector<FrameObject> out;
    out.reserve(scene.objects.size());
    const SceneIds ids(scene);  // 親・質感を id の表で探す (オブジェクトごとに全部を調べない。S4-8)
    for (const Object& o : scene.objects) {
        if (!has_shape(o) || !is_shown(scene, o, &ids) || is_disabled_tool(scene, o, &ids)) continue;
        text3d::Mat4 world = world_matrix(scene, o, &ids);
        // glTF・OBJ の形は基準の大きさで作ってあるので、見た目の大きさを掛ける (形の座標 → オブジェクトの座標)
        if (const float s = model_draw_scale(o); s != 1.0f) {
            for (int r = 0; r < 4; ++r) {
                for (int c = 0; c < 3; ++c) world.m[r][c] *= s;
            }
        }
        out.push_back({&o, world, object_materials(scene, o, &ids), model_materials(scene, o, &ids)});
    }
    return out;
}

}  // namespace scene3d
