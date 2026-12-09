#pragma once
// 3Dシーン プラグイン: エディタがドラッグ中に本体へ送る途中のシーン
//
// シーン (カメラ・環境・効果など) はメディアオブジェクトの見えない項目「シーンデータ」に入れる
// (シーンファイルを作る手間をなくすため。12/09 ゆむさんの方針)。エディタは操作を確定したときにその項目を書き換える。
// ドラッグ中 (「ドラッグ中も本体に反映」) は項目を書き換えず (本体の Undo が細かく積まれないように)、
// ここに置いた途中のシーンをメディアオブジェクトがメモリのまま読む。
// 中身は読み取り専用の写し (shared_ptr<const Scene>) で渡すので、ロックは写しを差し替える間だけ。
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>

#include "scene3d/scene.hpp"

namespace scene3d::plugin {

struct LiveScene {
    std::shared_ptr<const Scene> scene;  // 無ければ null (項目の中身を使う)
    std::uint64_t revision = 0;
};

class SceneStore {
public:
    static SceneStore& instance();

    LiveScene get(const void* object);
    void publish(const void* object, std::shared_ptr<const Scene> scene);
    // 確定した (項目を書き換えた)・エディタが離れた: 次からは項目の中身を使う
    void release(const void* object);

private:
    std::mutex mutex_;
    std::map<const void*, LiveScene> entries_;
    std::uint64_t next_revision_ = 0;
};

}  // namespace scene3d::plugin
