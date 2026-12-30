#include "scene3d/preset_reader.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <iterator>
#include <optional>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "model_internal.hpp"
#include "scene3d/pbr_set.hpp"
#include "scene3d/user_preset.hpp"

namespace scene3d {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

constexpr auto kStepTime = std::chrono::milliseconds(150);  // 途中の結果を出す間隔
constexpr std::size_t kMaxFolders = 20000;                  // 1 つの参照先でたどるフォルダの数
constexpr std::size_t kMaxIndexed = 100000;                 // 索引に入れるファイルの数
constexpr int kInsidePreset = 6;                            // プリセットのフォルダの中は、ここまで下を索引に入れる
constexpr std::uintmax_t kMaxPresetBytes = 16u << 20;       // これより大きな JSON はプリセットではない

// 種類ごとに読めるもの。順は PresetKind と同じ
struct KindRules {
    bool (*file)(std::string_view name);  // そのまま一覧に出すファイル
    bool material;                        // 質感 (1 ファイルのプリセットと、PBR セット)
};
constexpr KindRules kRules[] = {
    {is_image_file_name, false},
    {[](std::string_view name) { return model_format_of(name) != ModelFormat::Unknown; }, false},
    {nullptr, true},
};
static_assert(std::size(kRules) == kPresetKinds);
const KindRules& rules_of(PresetKind kind) { return kRules[static_cast<std::size_t>(kind)]; }

std::string utf8_of(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

bool is_json_name(std::string_view name) { return name.size() > 5 && path_key(name.substr(name.size() - 5)) == ".json"; }
bool is_preset_name(std::string_view name) { return path_key(name) == kPresetFileName; }

// たどらないフォルダ (ごみ箱・隠しフォルダなど)
bool skip_folder(std::string_view name) {
    return name.empty() || name.front() == '$' || name.front() == '.' || name == "__MACOSX" || name == "System Volume Information";
}

std::string file_name_of(const std::string& path) { return asset_file_name({path, {}, -1}); }

FileStamp stamp_of(const fs::directory_entry& e, std::string path) {
    FileStamp s;
    std::error_code ec;
    s.path = std::move(path);
    s.size = static_cast<std::uint64_t>(e.file_size(ec));
    if (ec) s.size = 0;
    const auto t = e.last_write_time(ec);
    if (!ec) s.time = static_cast<std::int64_t>(t.time_since_epoch().count());
    return s;
}

struct Stopped {};  // やめるように言われた

class PlaceScan {
public:
    PlaceScan(const PresetSource& source, const PlaceContents* before, const std::function<bool(const PlaceContents&)>& step)
        : source_(source), rules_(rules_of(source.kind)), root_key_(path_key(source.path)), step_(step) {
        if (before) {
            for (const PresetItemPtr& p : before->items) before_.emplace(p->key(), p);
            out_.write_error = before->write_error;
        }
        out_.state = PlaceContents::State::Reading;
    }

    PlaceContents run() {
        step();
        const bool there = source_.folder ? scan_root() : scan_file();
        for (const std::string& folder : source_.single_folders) scan_singles(folder);
        if (!there && !source_.usual) {
            PlaceContents missing;
            missing.state = PlaceContents::State::Missing;
            return missing;
        }
        std::sort(out_.items.begin(), out_.items.end(), [](const PresetItemPtr& a, const PresetItemPtr& b) { return preset_item_before(*a, *b); });
        out_.state = PlaceContents::State::Ready;
        out_.files = std::move(index_);
        return std::move(out_);
    }

private:
    struct Folder {
        fs::path path;
        int depth = 0;           // 参照先のフォルダから何段下か
        int inside_preset = 0;   // プリセットのフォルダの中なら、そこから何段目か (1〜)
    };
    struct File {
        fs::directory_entry entry;
        std::string name, path;
    };

    void step() {
        if (const auto now = Clock::now(); now >= next_) {
            if (!step_(out_)) throw Stopped{};
            next_ = Clock::now() + kStepTime;
        }
    }
    void index(const std::string& path) {
        if (index_->size() < kMaxIndexed && is_asset_file_name(path)) index_->add(path);
    }
    // 参照先の中での場所を、名前でも探せるようにする
    std::string words_of(const std::string& path) const {
        std::string dir = parent_directory(path);
        if (path_key(dir).starts_with(root_key_)) dir.erase(0, std::min(dir.size(), root_key_.size()));
        std::replace(dir.begin(), dir.end(), '\\', ' ');
        return dir;
    }
    void add(PresetItem item, const std::string& place) {
        item.search = SearchText(item.name(), words_of(place));
        item.id = path_key(item.key());
        out_.items.push_back(std::make_shared<const PresetItem>(std::move(item)));
    }
    bool full() const { return out_.items.size() >= kMaxPresetItems; }
    // 前に読んだものと同じなら、読み直さずに使う
    bool reuse(const std::string& key, const FileStamp& stamp) {
        const auto it = before_.find(key);
        if (it == before_.end() || !(it->second->stamp == stamp)) return false;
        out_.items.push_back(it->second);
        return true;
    }
    void unreadable(const std::string& path, const std::string& why) {
        // 足した場所には関係の無いファイルもあるので、黙って飛ばす
        if (source_.usual) out_.unreadable.push_back(path + ": " + why);
    }

    bool scan_root() {
        std::error_code ec;
        const fs::path root = detail::fs_path(source_.path);
        if (!fs::is_directory(root, ec)) return false;
        if (io_hooks().write_error) out_.write_error = io_hooks().write_error(source_.path);
        std::deque<Folder> folders{{root, 0, 0}};
        bool opened = false;
        for (std::size_t n = 0; !folders.empty(); ++n) {
            if (n >= kMaxFolders) {
                out_.cut = true;
                break;
            }
            const Folder f = std::move(folders.front());
            folders.pop_front();
            const bool ok = scan_folder(f, folders);
            if (n == 0) opened = ok;
        }
        // 読んでいる間に外されたら、途中までの結果は使わない
        return opened && fs::is_directory(root, ec);
    }

    bool scan_folder(const Folder& f, std::deque<Folder>& folders) {
        std::vector<fs::path> below;
        std::vector<File> files;
        std::error_code ec;
        fs::directory_iterator it(f.path, ec);
        if (ec) return false;
        for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
            step();
            std::error_code ignored;
            const std::string name = utf8_of(it->path().filename());
            if (it->is_directory(ignored)) {
                if (!skip_folder(name)) below.push_back(it->path());
            } else {
                files.push_back({*it, name, normalize_path(utf8_of(it->path()))});
            }
        }
        std::sort(below.begin(), below.end());
        const auto preset = f.inside_preset ? files.end()
                                            : std::find_if(files.begin(), files.end(), [](const File& e) { return is_preset_name(e.name); });
        const bool inside = f.inside_preset > 0 || preset != files.end();
        for (const File& e : files) index(e.path);
        if (preset != files.end()) {
            stored(preset->path, stamp_of(preset->entry, preset->path));
        } else if (!inside) {
            items_of(files);
        }
        for (fs::path& p : below) {
            if (inside) {
                if (f.inside_preset < kInsidePreset) folders.push_back({std::move(p), f.depth, f.inside_preset + 1});
            } else if (f.depth < source_.depth) {
                folders.push_back({std::move(p), f.depth + 1, 0});
            }
        }
        return true;
    }

    void items_of(std::vector<File>& files) {
        std::sort(files.begin(), files.end(), [](const File& a, const File& b) { return a.path < b.path; });
        if (rules_.material) {
            std::vector<std::string> images;
            for (const File& e : files) {
                step();
                if (is_json_name(e.name)) single(e.path, stamp_of(e.entry, e.path));
                if (is_image_file_name(e.name)) images.push_back(e.path);
            }
            for (const PbrSet& set : find_pbr_sets(images)) pbr(set);
            return;
        }
        for (const File& e : files) {
            step();
            if (rules_.file && rules_.file(e.name)) plain(e.path, stamp_of(e.entry, e.path));
        }
    }

    void stored(const std::string& path, const FileStamp& stamp) {
        ++out_.found;
        if (full() || reuse(path, stamp)) return;
        std::optional<std::string> text;
        if (stamp.size <= kMaxPresetBytes) text = detail::read_file(path);
        PresetItem item;
        item.type = PresetItem::Type::Stored;
        item.file = path;
        item.stamp = stamp;
        std::string error = "ファイルを読めません";
        const bool ok = text && read_preset_text(*text, source_.kind, parent_directory(path), item.preset, error);
        if (!ok || (rules_.material && item.preset.scene.materials.empty())) {
            --out_.found;
            unreadable(path, ok ? "質感がありません" : error);
            return;
        }
        item.preset.path = path;
        if (rules_.material) {
            std::vector<Material>& list = item.preset.scene.materials;
            list.resize(1);
            list.front().id.clear();
            list.front().name = item.preset.name;
        }
        add(std::move(item), parent_directory(path));
    }
    void single(const std::string& path, const FileStamp& stamp) {
        if (stamp.size > kMaxPresetBytes) return;
        ++out_.found;
        if (full() || reuse(path, stamp)) return;
        const std::optional<std::string> text = detail::read_file(path);
        const std::string name = file_name_of(path);
        std::optional<Material> m;
        if (text) m = read_user_preset(*text, name.substr(0, name.size() - 5));
        if (!m) {
            --out_.found;
            unreadable(path, "質感のプリセットではありません");
            return;
        }
        PresetItem item;
        item.type = PresetItem::Type::Single;
        item.file = item.preset.path = path;
        item.preset.name = m->name;
        item.preset.scene.materials.push_back(std::move(*m));
        item.stamp = stamp;
        add(std::move(item), path);
    }
    void plain(const std::string& path, const FileStamp& stamp) {
        ++out_.found;
        if (full() || reuse(path, stamp)) return;
        PresetItem item;
        item.type = PresetItem::Type::File;
        item.file = item.preset.path = path;
        item.preset.name = file_name_of(path);
        item.stamp = stamp;
        add(std::move(item), path);
    }
    void pbr(const PbrSet& set) {
        ++out_.found;
        if (full()) return;
        PresetItem item;
        item.type = PresetItem::Type::PbrSet;
        add_pbr_set(item.preset.scene, set, {});
        Material& m = item.preset.scene.materials.front();
        m.id.clear();
        for (const TextureSlot& t : m.textures) {
            if (!t.file.empty() && item.file.empty()) item.file = t.file.path;
        }
        item.preset.name = m.name;
        const std::string folder = parent_directory(item.file);
        item.preset.path = folder + "\\" + m.name;
        add(std::move(item), folder);
    }

    // 前の版の 1 ファイルのプリセットだけのフォルダ
    void scan_singles(const std::string& folder) {
        std::error_code ec;
        fs::directory_iterator it(detail::fs_path(folder), ec);
        for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
            step();
            std::error_code ignored;
            const std::string path = normalize_path(utf8_of(it->path()));
            if (it->is_regular_file(ignored) && is_json_name(path)) single(path, stamp_of(*it, path));
        }
    }

    // 参照先が 1 つのファイル
    bool scan_file() {
        const std::optional<FileStamp> stamp = stat_file(source_.path);
        if (!stamp) return false;
        const std::string name = file_name_of(source_.path);
        index(source_.path);
        if (is_preset_name(name)) {
            stored(source_.path, *stamp);
        } else if (!rules_.material) {
            if (rules_.file && rules_.file(name)) plain(source_.path, *stamp);
        } else if (is_json_name(name)) {
            single(source_.path, *stamp);
        } else if (is_image_file_name(name)) {
            // 同じセットのほかの画像も。セットの名前でなければ、その画像を基本色に
            std::vector<std::string> images;
            std::error_code ec;
            fs::directory_iterator it(detail::fs_path(parent_directory(source_.path)), ec);
            for (const fs::directory_iterator end; !ec && it != end; it.increment(ec)) {
                const std::string path = normalize_path(utf8_of(it->path()));
                if (is_image_file_name(path)) images.push_back(path);
            }
            std::vector<PbrSet> sets = find_pbr_set_of(source_.path, images);
            if (sets.empty()) {
                PbrSet one;
                one.name = name.substr(0, name.find_last_of('.'));
                one.base_color = source_.path;
                sets.push_back(std::move(one));
            }
            for (const PbrSet& set : sets) pbr(set);
        }
        return true;
    }

    const PresetSource& source_;
    const KindRules& rules_;
    std::string root_key_;
    const std::function<bool(const PlaceContents&)>& step_;
    std::unordered_map<std::string, PresetItemPtr> before_;
    std::shared_ptr<AssetIndex> index_ = std::make_shared<AssetIndex>();
    PlaceContents out_;
    Clock::time_point next_ = Clock::now();
};

// 同じスレッドで読む場所のまとまり: ドライブか、ネットワークの共有
std::string volume_of(const std::string& path) {
    const std::string key = path_key(path);
    if (key.starts_with("\\\\")) {
        const std::size_t server = key.find('\\', 2);
        return key.substr(0, server == std::string::npos ? server : key.find('\\', server + 1));
    }
    return key.substr(0, key.find('\\'));
}

bool place_exists(const PresetSource& s) {
    std::error_code ec;
    const fs::path p = detail::fs_path(s.path);
    return s.folder ? fs::is_directory(p, ec) : fs::is_regular_file(p, ec);
}

}  // namespace

PlaceContents read_place(const PresetSource& source, const PlaceContents* before, const std::function<bool(const PlaceContents&)>& step) {
    try {
        return PlaceScan(source, before, step).run();
    } catch (const Stopped&) {
        return {};
    }
}

bool preset_item_before(const PresetItem& a, const PresetItem& b) {
    const bool fa = a.type == PresetItem::Type::File || a.type == PresetItem::Type::PbrSet;
    const bool fb = b.type == PresetItem::Type::File || b.type == PresetItem::Type::PbrSet;
    if (fa != fb) return fb;
    if (!fa && a.name() != b.name()) return a.name() < b.name();
    return a.key() < b.key();
}

PresetItemPtr read_preset_item(PresetKind kind, const std::string& path) {
    const PlaceContents c = read_place({kind, path, false, 0, false, {}}, nullptr, [](const PlaceContents&) { return true; });
    return c.items.empty() ? nullptr : c.items.front();
}

PresetItemPtr renamed_item(const PresetItem& item, const std::string& name) {
    PresetItem out = item;
    out.preset.name = name;
    if (!out.preset.scene.materials.empty()) out.preset.scene.materials.front().name = name;
    std::string words;
    for (const std::string& w : item.search.words) words += w + " ";
    out.search = SearchText(name, words);
    if (const std::optional<FileStamp> stamp = stat_file(out.file)) out.stamp = *stamp;
    return std::make_shared<const PresetItem>(std::move(out));
}

bool is_preset_file_name(PresetKind kind, std::string_view name) {
    const KindRules& rules = rules_of(kind);
    if (const std::size_t at = name.find_last_of("\\/"); at != std::string_view::npos) name = name.substr(at + 1);
    if (is_preset_name(name)) return true;
    return rules.material ? is_json_name(name) || is_image_file_name(name) : rules.file && rules.file(name);
}

void PresetReader::set_sources(std::vector<PresetSource> sources) {
    const std::lock_guard lock(mutex_);
    std::vector<SlotPtr> next;
    for (PresetSource& s : sources) {
        const std::string key = path_key(s.path);
        const auto it = std::find_if(slots_.begin(), slots_.end(), [&](const SlotPtr& old) {
            return old && old->source.kind == s.kind && old->source.folder == s.folder && path_key(old->source.path) == key;
        });
        if (it == slots_.end()) {
            next.push_back(std::make_shared<Slot>());
            next.back()->source = std::move(s);
            continue;
        }
        SlotPtr slot = std::exchange(*it, nullptr);
        if (slot->source != s) {
            // 見る深さなどが変わった: 前の結果を出したまま、次に読むときに読み直す
            auto changed = std::make_shared<Slot>();
            changed->source = std::move(s);
            auto contents = std::make_shared<PlaceContents>(*slot->contents);
            contents->state = PlaceContents::State::Unread;
            changed->contents = std::move(contents);
            if (slot->cancel) slot->cancel->store(true);
            slot = std::move(changed);
        }
        next.push_back(std::move(slot));
    }
    for (const SlotPtr& old : slots_) {
        if (old && old->cancel) old->cancel->store(true);
    }
    slots_ = std::move(next);
    ++revision_;
    idle_.notify_all();
}

void PresetReader::enqueue(const SlotPtr& slot, bool check_only) {
    if (stop_) return;
    if (slot->cancel) slot->cancel->store(true);  // 待っている分・途中の分はやめて、初めから読む
    slot->cancel = std::make_shared<std::atomic<bool>>(false);
    slot->check_only = check_only;
    std::unique_ptr<Worker>& worker = workers_[volume_of(slot->source.path)];
    if (!worker) worker = std::make_unique<Worker>();
    worker->queue.emplace_back(slot, slot->cancel);
    if (!worker->thread.started()) worker->thread.start([this, w = worker.get()] { run(*w); });
    if (!check_only) {
        auto contents = std::make_shared<PlaceContents>(*slot->contents);
        contents->state = PlaceContents::State::Reading;
        slot->contents = std::move(contents);
        ++revision_;
    }
    wake_.notify_all();
}

void PresetReader::read(PresetKind kind, bool again) {
    const std::lock_guard lock(mutex_);
    for (const SlotPtr& s : slots_) {
        if (s->source.kind == kind && (again || s->contents->state == PlaceContents::State::Unread)) enqueue(s, false);
    }
}

void PresetReader::read_all() {
    for (std::size_t k = 0; k < kPresetKinds; ++k) read(static_cast<PresetKind>(k));
}

void PresetReader::check(PresetKind kind) {
    const std::lock_guard lock(mutex_);
    for (const SlotPtr& s : slots_) {
        if (s->source.kind == kind && !s->source.usual && !s->cancel) enqueue(s, true);
    }
}

void PresetReader::replace(PresetKind kind, std::string_view path, std::string_view old_key, PresetItemPtr item) {
    const std::string place = path_key(path), old_id = path_key(old_key);
    const std::lock_guard lock(mutex_);
    for (const SlotPtr& s : slots_) {
        if (s->source.kind != kind || path_key(s->source.path) != place) continue;
        PlaceContents next = *s->contents;
        const std::size_t before = next.items.size();
        std::erase_if(next.items, [&](const PresetItemPtr& p) { return p->id == old_id || (item && p->id == item->id); });
        next.found -= std::min(next.found, before - next.items.size());
        if (item) {
            const auto at = std::upper_bound(next.items.begin(), next.items.end(), item,
                                             [](const PresetItemPtr& a, const PresetItemPtr& b) { return preset_item_before(*a, *b); });
            next.items.insert(at, item);
            ++next.found;
        }
        s->contents = std::make_shared<const PlaceContents>(std::move(next));
        ++revision_;
        if (s->cancel && !s->check_only) enqueue(s, false);  // 読んでいる途中なら、前の様子を読んだかもしれないので初めから
    }
}

std::shared_ptr<const PlaceContents> PresetReader::contents(PresetKind kind, std::string_view path) const {
    const std::string key = path_key(path);
    const std::lock_guard lock(mutex_);
    for (const SlotPtr& s : slots_) {
        if (s->source.kind == kind && path_key(s->source.path) == key) return s->contents;
    }
    return nullptr;
}

bool PresetReader::finished() const {
    const std::lock_guard lock(mutex_);
    return std::none_of(slots_.begin(), slots_.end(),
                        [](const SlotPtr& s) { return s->contents->state == PlaceContents::State::Unread || (s->cancel && !s->check_only); });
}

bool PresetReader::wait(Clock::time_point until) const {
    std::unique_lock lock(mutex_);
    return idle_.wait_until(lock, until, [this] {
        return stop_ || std::none_of(slots_.begin(), slots_.end(), [](const SlotPtr& s) { return s->cancel && !s->check_only; });
    });
}

std::vector<std::string> PresetReader::find_files(std::string_view wanted) const {
    std::vector<std::shared_ptr<const AssetIndex>> files;
    {
        const std::lock_guard lock(mutex_);
        for (const SlotPtr& s : slots_) {
            if (s->contents->files) files.push_back(s->contents->files);
        }
    }
    std::vector<std::string> out;
    for (const auto& f : files) f->find(wanted, out);
    return out;
}

void PresetReader::publish(const SlotPtr& slot, const std::atomic<bool>& cancel, PlaceContents contents, bool finished) {
    {
        const std::lock_guard lock(mutex_);
        if (cancel || stop_) return;
        if (!finished && slot->contents->files) {
            // 読み直しの途中は、前の結果を出したまま、数だけを進める
            PlaceContents kept = *slot->contents;
            kept.state = PlaceContents::State::Reading;
            kept.found = contents.found;
            contents = std::move(kept);
        }
        slot->contents = std::make_shared<const PlaceContents>(std::move(contents));
        if (finished) slot->cancel.reset();
        ++revision_;
        if (finished) idle_.notify_all();
    }
    if (notify_) notify_();
}

void PresetReader::run(Worker& worker) {
    for (;;) {
        SlotPtr slot;
        std::shared_ptr<std::atomic<bool>> cancel;
        std::shared_ptr<const PlaceContents> before;
        bool check_only = false;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stop_ || !worker.queue.empty(); });
            if (stop_) return;
            std::tie(slot, cancel) = std::move(worker.queue.front());
            worker.queue.pop_front();
            if (*cancel) continue;
            before = slot->contents;
            check_only = slot->check_only;
        }
        using State = PlaceContents::State;
        if (check_only) {
            const bool there = place_exists(slot->source);
            const std::lock_guard lock(mutex_);
            if (*cancel || stop_) continue;
            if (there == (before->state != State::Missing)) {
                slot->cancel.reset();
                continue;
            }
            enqueue(slot, false);  // 戻った・無くなった: 読み直す
            continue;
        }
        PlaceContents result;
        try {
            const std::function<bool(const PlaceContents&)> step = [&](const PlaceContents& so_far) {
                if (*cancel || stop_) return false;
                publish(slot, *cancel, so_far, false);
                return true;
            };
            result = read_place(slot->source, before.get(), step);
        } catch (const std::exception&) {
            result = {};  // メモリが足りないなど
            result.state = State::Missing;
        }
        if (result.state == State::Unread) continue;  // やめた
        publish(slot, *cancel, std::move(result), true);
    }
}

void PresetReader::stop() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
        for (const SlotPtr& s : slots_) {
            if (s->cancel) s->cancel->store(true);
        }
    }
    wake_.notify_all();
    idle_.notify_all();
    for (auto& [volume, worker] : workers_) worker->thread.join();
    const std::lock_guard lock(mutex_);
    workers_.clear();
    slots_.clear();
    stop_ = false;
    ++revision_;
}

}  // namespace scene3d
