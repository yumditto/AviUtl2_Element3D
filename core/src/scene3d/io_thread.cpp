#include "scene3d/io_thread.hpp"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <utility>

namespace scene3d {

namespace {

IoHooks& hooks_value() {
    static IoHooks hooks;
    return hooks;
}

}  // namespace

void set_io_hooks(const IoHooks& hooks) { hooks_value() = hooks; }
const IoHooks& io_hooks() { return hooks_value(); }

struct IoThread::State {
    std::mutex mutex;
    std::condition_variable ended;
    void* handle = nullptr;
    bool done = false;
};

void IoThread::start(std::function<void()> body) {
    join();
    state_ = std::make_shared<State>();
    thread_ = std::thread([state = state_, body = std::move(body)] {
        if (io_hooks().enter) {
            void* const handle = io_hooks().enter();
            const std::lock_guard lock(state->mutex);
            state->handle = handle;
        }
        body();
        void* handle = nullptr;
        {
            const std::lock_guard lock(state->mutex);
            state->done = true;
            handle = std::exchange(state->handle, nullptr);
        }
        state->ended.notify_all();
        if (handle && io_hooks().leave) io_hooks().leave(handle);
    });
}

void IoThread::join() {
    if (!thread_.joinable()) return;
    {
        // やめさせた直後に次の読み書きを始めることがあるので、終わるまで繰り返す
        std::unique_lock lock(state_->mutex);
        while (!state_->ended.wait_for(lock, std::chrono::milliseconds(20), [&] { return state_->done; })) {
            if (state_->handle && io_hooks().interrupt) io_hooks().interrupt(state_->handle);
        }
    }
    thread_.join();
    state_.reset();
}

}  // namespace scene3d
