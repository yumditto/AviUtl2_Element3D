#pragma once
// 3Dシーン エディタ: プリセットの一覧の小さな絵 (環境マップ・モデル・参照先の質感。M1-5b・M2-33・M2-71。docs/m2-presets.md)
//
// ファイルを読む・縮める・形を作るのは何百 ms もかかることがあるので、裏のスレッドで行う。モデルと質感は、描くのだけを
// エディタのデバイスで画面のスレッドが行う。できた絵はファイルにも残し (scene3d/thumb_cache.hpp)、次からはそれを読むだけ。
//   - environment()・model()・material() は、見えているマスだけが画面を作る間に呼ぶ。今ある絵を返し、無ければ・変わっていれば頼む
//   - update() は次のフレームの初めに呼ぶ。できた絵を GPU へ送り、形のできたものを時間の許す数だけ描く
// 呼ばれなくなった頼みは取り下げ、GPU の絵は最近見えていたものだけを持つ。
#include <d3d11.h>
#include <wrl/client.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"
#include "scene3d/io_thread.hpp"
#include "scene3d/preset_library.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "scene_renderer.hpp"
#include "text3d/environment.hpp"
#include "text3d/image_mips.hpp"

namespace scene3d::plugin {

class PresetThumbnails {
public:
    struct Thumb {
        ImTextureID tex{};  // まだ・読めなければ 0
        std::string error;  // 読めなかった理由
    };
    // workers: 裏のスレッドの数
    explicit PresetThumbnails(int workers = 1);
    ~PresetThumbnails() { reset(); }
    PresetThumbnails(const PresetThumbnails&) = delete;
    PresetThumbnails& operator=(const PresetThumbnails&) = delete;

    // 環境: 用意された景色・画像 (絶対パス)・保存したプリセット (大気の太陽・空気と、色の調節も入れる。path: 画像。画像でなければ空)
    Thumb environment(text3d::EnvPreset preset);
    Thumb environment(const std::string& path);
    Thumb environment(const Environment& environment, const std::string& path);
    // モデル: 保存したプリセット・ファイル。size: 描く大きさ (px、正方形)
    Thumb model(const StoredPreset& preset, int size);
    Thumb model(const std::string& file, int size);
    // 質感: preview = make_material_preview_scene の結果 (画像は絶対パス)。glyphs: プレビューの文字の形に使う (null なら文字なし)
    struct MaterialLook {
        int size = 0;
        int texture_size = 512;  // 質感の画像を、縦横がこれ以下になるまで縮めて使う
        bool keep = true;        // ファイルに残す
        GlyphSourceFactory* glyphs = nullptr;
    };
    Thumb material(const std::string& slot, const Scene& preview, const MaterialLook& look);

    // できた絵を GPU へ送り、頼まれた絵を描く (1 つは必ず、あとは budget_ms まで)。画面を描き直す必要があれば true
    bool update(ID3D11Device* device, double budget_ms);
    // まだできていない絵がある
    bool pending() const { return waiting_ > 0 || !readbacks_.empty() || crystal_wait_; }
    // 一覧を読み直した: 次に出すとき、元のファイルが変わっていないかを裏で確かめる (今の絵は出したまま)
    void recheck();
    // 値を動かしている間は、今ある絵のまま頼み直さない
    void hold(bool on) { hold_ = on; }
    // スレッドを止めて全部捨てる (デバイスを作り直すとき・エディタを閉じるとき)
    void reset();

private:
    using Shapes = std::unordered_map<std::string, std::shared_ptr<const BuiltShape>>;
    using Textures = std::map<std::string, std::shared_ptr<const text3d::win::TextureRequest>>;
    enum class Kind { Environment, Model, ModelPreset, Material };
    struct Job {
        Kind kind = Kind::Environment;
        std::string slot;   // 絵の持ち主
        std::string want;   // 絵を決める値 (元のファイルの更新日時などは入れない)
        std::string have;   // 今ある絵の鍵 (want に、元のファイルの更新日時・大きさを足したもの)
        std::string path;   // 環境の画像・モデルのファイル
        Scene scene;        // プリセットの中身・質感のプレビュー (環境なら environment だけ)
        int size = 0, texture_size = 0;
        bool keep = true;
        GlyphSourceFactory* glyphs = nullptr;
        // ファイルに残す絵 (描いた後)。空でなければ、残すだけの仕事
        text3d::Rgba8Image store;
    };
    // 描くもの
    struct Picture {
        Scene scene;
        Shapes shapes;
        Textures textures;
        bool keep = true;
        bool material = false;
    };
    struct Done {
        std::string slot, want, key, error;
        bool same = false;           // 今ある絵のままでよい
        text3d::Rgba8Image image;    // できた絵 (空なら picture を描く)
        std::shared_ptr<Picture> picture;
    };
    struct Entry {
        std::string want, key;
        std::string error;
        int size = 0;
        bool waiting = false;  // 頼んである
        bool check = false;    // 次に出すとき、確かめ直す
        std::uint64_t used = 0;
        std::shared_ptr<Picture> crystal;  // クリスタルのシェーダができたら描き直す (それまでは表面だけの絵)
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };
    struct Readback {
        std::string key;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    };
    struct Builders;

    Thumb request(Job job);
    void enqueue(Job job);
    void run();
    static std::string stamped_key(const Job& job);
    static void make(Job& job, Builders& builders, Done& out);
    bool draw(ID3D11Device* device, const Picture& picture, Entry& e, bool& crystal_pending);
    void read_back(ID3D11Device* device);
    void drop_unseen();
    void trim();

    std::unordered_map<std::string, Entry> entries_;
    std::deque<Readback> readbacks_;
    SceneRenderer renderer_;
    bool renderer_used_ = false, crystal_wait_ = false, hold_ = false;
    int waiting_ = 0;
    std::uint64_t frame_ = 1;
    int workers_;
    std::vector<std::unique_ptr<IoThread>> threads_;
    std::atomic<bool> stop_{false};
    // ここから下は mutex_ で守る
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Done> done_;
    std::size_t pictures_ = 0;  // 描くのを待つ形の数
};

}  // namespace scene3d::plugin
