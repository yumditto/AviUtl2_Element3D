# tinyexr (同梱)

- 取得元: https://github.com/syoyo/tinyexr の 1.0.13。Ubuntu のソースパッケージ `tinyexr_1.0.13+dfsg.orig.tar.xz` から取り出した
  (SHA-256 `15a7055028a5020dfbaa5590520f70528f16472dfe7034773ea11e81d7614ded`)
- ライセンス: BSD-3-Clause (`LICENSE`)
- 同梱範囲: `tinyexr.h`, `exr_reader.hh`, `streamreader.hh`, `LICENSE` のみ。改変なし。`tinyexr.cc` は実装を 1 か所でコンパイルするために足したもの
- 圧縮の展開は miniz ではなく `third_party/zlib` を使う (`TINYEXR_USE_MINIZ=0`)

OpenEXR (.exr) の環境の画像 (HDRI) と質感の画像を読むために使っています (`core/src/image_decode.cpp`、M1-5b)。
読める圧縮: なし・RLE・ZIPS・ZIP・PIZ・PXR24・B44・B44A。**DWAA・DWAB は tinyexr が対応していないので読めない** (理由を画面に出す)。
