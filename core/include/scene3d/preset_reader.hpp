#pragma once
// 3Dシーン core: プリセットの参照先を裏のスレッドで読む (M2-71。docs/m2-presets.md)
//
// 1 つの参照先 (PresetSource) の中身を、フォルダをたどって一覧の 1 つずつ (PresetItem) にする。読めるもの:
//   質感       … 画像ごと保存したプリセット (preset.json のフォルダ)・前の版の 1 ファイルのプリセット・PBR セットの画像
//   モデル     … 画像ごと保存したプリセット・モデルのファイル (glTF・GLB・OBJ・SVG)
//   環境マップ … 画像ごと保存したプリセット・画像 (HDR・EXR など)
// 種類を足すときは PresetKind と、preset_reader.cpp の表 (kRules) に足す。
//
// PresetReader は、ドライブ (とネットワークの共有) ごとに 1 本のスレッドで読む。つながらない場所があっても、ほかの場所と画面は
// 止まらない。途中までの結果もすぐに見える。画面のスレッドは、できている結果 (contents) を見るだけ。
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/asset_index.hpp"
#include "scene3d/io_thread.hpp"
#include "scene3d/model.hpp"
#include "scene3d/preset_library.hpp"
#include "scene3d/text_search.hpp"

namespace scene3d {

inline constexpr std::size_t kMaxPresetItems = 5000;  // 1 つの種類で一覧に出す数

// 一覧の 1 つ
struct PresetItem {
    enum class Type {
        Stored,  // 画像ごと保存したプリセット (preset.json)
        Single,  // 前の版の、1 つ 1 ファイルの質感のプリセット
        File,    // そのまま置いたファイル (モデル・環境の画像)
        PbrSet,  // PBR セットの画像
    };
    Type type = Type::File;
    // path = 見分ける鍵 (ファイルの絶対パス。PbrSet は「フォルダ\セットの名前」)、name = 画面に出す名前。
    // scene は File なら空。質感なら materials に 1 つだけ (id は空、画像は絶対パス)
    StoredPreset preset;
    std::string file;  // 実際のファイル (PbrSet は画像の 1 枚)
    std::string id;    // 同じ物かを比べる鍵 (path_key(preset.path))
    SearchText search;
    FileStamp stamp;

    const std::string& key() const { return preset.path; }
    const std::string& name() const { return preset.name; }
    // 種類が質感のとき
    const Material& material() const { return preset.scene.materials.front(); }
};
using PresetItemPtr = std::shared_ptr<const PresetItem>;

// 読む場所
struct PresetSource {
    PresetKind kind = PresetKind::Material;
    std::string path;
    bool folder = true;
    int depth = 2;       // 何段下のフォルダまで見るか
    bool usual = false;  // いつもの場所 (無くても「見つからない」にしない)
    std::vector<std::string> single_folders;  // 前の版の 1 ファイルのプリセットだけを読むフォルダ (いつもの場所の一部)
    bool operator==(const PresetSource&) const = default;
};

struct PlaceContents {
    enum class State {
        Unread,
        Reading,  // items は途中まで (読み直しているときは、前の結果のまま)
        Ready,
        Missing,  // 見つからない (外したドライブ・つながらないネットワーク・消したフォルダ)
    };
    State state = State::Unread;
    std::vector<PresetItemPtr> items;     // 読んでいる間は見つけた順、読み終わると名前の順
    std::size_t found = 0;                // 見つけた数 (上限を超えて items に入れなかった分も)
    bool cut = false;                     // フォルダが多すぎて、途中でやめた
    std::vector<std::string> unreadable;  // 読めなかったプリセット (場所: 理由)
    std::string write_error;              // 書けない場所なら、その理由
    std::shared_ptr<const AssetIndex> files;  // 中のファイル (読み終わってから)
};

// 1 つの参照先を読む (このスレッドで)。step: 途中の結果を渡す。false を返したらやめる (結果は捨てる)
PlaceContents read_place(const PresetSource& source, const PlaceContents* before, const std::function<bool(const PlaceContents&)>& step);

// 並べる順 (保存したプリセットは名前の順、そのまま置いたファイルはその後ろにフォルダごと)
bool preset_item_before(const PresetItem& a, const PresetItem& b);
// 保存したプリセット (preset.json) 1 つを読む (このスレッドで)。読めなければ null
PresetItemPtr read_preset_item(PresetKind kind, const std::string& path);
// 名前だけを変えたもの
PresetItemPtr renamed_item(const PresetItem& item, const std::string& name);

// kind の参照先に足せるファイルか (名前だけで決める)
bool is_preset_file_name(PresetKind kind, std::string_view name);

class PresetReader {
public:
    PresetReader() = default;
    PresetReader(const PresetReader&) = delete;
    PresetReader& operator=(const PresetReader&) = delete;
    ~PresetReader() { stop(); }
    // 中身が変わるたびに、読んだスレッドから呼ぶ (set_sources より前に決める)
    void on_change(std::function<void()> notify) { notify_ = std::move(notify); }

    // 読む場所を決める。前と同じ場所の結果は残す
    void set_sources(std::vector<PresetSource> sources);
    // まだ読んでいない場所を読み始める。again: 読んである場所も読み直す
    void read(PresetKind kind, bool again = false);
    void read_all();
    // 見つからなかった場所が戻ったか・読んである場所が無くなったかを調べ、変わっていれば読む
    void check(PresetKind kind);

    // 一覧の 1 つを差し替える (保存・名前の変更・削除をした後、読み直さずにすぐ見せる)。old_key: 無くなった物の鍵、item: 新しい物
    void replace(PresetKind kind, std::string_view path, std::string_view old_key, PresetItemPtr item);

    // 今の結果 (path の場所。無ければ null)
    std::shared_ptr<const PlaceContents> contents(PresetKind kind, std::string_view path) const;
    // contents が変わるたびに増える
    std::uint64_t revision() const { return revision_.load(); }
    bool finished() const;  // どの場所も読み終わっている (見つからなかった場所も)
    // 読んでいる・読むのを待っている場所が無くなるまで待つ。until までに終わらなければ false
    bool wait(std::chrono::steady_clock::time_point until) const;
    // wanted と同じと見なせるファイル (AssetIndex::find)
    std::vector<std::string> find_files(std::string_view wanted) const;

    // 止めて、結果も捨てる
    void stop();

private:
    struct Slot {
        PresetSource source;
        std::shared_ptr<const PlaceContents> contents = std::make_shared<PlaceContents>();
        std::shared_ptr<std::atomic<bool>> cancel;  // 待っている・読んでいる間だけ
        bool check_only = false;
    };
    using SlotPtr = std::shared_ptr<Slot>;
    struct Worker {
        IoThread thread;
        std::deque<std::pair<SlotPtr, std::shared_ptr<std::atomic<bool>>>> queue;
    };
    void enqueue(const SlotPtr& slot, bool check_only);  // mutex_ を持って呼ぶ
    void run(Worker& worker);
    void publish(const SlotPtr& slot, const std::atomic<bool>& cancel, PlaceContents contents, bool finished);

    std::function<void()> notify_;
    std::atomic<std::uint64_t> revision_{0};
    std::atomic<bool> stop_{false};
    mutable std::mutex mutex_;
    mutable std::condition_variable wake_, idle_;
    std::vector<SlotPtr> slots_;
    std::map<std::string, std::unique_ptr<Worker>> workers_;  // ドライブ・共有ごと
};

}  // namespace scene3d
