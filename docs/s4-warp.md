# 見た目のテスト (S4: WARP の画像比較)

見た目が変わる変更 (シェーダ・形の作り方・ライト・影など) を CI で見つけるためのテスト。

- D3D11 の **WARP** (CPU で描くソフトウェアの D3D11。GPU の無い CI でも描ける) で代表的なシーンを描き、
  基準画像 `plugin/render_test/baseline/*.png` と許容差つきで比べる。
- 描く部品はプラグインと同じもの (`scene_renderer` → `d3d_renderer`、文字は DirectWrite、形は core の `ShapeBuilder`)。
  シーンは本体のメディアオブジェクトと同じ道 (`evaluate_frame` → `compose_text_scene`) で作る。
- 実行ファイルは `scene3d_render_test.exe` (plugin/render_test)。CI の Windows ジョブの最後で動く
  (プラグインの成果物 `scene3d-aux2` は先に上げるので、見た目のテストが落ちても実機用の .aux2 は取れる)。

## シーン (plugin/render_test/scenes.cpp)

| 名前 | 確かめること |
|---|---|
| text_gold | 3Dテキスト (ダイアログの文字): ベベル・縁取り 2 本・金 |
| text_effects | 文字の効果: グラデーション・シャイン・発光・模様・縁取りの発光、ブルーム・グリント (ネオン環境) |
| shapes | 基本図形 6 種・角の丸み・親子・キー (0.5 秒目の値)・クリスタル (奥から重ねる) |
| lights_shadows | ライト: 平行 (影)・スポット (影の拡散)・ポイント (減衰)・環境光、影を受けない物、影だけの壁 |
| models | モデル: OBJ (+MTL、2 質感)・glTF (データ埋め込み)・SVG (押し出し・ベベル・穴)・無いファイル (代わりの箱) |
| camera_fx | 被写界深度・すき間の陰り (AO)・高品質の縮小 (SSAA 2 倍) |

大きさは 480x270 (シーンの基準 1920x1080 を縮めて描く。エディタの表示と同じ道)。フォントは Arial (どの Windows にもある)。
モデルのファイルは `plugin/render_test/assets/` (そこにプロジェクトがあることにして相対パスで読む)。

## 比べ方

- 描いた画像は乗算済みα・ガンマ済み (本体の画像と同じ)。透ける所は灰色 (0.19) の背景に重ねて 8 ビットの RGB にする。
- 画素の差 = RGB の差 (0〜255) の一番大きいもの。次のどちらかで失敗 (`Tolerance`、シーンごとに変えられる):
  - 差が 6 を超えた画素が全体の 0.1% を超えた
  - 差の平均が 0.5 を超えた (全体が少しずつ変わった)
- 同じシーンを 2 回描き (2 回目は作り置きを使う)、画素が違えばメモに出す (WARP が毎回同じかの確認)。
- 基準画像が無いシーンも失敗にする (シーンを足したら基準画像も足す)。
- 結果の表はログと CI のジョブの概要 (Summary) に出る。WARP の DLL の版も出す (Windows の更新で WARP が変わると、
  見た目を変えていないのに少し違うことがある。そのときは版が前と違うかを見る)。

## 落ちたとき

1. CI の成果物 `render-test` を落とす。`name.png` = 描いた画像、`name.diff.png` = 差 (許容差を超えた所が赤、
   小さな差は灰色)、`result.txt` = pass / fail。
2. 見た目を変えるつもりの無い変更なら、直す。
3. 見た目を変える変更で、新しい見た目が正しければ、`name.png` を `plugin/render_test/baseline/` に写してコミットする
   (Windows なら `scene3d_render_test.exe --update` でも書ける。WARP の版が CI と違うと合わないので、CI の画像を使うのが確実)。

## 手元で動かす

```
scene3d_render_test.exe [--out DIR] [--baseline DIR] [--assets DIR] [--only NAME] [--update]
```

既定の基準画像・モデルの場所はソースのフォルダ (ビルド時に埋め込む)。終了コード 0 = 全部 OK、1 = 違う・基準なし、2 = 描けない。
