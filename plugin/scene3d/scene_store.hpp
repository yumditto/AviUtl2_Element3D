#pragma once
// 3Dシーン プラグイン: シーンファイルの中身を、エディタとメディアオブジェクトで共有する
//
// エディタとメディアオブジェクトは同じ DLL にいるので、エディタが編集中のシーンはファイルを読み直さずに
// メモリのまま渡す (設計たたき台「エディタと本体プラグインの役割分担」)。
// エディタが開いていないシーンはファイルから読み、更新日時か大きさが変わったら読み直す。
// 中身は読み取り専用の写し (shared_ptr<const Scene>) で渡すので、ロックは写しを差し替える間だけ。
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "scene3d/scene.hpp"

namespace scene3d::plugin {

struct SceneDocument {
    std::shared_ptr<const Scene> scene;  // 読めなければ null
    std::uint64_t revision = 0;          // 中身が変わるたびに変わる
    std::wstring error;                  // 読めなかった理由
    std::vector<std::string> warnings;   // 読めたが気になること (UTF-8)
    bool from_editor = false;
};

class SceneStore {
public:
    static SceneStore& instance();

    // path のシーン。エディタが開いていればその中身、無ければファイルから読む
    SceneDocument get(const std::wstring& path);
    // エディタが編集中の中身を置く (ファイルへの保存はエディタが別に行う)
    void publish(const std::wstring& path, std::shared_ptr<const Scene> scene);
    // エディタが閉じた: 次からはファイルから読む
    void release(const std::wstring& path);

private:
    struct Entry {
        SceneDocument doc;
        unsigned long long write_time = 0, size = 0;
        bool stamped = false;
    };
    std::mutex mutex_;
    std::map<std::wstring, Entry> entries_;  // キー = normalize_path_key
    std::uint64_t next_revision_ = 0;
};

}  // namespace scene3d::plugin
