#pragma once
// 3Dテキスト コア: 文字の影 (ドロップシャドウ)
//
// 描いた画像の不透明度 (α) を、指定の向きと距離だけずらし、ぼかして、文字の後ろに色を付けて重ねる。
// 遊技文字でよく使う、文字の右下に落ちる濃い影。
//   1. 縮小: α を 1/2 に縮める (2×2 の平均)                         → shadow_downsample
//   2. ぼかし: 横・縦に分けたガウスぼかし (σ = ぼかし / 4、1/2 の画素)    → shadow_blur
//   3. 重ねる: トーンマップ・ガンマの後の色 (乗算済みα) の後ろに 影の色 × 濃さ × α を置く
//      ぼかしが 1px 未満なら、縮小せず元の α をずらして読む (くっきりした影)
// ずらした先が画像の外なら α は 0。ブルームのにじみは影を落とさない (ブルームの前の α を使う)。
//
// B方式のシェーダ (bloom.hlsl の psshadowdown / psshadowblur、post.hlsl) はここの式を写したもの。
#include "text3d/bloom.hpp"
#include "text3d/math.hpp"

namespace text3d {

struct DropShadowParams {
    float opacity = 0.0f;         // 濃さ (0〜1)。0 なら影なし
    Vec3 color{0.0f, 0.0f, 0.0f};  // 影の色 (表示の色 = sRGB の 0〜1。トーンマップの後に重ねる)
    float distance = 12.0f;       // ずらす距離 (出力の px)
    float angle_deg = 45.0f;      // ずらす向き。0 = 右、90 = 下 (画面の時計回り)
    float blur = 8.0f;            // ぼかし (出力の px)。0 でくっきり
};

inline constexpr int kMaxShadowTaps = 64;  // ぼかしの片側のタップ数の上限 (1/2 の画素)

// ずらす量 (出力の px、y 下)
Vec2f drop_shadow_offset(const DropShadowParams& p);
// ぼかしのガウスの σ (1/2 の大きさの画素)。0 ならくっきり (縮小しない)
float drop_shadow_sigma(const DropShadowParams& p);
// ガウスの片側のタップ数 (ceil(3σ)、kMaxShadowTaps まで)
int drop_shadow_taps(float sigma);

// α を 1/2 に縮める (x に入れる)。大きさは bloom_level_size(幅, 0)
HdrImage shadow_downsample(const HdrImage& hdr);
// x を dir (1,0) か (0,1) の向きにガウスでぼかす。端は止める (LINEAR + CLAMP)
HdrImage shadow_blur(const HdrImage& src, Vec2f dir, float sigma);
// 影の元 (1/2 の大きさ、ぼかし済み)。影なし・くっきりなら空
HdrImage compute_drop_shadow_mask(const HdrImage& hdr, const DropShadowParams& p);

// 画素 (x, y) (出力の画素の番号) に落ちる影の濃さ (0〜1、濃さを掛けた後)。
// hdr はブルームの前の画像、mask は compute_drop_shadow_mask の結果。scale は hdr の画素 / 出力の px (試し描きの縮小用、普通は 1)
float drop_shadow_alpha(const HdrImage& hdr, const HdrImage& mask, const DropShadowParams& p, int x, int y, float scale = 1.0f);

// 表示の色 (乗算済みα) の後ろに影を置く
Vec4 drop_shadow_composite(Vec4 display, Vec3 color, float shadow);

}  // namespace text3d
