#include "scene3d/history.hpp"

#include <utility>

namespace scene3d {

void History::commit(const Scene& before) {
    if (limit_ == 0) return;
    past_.push_back(before);
    while (past_.size() > limit_) past_.pop_front();
    future_.clear();
}

bool History::undo(Scene& current) {
    if (past_.empty()) return false;
    future_.push_back(std::move(current));
    current = std::move(past_.back());
    past_.pop_back();
    return true;
}

bool History::redo(Scene& current) {
    if (future_.empty()) return false;
    past_.push_back(std::move(current));
    current = std::move(future_.back());
    future_.pop_back();
    return true;
}

void History::clear() {
    past_.clear();
    future_.clear();
}

}  // namespace scene3d
