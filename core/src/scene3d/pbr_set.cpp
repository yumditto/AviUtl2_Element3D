#include "scene3d/pbr_set.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <utility>

#include "scene3d/asset_path.hpp"
#include "scene3d/material_edit.hpp"

namespace scene3d {

namespace {

bool is_upper(char c) { return c >= 'A' && c <= 'Z'; }
bool is_lower(char c) { return c >= 'a' && c <= 'z'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (is_upper(c)) c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string_view file_name(std::string_view path) {
    const std::size_t cut = path.find_last_of("/\\");
    return cut == std::string_view::npos ? path : path.substr(cut + 1);
}
std::string_view extension(std::string_view path) {
    const std::string_view name = file_name(path);
    const std::size_t dot = name.find_last_of('.');
    return dot == std::string_view::npos ? std::string_view() : name.substr(dot + 1);
}

// 使いやすい順 (同じ種類・同じ解像度で形式だけ違うとき)。EXR は読めない圧縮があるので最後
constexpr std::array<std::string_view, 10> kExtensions = {"png", "tif", "tiff", "jpg", "jpeg", "tga", "bmp", "gif", "hdr", "exr"};
int format_rank(std::string_view path) {
    const std::string ext = lower(extension(path));
    return static_cast<int>(std::find(kExtensions.begin(), kExtensions.end(), ext) - kExtensions.begin());
}

struct Word {
    std::string_view text;
    PbrMap map;
};
// 語 (区切りを除いた小文字)。何語かにまたがるもの (base_color) もつなげて比べる
constexpr Word kWords[] = {
    {"color", PbrMap::BaseColor}, {"colour", PbrMap::BaseColor}, {"col", PbrMap::BaseColor},
    {"basecolor", PbrMap::BaseColor}, {"basecolour", PbrMap::BaseColor}, {"albedo", PbrMap::BaseColor},
    {"diffuse", PbrMap::BaseColor}, {"diff", PbrMap::BaseColor},
    {"metal", PbrMap::Metallic}, {"metallic", PbrMap::Metallic}, {"metalness", PbrMap::Metallic},
    {"rough", PbrMap::Roughness}, {"roughness", PbrMap::Roughness},
    {"gloss", PbrMap::Gloss}, {"glossiness", PbrMap::Gloss}, {"smoothness", PbrMap::Gloss},
    {"arm", PbrMap::Packed}, {"orm", PbrMap::Packed}, {"occlusionroughnessmetallic", PbrMap::Packed},
    {"metallicroughness", PbrMap::MetalRough}, {"metalroughness", PbrMap::MetalRough}, {"metalrough", PbrMap::MetalRough},
    {"normal", PbrMap::NormalGl}, {"nor", PbrMap::NormalGl}, {"nrm", PbrMap::NormalGl}, {"norm", PbrMap::NormalGl},
    {"normalgl", PbrMap::NormalGl}, {"norgl", PbrMap::NormalGl}, {"nrmgl", PbrMap::NormalGl}, {"normalopengl", PbrMap::NormalGl},
    {"normaldx", PbrMap::NormalDx}, {"nordx", PbrMap::NormalDx}, {"nrmdx", PbrMap::NormalDx}, {"normaldirectx", PbrMap::NormalDx},
    {"ao", PbrMap::Occlusion}, {"ambientocclusion", PbrMap::Occlusion}, {"occlusion", PbrMap::Occlusion},
    {"emission", PbrMap::Emission}, {"emissive", PbrMap::Emission}, {"emit", PbrMap::Emission},
    {"opacity", PbrMap::Opacity}, {"alpha", PbrMap::Opacity}, {"mask", PbrMap::Opacity}, {"opacitymask", PbrMap::Opacity},
    {"height", PbrMap::Height}, {"disp", PbrMap::Height}, {"displacement", PbrMap::Height}, {"bump", PbrMap::Height},
    {"specular", PbrMap::Other}, {"spec", PbrMap::Other}, {"specularlevel", PbrMap::Other}, {"specior", PbrMap::Other},
    {"cavity", PbrMap::Other}, {"curvature", PbrMap::Other}, {"thickness", PbrMap::Other}, {"translucency", PbrMap::Other},
    {"translucent", PbrMap::Other}, {"transmission", PbrMap::Other}, {"fuzz", PbrMap::Other}, {"preview", PbrMap::Other},
};
std::optional<PbrMap> find_word(std::string_view s) {
    for (const Word& w : kWords) {
        if (w.text == s) return w.map;
    }
    // normalmap・roughnessmap
    if (s.size() > 3 && s.substr(s.size() - 3) == "map") return find_word(s.substr(0, s.size() - 3));
    return std::nullopt;
}

// 解像度の語 (2k・2048・2048x2048) なら横の画素数、ちがえば 0
int resolution_of(std::string_view s) {
    std::size_t n = 0;
    int v = 0;
    while (n < s.size() && is_digit(s[n]) && n < 5) v = v * 10 + (s[n++] - '0');
    if (n == 0) return 0;
    const std::string_view rest = s.substr(n);
    if (rest == "k") return v >= 1 && v <= 32 ? v * 1024 : 0;
    const bool size = v == 256 || v == 512 || v == 1024 || v == 2048 || v == 4096 || v == 8192 || v == 16384;
    if (!size) return 0;
    if (rest.empty()) return v;
    if (rest.front() == 'x' && rest.size() > 1 && std::all_of(rest.begin() + 1, rest.end(), is_digit)) return v;
    return 0;
}

// 解像度か形式の語 (セットの名前に入れない)
bool is_size_or_format(std::string_view s) {
    return resolution_of(s) > 0 || std::find(kExtensions.begin(), kExtensions.end(), s) != kExtensions.end();
}
// 種類の語の後ろにあってもよい語 (解像度・形式・色空間など)
bool is_neutral(std::string_view s) {
    constexpr std::string_view kNeutral[] = {"8bit", "16bit", "32bit", "srgb", "linear", "raw", "map", "tex", "texture",
                                             "gl", "dx", "opengl", "directx", "seamless"};
    return is_size_or_format(s) || std::find(std::begin(kNeutral), std::end(kNeutral), s) != std::end(kNeutral);
}

struct Token {
    std::string text;       // 小文字
    std::size_t begin = 0;  // 元の名前の中の場所
    std::size_t end = 0;
};
std::vector<Token> tokenize(std::string_view stem) {
    std::vector<Token> out;
    std::size_t start = 0;
    const auto flush = [&](std::size_t end) {
        if (end > start) out.push_back({lower(stem.substr(start, end - start)), start, end});
    };
    for (std::size_t i = 0; i < stem.size(); ++i) {
        const char c = stem[i];
        if (c == '_' || c == '-' || c == ' ' || c == '.' || c == '(' || c == ')' || c == '[' || c == ']') {
            flush(i);
            start = i + 1;
        } else if (i > start && is_upper(c) && is_lower(stem[i - 1])) {
            flush(i);
            start = i;
        }
    }
    flush(stem.size());
    return out;
}

// 頭の語から count 個を元の書き方のままつなぐ (解像度と形式の語は除く)
std::string set_name(std::string_view stem, const std::vector<Token>& tokens, std::size_t count) {
    std::string out;
    std::size_t last_end = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const Token& t = tokens[i];
        if (i > 0 && is_size_or_format(t.text)) continue;
        if (!out.empty() && t.begin > last_end) out += stem[last_end];  // 区切りは 1 文字だけ残す
        out += stem.substr(t.begin, t.end - t.begin);
        last_end = t.end;
    }
    return out;
}

std::string* map_path(PbrSet& s, PbrMap map) {
    switch (map) {
        case PbrMap::BaseColor: return &s.base_color;
        case PbrMap::Metallic: return &s.metallic;
        case PbrMap::Roughness: return &s.roughness;
        case PbrMap::Gloss: return &s.gloss;
        case PbrMap::Packed: return &s.packed;
        case PbrMap::MetalRough: return &s.metal_rough;
        case PbrMap::NormalGl:
        case PbrMap::NormalDx: return &s.normal;
        case PbrMap::Occlusion: return &s.occlusion;
        case PbrMap::Emission: return &s.emission;
        case PbrMap::Opacity: return &s.opacity;
        case PbrMap::Height: return &s.height;
        case PbrMap::Other: break;
    }
    return nullptr;
}

// 名前に種類しか無いとき (textures/basecolor.png など) の質感の名前: フォルダの名前
std::string folder_label(std::string_view directory) {
    std::string_view dir = directory;
    for (int i = 0; i < 2 && !dir.empty(); ++i) {
        const std::string name(file_name(dir));
        const std::string low = lower(name);
        if (low != "textures" && low != "texture" && low != "maps" && low != "tex") return name;
        dir = dir.substr(0, dir.size() - name.size());
        while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) dir.remove_suffix(1);
    }
    return {};
}

}  // namespace

bool is_image_file_name(std::string_view file) { return format_rank(file) < static_cast<int>(kExtensions.size()); }

bool parse_pbr_name(std::string_view file, PbrName& out) {
    out = PbrName{};
    std::string_view stem = file_name(file);
    if (const std::size_t dot = stem.find_last_of('.'); dot != std::string_view::npos && dot > 0) stem = stem.substr(0, dot);
    const std::vector<Token> tokens = tokenize(stem);
    for (const Token& t : tokens) out.resolution = std::max(out.resolution, resolution_of(t.text));

    // first〜last の語をつなげたものが種類の語なら、その種類。後ろの語ほど、長いつながりほど優先する
    struct Match {
        std::size_t first = 0, last = 0;
        PbrMap map = PbrMap::Other;
    };
    std::optional<Match> found;
    std::size_t end = tokens.size();
    const auto match_ending_at = [&](std::size_t last) -> std::optional<Match> {
        for (std::size_t n = std::min<std::size_t>(3, last + 1); n >= 1; --n) {
            std::string joined;
            bool touching = true;  // 区切りなしで続いている (大文字の変わり目だけ)
            for (std::size_t i = last + 1 - n; i <= last; ++i) {
                joined += tokens[i].text;
                touching = touching && (i == last + 1 - n || tokens[i].begin == tokens[i - 1].end);
            }
            // rusty_metal_rough は「rusty_metal」の粗さ (metalRough のまとめ画像ではない)
            if (joined.starts_with("metalrough") && !touching) continue;
            if (const auto map = find_word(joined)) return Match{last + 1 - n, last, *map};
        }
        return std::nullopt;
    };
    while (end > 0) {
        found = match_ending_at(end - 1);
        if (found || !is_neutral(tokens[end - 1].text)) break;
        --end;
    }
    // Poliigon の「…_COL_2K_METALNESS」「…_COL_2K_SPECULAR」: 解像度の後ろの語は質感の作り方で、種類はその前
    if (found && found->first == found->last && found->first >= 2 && resolution_of(tokens[found->first - 1].text) > 0 &&
        (tokens[found->first].text == "metalness" || tokens[found->first].text == "specular")) {
        for (std::size_t i = found->first - 1; i > 0; --i) {
            const std::string& t = tokens[i - 1].text;
            if (const auto before = match_ending_at(i - 1)) {
                found = before;
                break;
            }
            if (!is_neutral(t) && !t.starts_with("var")) break;
        }
    }
    out.set = set_name(stem, tokens, found ? found->first : tokens.size());
    if (!found) return false;
    out.map = found->map;
    return true;
}

std::vector<PbrSet> find_pbr_sets(std::span<const std::string> paths) {
    struct Best {
        int resolution = 0, format = 0;
        bool gl = true;
        bool set = false;
    };
    struct Group {
        PbrSet set;
        std::map<std::string*, Best> best;
    };
    std::vector<std::string> sorted;
    for (const std::string& p : paths) {
        if (is_image_file_name(p)) sorted.push_back(p);
    }
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());

    std::map<std::pair<std::string, std::string>, std::size_t> index;  // (フォルダ, 小文字の名前) → groups
    std::vector<std::optional<PbrName>> names(sorted.size());
    std::vector<std::string> whole;  // 種類の語より前の全部の名前 (見本の画像を除くため)
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        PbrName n;
        if (parse_pbr_name(sorted[i], n)) {
            whole.push_back(lower(n.set));
            names[i] = std::move(n);
        }
    }
    std::sort(whole.begin(), whole.end());
    std::vector<std::unique_ptr<Group>> groups;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (!names[i]) continue;
        const PbrName& n = *names[i];
        const std::string& path = sorted[i];
        // 見本の画像: worn_metal_diff.jpg … と一緒にある worn_metal.png は、名前全体がほかのセットの名前と同じ
        {
            std::string_view stem = file_name(path);
            stem = stem.substr(0, stem.find_last_of('.'));
            const std::vector<Token> tokens = tokenize(stem);
            const std::string all = lower(set_name(stem, tokens, tokens.size()));
            if (std::binary_search(whole.begin(), whole.end(), all)) continue;
        }
        const std::string directory(path.substr(0, path.size() - file_name(path).size()));
        const auto [it, inserted] = index.try_emplace({directory, lower(n.set)}, groups.size());
        if (inserted) {
            groups.push_back(std::make_unique<Group>());
            std::string_view dir = directory;
            while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) dir.remove_suffix(1);
            groups.back()->set.name = n.set.empty() ? folder_label(dir) : n.set;
        }
        Group& g = *groups[it->second];
        std::string* const slot = map_path(g.set, n.map);
        if (!slot) continue;
        Best& best = g.best[slot];
        const Best now{n.resolution, format_rank(path), n.map != PbrMap::NormalDx, true};
        const bool better = !best.set || (now.gl != best.gl ? now.gl
                                          : now.resolution != best.resolution ? now.resolution > best.resolution
                                                                              : now.format < best.format);
        if (!better) continue;
        best = now;
        *slot = path;
        if (slot == &g.set.normal) g.set.normal_directx = !now.gl;
    }
    std::vector<PbrSet> out;
    for (const auto& g : groups) {
        if (!g->set.base_color.empty() || g->best.size() >= 2) out.push_back(std::move(g->set));
    }
    return out;
}

std::vector<PbrSet> find_pbr_set_of(std::string_view picked, std::span<const std::string> siblings) {
    PbrName want;
    if (!parse_pbr_name(picked, want)) return {};
    const std::string key = lower(want.set);
    std::vector<std::string> same;
    for (const std::string& p : siblings) {
        PbrName n;
        if (is_image_file_name(p) && parse_pbr_name(p, n) && lower(n.set) == key) same.push_back(p);
    }
    return find_pbr_sets(same);
}

std::string add_pbr_set(Scene& scene, const PbrSet& set, std::string_view project_file) {
    const std::string id = add_material(scene, set.name);
    Material& m = scene.materials.back();
    m.metallic = 0.0f;
    m.roughness = 0.5f;
    const auto put = [&](TextureKind kind, const std::string& path, int channel = 0, bool invert = false) {
        set_texture_file(m, kind, make_asset_path(path, project_file));
        m.texture(kind).channel = channel;
        m.texture(kind).invert = invert;
    };
    if (!set.base_color.empty()) put(TextureKind::BaseColor, set.base_color);
    // 粗さ・金属感: 別々の画像 → まとめ画像。片方だけ別にあれば、もう片方はまとめ画像の 1 つのチャンネルから読む
    const std::string& both = !set.packed.empty() ? set.packed : set.metal_rough;
    const bool rough = !set.roughness.empty() || !set.gloss.empty(), metal = !set.metallic.empty();
    if (!both.empty() && !rough && !metal) {
        put(TextureKind::MetallicRoughness, both);
    } else {
        if (!set.roughness.empty()) {
            put(TextureKind::Roughness, set.roughness);
        } else if (!set.gloss.empty()) {
            put(TextureKind::Roughness, set.gloss, 0, true);
        } else if (!both.empty()) {
            put(TextureKind::Roughness, both, 1);
        }
        if (metal) {
            put(TextureKind::Metallic, set.metallic);
        } else if (!both.empty()) {
            put(TextureKind::Metallic, both, 2);
        }
    }
    if (!set.normal.empty()) put(TextureKind::Normal, set.normal, 0, set.normal_directx);
    if (!set.height.empty()) put(TextureKind::Height, set.height);  // 深さは既定の「高さの強さ」
    if (!set.occlusion.empty()) {
        put(TextureKind::Occlusion, set.occlusion);
    } else if (!set.packed.empty()) {
        put(TextureKind::Occlusion, set.packed);
    }
    if (!set.emission.empty()) put(TextureKind::Emission, set.emission);
    if (!set.opacity.empty()) {
        put(TextureKind::Opacity, set.opacity);
        m.alpha_mode = AlphaMode::Mask;  // 葉・金網など。半透明より影と前後が正しく出る
    }
    return id;
}

}  // namespace scene3d
