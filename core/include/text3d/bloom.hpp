#pragma once
// 3Dテキスト コア: ブルーム (明るい所が周りににじむ光)
//
// HDR (リニア、露出をかけた後、乗算済みα) の画像から、しきい値より明るい所を抜き出し、
// 半分ずつ縮小しながらぼかしてから、拡大しながら重ねて元の画像に足す (デュアルフィルタ方式)。
//   1. 抜き出し: 全体を 1/2 に縮小しながら、なめらかなしきい値 (bloom_prefilter) をかける → down[0]
//   2. 縮小: down[i] = 縮小 (down[i-1])                 (i = 1 … N-1)
//   3. 拡大: up[N-1] = down[N-1]、up[i] = lerp(down[i], 拡大 (up[i+1]), scatter)
//   4. 合成: 元の画素 + up[0] (双線形で引き伸ばす) × intensity (bloom_composite)
// 縮小の段の数は画像の短い辺から決めるので、解像度が違っても画像に対する広がりはほぼ同じになる。
//
// B方式のシェーダ (plugin/bcommon/shaders/bloom.hlsl、post.hlsl) はここの式を写したもの。
// CPU の試し描き (tools/preview) と単体テストはこの実装を使うので、式を変えるときは両方を揃える。
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/math.hpp"

namespace text3d {

struct Vec2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct BloomParams {
    float intensity = 0.0f;  // にじみの強さ。0 ならブルームなし
    float threshold = 1.0f;  // これより明るい (RGB の最大がこれを超える) 所がにじむ。HDR の値 (1 = 白)
    float knee = 0.5f;       // しきい値の前後をなめらかにする幅 (しきい値に対する割合, 0〜1)
    float scatter = 0.7f;    // 0〜1。大きいほど遠くまで広がる
    int max_levels = 8;      // 縮小の段の数の上限
};

// 乗算済みαの HDR 画像 (リニア)。左上から行ごと
struct HdrImage {
    int width = 0;
    int height = 0;
    std::vector<Vec4> pixels;

    HdrImage() = default;
    HdrImage(int w, int h) : width(w), height(h), pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)) {}
    Vec4& at(int x, int y) { return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]; }
    const Vec4& at(int x, int y) const {
        return pixels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)];
    }
};

// 縮小の段の数 (1 以上)。短い辺を半分ずつにして 8px 程度になるまで、max_levels まで
int bloom_level_count(int width, int height, int max_levels);
// 段 i (0 = 1/2) の大きさ
int bloom_level_size(int full, int level);

// なめらかなしきい値 (Unity の Bloom と同じ式)
Vec3 bloom_prefilter(Vec3 c, float threshold, float knee);

// 双線形補間で読む (テクスチャ座標 0〜1、画素の中心は (i + 0.5) / 幅、端は止める)。D3D の LINEAR + CLAMP と同じ
Vec4 sample_bilinear(const HdrImage& img, float u, float v);
// border_zero: 画像の外を 0 として読む (D3D の BORDER、境界色 0)。グリントの筋に使う
Vec4 sample_bilinear(const HdrImage& img, float u, float v, bool border_zero);

// 1/2 に縮小 (中心 4 + 斜め 4 方向の 8 タップ)。dst_w/dst_h は縮小後の大きさ
HdrImage bloom_downsample(const HdrImage& src, int dst_w, int dst_h);
// 2 倍に拡大 (テントフィルタの 8 タップ)
HdrImage bloom_upsample(const HdrImage& src, int dst_w, int dst_h);

// にじみ (up[0]、元の 1/2 の大きさ、rgb だけ使う)。intensity <= 0 なら空
HdrImage compute_bloom(const HdrImage& hdr, const BloomParams& params);

// 元の画素 (乗算済みα) ににじみを足す。にじみは文字の外にも出るので、その明るさの分だけ不透明度を上げる:
//   a' = a + g (1 - a)、g = saturate(にじみの RGB の最大)。色 (乗算済み) はそのまま足す
Vec4 bloom_composite(Vec4 pixel, Vec3 bloom);

// ---- グリント (明るい点から星形に伸びる光の筋) ----
//
// 明るい所 (しきい値はブルームより高め) を 1/2 に縮小しながら抜き出し、まわり (半径 r 画素) で一番明るい点だけを残して
// (ハイライトの線から星が一面に出ないよう、点を間引く。同じ明るさの点は画素ごとの乱数で 1 つに決める)、筋の向きごとに
// 「4 タップを 4^p 画素おきに読む」パスを 4 回重ねる (Kawase のストリーク)。重みは a^(4^p * i) なので、
// 4 回重ねると 0〜255 画素の距離 n に a^n の重みで光が伸びる。最後に (1 - a) を掛けて、筋 1 本の明るさの合計を
// 元の明るさにそろえ、向きごとの結果を足す。
struct GlintParams {
    float intensity = 0.0f;  // 筋の強さ。0 ならグリントなし
    float threshold = 2.0f;  // これより明るい所 (強いハイライト) から筋が出る
    float knee = 0.5f;
    int rays = 4;            // 筋の本数 (2〜16)。4 で十字
    float angle_deg = 45.0f; // 1 本目の筋の向き (0 = 右、正で時計回り)
    float length = 0.1f;     // 筋の長さ (画像の高さに対する割合)。この長さで明るさが 5% まで落ちる
    float spacing = 0.05f;   // 星どうしの間隔 (画像の高さに対する割合)。0 なら間引かない (明るい所すべてから筋が出る)
};

inline constexpr int kMaxGlintSpacing = 32;  // 間引きの半径の上限 (1/2 の大きさの画素)

inline constexpr int kGlintPasses = 4;  // 1 本の筋を伸ばすパスの数 (最大 255 画素 (1/2 の大きさで))
inline constexpr int kMaxGlintRays = 16;

// 画素ごとの乱数 0〜1 (シェーダの glint_hash と同じ整数演算)
float glint_hash(int x, int y);
// 間引きの半径 (1/2 の大きさの画素、0〜kMaxGlintSpacing)
int glint_spacing_radius(const GlintParams& params, int src_height);
// 明るい点の抜き出しと間引き (筋を伸ばす前の光源、1/2 の大きさ)
HdrImage glint_source(const HdrImage& hdr, const GlintParams& params);
// k 本目の筋の向き (単位ベクトル、y 下)
Vec2f glint_ray_direction(const GlintParams& params, int k);
// 1 画素あたりの減衰 a。src_height: 筋を伸ばす画像 (1/2) の高さ
float glint_attenuation(const GlintParams& params, int src_height);
// p 回目のパス: out(uv) = Σ_{i=0..3} a^(step * i) * src(uv - dir * step * i 画素)、step = 4^p。画像の外は 0
HdrImage glint_streak_pass(const HdrImage& src, Vec2f dir, int step, float attenuation, float gain);
// グリントの筋 (元の 1/2 の大きさ、rgb だけ使う)。intensity <= 0 なら空
HdrImage compute_glint(const HdrImage& hdr, const GlintParams& params);

// 画像全体にブルームとグリントをかける (CPU の試し描き用)。にじみと筋を足してから bloom_composite で合成する
void apply_glow(HdrImage& hdr, const BloomParams& bloom, const GlintParams& glint);
// ブルームだけ
void apply_bloom(HdrImage& hdr, const BloomParams& params);

}  // namespace text3d
