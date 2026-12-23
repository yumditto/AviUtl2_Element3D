#include "scene3d/model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <unordered_map>

#include "model_internal.hpp"
#include "text3d/parallel.hpp"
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
    // 大きさを先に調べて一度に読む (1 文字ずつ足すより速い。大きなモデルで数百 ms 違う)
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0) return std::nullopt;
    in.seekg(0, std::ios::beg);
    std::string data(static_cast<std::size_t>(size), '\0');
    if (size > 0 && !in.read(data.data(), static_cast<std::streamsize>(size))) return std::nullopt;
    return data;
}

std::string join_path(const std::string& path_of_file, std::string_view name) {
    if (is_absolute_path(name)) return std::string(name);
    const std::size_t cut = path_of_file.find_last_of("/\\");
    if (cut == std::string::npos) return std::string(name);
    return path_of_file.substr(0, cut + 1) + std::string(name);
}

void add_note(ModelFile& file, std::string note) {
    if (std::find(file.notes.begin(), file.notes.end(), note) == file.notes.end()) file.notes.push_back(std::move(note));
}

// KHR_texture_transform (glTF) は 画像 = 回転 × (拡大 × uv) + ずらし (左上が中心、uv を反時計回り = 画像を時計回り)、
// スロットは画像の中心のまわり (texture_map.hpp) なので、同じ行列になるずらしに直す
void set_slot_transform(TextureSlot& slot, text3d::Vec2 scale, float rotation, text3d::Vec2 offset) {
    slot.scale_x = scale.x;
    slot.scale_y = scale.y;
    slot.rotation = rotation;
    const text3d::UvMatrix m = text3d::texture_uv_matrix({scale, {0.0f, 0.0f}, rotation});
    slot.offset_x = m.u2 - offset.x;
    slot.offset_y = m.v2 - offset.y;
    // 繰り返しなら 1 枚分ずらしても同じ (ずらしの値を小さく)
    if (slot.wrap != TextureWrap::Repeat) return;
    slot.offset_x -= std::round(slot.offset_x);
    slot.offset_y -= std::round(slot.offset_y);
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
    out.runs = std::move(part.runs);  // 三角形の数と順は変わらない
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

std::uint32_t MeshNames::add(ModelFile& file, std::string_view name) {
    const std::string base = name.empty() ? std::string("メッシュ") : std::string(name);
    std::string unique = base;
    // 「A」「A」「A (2)」のように、付けた名前がファイルの名前と重なることもあるので、空くまで進める
    for (int n = ++used_[base]; n > 1;) {
        unique = base + " (" + std::to_string(n) + ")";
        if (!used_.count(unique)) {
            used_[unique] = 1;
            break;
        }
        n = ++used_[base];
    }
    file.meshes.push_back(std::move(unique));
    return static_cast<std::uint32_t>(file.meshes.size() - 1);
}

void begin_mesh_run(ModelPart& part, std::uint32_t mesh) {
    if (!part.runs.empty() && part.runs.back().mesh == mesh) return;
    part.runs.push_back({static_cast<std::uint32_t>(part.indices.size() / 3), mesh});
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

// 部品の UV (無い・壊れていれば 0)。u 右・v 下 (glTF と同じ。OBJ は読むときに上下を直してある)
text3d::Vec2 part_uv(const ModelPart& p, std::size_t i) {
    if (i >= p.uvs.size()) return {};
    const text3d::Vec2 uv = p.uvs[i];
    return std::isfinite(uv.x) && std::isfinite(uv.y) ? uv : text3d::Vec2{};
}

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

// 三角形 first〜last (番号) を、頂点を共有する形 (ExtrudedGlyph::indices) で作る (S4-8)。
// ファイルの頂点の番号を塊の中の番号に直し、使う頂点だけを持つ。面積の無い・座標の壊れた三角形は飛ばす (今まで通り)。
// 法線の壊れた頂点があれば false (呼ぶ側が三角形ごとの形で作る: 面の向きを法線の代わりにするため)
bool build_indexed(const ModelPart& p, std::size_t first, std::size_t last, float scale, Vec3 offset, bool two_sided,
                   text3d::FaceId face, Vec3 box_lo, Vec3 box_hi, text3d::ExtrudedGlyph& out, text3d::Bounds& bounds) {
    const std::size_t n = p.positions.size();
    // 使う三角形のファイルの頂点の番号 (3 つずつ)
    std::vector<std::uint32_t> refs;
    refs.reserve((last - first) * 3);
    std::uint32_t lo_ref = std::numeric_limits<std::uint32_t>::max(), hi_ref = 0;
    for (std::size_t tri = first; tri < last; ++tri) {
        const std::uint32_t idx[3] = {p.indices[tri * 3], p.indices[tri * 3 + 1], p.indices[tri * 3 + 2]};
        if (idx[0] >= n || idx[1] >= n || idx[2] >= n) continue;
        Vec3 v[3];
        bool ok = true;
        for (int k = 0; k < 3; ++k) {
            v[k] = p.positions[idx[k]] * scale + offset;
            ok = ok && finite3(v[k]);
        }
        if (!ok) continue;
        const float wl = text3d::length(text3d::cross(v[2] - v[0], v[1] - v[0]));
        if (!(wl > 0.0f)) continue;  // 面積の無い三角形
        for (const std::uint32_t i : idx) {
            refs.push_back(i);
            lo_ref = std::min(lo_ref, i);
            hi_ref = std::max(hi_ref, i);
        }
    }
    if (refs.empty()) return true;  // 描く三角形が無い (indices も空のまま)
    // ファイルの番号 → 塊の番号。番号の幅が狭ければ表 (速い)、広ければ並べて二分探索
    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
    const std::size_t span = static_cast<std::size_t>(hi_ref - lo_ref) + 1;
    std::vector<std::uint32_t> local_of;  // 表 (span 個)
    std::vector<std::uint32_t> sorted;    // 二分探索用 (使う頂点のファイルの番号、小さい順)
    std::vector<std::uint32_t> order;     // 塊の番号 → ファイルの番号
    if (span <= refs.size() * 4) {
        local_of.assign(span, kNone);
        for (const std::uint32_t r : refs) {
            std::uint32_t& l = local_of[r - lo_ref];
            if (l == kNone) {
                l = static_cast<std::uint32_t>(order.size());
                order.push_back(r);
            }
        }
    } else {
        sorted = refs;
        std::sort(sorted.begin(), sorted.end());
        sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
        order = sorted;
    }
    const auto local = [&](std::uint32_t r) -> std::uint32_t {
        if (!local_of.empty()) return local_of[r - lo_ref];
        return static_cast<std::uint32_t>(std::lower_bound(sorted.begin(), sorted.end(), r) - sorted.begin());
    };
    // 頂点 (法線が壊れていたら三角形ごとの形にまかせる)
    const std::size_t count = order.size();
    text3d::TriangleList& verts = out.walls;
    verts.clear();
    verts.reserve(two_sided ? count * 2 : count);
    text3d::MeshVertex base;
    base.face = face;
    base.glyph_lo_x = box_lo.x;
    base.glyph_lo_y = box_lo.y;
    base.glyph_hi_x = box_hi.x;
    base.glyph_hi_y = box_hi.y;
    base.letter = text3d::kNoLetter;  // 文字ではない (文字ごとの質感を当てない)
    Vec3 lo{}, hi{};
    for (std::size_t i = 0; i < count; ++i) {
        const std::uint32_t r = order[i];
        const Vec3 nrm = p.normals[r];
        const float l = text3d::length(nrm);
        if (!(l > 0.0f) || !std::isfinite(l)) {
            verts.clear();
            return false;
        }
        text3d::MeshVertex v = base;
        v.pos = p.positions[r] * scale + offset;
        v.normal = nrm * (1.0f / l);
        v.rest = v.pos;
        v.uv = part_uv(p, r);
        if (i == 0) lo = hi = v.pos;
        lo = {std::min(lo.x, v.pos.x), std::min(lo.y, v.pos.y), std::min(lo.z, v.pos.z)};
        hi = {std::max(hi.x, v.pos.x), std::max(hi.y, v.pos.y), std::max(hi.z, v.pos.z)};
        verts.push_back(v);
    }
    std::vector<std::uint32_t>& indices = out.indices;
    indices.reserve(two_sided ? refs.size() * 2 : refs.size());
    for (const std::uint32_t r : refs) indices.push_back(local(r));
    if (two_sided) {
        // 裏の面: 法線を反対にした頂点を後ろに足し、頂点の順を逆にする
        for (std::size_t i = 0; i < count; ++i) {
            text3d::MeshVertex v = verts[i];
            v.normal = -v.normal;
            verts.push_back(v);
        }
        const auto c = static_cast<std::uint32_t>(count);
        const std::size_t front = indices.size();
        for (std::size_t t = 0; t + 2 < front; t += 3) {
            indices.push_back(indices[t] + c);
            indices.push_back(indices[t + 2] + c);
            indices.push_back(indices[t + 1] + c);
        }
    }
    out.center = (lo + hi) * 0.5f;
    bounds = {lo, hi};
    return true;
}

// ファイルの単位 → 形の座標 (基準の大きさ)
struct BaseTransform {
    float scale = kModelBaseUnits;
    Vec3 offset{};
};
BaseTransform base_transform(const ModelFile& file, const ModelProps& mp) {
    BaseTransform t;
    if (!mp.fit) return t;
    const text3d::Bounds& b = file.bounds;
    const Vec3 ext = b.max - b.min;
    const float longest = std::max({ext.x, ext.y, ext.z});
    t.scale = longest > 0.0f ? kModelBaseSize / longest : 1.0f;
    t.offset = (b.min + b.max) * (-0.5f * t.scale);
    return t;
}

// 形の座標 → オブジェクトの座標の倍率 (model_draw_scale)
float draw_scale(const ModelProps& mp) {
    if (model_format_of(mp.file.path) == ModelFormat::Svg) return 1.0f;
    const float s = mp.fit ? finite_or(mp.size, kModelBaseSize) / kModelBaseSize : finite_or(mp.units, kModelBaseUnits) / kModelBaseUnits;
    return std::max(s, 1e-6f);  // 0 にすると行列が戻せなくなるので、ごく小さくする
}

// 塊 (同じ部品・同じ質感の番号の、続いた三角形)
constexpr std::size_t kTrisPerBlock = std::size_t{1} << 16;
struct Block {
    const ModelPart* part;
    std::size_t first, last;  // 三角形の番号
    std::uint32_t material;   // 描く質感の番号 (ファイルの質感、その後ろに追加した質感スロット)
};
std::vector<Block> plan_blocks(const ModelFile& file, const ModelProps& mp) {
    std::vector<Block> blocks;
    const auto add = [&](const ModelPart& p, std::size_t first, std::size_t last, std::uint32_t material) {
        for (std::size_t t = first; t < last; t += kTrisPerBlock) blocks.push_back({&p, t, std::min(last, t + kTrisPerBlock), material});
    };
    const std::vector<int> slots = model_mesh_slots(file, mp);
    if (slots.empty()) {
        // 割り当てなし: 部品ごと (メッシュの境目では分けない)
        for (const ModelPart& p : file.parts) add(p, 0, p.indices.size() / 3, p.material);
        return blocks;
    }
    const std::size_t files = mp.materials.size();
    for (const ModelPart& p : file.parts) {
        const std::size_t tris = p.indices.size() / 3;
        // オブジェクトに枠の無いファイルの質感は質感 1 で描く (そのままの番号だと追加したスロットに当たる)
        const std::uint32_t own = p.material < files ? p.material : 0;
        std::size_t begin = 0;
        std::uint32_t current = own;
        for (const MeshRun& r : p.runs) {
            const int s = r.mesh < slots.size() ? slots[r.mesh] : -1;
            const std::uint32_t next = s >= 0 ? static_cast<std::uint32_t>(files) + static_cast<std::uint32_t>(s) : own;
            if (next == current) continue;
            add(p, begin, std::min<std::size_t>(r.first, tris), current);
            begin = std::min<std::size_t>(r.first, tris);
            current = next;
        }
        add(p, begin, tris, current);
    }
    // 同じ質感を続けて並べる (描く回数を質感の数にする)
    std::stable_sort(blocks.begin(), blocks.end(), [](const Block& a, const Block& b) { return a.material < b.material; });
    return blocks;
}

// glTF・OBJ: 基準の大きさ (kModelBaseSize・kModelBaseUnits) で作る。見た目の大きさは model_draw_scale。
// 大きなモデルのため、三角形を塊 (kTrisPerBlock 枚) に分けて CPU のコアで並べて作り、塊ごとに 1 つの ExtrudedGlyph にする
// (つなげ直す写しを作らない)。頂点の rest・文字の外接矩形・letter もここで付ける (finish_mesh は通さない)
void build_parts(const ModelFile& file, const Object& object, text3d::TextMesh& mesh) {
    const ModelProps& mp = object.model;
    const text3d::Bounds& b = file.bounds;
    const BaseTransform base_pos = base_transform(file, mp);
    const float scale = base_pos.scale;
    const Vec3 offset = base_pos.offset;
    // 文字の外接矩形の代わり (グラデーションの「文字ごと」用): ファイル全体の外接直方体
    const Vec3 box_lo = b.min * scale + offset;
    const Vec3 box_hi = b.max * scale + offset;

    const std::vector<Block> blocks = plan_blocks(file, mp);
    std::vector<text3d::ExtrudedGlyph> out(blocks.size());
    std::vector<text3d::Bounds> out_bounds(blocks.size());
    std::vector<char> out_any(blocks.size(), 0);
    const auto build = [&](std::size_t bi) {
        const Block& blk = blocks[bi];
        const ModelPart& p = *blk.part;
        const int slot = static_cast<int>(std::min<std::uint32_t>(blk.material, kMaxModelMaterials - 1));
        const text3d::FaceId face = model_material_face(slot);
        out[bi].material = blk.material;  // 質感の番号 (上限なし。描くときに質感ごとの範囲にする)
        const bool two_sided =
            mp.double_sided || (p.material < file.materials.size() && file.materials[p.material].double_sided);
        const std::size_t n = p.positions.size();
        const bool has_normals = p.normals.size() == n;
        // 頂点を共有する形で作れればそれ (S4-8。頂点の数とメモリが約 1/3)。法線の無い・壊れた頂点がある塊は今まで通り
        if (has_normals && build_indexed(p, blk.first, blk.last, scale, offset, two_sided, face, box_lo, box_hi, out[bi],
                                         out_bounds[bi])) {
            out_any[bi] = out[bi].indices.empty() ? 0 : 1;
            return;
        }
        text3d::TriangleList& walls = out[bi].walls;
        walls.reserve((blk.last - blk.first) * (two_sided ? 6 : 3));
        Vec3 lo{}, hi{};
        bool any = false;
        text3d::MeshVertex base;
        base.face = face;
        base.glyph_lo_x = box_lo.x;
        base.glyph_lo_y = box_lo.y;
        base.glyph_hi_x = box_hi.x;
        base.glyph_hi_y = box_hi.y;
        base.letter = text3d::kNoLetter;  // 文字ではない (文字ごとの質感を当てない)
        for (std::size_t tri = blk.first; tri < blk.last; ++tri) {
            const std::uint32_t idx[3] = {p.indices[tri * 3], p.indices[tri * 3 + 1], p.indices[tri * 3 + 2]};
            if (idx[0] >= n || idx[1] >= n || idx[2] >= n) continue;
            text3d::MeshVertex v[3] = {base, base, base};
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
                v[k].rest = v[k].pos;
                v[k].uv = part_uv(p, idx[k]);
                if (!any) {
                    lo = hi = v[k].pos;
                    any = true;
                }
                lo = {std::min(lo.x, v[k].pos.x), std::min(lo.y, v[k].pos.y), std::min(lo.z, v[k].pos.z)};
                hi = {std::max(hi.x, v[k].pos.x), std::max(hi.y, v[k].pos.y), std::max(hi.z, v[k].pos.z)};
            }
            walls.push_back(v[0]);
            walls.push_back(v[1]);
            walls.push_back(v[2]);
            if (two_sided) {
                // 裏の面: 頂点の順を逆にし、法線を反対へ
                for (const int k : {0, 2, 1}) {
                    text3d::MeshVertex r = v[k];
                    r.normal = -r.normal;
                    walls.push_back(r);
                }
            }
        }
        out[bi].center = (lo + hi) * 0.5f;
        out_bounds[bi] = {lo, hi};
        out_any[bi] = any ? 1 : 0;
    };
    if (blocks.size() > 1) {
        text3d::parallel_for(blocks.size(), build);
    } else if (!blocks.empty()) {
        build(0);
    }
    bool any = false;
    text3d::Bounds all{};
    std::size_t tris = 0;
    for (std::size_t bi = 0; bi < blocks.size(); ++bi) {
        if (!out_any[bi]) continue;
        const text3d::Bounds& bb = out_bounds[bi];
        if (!any) {
            all = bb;
            any = true;
        }
        all.min = {std::min(all.min.x, bb.min.x), std::min(all.min.y, bb.min.y), std::min(all.min.z, bb.min.z)};
        all.max = {std::max(all.max.x, bb.max.x), std::max(all.max.y, bb.max.y), std::max(all.max.z, bb.max.z)};
        tris += text3d::triangle_count(out[bi]);
        mesh.glyphs.push_back(std::move(out[bi]));
    }
    mesh.bounds = all;
    mesh.letters_bounds = all;
    mesh.triangle_count = tris;
}

void append_float(std::string& k, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g|", static_cast<double>(v));
    k += buf;
}

}  // namespace

float model_draw_scale(const Object& object) {
    return object.type == ObjectType::Model ? draw_scale(object.model) : 1.0f;
}

text3d::Bounds model_draw_bounds(const Object& object, const text3d::Bounds& mesh_bounds) {
    const float s = model_draw_scale(object);
    return {mesh_bounds.min * s, mesh_bounds.max * s};
}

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
        finish_mesh(mesh);
    } else {
        build_parts(file, object, mesh);  // 外接直方体なども付ける
    }
    return mesh;
}

namespace {
// 代わりの箱の形の大きさ (model_draw_scale を掛けると、合わせるなら「大きさ」、合わせないなら 200)
float missing_box_size(const Object& object) {
    const float shown = object.model.fit ? std::max(finite_or(object.model.size, 200.0f), 1.0f) : 200.0f;
    return shown / model_draw_scale(object);
}
}  // namespace

text3d::TextMesh build_missing_model_mesh(const Object& object) {
    BasicShape box;
    const float s = missing_box_size(object);
    box.size = {s, s, s};
    return build_basic_shape_mesh(box);
}

int model_slot_index(const ModelProps& model, std::string_view slot) {
    for (std::size_t i = 0; i < model.slots.size(); ++i) {
        if (model.slots[i].id == slot) return static_cast<int>(i);
    }
    return -1;
}

bool uses_model_slots(const ModelProps& model) {
    return std::any_of(model.meshes.begin(), model.meshes.end(),
                       [&](const ModelMeshSlot& m) { return model_slot_index(model, m.slot) >= 0; });
}

std::vector<int> model_mesh_slots(const ModelFile& file, const ModelProps& model) {
    if (!uses_model_slots(model)) return {};
    std::unordered_map<std::string_view, int> by_name;
    for (const ModelMeshSlot& m : model.meshes) by_name.try_emplace(m.mesh, model_slot_index(model, m.slot));
    // メッシュが 1 つも無いファイルでも「割り当てあり」と分かるように 1 つは返す
    std::vector<int> out(std::max<std::size_t>(file.meshes.size(), 1), -1);
    for (std::size_t i = 0; i < file.meshes.size(); ++i) {
        if (const auto it = by_name.find(file.meshes[i]); it != by_name.end()) out[i] = it->second;
    }
    return out;
}

int model_mesh_at(const ModelFile& file, const Object& object, const std::array<Vec3, 3>& triangle) {
    // 形の頂点は同じ式で作るので、座標はぴったり一致する
    const BaseTransform base = base_transform(file, object.model);
    const auto same = [](Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    for (const ModelPart& p : file.parts) {
        const std::size_t n = p.positions.size();
        for (std::size_t t = 0; t + 2 < p.indices.size(); t += 3) {
            const std::uint32_t i[3] = {p.indices[t], p.indices[t + 1], p.indices[t + 2]};
            if (i[0] >= n || i[1] >= n || i[2] >= n) continue;
            const auto at = [&](int k) { return p.positions[i[k]] * base.scale + base.offset; };
            if (!same(at(0), triangle[0])) continue;
            const Vec3 b = at(1), c = at(2);
            // 両面の裏は 2 つ目と 3 つ目が逆
            if (!(same(b, triangle[1]) && same(c, triangle[2])) && !(same(c, triangle[1]) && same(b, triangle[2]))) continue;
            const auto tri = static_cast<std::uint32_t>(t / 3);
            const auto after = std::upper_bound(p.runs.begin(), p.runs.end(), tri,
                                                [](std::uint32_t v, const MeshRun& r) { return v < r.first; });
            return after == p.runs.begin() ? -1 : static_cast<int>(std::prev(after)->mesh);
        }
    }
    return -1;
}

std::vector<std::optional<text3d::Bounds>> model_mesh_bounds(const ModelFile& file, const Object& object,
                                                             std::span<const std::uint32_t> meshes) {
    const BaseTransform base = base_transform(file, object.model);
    std::vector<std::optional<text3d::Bounds>> out(meshes.size());
    constexpr std::size_t kNone = static_cast<std::size_t>(-1);
    std::vector<std::size_t> at(file.meshes.size(), kNone);  // メッシュの番号 → out の番号
    for (std::size_t i = 0; i < meshes.size(); ++i) {
        if (meshes[i] < at.size()) at[meshes[i]] = i;
    }
    for (const ModelPart& p : file.parts) {
        for (std::size_t i = 0; i < p.runs.size(); ++i) {
            const std::size_t to = p.runs[i].mesh < at.size() ? at[p.runs[i].mesh] : kNone;
            if (to == kNone) continue;
            std::optional<text3d::Bounds>& b = out[to];
            const std::size_t last = i + 1 < p.runs.size() ? p.runs[i + 1].first : p.indices.size() / 3;
            for (std::size_t k = std::size_t{p.runs[i].first} * 3; k < last * 3; ++k) {
                if (p.indices[k] >= p.positions.size()) continue;
                const Vec3 v = p.positions[p.indices[k]] * base.scale + base.offset;
                if (!finite3(v)) continue;
                if (!b) b = text3d::Bounds{v, v};
                b->min = {std::min(b->min.x, v.x), std::min(b->min.y, v.y), std::min(b->min.z, v.z)};
                b->max = {std::max(b->max.x, v.x), std::max(b->max.y, v.y), std::max(b->max.z, v.z)};
            }
        }
    }
    return out;
}

std::string model_shape_key(const Object& object, const std::optional<FileStamp>& stamp, bool draft) {
    const ModelProps& mp = object.model;
    std::string k = "model|";
    if (!stamp) {
        k += "missing|";
        append_float(k, missing_box_size(object));
        return k;
    }
    k += draft ? "D|" : "F|";
    k += stamp->path;
    k += '|' + std::to_string(stamp->time) + '|' + std::to_string(stamp->size) + '|';
    k += mp.fit ? "fit|" : "raw|";
    const bool svg = model_format_of(stamp->path) == ModelFormat::Svg;
    if (svg) append_float(k, mp.fit ? mp.size : mp.units);  // glTF・OBJ の大きさは描くときに掛ける (model_draw_scale)
    k += mp.double_sided ? "2|" : "1|";
    // メッシュの割り当て (M1-7)。質感の番号 (ファイルの質感の数 + 何番目のスロットか) が頂点に入る。
    // どのメッシュも使わないスロットは形に効かないので入れない (追加しただけでは作り直さない)
    if (!svg && uses_model_slots(mp)) k += "mesh" + std::to_string(mp.materials.size()) + '|';
    for (const ModelMeshSlot& m : mp.meshes) {
        const int s = svg ? -1 : model_slot_index(mp, m.slot);
        if (s < 0) continue;
        // 名前は何でも書けるので、長さを付けて区切りと混ざらないようにする
        k += std::to_string(m.mesh.size()) + ':' + m.mesh + '=' + std::to_string(s) + '|';
    }
    if (svg) {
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
namespace {

// 透過する質感の「透けて見える割合」(ファイルには無い値。ガラスのプリセットと同じ。残りは屈折した環境が映る)
constexpr float kFileSeeThrough = 0.95f;

// 厚みのあるガラス (KHR_materials_volume)。シーンの質感は「厚み 100px ごとに基本色が 1 回掛かる」(volume_absorption) なので、
// 厚みいっぱいに進んだ光の色 (基本色 × 減衰の色 ^ (厚み ÷ 減衰の距離)) が同じになる基本色に直す。
// とても薄い・厚いときは、何乗もした色が黒や白に寄りすぎないように止める (その分は濃さが変わる)
void set_volume(Material& out, const ModelMaterial& m, float unit_px) {
    const float t = m.thickness * unit_px;
    if (!std::isfinite(t) || t <= 0.0f || out.transmission <= 0.0f) return;
    out.thickness = std::min(t, 10000.0f);
    const float depth = std::isfinite(m.attenuation_distance) && m.attenuation_distance > 0.0f ? m.thickness / m.attenuation_distance : 0.0f;
    const float per_100px = text3d::kAbsorptionDistance / std::clamp(t, 50.0f, 200.0f);
    const auto tint = [&](float base, float attenuation) {
        return std::pow(base * std::pow(std::clamp(attenuation, 0.0f, 1.0f), depth), per_100px);
    };
    out.base_color = {tint(out.base_color.x, m.attenuation_color.x), tint(out.base_color.y, m.attenuation_color.y),
                      tint(out.base_color.z, m.attenuation_color.z)};
}

// unit_px = ファイルの 1 単位が何 px か
Material material_from_model(const ModelMaterial& m, const AssetPath& file, float unit_px) {
    Material out;
    out.preset.reset();
    const auto clamp01 = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 0.0f; };
    out.base_color = {clamp01(m.base_color.x), clamp01(m.base_color.y), clamp01(m.base_color.z)};
    out.metallic = clamp01(m.metallic);
    out.roughness = clamp01(m.roughness);
    const auto pos = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1000.0f) : 0.0f; };
    // 発光色は 1 まで、超えた分は「発光の強さ」に
    out.emission = {pos(m.emission.x), pos(m.emission.y), pos(m.emission.z)};
    const float peak = std::max({out.emission.x, out.emission.y, out.emission.z, 1.0f});
    out.emission = out.emission * (1.0f / peak);
    out.emission_strength = pos(m.emission_strength) * peak;
    out.specular = clamp01(m.specular);
    out.ior = std::isfinite(m.ior) && m.ior >= 1.0f ? std::min(m.ior, 3.0f) : 1.5f;
    out.transmission = clamp01(m.transmission);
    if (out.transmission > 0.0f) out.see_through = kFileSeeThrough;
    out.dispersion = std::isfinite(m.dispersion) ? std::clamp(m.dispersion, 0.0f, 0.3f) : 0.0f;
    set_volume(out, m, unit_px);
    out.iridescence = clamp01(m.iridescence);
    if (std::isfinite(m.film_thickness) && m.film_thickness > 0.0f) out.film_thickness = m.film_thickness;
    out.alpha_mode = m.alpha_mode;
    out.alpha_cutoff = clamp01(m.alpha_cutoff);
    if (m.alpha_mode != AlphaMode::Opaque) out.opacity = clamp01(m.opacity);
    out.normal_scale = std::isfinite(m.normal_scale) ? m.normal_scale : 1.0f;
    out.occlusion = clamp01(m.occlusion);
    for (std::size_t k = 0; k < m.textures.size(); ++k) {
        const TextureSlot& t = m.textures[k];
        const int image = t.file.image;
        if (image < 0 && t.file.path.empty()) continue;
        TextureSlot& slot = out.textures[k];
        slot = t;
        slot.file = image >= 0 ? file : sibling_asset(file, t.file.path);
        slot.file.image = image;
    }
    return out;
}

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

std::size_t material_count(const ModelFile& model) { return std::max<std::size_t>(model.materials.size(), 1); }

// その質感を使う部品のどれにも UV が無い (SVG は形を作るときに UV が付くので、部品が無ければ false)
bool material_without_uv(const ModelFile& model, std::size_t i) {
    bool used = false;
    for (const ModelPart& p : model.parts) {
        if (p.material != i || p.positions.empty()) continue;
        if (p.uvs.size() == p.positions.size()) return false;
        used = true;
    }
    return used;
}

// materials = ファイルの質感の今の値
Material file_material(const ModelFile& model, const std::vector<ModelMaterial>& materials, std::size_t i, const ModelProps& props) {
    const float unit_px = base_transform(model, props).scale * draw_scale(props);  // SVG には厚みが無い
    Material m = material_from_model(i < materials.size() ? materials[i] : ModelMaterial{}, props.file, unit_px);
    if (material_without_uv(model, i)) m.projection = UvProjection::Box;  // 三面投影なら UV が無くても画像を貼れる (M1-4)
    return m;
}

}  // namespace

std::vector<ModelMaterial> current_model_materials(const ModelFile& model) {
    std::vector<ModelMaterial> out = model.materials;
    if (model.mtl.empty()) return out;
    detail::MaterialNames by_name;
    for (std::size_t i = 0; i < out.size(); ++i) by_name.try_emplace(out[i].name, static_cast<std::uint32_t>(i));
    for (const std::string& mtl : model.mtl) detail::read_mtl(model.path, mtl, out, by_name, nullptr);
    out.resize(model.materials.size());
    return out;
}

Material model_file_material(const ModelFile& model, std::size_t i, const ModelProps& props) {
    return file_material(model, current_model_materials(model), i, props);
}

std::string add_model(Scene& scene, const AssetPath& file, const ModelFile& model) {
    Object o;
    o.id = make_unique_id(scene, "o");
    o.type = ObjectType::Model;
    o.name = file_stem(file);
    o.model.file = file;
    if (model.format == ModelFormat::Svg) o.model.units = 1.0f;  // SVG の 1px = シーンの 1
    const std::vector<ModelMaterial> materials = current_model_materials(model);
    for (std::size_t i = 0; i < material_count(model); ++i) {
        Material m = file_material(model, materials, i, o.model);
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
    const std::vector<ModelMaterial> materials = current_model_materials(model);
    for (std::size_t i = 0; i < n; ++i) {
        Material m = file_material(model, materials, i, object.model);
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
    // ファイルの質感より多い枠は外す (外した質感は消さない。ほかに使う物が無ければ一覧の「未使用」に残る。M1-1)
    if (ids.size() > n) ids.resize(n);
}

}  // namespace scene3d
