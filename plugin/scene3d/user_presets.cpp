#include "user_presets.hpp"

#include <algorithm>
#include <optional>
#include <utility>

#include "common.hpp"
#include "scene3d/model.hpp"

namespace scene3d::plugin {

namespace {

constexpr std::size_t kMaxPresetFiles = 1000;  // 間違えて大量のファイルを置いたとき用

std::wstring path_of(const std::string& file) {
    const std::wstring folder = UserPresets::folder();
    return folder.empty() ? std::wstring() : folder + L"\\" + from_utf8(file);
}

bool has_json_extension(const std::wstring& name) {
    constexpr std::wstring_view ext = L".json";
    if (name.size() <= ext.size()) return false;
    return CompareStringOrdinal(name.c_str() + (name.size() - ext.size()), -1, ext.data(), -1, TRUE) == CSTR_EQUAL;
}

bool file_exists(const std::string& path) { return stat_file(path).has_value(); }

}  // namespace

std::wstring UserPresets::folder() { return user_folder(L"material_presets"); }

const std::vector<UserPreset>& UserPresets::list() {
    if (!loaded_) reload();
    return presets_;
}

void UserPresets::reload() {
    loaded_ = true;
    presets_.clear();
    const std::wstring dir = folder();
    if (dir.empty()) return;
    for (const std::wstring& path : list_files(dir, 0, kMaxPresetFiles)) {
        const std::wstring name = file_name_of(path);
        if (!has_json_extension(name)) continue;
        std::string text;
        std::optional<Material> m;
        if (read_file_bytes(path, text)) m = read_user_preset(text, to_utf8(name.substr(0, name.size() - 5)));
        if (!m) {
            log_warn(L"[scene3d] 質感のプリセットを読めません: " + path);
            continue;
        }
        presets_.push_back({to_utf8(name), std::move(*m)});
    }
    std::sort(presets_.begin(), presets_.end(), [](const UserPreset& a, const UserPreset& b) {
        return a.material.name != b.material.name ? a.material.name < b.material.name : a.file < b.file;
    });
}

const UserPreset* UserPresets::find(const std::string& file) {
    for (const UserPreset& p : list()) {
        if (p.file == file) return &p;
    }
    return nullptr;
}

// skip: 名前の重なりを見ないファイル (名前を変えるときの自分)
std::string UserPresets::write(Material material, const std::string& project_file, const std::string& skip) {
    reload();  // ほかの AviUtl2 で足した分も重なりを避ける
    std::vector<std::string> taken;
    for (const UserPreset& p : presets_) {
        if (p.file != skip) taken.push_back(p.material.name);
    }
    if (folder().empty()) return {};
    material.name = unique_preset_name(material.name, taken, [&](const std::string& file) {
        const bool own = !skip.empty() && normalize_path_key(path_of(file)) == normalize_path_key(path_of(skip));
        return !own && file_exists(to_utf8(path_of(file)));
    });
    const std::string file = preset_file_name(material.name);
    if (!write_file_atomic(path_of(file), write_user_preset(std::move(material), project_file, file_exists))) return {};
    return file;
}

std::string UserPresets::save(Material material, const std::string& project_file) {
    const std::string file = write(std::move(material), project_file, {});
    reload();
    return file;
}

std::string UserPresets::rename(const std::string& file, const std::string& name) {
    const UserPreset* p = find(file);
    if (!p) return {};
    Material m = p->material;
    m.name = name;
    const std::string renamed = write(std::move(m), {}, file);
    if (renamed.empty()) return {};
    // 新しい名前で書けてから前のファイルを消す
    const std::wstring key = normalize_path_key(path_of(renamed));
    if (key != normalize_path_key(path_of(file))) DeleteFileW(path_of(file).c_str());
    reload();
    // 大文字小文字だけの違いなら同じファイルで、前の名前のまま残ることがある。実際の名前を返す
    for (const UserPreset& q : presets_) {
        if (normalize_path_key(path_of(q.file)) == key) return q.file;
    }
    return {};
}

bool UserPresets::remove(const std::string& file) {
    const bool ok = find(file) && recycle_file(path_of(file));
    reload();
    return ok;
}

}  // namespace scene3d::plugin
