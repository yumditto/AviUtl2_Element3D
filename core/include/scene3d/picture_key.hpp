#pragma once
// 3Dシーン core: 先読みの鍵 (M2-76。docs/m3-operation.md の「PR 4」)
//
// 再生で描いた視点の絵をメモリに残し、次の周はそれを出す。「残した絵が、今描くはずの絵と同じか」を、絵を決める値の全部から
// 作った 128 ビットの鍵で比べる。鍵が抜けていると古い絵が出るので、値を足した人が必ず気付くように、構造体ごとに
// 全部のメンバーを並べて書く (picture_key.cpp。メンバーを足すとコンパイルが通らなくなる)。
//   - 時間は入れない。その時間の値 (evaluate の後) から作るので、値が同じコマは 1 枚の絵を共有し、キーを直しても値の
//     変わらないコマは残る
//   - 名前・ロック・キーそのもの・コントロールなど、絵に出ない値は入れない
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "scene3d/animation.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/view_frame.hpp"

namespace scene3d {

struct Solo;      // solo.hpp
struct TextLook;  // text_look.hpp

struct PictureKey {
    std::uint64_t a = 0;
    std::uint64_t b = 0;
    bool operator==(const PictureKey&) const = default;
};
struct PictureKeyHash {
    std::size_t operator()(const PictureKey& k) const { return static_cast<std::size_t>(k.a ^ (k.b >> 1)); }
};

// 値を順に混ぜて 128 ビットにする (MurmurHash3 x64 128 の混ぜ方)。並びも値の種類も呼ぶ側が決めるので、可変長のものは長さも入れる
class KeyHash {
public:
    void word(std::uint64_t v);
    void text(std::string_view s);  // 長さと中身
    PictureKey result() const;

private:
    void block(std::uint64_t k1, std::uint64_t k2);
    std::uint64_t h1_ = 0x9e3779b97f4a7c15ull, h2_ = 0xc2b2ae3d27d4eb4full;
    std::uint64_t first_ = 0;    // まだ混ぜていない 1 つめ
    std::uint64_t count_ = 0;    // 入れた数
};

// 視点の絵 1 枚を決めるもの。scene は描くための写し (evaluate・ダイアログの文字・ソロの印まで入ったもの)
struct PictureInput {
    const Scene* scene = nullptr;
    const Camera* camera = nullptr;  // 見るカメラ (ワールドの値)
    int width = 0, height = 0;       // 描く絵の大きさ (px)
    PixelRect frame;                 // 絵の中の出力の枠 (px)
    bool framed = false;             // 枠を出している
    bool uv_checker = false;
    bool moving = false;             // 再生・操作の間の軽い描き方
    bool with_depth = false;         // グリッドを物で隠すための奥行きも一緒に残す
    RenderQuality quality;           // 描くときの品質 (エディタが直した後)
    PictureKey outside;              // シーンの外のもの (画像・モデルのファイルの更新日時、フォント。outside_key)
};
PictureKey picture_key(const PictureInput& input);

// 再生で出す絵の全部の元: 時間を決めれば、これだけから PictureInput が決まる (M2-78)。
// 鍵が前と同じなら、前に作ったコマごとの picture_key をそのまま使える (コマの数だけ作り直さなくて済む)
struct PictureSource {
    const Scene* scene = nullptr;    // 編集中のシーン (キーも入ったもの)
    const TextLook* look = nullptr;  // ダイアログの文字。まだ届いていなければ null
    Vec3 text_pivot;                 // その位置が前提にしているピボット
    struct TextTime {
        TimeMode mode = TimeMode::Elapsed;
        double offset = 0.0, speed = 100.0, total = 0.0, now = 0.0;  // now: 本体のカーソルの、オブジェクトの時間
    };
    std::optional<TextTime> text_time;  // ダイアログの文字アニメを、エディタの時間で決め直すとき
    std::span<const float> controls;    // 本体のコントロールの値
    const Camera* camera = nullptr;     // どの時間でも同じカメラで見るとき (エディットカメラ・本体のカメラ)。null なら、その時間の描画カメラ
    bool host_camera = false;           // それが本体のカメラ (場所と画角だけを使い、ほかは描画カメラのまま)
    const Solo* solo = nullptr;
    double fps = 60.0;  // コマの番号から時間を決める
    int width = 0, height = 0;
    PixelRect frame;
    bool framed = false, uv_checker = false, with_depth = false;
    PictureKey outside;
};
PictureKey source_key(const PictureSource& source);

// 形 (ShapeWorker) を決める値だけの鍵。前に頼んだときと同じなら、形は頼み直さなくてよい。
// 動かすだけ・色を変えるだけのキーでは変わらない (くり抜き・合体に入っている形は場所や表示も、高さの画像で彫る質感はその値も入れる)
PictureKey shape_key(const Scene& scene, const PictureKey& outside);

// シーンが使う外部ファイルの今の状態 (無いファイルは found = false)
struct OutsideFile {
    std::string path;
    bool found = false;
    std::uint64_t write_time = 0;
    std::uint64_t size = 0;
};
// fonts: 使えるフォントが変わるたびに増える番号
PictureKey outside_key(std::span<const OutsideFile> files, std::string_view project_file, std::uint64_t fonts);

}  // namespace scene3d
