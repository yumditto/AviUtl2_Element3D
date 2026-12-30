#pragma once
// 3Dシーン core: 止まるかもしれない読み書き (ネットワーク・外した USB) をする裏のスレッド (M2-71)
//
// つながらないネットワークの場所を開くと、OS の中で何十秒も待つことがある。画面のスレッドはこのスレッドを待たない。
// 終わるとき (プラグインを閉じるとき) は、待っている読み書きを OS にやめさせながら待つ (やめさせ方はプラグイン側が渡す)。
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace scene3d {

struct IoHooks {
    void* (*enter)() = nullptr;             // 始まったスレッドの中で呼ぶ。返した物を下の 2 つに渡す
    void (*interrupt)(void*) = nullptr;     // そのスレッドが待っている読み書きをやめさせる (ほかのスレッドから呼ぶ)
    void (*leave)(void*) = nullptr;         // 終わったスレッドの後片付け
    // フォルダに書けるか (何も書かずに調べる)。書けなければ理由、書けるなら空
    std::string (*write_error)(const std::string& folder) = nullptr;
};
// 起動のとき (スレッドを作る前) に 1 回だけ決める
void set_io_hooks(const IoHooks& hooks);
const IoHooks& io_hooks();

class IoThread {
public:
    IoThread() = default;
    IoThread(const IoThread&) = delete;
    IoThread& operator=(const IoThread&) = delete;
    ~IoThread() { join(); }
    void start(std::function<void()> body);
    bool started() const { return thread_.joinable(); }
    // body が終わるまで待つ。body は、読み書きが失敗したら自分の「止める」の印を見て戻ること (印は呼ぶ前に立てる)
    void join();

private:
    struct State;
    std::shared_ptr<State> state_;
    std::thread thread_;
};

}  // namespace scene3d
