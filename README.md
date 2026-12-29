# AviUtl2_Element3D

AviUtl2 で、3Dテキストを本体のダイアログで作り、カメラ・ライト・環境・効果などのシーンを専用の3Dエディタで作って、描画結果を本体に渡す拡張機能です。製品名は未定です (仮称「3Dシーン」)。

設計: [Element 3D型 新設計のたたき台](https://claude.ai/artifact/EymW4a5CYjoRB1CiaiubWm)

## 構成

どの処理がどのファイルにあるかは [docs/code-map.md](docs/code-map.md)。

| 場所 | 中身 |
|---|---|
| `core/` | Windows に依存しない純粋な C++20。形づくり・質感・後処理の計算 ([3Dtext から引き継ぎ](docs/ported-from-3dtext.md))。`windows.h` や SDK ヘッダは include しない (CI で検査) |
| `core/include/scene3d/` | 新しく書く 3Dシーンの部品: シーンのデータ・JSON の読み書き・キーフレームの計算 ([形式](docs/scene-format.md))・形の作り置き・描く値の計算・元に戻す |
| `tests/` | core の単体テスト (doctest) |
| `plugin/scene3d/` | `scene3d.aux2`: メディアオブジェクト「3Dシーン」とウィンドウ「3Dシーン エディタ」([使い方と確認手順](docs/s1-editor.md)) |
| `plugin/render/` | 描画の共通部品 (自前の D3D11・シェーダ・環境マップ・DirectWrite の字形)。3Dtext から移した |
| `third_party/aviutl2_sdk_mirror` | AviUtl2 SDK (サブモジュール、版を固定) |
| `third_party/` その他 | libtess2, Clipper2, doctest, Dear ImGui 1.93.1, cgltf 1.15, NanoSVG, tinyexr 1.0.13, zlib 1.3.2 (同梱、改変なし) |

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

Windows (MSVC) のビルドでは、Windows SDK の `fxc.exe` でシェーダを中間コードにしてプラグインに入れます
([docs/m3-foundation.md](docs/m3-foundation.md#pr-3-シェーダをビルド時に作る-m2-58))。HLSL だけを直して試すときは、ビルドし直さずに、
環境変数 `SCENE3D_RUNTIME_SHADERS` に `plugin\render\shaders` のフォルダを入れて AviUtl2 を開きます。

## 重さの計測

エディタの右上の「エディタの設定」→「計測」で、決まった 5 つの場面の GPU 時間・合計時間・GPU メモリを測れます。
描き方に関わる PR では、前後の値を [docs/performance.md](docs/performance.md) に記録します。

## AviUtl2 SDK の版

`third_party/aviutl2_sdk_mirror` は [aviutl2/aviutl2_sdk_mirror](https://github.com/aviutl2/aviutl2_sdk_mirror) の
`dc8c063` (2026/12/6 版) に固定しています。上げるときは単独の PR にします。
