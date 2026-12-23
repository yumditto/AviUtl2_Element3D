# 3Dtext から引き継いだ部品

前身の [yumditto/3Dtext](https://github.com/yumditto/3Dtext) から、形づくりと描画の計算 (core) をそのまま移しています。
3Dtext 側は凍結中で不具合修正だけ入るため、直したらこちらにも同じ修正を移します。

- 取り込み元: `yumditto/3Dtext` の `main`、コミット `f72fa89d9c3d3a6271caa7d7549df6d06bf22e8a` (v0.25.0 + シェーダ修正)
- 名前空間・ヘッダの置き場所 (`text3d::`, `core/include/text3d/`) は 3Dtext と同じにしています。
  ファイルの中身を揃えておくと、3Dtext 側の修正を差分のまま持ってこられるためです。
  新しく書く部品 (シーン・キーフレームなど) は別の名前空間に置きます。

## 移したもの

| 部品 | ファイル (`core/`) |
|---|---|
| 文字の形 | outline, layout, tessellate, extrude, bevel, border, side_groove, text_mesh, mesh, parallel |
| 文字ごとの質感・文字アニメ | letter_material, text_animator |
| 質感の計算 | pbr, material, lighting, gradient, surface_pattern, iridescence, text_glow, shine, environment, half |
| 後処理 | bloom, ambient_occlusion, depth_of_field, supersample (drop_shadow は移したが 12/13 に削除: 効果の「影」を使わないため) |
| カメラと行列 | camera, math |
| プリセットの読み書き | preset_file |

同梱ライブラリ (`third_party/`): libtess2, Clipper2 2.0.1, doctest。いずれも 3Dtext と同じ版で、改変なし。

## 移さなかったもの (設計たたき台の「A方式と検証用」)

| ファイル | 理由 |
|---|---|
| render_order (`painter_order`) | 本体の draw_poly 用の並べ替え。新設計は自前の D3D11 で深度テストするので不要 |
| shading (`bake_lambert`) | 頂点色への陰影の焼き込み。A方式専用 |
| spike_scene | 検証用の図形 |
| alias | 本体のエイリアス文字列の読み取り。新設計は設定をシーンファイルに持つので不要 |
| tools/preview | render_order に依存。後の段階で「シーンファイルを PNG に描く」ツールとして作り直す |
| plugin/ のその他 | プラグイン層 (項目の定義・エディタ) は新しく書く。text3d_b のエディタ窓は仕組みだけ参考にした |

## 移すときに変えたところ

- `concat_triangles()` を `render_order` から `text_mesh` へ移しました (D3D11 で描くときに使うため)。中身は同じです。
- 上の部品だけを使うテスト (`test_alias`, `test_render_order_raster`, `painter_order` / `bake_lambert` / `spike::` のテスト) を外しました。
  残りのテスト 162 件は 3Dtext と同じ内容です。

## S1 で移した描画部品 (`plugin/render/`)

取り込み元は core と同じコミット `f72fa89` です。名前空間 (`text3d::win`) はそのままにしています。

| ファイル | 元の場所 | 変えたところ |
|---|---|---|
| `d3d_renderer.{hpp,cpp}` | `plugin/bcommon/` | `DrawItem::materials` を足した (オブジェクトごとに質感を変えるため。null なら従来どおり `FrameParams::materials`)。生成ヘッダの名前を `render_shaders.hpp` に変えた |
| `shaders/*.hlsl` | `plugin/bcommon/shaders/` | なし |
| `env_loader.{hpp,cpp}` | `plugin/bcommon/` | なし |
| `dwrite_glyph_source.{hpp,cpp}` | `plugin/text3d/` | なし |

移さなかったもの: `gpu_text_mesh` (形の作り置きは `scene3d::ShapeBuilder` に置き換え)、`material_items` / `preset_io`
(本体の設定項目から質感を読む部品。質感はシーンファイルに持つので不要。プリセットの変換は S3 で考える)。

## 移したあとに変えたところ (3Dtext と中身が違うファイル)

3Dtext 側の修正を持ってくるときは、ここに書いたファイルだけ手で合わせてください。

| ファイル | 変えたところ |
|---|---|
| mesh.hpp・縁取りの効果 (shine など)・scene.hlsl | 縁取りを 8 本まで (効果を選ぶビットは 4 本目まで。#3) |
| bevel.cpp・extrude.cpp | 段どうしの帯を、輪郭を順に結んで作る (libtess2 は対応が取れない所だけ)。曲線・角のジャギ対策。深く凹んだ角 (100 度より大きく曲がる) は段の輪郭を円弧でつなぐ (BevelParams::notch で「角」も選べる。角は上限なしで伸ばす)。1 つの段の上の平らな三角形は前面向き (#4) |
| pbr.hpp・pbr.cpp | 質感の種類に `ColorMetal` (白い金属。色を掛けて使う) を足した (S3-2) |
| gradient.hpp・gradient.cpp・scene.hlsl・d3d_renderer | 縁取りのグラデーションに発光の強さ (`border_glow`) を足し、グラデーションの色で光らせる (S3-2) |
| side_groove.hpp・side_groove.cpp・scene.hlsl・d3d_renderer | 溝を縁ごとに持つ (FrameParams::side_grooves)。「底まで切る」(cut) と底の質感 (SideGrooveInlay) を足した (S3-2) |
| border.hpp・border.cpp・text_mesh.cpp・extrude (ExtrudeParams::side_walls) | 縁取りの側面の段 (BorderLayerParams::steps、apply_side_steps。段のある縁は押し出しで側面を作らず帯ごとに作る)。溝の壁・段の部品に FaceId::segment の印を付け、side_z はふつうの側面だけで測る (S3-2) |
| text_animator.cpp | 文字を動かす計算を速くした (行列の掛け算をその場で書く・文字ごとに複数のスレッド。結果は同じ)。単位「全体」はつながった縁取りも一緒に、文字列の中心で動かす (3Dtext は縁取りが残り、文字ごとの中心で回っていた。S5-1) |
| surface_pattern.hpp・scene.hlsl・d3d_renderer | 重ねられる模様の数 kMaxSurfacePatterns を 2 → 4 (S3-3)。scene.hlsl の模様のループは展開しない [loop] にした (展開すると起動時のコンパイルが 1 秒 → 20 秒) |
| layout.hpp・layout.cpp・text_mesh.hpp・text_mesh.cpp・rich_text (新規) | 制御文字 `<s>` `<p>` (layout_text_styled・TextMeshStyles。作り置きの鍵を (スタイル, 文字) の 64 bit に。S5-5)。text_animator に弧 (ArcParams・arc_glyph_poses。S5-4)、範囲 (RangeSelector・range_glyph_poses・weighted_transform。S5-9) |
| pbr.hpp・pbr.cpp・lighting.cpp・scene.hlsl・d3d_renderer | 質感の項目 (M1-2): `PbrMaterial` に不透明度・スペキュラー・屈折の強さ・透明の扱い (`AlphaMode`)・しきい値・両面を足した。`specular_f0`・`transmission_terms` はスペキュラーと屈折の強さを掛け、`shade_surface`・`surface_coverage` は透明の扱いのα (`material_alpha`) を掛ける。既定値なら 3Dtext と同じ値 |
| extrude.hpp | 塊の質感の番号 `ExtrudedGlyph::material` を足した (M1-2。読み込んだモデルの質感ごとの範囲。既定は番号なし) |
| mesh.hpp・extrude.hpp・extrude.cpp・text_mesh.hpp・text_mesh.cpp・scene.hlsl・d3d_renderer | 頂点に UV (`MeshVertex::uv`。M1-4)。`append_side_walls`・ベベルの帯が途中の値を入れ、`finish_extrude_uvs` が形全体の大きさで最後の値に直す。位置・法線・三角形の並びは同じ |
| uv_projection.hpp・uv_projection.cpp (新規)・pbr.hpp・text_mesh.hpp・scene.hlsl・d3d_renderer | 画像の貼り方 (`UvProjection`。M1-4)。`PbrMaterial::projection` の既定は UV なので 3Dtext と同じ |
| texture_map・image_mips・texture_maps.hlsl・texture_cache・image_file (新規)・pbr.hpp・pbr.cpp・lighting.cpp・material_draw・scene.hlsl・shadow.hlsl・d3d_renderer・env_loader | 質感の画像 (M1-5)。`PbrMaterial::textures` (画像の組の番号。0 = なし)・`occlusion`・`alpha_image` を足した。scene.hlsl は `TEXTURES` を定義した版だけが画像を読む (しない版は前と同じ)。画像ファイルを読む部品は env_loader から image_file へ移した (環境マップの動きは同じ) |
| pbr.hpp・pbr.cpp・lighting.cpp・scene.hlsl・d3d_renderer | 質感の厚み (M1-6): `PbrMaterial::thickness` (既定 0 なら 3Dtext と同じ) と `volume_absorption` を足し、`transmission_terms` が環境に掛ける色 (`env_color`) も返す |
| refraction.hpp・refraction.cpp (新規)・pbr.hpp・pbr.cpp・lighting.cpp・material_draw・scene.hlsl・d3d_renderer | 後ろの物の屈折 (M1-6)。`transmission_terms` に「屈折した先に物がある割合」を足した (既定 0 なら前と同じ)。厚み 0 の質感は前と同じ描き方 |
| builtin_image.hpp・builtin_image.cpp (新規)・pbr.hpp・pbr.cpp | 内蔵のプリセット (M1-8): `MaterialPreset` の後ろにアルミ〜発光を足した (前の番号は同じ)。木目・コンクリートの画像を計算で作る |
| pbr.hpp・pbr.cpp・lighting.cpp・scene.hlsl・d3d_renderer | フレネルの発光 (M1-8): `PbrMaterial::emission_edge` (既定 0 なら 3Dtext と同じ) と `edge_emission` |
| environment.hpp・environment.cpp・scene.hlsl・d3d_renderer | 小さな鏡面のちらつき対策 (M1-6 の後)。鏡の環境を 1 画素が映す範囲でならして読む (`EnvMips::mirror_mips`・`EnvFootprint`・`equirect_gradient`)。鏡の段は別のテクスチャ (t3・s11) にした。粗さ 0.2 未満の映り込みは 3Dtext と少し違う絵になる |
| image_decode・image_shrink (新規)・environment.hpp・environment.cpp・image_mips・image_file・env_loader・texture_cache | EXR・TGA・16 ビットの画像 (M1-5b)。`parse_radiance_hdr` に縮めながら読む `shrink_width` を足した (既定の 0 なら 3Dtext と同じ) |
| lighting.hpp・lighting.cpp・scene.hlsl・d3d_renderer | 複数ライト (S4-5)。`LightingParams::lights` (DirectLight: 拡散・ハイライトの向き・光・ハイライトの補正) と `ambient` を足した。GPU はキーライトの代わりにライトの配列 (`FrameParams::lights`、最大 8) と環境光。ライト 1 つの計算は core `scene3d::sample_light` を scene.hlsl に写したもの |
| extrude.hpp・material_draw・d3d_renderer | 塊の「裏からも描く」印 `ExtrudedGlyph::double_sided` を足した (M1-9。読み込んだモデルの両面。既定は無しで、前と同じ描き方) |
| surface_shader.hpp・surface_shader.cpp (新規)・pbr.hpp・pbr.cpp・lighting.cpp・scene.hlsl・d3d_renderer | シェーダーの種類 (M2-26): `PbrMaterial::shader`・`shader_color`・`shader_params` (既定の標準なら 3Dtext と同じ)。`surface_coverage` を pbr.cpp へ移した。scene.hlsl に `STYLES` の版。M2-27: クリアコート・ヘアライン・ラメ・サブサーフェス・ハーフトーンと、種類が使う項目の表 `shader_uses` |
