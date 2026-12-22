#include "scene3d/user_preset.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "scene3d/scene_io.hpp"
#include "text3d/builtin_image.hpp"

namespace scene3d {

namespace {

constexpr std::string_view kDefaultName = "質感";
constexpr std::size_t kMaxNameBytes = 120;  // 日本語で 40 文字。%APPDATA% と合わせて MAX_PATH に収まる長さ

char upper_ascii(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; }

std::string upper_ascii(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) { return upper_ascii(c); });
    return out;
}

// 前後の空白を除き、limit バイトまでに切る (UTF-8 の文字の途中では切らない)
std::string trimmed(std::string_view s, std::size_t limit) {
    const auto space = [](char c) { return static_cast<unsigned char>(c) <= 0x20; };
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    if (s.size() > limit) {
        std::size_t n = limit;
        while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
        s = s.substr(0, n);
    }
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return std::string(s);
}

// Windows がファイルの名前として使わせない語 (拡張子が付いてもだめ)
bool is_device_name(std::string_view stem) {
    const std::string head = upper_ascii(stem.substr(0, stem.find('.')));
    constexpr std::array<std::string_view, 4> plain{"CON", "PRN", "AUX", "NUL"};
    if (std::find(plain.begin(), plain.end(), head) != plain.end()) return true;
    return head.size() == 4 && (head.starts_with("COM") || head.starts_with("LPT")) && head[3] >= '1' && head[3] <= '9';
}

}  // namespace

std::string write_user_preset(Material material, std::string_view project_file,
                              const std::function<bool(const std::string&)>& exists) {
    for (TextureSlot& t : material.textures) {
        if (t.file.empty() || text3d::is_builtin_image_path(t.file.path)) continue;
        std::string found;
        for (const std::string& c : asset_candidates(t.file, project_file)) {
            if (!is_absolute_path(c)) continue;
            if (exists(c)) {
                found = c;
                break;
            }
            if (found.empty()) found = c;
        }
        // 絶対パスが分からないもの (保存していないプロジェクトの相対パス) はそのまま持つ
        if (found.empty()) continue;
        const int image = t.file.image;
        t.file = make_asset_path(found, {});
        t.file.image = image;
    }
    material.id = "m1";
    Scene file;
    file.materials.push_back(std::move(material));
    return write_scene_compact(file);
}

std::optional<Material> read_user_preset(std::string_view text, std::string_view fallback_name) {
    Scene file;
    if (!parse_scene(text, file).ok || file.materials.empty()) return std::nullopt;
    Material m = std::move(file.materials.front());
    m.id.clear();
    if (m.name.empty()) m.name = fallback_name.empty() ? kDefaultName : fallback_name;
    return m;
}

Material place_user_preset(Material material, std::string_view project_file) {
    for (TextureSlot& t : material.textures) {
        if (!is_absolute_path(t.file.path)) continue;
        const int image = t.file.image;
        t.file = make_asset_path(t.file.path, project_file);
        t.file.image = image;
    }
    return material;
}

std::string preset_file_name(std::string_view name) {
    std::string stem = trimmed(name, kMaxNameBytes + 8);  // 8: 重なりを避ける番号の分
    for (char& c : stem) {
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) c = '_';
    }
    while (!stem.empty() && (stem.back() == '.' || stem.back() == ' ')) stem.pop_back();
    if (stem.empty()) stem = kDefaultName;
    if (is_device_name(stem)) stem.insert(stem.begin(), '_');
    return stem + ".json";
}

std::string unique_preset_name(std::string_view wanted, std::span<const std::string> taken,
                               const std::function<bool(const std::string&)>& file_exists) {
    std::string base = trimmed(wanted, kMaxNameBytes);
    if (base.empty()) base = kDefaultName;
    std::string name = base;
    for (int n = 2; std::find(taken.begin(), taken.end(), name) != taken.end() || file_exists(preset_file_name(name)); ++n) {
        name = base + " " + std::to_string(n);
    }
    return name;
}

}  // namespace scene3d
