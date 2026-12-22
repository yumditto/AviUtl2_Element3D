#pragma once
// 3Dシーン エディタ: 環境の画像 (HDRI) と種類の小さな絵 (M1-5b。docs/m1-material-design.md 4.9)
//
// HDRI は 1 枚読むのに数百 ms かかることがあるので、裏のスレッドで 1 枚ずつ読んで縮め、できたものから画面に出す。
//   - get() は画面を作る間に呼ぶ。できていれば絵、まだなら頼んで「読み込み中」を返す
//   - upload() は次のフレームの初めに呼ぶ。できた絵を GPU へ送る
#include <d3d11.h>
#include <wrl/client.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "imgui.h"
#include "text3d/environment.hpp"
#include "text3d/image_mips.hpp"

namespace scene3d::plugin {

inline constexpr int kEnvironmentThumbWidth = 256;  // 絵の横 (縦は半分)

class EnvironmentThumbnails {
public:
    struct Thumb {
        ImTextureID tex{};    // まだ・読めなければ 0
        std::wstring error;   // 読めなかった理由
    };
    ~EnvironmentThumbnails() { reset(); }
    Thumb get(const std::wstring& path);
    Thumb get(text3d::EnvPreset preset);
    // 次の get() で読み直す (ファイルが直された・選び直されたとき)。画面を作る間には呼ばない (使っている絵が消える)
    void forget(const std::wstring& path) { entries_.erase(path); }
    // できた絵を GPU へ送る。画面を描き直す必要があれば true
    bool upload(ID3D11Device* device);
    // まだ読んでいる絵がある
    bool pending() const { return waiting_ > 0; }
    // スレッドを止めて全部捨てる (デバイスを作り直すとき・エディタを閉じるとき)
    void reset();

private:
    struct Job {
        std::wstring key;  // パス。種類は「preset:<番号>」
        int preset = -1;
    };
    struct Done {
        std::wstring key;
        text3d::Rgba8Image image;
        std::wstring error;
    };
    struct Entry {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        std::wstring error;
    };
    Thumb request(Job job);
    void run();

    std::unordered_map<std::wstring, Entry> entries_;
    int waiting_ = 0;
    // ここから下は mutex_ で守る
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Done> done_;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace scene3d::plugin
