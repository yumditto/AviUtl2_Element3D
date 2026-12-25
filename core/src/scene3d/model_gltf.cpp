// glTF 2.0 (.gltf / .glb) を読む (S4-7、cgltf)。
// 既定のシーン (無ければ最初のシーン、それも無ければ親の無いノード全部) のノードをたどり、メッシュを
// ノードの変形ごと 1 つの形に焼き込む。三角形 (ストリップ・ファンも) だけを読み、線・点は読まない。
// スキン・モーフ・アニメーションは読まず、静止した形 (バインドの姿勢) で読む。Draco・meshopt の圧縮は読めない
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <cgltf.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_set>

#include "model_internal.hpp"
#include "scene3d/json.hpp"
#include "text3d/pbr.hpp"

namespace scene3d {

namespace {

using detail::add_note;

// cgltf のファイルの読み込み口: UTF-8 のパスで読む (cgltf の既定は fopen なので日本語のパスを開けない)
cgltf_result read_callback(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size,
                           void** data) {
    std::optional<std::string> bytes = detail::read_file(path ? path : "");
    if (!bytes) return cgltf_result_file_not_found;
    void* p = std::malloc(bytes->empty() ? 1 : bytes->size());
    if (!p) return cgltf_result_out_of_memory;
    if (!bytes->empty()) std::memcpy(p, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = p;
    return cgltf_result_success;
}

void release_callback(const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); }

// 質感・メッシュの名前。cgltf は JSON に書いてある形のまま返す (日本語を \uXXXX と書くソフトがある)
std::string name_of(const char* raw) { return raw ? json::unescape(raw) : std::string(); }

const char* result_message(cgltf_result r) {
    switch (r) {
        case cgltf_result_data_too_short: return "ファイルが途中で切れています";
        case cgltf_result_unknown_format: return "glTF・GLB ではありません";
        case cgltf_result_invalid_json: return "JSON の書き方が正しくありません";
        case cgltf_result_invalid_gltf: return "glTF の中身が正しくありません";
        case cgltf_result_file_not_found: return "ファイルが見つかりません";
        case cgltf_result_io_error: return "ファイルを読めません";
        case cgltf_result_out_of_memory: return "メモリが足りません";
        case cgltf_result_legacy_gltf: return "古い glTF 1.0 は読めません (2.0 で書き出してください)";
        default: return "読めません";
    }
}

// 画像のある質感が使う UV の組 (TEXCOORD_n の n)。頂点の UV は 1 組だけなので、基本色 (無ければ最初に見つかった画像) の組にする
int texcoord_of(const cgltf_texture_view& v) {
    return v.has_transform && v.transform.has_texcoord ? v.transform.texcoord : v.texcoord;
}

TextureWrap wrap_of(cgltf_wrap_mode m) {
    switch (m) {
        case cgltf_wrap_mode_clamp_to_edge: return TextureWrap::Clamp;
        case cgltf_wrap_mode_mirrored_repeat: return TextureWrap::Mirror;
        default: return TextureWrap::Repeat;
    }
}

struct MaterialReader {
    const cgltf_data* data;
    ModelFile& file;
    ModelMaterial out;
    int uv_set = -1;  // まだ決まっていなければ -1

    // 画像をスロットに入れる。使えない画像なら入れずに知らせて null
    TextureSlot* put(TextureKind kind, const cgltf_texture_view& view) {
        if (!view.texture) return nullptr;
        const cgltf_image* image = view.texture->image ? view.texture->image : view.texture->webp_image;
        if (!image) {
            if (view.texture->basisu_image) add_note(file, "KTX2 (Basis Universal) の画像は読めません (PNG・JPG で書き出してください)");
            return nullptr;
        }
        const int set = texcoord_of(view);
        if (uv_set < 0) uv_set = set;
        if (set != uv_set) {
            add_note(file, "2 組目の UV を使う画像は読みません (" + std::string(texture_label(kind)) + ")");
            return nullptr;
        }
        TextureSlot slot;
        if (std::string name = detail::gltf_file_uri(image->uri); !name.empty()) {
            slot.file.path = std::move(name);
        } else if (image->uri || image->buffer_view) {
            slot.file.image = static_cast<int>(cgltf_image_index(data, image));
        } else {
            return nullptr;
        }
        if (const cgltf_sampler* s = view.texture->sampler) {
            slot.wrap = wrap_of(s->wrap_s);
            if (s->wrap_s != s->wrap_t) add_note(file, "横と縦で違う貼り方の画像は、横の貼り方で描きます");
        }
        if (view.has_transform) {
            const cgltf_texture_transform& t = view.transform;
            detail::set_slot_transform(slot, {t.scale[0], t.scale[1]}, t.rotation * 180.0f / 3.14159265358979f, {t.offset[0], t.offset[1]});
        }
        out.texture(kind) = std::move(slot);
        return &out.texture(kind);
    }

    void read(const cgltf_material& m) {
        out.name = name_of(m.name);
        out.double_sided = m.double_sided != 0;
        if (m.has_pbr_metallic_roughness) {
            const cgltf_pbr_metallic_roughness& p = m.pbr_metallic_roughness;
            out.base_color = {p.base_color_factor[0], p.base_color_factor[1], p.base_color_factor[2]};
            out.opacity = p.base_color_factor[3];
            out.metallic = p.metallic_factor;
            out.roughness = p.roughness_factor;
            put(TextureKind::BaseColor, p.base_color_texture);
            put(TextureKind::MetallicRoughness, p.metallic_roughness_texture);
        } else if (m.has_pbr_specular_glossiness) {
            // 古い拡張 (KHR_materials_pbrSpecularGlossiness): 拡散の色・つや → 非金属
            const cgltf_pbr_specular_glossiness& p = m.pbr_specular_glossiness;
            out.base_color = {p.diffuse_factor[0], p.diffuse_factor[1], p.diffuse_factor[2]};
            out.opacity = p.diffuse_factor[3];
            out.metallic = 0.0f;
            out.roughness = 1.0f - p.glossiness_factor;
            put(TextureKind::BaseColor, p.diffuse_texture);
            // つや = 画像のα × 値。粗さ = 1 - つや は、反転した画像を値の強さで掛けたもの
            if (TextureSlot* t = put(TextureKind::Roughness, p.specular_glossiness_texture)) {
                t->channel = 3;
                t->invert = true;
                t->strength = p.glossiness_factor;
                out.roughness = 1.0f;
            }
        } else {
            out.base_color = {1.0f, 1.0f, 1.0f};
            out.metallic = 1.0f;  // glTF の既定 (質感の値が無いとき)
            out.roughness = 1.0f;
        }
        if (put(TextureKind::Normal, m.normal_texture)) out.normal_scale = m.normal_texture.scale;
        out.emission = {m.emissive_factor[0], m.emissive_factor[1], m.emissive_factor[2]};
        if (m.has_emissive_strength) out.emission_strength = m.emissive_strength.emissive_strength;
        put(TextureKind::Emission, m.emissive_texture);
        if (put(TextureKind::Occlusion, m.occlusion_texture)) out.occlusion = m.occlusion_texture.scale;
        out.alpha_cutoff = m.alpha_cutoff;
        out.alpha_mode = m.alpha_mode == cgltf_alpha_mode_mask    ? AlphaMode::Mask
                         : m.alpha_mode == cgltf_alpha_mode_blend ? AlphaMode::Blend
                                                                  : AlphaMode::Opaque;
        read_extensions(m);
        if (m.unlit) make_unlit();
    }

private:
    // 映り込み・透過の拡張 (KHR_materials_*)。画像は使えないので値だけを読み、知らせる
    void read_extensions(const cgltf_material& m) {
        bool images = false;
        if (m.has_ior && m.ior.ior >= 1.0f) out.ior = m.ior.ior;
        if (m.has_specular) {
            const cgltf_specular& s = m.specular;
            // F0 の色は灰色の倍率にする
            out.specular = s.specular_factor * (s.specular_color_factor[0] + s.specular_color_factor[1] + s.specular_color_factor[2]) / 3.0f;
            images = images || s.specular_texture.texture || s.specular_color_texture.texture;
        }
        if (m.has_transmission) {
            // 画像があるものは質感の一部だけがガラスなので、全部を透かすより透かさないほうが近い
            if (m.transmission.transmission_texture.texture) {
                add_note(file, "透過の画像は使えないので、質感「" + out.name + "」は透かさずに読みます");
            } else {
                out.transmission = m.transmission.transmission_factor;
            }
        }
        if (m.has_volume) {
            const cgltf_volume& v = m.volume;
            out.thickness = v.thickness_factor;
            out.attenuation_color = {v.attenuation_color[0], v.attenuation_color[1], v.attenuation_color[2]};
            out.attenuation_distance = v.attenuation_distance < std::numeric_limits<float>::max() ? v.attenuation_distance : 0.0f;
            images = images || v.thickness_texture.texture;
        }
        // 屈折率の広がり (KHR_materials_dispersion の式)。赤・青は真ん中からこの半分ずつ
        if (m.has_dispersion) out.dispersion = (out.ior - 1.0f) * 0.025f * m.dispersion.dispersion;
        if (m.has_iridescence) {
            out.iridescence = m.iridescence.iridescence_factor;
            // 画像が無いときの厚さ = 最大。色は 膜の屈折率 × 厚さ で決まるので、シーンの膜の屈折率で同じ色になる厚さに直す
            out.film_thickness = m.iridescence.iridescence_thickness_max * std::max(m.iridescence.iridescence_ior, 1.0f) / text3d::kFilmIor;
            images = images || m.iridescence.iridescence_texture.texture || m.iridescence.iridescence_thickness_texture.texture;
        }
        if (images) add_note(file, "映り込み・厚み・虹色の画像は使いません (値だけを読みます)");
        const auto unused = [&](bool has, const char* name) {
            if (has) add_note(file, std::string(name) + "は読みません");
        };
        unused(m.has_clearcoat && m.clearcoat.clearcoat_factor > 0.0f, "クリアコート");
        unused(m.has_sheen, "布のつや (sheen)");
        unused(m.has_anisotropy && m.anisotropy.anisotropy_strength > 0.0f, "異方性の映り込み");
    }

    // KHR_materials_unlit: 照らさずに基本色のまま出す = 黒い面を基本色で光らせる。基本色の画像は切り抜き・半透明のαのために残す
    void make_unlit() {
        out.emission = out.base_color;
        out.emission_strength = 1.0f;
        out.texture(TextureKind::Emission) = out.texture(TextureKind::BaseColor);
        out.base_color = {0.0f, 0.0f, 0.0f};
        out.metallic = 0.0f;
        out.roughness = 1.0f;
        out.specular = 0.0f;
        for (const TextureKind k : {TextureKind::MetallicRoughness, TextureKind::Normal, TextureKind::Occlusion}) out.texture(k) = {};
    }
};

// 4x4 (列優先) で点・向きを写す
Vec3 transform_point(const float* m, Vec3 p) {
    return {m[0] * p.x + m[4] * p.y + m[8] * p.z + m[12], m[1] * p.x + m[5] * p.y + m[9] * p.z + m[13],
            m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]};
}

// 変形の拡大率 (体積の 3 乗根)
float scale_of(const float* m) {
    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
    return std::cbrt(std::abs(det));
}

struct Mat3c {
    float a[9];  // 行優先
};

// 法線の行列 (左上 3x3 の逆行列の転置) と、行列式の符号
Mat3c normal_matrix(const float* m, bool& flipped) {
    // 左上 3x3 (行優先 r[i][j] = m[j * 4 + i])
    const float r00 = m[0], r01 = m[4], r02 = m[8];
    const float r10 = m[1], r11 = m[5], r12 = m[9];
    const float r20 = m[2], r21 = m[6], r22 = m[10];
    const float c00 = r11 * r22 - r12 * r21, c01 = r12 * r20 - r10 * r22, c02 = r10 * r21 - r11 * r20;
    const float c10 = r02 * r21 - r01 * r22, c11 = r00 * r22 - r02 * r20, c12 = r01 * r20 - r00 * r21;
    const float c20 = r01 * r12 - r02 * r11, c21 = r02 * r10 - r00 * r12, c22 = r00 * r11 - r01 * r10;
    const float det = r00 * c00 + r01 * c01 + r02 * c02;
    flipped = det < 0.0f;
    // 逆行列の転置 = 余因子行列 / det。向きだけ使うので det の大きさは割らず符号だけ合わせる
    const float s = det < 0.0f ? -1.0f : 1.0f;
    return {{c00 * s, c01 * s, c02 * s, c10 * s, c11 * s, c12 * s, c20 * s, c21 * s, c22 * s}};
}

Vec3 mul(const Mat3c& n, Vec3 v) {
    return {n.a[0] * v.x + n.a[1] * v.y + n.a[2] * v.z, n.a[3] * v.x + n.a[4] * v.y + n.a[5] * v.z,
            n.a[6] * v.x + n.a[7] * v.y + n.a[8] * v.z};
}

bool readable(const cgltf_accessor* a) {
    if (!a || a->count == 0) return false;
    if (a->is_sparse) return true;
    if (!a->buffer_view) return false;
    return a->buffer_view->data || (a->buffer_view->buffer && a->buffer_view->buffer->data);
}

std::vector<float> unpack(const cgltf_accessor* a, std::size_t comps) {
    if (!readable(a) || cgltf_num_components(a->type) != comps) return {};
    std::vector<float> out(a->count * comps);
    if (cgltf_accessor_unpack_floats(a, out.data(), out.size()) != out.size()) return {};
    return out;
}

const cgltf_accessor* find_attr(const cgltf_primitive& p, cgltf_attribute_type type, int index) {
    for (cgltf_size i = 0; i < p.attributes_count; ++i) {
        if (p.attributes[i].type == type && p.attributes[i].index == index) return p.attributes[i].data;
    }
    return nullptr;
}

struct Loader {
    cgltf_data* data = nullptr;
    ModelFile& file;
    const std::vector<int>& uv_sets;  // [質感の番号] 使う UV の組 (TEXCOORD_n)
    std::vector<ModelPart> parts;  // [質感の番号]
    std::unordered_set<std::uint32_t> scaled;  // 厚みをファイルの単位に直した質感
    std::uint32_t default_material = 0xffffffffu;
    detail::MeshNames names;

    std::uint32_t material_of(const cgltf_primitive& p) {
        if (p.material) return static_cast<std::uint32_t>(cgltf_material_index(data, p.material));
        if (default_material == 0xffffffffu) {
            default_material = static_cast<std::uint32_t>(file.materials.size());
            ModelMaterial m;
            m.name = "既定";
            m.base_color = {1.0f, 1.0f, 1.0f};
            m.metallic = 1.0f;
            m.roughness = 1.0f;
            file.materials.push_back(m);
        }
        return default_material;
    }

    int uv_sets_of(std::uint32_t material) const { return material < uv_sets.size() ? uv_sets[material] : 0; }

    // mesh: このノードのメッシュの番号 (まだ無ければ -1。描ける三角形があったときに付ける)
    void add_primitive(const cgltf_primitive& prim, const float* world, const cgltf_node& node, std::int64_t& mesh) {
        if (prim.has_draco_mesh_compression) {
            add_note(file, "Draco で圧縮したメッシュは読めません (圧縮せずに書き出してください)");
            return;
        }
        if (prim.type != cgltf_primitive_type_triangles && prim.type != cgltf_primitive_type_triangle_strip &&
            prim.type != cgltf_primitive_type_triangle_fan) {
            add_note(file, "線・点のメッシュは読みません");
            return;
        }
        if (prim.targets_count > 0) add_note(file, "モーフ (シェイプキー) は読みません (元の形で読みます)");
        const cgltf_accessor* pos_a = find_attr(prim, cgltf_attribute_type_position, 0);
        const std::vector<float> pos = unpack(pos_a, 3);
        if (pos.empty()) {
            add_note(file, "読めないメッシュがありました (meshopt などの圧縮・頂点の位置が無い)");
            return;
        }
        const std::size_t count = pos.size() / 3;
        const std::vector<float> nrm = unpack(find_attr(prim, cgltf_attribute_type_normal, 0), 3);
        const std::uint32_t material = material_of(prim);
        const std::vector<float> uv = unpack(find_attr(prim, cgltf_attribute_type_texcoord, uv_sets_of(material)), 2);
        const bool has_n = nrm.size() == count * 3;
        const bool has_uv = uv.size() == count * 2;
        std::vector<std::uint32_t> idx;
        if (prim.indices) {
            if (!readable(prim.indices)) {
                add_note(file, "読めないメッシュがありました (meshopt などの圧縮)");
                return;
            }
            idx.resize(prim.indices->count);
            for (std::size_t i = 0; i < idx.size(); ++i) {
                idx[i] = static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i));
            }
        } else {
            idx.resize(count);
            for (std::size_t i = 0; i < count; ++i) idx[i] = static_cast<std::uint32_t>(i);
        }
        // 三角形の並びにする (ストリップ・ファン)
        std::vector<std::uint32_t> tri;
        if (prim.type == cgltf_primitive_type_triangles) {
            tri = std::move(idx);
            tri.resize(tri.size() / 3 * 3);
        } else if (prim.type == cgltf_primitive_type_triangle_strip) {
            for (std::size_t i = 2; i < idx.size(); ++i) {
                const bool odd = (i % 2) == 1;
                tri.insert(tri.end(), {idx[i - 2], odd ? idx[i] : idx[i - 1], odd ? idx[i - 1] : idx[i]});
            }
        } else {
            for (std::size_t i = 2; i < idx.size(); ++i) tri.insert(tri.end(), {idx[0], idx[i - 1], idx[i]});
        }
        bool flipped = false;
        const Mat3c nm = normal_matrix(world, flipped);
        ModelPart part;
        part.material = material;
        part.positions.resize(count);
        if (has_n) part.normals.resize(count);
        if (has_uv) part.uvs.resize(count);
        // 厚み・減衰の距離はノードの中の長さなので、ノードの拡大を掛ける (同じ質感を違う大きさのノードで使っていれば最初のもの)
        if (material < file.materials.size() && scaled.insert(material).second) {
            ModelMaterial& m = file.materials[material];
            m.thickness *= scale_of(world);
            m.attenuation_distance *= scale_of(world);
        }
        for (std::size_t i = 0; i < count; ++i) {
            const Vec3 p = transform_point(world, {pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]});
            part.positions[i] = {p.x, -p.y, -p.z};  // y 上・手前 +z → シーンの向き
            if (has_n) {
                const Vec3 n = mul(nm, {nrm[i * 3], nrm[i * 3 + 1], nrm[i * 3 + 2]});
                part.normals[i] = {n.x, -n.y, -n.z};
            }
            if (has_uv) part.uvs[i] = {uv[i * 2], uv[i * 2 + 1]};
        }
        // glTF は手前から見て反時計回りが表。シーンの規約 (時計回り) へ入れ替える (鏡写しの変形ならそのまま)
        part.indices.reserve(tri.size());
        for (std::size_t t = 0; t + 2 < tri.size(); t += 3) {
            if (tri[t] >= count || tri[t + 1] >= count || tri[t + 2] >= count) continue;
            if (flipped) {
                part.indices.insert(part.indices.end(), {tri[t], tri[t + 1], tri[t + 2]});
            } else {
                part.indices.insert(part.indices.end(), {tri[t], tri[t + 2], tri[t + 1]});
            }
        }
        if (part.indices.empty()) return;
        if (!has_n) detail::make_normals(part, 0.0f);  // glTF の決まり: 法線が無ければ面ごと (平ら)
        // 同じ質感の部品へまとめる
        if (parts.size() <= part.material) parts.resize(part.material + 1);
        ModelPart& dst = parts[part.material];
        dst.material = part.material;
        if (mesh < 0) {
            // ノードの名前 (Blender などの一覧に出るオブジェクトの名前)、無ければメッシュの名前
            mesh = names.add(file, name_of(node.name && node.name[0] ? node.name : node.mesh->name));
        }
        detail::begin_mesh_run(dst, static_cast<std::uint32_t>(mesh));
        const auto base = static_cast<std::uint32_t>(dst.positions.size());
        dst.positions.insert(dst.positions.end(), part.positions.begin(), part.positions.end());
        dst.normals.insert(dst.normals.end(), part.normals.begin(), part.normals.end());
        // UV の無いメッシュは 0 (同じ質感のほかのメッシュの UV は残す)。どれにも無ければ持たない
        if (has_uv || !dst.uvs.empty()) {
            dst.uvs.resize(base);
            dst.uvs.insert(dst.uvs.end(), part.uvs.begin(), part.uvs.end());
            dst.uvs.resize(dst.positions.size());
        }
        for (const std::uint32_t i : part.indices) dst.indices.push_back(base + i);
    }

    void visit(const cgltf_node* node, int depth) {
        if (!node || depth > 256) return;
        if (node->mesh) {
            float world[16];
            cgltf_node_transform_world(node, world);
            if (node->skin) add_note(file, "スキン (ボーン) は読みません (バインドの姿勢で読みます)");
            std::int64_t mesh = -1;
            for (cgltf_size i = 0; i < node->mesh->primitives_count; ++i) add_primitive(node->mesh->primitives[i], world, *node, mesh);
        }
        for (cgltf_size i = 0; i < node->children_count; ++i) visit(node->children[i], depth + 1);
    }
};

}  // namespace

ModelFile parse_gltf(const void* bytes, std::size_t size, const std::string& path) {
    ModelFile file;
    file.format = ModelFormat::Gltf;
    cgltf_options options{};
    options.file.read = read_callback;
    options.file.release = release_callback;
    cgltf_data* data = nullptr;
    cgltf_result r = cgltf_parse(&options, bytes, size, &data);
    if (r != cgltf_result_success) {
        file.error = result_message(r);
        return file;
    }
    for (cgltf_size i = 0; i < data->buffers_count; ++i) {
        // cgltf は uri の %20 だけを直す (JSON のエスケープは直さないので、日本語の名前の .bin が見つからないことがある)
        if (char* uri = data->buffers[i].uri; uri && std::strncmp(uri, "data:", 5) != 0) {
            const std::string name = json::unescape(uri);  // 直すと短くなるだけなので、同じ場所に書き戻せる
            std::memcpy(uri, name.c_str(), name.size() + 1);
        }
    }
    r = cgltf_load_buffers(&options, data, path.c_str());
    if (r != cgltf_result_success) {
        file.error = std::string("データ (.bin) を読めません: ") + result_message(r);
        cgltf_free(data);
        return file;
    }
    std::vector<int> uv_sets;
    for (cgltf_size i = 0; i < data->materials_count; ++i) {
        MaterialReader reader{data, file, {}, -1};
        reader.read(data->materials[i]);
        file.materials.push_back(std::move(reader.out));
        uv_sets.push_back(std::max(reader.uv_set, 0));
    }
    Loader loader{data, file, uv_sets, {}, {}, 0xffffffffu, {}};
    const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count > 0 ? &data->scenes[0] : nullptr);
    if (scene) {
        for (cgltf_size i = 0; i < scene->nodes_count; ++i) loader.visit(scene->nodes[i], 0);
    } else {
        for (cgltf_size i = 0; i < data->nodes_count; ++i) {
            if (!data->nodes[i].parent) loader.visit(&data->nodes[i], 0);
        }
    }
    if (data->animations_count > 0) add_note(file, "アニメーションは読みません (動きはエディタのキーで付けてください)");
    cgltf_free(data);
    for (ModelPart& p : loader.parts) {
        if (!p.indices.empty()) file.parts.push_back(std::move(p));
    }
    if (file.materials.empty()) file.materials.push_back({});
    detail::finish_model(file);
    if (file.parts.empty() && file.error.empty()) file.error = "描ける三角形がありません";
    return file;
}

}  // namespace scene3d
