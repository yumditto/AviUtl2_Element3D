# AviUtl2_Element3D

AviUtl2 で、3Dテキストを本体のダイアログで作り、カメラ・ライト・環境・効果などのシーンを専用の3Dエディタで作って、描画結果を本体に渡す拡張機能です。製品名は未定です (仮称「3Dシーン」)。

設計: [Element 3D型 新設計のたたき台](https://claude.ai/artifact/EymW4a5CYjoRB1CiaiubWm)

## 使い方

1. `scene3d.aux2` を AviUtl2 の `Plugin` フォルダに置き、AviUtl2 を起動し直す (`scene3d.aux2` は、PR の CI の成果物 `scene3d-aux2` か、下の「ビルド」で作る)。
2. タイムラインにメディアオブジェクト「3Dシーン」を足す。
3. 本体のメニューのウィンドウ「3Dシーン エディタ」か、ダイアログの「エディタで開く」で、エディタを開く。選んだ「3Dシーン」のシーンが出る。
4. エディタの「追加」で、文字・図形・モデル・ライト・カメラ・煙などを足す。
5. 値を変えて手を離すと、本体のプレビューに反映される。シーンは「3Dシーン」オブジェクトの中に入り、プロジェクトと一緒に保存される。

エディタの画面:

| 場所 | すること |
|---|---|
| 上の帯 | 元に戻す・やり直す、作業の切り替え (レイアウト・質感・アニメ)、本体に反映 (ドラッグ中も本体へ送る)、プレビューの品質、視点を広げる、エディタの設定 |
| 左の道具 | 選択・移動・回転・拡大縮小、スナップ、吸着 |
| 一覧 | 「追加」と検索。オブジェクトを選ぶ・並べ替える・グループの中へ入れる・隠す・ロックする。下の「シーン」の行は、視点・ライティング・環境・霧・効果・コントロール・設定 |
| 視点 | クリックで選び、軸をつかんで動かす。右ドラッグで回り込み (選んだ物が中心)、中ドラッグ (か Shift + 右ドラッグ) で平行移動、ホイールで前後 (カーソルの下へ寄る)。描画カメラでは、どちらも注視点が中心。左上でカメラと表示、右上の印で見る向き、右下で出力の枠・グリッド・ソロ表示 (選んだ物だけを出す) |
| 右の設定 | 選んだ物の値。縦のタブで 配置と形・質感・モディファイア などを切り替える。何も選んでいなければシーンの概要 |
| 下の区画 | タイムライン (再生・キー・出す範囲)、質感の一覧、モデルの一覧。質感は、視点の立体か右の設定の枠へドラッグして割り当てる |

- 数値は、ドラッグで変える・ダブルクリックで打つ・右クリックで初めの値に戻す。名前か (?) にマウスを乗せると説明が出る。
- 名前の左の ◇ を押すと、今の時間にキーを打つ。キーとキーの間の動き方は、タイムラインのキーを選んで「イージング」で決める。
- 色は、右端の四角を押すと色を選ぶ窓が開く。
- 自分の素材 (PBR セット・モデル・HDRI) の場所は、エディタの設定の「プリセット」に足す ([docs/m2-presets.md](docs/m2-presets.md))。

初めのキー (エディタの設定の「ショートカットキー」で変えられる):

| キー | 動き |
|---|---|
| Shift+A | 追加のメニュー |
| Q・W・E・R | 選択・移動・回転・拡大縮小 |
| Space | 再生と停止 |
| Shift+Space | 範囲を先読みして再生 (全部のコマを描いてから、実時間で再生) |
| B・N | 再生範囲の始め・終わりを今の時間に |
| Tab | 視点を広げる・戻す |
| `/` | ソロ表示・解除 |
| Ctrl+Z / Ctrl+Y | 元に戻す / やり直す |
| Ctrl+C・Ctrl+V・Ctrl+D・Delete | コピー・貼り付け・複製・削除 |
| Ctrl+G / Ctrl+Shift+G | グループ化 / グループ解除 |
| Ctrl+Shift+D・`[`・`]` | 今の時間で分割・始めを今の時間へ・終わりを今の時間へ |
| F2 | 名前を変更 |

くわしい使い方と本体のダイアログの項目は [docs/s1-editor.md](docs/s1-editor.md)。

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
