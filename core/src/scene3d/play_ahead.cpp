#include "scene3d/play_ahead.hpp"

#include <algorithm>
#include <cmath>

namespace scene3d {

namespace {

constexpr std::size_t kFullSamples = 5, kHalfSamples = 3;  // 1 枚の大きさを測るための枚数
constexpr double kMargin = 1.03;       // 測った大きさの、ばらつきの分
constexpr std::size_t kSettleAhead = 8;  // 残し終わる順は少し前後する。これより前に描いた絵が無ければ、入らなかったとみる

}  // namespace

PictureKey sized_key(const PictureKey& full, PictureSize size) {
    if (size == PictureSize::Full) return full;
    KeyHash h;
    h.word(full.a);
    h.word(full.b);
    h.word(2);
    return h.result();
}

//---------------------------------------------------------------------
//	コマごとの鍵
//---------------------------------------------------------------------
void FrameKeys::set_source(const PictureKey& source) {
    if (source == source_) return;
    source_ = source;
    if (known_.empty()) return;
    for (const auto& [frame, key] : known_) unknown_.insert(unknown_.end(), frame);
    known_.clear();
    ++version_;
}

void FrameKeys::set(long long frame, const PictureKey& full) {
    unknown_.erase(frame);
    const auto [it, added] = known_.try_emplace(frame, full);
    if (!added && it->second == full) return;
    it->second = full;
    ++version_;
}

const PictureKey* FrameKeys::find(long long frame) const {
    const auto it = known_.find(frame);
    return it == known_.end() ? nullptr : &it->second;
}

std::optional<long long> FrameKeys::unknown() const { return unknown_.empty() ? std::nullopt : std::optional(*unknown_.begin()); }

void FrameKeys::clear() {
    known_.clear();
    unknown_.clear();
    ++version_;
}

std::vector<KeptRun> kept_runs(const FrameKeys& keys, const PlayCache& cache, PictureSize first) {
    const PictureSize second = first == PictureSize::Full ? PictureSize::Half : PictureSize::Full;
    std::vector<KeptRun> runs;
    for (const auto& [frame, key] : keys.known()) {
        PictureSize size = first;
        if (!cache.has(sized_key(key, size))) {
            size = second;
            if (!cache.has(sized_key(key, size))) continue;
        }
        if (!runs.empty() && runs.back().frames.end == frame && runs.back().size == size) ++runs.back().frames.end;
        else runs.push_back({{frame, frame + 1}, size});
    }
    return runs;
}

std::vector<std::size_t> spread(std::size_t count, std::size_t most) {
    const std::size_t n = std::min(count, most);
    std::vector<std::size_t> out;
    // n 等分した、それぞれの真ん中
    for (std::size_t i = 0; i < n; ++i) out.push_back((2 * i + 1) * count / (2 * n));
    return out;
}

//---------------------------------------------------------------------
//	段取り
//---------------------------------------------------------------------
AheadPlan::AheadPlan(Setup setup) : setup_(std::move(setup)) { question_.all = static_cast<long long>(setup_.frames.size()); }

AheadPlan::Fit AheadPlan::fit(const FrameKeys& keys, const PlayCache& cache, PictureSize size, std::size_t picture_bytes) const {
    Fit f;
    std::unordered_set<PictureKey, PictureKeyHash> seen;
    std::size_t used = 0;
    for (const long long frame : setup_.frames) {
        const PictureKey* full = keys.find(frame);
        if (!full) break;
        const PictureKey key = sized_key(*full, size);
        if (seen.insert(key).second) {
            const std::size_t kept = cache.bytes_of(key);
            used += kept > 0 ? kept : picture_bytes;
            if (used > cache.limit()) break;
            if (kept == 0) ++f.pictures;
        }
        ++f.frames;
    }
    return f;
}

bool AheadPlan::all_kept(const FrameKeys& keys, const PlayCache& cache, PictureSize size) const {
    return std::all_of(setup_.frames.begin(), setup_.frames.end(), [&](long long frame) {
        const PictureKey* key = keys.find(frame);
        return key && cache.has(sized_key(*key, size));
    });
}

// もう残っている絵の、1 枚の平均。1 枚も無ければ、詰める前の大きさ
std::size_t AheadPlan::typical_bytes(const FrameKeys& keys, const PlayCache& cache, PictureSize size) const {
    std::unordered_set<PictureKey, PictureKeyHash> seen;
    std::size_t sum = 0, count = 0;
    for (const long long frame : setup_.frames) {
        const PictureKey* full = keys.find(frame);
        if (!full) continue;
        const PictureKey key = sized_key(*full, size);
        const std::size_t bytes = cache.bytes_of(key);
        if (bytes == 0 || !seen.insert(key).second) continue;
        sum += bytes;
        ++count;
    }
    if (count == 0) return size == PictureSize::Half ? setup_.raw_bytes / 4 : setup_.raw_bytes;
    return static_cast<std::size_t>(static_cast<double>(sum) / static_cast<double>(count) * kMargin);
}

void AheadPlan::begin_measure(const FrameKeys& keys, const PlayCache& cache, PictureSize size) {
    stage_ = size == PictureSize::Half ? Stage::MeasureHalf : Stage::MeasureFull;
    size_ = size;
    samples_.clear();
    sample_ = 0;
    made_.clear();
    unsure_.clear();
    std::unordered_set<PictureKey, PictureKeyHash> seen;
    std::vector<long long> missing;
    std::size_t kept = 0;
    for (const long long frame : setup_.frames) {
        const PictureKey* full = keys.find(frame);
        if (!full) continue;
        const PictureKey key = sized_key(*full, size);
        if (!seen.insert(key).second) continue;
        if (cache.has(key)) ++kept;
        else missing.push_back(frame);
    }
    const std::size_t want = size == PictureSize::Half ? kHalfSamples : kFullSamples;
    if (kept >= want) return;
    for (const std::size_t i : spread(missing.size(), want - kept)) samples_.push_back(missing[i]);
}

void AheadPlan::begin_draw(PictureSize size, const Fit& fit) {
    stage_ = Stage::Draw;
    size_ = size;
    cursor_ = 0;
    pictures_ = 0;
    made_.clear();
    unsure_.clear();
    expected_ = fit;
}

// 大きさが分かった後: 全部入るなら描き始める。入らなければ半分の大きさも測り、聞く
void AheadPlan::decide(const FrameKeys& keys, const PlayCache& cache) {
    const Fit f = fit(keys, cache, size_, typical_bytes(keys, cache, size_));
    if (stage_ == Stage::MeasureHalf) {
        half_fit_ = f;
        question_.half = f.frames;
        stage_ = Stage::Ask;
        return;
    }
    full_fit_ = f;
    question_.full = f.frames;
    if (f.frames == question_.all) begin_draw(PictureSize::Full, f);
    else begin_measure(keys, cache, PictureSize::Half);
}

// 描いた絵が、メモリに入らずに捨てられた
bool AheadPlan::lost(const PlayCache& cache, int pending) {
    while (!unsure_.empty() && (pending == 0 || unsure_.size() > kSettleAhead)) {
        if (!cache.has(unsure_.front())) return true;
        unsure_.pop_front();
    }
    return false;
}

AheadPlan::Next AheadPlan::next(const FrameKeys& keys, const PlayCache& cache, int pending) {
    for (;;) {
        switch (stage_) {
            case Stage::Keys: {
                while (cursor_ < setup_.frames.size() && keys.find(setup_.frames[cursor_])) ++cursor_;
                if (cursor_ < setup_.frames.size()) return {Step::Key, setup_.frames[cursor_], size_};
                if (setup_.quiet) {
                    begin_draw(setup_.size, {question_.all, 0});
                    break;
                }
                if (setup_.size == PictureSize::Half && all_kept(keys, cache, PictureSize::Half)) {
                    size_ = PictureSize::Half;
                    stage_ = Stage::Done;
                    break;
                }
                // 詰める前の大きさでも入るなら、測らなくてよい
                if (const Fit f = fit(keys, cache, PictureSize::Full, setup_.raw_bytes); f.frames == question_.all) {
                    begin_draw(PictureSize::Full, f);
                } else {
                    begin_measure(keys, cache, PictureSize::Full);
                }
                break;
            }
            case Stage::MeasureFull:
            case Stage::MeasureHalf:
                if (sample_ < samples_.size()) return {Step::Draw, last_frame_ = samples_[sample_], size_};
                if (pending > 0) return {Step::Wait, 0, size_};
                decide(keys, cache);
                break;
            case Stage::Ask: return {Step::Ask, 0, size_};
            case Stage::Draw: {
                const bool full = lost(cache, pending);
                while (!full && cursor_ < setup_.frames.size()) {
                    const long long frame = setup_.frames[cursor_];
                    const PictureKey* key = keys.find(frame);
                    if (!key) return {Step::Key, frame, size_};  // 途中で値の元が変わった
                    const PictureKey k = sized_key(*key, size_);
                    if (!cache.has(k) && made_.count(k) == 0) {
                        if (!cache.wants(frame)) break;  // いっぱい
                        return {Step::Draw, last_frame_ = frame, size_};
                    }
                    ++cursor_;
                }
                if (pending > 0) return {Step::Wait, 0, size_};
                stage_ = Stage::Done;
                break;
            }
            case Stage::Done: return {Step::Done, 0, size_};
        }
    }
}

void AheadPlan::drawn(const FrameKeys& keys) {
    ++pictures_;
    if (stage_ == Stage::MeasureFull || stage_ == Stage::MeasureHalf) {
        ++sample_;
        return;
    }
    if (const PictureKey* key = keys.find(last_frame_)) {
        const PictureKey k = sized_key(*key, size_);
        made_.insert(k);
        unsure_.push_back(k);
    }
}

void AheadPlan::choose_half() {
    if (stage_ != Stage::Ask) return;
    chosen_ = true;
    begin_draw(PictureSize::Half, half_fit_);
}

void AheadPlan::choose_part() {
    if (stage_ != Stage::Ask) return;
    chosen_ = true;
    begin_draw(PictureSize::Full, full_fit_);
}

AheadPlan::Progress AheadPlan::progress(int pending) const {
    Progress p;
    p.drawing = stage_ == Stage::Draw || stage_ == Stage::Done;
    const auto passed = static_cast<long long>(cursor_);
    p.pictures = pictures_;
    if (!p.drawing) {
        p.total = question_.all;
        return p;
    }
    p.done = std::max(passed - pending, 0LL);
    p.total = std::max(expected_.frames, passed);
    p.left = std::max(expected_.pictures - pictures_, 0LL);
    return p;
}

AheadPlan::Result AheadPlan::result(const FrameKeys& keys, const PlayCache& cache) const {
    Result r{size_, 0, chosen_};
    for (const long long frame : setup_.frames) {
        const PictureKey* key = keys.find(frame);
        if (!key || !cache.has(sized_key(*key, size_))) break;
        ++r.frames;
    }
    return r;
}

//---------------------------------------------------------------------
//	残り時間
//---------------------------------------------------------------------
void AheadPace::add(double now, long long pictures) {
    constexpr double kWindow = 5.0;
    if (!marks_.empty() && marks_.back().second == pictures) return;
    marks_.emplace_back(now, pictures);
    while (marks_.size() > 2 && now - marks_[1].first >= kWindow) marks_.pop_front();
}

std::optional<double> AheadPace::seconds_left(long long left) const {
    constexpr double kLeast = 0.8;  // これより短い間では、速さがまだ分からない
    if (marks_.size() < 3) return std::nullopt;
    const double seconds = marks_.back().first - marks_.front().first;
    const auto made = static_cast<double>(marks_.back().second - marks_.front().second);
    if (seconds < kLeast || made <= 0.0) return std::nullopt;
    return seconds / made * static_cast<double>(std::max(left, 0LL));
}

std::string about_time(double seconds) {
    const auto up = [&](double step) { return static_cast<long long>(std::ceil(std::max(seconds, 0.0) / step - 1e-9) * step); };
    if (!(seconds < 1.0e6)) return "約 10 日以上";
    if (seconds <= 10.0) return "約 " + std::to_string(std::max(up(1.0), 1LL)) + " 秒";
    if (seconds <= 55.0) return "約 " + std::to_string(up(5.0)) + " 秒";
    if (seconds > 590.0) return "約 " + std::to_string(up(60.0) / 60) + " 分";
    const long long s = up(10.0);
    return "約 " + std::to_string(s / 60) + " 分" + (s % 60 != 0 ? " " + std::to_string(s % 60) + " 秒" : "");
}

}  // namespace scene3d
