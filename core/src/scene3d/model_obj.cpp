// OBJ (+ MTL) を読む (S4-7)。v / vt / vn / f / usemtl / mtllib と、メッシュの区切りの o・g を使い、s は読み飛ばす。
// 多角形の面は扇形に三角形にする (凸の面を前提)。法線が無い面は、向きの差が 30 度以下の隣の面となめらかにつなぐ
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <optional>
#include <unordered_map>

#include "model_internal.hpp"
#include "text3d/parallel.hpp"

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

// 面の角 (v / vt / vn の番号) → 部品の頂点の番号。開番地法の表 (大きなファイルで std::unordered_map より速い)
class CornerTable {
public:
    // 無ければ next を入れて返す。inserted = 新しく入れたか
    std::uint32_t find_or_add(std::int32_t v, std::int32_t t, std::int32_t n, std::uint32_t next, bool& inserted) {
        if ((count_ + 1) * 2 > slots_.size()) grow();
        const std::size_t mask = slots_.size() - 1;
        std::size_t i = hash(v, t, n) & mask;
        for (;;) {
            Slot& s = slots_[i];
            if (s.value == kEmpty) {
                s = {v, t, n, next};
                ++count_;
                inserted = true;
                return next;
            }
            if (s.v == v && s.t == t && s.n == n) {
                inserted = false;
                return s.value;
            }
            i = (i + 1) & mask;
        }
    }

private:
    static constexpr std::uint32_t kEmpty = 0xffffffffu;
    struct Slot {
        std::int32_t v = 0, t = 0, n = 0;
        std::uint32_t value = kEmpty;
    };
    static std::size_t hash(std::int32_t v, std::int32_t t, std::int32_t n) {
        std::uint64_t h = static_cast<std::uint32_t>(v) * 0x9E3779B97F4A7C15ull;
        h ^= (static_cast<std::uint32_t>(t) + 0x632BE59BD9B4E019ull + (h << 6) + (h >> 2)) * 0xC2B2AE3D27D4EB4Full;
        h ^= (static_cast<std::uint32_t>(n) + 0x165667B19E3779F9ull + (h << 6) + (h >> 2)) * 0x9E3779B97F4A7C15ull;
        return static_cast<std::size_t>(h ^ (h >> 29));
    }
    void grow() {
        std::vector<Slot> old = std::move(slots_);
        slots_.assign(std::max<std::size_t>(old.size() * 2, 1024), Slot{});
        const std::size_t mask = slots_.size() - 1;
        for (const Slot& s : old) {
            if (s.value == kEmpty) continue;
            std::size_t i = hash(s.v, s.t, s.n) & mask;
            while (slots_[i].value != kEmpty) i = (i + 1) & mask;
            slots_[i] = s;
        }
    }
    std::vector<Slot> slots_;
    std::size_t count_ = 0;
};

struct PartBuild {
    ModelPart part;
    CornerTable corners;
    bool missing_normals = false;
    bool has_uv = false;  // vt を使う角がある
};

void add_note(ModelFile& file, std::string note) {
    if (std::find(file.notes.begin(), file.notes.end(), note) == file.notes.end()) file.notes.push_back(std::move(note));
}

// 面の角の番号。0 以上 = ファイル全体での番号 (0 始まり)、-1 = 無い。
// 負の番号 (後ろから数える) は、読んだ塊の中での番号に kRelative を足して覚え、塊をつなぐときに前の塊の数を足す
constexpr std::int64_t kRelative = std::int64_t{1} << 40;

// 1 つの塊 (ファイルを行の切れ目で分けたもの) を読んだ結果。塊は別々のスレッドで読み、あとで順につなぐ
struct ObjChunk {
    std::vector<Vec3> vs, ns;
    std::vector<text3d::Vec2> ts;
    std::vector<std::int64_t> corners;     // 角ごとに v, t, n の 3 つ
    std::vector<std::uint32_t> face_ends;  // 面ごとの corners の終わり (角の数 × 3 の累計)
    // 面の間に挟まる指定 (usemtl・mtllib・o・g)。face = その前にある面の数
    enum class EventKind : std::uint8_t { UseMtl, MtlLib, Object, Group };
    struct Event {
        std::size_t face;
        EventKind kind;
        std::string whole;                    // 行の残り全体
        std::vector<std::string> words;       // mtllib の語ごと
    };
    std::vector<Event> events;
    bool lines = false;  // 線・点があった
};

// 行ごとに呼ぶ (改行は \n・\r\n・\r)。速さのため \n を memchr で探す
template <class F>
void each_line_fast(std::string_view text, F&& f) {
    const char* p = text.data();
    const char* const end = p + text.size();
    while (p < end) {
        const void* nl = std::memchr(p, '\n', static_cast<std::size_t>(end - p));
        const char* line_end = nl ? static_cast<const char*>(nl) : end;
        // \r だけの改行 (古い Mac) も行の切れ目にする
        const char* q = p;
        while (q < line_end) {
            const void* cr = std::memchr(q, '\r', static_cast<std::size_t>(line_end - q));
            const char* seg_end = cr ? static_cast<const char*>(cr) : line_end;
            if (seg_end > q || !cr) f(std::string_view(q, static_cast<std::size_t>(seg_end - q)));
            q = cr ? seg_end + 1 : line_end;
        }
        p = line_end + 1;
    }
}

void parse_chunk(std::string_view text, ObjChunk& c) {
    each_line_fast(text, [&](std::string_view line) {
        std::string_view s = line;
        const std::string_view key = next_word(s);
        if (key.empty() || key.front() == '#') return;
        if (key == "v") {
            Vec3 p{};
            if (parse_float(next_word(s), p.x) && parse_float(next_word(s), p.y) && parse_float(next_word(s), p.z)) {
                c.vs.push_back({p.x, -p.y, -p.z});  // y 上・手前 +z → シーンの向き
            } else {
                c.vs.push_back({});
            }
        } else if (key == "vt") {
            text3d::Vec2 t{};
            parse_float(next_word(s), t.x);
            parse_float(next_word(s), t.y);
            c.ts.push_back({t.x, 1.0f - t.y});  // 左下が原点 → 左上が原点 (glTF と同じ)
        } else if (key == "vn") {
            Vec3 n{};
            parse_float(next_word(s), n.x);
            parse_float(next_word(s), n.y);
            parse_float(next_word(s), n.z);
            c.ns.push_back({n.x, -n.y, -n.z});
        } else if (key == "f") {
            const std::size_t first = c.corners.size();
            std::size_t count = 0;
            for (std::string_view w = next_word(s); !w.empty() && count < 64; w = next_word(s)) {
                long idx[3] = {0, 0, 0};
                for (int k = 0; k < 3 && !w.empty(); ++k) {
                    const std::size_t slash = w.find('/');
                    parse_int(w.substr(0, slash), idx[k]);
                    if (slash == std::string_view::npos) break;
                    w.remove_prefix(slash + 1);
                }
                // 1 始まり、負は後ろから (この塊の中での数から。つなぐときに前の塊の数を足す)
                const std::size_t counts[3] = {c.vs.size(), c.ts.size(), c.ns.size()};
                for (int k = 0; k < 3; ++k) {
                    const long i = idx[k];
                    c.corners.push_back(i > 0 ? i - 1 : i < 0 ? kRelative + static_cast<std::int64_t>(counts[k]) + i : -1);
                }
                ++count;
            }
            if (count < 3) {
                c.corners.resize(first);
                return;
            }
            c.face_ends.push_back(static_cast<std::uint32_t>(c.corners.size()));
        } else if (key == "usemtl" || key == "mtllib" || key == "o" || key == "g") {
            ObjChunk::Event e;
            e.face = c.face_ends.size();
            e.kind = key == "usemtl"   ? ObjChunk::EventKind::UseMtl
                     : key == "mtllib" ? ObjChunk::EventKind::MtlLib
                     : key == "o"      ? ObjChunk::EventKind::Object
                                       : ObjChunk::EventKind::Group;
            e.whole = rest_name(s);
            if (e.kind == ObjChunk::EventKind::MtlLib) {
                for (std::string_view w = next_word(s); !w.empty(); w = next_word(s)) e.words.emplace_back(w);
            }
            c.events.push_back(std::move(e));
        } else if (key == "l" || key == "p") {
            c.lines = true;
        }
    });
}

// 塊に分ける (行の切れ目で。小さなファイルは 1 つ)
std::vector<std::string_view> split_chunks(std::string_view text) {
    constexpr std::size_t kMinChunk = std::size_t{4} << 20;  // 4MB
    const std::size_t want = std::clamp<std::size_t>(text.size() / kMinChunk, 1, 64);
    std::vector<std::string_view> out;
    std::size_t pos = 0;
    for (std::size_t i = 1; i <= want && pos < text.size(); ++i) {
        std::size_t end = i == want ? text.size() : std::max(pos, text.size() * i / want);
        if (end < text.size()) {
            const std::size_t nl = text.find('\n', end);
            end = nl == std::string_view::npos ? text.size() : nl + 1;
        }
        out.push_back(text.substr(pos, end - pos));
        pos = end;
    }
    return out;
}

}  // namespace

ModelFile parse_obj(std::string_view text, const std::string& path) {
    ModelFile file;
    file.format = ModelFormat::Obj;
    // 1) 塊ごとに別々のスレッドで読む (数を読むのが一番重い)
    const std::vector<std::string_view> pieces = split_chunks(text);
    std::vector<ObjChunk> chunks(pieces.size());
    text3d::parallel_for(pieces.size(), [&](std::size_t i) { parse_chunk(pieces[i], chunks[i]); });

    // 2) 頂点・法線・UV をつなぐ (塊ごとの始まりの番号を覚える)
    std::vector<Vec3> vs, ns;
    std::vector<text3d::Vec2> ts;
    std::vector<std::array<std::int64_t, 3>> base(chunks.size());
    {
        std::size_t nv = 0, nt = 0, nn = 0;
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            base[i] = {static_cast<std::int64_t>(nv), static_cast<std::int64_t>(nt), static_cast<std::int64_t>(nn)};
            nv += chunks[i].vs.size();
            nt += chunks[i].ts.size();
            nn += chunks[i].ns.size();
        }
        vs.reserve(nv);
        ts.reserve(nt);
        ns.reserve(nn);
        for (ObjChunk& c : chunks) {
            vs.insert(vs.end(), c.vs.begin(), c.vs.end());
            ts.insert(ts.end(), c.ts.begin(), c.ts.end());
            ns.insert(ns.end(), c.ns.begin(), c.ns.end());
            c.vs = {};
            c.ts = {};
            c.ns = {};
        }
    }

    // 3) 面を順に部品へ (質感ごと)。usemtl・mtllib は書いてある順に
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
    // メッシュの区切り (M1-7): o が 2 つ以上あれば o、でなければ g (o を 1 つだけ書いて中を g で分けるファイルがある)。
    // 同じ名前に戻ったら同じメッシュ。面の無い区切りはメッシュにしない (最初の面で番号を付ける)
    std::size_t object_count = 0, group_count = 0;
    for (const ObjChunk& c : chunks) {
        for (const ObjChunk::Event& e : c.events) {
            object_count += e.kind == ObjChunk::EventKind::Object ? 1 : 0;
            group_count += e.kind == ObjChunk::EventKind::Group ? 1 : 0;
        }
    }
    const ObjChunk::EventKind mesh_event =
        object_count >= 2 || group_count == 0 ? ObjChunk::EventKind::Object : ObjChunk::EventKind::Group;
    detail::MeshNames mesh_names;
    std::unordered_map<std::string, std::uint32_t> mesh_by_name;
    std::string mesh_name;
    std::int64_t mesh = -1;  // 今のメッシュ (-1 = 次の面で決める)
    const auto current_mesh = [&]() -> std::uint32_t {
        if (mesh < 0) {
            const auto [it, added] = mesh_by_name.try_emplace(mesh_name, 0u);
            if (added) it->second = mesh_names.add(file, mesh_name);
            mesh = it->second;
        }
        return static_cast<std::uint32_t>(mesh);
    };
    const auto apply_event = [&](const ObjChunk::Event& e) {
        if (e.kind == ObjChunk::EventKind::Object || e.kind == ObjChunk::EventKind::Group) {
            if (e.kind == mesh_event) {
                mesh_name = e.whole;
                mesh = -1;
            }
            return;
        }
        if (e.kind == ObjChunk::EventKind::UseMtl) {
            current = material_of(e.whole);
            return;
        }
        // 名前に空白があることがあるので、行の残り全体をまず試し、無ければ語ごとに試す
        std::optional<std::string> data = detail::read_file(detail::join_path(path, e.whole));
        for (std::size_t w = 0; w < e.words.size() && !data; ++w) data = detail::read_file(detail::join_path(path, e.words[w]));
        if (data) {
            parse_mtl(*data, file, by_name);
        } else {
            add_note(file, "質感のファイル (" + e.whole + ") が見つかりません。灰色で読みます");
        }
    };
    const std::size_t counts[3] = {vs.size(), ts.size(), ns.size()};
    // 頂点 (v) ごとに最初に使った角を覚える。ほとんどのファイルは v ごとに vt・vn が 1 通りなので、表を引かずに済む
    // (違う組み合わせ・違う質感のときだけ部品ごとの表 CornerTable を使う)
    struct FirstUse {
        std::uint32_t part = 0xffffffffu;
        std::int32_t t = 0, n = 0;
        std::uint32_t index = 0;
    };
    std::vector<FirstUse> first_use(vs.size());
    bool bad_index = false;
    bool lines = false;
    for (std::size_t ci = 0; ci < chunks.size(); ++ci) {
        const ObjChunk& c = chunks[ci];
        lines = lines || c.lines;
        std::size_t next_event = 0;
        std::uint32_t begin = 0;
        for (std::size_t f = 0; f <= c.face_ends.size(); ++f) {
            while (next_event < c.events.size() && c.events[next_event].face == f) apply_event(c.events[next_event++]);
            if (f == c.face_ends.size()) break;
            const std::uint32_t end = c.face_ends[f];
            const std::size_t corner_count = (end - begin) / 3;
            if (current < 0) current = material_of("既定");
            const auto mi = static_cast<std::size_t>(current);
            if (parts.size() <= mi) parts.resize(mi + 1);
            PartBuild& pb = parts[mi];
            pb.part.material = static_cast<std::uint32_t>(mi);
            std::uint32_t corner[64];
            bool ok = true;
            for (std::size_t k = 0; k < corner_count && ok; ++k) {
                std::int64_t idx[3];
                for (int a = 0; a < 3; ++a) {
                    std::int64_t i = c.corners[begin + k * 3 + static_cast<std::size_t>(a)];
                    if (i >= kRelative / 2) i = i - kRelative + base[ci][static_cast<std::size_t>(a)];
                    idx[a] = (i >= 0 && static_cast<std::size_t>(i) < counts[a]) ? i : -1;
                }
                if (idx[0] < 0) {
                    ok = false;
                    break;
                }
                if (idx[2] < 0) pb.missing_normals = true;
                if (idx[1] >= 0) pb.has_uv = true;
                bool inserted = false;
                const auto next = static_cast<std::uint32_t>(pb.part.positions.size());
                const auto t32 = static_cast<std::int32_t>(idx[1]);
                const auto n32 = static_cast<std::int32_t>(idx[2]);
                FirstUse& fu = first_use[static_cast<std::size_t>(idx[0])];
                std::uint32_t index = 0;
                if (fu.part == 0xffffffffu) {
                    fu = {static_cast<std::uint32_t>(mi), t32, n32, next};
                    index = next;
                    inserted = true;
                } else if (fu.part == mi && fu.t == t32 && fu.n == n32) {
                    index = fu.index;
                } else {
                    index = pb.corners.find_or_add(static_cast<std::int32_t>(idx[0]), t32, n32, next, inserted);
                }
                if (inserted) {
                    pb.part.positions.push_back(vs[static_cast<std::size_t>(idx[0])]);
                    pb.part.normals.push_back(idx[2] >= 0 ? ns[static_cast<std::size_t>(idx[2])] : Vec3{});
                    pb.part.uvs.push_back(idx[1] >= 0 ? ts[static_cast<std::size_t>(idx[1])] : text3d::Vec2{});
                }
                corner[k] = index;
            }
            begin = end;
            if (!ok) {
                bad_index = true;
                continue;
            }
            detail::begin_mesh_run(pb.part, current_mesh());
            // 扇形に分ける。OBJ は手前から見て反時計回りが表なので、シーンの規約 (時計回り) へ 2 つ目と 3 つ目を入れ替える
            for (std::size_t k = 1; k + 1 < corner_count; ++k) {
                pb.part.indices.push_back(corner[0]);
                pb.part.indices.push_back(corner[k + 1]);
                pb.part.indices.push_back(corner[k]);
            }
        }
    }
    chunks.clear();
    if (lines) add_note(file, "線・点は読みません");
    if (bad_index) add_note(file, "範囲外の頂点を指す面がありました (その面は読みません)");
    for (PartBuild& pb : parts) {
        if (pb.part.indices.empty()) continue;
        if (!pb.has_uv) pb.part.uvs.clear();  // vt が 1 つも無い部品は「UV なし」(三面投影から始める。M1-4)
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
