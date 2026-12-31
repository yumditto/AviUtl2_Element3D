#pragma once
// 3Dシーン core: 形づくりを裏のスレッドで行う (エディタ用)
//
// 形の作り直しは 1 回 100ms 前後かかることがある (S0 の計測)。エディタの画面のスレッドで作ると、その間
// 画面が固まるので、裏のスレッドで作り、出来上がったら on_ready で知らせる。画面は出来上がるまで前の形を描く。
//   - 頼みは「最新の 1 つ」だけ持つ。作っている途中で新しい頼みが来たら、今のオブジェクトを作り終えた所で
//     新しい頼みに移る (古い値の形を作り続けない)
//   - ドラッグ中 (interacting) は、形が変わったオブジェクトだけ粗い形で作る。形が変わっていない (本番の形が
//     もうある) オブジェクトはそのまま使う。離したら本番の形を作る
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "scene3d/shape.hpp"

namespace scene3d {

class ShapeWorker {
public:
    // factory・heights (高さの画像。null 可) は裏のスレッドから呼ぶ。on_ready は形が 1 つ出来るたびに裏のスレッドから呼ぶ (null 可)
    ShapeWorker(GlyphSourceFactory& factory, SharedShapeCache* shared, std::function<void()> on_ready,
                HeightImageSource* heights = nullptr);
    ~ShapeWorker();
    ShapeWorker(const ShapeWorker&) = delete;
    ShapeWorker& operator=(const ShapeWorker&) = delete;

    // scene の文字・図形・モデルの形を頼む (前の頼みは捨てる)。project_file: モデルのファイルを探す基準 (UTF-8)
    void request(const Scene& scene, bool interacting, const std::string& project_file = {});
    // object の最新の形 (粗い形のことも、少し古い値の形のこともある)。まだ無ければ null。
    // くり抜き・合体に入っている形は、組み合わせた後の残った面 (S6-6・M2-46)
    std::shared_ptr<const BuiltShape> shape(const std::string& object_id) const;
    // くり抜き・合体の最新の結果 (エディタの表示用)。root_id: グループか、くり抜き・合体の段のある形 (一番外のもの)。まだ無ければ null
    std::shared_ptr<const BooleanShapes> boolean(const std::string& root_id) const;
    // 頼まれた形をすべて作り終えている
    bool idle() const;
    // 作り終えるまで待つ (テスト用)
    void wait_idle();
    // 長くて most まで待つ。作り終えたら true
    bool wait_idle(std::chrono::milliseconds most);

    // 統計 (ログ用)。作った回数と、最後に作った形の時間
    int built_count() const;
    double last_build_ms() const;

private:
    struct Request {
        std::vector<Object> objects;  // 形を持つオブジェクトだけ
        std::vector<Object> groups;   // くり抜き・合体のグループ (S6-6。見えるものだけ)
        std::vector<std::string> stacks;  // くり抜き・合体の段のある形のうち、一番外のもの (M2-46。見えるものだけ)
        std::vector<Material> materials;  // 高さの画像で形を彫る質感 (M2-29) があるときだけ、全部の質感
        bool interacting = false;
        std::string project_file;
        std::uint64_t serial = 0;
    };
    void run();

    GlyphSourceFactory& factory_;
    std::function<void()> on_ready_;
    ShapeBuilder builder_;  // 裏のスレッドだけが触る
    SharedShapeCache* shared_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable done_;
    bool stop_ = false;
    bool has_request_ = false;
    bool working_ = false;
    Request pending_;
    std::uint64_t serial_ = 0;
    std::map<std::string, std::shared_ptr<const BuiltShape>> shapes_;
    std::map<std::string, std::shared_ptr<const BooleanShapes>> booleans_;
    int built_count_ = 0;
    double last_build_ms_ = 0.0;
    std::thread thread_;
};

}  // namespace scene3d
