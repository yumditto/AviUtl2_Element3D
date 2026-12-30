#include "preset_shelf.hpp"

#include <objbase.h>

#include <algorithm>
#include <exception>
#include <utility>
#include <vector>

#include "common.hpp"
#include "preset_hub.hpp"
#include "scene3d/asset_path.hpp"
#include "scene3d/model.hpp"
#include "scene3d/user_preset.hpp"

namespace scene3d::plugin {

namespace {

using Clock = std::chrono::steady_clock;

constexpr auto kReadAgain = std::chrono::seconds(2);  // 続けて出し直しても、この間は読み直さない
constexpr auto kStopWait = std::chrono::seconds(10);  // 閉じるときに、途中の保存を待つ時間

bool file_exists(const std::string& path) { return stat_file(path).has_value(); }

bool folder_exists(const std::string& path) {
    const DWORD a = GetFileAttributesW(from_utf8(path).c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

// 1 つ 1 ファイルのプリセットの名前を変える: ファイルの名前も合わせる。新しい鍵 (できなければ空)
std::string rename_single(const PresetItem& item, const std::string& name) {
    Material m = item.material();
    m.name = name;
    const std::wstring from = from_utf8(item.file);
    const std::wstring to = directory_of(from) + L"\\" + from_utf8(preset_file_name(name));
    if (!write_file_atomic(to, write_user_preset(std::move(m), {}, file_exists))) return {};
    // 新しい名前で書けてから前のファイルを消す
    if (normalize_path_key(to) == normalize_path_key(from)) return item.key();  // 大文字小文字だけの違い
    DeleteFileW(from.c_str());
    return normalize_path(to_utf8(to));
}

}  // namespace

std::string preset_directory(const PresetItem& item) {
    return item.type == PresetItem::Type::Stored ? parent_directory(item.key()) : std::string();
}

//---------------------------------------------------------------------
//	裏の仕事
//---------------------------------------------------------------------
void BackgroundTasks::run(Work work) {
    {
        const std::lock_guard lock(mutex_);
        work_.push_back(std::move(work));
    }
    if (!thread_.started()) thread_.start([this] { loop(); });
    wake_.notify_one();
}

void BackgroundTasks::loop() {
    // エクスプローラーを開くのに要る
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    for (;;) {
        Work work;
        {
            std::unique_lock lock(mutex_);
            busy_ = false;
            if (work_.empty()) idle_.notify_all();
            wake_.wait(lock, [this] { return stop_ || !work_.empty(); });
            if (work_.empty() || stop_) break;
            work = std::move(work_.front());
            work_.pop_front();
            busy_ = true;
        }
        After after;
        try {
            after = work();
        } catch (const std::exception&) {
            log_warn(L"[scene3d] ファイルの操作で例外が発生しました");
        }
        {
            const std::lock_guard lock(mutex_);
            if (after) done_.push_back(std::move(after));
        }
        if (wake_ui_) wake_ui_();
    }
    if (SUCCEEDED(co)) CoUninitialize();
}

void BackgroundTasks::finish() {
    std::deque<After> done;
    {
        const std::lock_guard lock(mutex_);
        done.swap(done_);
    }
    for (const After& after : done) after();
}

void BackgroundTasks::stop() {
    if (!thread_.started()) return;
    {
        std::unique_lock lock(mutex_);
        idle_.wait_for(lock, kStopWait, [this] { return !busy_ && work_.empty(); });
        stop_ = true;
        work_.clear();
        done_.clear();
    }
    wake_.notify_all();
    thread_.join();
    stop_ = busy_ = false;
}

//---------------------------------------------------------------------
//	一覧
//---------------------------------------------------------------------
void PresetShelf::set_places(const PresetPlaces& places) {
    if (places_ == places) return;
    places_ = places;
    stale_ = true;
    if (opened_) preset_reader().read(kind_);  // 足した場所を読む (同じ場所の結果はそのまま)
}

void PresetShelf::open() {
    if (std::exchange(opened_, true)) return;
    read_at_ = Clock::now();
    preset_reader().read(kind_);
}

bool PresetShelf::show(int frame) {
    const bool again = shown_ < frame - 1;
    shown_ = frame;
    if (!opened_) {
        open();
        return true;
    }
    if (!again || Clock::now() - read_at_ < kReadAgain) return false;
    read_at_ = Clock::now();
    preset_reader().read(kind_, true);
    return true;
}

void PresetShelf::sync() {
    const std::uint64_t now = preset_reader().revision();
    if (!stale_ && now == revision_) return;
    stale_ = false;
    revision_ = now;
    groups_ = group_presets(kind_, places_, usual_place(kind_), preset_reader());
    ++version_;
    index_.clear();
    index_.reserve(groups_.shown);
    for (std::size_t i = 0; i < groups_.list.size(); ++i) {
        const PresetGroup& group = groups_.list[i];
        for (const PresetItemPtr& p : group.items) index_.emplace(p->id, Found{i, p});
        if (!group.contents || group.contents->state != PlaceContents::State::Ready) continue;
        for (const std::string& why : group.contents->unreadable) {
            if (told_.insert(why).second) log_warn(L"[scene3d] プリセットを読めません: " + from_utf8(why));
        }
    }
    if (!only.empty() && std::none_of(groups_.list.begin(), groups_.list.end(), [&](const PresetGroup& x) { return x.source.path == only; })) {
        only.clear();  // 絞り込んでいた参照先を外した・オフにした
    }
}

const PresetGroups& PresetShelf::filtered() {
    if (query.empty() && only.empty()) return groups_;
    if (filtered_version_ != version_ || filtered_query_ != query || filtered_only_ != only) {
        filtered_version_ = version_;
        filtered_query_ = query;
        filtered_only_ = only;
        filtered_ = filter_presets(groups_, SearchQuery(query), only);
    }
    return filtered_;
}

PresetItemPtr PresetShelf::find(std::string_view key) const {
    if (key.empty()) return nullptr;
    const std::string id = path_key(key);
    const auto it = index_.find(id);
    return it == index_.end() ? nullptr : it->second.item;
}

std::string PresetShelf::locked(const PresetItem& item) const {
    const auto it = index_.find(item.id);
    if (it == index_.end()) return "一覧にもうありません";
    const PresetGroup& group = groups_.list[it->second.group];
    if (!group.save) return "読むだけの参照先です。名前の変更と削除は、保存先のプリセットだけでできます (保存先は「エディタの設定」の「プリセット」)";
    if (group.contents && !group.contents->write_error.empty()) return group.contents->write_error;
    return {};
}

std::string PresetShelf::save_place_name() const {
    const PresetPlace* place = places_.save_place();
    return place ? place_name(place->path) : kUsualPlaceName;
}

bool PresetShelf::save_place_on() const {
    const PresetPlace* place = places_.save_place();
    return place ? place->on : places_.usual_on;
}

//---------------------------------------------------------------------
//	保存・名前の変更・削除
//---------------------------------------------------------------------
std::string PresetShelf::group_path(const PresetItem& item) const {
    const auto it = index_.find(item.id);
    return it == index_.end() ? std::string() : groups_.list[it->second.group].source.path;
}

// folder の参照先のプリセットの名前 (skip 以外)。まだ読み終わっていなければ nullopt
std::optional<std::vector<std::string>> PresetShelf::taken_names(const std::string& folder, const PresetItem* skip) const {
    const std::shared_ptr<const PlaceContents> contents = preset_reader().contents(kind_, folder);
    if (!contents || contents->state != PlaceContents::State::Ready) return std::nullopt;
    std::vector<std::string> names;
    for (const PresetItemPtr& p : contents->items) {
        const bool preset = p->type == PresetItem::Type::Stored || p->type == PresetItem::Type::Single;
        if (preset && !(skip && p->id == skip->id)) names.push_back(p->name());
    }
    return names;
}

void PresetShelf::save(BackgroundTasks& tasks, std::string name, Scene scene, std::string project_file, Saved done) {
    const PresetPlace* place = places_.save_place();
    const std::string folder = place ? place->path : to_utf8(usual_preset_folder(kind_));
    tasks.run([this, kind = kind_, added = place != nullptr, folder, name = std::move(name), taken = taken_names(folder, nullptr), scene = std::move(scene),
               project = std::move(project_file), done = std::move(done)]() mutable -> BackgroundTasks::After {
        PresetSaveResult r;
        PresetItemPtr item;
        if (added && !folder_exists(folder)) {
            r.error = "保存先のフォルダが見つかりません (" + folder + ")";
        } else {
            if (!taken) {  // まだ読んでいない・オフの保存先
                std::vector<std::string> unreadable;
                taken.emplace();
                for (const StoredPreset& p : list_stored_presets(folder, kind, unreadable)) taken->push_back(p.name);
            }
            name = unique_preset_name(name, *taken, [](const std::string&) { return false; });
            if (kind == PresetKind::Material && !scene.materials.empty()) scene.materials.front().name = name;
            r = save_stored_preset(folder, kind, name, std::move(scene), project);
            if (r.ok()) item = read_preset_item(kind, r.path);
        }
        return [this, kind, folder, r = std::move(r), item = std::move(item), done = std::move(done)] {
            if (item) preset_reader().replace(kind, folder, {}, item);
            sync();
            done(r, item);
        };
    });
}

void PresetShelf::rename(BackgroundTasks& tasks, const PresetItemPtr& item, const std::string& name, std::function<void(const std::string&)> done) {
    const std::string place = group_path(*item);
    tasks.run([this, kind = kind_, item, place, name, taken = taken_names(place, item.get()), done = std::move(done)]() -> BackgroundTasks::After {
        const bool single = item->type == PresetItem::Type::Single;
        const std::string unique = unique_preset_name(name, taken.value_or(std::vector<std::string>{}), [&](const std::string& file) {
            if (!single) return false;
            const std::string path = parent_directory(item->file) + "\\" + file;  // 1 つ 1 ファイルのものは、ファイルの名前も重ならないように
            return path_key(path) != path_key(item->file) && file_exists(path);
        });
        std::string key;
        PresetItemPtr renamed;
        if (single) {
            key = rename_single(*item, unique);
            if (!key.empty()) renamed = read_preset_item(kind, key);
        } else if (item->type == PresetItem::Type::Stored && rename_stored_preset(item->key(), kind, unique)) {
            key = item->key();
            renamed = renamed_item(*item, unique);
        }
        return [this, kind, place, old = item->key(), key, renamed, done] {
            if (renamed) preset_reader().replace(kind, place, old, renamed);
            sync();
            done(renamed ? key : std::string());
        };
    });
}

void PresetShelf::remove(BackgroundTasks& tasks, const PresetItemPtr& item, std::function<void(bool)> done) {
    const std::string directory = preset_directory(*item), place = group_path(*item);
    const std::string target = directory.empty() ? item->file : directory;
    // つながらない場所で待つのは裏で済ませて、ごみ箱へ移すのは画面のスレッドで (Windows が確認の窓を出すことがある)
    tasks.run([this, kind = kind_, key = item->key(), target, place, done = std::move(done)]() -> BackgroundTasks::After {
        const bool there = GetFileAttributesW(from_utf8(target).c_str()) != INVALID_FILE_ATTRIBUTES;
        return [this, there, target, kind, place, key, done] {
            const bool ok = there && recycle_file(from_utf8(target));
            if (ok) preset_reader().replace(kind, place, key, nullptr);
            sync();
            done(ok);
        };
    });
}

}  // namespace scene3d::plugin
