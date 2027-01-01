# どの処理がどのファイルにあるか

直す所・足す所を探すときの地図。機能ごとの作りと理由は、表の「文書」にある `docs/` を見る。
ファイルを足す・移すときは、この表も同じ PR で直す。

## 全体

| 場所 | 役割 |
|---|---|
| `core/` | 計算だけ (形・行列・アニメ・質感・光の式・保存)。`windows.h` と SDK は含めない。Linux の CI でテストする |
| `plugin/render/` | 自前の D3D11 の描画。シーンのことは知らず、渡された物 (`DrawItem`) と値 (`FrameParams`) を描く |
| `plugin/scene3d/` | プラグイン本体 (`scene3d.aux2`)。メディアオブジェクトとエディタ |
| `plugin/render_test/` | 見た目のテスト ([s4-warp.md](s4-warp.md))。描く部品はプラグインと同じもの。始めに、文字の項目のつなぎ (`text_items_check.cpp`) も確かめる |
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
| `renderer_effects.cpp` | 文字の質感の効果 (グラデーション・シャイン・模様・溝など): 文字ごとの値を、同じ中身は 1 組にまとめて GPU に置く。描くときの定数と、光線の先で引く表 | `prepare_effects`・`bind_effects`・`ensure_effect_table` | [m3-text.md](m3-text.md) |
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
| `texture_cache.*`・`image_file.*`・`env_loader.*` | 画像のファイルを読む・使い回す・裏で先に読む (`preload_texture`) | | [m1-material-design.md](m1-material-design.md) |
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
| `text_items.*` | ダイアログの「文字」の項目と、項目 ↔ 文字の見た目 ↔ キーの名前のつなぎ (`link_look`。項目を足したら、ここにも 1 行足す) |
| `glyph_factory.*` | 文字の字形を作る・無いフォントの名前を覚える (`missing_fonts`) |
| `height_images.*` | 高さの画像で形を彫るための画像 |
| `host_camera_module.*`・`scripts/*.cam2` | 本体のカメラ制御を受け取る |
| `host_space_gpu.*` | 3D配置 (本体の 3D 空間へ置く) の GPU 側 |
| `perf_run.*` | 重さの計測 ([performance.md](performance.md)) |
| `preset_hub.*` | プリセットの参照先: プロセスに 1 つの読み取り役 (`preset_reader`)、いつもの場所、シーンの見つからないファイルを参照先から探す所 (`find_missing_assets`) ([m2-presets.md](m2-presets.md)) |
| `common.*` | ログ・文字コード・ファイルの小さな部品 |

### エディタ

UI の決まりは [UI_GUIDE.md](UI_GUIDE.md)、画面の作り替え (01B) の状態と項目ごとの引っ越し先は [m3-ui.md](m3-ui.md)。エディタの状態は 1 つの構造体 `Editor` (実体は `g`)。中身は役割ごとのファイルに分けてある (M2-61)。
1 フレームの流れは `editor.cpp` の `frame` → `editor_shell.cpp` の `draw_ui` → 区画ごとの `draw_*` → キーの命令 (`run_shortcuts`)。

| ファイル | 中にある物 | 主な関数 | 文書 |
|---|---|---|---|
| `editor.hpp`・`editor.cpp` | 窓: D3D11 と ImGui の用意、1 フレームの流れ、窓のメッセージ、公開の関数 | `editor_create`・`window_proc`・`frame`・`prepare_keys` | |
| `editor_shell.cpp` | 画面の枠: 上の帯、左の道具、区画の並べ方と境目、作業の切り替え、視点を広げる。四角の計算は core の `editor_layout.hpp` | `draw_ui`・`draw_top_bar`・`draw_tools`・`set_workspace`・`toggle_wide_view` | [m3-ui.md](m3-ui.md) |
| `editor_keymap.cpp` | 命令の表: キーで動く操作の名前・効く場所・初めのキー・実行する関数。今のキー (設定で変えた分も) と、メニュー・説明に出す文字、窓に来たキーを誰に渡すか | `kCommands`・`run_shortcuts`・`menu_command`・`with_keys`・`route_key_message` | [m3-ui.md](m3-ui.md) |
| `key_input.*` | キーボード: 押されたキーの場所、Ctrl などの押し具合、今の配列の刻印 (日本語配列の「@」など)、`KeyCode` と ImGui のキーの対応 | `key_of_message`・`key_label`・`engraved_key`・`imgui_chord` | |
| `editor_messages.cpp` | 視点の下に重ねる知らせ: 注意 (6 秒)・エラー (直るまで)・途中の表示・処理時間 | `notify`・`notify_done`・`set_trouble`・`draw_messages` | |
| `editor_preferences.cpp` | エディタの設定の窓と、設定・画面の配置のファイル (`%APPDATA%\scene3d`)、スナップの刻みの欄 | `draw_settings_window`・`draw_snap_steps`・`load_preferences`・`save_preferences` | |
| `editor_preferences_presets.cpp` | エディタの設定の「プリセット」のページ: 参照先を足す・並べ替える・保存先と見る深さ、エクスプローラーからのドラッグ | `draw_presets_page`・`drop_places` | [m2-presets.md](m2-presets.md) |
| `editor_preferences_keys.cpp` | エディタの設定の「ショートカットキー」のページ: 一覧・探す・割り当て・重なりの答え・書き出しと読み込み | `draw_keys_page` | [m3-ui.md](m3-ui.md) |
| `editor_internal.hpp` | 下のファイルだけが使う共通の物: `Editor`、別のファイルから呼ぶ関数の宣言、2 つ以上のファイルが使う定数と構造体 | | |
| `editor_host.cpp` | 本体とのやり取り: 時間、シーンを開く・保存・確定・元に戻す、ダイアログの文字の項目の書き戻し | `open_document`・`commit`・`push_to_host`・`undo`・`refresh_look`・`update_shown` | [s1-editor.md](s1-editor.md)・[s4-dialog-items.md](s4-dialog-items.md) |
| `editor_commands.cpp` | オブジェクトの選択と、追加・複製・分割・グループ・親子・削除などの操作 | `select_object`・`picked_ids`・`add_*_later`・`duplicate_later`・`group_later`・`delete_later` | [s4-hierarchy.md](s4-hierarchy.md) |
| `editor_fields.cpp` | 設定の 1 行 (キーの印・数値・色・選ぶ一覧) と、変えた値の確定の見張り。見た目の部品は `ui_widgets.*` | `num_key`・`vec3_key`・`check`・`combo_enum`・`track` | |
| `editor_outliner.cpp` | 左の一覧: 検索、行、右クリックのメニュー | `draw_outliner`・`object_row`・`object_menu`・`rename_picked` | [m3-ui.md](m3-ui.md) |
| `editor_add_menu.cpp` | 追加メニュー: 分類・検索・最近・キーボード、種類ごとのアイコン。並べる物の表は core の `add_catalog.cpp` | `open_add_menu`・`draw_add_menu`・`kind_icon`・`add_item_later` | [m3-ui.md](m3-ui.md) |
| `editor_view.cpp` | 視点: 3D の絵、選択の枠、ライトとカメラの印、ドラッグで落とす所、マウスの操作、右クリックのメニュー。出力の枠と描く範囲の割り付けは core の `view_frame.hpp` | `render_view`・`draw_view`・`draw_view_picture`・`handle_view_mouse`・`surface_at` (マウスの所の面) | [m3-ui.md](m3-ui.md) |
| `editor_view_pivot.cpp` | 回り込みとホイールの中心: 選んだ物・カーソルの下・注視点のどれを、いつ決めるか。回している間の点。動かす計算は core の `view_pivot.hpp` | `begin_orbit`・`orbit_view`・`wheel_center`・`draw_orbit_center` | [m3-operation.md](m3-operation.md) |
| `editor_view_tools.cpp` | 視点の上に重ねる道具: 左上の「カメラ」と「表示」、上の真ん中のソロの印、右上の向きの印、右下のボタン、出力の枠の線 | `draw_view_tools`・`camera_menu`・`switch_camera`・`show_menu`・`draw_axis_mark`・`start_turn` | [m3-ui.md](m3-ui.md) |
| `editor_backdrop.cpp` | プレビューの背景の設定 (3 か所に同じものを出す) と、画像の読み込み | `draw_backdrop_settings`・`switch_backdrop`・`refresh_backdrop_image` | [m3-ui.md](m3-ui.md) |
| `editor_gizmo.cpp` | 視点のギズモ (移動・回転・拡大縮小・文字のカーニング)、吸着、外接直方体 | `handle_gizmo`・`draw_gizmo`・`snap_move`・`body_of` | [s4-gizmo.md](s4-gizmo.md) |
| `editor_timeline.cpp` | タイムライン: 時間の目盛りと再生位置の印、行、キー、出す範囲のバー | `draw_timeline`・`draw_ruler`・`seek_host` | [s2-timeline.md](s2-timeline.md) |
| `editor_playback.cpp` | エディタの再生 (進め方・次のコマの時刻に描かせるタイマー・止め方のメニュー) と、目盛りの上の再生範囲の帯。出すコマの計算は core の `play_range.hpp` | `start_playback`・`advance_playback`・`schedule_play_frame`・`draw_play_range`・`set_range_edge`・`start_prepared_playback` | [m3-operation.md](m3-operation.md) |
| `editor_play_cache.cpp` | 再生の先読み: 残したコマを探して出す・残してよい絵かを決める・メモリの上限・捨てる時。鍵と残し方は core の `picture_key.hpp`・`play_cache.hpp`、GPU との間は `picture_keeper.*` | `begin_play_picture`・`keep_play_picture`・`update_play_cache`・`clear_play_cache`・`follow_play_shapes` | [m3-operation.md](m3-operation.md) |
| `editor_play_ahead.cpp` | 再生の前に描いておく: 「範囲を先読みして再生」と、手を止めている間の先読み。視点の下の箱 (進み具合・大きさの選択) と、目盛りの下の青い線。段取りは core の `play_ahead.hpp`、残す所は `editor_play_cache.cpp` | `toggle_play_ahead`・`advance_play_ahead`・`check_idle_ahead`・`draw_play_ahead_box`・`draw_kept_frames` | [m3-operation.md](m3-operation.md) |
| `editor_timeline_bar.cpp` | タイムラインの上の行: 再生と時間、選んだキーの設定 (並べた形・1 つのボタンにまとめた形)。置き場所は core の `timeline_layout.hpp` | `draw_timeline_bar`・`draw_key_row`・`draw_key_menu` | [m3-ui.md](m3-ui.md) |
| `editor_curve.cpp` | イージングの曲線の窓 | `draw_curve_editor`・`open_curve_for_key` | [s2-timeline.md](s2-timeline.md) |
| `editor_path.cpp` | パスの窓 (押し出し・回転体の断面・スイープのレール) | `draw_path_editor`・`open_path_editor` | [s6-path.md](s6-path.md) |
| `editor_library.cpp` | 下の区画の「質感」「モデル」の一覧 (サムネイルの格子)、PBR セットの読み込み | `draw_material_panel`・`draw_model_panel` | [m1-material-design.md](m1-material-design.md) |
| `editor_presets.cpp` | プリセット: 質感のプリセットの鍵と操作、参照先の一覧の共通の部品 (検索と絞り込みの行・マス・保存・名前の変更・削除) | `show_shelf`・`shelf_tools`・`shelf_sections`・`item_thumb`・`save_preset_later`・`update_presets` | [m2-presets.md](m2-presets.md) |
| `editor_labels.cpp` | 値の名前 (タイムラインとコントロールの一覧に出す)、イージングの一覧。キーを打てる値を足したら、ここに名前を足す | `property_label_parts`・`ease_menu_items` | |

右の設定 (選んだ物ごとの画面):

| ファイル | 画面 | 主な関数 |
|---|---|---|
| `editor_inspector.cpp` | 入口 (左の縦のタブ・一番上の行・中身の窓) と、オブジェクトに共通の設定 (ピボット・親・出す範囲・整列)。タブの並びは core の `inspector_tabs.cpp` | `draw_inspector`・`object_tab_column`・`draw_object_inspector`・`draw_align_section` |
| `editor_inspector_overview.cpp` | シーンのタブの表 (一覧の「シーン」の行も同じ表) と、何も選んでいないときの「概要」 | `scene_tabs`・`scene_rows`・`draw_scene_overview` |
| `editor_inspector_text.cpp` | 3Dテキスト (ダイアログの文字・シーンの文字の項目。項目と値のつなぎは `text_items.*`)・カーニング | `draw_text_inspector`・`draw_scene_text_items`・`TextItemTarget`・`change_item`・`draw_group_items` |
| `editor_text_split.cpp` | 1文字ずつに分解・パーツずつに分解・輪郭をパスに変換 のメニューと知らせ、右の設定の「元の文字列」 | `text_split_menu`・`draw_text_part_section`・`deform_range_row` |
| `editor_text_pieces.cpp` | 文字分解: 右の設定の見出し、視点の色分けの線、パーツの選択 (Shift+クリック)・まとめる・分ける。分け方の表は `editor_host.cpp` の `piece_table_of` | `draw_text_pieces`・`draw_piece_lines`・`toggle_piece_at`・`watch_piece_edits` |
| `editor_inspector_text_anim.cpp` | 文字アニメのカードと、追加のメニュー | `draw_text_anim_cards`・`text_anim_rows`・`add_text_anim_menu` |
| `editor_cards.cpp` | 縦に積むカードの操作 (モディファイアと文字アニメで共通): 選ぶ・並べ替え・オンとオフ・右クリック・Delete。カードの見た目は `ui_panels.cpp` の `begin_card` | `draw_cards` |
| `editor_inspector_camera.cpp` | 視点とカメラ (場所・レンズ・ピント・ぼけ)・本体のカメラ制御 | `draw_camera_inspector`・`draw_camera_*_section` |
| `editor_inspector_light.cpp` | ライティング・ライト (場所・配光・影)・オブジェクトの影 | `draw_lighting_inspector`・`draw_light_*_section` |
| `editor_inspector_scene.cpp` | シーン全体: 効果・環境・大気・霧・コントロール・設定 | `draw_effects_inspector`・`draw_environment_inspector`・`draw_fog_inspector`・`draw_settings_inspector` |
| `editor_inspector_shape.cpp` | 図形・宝石・押し出し・回転体・スイープ | `draw_shape_section`・`draw_extrude_sections`・`draw_sweep_sections`・`bevel_profile_grid` |
| `editor_inspector_model.cpp` | 読み込んだモデル (ファイル・メッシュ・質感スロット) | `draw_model_sections` |
| `editor_inspector_modifiers.cpp` | モディファイア (変形・くり抜き・合体・散布) | `draw_modifier_cards`・`modifier_rows`・`add_modifier_menu`・`draw_scatter_modifier` |
| `editor_inspector_air.cpp` | 煙・雲、浮遊物 | `draw_volume_sections`・`draw_motes_sections` |
| `editor_inspector_material.cpp` | 質感 (値・テクスチャ・シェーダー)、質感の枠の行、割り当て、ドラッグ | `draw_material_inspector`・`slot_material_row`・`drop_material_later` |

エディタの部品:

| ファイル | 役割 |
|---|---|
| `ui_theme.*` | 色・大きさなどの見た目の値 |
| `ui_widgets.*` | 共通の部品。宣言は全部 `ui_widgets.hpp`。中身は、値の部品 (数値の欄・スイッチ・選ぶ一覧)・ボタン・行・文がここ |
| `ui_panels.cpp` | まとまりの部品の中身: 見出し (`section`)・形を選ぶ格子 (`choice_grid`)・絵で選ぶ格子 (`picture_grid`)・アイコンのボタン・縦のタブ・一番上の行 (`title_row`)・オンとオフのまとめ (`switch_row`)・カード (`begin_card`)・視点の上に重ねる箱 (`begin_overlay`)・時間のかかる作業の箱 (`task_box`) |
| `ui_list.cpp` | 探す・並べる部品の中身: 探す欄 (`search_input`)・一覧の行 (`icon_row`)・絵の並ぶメニュー (`menu_cell`)・種類を選んで足すメニュー (`menu_entry`)・押してほしいボタン (`primary_button`)・見えている分だけを作る格子 (`CellGrid`) |
| `ui_keys.cpp` | ショートカットキーの割り当ての行: キーの札と、キーを待つ欄 (`key_row`・`key_field`)・重なりの答え (`key_answers`)・一覧の題 (`list_heading`) |
| `ui_places.cpp` | 参照先の行 (`place_row`) |
| `ui_window.cpp` | 浮かべる窓の枠 (`begin_window`)・何も無い画面の案内 (`empty_state`) |
| `ui_color.cpp` | 色の欄 (`color_edit`)・色見本 (`color_swatches`)・色を選ぶ窓。色の計算は core の `color_pick.hpp` |
| `ui_icons.*` | 線のアイコン (24×24 のマス、太さ 1.6)。足すときは `Icon` に名前、`draw_icon` に線 |
| `view_grid_gpu.*` | 視点のグリッド |
| `picture_keeper.*` | 視点の絵 (とグリッド用の奥行き) を GPU から読み戻して裏で詰める・残した絵を視点へ書く (先読み。縦横半分の絵は広げる) |
| `view_backdrop.*` | プレビューの背景を描く・画像を裏で読む・背景の明るさで線の色を分ける (`by_tone`) |
| `material_thumbs.*` | シーンの質感と、用意してある質感の小さな絵 |
| `preset_thumbs.*` | 参照先の質感・モデル・環境マップの小さな絵: 裏で読み・作り、ファイルに残す |
| `preset_shelf.*` | 1 つの種類の一覧の中身 (`PresetShelf`): 参照先ごとの並び・検索・保存・名前の変更・削除。裏で行うファイルの操作 (`BackgroundTasks`) |
| `perf_panel.*` | 「計測」の画面 (エディタの設定の「計測」) |

### エディタに新しい画面を足すとき

1. 中身は新しい `editor_<画面>.cpp` に書き、`CMakeLists.txt` に足す。前からのファイルには、呼び出しだけを足す。
2. 別のファイルから呼ぶ関数だけを `editor_internal.hpp` で宣言する (既定の引数も宣言の側に書く)。そのファイルだけの物は、無名の名前空間に置く。
3. 画面をまたいで覚える値は `Editor` に足す。1 つの画面の中だけの値は、その `.cpp` に置く。シーンに入らない好みの値は core の `EditorSettings`、
   区画の大きさやタブは `EditorArrangement` に足すと、ファイルに保存される。
4. シーンの値を変えたら `track`、一覧の並びや中身を変えたら `structure_changed` を呼ぶ。保存と元に戻すは、フレームの終わりにまとめて行われる。
   ファイルを選ぶ窓や本体への書き込みは、`later` でフレームの外に出す。
5. キーで動く操作は、`editor_internal.hpp` の `Command` と `editor_keymap.cpp` の `kCommands` に足す。ほかのファイルで `IsKeyPressed` を書かない
   (別の窓の中だけのキーは除く)。「ショートカットキー」のページには、表の並びのまま自動で出る (まとまりは `editor_preferences_keys.cpp` の `kGroups`)。知らせは `notify`、直るまで残すエラーは `set_trouble`。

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
| 文字 | `text_look.hpp` (見た目の値 → 質感と効果。ダイアログの文字)・`scene_text.hpp` (シーンの文字: 描く前の組み立て・文字列のキー・フォントの名前)・`text_style.hpp` (見た目の値)・`text_style_fields.hpp` (値の名前の表。保存とキーが使う。値を足したら、ここにも足す)・`text_anim_edit.hpp` (エディタの文字アニメを、掛ける文字ごとに引く・並べ替える・消す)・`text_split.hpp` (1文字ずつに分解・輪郭をパスに。キーやコントロールの行き先もここ)・`path_union.hpp` (重なった画を 1 つの輪郭に)・`text_pieces.hpp` (文字分解: オブジェクトから分け方の表を作る・手で直す・使えない理由)・`piece_lines.hpp` (視点に出すパーツの線と、クリックの当たり)・`kerning.hpp` ([m3-text.md](m3-text.md))、`text3d/` の `text_effects.hpp` (描画に渡す効果 1 組)・`text_mesh.hpp`・`text_part.hpp` (分けた文字の、元の文字列での範囲と順番)・`pieces.hpp` (字形をパーツに分ける・順番。三角形の振り分けは `core/src/piece_mesh.cpp`)・`text_animator.hpp`・`bevel.hpp`・`border.hpp` |
| 質感 | `material_edit.hpp`・`material_preset.hpp`・`pbr_set.hpp`、`text3d/` の `pbr.hpp`・`surface_shader.hpp`・`texture_map.hpp` |
| プリセットと参照先 | `preset_library.hpp` (1 つのプリセットの保存と読み込み)・`preset_places.hpp` (参照先の設定)・`preset_reader.hpp` (裏で読む)・`preset_groups.hpp` (一覧の並び)・`asset_index.hpp` (ファイルの場所の索引)・`io_thread.hpp` (止まるかもしれない読み書き)・`thumb_cache.hpp` (小さな絵を残すファイル) ([m2-presets.md](m2-presets.md)) |
| カメラ・ライト・影 | `camera_object.hpp`・`light.hpp`・`light_profile.hpp`・`shadow.hpp`・`light_caustics.hpp` |
| 空気の物 | `fog.hpp`・`volume.hpp`・`motes.hpp` (`scene3d/` はシーンの値、`text3d/` は式) |
| 一覧の操作・親子・元に戻す | `object_edit.hpp`・`hierarchy.hpp`・`history.hpp` |
| ソロ表示 (選んだ物だけを視点に出す) | `solo.hpp` (だれを出すか)。描く・当たる・吸着・照らす所は `frame.hpp` の `is_shown`、計算だけに使う所は `is_visible` ([m3-operation.md](m3-operation.md)) |
| 追加できる物の表 (名前・分類・別名)・文字の検索 | `add_catalog.hpp`・`text_search.hpp` |
| エディタの画面の割り付け・設定・プレビューのまとめ | `editor_layout.hpp`・`editor_settings.hpp`・`preview_quality.hpp` |
| ショートカットキーの割り当て (重なり・入れ替え・ファイル・文の中のキー) | `key_bindings.hpp` |
| タイムラインの上の行・名前の列・時間の目盛り・再生範囲のつまみの置き場所 | `timeline_layout.hpp` |
| 再生範囲と、エディタの再生で出すコマ | `play_range.hpp` ([m3-operation.md](m3-operation.md)) |
| 再生の先読み | `play_cache.hpp` (残す・引く・捨てる順・上限)・`picture_key.hpp` (同じ絵かどうかの鍵。描く値を足したら、ここにも足す)・`picture_pack.hpp` (絵を劣化なしで詰める)・`play_ahead.hpp` (先に描く段取り・コマの番号と鍵の表・青い線・残り時間) ([m3-operation.md](m3-operation.md)) |
| 質感・モデルの一覧の上の行の置き場所 | `library_layout.hpp` |
| 色を選ぶ窓の計算 (HSV・16 進) | `color_pick.hpp` |
| 右の設定のタブの並び・効果のオンとオフ | `inspector_tabs.hpp`・`effect_switch.hpp` |
| 視点の出力の枠・向きの印・プレビューの背景 | `view_frame.hpp`・`view_axes.hpp`・`preview_background.hpp` |
| 視点の回り込みとホイールの中心 | `view_pivot.hpp` ([m3-operation.md](m3-operation.md)) |
| ギズモ・吸着・整列・数値の式 | `gizmo.hpp`・`arrange.hpp`・`number_input.hpp` |
| 本体のカメラ・3D配置 | `host_camera.hpp`・`host_space.hpp` |
