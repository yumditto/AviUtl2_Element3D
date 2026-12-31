#include "scene3d/play_range.hpp"

#include <algorithm>
#include <cmath>

namespace scene3d {

namespace {

constexpr int kMaxDepth = 64;          // 親子の深さ (輪になった壊れたシーンで止まらないように)
constexpr double kFrameSlack = 0.01;   // コマの境目のずれを許す幅 (出す範囲は float の秒なので)
constexpr double kMaxFrames = 1.0e12;  // 壊れた値で数があふれないように

double frames(double seconds, double fps) {
    const double f = seconds * fps;
    return std::isfinite(f) ? std::clamp(f, -kMaxFrames, kMaxFrames) : 0.0;
}
long long nearest_frame(double seconds, double fps) { return std::llround(frames(seconds, fps)); }
// 時間 seconds 以後の、最初のコマ
long long first_frame_from(double seconds, double fps) { return static_cast<long long>(std::ceil(frames(seconds, fps) - kFrameSlack)); }

std::optional<FrameSpan> inside(FrameSpan span, const FrameSpan& whole) {
    span.start = std::max(span.start, whole.start);
    span.end = std::min(span.end, whole.end);
    if (span.empty()) return std::nullopt;
    return span;
}

}  // namespace

double play_length(const Scene& scene) {
    const double set = scene.settings.duration;
    if (set > 0.0) return set;
    double last = 0.0;
    for (const Track& t : scene.animation) {
        if (!t.keys.empty()) last = std::max(last, t.keys.back().t);
    }
    return last;
}

FrameSpan whole_frames(double length, double fps) {
    if (!(length > 0.0)) return {};
    return {0, std::max(nearest_frame(length, fps), 1LL)};
}

FrameSpan play_frames(const std::optional<PlayRange>& range, const FrameSpan& whole, double fps) {
    if (!range) return whole;
    const long long start = nearest_frame(range->start, fps);
    return inside({start, std::max(nearest_frame(range->end, fps), start + 1)}, whole).value_or(whole);
}

std::optional<PlayRange> play_range_of(const FrameSpan& span, const FrameSpan& whole, double fps) {
    if (span == whole || span.empty() || !(fps > 0.0)) return std::nullopt;
    return PlayRange{static_cast<double>(span.start) / fps, static_cast<double>(span.end) / fps};
}

FrameSpan drag_start(const FrameSpan& span, const FrameSpan& whole, long long frame) {
    return {std::max(std::min(frame, span.end - 1), whole.start), span.end};
}

FrameSpan drag_end(const FrameSpan& span, const FrameSpan& whole, long long frame) {
    return {span.start, std::min(std::max(frame, span.start + 1), whole.end)};
}

FrameSpan slide_span(const FrameSpan& span, const FrameSpan& whole, long long frame) {
    const long long start = std::max(std::min(frame, whole.end - span.count()), whole.start);
    return {start, start + span.count()};
}

std::optional<FrameSpan> start_at(const FrameSpan& span, const FrameSpan& whole, long long frame) {
    return inside({frame, frame < span.end ? span.end : whole.end}, whole);
}

std::optional<FrameSpan> end_at(const FrameSpan& span, const FrameSpan& whole, long long frame) {
    return inside({frame > span.start ? span.start : whole.start, frame}, whole);
}

std::optional<FrameSpan> frames_of_objects(const Scene& scene, std::span<const std::string> ids, const FrameSpan& whole, double fps) {
    std::optional<FrameSpan> all;
    for (const std::string& id : ids) {
        const Object* o = find_object(scene, id);
        if (!o) continue;
        FrameSpan span = whole;
        for (int depth = 0; o && depth < kMaxDepth; ++depth) {
            span.start = std::max(span.start, first_frame_from(static_cast<double>(o->time_in), fps));
            if (o->time_out >= 0.0f) span.end = std::min(span.end, first_frame_from(static_cast<double>(o->time_out), fps));
            o = o->parent.empty() ? nullptr : find_object(scene, o->parent);
        }
        if (span.empty()) continue;
        all = all ? FrameSpan{std::min(all->start, span.start), std::max(all->end, span.end)} : span;
    }
    return all;
}

std::optional<FrameSpan> frames_of_key(const Track& track, int index, const FrameSpan& whole, double fps) {
    const int count = static_cast<int>(track.keys.size());
    if (index < 0 || index >= count || count < 2) return std::nullopt;
    const int from = std::min(index, count - 2);
    const auto at = [&](int i) { return nearest_frame(track.keys[static_cast<std::size_t>(i)].t, fps); };
    const long long start = at(from);
    return inside({start, std::max(at(from + 1), start + 1)}, whole);
}

PlayPosition play_position(const Playback& p, double elapsed) {
    if (p.span.empty()) return {p.span.start, 0, true};
    PlayPosition at;
    at.passed = std::max(nearest_frame(elapsed, p.fps), 0LL);
    const long long frame = p.from + at.passed;
    if (p.last) {
        at.ended = frame > *p.last;
        at.frame = std::min(frame, *p.last);
    } else {
        at.frame = p.span.start + (frame - p.span.start) % p.span.count();
    }
    return at;
}

Playback start_play(const FrameSpan& span, long long now, double fps, bool once, bool to_last_key) {
    Playback p{span, now, fps, std::nullopt};
    if (once) p.last = to_last_key ? span.end : span.end - 1;
    if (!span.contains(now) || (once && now >= *p.last)) p.from = span.start;
    return p;
}

}  // namespace scene3d
