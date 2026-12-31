#include "scene3d/play_cache.hpp"

#include <algorithm>
#include <limits>
#include <utility>

namespace scene3d {

void PlayCache::set_limit(std::size_t bytes) {
    limit_ = bytes;
    trim();
}

void PlayCache::set_position(const FrameSpan& span, long long now) {
    span_ = span;
    now_ = now;
}

void PlayCache::point(long long frame, const PictureKey* key) {
    if (const auto old = at_.find(frame); old != at_.end()) {
        if (key && old->second == *key) return;
        if (--pictures_.at(old->second).frames == 0) ++unused_;
        at_.erase(old);
    }
    if (!key) return;
    if (pictures_.at(*key).frames++ == 0) --unused_;
    at_[frame] = *key;
}

std::shared_ptr<const KeptPicture> PlayCache::find(long long frame, const PictureKey& key) {
    const auto it = pictures_.find(key);
    if (it == pictures_.end()) {
        point(frame, nullptr);  // 前の絵は、このコマではもう使わない
        return nullptr;
    }
    point(frame, &key);
    it->second.last_used = ++clock_;
    ++used_;
    return it->second.picture;
}

std::size_t PlayCache::bytes_of(const PictureKey& key) const {
    const auto it = pictures_.find(key);
    return it == pictures_.end() ? 0 : it->second.bytes;
}

PlayCache::Rank PlayCache::rank_of(long long frame) const {
    if (!span_.contains(frame)) {
        const long long away = frame < span_.start ? span_.start - frame : frame - span_.end + 1;
        return {1, static_cast<std::uint64_t>(away)};
    }
    // 今のコマも、次に出すのは 1 周した後
    const long long ahead = frame > now_ ? frame - now_ : frame - now_ + span_.count();
    return {0, static_cast<std::uint64_t>(std::max(ahead, 0LL))};
}

bool PlayCache::wants(long long frame) const {
    if (pictures_.empty()) return limit_ > 0;
    if (bytes_ + bytes_ / pictures_.size() <= limit_) return true;
    if (unused_ > 0) return true;
    const Rank mine = rank_of(frame);
    return std::any_of(at_.begin(), at_.end(), [&](const auto& a) { return a.first != frame && rank_of(a.first) > mine; });
}

void PlayCache::keep(long long frame, const PictureKey& key, KeptPicture picture) {
    const auto [it, added] = pictures_.try_emplace(key);
    Entry& e = it->second;
    if (added) {
        e.bytes = picture.memory();
        e.picture = std::make_shared<const KeptPicture>(std::move(picture));
        bytes_ += e.bytes;
        ++kept_;
        ++version_;
        ++unused_;  // 次の行で frame が使う
    }
    e.last_used = ++clock_;
    point(frame, &key);
    trim();
}

void PlayCache::trim() {
    if (bytes_ <= limit_) return;
    // 絵ごとの順: 使うコマのうち、一番先に出すもので決める
    std::unordered_map<PictureKey, Rank, PictureKeyHash> ranks;
    ranks.reserve(pictures_.size());
    for (const auto& [frame, key] : at_) {
        const Rank r = rank_of(frame);
        const auto [it, added] = ranks.try_emplace(key, r);
        if (!added) it->second = std::min(it->second, r);
    }
    std::vector<std::pair<Rank, PictureKey>> order;
    order.reserve(pictures_.size());
    for (const auto& [key, e] : pictures_) {
        const auto it = ranks.find(key);
        order.emplace_back(it != ranks.end() ? it->second : Rank{2, std::numeric_limits<std::uint64_t>::max() - e.last_used}, key);
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& [rank, key] : order) {
        if (bytes_ <= limit_) break;
        const auto it = pictures_.find(key);
        bytes_ -= it->second.bytes;
        if (it->second.frames == 0) --unused_;
        pictures_.erase(it);
        ++dropped_;
        ++version_;
    }
    std::erase_if(at_, [&](const auto& a) { return !has(a.second); });
}

void PlayCache::clear() {
    dropped_ += static_cast<long long>(pictures_.size());
    pictures_.clear();
    at_.clear();
    bytes_ = 0;
    unused_ = 0;
    ++version_;
}

PlayCacheStats PlayCache::stats() const { return {kept_, used_, dropped_, pictures_.size(), bytes_}; }

std::size_t play_cache_limit(std::size_t setting, std::size_t used, std::uint64_t available, std::uint64_t total) {
    if (total == 0) return setting;
    constexpr std::uint64_t kGiB = 1024ull * 1024 * 1024;
    const std::uint64_t reserve = std::clamp(total / 8, kGiB, 4 * kGiB);
    const std::uint64_t room = used + available;
    return static_cast<std::size_t>(std::min<std::uint64_t>(setting, room > reserve ? room - reserve : 0));
}

}  // namespace scene3d
