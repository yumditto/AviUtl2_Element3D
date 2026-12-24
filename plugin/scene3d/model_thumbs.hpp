#pragma once
// 3Dシーン エディタ: モデルの一覧の小さな絵 (M2-33。docs/m2-presets.md)
//
// モデルを読んで形を作るのは何百 ms もかかることがあるので裏のスレッドで 1 つずつ行い、描くのはエディタのデバイスで画面のスレッドが行う。
//   - get() は画面を作る間に呼ぶ。できていれば絵、まだなら頼んで「描いている途中」を返す
//   - render_pending() は次のフレームの初めに呼ぶ。形のできたものを時間の許す数だけ描く
// 絵はファイルごとに 1 回だけ描き、形・画像は描いたら放す。
#include <d3d11.h>
#include <wrl/client.h>

#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>

#include "imgui.h"
#include "scene3d/model.hpp"
#include "scene3d/preset_library.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "scene_renderer.hpp"

namespace scene3d::plugin {

class ModelThumbnails {
public:
    struct Thumb {
        ImTextureID tex{};  // まだ・読めなければ 0
        std::string error;  // 読めなかった理由
    };
    ~ModelThumbnails() { reset(); }
    // size: 描く大きさ (px、正方形)
    Thumb get(const StoredPreset& preset, int size) { return request(preset.path, &preset.scene, size); }
    Thumb get(const std::string& model_file, int size) { return request(model_file, nullptr, size); }
    // 形のできた絵を描く (1 つは必ず、あとは budget_ms まで)。画面を描き直す必要があれば true
    bool render_pending(ID3D11Device* device, double budget_ms);
    // まだ描いていない絵がある
    bool pending() const { return waiting_ > 0; }
    // 書き換わった・無くなったファイルの絵を捨てる (一覧を読み直したとき)。画面を作る間には呼ばない
    void refresh();
    // スレッドを止めて全部捨てる (デバイスを作り直すとき・エディタを閉じるとき)
    void reset();

private:
    using Shapes = std::unordered_map<std::string, std::shared_ptr<const BuiltShape>>;
    struct Job {
        std::string key;  // preset.json かモデルのファイルの絶対パス
        Scene scene;      // プリセットの中身 (モデルのファイルなら空)
        bool preset = false;
    };
    struct Done {
        std::string key;
        Scene scene;  // 小さな絵のシーン
        Shapes shapes;
        std::string error;
    };
    struct Entry {
        std::optional<FileStamp> stamp;
        std::string error;
        int size = 0;          // 頼んだ・描いた大きさ
        bool waiting = false;  // 頼んである
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };
    Thumb request(const std::string& key, const Scene* preset, int size);
    bool draw(ID3D11Device* device, const Done& done, Entry& e);
    static Done build(Job job);
    void run();

    std::unordered_map<std::string, Entry> entries_;
    SceneRenderer renderer_;
    bool renderer_used_ = false;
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
