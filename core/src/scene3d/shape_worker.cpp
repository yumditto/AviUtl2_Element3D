#include "scene3d/shape_worker.hpp"

#include <algorithm>
#include <string_view>
#include <unordered_set>
#include <utility>

#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/scatter_surface.hpp"

namespace scene3d {

ShapeWorker::ShapeWorker(GlyphSourceFactory& factory, SharedShapeCache* shared, std::function<void()> on_ready,
                         HeightImageSource* heights)
    : factory_(factory), on_ready_(std::move(on_ready)), builder_(shared), shared_(shared) {
    builder_.heights = heights;
    thread_ = std::thread([this] { run(); });
}

ShapeWorker::~ShapeWorker() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void ShapeWorker::request(const Scene& scene, bool interacting, const std::string& project_file) {
    Request r;
    r.interacting = interacting;
    r.project_file = project_file;
    const SceneIds ids(scene);
    // 散布が表面を使うもの (M2-50) は、隠していても組み合わせる
    const std::vector<std::string_view> surfaces = scatter_surface_ids(scene);
    const auto wanted = [&](const Object& o) {
        return is_visible(scene, o, &ids) || std::any_of(surfaces.begin(), surfaces.end(), [&](std::string_view s) { return s == o.id || is_ancestor(scene, s, o.id); });
    };
    for (const Object& o : scene.objects) {
        if (has_shape(o)) r.objects.push_back(o);
        const bool group = is_boolean_group(o);
        if (!(group || (has_shape(o) && !o.deforms.empty())) || !wanted(o)) continue;
        if (group) r.groups.push_back(o);
        if (stack_root(scene, o, &ids).object == &o) r.stacks.push_back(o.id);
    }
    if (has_relief(scene)) r.materials = scene.materials;
    {
        const std::lock_guard lock(mutex_);
        r.serial = ++serial_;
        pending_ = std::move(r);
        has_request_ = true;
        // 消えたオブジェクトの形は、すぐに引けなくする
        for (auto it = shapes_.begin(); it != shapes_.end();) {
            bool alive = false;
            for (const Object& o : pending_.objects) alive = alive || o.id == it->first;
            it = alive ? std::next(it) : shapes_.erase(it);
        }
        for (auto it = booleans_.begin(); it != booleans_.end();) {
            bool alive = false;
            for (const std::string& id : pending_.stacks) alive = alive || id == it->first;
            it = alive ? std::next(it) : booleans_.erase(it);
        }
    }
    wake_.notify_one();
}

std::shared_ptr<const BuiltShape> ShapeWorker::shape(const std::string& object_id) const {
    const std::lock_guard lock(mutex_);
    const auto it = shapes_.find(object_id);
    return it == shapes_.end() ? nullptr : it->second;
}

std::shared_ptr<const BooleanShapes> ShapeWorker::boolean(const std::string& root_id) const {
    const std::lock_guard lock(mutex_);
    const auto it = booleans_.find(root_id);
    return it == booleans_.end() ? nullptr : it->second;
}

bool ShapeWorker::idle() const {
    const std::lock_guard lock(mutex_);
    return !has_request_ && !working_;
}

void ShapeWorker::wait_idle() {
    std::unique_lock lock(mutex_);
    done_.wait(lock, [this] { return !has_request_ && !working_; });
}

bool ShapeWorker::wait_idle(std::chrono::milliseconds most) {
    std::unique_lock lock(mutex_);
    return done_.wait_for(lock, most, [this] { return !has_request_ && !working_; });
}

int ShapeWorker::built_count() const {
    const std::lock_guard lock(mutex_);
    return built_count_;
}

double ShapeWorker::last_build_ms() const {
    const std::lock_guard lock(mutex_);
    return last_build_ms_;
}

void ShapeWorker::run() {
    for (;;) {
        Request req;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || has_request_; });
            if (stop_) return;
            req = std::move(pending_);
            has_request_ = false;
            working_ = true;
        }
        // 頼まれた物だけのシーン (質感・くり抜き合体のグループを引く。使わなくなった作り置きを捨てるのにも使う)
        Scene alive;
        alive.objects = req.objects;
        alive.objects.insert(alive.objects.end(), req.groups.begin(), req.groups.end());
        alive.materials = std::move(req.materials);
        builder_.project_file = req.project_file;
        builder_.coarse_relief = req.interacting;
        const SceneIds ids(alive);
        // くり抜き・合体に入っている形 (S6-6・M2-46): 形だけ作って出さずにおき、後で組み合わせた残った面を出す
        // (組み合わせる前の形を一瞬出すと、穴の無い形がちらつく)
        std::map<std::string, std::shared_ptr<const BuiltShape>> held;
        std::vector<const Object*> roots;
        std::unordered_set<std::string_view> root_ids;
        root_ids.insert(req.stacks.begin(), req.stacks.end());
        for (const Object& o : alive.objects) {
            if (root_ids.count(o.id)) roots.push_back(&o);
            if (!has_shape(o)) continue;
            if (const StackRoot root = stack_root(alive, o, &ids); root.object && root_ids.count(root.object->id)) held[o.id] = nullptr;
        }
        bool interrupted = false;
        for (const Object& o : req.objects) {
            // 新しい頼みが来ていたら、そちらへ移る
            {
                const std::lock_guard lock(mutex_);
                if (has_request_ || stop_) {
                    interrupted = true;
                    break;
                }
            }
            ShapeQuality quality = ShapeQuality::Final;
            if (req.interacting && has_draft_shape(o)) {
                const std::string final_key = o.type == ObjectType::Model ? builder_.model_key(o, ShapeQuality::Final)
                                                                          : final_shape_key(o);
                const auto last_final = builder_.last(o.id, ShapeQuality::Final);
                const bool final_ready =
                    (last_final && last_final->base_key() == final_key) || (shared_ && shared_->find(final_key));
                if (!final_ready) quality = ShapeQuality::Draft;
            }
            const int before = builder_.built;
            std::shared_ptr<const BuiltShape> s;
            try {
                s = builder_.get(o, quality, factory_, &alive, &ids);
            } catch (...) {
                s = nullptr;  // 形を作れなかった (メモリ不足など)。前の形のままにする
            }
            bool changed = false;
            if (const auto h = held.find(o.id); h != held.end()) {
                h->second = s;
                const std::lock_guard lock(mutex_);
                if (builder_.built != before && s) {
                    ++built_count_;
                    last_build_ms_ = s->build_ms;
                }
                continue;
            }
            {
                const std::lock_guard lock(mutex_);
                if (s) {
                    auto& slot = shapes_[o.id];
                    changed = slot != s;
                    slot = s;
                }
                if (builder_.built != before && s) {
                    ++built_count_;
                    last_build_ms_ = s->build_ms;
                }
            }
            if (changed && on_ready_) on_ready_();
        }
        for (std::size_t ri = 0; ri < roots.size() && !interrupted; ++ri) {
            {
                const std::lock_guard lock(mutex_);
                if (has_request_ || stop_) break;
            }
            const int before = builder_.built;
            std::shared_ptr<const BooleanShapes> res;
            try {
                res = builder_.combine(alive, *roots[ri], [&](const Object& o) { return held[o.id]; }, &ids);
            } catch (...) {
                res = nullptr;
            }
            bool changed = false;
            {
                const std::lock_guard lock(mutex_);
                if (res) {
                    auto& slot = booleans_[roots[ri]->id];
                    changed = slot != res;
                    slot = res;
                    for (std::size_t i = 0; i < res->ids.size(); ++i) {
                        if (!res->parts[i]) continue;
                        auto& s = shapes_[res->ids[i]];
                        changed = changed || s != res->parts[i];
                        s = res->parts[i];
                    }
                    if (builder_.built != before) {
                        ++built_count_;
                        last_build_ms_ = res->build_ms;
                    }
                }
            }
            if (changed && on_ready_) on_ready_();
        }
        builder_.prune(alive);
        {
            const std::lock_guard lock(mutex_);
            working_ = false;
        }
        done_.notify_all();
    }
}

}  // namespace scene3d
