# どの処理がどのファイルにあるか

直す所・足す所を探すときの地図。機能ごとの作りと理由は、表の「文書」にある `docs/` を見る。
ファイルを足す・移すときは、この表も同じ PR で直す。

## 全体

| 場所 | 役割 |
|---|---|
| `core/` | 計算だけ (形・行列・アニメ・質感・光の式・保存)。`windows.h` と SDK は含めない。Linux の CI でテストする |
| `plugin/render/` | 自前の D3D11 の描画。シーンのことは知らず、渡された物 (`DrawItem`) と値 (`FrameParams`) を描く |
| `plugin/scene3d/` | プラグイン本体 (`scene3d.aux2`)。メディアオブジェクトとエディタ |
| `plugin/render_test/` | 見た目のテスト ([s4-warp.md](s4-warp.md))。描く部品はプラグインと同じもの |
| `tests/` | core の単体テスト |

絵が出るまで: シーンのデータ (`core` の `scene.hpp`) → その時間の値 (`animation.cpp`・`frame.cpp`) → 形 (`shape.cpp`) →
描く物に直す (`plugin/scene3d/scene_renderer.cpp`) → 描く (`plugin/render/` の `Renderer::render`)。

## 描画 (plugin/render)

描画の本体は 1 つのクラス `Renderer`。宣言は `d3d_renderer.hpp` にまとめ、中身は機能ごとのファイルに分けてある (M2-60)。

| ファイル | 中にある物 | 主な関数 | 文書 |
|---|---|---|---|
| `d3d_renderer.hpp` | 外から渡す値 (`DrawItem`・`FrameParams`)、結果 (`RenderReport`)、`Renderer` の宣言 | | |
| `d3d_renderer.cpp` | デバイスと描く先の用意、1 フレームの流れ | `render` → `draw_scene` → `draw_view`、`ensure_device`・`ensure_targets` | |
| `renderer_items.cpp` | 物の描き方: 質感ごとの描く範囲、シーンの定数、不透明から透ける物までの順番、ライトの定数 | `plan_item`・`draw_items`・`draw_translucent`・`put_lights` | [m1-material-design.md](m1-material-design.md) |
| `renderer_meshes.cpp` | 形と頂点: 頂点の詰め直し、頂点・番号・写し (散布) のバッファ、描く命令 | `to_gpu_vertices`・`vertex_buffer`・`bind_copies`・`draw` | [m2-scatter.md](m2-scatter.md) |
| `renderer_materials.cpp` | 質感の画像・シェーダーの種類を描く準備 | `prepare_textures`・`bind_textures`・`color_shader` | [m2-shader-types.md](m2-shader-types.md) |
| `renderer_environment.cpp` | 環境の画像、ライトの配光、背景、大気の空 | `ensure_environment`・`ensure_light_profiles`・`draw_background`・`ensure_sky` | [s4-environment.md](s4-environment.md) |
| `renderer_shadows.cpp` | ライトの影 | `ensure_shadow_maps`・`draw_shadow_maps` | [s4-shadows.md](s4-shadows.md) |
| `renderer_dof.cpp` | 被写界深度。何回も描いて平均する所 (`draw_lens_views`) は、レイトレーシングも使う | `run_dof`・`draw_lens_views` | [m2-dof.md](m2-dof.md) |
| `renderer_crystal.cpp` | クリスタルの中を通る光、集光模様と色の付いた影 | `trace_crystal`・`draw_caustics` | [m2-crystal.md](m2-crystal.md) |
| `renderer_reflection.cpp` | ほかの物の映り込み | `trace_reflection` | [m2-reflection.md](m2-reflection.md) |
| `renderer_raytrace.cpp` | レイトレーシング: 光線の入れ物、追う順番、粒が消えた画素を終える所 | `prepare_rays`・`trace_rays`・`check_ray_noise` | [m2-raytracing.md](m2-raytracing.md) |
| `renderer_air.cpp` | 空気の物: 霧と光の筋、煙と雲、浮遊物 | `build_fog`・`build_volumes`・`draw_volume`・`build_motes`・`draw_motes` | [m2-volume.md](m2-volume.md) |
| `renderer_post.cpp` | 後処理: 全画面の描き方、ブルーム、すき間の陰り (AO)、グリント | `glow_pass`・`run_bloom`・`run_ao`・`run_glint`・`create_level` | [s3-effects.md](s3-effects.md) |
| `renderer_shaders.hpp/.cpp` | 機能ごとのシェーダの組を、裏のスレッドで用意する所 | `*_blobs_future`・`warm_up_*`・`*_shaders_ready` | [m3-foundation.md](m3-foundation.md) |
| `renderer_state.hpp` | 描画の前後で、本体のデバイスの状態を退避・復元・比較する所 | `StateSnapshot`・`ManualStateBackup` | |
| `renderer_internal.hpp` | 上のファイルだけが使う共通の物: シェーダの番号 (b・t・s・u) の表、HLSL と同じ並びの構造体、小さな変換 | | |
| `ray_scene.*` | 光線が調べる形 (三角形の木) を GPU に置く | | [m2-raytracing.md](m2-raytracing.md) |
| `texture_cache.*`・`image_file.*`・`env_loader.*` | 画像のファイルを読む・使い回す | | [m1-material-design.md](m1-material-design.md) |
| `shader_code.*`・`shaders.cmake` | シェーダを 1 つずつ受け取る所と、シェーダの一覧 | `load_shader` | [m3-foundation.md](m3-foundation.md) |
| `dwrite_glyph_source.*` | DirectWrite から字形を取り出す | | |

シェーダ (`shaders/*.hlsl`) は機能の名前のファイルにある。物を描く `scene.hlsl` が、`deform`・`copies`・`texture_maps`・`fog`・`raytrace`・
`crystal`・`reflect`・`caustics`・`fog_volume`・`volume`・`motes` を、マクロに合わせて `#include` する。

### 新しい描き方を足すとき

1. `Renderer` の関数と持ち物を `d3d_renderer.hpp` に足し、中身は新しい `renderer_<機能>.cpp` に書く (`CMakeLists.txt` にも足す)。
   `draw_scene`・`draw_view`・`draw_items` には、呼び出しだけを足す。
2. HLSL の cbuffer と同じ並びの構造体は、使うのが 1 つのファイルならその `.cpp` に、2 つ以上なら `renderer_internal.hpp` に置く。
3. シェーダの番号は `renderer_internal.hpp` の表に足し、`renderer_state.hpp` の退避と復元にも足す。
4. シェーダは `shaders.cmake` の一覧に 1 行足し、使うときに待たないように `renderer_shaders.cpp` で裏で用意する。

## プラグイン (plugin/scene3d)

| ファイル | 役割 |
|---|---|
| `plugin_main.cpp` | プラグインの登録 |
| `plugin_state.*` | メディアオブジェクトとエディタで共有する物 (ダイアログの項目の名前など) |
| `media_object.*` | メディアオブジェクト「3Dシーン」: ダイアログの項目、本体へ渡す絵 |
| `scene_renderer.*` | その時間のシーンを、描く物と値に直して `Renderer` に渡す (メディアオブジェクトとエディタで共通) |
| `scene_store.*` | エディタでドラッグしている途中のシーンを、本体側の描画へ渡す |
| `text_items.*` | ダイアログの「文字」の項目 |
| `glyph_factory.*` | 文字の字形を作る |
| `height_images.*` | 高さの画像で形を彫るための画像 |
| `host_camera_module.*`・`scripts/*.cam2` | 本体のカメラ制御を受け取る |
| `host_space_gpu.*` | 3D配置 (本体の 3D 空間へ置く) の GPU 側 |
| `perf_run.*` | 重さの計測 ([performance.md](performance.md)) |
| `user_presets.*` | ユーザーのプリセットの保存と読み込み ([m2-presets.md](m2-presets.md)) |
| `common.*` | ログ・文字コード・ファイルの小さな部品 |

エディタ (UI の決まりは [UI_GUIDE.md](UI_GUIDE.md)):

| ファイル | 役割 |
|---|---|
| `editor.cpp` | エディタの窓の全部 (一覧・視点・右の設定・タイムライン・曲線とパスの窓・本体とのやり取り)。次の PR で役割ごとに分ける |
| `ui_theme.*` | 色・大きさなどの見た目の値 |
| `ui_widgets.*` | 共通の部品 (数値の欄・ボタン・見出しなど) |
| `view_grid_gpu.*` | 視点のグリッド |
| `material_thumbs.*`・`model_thumbs.*`・`environment_thumbs.*` | 質感・モデル・環境の一覧の小さな絵 |
| `perf_panel.*` | 「計測」の画面 |

## 計算 (core)

`core/include/scene3d/` は 3Dシーンの部品、`core/include/text3d/` は形・質感・光の式 (3Dtext から移した物と、後から足した物。
[ported-from-3dtext.md](ported-from-3dtext.md))。中身は `core/src/` の同じ名前の `.cpp`。各ヘッダの先頭に役割がある。

| 触りたい物 | ファイル |
|---|---|
| シーンのデータ・保存 | `scene.hpp`・`scene_io.hpp`・`json.hpp` ([scene-format.md](scene-format.md)) |
| キー・イージング | `animation.hpp`・`keyframe_edit.hpp` |
| その時間の描く値 | `frame.hpp` |
| 形を作る | `shape.hpp` (入口)・`shape_worker.hpp` (裏で作る)・`basic_shape.hpp`・`gem_shape.hpp`・`profile.hpp`・`revolve.hpp`・`sweep.hpp`・`model.hpp` |
| 変形・くり抜き・合体・彫り | `modifiers.hpp`・`deform.hpp`・`boolean.hpp`・`relief.hpp` |
| 散布 | `scatter.hpp`・`scatter_surface.hpp`・`scene_copies.hpp` |
| 文字 | `text_look.hpp`・`kerning.hpp`、`text3d/` の `text_mesh.hpp`・`text_animator.hpp`・`bevel.hpp`・`border.hpp` |
| 質感 | `material_edit.hpp`・`material_preset.hpp`・`pbr_set.hpp`、`text3d/` の `pbr.hpp`・`surface_shader.hpp`・`texture_map.hpp` |
| カメラ・ライト・影 | `camera_object.hpp`・`light.hpp`・`light_profile.hpp`・`shadow.hpp`・`light_caustics.hpp` |
| 空気の物 | `fog.hpp`・`volume.hpp`・`motes.hpp` (`scene3d/` はシーンの値、`text3d/` は式) |
| 一覧の操作・親子・元に戻す | `object_edit.hpp`・`hierarchy.hpp`・`history.hpp` |
| ギズモ・吸着・整列・数値の式 | `gizmo.hpp`・`arrange.hpp`・`number_input.hpp` |
| 本体のカメラ・3D配置 | `host_camera.hpp`・`host_space.hpp` |
