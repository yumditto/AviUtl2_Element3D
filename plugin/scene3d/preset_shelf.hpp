#pragma once
// 3Dシーン エディタ: プリセットの一覧 (種類ごとに 1 つ。M2-71。docs/m2-presets.md)
//
// 読むのは preset_hub の PresetReader (裏)。ここは、画面のスレッドで使う「今の一覧」と、保存・名前の変更・削除。
// ファイルの操作は、つながらない場所で画面が止まらないように BackgroundTasks で行い、終わってから一覧に入れる。
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "scene3d/io_thread.hpp"
#include "scene3d/preset_groups.hpp"
#include "scene3d/preset_places.hpp"
#include "scene3d/preset_reader.hpp"

namespace scene3d::plugin {

// 裏のスレッド 1 本で、頼んだ順に行う仕事
class BackgroundTasks {
public:
    using After = std::function<void()>;
    using Work = std::function<After()>;  // 裏で行う。返した物は、終わってから画面のスレッドで (finish の中で) 呼ぶ
    BackgroundTasks() = default;
    BackgroundTasks(const BackgroundTasks&) = delete;
    BackgroundTasks& operator=(const BackgroundTasks&) = delete;
    ~BackgroundTasks() { stop(); }
    // 1 つ終わるたびに呼ぶ物 (裏のスレッドから)
    void on_done(std::function<void()> wake) { wake_ui_ = std::move(wake); }
    void run(Work work);
    void finish();
    // 残りの仕事を kStopWait まで待ってから止める (途中の保存を捨てないように)
    void stop();

private:
    void loop();
    std::function<void()> wake_ui_;
    IoThread thread_;
    std::mutex mutex_;
    std::condition_variable wake_, idle_;
    std::deque<Work> work_;
    std::deque<After> done_;
    bool busy_ = false, stop_ = false;
};

class PresetShelf {
public:
    explicit PresetShelf(PresetKind kind) : kind_(kind) {}
    PresetKind kind() const { return kind_; }

    // 参照先 (エディタの設定)
    void set_places(const PresetPlaces& places);
    // まだ読んでいない参照先を裏で読み始める (1 つでも使うとき。何度呼んでもよい)
    void open();
    // 一覧を並べている間、毎フレーム呼ぶ (frame: 画面のフレームの番号)。出し直したときは、フォルダに足したファイルも出るように
    // 読み直して true
    bool show(int frame);
    bool shown_in(int frame) const { return shown_ == frame; }
    bool used() const { return opened_; }

    // 読んだ結果・参照先が変わっていれば、一覧を作り直す。画面のフレームの始めと、ファイルの操作が終わったときだけに呼ぶ
    // (並べている途中に一覧が変わらないように、下の関数は作り直さない)
    void sync();
    // 今の一覧 (次の sync まで有効)
    const PresetGroups& groups() const { return groups_; }
    // query と only で絞ったもの
    const PresetGroups& filtered();
    std::string query;  // 名前の検索
    std::string only;   // この参照先だけ (空なら全部)
    // groups が変わるたびに増える
    std::uint64_t version() const { return version_; }

    PresetItemPtr find(std::string_view key) const;
    // 名前の変更と削除ができない理由 (できれば空)
    std::string locked(const PresetItem& item) const;
    // 新しいプリセットの保存先を、画面に出す名前にしたもの
    std::string save_place_name() const;
    bool save_place_on() const;

    // 裏で行い、終わってから done を画面のスレッドで呼ぶ
    using Saved = std::function<void(const PresetSaveResult& result, const PresetItemPtr& item)>;
    void save(BackgroundTasks& tasks, std::string name, Scene scene, std::string project_file, Saved done);
    // key: 新しい鍵 (1 つ 1 ファイルのプリセットは、ファイルの名前も変わる)。できなければ空
    void rename(BackgroundTasks& tasks, const PresetItemPtr& item, const std::string& name, std::function<void(const std::string& key)> done);
    // ごみ箱へ移す (画像ごと)
    void remove(BackgroundTasks& tasks, const PresetItemPtr& item, std::function<void(bool ok)> done);

private:
    struct Found {
        std::size_t group = 0;
        PresetItemPtr item;
    };
    std::optional<std::vector<std::string>> taken_names(const std::string& folder, const PresetItem* skip) const;
    std::string group_path(const PresetItem& item) const;

    PresetKind kind_;
    PresetPlaces places_;
    bool opened_ = false, stale_ = true;
    int shown_ = -1;
    std::chrono::steady_clock::time_point read_at_{};
    std::uint64_t revision_ = 0, version_ = 0;
    PresetGroups groups_;
    std::unordered_map<std::string_view, Found> index_;  // PresetItem::id から
    std::unordered_set<std::string> told_;  // ログに書いた、読めないプリセット
    PresetGroups filtered_;
    std::string filtered_query_, filtered_only_;
    std::uint64_t filtered_version_ = ~std::uint64_t{0};
};

// プリセットのフォルダ (画像ごと保存したもの)。1 つ 1 ファイルのもの・そのまま置いたファイルなら空
std::string preset_directory(const PresetItem& item);

}  // namespace scene3d::plugin
