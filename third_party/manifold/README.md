# Manifold (同梱)

- 取得元: https://github.com/elalish/manifold
- タグ: `v3.5.5` (コミット 32271a1a999ce721ffaf5ab10e9746ceeb696547, 2026-11-12)
- ライセンス: Apache License 2.0 (`LICENSE`、作者は `AUTHORS`)
- 同梱範囲: `src/` (`cross_section/` と `CMakeLists.txt` を除く)、`include/manifold/` (`cross_section.h` を除く)、`LICENSE`、`AUTHORS` のみ。改変なし。
  `CMakeLists.txt` はこのリポジトリ用に書いたもの (並列 TBB なし・2D なし・iostream なし)

立体どうしのくり抜き・合体 (S6-6、`core/src/scene3d/boolean.cpp`) に使っています。
結果がいつも閉じた形 (manifold) になることを保証していて、速いため選びました。
v4.0.0 (2026-12-08) は出たばかりなので、3 系の最後の版にしています。
