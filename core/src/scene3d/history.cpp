#include "scene3d/history.hpp"

#include <utility>

namespace scene3d {

void History::commit(const Scene& before, const TextPlace& before_place) {
    if (limit_ == 0) return;
    past_.push_back({before, before_place});
    while (past_.size() > limit_) past_.pop_front();
    future_.clear();
}

namespace {
template <class Stack>
bool step(Stack& from, Stack& to, Scene& current, TextPlace* place) {
    if (from.empty()) return false;
    to.push_back({std::move(current), place ? *place : std::nullopt});
    current = std::move(from.back().scene);
    if (place) *place = from.back().place;
    from.pop_back();
    return true;
}
}  // namespace

bool History::undo(Scene& current, TextPlace* place) { return step(past_, future_, current, place); }

bool History::redo(Scene& current, TextPlace* place) { return step(future_, past_, current, place); }

void History::clear() {
    past_.clear();
    future_.clear();
}

}  // namespace scene3d
