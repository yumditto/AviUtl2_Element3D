#pragma once
// 見た目のテスト: 描いて基準画像と比べる代表的なシーン (S4 の WARP 画像比較。docs/s4-warp.md)
//
// windows.h に頼らない (core だけで作る)。シーンは本体のメディアオブジェクトと同じ道 (ダイアログの文字は
// compose_text_scene、キーは evaluate_frame) で作り、描くだけの状態にして返す。
#include <optional>
#include <string>
#include <vector>

#include "scene3d/preview_background.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/view_frame.hpp"

namespace scene3d::render_test {

// 比べ方の許容差。画素の差 = RGB の 3 つの差 (0〜255) の一番大きいもの
struct Tolerance {
    int pixel = 6;             // この差を超えた画素を「違う画素」と数える
    double fraction = 0.001;   // 違う画素がこの割合 (全画素に対する) を超えたら失敗
    double mean = 0.5;         // 差の平均 (全画素・全チャンネル) がこれを超えたら失敗 (全体が少し変わった)
};

struct TestScene {
    std::string name;   // 基準画像のファイル名 (name.png)
    std::string about;  // 何を確かめるか (結果の表に出す)
    Scene scene;        // 描く瞬間のシーン (文字を入れ、キーを決めた後)
    RenderQuality quality;
    Tolerance tolerance;
    bool uv_checker = false;  // 質感の代わりに UV の市松模様で描く (M1-4)
    bool view_grid = false;  // 描いた後にエディタの視点のグリッドを重ねる (12/22。物の奥の線が隠れるか)
    bool kept = false;       // 先読みと同じく、残して戻した絵を使う (M2-76。直接描いた絵と同じ画素かも確かめる)
    bool kept_half = false;  // kept のとき: 縦横半分に描いた絵を残し、広げて戻す (M2-78。直接描いた絵とずれていないかも確かめる)
    PixelRect frame;  // 出力の枠 (M2-66。大きさが 0 なら絵の全体が出力)
    int text_effects = -1;  // 文字の質感の効果の組の数 (M2-79)。0 以上なら、描いた結果がこの数でなければ失敗にする
    std::optional<Scene> same;  // もう 1 つの作り方の場面 (M2-80)。描いた絵が scene の絵と許容差の中で同じでなければ失敗にする
    std::optional<PreviewBackground> background;  // 絵の下に敷くプレビューの背景 (M2-66。グラデーションと画像は frame に合わせる)
};

// 描く大きさ (シーンの基準は 1920x1080。エディタの小さな表示と同じく縮めて描く)
inline constexpr int kImageWidth = 480;
inline constexpr int kImageHeight = 270;

// assets_dir: モデルのファイルのフォルダ (UTF-8)
std::vector<TestScene> make_test_scenes(const std::string& assets_dir);

}  // namespace scene3d::render_test
