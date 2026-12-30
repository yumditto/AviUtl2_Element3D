#include "preset_hub.hpp"

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "common.hpp"
#include "scene3d/asset_path.hpp"
#include "scene3d/editor_settings.hpp"

namespace scene3d::plugin {

namespace {

using Clock = std::chrono::steady_clock;

std::atomic<bool> g_ready{false};
std::atomic<bool> g_added{false};  // 足した参照先がある (無ければ、シーンのファイルの探し方は今までどおり)
std::atomic<void (*)()> g_notify{nullptr};

//---------------------------------------------------------------------
//	止まるかもしれない読み書き (io_thread.hpp)
//---------------------------------------------------------------------
void* io_enter() {
    // メディアの入っていないドライブで、Windows の「ディスクを挿入してください」の窓を出さない
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, nullptr);
    return OpenThread(THREAD_TERMINATE, FALSE, GetCurrentThreadId());  // CancelSynchronousIo に要る権限
}
void io_interrupt(void* thread) { CancelSynchronousIo(static_cast<HANDLE>(thread)); }
void io_leave(void* thread) { CloseHandle(static_cast<HANDLE>(thread)); }

std::string write_error(const std::string& folder) {
    const std::wstring path = from_utf8(folder);
    wchar_t volume[MAX_PATH] = {};
    DWORD flags = 0;
    if (GetVolumePathNameW(path.c_str(), volume, MAX_PATH) && GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) &&
        (flags & FILE_READ_ONLY_VOLUME)) {
        return "書き込みのできないドライブです";
    }
    // フォルダに足す権限で開いてみる (何も書かない)
    const HANDLE h = CreateFileW(path.c_str(), FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return {};
    }
    return GetLastError() == ERROR_WRITE_PROTECT ? "書き込みのできないドライブです" : "このフォルダに書き込む権限がありません";
}

//---------------------------------------------------------------------
//	シーンのファイルを参照先から探す
//---------------------------------------------------------------------
// ファイルがあるか。同じファイルを確かめるのは 1 秒に 1 回まで
bool file_there(const std::string& path) {
    struct Seen {
        bool there = false;
        Clock::time_point at;
    };
    static std::mutex mutex;
    static std::map<std::string, Seen> seen;
    const auto now = Clock::now();
    {
        const std::lock_guard lock(mutex);
        if (seen.size() > 2000) seen.clear();
        if (const auto it = seen.find(path); it != seen.end() && now - it->second.at < std::chrono::seconds(1)) return it->second.there;
    }
    const bool there = stat_file(path).has_value();  // 遅いことがあるので、鍵の外で
    const std::lock_guard lock(mutex);
    seen[path] = {there, now};
    return there;
}

struct Hits {
    std::uint64_t revision = 0;
    bool known = false;              // 元の場所のファイルそのもの (参照先の中にある)
    std::vector<std::string> files;  // 参照先の中の、同じと見なせるファイル
};
std::mutex g_hits_mutex;
std::map<std::string, Hits> g_hits;  // 探すファイル (1 つ目の候補) → 結果

// candidates のどこにも無いとき、参照先の中の同じと見なせるファイル (あれば空)
std::vector<std::string> search_places(const std::vector<std::string>& candidates) {
    PresetReader& reader = preset_reader();
    const std::uint64_t revision = reader.revision();
    Hits hits;
    bool cached = false;
    {
        const std::lock_guard lock(g_hits_mutex);
        if (const auto it = g_hits.find(candidates.front()); it != g_hits.end() && it->second.revision == revision) {
            hits = it->second;
            cached = true;
        }
    }
    if (!cached) {
        hits.revision = revision;
        for (const std::string& c : candidates) {
            if (hits.files.empty()) hits.files = reader.find_files(c);
        }
        for (const std::string& c : candidates) {
            const std::string key = path_key(c);
            hits.known = hits.known || std::any_of(hits.files.begin(), hits.files.end(), [&](const std::string& f) { return path_key(f) == key; });
        }
        const std::lock_guard lock(g_hits_mutex);
        if (g_hits.size() > 2000) g_hits.clear();
        g_hits[candidates.front()] = hits;
    }
    if (hits.known || hits.files.empty() || std::any_of(candidates.begin(), candidates.end(), file_there)) return {};
    return std::move(hits.files);
}

std::string find_in_places(const std::vector<std::string>& candidates) {
    if (!g_added) return {};
    std::vector<std::string> files = search_places(candidates);
    return files.size() == 1 ? std::move(files.front()) : std::string();
}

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

PresetReader& preset_reader() {
    static PresetReader reader;
    return reader;
}

void on_presets_changed(void (*notify)()) { g_notify = notify; }

UsualPlace usual_place(PresetKind kind) {
    if (preset_root().empty()) return {};
    UsualPlace p{preset_root() + "\\" + std::string(preset_kind_folder(kind)), {}};
    if (kind == PresetKind::Material) {
        if (const std::string old = to_utf8(user_file(L"material_presets")); !old.empty()) p.single_folders.push_back(old);  // 前の版 (M1-8)
    }
    return p;
}

std::wstring usual_preset_folder(PresetKind kind) {
    if (preset_root().empty()) return {};
    CreateDirectoryW(from_utf8(preset_root()).c_str(), nullptr);  // もうあるときの失敗は構わない
    const std::wstring folder = from_utf8(usual_place(kind).path);
    CreateDirectoryW(folder.c_str(), nullptr);
    return folder;
}

void set_preset_places(const PresetPlacesByKind& places) {
    std::vector<PresetSource> all;
    for (std::size_t k = 0; k < kPresetKinds; ++k) {
        const auto kind = static_cast<PresetKind>(k);
        for (PresetSource& s : preset_sources(kind, places[k], usual_place(kind))) all.push_back(std::move(s));
    }
    const bool added = std::any_of(all.begin(), all.end(), [](const PresetSource& s) { return !s.usual; });
    preset_reader().set_sources(std::move(all));
    g_added = added;
}

void init_presets(const std::wstring& app_data) {
    set_preset_root(preset_root_from(to_utf8(app_data), to_utf8(plugin_file())));
    if (g_ready.exchange(true)) return;
    set_io_hooks({io_enter, io_interrupt, io_leave, write_error});
    set_asset_finder(find_in_places);
    preset_reader().on_change([] {
        if (void (*const notify)() = g_notify) notify();
    });
    std::string text;
    read_file_bytes(user_file(L"settings.json"), text);  // 無い・読めなければ初めの値 (知らせるのはエディタを開いたとき)
    set_preset_places(read_editor_settings(text).values.presets);
}

bool presets_initialized() { return g_ready; }

void shutdown_presets() {
    g_notify = nullptr;
    preset_reader().stop();
}

bool missing_assets(const Scene& scene, const std::string& project_file) {
    if (!g_added) return false;
    const std::vector<AssetPath> assets = scene_assets(scene);
    return std::any_of(assets.begin(), assets.end(), [&](const AssetPath& a) {
        const std::vector<std::string> candidates = asset_candidates(a, project_file);
        return std::none_of(candidates.begin(), candidates.end(), file_there);
    });
}

void find_missing_assets(const Scene& scene, const std::string& project_file, std::chrono::milliseconds wait) {
    if (!g_added) return;
    PresetReader& reader = preset_reader();
    static std::atomic<long long> waited{0};  // 今回の読み込みで待った時間 (ms)。つながらない場所があっても、毎フレームは待たない
    if (reader.finished()) {
        waited = 0;
        return;
    }
    if (!missing_assets(scene, project_file)) return;
    reader.read_all();
    const long long rest = wait.count() - waited;
    if (rest <= 0) return;
    const auto from = Clock::now();
    reader.wait(from + std::chrono::milliseconds(rest));
    waited += std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - from).count();
}

std::wstring undecided_assets(const Scene& scene, const std::string& project_file) {
    if (!g_added) return {};
    for (const AssetPath& a : scene_assets(scene)) {
        const std::vector<std::string> candidates = asset_candidates(a, project_file);
        if (candidates.empty()) continue;
        const std::vector<std::string> same = search_places(candidates);
        if (same.size() < 2) continue;
        return L"「" + from_utf8(asset_file_name(a)) + L"」が参照先に 2 つ以上あるため、選べません。元の場所に戻すか、選び直してください: " +
               from_utf8(same[0]) + L" / " + from_utf8(same[1]);
    }
    return {};
}

ThumbCache& thumb_cache() {
    static ThumbCache cache(to_utf8(user_file(L"thumbnails")));
    return cache;
}

}  // namespace scene3d::plugin
