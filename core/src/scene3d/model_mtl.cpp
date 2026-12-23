// OBJ の質感のファイル (MTL) を読む (S4-7・M1-9)。昔からの Kd・Ke・Ns・d と、PBR 拡張 (Pr・Pm・map_Pr・map_Pm・norm など)。
//
// MTL には決まりがゆるい所が多いので、値は次のように決める (docs/m1-material-design.md 4.15):
// - 画像があるとき、灰色の Kd と Pr・Pm は使わず画像どおりにする (書き出す側の既定の値が残っているだけのことが多い。
//   Blender も画像があれば値を使わない)。色の付いた Kd・Ke は画像に掛ける
// - map_Bump は、法線マップのことも白黒の高さのこともある。ファイルの名前と書き出した道具で見分ける (高さは M1-11)
// - 画像の場所は .mtl のフォルダから。無ければ (ほかの PC の絶対パスなど) モデルのフォルダと textures フォルダを名前で探す。
//   絶対パスも、同じ名前の画像がモデルの近くにあればそちらを使う (フォルダごと移せるように)
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "line_scan.hpp"
#include "model_internal.hpp"
#include "scene3d/pbr_set.hpp"

namespace scene3d::detail {

namespace {

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// 語の全体が数か ("1.png" は数ではない)
bool parse_number(std::string_view w, float& out) {
    return parse_float(w, out) && w.find_first_not_of("+-.0123456789eE") == std::string_view::npos;
}

// 続く数を max 個まで読む (s を進める)。読んだ数
int read_numbers(std::string_view& s, float* v, int max) {
    int n = 0;
    while (n < max) {
        std::string_view rest = s;
        if (!parse_number(next_word(rest), v[n])) break;
        s = rest;
        ++n;
    }
    return n;
}

std::string_view file_name(std::string_view path) {
    const std::size_t cut = path.find_last_of("/\\");
    return cut == std::string_view::npos ? path : path.substr(cut + 1);
}
// フォルダの部分 (終わりの区切りを含む。無ければ空)
std::string_view folder_of(std::string_view path) { return path.substr(0, path.size() - file_name(path).size()); }

// 行ごとに呼ぶ (改行は \n・\r\n・\r)
template <class F>
void each_line(std::string_view text, F&& f) {
    while (!text.empty()) {
        const std::size_t end = text.find_first_of("\r\n");
        f(text.substr(0, end));
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
}

// 画像の指定。使う物だけ
enum class Map { Color, Emission, Roughness, Metallic, Exponent, Normal, Bump, Height, Opacity, Occlusion, Orm, Rma, Count };

std::optional<Map> map_of(std::string_view key) {
    struct Key {
        std::string_view name;
        Map map;
    };
    constexpr Key kKeys[] = {
        {"map_kd", Map::Color},     {"map_ke", Map::Emission},    {"map_emissive", Map::Emission}, {"map_pr", Map::Roughness},
        {"map_pm", Map::Metallic},  {"map_ns", Map::Exponent},    {"norm", Map::Normal},           {"map_norm", Map::Normal},
        {"map_kn", Map::Normal},    {"map_bump", Map::Bump},      {"bump", Map::Bump},             {"map_d", Map::Opacity},
        {"disp", Map::Height},      {"map_disp", Map::Height},
        {"map_tr", Map::Opacity},   {"map_ao", Map::Occlusion},   {"map_orm", Map::Orm},           {"map_rma", Map::Rma},
    };
    for (const Key& k : kKeys) {
        if (k.name == key) return k.map;
    }
    return std::nullopt;
}

struct MapLine {
    std::string file;  // 書いてある名前 (空ならなし)
    TextureSlot slot;  // 貼り方 (file 以外)
    int channel = -1;  // -imfchan (無ければ -1)
    std::optional<float> strength;  // -bm
};

// 画像の行 (指定の後にファイルの名前。名前は空白を含むことがある)
MapLine parse_map(std::string_view s) {
    MapLine m;
    float scale[3] = {1.0f, 1.0f, 1.0f}, offset[3] = {0.0f, 0.0f, 0.0f}, skip[3] = {};
    for (;;) {
        std::string_view rest = s;
        const std::string key = lower(next_word(rest));
        if (key == "-s") {
            read_numbers(rest, scale, 3);
        } else if (key == "-o") {
            read_numbers(rest, offset, 3);
        } else if (key == "-t") {
            read_numbers(rest, skip, 3);
        } else if (key == "-mm") {
            read_numbers(rest, skip, 2);
        } else if (key == "-bm") {
            if (read_numbers(rest, skip, 1) == 1) m.strength = skip[0];
        } else if (key == "-clamp") {
            if (lower(next_word(rest)) == "on") m.slot.wrap = TextureWrap::Clamp;
        } else if (key == "-imfchan") {
            const std::string c = lower(next_word(rest));
            m.channel = c == "g" ? 1 : c == "b" ? 2 : c == "m" ? 3 : 0;  // m = 切り抜きの面 (α)。l (明るさ)・z は R で読む
        } else if (key == "-blendu" || key == "-blendv" || key == "-cc" || key == "-boost" || key == "-texres" || key == "-type") {
            next_word(rest);
        } else {
            break;
        }
        s = rest;
    }
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    m.file = std::string(s);
    // OBJ の UV は左下が原点: 画像 = uv × scale + offset。左上が原点のスロットへ (v' = 1 - v)
    for (float& f : scale) f = f == 0.0f ? 1.0f : f;
    set_slot_transform(m.slot, {scale[0], scale[1]}, 0.0f, {offset[0], 1.0f - scale[1] - offset[1]});
    return m;
}

// 高さの画像の深さ (Material::height_scale)。disp = 形を動かす画像、map_Bump = 陰影だけの浅い凹凸
constexpr float kDispScale = 0.05f;
constexpr float kBumpScale = 0.02f;

// 法線マップか。白黒の高さなら false。blender = Blender の書き出し (map_Bump はいつも法線マップ)
bool is_normal_map(std::string_view file, bool blender) {
    PbrName name;
    if (parse_pbr_name(file, name)) {
        if (name.map == PbrMap::NormalGl || name.map == PbrMap::NormalDx) return true;
        if (name.map == PbrMap::Height) return false;
    }
    if (blender) return true;
    std::string stem = lower(file_name(file));
    stem.resize(std::min(stem.size(), stem.find_last_of('.')));
    return stem.ends_with("_n") || stem.ends_with("-n") || stem.ends_with("_nm") || stem.ends_with("_nmap");
}

PbrMap kind_of(std::string_view file) {
    PbrName name;
    return parse_pbr_name(file, name) ? name.map : PbrMap::Other;
}

bool is_gray(Vec3 c) { return std::max({c.x, c.y, c.z}) - std::min({c.x, c.y, c.z}) < 0.01f; }

// 1 つの質感 (newmtl から次の newmtl まで) に書いてあったもの
struct Mtl {
    std::optional<Vec3> kd, ke;
    std::optional<Vec3> tf;
    std::optional<float> ns, pr, pm, d, tr, ni, illum;
    std::array<MapLine, static_cast<std::size_t>(Map::Count)> maps;
    MapLine& map(Map m) { return maps[static_cast<std::size_t>(m)]; }
    bool has(Map m) const { return !maps[static_cast<std::size_t>(m)].file.empty(); }
};

class Reader {
public:
    Reader(const std::string& model_path, std::string_view folder, bool blender, ModelFile* notes)
        : model_path_(model_path), folder_(folder), blender_(blender), notes_(notes) {}

    ModelMaterial finish(Mtl& in, std::string name) {
        ModelMaterial out;
        out.name = std::move(name);
        // 基本色
        if (in.has(Map::Color)) {
            put(out, TextureKind::BaseColor, in.map(Map::Color));
            out.base_color = in.kd && !is_gray(*in.kd) ? *in.kd : Vec3{1.0f, 1.0f, 1.0f};
        } else if (in.kd) {
            out.base_color = *in.kd;
        }
        // 発光
        if (in.ke) out.emission = *in.ke;
        if (in.has(Map::Emission)) {
            put(out, TextureKind::Emission, in.map(Map::Emission));
            if (std::max({out.emission.x, out.emission.y, out.emission.z}) <= 0.0f) out.emission = {1.0f, 1.0f, 1.0f};
        }
        read_surface(in, out);
        read_normal(in, out);
        read_transmission(in, out);
        read_opacity(in, out);
        return out;
    }

private:
    // 画像の名前を、モデルのフォルダからの名前にする。見つからなければ .mtl のフォルダからの名前
    // (ほかの PC の絶対パスなら、.mtl と同じフォルダの同じ名前。そこに置けば出る)
    std::string find_image(const std::string& name) {
        std::vector<std::string> names;
        const auto beside = [&](std::string_view n) { return std::string(folder_) + std::string(n); };
        const bool absolute = is_absolute_path(name);
        const std::string base(file_name(name));
        if (!absolute) {
            names.push_back(beside(name));
            if (const std::size_t space = name.find_last_of(" \t"); space != std::string::npos) {
                names.push_back(beside(std::string_view(name).substr(space + 1)));  // 知らない指定が前に付いている
            }
            if (!folder_.empty()) names.push_back(name);
        }
        names.push_back(beside(base));
        if (!folder_.empty()) names.push_back(base);
        names.push_back("textures/" + base);
        names.push_back("../textures/" + base);  // source/model.obj と textures/ に分けて配布されているもの
        for (const std::string& n : names) {
            if (stat_file(join_path(model_path_, n))) return n;
        }
        if (absolute && exists(name)) {
            // モデルのフォルダの中なら相対に
            const std::string rel = relative_path(parent_directory(model_path_), name);
            return rel.empty() || rel.starts_with("..") ? name : rel;
        }
        return absolute ? beside(base) : names.front();
    }

    // 絶対パスのファイルがあるか。つながらないネットワークの場所は調べるだけで何秒もかかるので、1 度だめなら次からは調べない
    bool exists(const std::string& path) {
        const bool network = path.size() > 2 && path.find_first_not_of("/\\") == 2;
        const std::string server = network ? path.substr(0, path.find_first_of("/\\", 2)) : std::string();
        if (network && server == lost_server_) return false;
        if (stat_file(path)) return true;
        if (network) lost_server_ = server;
        return false;
    }

    TextureSlot& put(ModelMaterial& out, TextureKind kind, const MapLine& m, int channel = 0) {
        TextureSlot& t = out.texture(kind);
        t = m.slot;
        t.file.path = find_image(m.file);
        t.channel = m.channel >= 0 ? m.channel : channel;
        return t;
    }

    // 金属感・粗さ・AO
    void read_surface(Mtl& in, ModelMaterial& out) {
        if (in.pm) out.metallic = std::clamp(*in.pm, 0.0f, 1.0f);
        if (in.pr) {
            out.roughness = std::clamp(*in.pr, 0.0f, 1.0f);
        } else if (in.ns) {
            out.roughness = std::clamp(1.0f - std::sqrt(std::clamp(*in.ns / 1000.0f, 0.0f, 1.0f)), 0.0f, 1.0f);  // Blender と同じ式
        }
        const MapLine& rough = in.map(Map::Roughness);
        const MapLine& metal = in.map(Map::Metallic);
        // 1 枚に AO = R・粗さ = G・金属感 = B をまとめた画像 (名前か、両方に同じ画像を指していることで見分ける)
        const PbrMap rough_kind = kind_of(rough.file), metal_kind = kind_of(metal.file);
        const auto packed = [](PbrMap k) { return k == PbrMap::Packed || k == PbrMap::MetalRough; };
        const bool same = !rough.file.empty() && rough.file == metal.file;
        const bool ao = rough_kind == PbrMap::Packed || metal_kind == PbrMap::Packed || in.has(Map::Orm);
        if (in.has(Map::Orm) || (same && rough.channel < 0 && metal.channel < 0)) {
            put(out, TextureKind::MetallicRoughness, in.has(Map::Orm) ? in.map(Map::Orm) : rough);
            out.metallic = out.roughness = 1.0f;
        } else if (in.has(Map::Rma)) {  // 粗さ = R・金属感 = G・AO = B
            put(out, TextureKind::Roughness, in.map(Map::Rma), 0);
            put(out, TextureKind::Metallic, in.map(Map::Rma), 1);
            out.metallic = out.roughness = 1.0f;
        } else {
            if (in.has(Map::Roughness)) {
                put(out, TextureKind::Roughness, rough, packed(rough_kind) ? 1 : 0).invert = rough_kind == PbrMap::Gloss;
                out.roughness = 1.0f;
            } else if (in.has(Map::Exponent)) {
                // 鋭さの画像: 決まりでは明るいほどつるつる。Blender は粗さをそのまま書く
                const PbrMap kind = kind_of(in.map(Map::Exponent).file);
                put(out, TextureKind::Roughness, in.map(Map::Exponent)).invert = kind != PbrMap::Roughness && (!blender_ || kind == PbrMap::Gloss);
                out.roughness = 1.0f;
            }
            if (in.has(Map::Metallic)) {
                put(out, TextureKind::Metallic, metal, packed(metal_kind) ? 2 : 0);
                out.metallic = 1.0f;
            }
        }
        if (in.has(Map::Occlusion)) {
            put(out, TextureKind::Occlusion, in.map(Map::Occlusion));
        } else if (in.has(Map::Rma)) {
            put(out, TextureKind::Occlusion, in.map(Map::Rma), 2);
        } else if (ao) {
            put(out, TextureKind::Occlusion, in.has(Map::Orm) ? in.map(Map::Orm) : packed(rough_kind) ? rough : metal);
        }
    }

    void read_normal(Mtl& in, ModelMaterial& out) {
        const MapLine* m = nullptr;
        if (in.has(Map::Normal)) m = &in.map(Map::Normal);
        const bool bump_is_normal = in.has(Map::Bump) && is_normal_map(in.map(Map::Bump).file, blender_);
        if (!m && bump_is_normal) m = &in.map(Map::Bump);
        // 高さ (M1-11): disp、無ければ白黒の map_Bump
        if (in.has(Map::Height)) {
            read_height(in.map(Map::Height), kDispScale, out);
        } else if (in.has(Map::Bump) && !bump_is_normal) {
            read_height(in.map(Map::Bump), kBumpScale, out);
        }
        if (!m) return;
        TextureSlot& t = put(out, TextureKind::Normal, *m);
        t.channel = 0;
        t.invert = kind_of(m->file) == PbrMap::NormalDx;
        out.normal_scale = m->strength.value_or(1.0f);
    }

    // 深さは scale × -bm。-bm の単位は道具でばらばら (0.02 も 1 も「ふつう」) なので、4 分の 1〜4 倍に収める。負なら裏返す
    void read_height(const MapLine& m, float scale, ModelMaterial& out) {
        put(out, TextureKind::Height, m).invert = m.strength.value_or(1.0f) < 0.0f;
        const float amount = std::fabs(m.strength.value_or(1.0f));
        out.height_scale = amount > 0.0f ? scale * std::clamp(amount, 0.25f, 4.0f) : 0.0f;
    }

    void read_transmission(Mtl& in, ModelMaterial& out) {
        if (in.ni && *in.ni > 1.0f) out.ior = *in.ni;  // 1 は書き出しの既定 (そのままだと映り込みが無くなる)
        // Tf (透過の色) は不透明でも 1 1 1 と書く道具があるので、PBR 拡張のある書き出し (Blender) のときだけ使う。
        // d 0 + ガラスの illum (4・6・7・9) もガラス
        const bool pbr = in.pr || in.pm || in.has(Map::Roughness) || in.has(Map::Metallic);
        const bool glass = in.illum && (*in.illum == 4.0f || *in.illum == 6.0f || *in.illum == 7.0f || *in.illum == 9.0f);
        if (pbr && in.tf) {
            out.transmission = std::clamp((in.tf->x + in.tf->y + in.tf->z) / 3.0f, 0.0f, 1.0f);
        } else if (glass && in.d && *in.d <= 0.0f) {
            out.transmission = 1.0f;
        }
    }

    void read_opacity(Mtl& in, ModelMaterial& out) {
        const float d = in.d ? *in.d : in.tr ? 1.0f - *in.tr : 1.0f;  // Tr は向きが逆の道具があるので、d があれば d
        out.opacity = std::clamp(d, 0.0f, 1.0f);
        if (out.opacity <= 0.0f) {
            out.opacity = 1.0f;
            if (!in.has(Map::Opacity) && out.transmission <= 0.0f && notes_) {
                add_note(*notes_, "不透明度 0 の質感 (" + out.name + ") は、見えるように不透明で読みます");
            }
        }
        if (in.has(Map::Opacity)) {
            out.alpha_mode = AlphaMode::Mask;
            const MapLine& m = in.map(Map::Opacity);
            // 基本色と同じ画像なら、そのαで切り抜く (基本色の画像のαはいつも不透明度に掛かる)
            if (m.file != in.map(Map::Color).file || (m.channel >= 0 && m.channel != 3)) put(out, TextureKind::Opacity, m);
        }
        if (out.opacity < 0.999f) out.alpha_mode = AlphaMode::Blend;
    }

    const std::string& model_path_;
    std::string_view folder_;
    bool blender_;
    ModelFile* notes_;
    std::string lost_server_;  // つながらなかったサーバー (\\server)
};

}  // namespace

bool find_mtl(const std::string& model_path, const std::string& whole, const std::vector<std::string>& words,
              std::vector<std::string>& names) {
    const auto add = [&](std::string name) {
        if (name.empty() || !stat_file(join_path(model_path, name))) return false;
        if (std::find(names.begin(), names.end(), name) == names.end()) names.push_back(std::move(name));
        return true;
    };
    std::string_view line = whole;
    if (line.size() >= 2 && line.front() == '"' && line.back() == '"') line = line.substr(1, line.size() - 2);
    if (add(std::string(line))) return true;
    bool found = false;
    if (words.size() > 1) {
        for (const std::string& w : words) found = add(w) || found;
    }
    if (found || add(std::string(file_name(line)))) return true;
    std::string stem(file_name(model_path));
    stem.resize(std::min(stem.size(), stem.find_last_of('.')));
    return add(stem + ".mtl");
}

void read_mtl(const std::string& model_path, const std::string& mtl_name, std::vector<ModelMaterial>& materials,
              MaterialNames& by_name, ModelFile* notes) {
    const std::optional<std::string> data = read_file(join_path(model_path, mtl_name));
    if (!data) return;
    const std::string_view text = skip_bom(*data);
    Reader reader(model_path, folder_of(mtl_name), text.substr(0, 64).find("Blender") != std::string_view::npos, notes);

    std::string name;  // 今の質感 (空ならまだ無い)
    bool open = false;
    Mtl cur;
    std::vector<std::string> unused;
    const auto finish = [&] {
        if (!open) return;
        ModelMaterial m = reader.finish(cur, name);
        const auto [it, added] = by_name.try_emplace(name, static_cast<std::uint32_t>(materials.size()));
        if (added) {
            materials.push_back(std::move(m));
        } else {
            materials[it->second] = std::move(m);
        }
        cur = {};
    };
    each_line(text, [&](std::string_view line) {
        std::string_view s = line;
        const std::string key = lower(next_word(s));
        if (key.empty() || key.front() == '#') return;
        if (key == "newmtl") {
            finish();
            name = std::string(trim(s));
            open = true;
            return;
        }
        if (!open) return;
        const auto number = [&](std::optional<float>& v) {
            float f = 0.0f;
            if (parse_float(next_word(s), f)) v = f;
        };
        const auto color = [&](std::optional<Vec3>& c) {
            float v[3] = {};
            const int n = read_numbers(s, v, 3);
            if (n == 1) v[1] = v[2] = v[0];  // 1 つだけなら灰色
            if (n > 0) c = Vec3{v[0], v[1], v[2]};
        };
        if (key == "kd") {
            color(cur.kd);
        } else if (key == "ke") {
            color(cur.ke);
        } else if (key == "ns") {
            number(cur.ns);
        } else if (key == "pr") {
            number(cur.pr);
        } else if (key == "pm") {
            number(cur.pm);
        } else if (key == "d") {
            std::string_view rest = s;
            if (lower(next_word(rest)) == "-halo") s = rest;
            number(cur.d);
        } else if (key == "tr") {
            number(cur.tr);
        } else if (key == "tf") {
            color(cur.tf);
        } else if (key == "ni") {
            number(cur.ni);
        } else if (key == "illum") {
            number(cur.illum);
        } else if (const std::optional<Map> m = map_of(key)) {
            cur.map(*m) = parse_map(s);
        } else if (key != "map_ka" && (key.starts_with("map_") || key == "refl" || key == "decal")) {
            const std::string shown(next_word(line));
            if (std::find(unused.begin(), unused.end(), shown) == unused.end()) unused.push_back(shown);
        }
    });
    finish();
    if (unused.empty() || !notes) return;
    std::string list;
    for (const std::string& u : unused) list += (list.empty() ? "" : ", ") + u;
    add_note(*notes, "使わない種類の画像がありました (" + list + ")");
}

}  // namespace scene3d::detail
