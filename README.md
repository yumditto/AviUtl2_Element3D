# AviUtl2_Element3D

AviUtl2 で、専用の3Dエディタで作ったシーン (3Dテキスト・質感・ライト・カメラ・効果) を描画して本体に渡す拡張機能です。製品名は未定です (仮称「3Dシーン」)。

設計: [Element 3D型 新設計のたたき台](https://claude.ai/artifact/EymW4a5CYjoRB1CiaiubWm)

## 構成

| 場所 | 中身 |
|---|---|
| `core/` | Windows に依存しない純粋な C++20。形づくり・質感・後処理の計算 ([3Dtext から引き継ぎ](docs/ported-from-3dtext.md))。`windows.h` や SDK ヘッダは include しない (CI で検査) |
| `core/include/scene3d/` | 新しく書く 3Dシーンの部品: シーンのデータ・JSON の読み書き・キーフレームの計算 ([形式](docs/scene-format.md)) |
| `tests/` | core の単体テスト (doctest) |
| `plugin/` | AviUtl2 プラグイン層 (Windows 専用)。今は SDK ヘッダの取り込み確認だけ |
| `third_party/aviutl2_sdk_mirror` | AviUtl2 SDK (サブモジュール、版を固定) |
| `third_party/` その他 | libtess2, Clipper2, doctest (同梱、改変なし) |

## ビルド

```sh
git clone --recursive https://github.com/yumditto/AviUtl2_Element3D.git
# Linux: core とテスト
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build && ctest --test-dir build --output-on-failure
# Windows (MSVC): core + プラグイン
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
```

## AviUtl2 SDK の版

`third_party/aviutl2_sdk_mirror` は [aviutl2/aviutl2_sdk_mirror](https://github.com/aviutl2/aviutl2_sdk_mirror) の
`dc8c063` (2026/12/6 版) に固定しています。上げるときは単独の PR にします。
