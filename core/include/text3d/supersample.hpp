#pragma once
// 3Dテキスト コア: 高品質の縮小 (スーパーサンプリング, SSAA)
//
// 内部では出力の scale 倍の大きさで描き、最後に scale × scale 画素を 1 画素にまとめる (トーンマップ・ガンマの後で平均する)。
// MSAA は形の縁だけを滑らかにするが、SSAA は細いハイライト・模様・映り込みのちらつきも減らす (重さは scale² 倍)。
namespace text3d {

inline constexpr int kMaxSupersample = 4;

// 使う倍率。requested を 1〜kMaxSupersample にし、内部の大きさが max_size を超えないところまで下げる
int supersample_scale(int requested, int width, int height, int max_size);

// 高品質の縮小と重ねるときの MSAA のサンプル数の上限 (4K × 4 サンプル分。HDR 色 8B + 深度 4B で約 400MB)
inline constexpr long long kSupersampleSampleBudget = 3840LL * 2160LL * 4LL;

// 高品質の縮小を使うときの MSAA。内部の大きさ (width × height は出力の大きさ) × scale² × msaa が
// kSupersampleSampleBudget を超えないところまで半分にする。scale が 1 なら msaa のまま
int supersample_msaa(int msaa, int scale, int width, int height);

}  // namespace text3d
