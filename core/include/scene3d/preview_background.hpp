#pragma once
// 3Dシーン core: プレビューの背景 (M2-66。docs/m3-ui.md の「PR 5」)
//
// エディタの視点の、何も無い所に敷くもの。プレビューだけのもので、シーンにも出力にも入れない (エディタの設定に残す)。
// 色はどれも画面の色 (sRGB) の 0xRRGGBB
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace scene3d {

enum class PreviewBackgroundKind { Gray, Checker, Black, White, Color, Gradient, Image };
inline constexpr int kPreviewBackgroundKinds = 7;
// 画像を出力の枠にどう合わせるか: 全部が入る・枠を全部覆う・縦横を別々に伸ばす
enum class ImageFit { Contain, Cover, Stretch };
inline constexpr int kImageFits = 3;

inline constexpr std::size_t kRecentColors = 8;

struct PreviewBackground {
    PreviewBackgroundKind kind = PreviewBackgroundKind::Gray;
    std::uint32_t color = 0x2E6F4E;               // 「色」
    std::vector<std::uint32_t> recent_colors;     // 「色」で最近使った色 (新しい順、最大 kRecentColors)
    std::uint32_t gradient_top = 0x8FA6BF;        // 「グラデーション」
    std::uint32_t gradient_bottom = 0x23272E;
    std::string image;                            // 「画像」のファイル (絶対パス、UTF-8)
    ImageFit fit = ImageFit::Contain;
    bool operator==(const PreviewBackground&) const = default;
};

// 色を「最近使った色」の先頭へ入れる (同じ色は 1 つ。多すぎれば古いものから消す)
void remember_color(std::vector<std::uint32_t>& recent, std::uint32_t color);

// 「プレビューの背景の切り替え」で次に敷くもの (画面に並ぶ順。画像を選んでいなければ「画像」は飛ばす)
PreviewBackgroundKind next_background(const PreviewBackground& now);

// 見た目の明るさ (0 = 黒〜1 = 白)
float shown_brightness(std::uint32_t color);

// 敷いたものの明るさ。上に重ねる線と文字の色を、暗い線と明るい線から選ぶのに使う
struct BackdropTone {
    float top = 0.2f;     // 枠の上の端
    float bottom = 0.2f;  // 枠の下の端
};
// 高さ at (0 = 枠の上の端〜1 = 下の端。外は端と同じ) で、暗い線を使うか
bool dark_line_at(const BackdropTone& tone, float at);
// 暗い線と明るい線が入れ替わる高さ (0〜1)。入れ替わらなければ nullopt
std::optional<float> tone_switch(const BackdropTone& tone);
// over (明るさ) を濃さ opacity (0〜1) で重ねた後の明るさ
BackdropTone cover_tone(const BackdropTone& tone, float over, float opacity);

// 画像を敷く所 (枠の左上から px) と、画像の使う範囲 (0〜1)
struct ImagePlacement {
    float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
    float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
};
ImagePlacement place_image(float frame_width, float frame_height, float image_width, float image_height, ImageFit fit);

}  // namespace scene3d
