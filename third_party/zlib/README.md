# zlib (同梱)

- 取得元: https://zlib.net/ の 1.3.2。Ubuntu のソースパッケージ `zlib_1.3.dfsg+really1.3.2.orig.tar.gz` から取り出した
  (SHA-256 `7b6903eb019983987b7112eccf90f1703f1c6c0e0cede36564bf611d19ca579d`)
- ライセンス: zlib License (`LICENSE`)
- 同梱範囲: 圧縮と展開 (compress・uncompress) に要る `.c` `.h` だけ (gz ファイルの読み書き・contrib は入れていない)。改変なし。
  `CMakeLists.txt` は足したもの

EXR の画像 (`third_party/tinyexr`) の展開に使っています (M1-5b)。
