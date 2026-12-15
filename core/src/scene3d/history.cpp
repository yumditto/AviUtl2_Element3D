#include "scene3d/history.hpp"

#include <utility>

namespace scene3d {

void History::commit(const Scene& before, HostState host) {
    if (limit_ == 0) return;
    past_.push_back({before, std::move(host)});
    while (past_.size() > limit_) past_.pop_front();
    future_.clear();
}

namespace {
template <class Stack>
bool step(Stack& from, Stack& to, Scene& current, HostState* host) {
    if (from.empty()) return false;
    // 操作のシーンの外の値は、戻す・やり直すの両方で使うので一緒に移す
    if (host) *host = from.back().host;
    to.push_back({std::move(current), std::move(from.back().host)});
    current = std::move(from.back().scene);
    from.pop_back();
    return true;
}
}  // namespace

bool History::undo(Scene& current, HostState* host) { return step(past_, future_, current, host); }

bool History::redo(Scene& current, HostState* host) { return step(future_, past_, current, host); }

void History::clear() {
    past_.clear();
    future_.clear();
}

}  // namespace scene3d
