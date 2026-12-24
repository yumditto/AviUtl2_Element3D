#include "user_presets.hpp"

#include <algorithm>
#include <optional>
#include <utility>

#include "common.hpp"
#include "scene3d/model.hpp"

namespace scene3d::plugin {

namespace {

constexpr std::size_t kMaxPresetFiles = 1000;  // 間違えて大量のファイルを置いたとき用

// 前の版の置き場所 (M1-8)
std::wstring old_folder() { return user_folder(L"material_presets"); }

bool has_json_extension(const std::wstring& name) {
    constexpr std::wstring_view ext = L".json";
    if (name.size() <= ext.size()) return false;
    return CompareStringOrdinal(name.c_str() + (name.size() - ext.size()), -1, ext.data(), -1, TRUE) == CSTR_EQUAL;
}

bool file_exists(const std::string& path) { return stat_file(path).has_value(); }

// scene3d.aux2 の場所
std::wstring plugin_file() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&plugin_file), &module)) {
        return {};
    }
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = GetModuleFileNameW(module, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) return {};
        if (n < path.size()) {
            path.resize(n);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

}  // namespace

void init_preset_root(const std::wstring& app_data) { set_preset_root(preset_root_from(to_utf8(app_data), to_utf8(plugin_file()))); }

std::wstring preset_folder(PresetKind kind) {
    if (preset_root().empty()) return {};
    const std::wstring root = from_utf8(preset_root());
    CreateDirectoryW(root.c_str(), nullptr);  // もうあるときの失敗は構わない
    const std::wstring folder = root + L"\\" + from_utf8(preset_kind_folder(kind));
    CreateDirectoryW(folder.c_str(), nullptr);
    return folder;
}

std::string preset_directory(const UserPreset& preset) {
    return lstrcmpiW(file_name_of(from_utf8(preset.file)).c_str(), from_utf8(kPresetFileName).c_str()) == 0
               ? parent_directory(preset.file)
               : std::string();
}

const std::vector<UserPreset>& UserPresets::list() {
    if (!loaded_) reload();
    return presets_;
}

// 1 つ 1 ファイルのプリセット (M1-8 の形)
void UserPresets::read_single_files(const std::wstring& folder) {
    if (folder.empty()) return;
    for (const std::wstring& path : list_files(folder, 0, kMaxPresetFiles)) {
        const std::wstring name = file_name_of(path);
        if (!has_json_extension(name)) continue;
        std::string text;
        std::optional<Material> m;
        if (read_file_bytes(path, text)) m = read_user_preset(text, to_utf8(name.substr(0, name.size() - 5)));
        if (!m) {
            log_warn(L"[scene3d] 質感のプリセットを読めません: " + path);
            continue;
        }
        presets_.push_back({to_utf8(path), std::move(*m)});
    }
}

void UserPresets::reload() {
    loaded_ = true;
    presets_.clear();
    const std::wstring folder = preset_folder(PresetKind::Material);
    std::vector<std::string> unreadable;
    for (StoredPreset& p : list_stored_presets(to_utf8(folder), PresetKind::Material, unreadable)) {
        if (p.scene.materials.empty()) continue;
        Material m = std::move(p.scene.materials.front());
        m.id.clear();
        m.name = std::move(p.name);
        presets_.push_back({std::move(p.path), std::move(m)});
    }
    for (const std::string& u : unreadable) log_warn(L"[scene3d] プリセットを読めません: " + from_utf8(u));
    read_single_files(folder);  // 前の版のファイルをもらって入れたとき
    read_single_files(old_folder());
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

// ほかのプリセットと重ならない名前。skip: 重なりを見ないもの (名前を変えるときの自分)
std::string UserPresets::unique_name(const std::string& wanted, const std::string& skip) const {
    std::vector<std::string> taken;
    for (const UserPreset& p : presets_) {
        if (p.file != skip) taken.push_back(p.material.name);
    }
    const std::string folder = parent_directory(skip);
    return unique_preset_name(wanted, taken, [&](const std::string& file) {
        // 1 つ 1 ファイルのものは、ファイルの名前も重ならないように
        if (skip.empty()) return false;
        const std::string path = folder + "\\" + file;
        return file_exists(path) && normalize_path_key(from_utf8(path)) != normalize_path_key(from_utf8(skip));
    });
}

PresetSaveResult UserPresets::save(Material material, const std::string& project_file) {
    reload();  // ほかの AviUtl2 で足した分も重なりを避ける
    const std::string name = unique_name(material.name, {});
    material.id = "m1";
    material.name = name;
    Scene scene;
    scene.materials.push_back(std::move(material));
    PresetSaveResult r = save_stored_preset(to_utf8(preset_folder(PresetKind::Material)), PresetKind::Material, name,
                                            std::move(scene), project_file);
    reload();
    return r;
}

std::string UserPresets::rename(const std::string& file, const std::string& name) {
    reload();
    const UserPreset* p = find(file);
    if (!p) return {};
    if (!preset_directory(*p).empty()) {
        const bool ok = rename_stored_preset(file, PresetKind::Material, unique_name(name, file));
        reload();
        return ok ? file : std::string();
    }
    // 1 つ 1 ファイルのものは、ファイルの名前も合わせる
    Material m = p->material;
    m.name = unique_name(name, file);
    const std::wstring from = from_utf8(file);
    const std::wstring to = directory_of(from) + L"\\" + from_utf8(preset_file_name(m.name));
    if (!write_file_atomic(to, write_user_preset(std::move(m), {}, file_exists))) return {};
    // 新しい名前で書けてから前のファイルを消す
    const std::wstring key = normalize_path_key(to);
    if (key != normalize_path_key(from)) DeleteFileW(from.c_str());
    reload();
    // 大文字小文字だけの違いなら同じファイルで、前の名前のまま残ることがある。実際の名前を返す
    for (const UserPreset& q : presets_) {
        if (normalize_path_key(from_utf8(q.file)) == key) return q.file;
    }
    return {};
}

const std::vector<StoredPreset>& StoredPresets::list() {
    if (!loaded_) reload();
    return presets_;
}

const std::vector<std::string>& StoredPresets::files() {
    if (!loaded_) reload();
    return files_;
}

void StoredPresets::reload() {
    loaded_ = true;
    const std::string folder = to_utf8(preset_folder(kind_));
    std::vector<std::string> unreadable;
    presets_ = list_stored_presets(folder, kind_, unreadable);
    files_ = list_plain_files(folder, wanted_, depth_);
    for (const std::string& u : unreadable) log_warn(L"[scene3d] プリセットを読めません: " + from_utf8(u));
}

const StoredPreset* StoredPresets::find(const std::string& path) {
    for (const StoredPreset& p : list()) {
        if (p.path == path) return &p;
    }
    return nullptr;
}

std::string StoredPresets::unique_name(std::string_view wanted, const std::string& skip) const {
    std::vector<std::string> taken;
    for (const StoredPreset& p : presets_) {
        if (p.path != skip) taken.push_back(p.name);
    }
    return unique_preset_name(wanted, taken, [](const std::string&) { return false; });
}

PresetSaveResult StoredPresets::save(std::string_view name, Scene scene, const std::string& project_file) {
    reload();  // ほかの AviUtl2 で足した分も重なりを避ける
    PresetSaveResult r = save_stored_preset(to_utf8(preset_folder(kind_)), kind_, unique_name(name, {}), std::move(scene), project_file);
    reload();
    return r;
}

bool StoredPresets::rename(const std::string& path, const std::string& name) {
    reload();
    const bool ok = find(path) && rename_stored_preset(path, kind_, unique_name(name, path));
    reload();
    return ok;
}

bool StoredPresets::remove(const std::string& path) {
    const bool ok = find(path) && recycle_file(from_utf8(parent_directory(path)));
    reload();
    return ok;
}

bool UserPresets::remove(const std::string& file) {
    const UserPreset* p = find(file);
    if (!p) return false;
    const std::string directory = preset_directory(*p);
    const bool ok = recycle_file(from_utf8(directory.empty() ? file : directory));
    reload();
    return ok;
}

}  // namespace scene3d::plugin
