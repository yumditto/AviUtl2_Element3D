# Clipper2 (同梱)

- 取得元: https://github.com/AngusJohnson/Clipper2
- タグ: `Clipper2_2.0.1` (コミット 21ebba05db8894f0c7217ad35ea518080f324946, 2025-12-20)
- ライセンス: Boost Software License 1.0 (`LICENSE`)
- 同梱範囲: `CPP/Clipper2Lib/include/`, `CPP/Clipper2Lib/src/`, `LICENSE` のみ。改変なし
  (`clipper.version.h` もリポジトリに含まれていたものをそのまま使う)

ベベルの各段の輪郭 (文字の輪郭を内側へずらしたもの) を作るために使っています
(`core/src/bevel.cpp`)。細い線で輪郭が自己交差・消滅する場合も正しく処理できるため、
頂点を法線方向へ動かすだけの方式より壊れにくくなります。
