#include "scene3d/shape_worker.hpp"

#include <utility>

namespace scene3d {

ShapeWorker::ShapeWorker(GlyphSourceFactory& factory, SharedShapeCache* shared, std::function<void()> on_ready)
    : factory_(factory), on_ready_(std::move(on_ready)), builder_(shared), shared_(shared) {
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
    for (const Object& o : scene.objects) {
        if (has_shape(o)) r.objects.push_back(o);
    }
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
    }
    wake_.notify_one();
}

std::shared_ptr<const BuiltShape> ShapeWorker::shape(const std::string& object_id) const {
    const std::lock_guard lock(mutex_);
    const auto it = shapes_.find(object_id);
    return it == shapes_.end() ? nullptr : it->second;
}

bool ShapeWorker::idle() const {
    const std::lock_guard lock(mutex_);
    return !has_request_ && !working_;
}

void ShapeWorker::wait_idle() {
    std::unique_lock lock(mutex_);
    done_.wait(lock, [this] { return !has_request_ && !working_; });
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
        Scene alive;  // prune 用 (id と種類だけ見る)
        builder_.project_file = req.project_file;
        for (const Object& o : req.objects) {
            // 新しい頼みが来ていたら、そちらへ移る
            {
                const std::lock_guard lock(mutex_);
                if (has_request_ || stop_) break;
            }
            ShapeQuality quality = ShapeQuality::Final;
            if (req.interacting && has_draft_shape(o)) {
                const std::string final_key = o.type == ObjectType::Text
                                                  ? make_text_shape_request(o, ShapeQuality::Final).key
                                                  : builder_.model_key(o, ShapeQuality::Final);
                const auto last_final = builder_.last(o.id, ShapeQuality::Final);
                const bool final_ready =
                    (last_final && last_final->key == final_key) || (shared_ && shared_->find(final_key));
                if (!final_ready) quality = ShapeQuality::Draft;
            }
            const int before = builder_.built;
            std::shared_ptr<const BuiltShape> s;
            try {
                s = builder_.get(o, quality, factory_);
            } catch (...) {
                s = nullptr;  // 形を作れなかった (メモリ不足など)。前の形のままにする
            }
            bool changed = false;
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
        alive.objects = req.objects;
        builder_.prune(alive);
        {
            const std::lock_guard lock(mutex_);
            working_ = false;
        }
        done_.notify_all();
    }
}

}  // namespace scene3d
