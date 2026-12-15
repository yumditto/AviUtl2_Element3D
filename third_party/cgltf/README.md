# cgltf (同梱)

- 取得元: https://github.com/jkuhlmann/cgltf
- タグ: `v1.15` (コミット 360db1a95480fe102ae9c69b27c5d101167ff5ba, 2025-02-09)
- ライセンス: MIT (`LICENSE`)
- 同梱範囲: `cgltf.h`, `LICENSE` のみ。改変なし。`cgltf.c` は実装を 1 か所でコンパイルするために足したもの

glTF 2.0 (.gltf / .glb) のモデルを読むために使っています (`core/src/scene3d/model_gltf.cpp`、S4-7)。
ファイルは cgltf の読み込み口 (`cgltf_file_options::read`) を差し替えて、UTF-8 のパスで読みます。
