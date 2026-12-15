// OBJ (+ MTL) を読む (S4-7)。v / vt / vn / f / usemtl / mtllib だけを使い、o・g・s は読み飛ばす。
// 多角形の面は扇形に三角形にする (凸の面を前提)。法線が無い面は、向きの差が 30 度以下の隣の面となめらかにつなぐ
#include <algorithm>
#include <charconv>
#include <cmath>
#include <unordered_map>

#include "model_internal.hpp"

namespace scene3d {

namespace {

constexpr float kObjSmoothDeg = 30.0f;

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// 空白で区切った次の語 (s を進める)
std::string_view next_word(std::string_view& s) {
    s = trim(s);
    std::size_t end = 0;
    while (end < s.size() && s[end] != ' ' && s[end] != '\t') ++end;
    const std::string_view w = s.substr(0, end);
    s.remove_prefix(end);
    return w;
}

bool parse_float(std::string_view w, float& out) {
    if (w.empty()) return false;
    if (w.front() == '+') w.remove_prefix(1);
    const auto r = std::from_chars(w.data(), w.data() + w.size(), out);
    return r.ec == std::errc{} && std::isfinite(out);
}

bool parse_int(std::string_view w, long& out) {
    if (w.empty()) return false;
    if (w.front() == '+') w.remove_prefix(1);
    const auto r = std::from_chars(w.data(), w.data() + w.size(), out);
    return r.ec == std::errc{};
}

// 行ごとに呼ぶ (改行は \n・\r\n・\r)
template <class F>
void each_line(std::string_view text, F&& f) {
    while (!text.empty()) {
        std::size_t end = text.find_first_of("\r\n");
        const std::string_view line = text.substr(0, end);
        f(line);
        if (end == std::string_view::npos) break;
        if (text[end] == '\r' && end + 1 < text.size() && text[end + 1] == '\n') ++end;
        text.remove_prefix(end + 1);
    }
}

// 行の残り (名前。空白を含むことがある)
std::string rest_name(std::string_view s) { return std::string(trim(s)); }

void parse_mtl(std::string_view text, ModelFile& file, std::unordered_map<std::string, std::uint32_t>& by_name) {
    ModelMaterial* cur = nullptr;
    bool has_pr = false, has_ns = false;
    float ns = 0.0f;
    const auto finish = [&] {
        if (cur && !has_pr && has_ns) cur->roughness = std::clamp(1.0f - std::sqrt(std::clamp(ns / 1000.0f, 0.0f, 1.0f)), 0.0f, 1.0f);
    };
    each_line(text, [&](std::string_view line) {
        std::string_view s = line;
        const std::string_view key = next_word(s);
        if (key == "newmtl") {
            finish();
            const std::string name = rest_name(s);
            const auto it = by_name.find(name);
            if (it != by_name.end()) {
                cur = &file.materials[it->second];
            } else {
                by_name[name] = static_cast<std::uint32_t>(file.materials.size());
                file.materials.push_back({});
                cur = &file.materials.back();
                cur->name = name;
            }
            has_pr = has_ns = false;
            return;
        }
        if (!cur) return;
        const auto read3 = [&](Vec3& v) {
            float x = 0, y = 0, z = 0;
            const bool ok = parse_float(next_word(s), x);
            if (!ok) return;
            std::string_view save = s;
            if (!parse_float(next_word(s), y)) {
                s = save;
                y = z = x;  // 1 つだけなら灰色
            } else {
                parse_float(next_word(s), z);
            }
            v = {x, y, z};
        };
        float f = 0.0f;
        if (key == "Kd") {
            read3(cur->base_color);
        } else if (key == "Ke") {
            read3(cur->emission);
        } else if (key == "Ns") {
            has_ns = parse_float(next_word(s), ns);
        } else if (key == "Pr") {
            if (parse_float(next_word(s), f)) {
                cur->roughness = std::clamp(f, 0.0f, 1.0f);
                has_pr = true;
            }
        } else if (key == "Pm") {
            if (parse_float(next_word(s), f)) cur->metallic = std::clamp(f, 0.0f, 1.0f);
        } else if (key == "d") {
            if (parse_float(next_word(s), f)) cur->opacity = std::clamp(f, 0.0f, 1.0f);
        } else if (key == "Tr") {
            if (parse_float(next_word(s), f)) cur->opacity = std::clamp(1.0f - f, 0.0f, 1.0f);
        } else if (key == "map_Kd") {
            // 最後の語がファイル名 (前に -o などの指定が付くことがある)
            std::string_view last;
            for (std::string_view w = next_word(s); !w.empty(); w = next_word(s)) last = w;
            cur->base_color_texture = std::string(last);
        }
    });
    finish();
}

struct CornerKey {
    long v, t, n;
    bool operator==(const CornerKey& o) const { return v == o.v && t == o.t && n == o.n; }
};
struct CornerHash {
    std::size_t operator()(const CornerKey& k) const {
        return static_cast<std::size_t>(k.v) * 73856093u ^ static_cast<std::size_t>(k.t) * 19349663u ^
               static_cast<std::size_t>(k.n) * 83492791u;
    }
};

struct PartBuild {
    ModelPart part;
    std::unordered_map<CornerKey, std::uint32_t, CornerHash> corners;
    bool missing_normals = false;
};

void add_note(ModelFile& file, std::string note) {
    if (std::find(file.notes.begin(), file.notes.end(), note) == file.notes.end()) file.notes.push_back(std::move(note));
}

}  // namespace

ModelFile parse_obj(std::string_view text, const std::string& path) {
    ModelFile file;
    file.format = ModelFormat::Obj;
    std::vector<Vec3> vs, ns;
    std::vector<text3d::Vec2> ts;
    std::unordered_map<std::string, std::uint32_t> by_name;
    std::vector<PartBuild> parts;  // [質感の番号]
    std::int64_t current = -1;     // 今の質感 (-1 = まだ usemtl が無い)
    const auto material_of = [&](const std::string& name) -> std::uint32_t {
        const auto it = by_name.find(name);
        if (it != by_name.end()) return it->second;
        const auto i = static_cast<std::uint32_t>(file.materials.size());
        by_name[name] = i;
        ModelMaterial m;
        m.name = name;
        file.materials.push_back(std::move(m));
        return i;
    };
    std::vector<long> face_v, face_t, face_n;
    bool bad_index = false;
    each_line(text, [&](std::string_view line) {
        std::string_view s = line;
        const std::string_view key = next_word(s);
        if (key.empty() || key.front() == '#') return;
        if (key == "v") {
            Vec3 p{};
            if (parse_float(next_word(s), p.x) && parse_float(next_word(s), p.y) && parse_float(next_word(s), p.z)) {
                vs.push_back({p.x, -p.y, -p.z});  // y 上・手前 +z → シーンの向き
            } else {
                vs.push_back({});
            }
        } else if (key == "vt") {
            text3d::Vec2 t{};
            parse_float(next_word(s), t.x);
            parse_float(next_word(s), t.y);
            ts.push_back({t.x, 1.0f - t.y});  // 左下が原点 → 左上が原点 (glTF と同じ)
        } else if (key == "vn") {
            Vec3 n{};
            parse_float(next_word(s), n.x);
            parse_float(next_word(s), n.y);
            parse_float(next_word(s), n.z);
            ns.push_back({n.x, -n.y, -n.z});
        } else if (key == "f") {
            face_v.clear();
            face_t.clear();
            face_n.clear();
            for (std::string_view w = next_word(s); !w.empty(); w = next_word(s)) {
                long idx[3] = {0, 0, 0};
                for (int k = 0; k < 3 && !w.empty(); ++k) {
                    const std::size_t slash = w.find('/');
                    parse_int(w.substr(0, slash), idx[k]);
                    if (slash == std::string_view::npos) break;
                    w.remove_prefix(slash + 1);
                }
                // 1 始まり、負は後ろから
                const auto fix = [](long i, std::size_t count) -> long {
                    if (i > 0) return i - 1;
                    if (i < 0) return static_cast<long>(count) + i;
                    return -1;
                };
                face_v.push_back(fix(idx[0], vs.size()));
                face_t.push_back(fix(idx[1], ts.size()));
                face_n.push_back(fix(idx[2], ns.size()));
            }
            if (face_v.size() < 3) return;
            if (current < 0) current = material_of("既定");
            const auto mi = static_cast<std::size_t>(current);
            if (parts.size() <= mi) parts.resize(mi + 1);
            PartBuild& pb = parts[mi];
            pb.part.material = static_cast<std::uint32_t>(mi);
            std::uint32_t corner[64];
            const std::size_t count = std::min<std::size_t>(face_v.size(), 64);
            for (std::size_t c = 0; c < count; ++c) {
                const long v = face_v[c];
                if (v < 0 || static_cast<std::size_t>(v) >= vs.size()) {
                    bad_index = true;
                    return;
                }
                long t = face_t[c];
                long n = face_n[c];
                if (t >= static_cast<long>(ts.size())) t = -1;
                if (n >= static_cast<long>(ns.size())) n = -1;
                if (n < 0) pb.missing_normals = true;
                const CornerKey ck{v, t, n};
                const auto it = pb.corners.find(ck);
                if (it != pb.corners.end()) {
                    corner[c] = it->second;
                    continue;
                }
                const auto index = static_cast<std::uint32_t>(pb.part.positions.size());
                pb.corners.emplace(ck, index);
                pb.part.positions.push_back(vs[static_cast<std::size_t>(v)]);
                pb.part.normals.push_back(n >= 0 ? ns[static_cast<std::size_t>(n)] : Vec3{});
                pb.part.uvs.push_back(t >= 0 ? ts[static_cast<std::size_t>(t)] : text3d::Vec2{});
                corner[c] = index;
            }
            // 扇形に分ける。OBJ は手前から見て反時計回りが表なので、シーンの規約 (時計回り) へ 2 つ目と 3 つ目を入れ替える
            for (std::size_t c = 1; c + 1 < count; ++c) {
                pb.part.indices.push_back(corner[0]);
                pb.part.indices.push_back(corner[c + 1]);
                pb.part.indices.push_back(corner[c]);
            }
        } else if (key == "usemtl") {
            current = material_of(rest_name(s));
        } else if (key == "mtllib") {
            // 名前に空白があることがあるので、行の残り全体をまず試し、無ければ語ごとに試す
            const std::string whole = rest_name(s);
            std::optional<std::string> data = detail::read_file(detail::join_path(path, whole));
            if (!data) {
                for (std::string_view w = next_word(s); !w.empty() && !data; w = next_word(s)) {
                    data = detail::read_file(detail::join_path(path, w));
                }
            }
            if (data) {
                parse_mtl(*data, file, by_name);
            } else {
                add_note(file, "質感のファイル (" + whole + ") が見つかりません。灰色で読みます");
            }
        } else if (key == "l" || key == "p") {
            add_note(file, "線・点は読みません");
        }
    });
    if (bad_index) add_note(file, "範囲外の頂点を指す面がありました (その面は読みません)");
    for (PartBuild& pb : parts) {
        if (pb.part.indices.empty()) continue;
        if (pb.missing_normals) detail::make_normals(pb.part, kObjSmoothDeg);
        file.parts.push_back(std::move(pb.part));
    }
    bool textures = false;
    for (const ModelMaterial& m : file.materials) textures = textures || !m.base_color_texture.empty();
    if (textures) add_note(file, "テクスチャ (画像) はまだ描きません。質感の色で描きます");
    if (file.materials.empty()) file.materials.push_back({});
    detail::finish_model(file);
    if (file.parts.empty()) file.error = "面がありません";
    return file;
}

}  // namespace scene3d
