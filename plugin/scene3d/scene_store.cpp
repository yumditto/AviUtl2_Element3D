#include "scene_store.hpp"

#include "common.hpp"
#include "scene3d/scene_io.hpp"

namespace scene3d::plugin {

SceneStore& SceneStore::instance() {
    static SceneStore store;
    return store;
}

SceneDocument SceneStore::get(const std::wstring& path) {
    const std::wstring key = normalize_path_key(path);
    {
        const std::lock_guard lock(mutex_);
        const auto it = entries_.find(key);
        if (it != entries_.end() && it->second.doc.from_editor) return it->second.doc;
    }
    unsigned long long wt = 0, sz = 0;
    const bool exists = file_stamp(path, wt, sz);
    {
        const std::lock_guard lock(mutex_);
        const auto it = entries_.find(key);
        if (it != entries_.end() && it->second.stamped == exists && it->second.write_time == wt &&
            it->second.size == sz) {
            return it->second.doc;
        }
    }
    // 読む (ロックの外で。同時に 2 回読むことがあっても結果は同じ)
    Entry e;
    e.stamped = exists;
    e.write_time = wt;
    e.size = sz;
    if (!exists) {
        e.doc.error = L"シーンファイルが見つかりません";
    } else {
        std::string bytes;
        if (!read_file_bytes(path, bytes)) {
            e.doc.error = L"シーンファイルを読めません";
        } else {
            auto scene = std::make_shared<Scene>();
            const LoadResult r = parse_scene(bytes, *scene);
            if (!r.ok) {
                e.doc.error = L"シーンファイルの形式が違います: " + from_utf8(r.error);
            } else {
                e.doc.scene = std::move(scene);
                e.doc.warnings = r.warnings;
            }
        }
    }
    const std::lock_guard lock(mutex_);
    Entry& slot = entries_[key];
    if (slot.doc.from_editor) return slot.doc;  // 読んでいる間にエディタが開いた
    e.doc.revision = ++next_revision_;
    slot = std::move(e);
    return slot.doc;
}

void SceneStore::publish(const std::wstring& path, std::shared_ptr<const Scene> scene) {
    const std::lock_guard lock(mutex_);
    Entry& e = entries_[normalize_path_key(path)];
    e.doc.scene = std::move(scene);
    e.doc.revision = ++next_revision_;
    e.doc.error.clear();
    e.doc.warnings.clear();
    e.doc.from_editor = true;
}

void SceneStore::release(const std::wstring& path) {
    const std::lock_guard lock(mutex_);
    entries_.erase(normalize_path_key(path));
}

}  // namespace scene3d::plugin
