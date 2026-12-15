# NanoSVG (同梱)

- 取得元: https://github.com/memononen/nanosvg
- コミット: 239e102ec2c691f2902e20ace2ed36ee4a35cfe6 (2026-07-10。タグが無いのでコミットで固定)
- ライセンス: zlib (`LICENSE.txt`)
- 同梱範囲: `src/nanosvg.h`, `LICENSE.txt` のみ。改変なし (ラスタライザ `nanosvgrast.h` は使わないので入れていない)。
  `nanosvg.c` は実装を 1 か所でコンパイルするために足したもの

SVG の図形 (path・rect・circle・polygon など、変形・塗り・線) を 3 次ベジェの輪郭にするために使っています
(`core/src/scene3d/model_svg.cpp`、S4-7)。輪郭を押し出す・ベベルを付けるのは文字と同じ部品です。
