#pragma once
// 3Dシーン エディタ: 視点の絵の下に敷く「プレビューの背景」を描く (M2-66。docs/m3-ui.md の「PR 5」)
//
// 視点の絵は乗算済みαなので、下敷きを先に描き、絵をその上に重ねる (合成は変えない)。
// エディタの視点・見本の小さな絵・見た目のテスト (view_backdrop) が同じ描き方を使う
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <vector>

#include "imgui.h"
#include "scene3d/preview_background.hpp"
#include "text3d/image_mips.hpp"

namespace scene3d::plugin {

// 「画像」の絵。読むのは裏のスレッドで、1 枚だけ持つ
class BackdropImage {
public:
    ~BackdropImage() { reset(); }
    // 出したい画像 (UTF-8 の絶対パス。空なら要らない)。変わっていれば読み始める
    void want(const std::string& path);
    void reload() { wanted_.clear(); }  // 次の want で読み直す (同じファイルを選び直したとき)
    // 読み終えていれば GPU へ送る。画面を描き直す必要があれば true
    bool upload(ID3D11Device* device);
    bool pending() const { return loading_.valid(); }
    void reset();

    bool ready() const { return !levels_.empty(); }
    // 幅 shown (画面の px) で出すときの絵。ImGui は縮めた版を自分では選ばないので、近い大きさの版を渡す
    ImTextureID texture(float shown) const;
    float width() const { return width_; }
    float height() const { return height_; }
    const BackdropTone& tone() const { return tone_; }
    const std::string& error() const { return error_; }  // 読めなかった理由 (UTF-8)

private:
    struct Loaded {
        text3d::Rgba8Image image;
        float width = 0.0f, height = 0.0f;  // 縮める前の大きさ
        BackdropTone tone;
        std::string error;
    };
    static Loaded load(std::string path);
    void start();

    std::string wanted_;   // 出したい画像
    std::string started_;  // 今の loading_ の画像
    std::future<Loaded> loading_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>> levels_;  // 1 段ずつの絵 (大きい順)
    float level_width_ = 0.0f;                                              // levels_ の始めの幅
    float width_ = 0.0f, height_ = 0.0f;
    BackdropTone tone_;
    std::string error_;
};

namespace view_backdrop {

// 四角 mn〜mx に敷く。frame_mn〜frame_mx: グラデーションと画像を合わせる枠 (枠の外は、画像なら灰色、ほかは続き)。
// cell: 市松模様の 1 マス (今の画面の px)。image が無い・まだ読めていなければ灰色
void draw(ImDrawList* dl, ImVec2 mn, ImVec2 mx, ImVec2 frame_mn, ImVec2 frame_mx, const PreviewBackground& background,
          const BackdropImage* image, float cell);
// 敷いたものの明るさ (枠の上の端・下の端)
BackdropTone tone_of(const PreviewBackground& background, const BackdropImage* image);
// 背景の明るさに合わせて、暗い線で描く所と明るい線で描く所に分けて draw を呼ぶ。四角 mn〜mx のうち、
// 出力の枠の上の端 top〜下の端 bottom で明るさが変わる (グラデーションと画像のほかは、どこも同じなので 1 回だけ呼ぶ)
void by_tone(ImDrawList* dl, ImVec2 mn, ImVec2 mx, float top, float bottom, const BackdropTone& tone,
             const std::function<void(bool dark)>& draw);

}  // namespace view_backdrop

}  // namespace scene3d::plugin
