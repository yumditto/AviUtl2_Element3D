#include "scene3d/model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <unordered_map>

#include "model_internal.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/object_edit.hpp"

namespace scene3d {

namespace detail {

std::filesystem::path fs_path(std::string_view utf8) {
    std::u8string s(utf8.size(), u8'\0');
    std::transform(utf8.begin(), utf8.end(), s.begin(), [](char c) {
#ifndef _WIN32
        if (c == '\\') c = '/';  // シーンデータのパスは \ 区切り (Windows 以外で試すとき用)
#endif
        return static_cast<char8_t>(c);
    });
    return std::filesystem::path(s);
}

std::optional<std::string> read_file(const std::string& utf8_path) {
    std::ifstream in(fs_path(utf8_path), std::ios::binary);
    if (!in) return std::nullopt;
    std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad()) return std::nullopt;
    return data;
}

std::string join_path(const std::string& path_of_file, std::string_view name) {
    if (is_absolute_path(name)) return std::string(name);
    const std::size_t cut = path_of_file.find_last_of("/\\");
    if (cut == std::string::npos) return std::string(name);
    return path_of_file.substr(0, cut + 1) + std::string(name);
}

namespace {

// 規約の三角形 (表から見て時計回り) の外向きの向き (長さ = 面積の 2 倍)
Vec3 outward(Vec3 a, Vec3 b, Vec3 c) { return text3d::cross(c - a, b - a); }

struct PosKey {
    float x, y, z;
    bool operator==(const PosKey& o) const { return x == o.x && y == o.y && z == o.z; }
};
struct PosHash {
    std::size_t operator()(const PosKey& k) const {
        std::uint32_t h = 2166136261u;
        for (const float f : {k.x, k.y, k.z}) {
            std::uint32_t u = 0;
            std::memcpy(&u, &f, sizeof u);
            h = (h ^ u) * 16777619u;
        }
        return h;
    }
};

}  // namespace

void make_normals(ModelPart& part, float smooth_deg) {
    const std::size_t tris = part.indices.size() / 3;
    const std::size_t n = part.positions.size();
    std::vector<Vec3> face(tris);
    std::vector<Vec3> unit(tris);
    for (std::size_t t = 0; t < tris; ++t) {
        const std::uint32_t i0 = part.indices[t * 3], i1 = part.indices[t * 3 + 1], i2 = part.indices[t * 3 + 2];
        if (i0 >= n || i1 >= n || i2 >= n) continue;
        face[t] = outward(part.positions[i0], part.positions[i1], part.positions[i2]);
        const float len = text3d::length(face[t]);
        unit[t] = len > 0.0f ? face[t] * (1.0f / len) : Vec3{};
    }
    // 頂点を三角形の角ごとに分けて作り直す (角ごとに法線が違うことがある)
    ModelPart out;
    out.material = part.material;
    out.positions.reserve(tris * 3);
    out.normals.reserve(tris * 3);
    const bool has_uv = part.uvs.size() == n;
    if (has_uv) out.uvs.reserve(tris * 3);
    // 同じ位置の頂点に付く三角形 (なめらかにするとき)
    std::unordered_map<PosKey, std::vector<std::uint32_t>, PosHash> around;
    const float cos_limit = std::cos(text3d::degrees_to_radians(std::clamp(smooth_deg, 0.0f, 180.0f)));
    if (smooth_deg > 0.0f) {
        around.reserve(n);
        for (std::size_t t = 0; t < tris; ++t) {
            for (int k = 0; k < 3; ++k) {
                const std::uint32_t i = part.indices[t * 3 + static_cast<std::size_t>(k)];
                if (i >= n) continue;
                const Vec3 p = part.positions[i];
                around[{p.x, p.y, p.z}].push_back(static_cast<std::uint32_t>(t));
            }
        }
    }
    for (std::size_t t = 0; t < tris; ++t) {
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t i = part.indices[t * 3 + static_cast<std::size_t>(k)];
            if (i >= n) continue;
            const Vec3 p = part.positions[i];
            Vec3 sum = face[t];
            if (smooth_deg > 0.0f) {
                sum = {};
                for (const std::uint32_t o : around[{p.x, p.y, p.z}]) {
                    if (text3d::dot(unit[t], unit[o]) >= cos_limit - 1e-6f) sum = sum + face[o];
                }
            }
            const float len = text3d::length(sum);
            out.indices.push_back(static_cast<std::uint32_t>(out.positions.size()));
            out.positions.push_back(p);
            out.normals.push_back(len > 0.0f ? sum * (1.0f / len) : unit[t]);
            if (has_uv) out.uvs.push_back(part.uvs[i]);
        }
    }
    part = std::move(out);
}

void finish_model(ModelFile& file) {
    file.triangle_count = 0;
    bool any = false;
    for (const ModelPart& p : file.parts) {
        file.triangle_count += p.indices.size() / 3;
        for (const Vec3& v : p.positions) {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z)) continue;
            if (!any) {
                file.bounds = {v, v};
                any = true;
            }
            file.bounds.min = {std::min(file.bounds.min.x, v.x), std::min(file.bounds.min.y, v.y),
                               std::min(file.bounds.min.z, v.z)};
            file.bounds.max = {std::max(file.bounds.max.x, v.x), std::max(file.bounds.max.y, v.y),
                               std::max(file.bounds.max.z, v.z)};
        }
    }
}

}  // namespace detail

//---------------------------------------------------------------------
//	種類・質感の番号
//---------------------------------------------------------------------
ModelFormat model_format_of(std::string_view path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t sep = path.find_last_of("/\\");
    if (dot == std::string_view::npos || (sep != std::string_view::npos && dot < sep)) return ModelFormat::Unknown;
    std::string ext(path.substr(dot + 1));
    for (char& c : ext) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (ext == "gltf" || ext == "glb") return ModelFormat::Gltf;
    if (ext == "obj") return ModelFormat::Obj;
    if (ext == "svg") return ModelFormat::Svg;
    return ModelFormat::Unknown;
}

const char* model_format_label(ModelFormat format) {
    switch (format) {
        case ModelFormat::Gltf: return "glTF";
        case ModelFormat::Obj: return "OBJ";
        case ModelFormat::Svg: return "SVG";
        default: return "不明";
    }
}

namespace {
constexpr text3d::FaceGroup kSlotGroups[4] = {text3d::FaceGroup::Front, text3d::FaceGroup::FrontBevel,
                                             text3d::FaceGroup::Side, text3d::FaceGroup::Back};
}

text3d::FaceId model_material_face(int index) {
    index = std::clamp(index, 0, kMaxModelMaterials - 1);
    text3d::FaceId f;
    f.group = kSlotGroups[index % 4];
    f.layer = static_cast<std::uint8_t>(index / 4);
    return f;
}

int model_material_index(text3d::FaceId face) { return text3d::mesh_material_slot(face); }

//---------------------------------------------------------------------
//	ファイル
//---------------------------------------------------------------------
ModelFile load_model_file(const std::string& path) {
    ModelFile file;
    const ModelFormat format = model_format_of(path);
    if (format == ModelFormat::Unknown) {
        file.error = "読めない種類のファイルです (glTF・GLB・OBJ・SVG を読めます)";
        return file;
    }
    std::optional<std::string> data = detail::read_file(path);
    if (!data) {
        file.format = format;
        file.error = "ファイルを開けません";
        return file;
    }
    try {
        switch (format) {
            case ModelFormat::Gltf: return parse_gltf(data->data(), data->size(), path);
            case ModelFormat::Obj: return parse_obj(*data, path);
            case ModelFormat::Svg: return parse_svg(*data);
            default: break;
        }
    } catch (const std::bad_alloc&) {
        file.error = "メモリが足りません";
    } catch (...) {
        file.error = "読み込み中にエラーが起きました";
    }
    file.format = format;
    return file;
}

std::optional<FileStamp> stat_file(const std::string& path) {
    if (path.empty()) return std::nullopt;
    std::error_code ec;
    const std::filesystem::path p = detail::fs_path(path);
    if (!std::filesystem::is_regular_file(p, ec) || ec) return std::nullopt;
    FileStamp s;
    s.path = path;
    s.size = static_cast<std::uint64_t>(std::filesystem::file_size(p, ec));
    if (ec) s.size = 0;
    const auto t = std::filesystem::last_write_time(p, ec);
    if (!ec) s.time = static_cast<std::int64_t>(t.time_since_epoch().count());
    return s;
}

std::optional<FileStamp> find_asset(const AssetPath& asset, std::string_view project_file) {
    for (const std::string& c : asset_candidates(asset, project_file)) {
        if (auto s = stat_file(c)) return s;
    }
    return std::nullopt;
}

std::shared_ptr<const ModelFile> ModelFileCache::get(const FileStamp& stamp) {
    {
        const std::lock_guard lock(mutex_);
        for (auto it = lru_.begin(); it != lru_.end(); ++it) {
            if (it->first == stamp) {
                lru_.splice(lru_.begin(), lru_, it);
                return lru_.front().second;
            }
        }
    }
    // 読むのはロックの外で (大きなファイルで、ほかのスレッドの引く・読むを止めないように)
    auto file = std::make_shared<ModelFile>(load_model_file(stamp.path));
    const std::lock_guard lock(mutex_);
    ++loads_;
    std::erase_if(lru_, [&](const auto& e) { return e.first.path == stamp.path; });  // 古い版は捨てる
    lru_.emplace_front(stamp, file);
    while (lru_.size() > std::max<std::size_t>(capacity_, 1)) lru_.pop_back();
    return file;
}

int ModelFileCache::loads() const {
    const std::lock_guard lock(mutex_);
    return loads_;
}

//---------------------------------------------------------------------
//	形
//---------------------------------------------------------------------
namespace {

float finite_or(float v, float fallback) { return std::isfinite(v) ? v : fallback; }

bool finite3(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

// 頂点の外接直方体・文字としての値 (動かす前の位置など) を付ける
void finish_mesh(text3d::TextMesh& mesh) {
    bool any = false;
    text3d::Bounds b{};
    std::size_t tris = 0;
    for (text3d::ExtrudedGlyph& g : mesh.glyphs) {
        bool gany = false;
        Vec3 lo{}, hi{};
        for (text3d::TriangleList* list : {&g.walls, &g.caps}) {
            tris += list->size() / 3;
            for (const text3d::MeshVertex& v : *list) {
                if (!gany) {
                    lo = hi = v.pos;
                    gany = true;
                }
                lo = {std::min(lo.x, v.pos.x), std::min(lo.y, v.pos.y), std::min(lo.z, v.pos.z)};
                hi = {std::max(hi.x, v.pos.x), std::max(hi.y, v.pos.y), std::max(hi.z, v.pos.z)};
            }
        }
        if (!gany) continue;
        g.center = (lo + hi) * 0.5f;
        if (!any) {
            b = {lo, hi};
            any = true;
        }
        b.min = {std::min(b.min.x, lo.x), std::min(b.min.y, lo.y), std::min(b.min.z, lo.z)};
        b.max = {std::max(b.max.x, hi.x), std::max(b.max.y, hi.y), std::max(b.max.z, hi.z)};
    }
    mesh.bounds = b;
    mesh.letters_bounds = b;
    mesh.triangle_count = tris;
    for (text3d::ExtrudedGlyph& g : mesh.glyphs) {
        for (text3d::TriangleList* list : {&g.walls, &g.caps}) {
            for (text3d::MeshVertex& v : *list) {
                v.rest = v.pos;
                v.glyph_lo_x = b.min.x;
                v.glyph_lo_y = b.min.y;
                v.glyph_hi_x = b.max.x;
                v.glyph_hi_y = b.max.y;
                v.letter = text3d::kNoLetter;  // 文字ではない (文字ごとの質感を当てない)
            }
        }
    }
}

void build_parts(const ModelFile& file, const Object& object, text3d::TextMesh& mesh) {
    const ModelProps& mp = object.model;
    const text3d::Bounds& b = file.bounds;
    float scale = std::max(finite_or(mp.units, 1.0f), 1e-6f);
    Vec3 offset{};
    if (mp.fit) {
        const Vec3 ext = b.max - b.min;
        const float longest = std::max({ext.x, ext.y, ext.z});
        const float size = std::max(finite_or(mp.size, 400.0f), 0.0f);
        scale = longest > 0.0f ? size / longest : 1.0f;
        offset = (b.min + b.max) * (-0.5f * scale);
    }
    text3d::ExtrudedGlyph g;
    std::size_t reserve = 0;
    for (const ModelPart& p : file.parts) reserve += p.indices.size();
    g.walls.reserve(reserve);
    for (const ModelPart& p : file.parts) {
        const int slot = static_cast<int>(std::min<std::uint32_t>(p.material, kMaxModelMaterials - 1));
        const text3d::FaceId face = model_material_face(slot);
        const bool two_sided =
            mp.double_sided || (p.material < file.materials.size() && file.materials[p.material].double_sided);
        const std::size_t n = p.positions.size();
        const bool has_normals = p.normals.size() == n;
        for (std::size_t t = 0; t + 2 < p.indices.size(); t += 3) {
            const std::uint32_t idx[3] = {p.indices[t], p.indices[t + 1], p.indices[t + 2]};
            if (idx[0] >= n || idx[1] >= n || idx[2] >= n) continue;
            text3d::MeshVertex v[3];
            bool ok = true;
            for (int k = 0; k < 3; ++k) {
                v[k].pos = p.positions[idx[k]] * scale + offset;
                ok = ok && finite3(v[k].pos);
            }
            if (!ok) continue;
            const Vec3 w = text3d::cross(v[2].pos - v[0].pos, v[1].pos - v[0].pos);
            const float wl = text3d::length(w);
            if (!(wl > 0.0f)) continue;  // 面積の無い三角形
            for (int k = 0; k < 3; ++k) {
                Vec3 nrm = has_normals ? p.normals[idx[k]] : Vec3{};
                const float l = text3d::length(nrm);
                nrm = (l > 0.0f && std::isfinite(l)) ? nrm * (1.0f / l) : w * (1.0f / wl);
                v[k].normal = nrm;
                v[k].face = face;
            }
            g.walls.push_back(v[0]);
            g.walls.push_back(v[1]);
            g.walls.push_back(v[2]);
            if (two_sided) {
                // 裏の面: 頂点の順を逆にし、法線を反対へ
                for (const int k : {0, 2, 1}) {
                    text3d::MeshVertex r = v[k];
                    r.normal = -r.normal;
                    g.walls.push_back(r);
                }
            }
        }
    }
    if (!g.walls.empty()) mesh.glyphs.push_back(std::move(g));
}

void append_float(std::string& k, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g|", static_cast<double>(v));
    k += buf;
}

}  // namespace

text3d::TextMesh build_model_mesh(const ModelFile& file, const Object& object, bool draft) {
    text3d::TextMesh mesh;
    if (!file.ok()) return mesh;
    if (file.format == ModelFormat::Svg) {
        const ModelProps& mp = object.model;
        const text3d::Bounds& b = file.bounds;
        float scale = std::max(finite_or(mp.units, 1.0f), 1e-6f);
        text3d::Vec2 offset{};
        if (mp.fit) {
            const float longest = std::max(b.max.x - b.min.x, b.max.y - b.min.y);
            const float size = std::max(finite_or(mp.size, 400.0f), 0.0f);
            scale = longest > 0.0f ? size / longest : 1.0f;
            offset = {-(b.min.x + b.max.x) * 0.5f * scale, -(b.min.y + b.max.y) * 0.5f * scale};
        }
        detail::build_svg_mesh(file, object, draft, scale, offset, mesh);
    } else {
        build_parts(file, object, mesh);
    }
    finish_mesh(mesh);
    return mesh;
}

text3d::TextMesh build_missing_model_mesh(const Object& object) {
    BasicShape box;
    const float s = object.model.fit ? std::max(finite_or(object.model.size, 200.0f), 1.0f) : 200.0f;
    box.size = {s, s, s};
    return build_basic_shape_mesh(box);
}

std::string model_shape_key(const Object& object, const std::optional<FileStamp>& stamp, bool draft) {
    const ModelProps& mp = object.model;
    std::string k = "model|";
    if (!stamp) {
        k += "missing|";
        append_float(k, mp.fit ? mp.size : 200.0f);
        return k;
    }
    k += draft ? "D|" : "F|";
    k += stamp->path;
    k += '|' + std::to_string(stamp->time) + '|' + std::to_string(stamp->size) + '|';
    k += mp.fit ? "fit|" : "raw|";
    append_float(k, mp.fit ? mp.size : mp.units);
    k += mp.double_sided ? "2|" : "1|";
    if (model_format_of(stamp->path) == ModelFormat::Svg) {
        append_float(k, mp.depth);
        const Bevel& b = object.bevel;
        k += std::to_string(static_cast<int>(b.profile)) + '|' + std::to_string(static_cast<int>(b.sides)) + '|';
        append_float(k, b.width);
        append_float(k, b.depth);
        k += std::to_string(b.segments) + '|' + std::to_string(static_cast<int>(b.quality)) + '|' +
             std::to_string(static_cast<int>(b.notch));
    }
    return k;
}

//---------------------------------------------------------------------
//	シーンへ足す・質感を読み直す
//---------------------------------------------------------------------
Material material_from_model(const ModelMaterial& m) {
    Material out;
    out.preset.reset();
    const auto clamp01 = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; };
    out.base_color = {clamp01(m.base_color.x), clamp01(m.base_color.y), clamp01(m.base_color.z)};
    out.metallic = clamp01(m.metallic);
    out.roughness = clamp01(m.roughness);
    const auto pos = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1000.0f) : 0.0f; };
    out.emission = {pos(m.emission.x), pos(m.emission.y), pos(m.emission.z)};
    return out;
}

namespace {

std::string file_stem(const AssetPath& file) {
    std::string name = asset_file_name(file);
    const std::size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) name.resize(dot);
    return name.empty() ? std::string("モデル") : name;
}

std::string material_name(const ModelFile& model, std::size_t i, const std::string& object_name) {
    if (i < model.materials.size() && !model.materials[i].name.empty()) return model.materials[i].name;
    return object_name + " " + std::to_string(i + 1);
}

std::size_t material_count(const ModelFile& model) {
    return std::clamp<std::size_t>(model.materials.size(), 1, kMaxModelMaterials);
}

Material file_material(const ModelFile& model, std::size_t i) {
    return i < model.materials.size() ? material_from_model(model.materials[i]) : material_from_model(ModelMaterial{});
}

}  // namespace

std::string add_model(Scene& scene, const AssetPath& file, const ModelFile& model) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Model;
    o.name = file_stem(file);
    o.model.file = file;
    if (model.format == ModelFormat::Svg) o.model.units = 1.0f;  // SVG の 1px = シーンの 1
    for (std::size_t i = 0; i < material_count(model); ++i) {
        Material m = file_material(model, i);
        m.id = make_unique_id(scene, "m");
        m.name = material_name(model, i, o.name);
        o.model.materials.push_back(m.id);
        scene.materials.push_back(std::move(m));
    }
    scene.objects.push_back(std::move(o));
    return scene.objects.back().id;
}

void reload_model_materials(Scene& scene, Object& object, const ModelFile& model) {
    if (object.type != ObjectType::Model) return;
    const std::size_t n = material_count(model);
    std::vector<std::string>& ids = object.model.materials;
    for (std::size_t i = 0; i < n; ++i) {
        Material m = file_material(model, i);
        m.name = material_name(model, i, object.name);
        Material* existing = nullptr;
        if (i < ids.size()) {
            for (Material& x : scene.materials) {
                if (x.id == ids[i]) existing = &x;
            }
        }
        if (existing) {
            m.id = existing->id;
            *existing = std::move(m);
            continue;
        }
        m.id = make_unique_id(scene, "m");
        if (i < ids.size()) {
            ids[i] = m.id;
        } else {
            ids.push_back(m.id);
        }
        scene.materials.push_back(std::move(m));
    }
    if (ids.size() <= n) return;
    const std::vector<std::string> extra(ids.begin() + static_cast<std::ptrdiff_t>(n), ids.end());
    ids.resize(n);
    // 外した質感は、ほかが使っていなければ消す (そのキーも)
    for (const std::string& mid : extra) {
        const bool used = std::any_of(scene.objects.begin(), scene.objects.end(), [&](const Object& other) {
            const std::vector<std::string> r = object_material_refs(other);
            return std::find(r.begin(), r.end(), mid) != r.end();
        });
        if (used || mid.rfind("_", 0) == 0) continue;
        std::erase_if(scene.materials, [&](const Material& m) { return m.id == mid; });
        std::erase_if(scene.animation, [&](const Track& t) { return t.target.substr(0, t.target.find('.')) == mid; });
    }
}

}  // namespace scene3d
