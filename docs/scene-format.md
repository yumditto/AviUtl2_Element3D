# シーンファイルの形式 (format 7)

3Dエディタで作ったシーンの JSON (UTF-8)。メディアオブジェクト「3Dシーン」の見えない項目「シーンデータ」に 1 行で入れる
(12/09 からファイルにはしない。書き出し・読み込みを付けるときの拡張子は仮に `.t3dscene`)。
読み書きは `core/include/scene3d/scene_io.hpp`、データは `scene.hpp`、キーフレームの計算は `animation.hpp`。

## 決まり
- 先頭の `format` で版を管理する。今は `7` (版 4 でライトをオブジェクトにした。docs/s4-lights.md。版 5 で質感は全部の値を書くようにした。docs/m1-material-design.md。版 6 でカメラをオブジェクトにした。M2-1、docs/camera-link.md。版 7 で質感を割り当てていない前面 (表) の見た目を金から白 (非金属) にした。版 6 以前を読むと金の質感を割り当てて見た目を保つ。M2-12)。無い・新しすぎる版は読まない。古い版は読み込み時に新しい版へ直す
  (版 1 → 2 で何を直すかは docs/s4-scene.md)。
- 書かれていない項目は既定値。知らない項目・型が違う値は **警告して読み飛ばす** (壊れたファイルでも開けるように)。
- 中身 (質感・オブジェクト・カメラ・ライト・コントロール・文字アニメ) にはすべて重ならない `id` を振る。
  `environment` と `.` を含む id は使えない。番号は `next_id` から取り、消した id は使い回さない (docs/s4-scene.md)。
- `_text` はダイアログの文字の枠 (id・名前・親・表示・ロックと、0 でなければ `transform` の `pivot`、割り当てた一覧の質感があれば `materials` {`front` `bevel` `side` `back`} と `borders` [{`material`}] の割り当てた枠だけを書く (M1-10。割り当てた枠はダイアログの質感より優先)。ほかに `shadow` `deforms` `kerning` など、ダイアログに項目の無いもの。位置・回転・拡大率はダイアログの「文字の配置」。S4-3)。**項目があるときだけダイアログの文字を描く** (版 3。一覧の「3Dテキスト」で追加・削除)。`_text_` で始まる id は予約。
- 座標は x 右・y 下・z 奥、1 単位 = 視点距離の面で 1px (3Dtext と同じ)。回転は度で X → Y → Z。
- 文字の形はフォントと設定から毎回作るのでファイルには入れない。
- 質感の枠 (`materials`・`borders[].material` など) は、割り当てていなければ書かない。前面 (表。モデルは 1 つ目の質感) が空なら「なし」= 白 (非金属)、
  ほかの枠が空なら前面と同じ (背面は側面と同じ)。

## 中身

| キー | 中身 |
|---|---|
| `next_id` | 次に使う id の番号 (無ければ今ある一番大きい番号 + 1) |
| `settings` | `width` `height` `fps` `duration` (秒) |
| `materials[]` | `id` `name` `preset` (`gold` `silver` `copper` `chrome` `redMetal` `blueMetal` `greenMetal` `colorMetal` `pinkGold` `whitePlastic` `blackPlastic` `crystal` `diamond` `aluminum` `glass` `plastic` `rubber` `ceramic` `wood` `concrete` `emissive` `hologram`、宝石 (M2-44) `ruby` `garnet` `pinkSapphire` `roseQuartz` `topaz` `citrine` `peridot` `emerald` `paraiba` `aquamarine` `sapphire` `tanzanite` `amethyst` `smokyQuartz`。作ったときのプリセットの表示用) `base_color` `metallic` `roughness` `emission` (発光色) と、既定値と違うときだけ `opacity` (1) `specular` (1) `ior` (1.5) `occlusion` (1) `normal_scale` (1) `height_scale` (0.05。高さの強さ = 画像の白と黒の差の深さ、画像 1 枚の大きさに対する割合、M1-11) `relief` (false。形も凹凸 = 高さの画像の分だけ形を彫る、M2-29) `transmission` (0) `refraction` (1) `dispersion` (0) `thickness` (0) `see_through` (0) `iridescence` (0) `film_thickness` (400) `emission_strength` (1) `emission_edge` (0。フレネル: 発光が輪郭ほど強くなる割合、M1-8) `alpha_mode` (`opaque` / `mask` / `blend`) `alpha_cutoff` (0.5) `double_sided` (false) `projection` (`uv` / `planar` 平面 / `box` 三面投影。既定 `uv`、M1-4) (版 5、M1-1。括弧は既定値)。シェーダーの種類 (M2-26、docs/m2-shader-types.md) は標準でないときだけ `shader` (`clearcoat` `hairline` `glitter` `velvet` `subsurface` `fresnel` `toon` `halftone` `flat`)、種類の値は初めの値から変えたときだけ `toon` {`steps` `border` `softness` `highlight` `shadow_color`} `fresnel` {`color` `brightness` `strength` `power`} `velvet` {`color` `strength` `roughness`} と、M2-27 の `clearcoat` {`color` `strength` `roughness`} `hairline` {`anisotropy` `angle` (度) `streak` `size` (px) `shape` (`straight` / `circle_z` / `circle_y`)} `glitter` {`color` `density` `size` (px) `strength` `spread`} `subsurface` {`color` `strength` `spread` `through`} `halftone` {`color` `size` (画面の高さ 1080 のときの px) `angle` (度) `border` `highlight`} (選んでいない種類の値も残す。色はリニア)。**版 5 は値をプリセットから取らない**。版 4 以前は `preset` の全部の値 (透過・屈折率・分散・透けて見える割合・虹色も) から始めて、書かれた基本の 4 つで上書きし、版 5 の値に直す。使われていない質感も残す (一覧の「未使用」)。画像 (M1-5) は `textures` {`base_color` `metallic` `roughness` `metallic_roughness` (B = 金属感・G = 粗さ) `normal` `occlusion` `emission` `opacity` `height` (明るいほど高い、M1-11)} に入れたスロットだけ書く: `file` {`path` `abs`、モデルに埋め込まれた画像なら `image` (0 から数えた番号。`path` はモデルのファイル。M1-9)} (`path` が `builtin:wood_color` のように `builtin:` で始まるものは内蔵の画像 = ファイルではなく計算で作る。M1-8) と、既定値と違うときだけ `enabled` (true) `strength` (1。法線・AO・高さは `normal_scale`・`occlusion`・`height_scale` を使う) `scale` ([1, 1]) `offset` ([0, 0]) `rotation` (0、度・時計回り) `wrap` (`repeat` / `mirror` / `clamp`) `channel` (0 = R〜3 = A) `invert` (false。法線は DirectX 式、粗さは光沢の画像、高さは深さの画像)。キーは `<id>.tex.<スロット>.offset` `.scale` `.rotation` `.strength` |
| `objects[]` | `id` `name` `type` (`empty` / `text` / `shape` / `light` / `model` / `extrude` / `revolve` / `sweep` / `camera`) `parent` `visible` `time_in` `time_out` (出す範囲の秒。M2-5。既定 (0 から終わりなし) でなければ書く。`time_out` が負なら終わりなし) `transform` {`position` `rotation` `scale` `pivot` (S4-3、0 なら書かない。docs/s4-gizmo.md)}。文字は `text` {`string`（制御文字 `<s>` `<p>` を含んでよい。docs/s5-text.md S5-5） `font` `size` `depth` `letter_spacing` `line_spacing` `align`} `bevel` {`profile` `width` `depth` `segments` `sides` `quality` `notch` (`round` くびれを円弧 / `sharp` 角)} `borders[]` {`width` `material`} `materials` {`front` `bevel` `side` `back`}、文字ごとのカーニングがあるときだけ `kerning` {`text` (番号を付けたときの制御文字を除いた文字列。今の文字列と違えば、変わった所より後ろの番号をずらして合わせる) `letters[]` {`id` (オブジェクトの中で一意。`k1` など) `index` (制御文字を除いた文字列の位置) `x` (その文字から行の終わりまでをずらす px) `y` (その文字だけを上下にずらす px、下が +)}} (M2-10、docs/s5-text.md。`_text` も)。図形 (S4-2、docs/s4-shapes.md) は `shape` {`kind` (`box` `sphere` `cylinder` `cone` `plane` `torus` `gem` `quartz`) `size` `segments` `rings` `roundness` `round_segments` `size_link` (大きさのリンク。オンのときだけ true。形には効かない。M2-11)、宝石は `gem` {`cut` (`round` `princess` `emerald` `cushion` `marquise` `pear` `heart` `trilliant` `rose` `briolette`) `table` `crown` `girdle` (%)}、水晶は `quartz` {`sides` `tip` (%) `double_ended` `irregular` (%) `count` `spread` (度) `seed`} (M2-43、docs/m2-gems.md。どちらもその種類のときか、初めの値と違うときだけ書く)} と `materials` {`front`}。ライト (S4-5、docs/s4-lights.md) は `light` {`type` (`directional` `point` `spot` `area` `ambient`) `color` (sRGB) `intensity`、スポットは `cone` (度) `feather` (%)、エリアは `area_shape` (`rectangle` `disc`) `width` `height`、ポイント・スポット・エリアは `falloff` (`none` `smooth` `inverseSquare`) `radius` `falloff_distance`、環境光のほかは `shadow` {`cast` `darkness` (%) `diffusion` (px) `caustics` (%。集光模様。100 なら書かない。M2-37、docs/m2-crystal.md)} (S4-6、docs/s4-shadows.md。無ければ影なし) `fog` (霧を照らす強さ %。100 なら書かない。M2-54、docs/m2-volume.md)、注視点を向けるときは `aim`: true と `target` (位置と同じ座標。M2-3、docs/s4-lights.md。どちらもオンか値があるときだけ書く)、配光を使うときは `ies` {`path` `abs`} (IES ファイル。`environment.file` と同じ形。ポイント・スポットだけが使う。M2-23)}。場所は `transform.position`、照らす向きは `transform.rotation` (回転 0 で +Z)。ライトでないもの (`_text` も) は既定と違うときだけ `shadow` {`cast` `receive` `only`} (S4-6)。読み込んだモデル (S4-7、docs/s4-models.md) は `model` {`file` {`path` `abs`} `fit` `size` `units` `double_sided` (true のときだけ) `depth` `materials` [質感の id (ファイルの質感の順。SVG は色の順)]、追加した質感スロットがあるときだけ `slots` [{`id` (オブジェクトの中で一意。`s1` など) `material` (質感の id。無ければ質感 1 と同じ)}]、メッシュの割り当てがあるときだけ `meshes` [{`mesh` (ファイルのメッシュの名前) `slot` (`slots` の id)}] と、glTF なら `plain_names`: true (名前の JSON のエスケープを直して書いている印。無ければ前の形 (「赤」が `\u8d64`) なので、読み込み時に直す) (M1-7、docs/m1-material-design.md 4.12)} と `bevel` (SVG の押し出し。文字と同じ書き方)。押し出し (S6-1・S6-2、docs/s6-extrude.md・docs/s6-path.md) は `extrude` {`kind` (`rectangle` `ellipse` `polygon` `star` `heart` `path`) `size` `sides` `inner` `corner` `frame` `path` (パスのときだけ: [{`points`: [[x, y, 入るハンドル x, y, 出るハンドル x, y, なめらかなら 1], …]}, …]。ハンドルは点からの差)} と、文字と同じ `bevel` `borders` `border_join` `materials`。回転体 (S6-3、docs/s6-revolve.md) は `revolve` {`path` (押し出しのパスと同じ書き方。開いた輪郭は `closed`: false) `angle` (度) `segments`} と `materials` {`front` (表) `side` (切り口) `back` (裏)}。スイープ (S6-4、docs/s6-sweep.md) は `sweep` {`section` `rail` (どちらもパスと同じ書き方) `start` `end` (%) `twist` (度) `scale` (%)、断面「円」のときだけ `section_kind`: `circle` と `radius` (px)、端を丸めるときだけ `round_ends`: true (M2-7)、奥行き・巻き数があるときだけ `depth` (レール 1 周で奥へ進む px) `turns` (閉じたレールを回る数、1〜100。12/22 螺旋。docs/s6-sweep.md)、初めの値でないときだけ `coil_start` `coil_end` (巻き始め・巻き終わりのレールの大きさ %、0〜1000。既定 100) `coil_start_range` `coil_end_range` (大きさが変わる長さ %、1〜100。既定 50。M2-16)} と、回転体と同じ `materials`。カメラ (版 6。M2-1) は `camera` {`target` (注視点。位置と同じ座標 = 親があれば親の座標) `aim` (注視点を向ける。オフのときだけ false。M2-1c) `fov` (縦・度) `roll` (傾き・度。0 なら書かない) `focus` (ピントの距離。0 以下なら注視点) `aperture` (ぼけの強さ = 一番ぼけた所の半径、出力の px) `focus_range` `focus_falloff` `dof` (被写界深度の有効。無ければ M2-25b より前のデータ)、初めの値でないときだけ `focus_target` (`look_at` 注視点 / `distance` 距離 / `object` オブジェクト。既定 `distance`) `focus_object` (id) `focus_offset` (px) `pull_target` (ピント送りの送り先。`none` か `focus_target` と同じ。既定 `none`) `pull_focus` (px。既定 1000) `pull_object` (id) `pull` (%) `blur_mode` (`amount` ぼけの強さ / `lens` 絞り。既定 `amount`) `f_stop` (F 値。既定 2.8) `blur_max` (最大ぼけ半径、px。既定 100) `blur_near` (手前のぼけ、%。既定 100) `aperture_shape` (`circle` 円 / `polygon` 多角形。既定 `circle`) `blades` (羽根の枚数。既定 6) `blade_rotation` (度) `blade_round` (丸み、%) `bokeh_aspect` (幅 ÷ 高さ。既定 1) `bokeh_rim` (縁の明るさ、%)。M2-25、docs/m2-dof.md}。場所は `transform.position`。拡大率は使わない。向きは `aim` がオン (既定) なら注視点、オフなら `transform.rotation` (ライトと同じく回転 0 で +Z。注視点までの距離はピントの距離が 0 のときに使う)。形のあるもの (`_text` も) と くり抜き・合体のグループ (M2-17) は変形があるときだけ `deforms[]` {`id` (オブジェクトの中で一意。`d1` など) `type` (`bend` `twist` `taper` `wave` `noise`) `axis` (`x` `y` `z`) `enabled` (オフのときだけ false) `amount` (曲げ・ねじり 度 / 先細り % / 波打ち・ノイズ px) `direction` (曲げ・波打ち、度) `base` (%) `wavelength` (px) `phase` (度) (この 2 つは波打ちとノイズ)。ノイズ (M2-28) は `axis` `base` が無く、`noise` (`smooth` / `ridged`) `detail` (1〜4) `axes` [X, Y, Z] (軸ごとの強さ %) `offset` [X, Y, Z] (模様の位置 px)} (S6-5、docs/s6-deform.md。上から順に掛ける・8 つまで (M2-45。前の版は 5 つめから後を読まない))。形のあるものの `deforms[]` には「くり抜き・合体」の段も入る: {`id` `type`: `boolean` `op` (`subtract` 引く / `union` 足す / `intersect` 重なり) `object` (組み合わせる形。直接の子の id) `enabled` `amount`: 0 (前の版が曲げと読まないため)} (M2-46、docs/m2-modifiers.md。変形とは別に 16 まで。指す形が無い段は読み込みで消す。くり抜き・合体のグループの `deforms[]` にも入り、`object` はくり抜き・合体のグループでもよい (M2-47))。「散布」の段も入る: {`id` `type`: `scatter` `enabled` `area` (`box` / `cylinder` / `sphere` / `surface` オブジェクトの表面。M2-50) `size` [横, 縦, 奥行き px] `by` (`count` 数 / `density` 密度) `count` `density` (100 px の立方体の中の数) `spacing` (px) `seed` `rotation` `rotation_random` (± 度) `scale_min` `scale_max` (%) `amount`: 0} (M2-49、docs/m2-scatter.md。表面に置くときは `surface` (置くオブジェクトの id。空 = 未選択) `facing` (`all` すべて / `up` 上 / `front` 正面) `slope` (傾きの上限、度) `align` (面に沿わせる、%) `contact` (`bottom` 底 / `back` 背面 / `pivot` ピボット) `lift` (面からの高さ、px)。`area` が `surface` のときか、初めの値でないときだけ書く。グループの散布 (M2-51) は `mix` (true = 中の物を混ぜる。既定 false = まとめる) `weights[]` {`object` (直接の子の id) `weight` (選ばれる割合。書いていない子は 1)}。初めの値でないときだけ書く。`preview` (プレビューで描く写しの割合、1〜100%。出力では使わない。100 でないときだけ書く。M2-53)。ふつうのグループの `deforms[]` で使うのは「散布」とそれより後ろの変形だけ。1 つまで。くり抜き・合体の段より前にあれば、読み込みで後ろへ移す)。くり抜き・合体 (S6-6、docs/s6-boolean.md): グループ (`empty`) は `boolean`: true のとき中の形 (直接の子) を組み合わせる。中の形は「引く」でないときだけ `boolean_op` (`union` 足す / `intersect` 重なり。既定 `subtract` 引く)。一覧 (並び) の 1 つめが元 |
| `active_camera` | 描画カメラ (本体に出すカメラ) のオブジェクトの id。空・見つからなければ一覧の先頭のカメラ。カメラが 1 つも無ければ正面 1000 の既定のカメラで描く |
| `cameras[]` | 版 5 以前だけ。`id` `name` `position` `target` `fov` `roll` `focus` `aperture` `focus_range` `focus_falloff`。読み込み時に `camera` のオブジェクト (id・名前・キー・コントロールはそのまま) にして一覧の最後に足す (M2-1) |
| `lights[]` | 版 3 以前だけ。`id` `name` `type` (`directional` `point` `spot`) `color` `intensity` `position` `direction` `cone`。読み込み時に `light` のオブジェクトへ直す (docs/s4-lights.md) |
| `environment` | `preset` (`studio` `warm` `neon` `sky` `dark` `atmosphere`) `file` {`path` (プロジェクトのフォルダからの相対、できなければ絶対) `abs` (選んだときの絶対パス、`path` と同じなら書かない)}。版 1 の文字列も読む `resolution` (画像の横の細かさ 1024 / 2048 / 4096。1024 なら書かない。M1-5b) `intensity` `rotation` `adjust` {`tilt_x` `tilt_z` (度) `reflection` `diffuse` `saturation` `contrast` (倍率) `color` (sRGB)} (詳しい調節。全部初めの値なら書かない。M2-21) `atmosphere` {`sun_elevation` `sun_size` (度) `air` `dust` `ozone` (倍率) `ground` (sRGB) `sun_light` `sun_intensity` (倍率) `sun_shadows`} (大気。`preset` が `atmosphere` のときだけ使う。全部初めの値なら書かない。M2-22) `background` {`show` `blur` `brightness` `opacity` (0〜1、`brightness` は倍率)} (背景に出す。初めの値なら書かない。M2-20) |
| `fog` | 霧と光の筋 (M2-54、docs/m2-volume.md)。`enabled` `color` (sRGB) `density` (1000 px 先の物が隠れる割合、%) `start` `range` (視点からの距離、px) `height_base` (Y) `height_fade` (px。0 ならどの高さも同じ) `noise` (%) `noise_size` (px) `noise_speed` [X, Y, Z] (px/秒) `noise_change` (度/秒) `light` `anisotropy` (−95〜95) `ambient` `glow` (%)。全部初めの値なら書かない |
| `effects` | `exposure` `bloom` {`intensity` `threshold` `scatter`} `glint` {`intensity` `threshold` `rays` `angle` `length` `spacing`} `ao` (すき間の陰り) {`strength` 0〜1 `radius`}。`shadow` (効果の影) は 12/13 に削除 (古いデータにあっても黙って捨てる) |
| `render` | `preview` / `final` それぞれ {`msaa` `ssaa` `shadow_map` (影の解像度 1024 / 2048 / 4096。S4-6) `dof` (被写界深度の品質。`light` 軽い / `standard` 標準 / `high` 高品質。標準でないときだけ書く。M2-25) `dof_views` (高品質のときの描く回数。19 / 37 / 61 / 91。37 でないときだけ書く。M2-25d) `crystal` (クリスタルなど、光が通る質感の描き方。`light` 軽い / `standard` 標準 / `high` 高品質。無ければ軽い = M2-35 より前と同じ絵。軽いでないときだけ書く。新しく作るシーンは `preview` が標準、`final` が高品質。M2-35、docs/m2-crystal.md) `reflection` (金属・つやのある面に、ほかのオブジェクトを映すか。`off` なし / `standard` 標準 / `high` 高品質。無ければなし = M2-39 より前と同じ絵。なしでないときだけ書く。新しく作るシーンは `preview` が標準、`final` が高品質。M2-39、docs/m2-reflection.md) `fog` (霧の細かさ。`light` 軽い / `standard` 標準 / `high` 高品質。標準でないときだけ書く。新しく作るシーンは `preview` が標準、`final` が高品質。M2-54、docs/m2-volume.md) `ray_passes` (レイトレーシングで描く回数。1〜1024。0 = 使わない。0 でないときだけ書く。エディタで選べるのは `final` だけで、16 / 32 / 64 / 128 / 256。試作。M2-34、docs/m2-raytracing.md)} |
| `animation[]` | `target` (`"<id>.<プロパティ>"`) `keys[]` {`t` (秒) `v` (値の配列。1 次元なら数でもよい) と動き方 (下の「イージング」)} |
| `controls[]` | `id` `name` `default` `min` `max` `bindings[]` {`target` `index` `scale` `offset`}。本体の「コントロール1〜4」に順に対応 |
| `text_animators[]` | 文字アニメ (エディタ、最大 4 つ、上から順に重ねる。無ければ書かない)。`id` `name` `enabled` `kind` (`entrance` 登場・退場 / `delay` ディレイ / `arc` 弧に並べる / `wiggle` ゆらぎ / `wave` 波 / `scatter` ばらつき / `range` 範囲 / `typewriter` タイプライター) `unit` (`characters` `charactersExcludingSpaces` `words` `lines` `whole`) `order` (`forward` `reverse` `random` `centerOut` `outsideIn`) `seed`、登場・退場は `direction` (`in` `out`) `start` `duration` (秒、シーン時間) `overlap` (%) と動き方 (キーと同じ `ease` `bezier` `curve` `reverse` `elastic` `bounce`。前の形式の `easing` も読む)、ディレイは `delay` (秒)、弧に並べるは `bend` (度) `bend_direction` (度) `arc_rotate` (度) `arc_align` と `pivot` (変形の値は使わない)、ゆらぎは `wiggle_speed` (回/秒) `wiggle_correlation` (%) `wiggle_scale` (%、拡大率の揺れ幅) と揺れ幅の `position` `rotation`、波は `wiggle_speed` (回/秒、負で逆へ進む) `wave_length` (1 つの波の単位の数、0 で全部同じ) `wiggle_scale` (%) と揺れ幅の `position` `rotation`、ばらつきは `wiggle_scale` (%) `scatter_opacity` (%) と幅の `position` `rotation` (`seed` で決まる、時間で変わらない)、範囲は `range_start` `range_end` `range_offset` (%、0 = 順番の先頭) `range_shape` (`square` `rampUp` `rampDown` `triangle` `round` `smooth`) と範囲の中の変形、タイプライターは `direction` `start` (秒) `type_speed` (単位/秒) `type_fade` (秒) (変形の値は使わない)、共通の変形 `position` `rotation` `scale` (%) `opacity` (%) `pivot` |

### アニメできるプロパティ
- オブジェクト: `position` `rotation` `scale`、文字は `text.size` `text.depth` `text.letter_spacing` `text.line_spacing`
  `bevel.width` `bevel.depth` `borders.<番号>.width` (この 7 つは形を作り直すので「重い」)、図形は `shape.size` `shape.roundness` `shape.gem.table` `shape.gem.crown` `shape.gem.girdle` `shape.quartz.tip` `shape.quartz.irregular` `shape.quartz.spread` (`gem` は宝石、`quartz` は水晶だけ)、モデルは `model.depth` `bevel.width` `bevel.depth` (SVG の押し出し。形を作り直すので「重い」)
- 文字ごとのカーニング (M2-10): `kern.<カーニングの id>` (横・縦の 2 つ。形を作り直す)
- 変形 (S6-5): `deform.<変形の id>.amount` `deform.<id>.base`、曲げ・波打ちは `deform.<id>.direction`、波打ち・ノイズは `deform.<id>.wavelength` `deform.<id>.phase`、ノイズは `deform.<id>.axes` `deform.<id>.offset` (3 つの値。`base` は無い) (形を作り直さない)
- 散布 (M2-49): `deform.<散布の id>.size` `.count` `.density` `.spacing` `.rotation` `.rotation_random` `.scale_min` `.scale_max`、表面に置くとき (M2-50) は `.slope` `.align` `.lift`
- カメラ (オブジェクト。M2-1): `position` `target` `rotation` (注視点を向けないとき。M2-1c) `fov` `roll` `focus` `aperture` `focus_range` `focus_falloff` (版 5 以前のカメラのキーと同じ名前)
- ライト (オブジェクト): `position` `rotation` と `light.color` `light.intensity` `light.cone` `light.feather` `light.width` `light.height`
  `light.radius` `light.falloff_distance` `light.shadow_darkness` `light.shadow_diffusion` `light.caustics` (M2-37) `light.fog` (M2-54) `light.target` (M2-3) (版 3 以前の `color` `intensity` `cone` `direction` は読み込み時に直す)
- 質感: `base_color` `emission` `metallic` `roughness`、版 5 から `opacity` `specular` `ior` `transmission` `refraction` `dispersion` `thickness` `see_through` `emission_strength` `emission_edge` (M1-8) `normal_scale` `occlusion`、`iridescence` `film_thickness` `alpha_cutoff` (M1-10)、`height_scale` (M1-11)、シェーダーの種類の値 (M2-26。その種類を選んでいるときだけ一覧に出る) `toon.border` `toon.softness` `toon.highlight` `toon.shadow_color` `fresnel.color` `fresnel.brightness` `fresnel.strength` `fresnel.power` `velvet.color` `velvet.strength` `velvet.roughness`、M2-27 の `clearcoat.` `hairline.` (`shape` のほか) `glitter.` `subsurface.` `halftone.` の全部の値
- 環境: `environment.intensity` `environment.rotation` `environment.tilt_x` `environment.tilt_z` `environment.reflection` `environment.diffuse` `environment.color` `environment.saturation` `environment.contrast` `environment.atmosphere.sun_elevation` `environment.atmosphere.sun_size` `environment.atmosphere.sun_intensity` `environment.atmosphere.air` `environment.atmosphere.dust` `environment.atmosphere.ozone` `environment.atmosphere.ground` (この 7 つは大気) `environment.background.blur` `environment.background.brightness` `environment.background.opacity`
- 霧 (M2-54): `fog.color` `fog.density` `fog.start` `fog.range` `fog.height_base` `fog.height_fade` `fog.noise` `fog.noise_size` `fog.noise_speed` `fog.noise_change` `fog.light` `fog.anisotropy` `fog.ambient` `fog.glow`
- 文字アニメ: `position` `rotation` `scale` `opacity` `pivot`、登場・退場は `start` `duration` `overlap`、ディレイは `delay`
  (ディレイは変形のキーを、単位ごとに `delay` 秒ずつ遅れた時刻で読む)
- 効果: `effects.exposure`、`effects.bloom.intensity` `effects.bloom.threshold` `effects.bloom.scatter`、`effects.glint.intensity` `effects.glint.threshold` `effects.glint.angle` `effects.glint.length` `effects.glint.spacing`、`effects.ao.strength` `effects.ao.radius`

### イージング
`linear` `hold` (次のキーまで変えない) `inQuad` `outQuad` `inOutQuad` `inCubic` `outCubic` `inOutCubic`
`inSine` `outSine` `inOutSine` `inBack` `outBack` `inOutBack` `bezier` (CSS の cubic-bezier と同じ) `elastic` `bounce`。
イージングはキーに付け、そのキーから次のキーまでの動き方を決める。形の値:

- `bezier`: `bezier` [x1, y1, x2, y2]、`curve` (中継点 [[x, y, 入るハンドル x, y, 出るハンドル x, y, 分離 0/1], ...])
- `elastic`: `elastic` {`peak` 最初の山の時刻 (0.03〜0.9), `decay` 揺れの減り方 (0〜1), `amplitude` 山が 1 を超える分 (0〜1.5)}
- `bounce`: `bounce` {`x`, `y`} 1 回目に跳ねたときの谷
- `reverse`: true でグラフを 180 度回す (進み具合 = 1 − f(1 − t))。書くのは true のときだけ

### 時間とコントロール
- 本体の時間 → シーン時間 (`scene_time`): 経過時間 = 開始のずらし + オブジェクトの時間 × 速さ / 直接指定 / 繰り返し (長さで折り返す)。
- コントロールはキーフレームの後に当てはめる: `プロパティ[index] = offset + scale × 値` (値は min〜max に収める)。

## 例
```json
{
  "format": 7,
  "next_id": 2,
  "settings": { "width": 1920, "height": 1080, "fps": 60, "duration": 5 },
  "materials": [ { "id": "m1", "name": "金", "preset": "gold", "base_color": [1, 0.766, 0.336], "metallic": 1, "roughness": 0.25, "emission": [0, 0, 0] } ],
  "objects": [
    { "id": "o1", "name": "大当り", "type": "text",
      "text": { "string": "大当り", "font": "源ノ角ゴシック Heavy", "size": 200, "depth": 40 },
      "bevel": { "profile": "round", "width": 6, "depth": 6 },
      "borders": [ { "width": 12, "material": "m1" } ],
      "materials": { "front": "m1" } },
    { "id": "c1", "name": "カメラ", "type": "camera", "transform": { "position": [0, 0, -1000] },
      "camera": { "target": [0, 0, 0], "fov": 40 } }
  ],
  "active_camera": "c1",
  "animation": [
    { "target": "c1.position",
      "keys": [ { "t": 0, "v": [0, 0, -1400], "ease": "outCubic" }, { "t": 1.5, "v": [0, 0, -1000] } ] }
  ],
  "controls": [
    { "id": "k1", "name": "回り込み", "min": 0, "max": 100,
      "bindings": [ { "target": "o1.rotation", "index": 1, "scale": 3.6 } ] }
  ]
}
```

## 仮定・これから
- 設計たたき台の例では質感のプリセットを `"金"` と書いていたが、名前を変えても読めるよう英字の名前にした。
- 効果 (ブルーム・グリント・AO・影・被写界深度) の細かい設定と、クリスタル・虹色などの質感は S3 で足す
  (項目を足すだけなら版は上げない。意味が変わるときだけ `format` を上げて変換を書く)。
- `evaluate` は毎回シーン全体を写す。オブジェクトが増えて重くなったら、動くプロパティだけ書き換える形にする。
