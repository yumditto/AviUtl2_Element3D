#include "scene_store.hpp"

namespace scene3d::plugin {

SceneStore& SceneStore::instance() {
    static SceneStore store;
    return store;
}

LiveScene SceneStore::get(const void* object) {
    const std::lock_guard lock(mutex_);
    const auto it = entries_.find(object);
    return it != entries_.end() ? it->second : LiveScene{};
}

void SceneStore::publish(const void* object, std::shared_ptr<const Scene> scene) {
    const std::lock_guard lock(mutex_);
    LiveScene& e = entries_[object];
    e.scene = std::move(scene);
    e.revision = ++next_revision_;
}

void SceneStore::release(const void* object) {
    const std::lock_guard lock(mutex_);
    entries_.erase(object);
}

}  // namespace scene3d::plugin
