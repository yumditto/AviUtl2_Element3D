#include "scene3d/asset_path.hpp"

#include <algorithm>
#include <atomic>
#include <utility>

#include "text3d/builtin_image.hpp"

namespace scene3d {

namespace {

bool is_sep(char c) { return c == '\\' || c == '/'; }

char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool same_part(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower_ascii(a[i]) != lower_ascii(b[i])) return false;
    }
    return true;
}

// 頭 ("C:" "\\server\share" "\" または空) と、区切りで分けた残り
struct Split {
    std::string root;
    std::vector<std::string> parts;
};

Split split_path(std::string_view p) {
    Split s;
    std::size_t i = 0;
    if (p.size() >= 2 && p[1] == ':') {
        s.root = std::string(p.substr(0, 2));
        i = 2;
        if (i < p.size() && is_sep(p[i])) {
            s.root += '\\';
            ++i;
        }
    } else if (p.size() >= 2 && is_sep(p[0]) && is_sep(p[1])) {
        // \\server\share
        std::size_t j = 2;
        int seps = 0;
        while (j < p.size()) {
            if (is_sep(p[j]) && ++seps == 2) break;
            ++j;
        }
        s.root = "\\\\";
        for (std::size_t k = 2; k < j; ++k) s.root += is_sep(p[k]) ? '\\' : p[k];
        s.root += '\\';
        i = j < p.size() ? j + 1 : j;
    } else if (!p.empty() && is_sep(p[0])) {
        s.root = "\\";
        i = 1;
    }
    std::string cur;
    const auto flush = [&] {
        if (cur.empty() || cur == ".") {
        } else if (cur == ".." && !s.parts.empty() && s.parts.back() != "..") {
            s.parts.pop_back();
        } else if (cur == ".." && !s.root.empty()) {
            // 頭より上へは行けない
        } else {
            s.parts.push_back(cur);
        }
        cur.clear();
    };
    for (; i < p.size(); ++i) {
        if (is_sep(p[i])) {
            flush();
        } else {
            cur += p[i];
        }
    }
    flush();
    return s;
}

std::string join_parts(const std::string& root, const std::vector<std::string>& parts, std::size_t from = 0) {
    std::string out = root;
    for (std::size_t i = from; i < parts.size(); ++i) {
        if (!out.empty() && out.back() != '\\') out += '\\';
        out += parts[i];
    }
    return out;
}

}  // namespace

bool is_absolute_path(std::string_view p) {
    if (p.size() >= 2 && p[1] == ':' && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z'))) return true;
    return !p.empty() && is_sep(p[0]);
}

std::string normalize_path(std::string_view path) {
    const Split s = split_path(path);
    return join_parts(s.root, s.parts);
}

std::string path_key(std::string_view path) {
    std::string key = normalize_path(path);
    for (char& c : key) c = lower_ascii(c);
    return key;
}

std::string parent_directory(std::string_view path) {
    const Split s = split_path(path);
    if (s.parts.empty()) return s.root;
    std::vector<std::string> parts = s.parts;
    parts.pop_back();
    return join_parts(s.root, parts);
}

std::string relative_path(std::string_view from_dir, std::string_view target) {
    if (!is_absolute_path(from_dir) || !is_absolute_path(target)) return {};
    const Split a = split_path(from_dir);
    const Split b = split_path(target);
    if (!same_part(a.root, b.root)) return {};
    std::size_t common = 0;
    while (common < a.parts.size() && common < b.parts.size() && same_part(a.parts[common], b.parts[common])) ++common;
    std::vector<std::string> out;
    for (std::size_t i = common; i < a.parts.size(); ++i) out.emplace_back("..");
    for (std::size_t i = common; i < b.parts.size(); ++i) out.push_back(b.parts[i]);
    if (out.empty()) return ".";
    return join_parts("", out);
}

AssetPath make_asset_path(std::string_view absolute, std::string_view project_file) {
    AssetPath a;
    if (absolute.empty()) return a;
    a.absolute = normalize_path(absolute);
    std::string rel;
    if (!project_file.empty() && is_absolute_path(absolute)) rel = relative_path(parent_directory(project_file), a.absolute);
    a.path = rel.empty() ? a.absolute : rel;
    return a;
}

AssetPath sibling_asset(const AssetPath& file, std::string_view name) {
    AssetPath a;
    if (name.empty()) return a;
    if (is_absolute_path(name)) {
        a.path = a.absolute = normalize_path(name);
        return a;
    }
    const auto beside = [&](const std::string& p) {
        const std::string dir = parent_directory(p);
        return normalize_path(dir.empty() ? std::string(name) : dir + "\\" + std::string(name));
    };
    if (!file.path.empty()) a.path = beside(file.path);
    if (!file.absolute.empty()) a.absolute = beside(file.absolute);
    if (a.path.empty()) a.path = a.absolute;
    return a;
}

namespace {

std::string& preset_root_value() {
    static std::string root;
    return root;
}

// "...\Plugin\scene3d\Material\木\files\a.png" → "Material\木\files\a.png" (プリセットの保存先の中でなければ空)
std::string_view inside_preset_root(std::string_view path) {
    constexpr std::string_view marker = "\\plugin\\scene3d\\";
    if (path.size() <= marker.size()) return {};
    for (std::size_t at = path.size() - marker.size(); at-- > 0;) {
        std::size_t n = 0;
        while (n < marker.size() && (is_sep(path[at + n]) ? '\\' : lower_ascii(path[at + n])) == marker[n]) ++n;
        if (n == marker.size()) return path.substr(at + marker.size());
    }
    return {};
}

}  // namespace

namespace {
std::atomic<AssetFinder> g_finder{nullptr};
}
void set_asset_finder(AssetFinder finder) { g_finder = finder; }

void set_preset_root(std::string root) { preset_root_value() = std::move(root); }
const std::string& preset_root() { return preset_root_value(); }

std::vector<std::string> asset_candidates(const AssetPath& asset, std::string_view project_file) {
    if (text3d::is_builtin_image_path(asset.path)) return {asset.path};  // 内蔵の画像 (ファイルではない)
    std::vector<std::string> out;
    const auto add = [&](std::string p) {
        if (p.empty()) return;
        for (const std::string& q : out) {
            if (same_part(q, p)) return;
        }
        out.push_back(std::move(p));
    };
    if (!asset.path.empty()) {
        if (is_absolute_path(asset.path)) {
            add(normalize_path(asset.path));
        } else if (!project_file.empty()) {
            add(normalize_path(parent_directory(project_file) + "\\" + asset.path));
        }
    }
    add(asset.absolute.empty() ? std::string() : normalize_path(asset.absolute));
    if (!preset_root().empty()) {
        std::string_view inside = inside_preset_root(asset.absolute);
        if (inside.empty()) inside = inside_preset_root(asset.path);
        if (!inside.empty()) add(normalize_path(preset_root() + "\\" + std::string(inside)));
    }
    if (const AssetFinder finder = g_finder; finder && !out.empty()) add(finder(out));
    return out;
}

namespace {
std::string image_suffix(const AssetPath& asset) {
    return asset.image >= 0 ? " (画像 " + std::to_string(asset.image + 1) + ")" : std::string();
}
}  // namespace

std::string asset_shown_path(const AssetPath& asset) {
    if (text3d::is_builtin_image_path(asset.path)) return asset_file_name(asset);
    return (asset.path.empty() ? asset.absolute : asset.path) + image_suffix(asset);
}

std::string asset_file_name(const AssetPath& asset) {
    if (const auto image = text3d::find_builtin_image(asset.path)) return std::string(text3d::builtin_image_label(*image));
    const std::string& p = asset.path.empty() ? asset.absolute : asset.path;
    const std::size_t pos = p.find_last_of("\\/");
    return (pos == std::string::npos ? p : p.substr(pos + 1)) + image_suffix(asset);
}

}  // namespace scene3d
