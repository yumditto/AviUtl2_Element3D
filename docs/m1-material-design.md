# M1 質感 (マテリアル) システムの改修: 調査と設計

改修指示「マテリアル改修内容」11 章の求め (今の作りの分析 → 設計 → 段階的に実装) に答える設計書。
M1 の各 PR はこの文書に沿って進め、決まったこと・変えたことはここに書き足す。

---

## 1. 今の作り (main = b824716 + PR #33 の時点)

### 1.1 データ

| もの | 場所 | 中身 |
|---|---|---|
| `scene3d::Material` | `core/include/scene3d/scene.hpp` | `id` `name` `preset` (任意) `base_color` (リニア) `metallic` `roughness` `emission` の **基本 4 つだけ** |
| `text3d::PbrMaterial` | `core/include/text3d/pbr.hpp` | 描く値。ほかに `transmission` `ior` `dispersion` `see_through` `iridescence` `film_thickness` |
| `resolve_material()` | `core/src/scene3d/scene.cpp` | `preset` の値から始めて 4 つで上書き → `PbrMaterial`。**透過・屈折率・分散・透けて見える割合はプリセット (クリスタル・ダイヤ) 経由でしか入らず、JSON に書けない・編集できない** |
| プリセット | `text3d::MaterialPreset` (13 個) | Gold Silver Copper Chrome RedMetal BlueMetal GreenMetal PinkGold WhitePlastic BlackPlastic Crystal Diamond ColorMetal (赤/青/緑メタは一覧から消して enum は残す) |
| JSON | `core/src/scene3d/scene_io.cpp` `read_material` | `materials[]` {`id` `name` `preset` `base_color` `metallic` `roughness` `emission`}。版 `kSceneFormat = 4` |
| キー | `core/src/scene3d/animation.cpp` `material_property` | `<質感 id>.base_color` `emission` `metallic` `roughness` |

### 1.2 オブジェクトとの関係

- 文字・押し出し (パス含む)・SVG: `Object::materials` (`FaceMaterialIds` = `front` `bevel` `side` `back`) ＋ 縁取りごと `borders[i].material`。空 = 前面と同じ (背面は側面と同じ)。
- 図形: `front` だけ。回転体・スイープ: 表 = front、裏 = back、切り口 = side。
- モデル: `ModelProps::materials[]` (ファイルの質感の順 → シーンの質感 id)。
- くり抜き・合体 (#33): 入れた形ごとの残った面を、元のオブジェクトの質感で描く。頂点の値は元の三角形から補間。
- **質感は「枠ごとに自動で作り、使われなくなったら自動で消す」** (`object_edit.cpp` の `set_slot_material` / `set_shape_material` / `remove_object_and_materials`)。図形・押し出しは自分専用の質感を持ち、複製すると質感も複製する。
- ダイアログの文字: ダイアログの項目から毎回 `make_text_materials` で `_text_front` `_text_side` `_text_borderN` を作る (シーンデータには持たない)。
- 文字の効果 (グラデ・発光・シャイン・模様・溝・虹色・文字ごとの質感) は `TextEffects` として **ダイアログの文字だけ・画面全体で 1 組**。

### 1.3 描画

- 頂点 `GpuVertex` (60B) = 位置・法線・`face` (面の種類 | 段 << 8 | 縁 << 16 | 透明度 << 24)・rest・文字の外接矩形・文字の番号。**UV・接線が無い**。
- 質感は cbuffer `Scene` (b0) の `Material materials[36]` (= 縁 0〜8 × 面 4、`mesh_material_slot`)。DrawItem 1 つ = 1 回の Draw で 36 枠まで。**モデルは 37 個目以降の質感を 36 個目と同じにしている** (`kMaxModelMaterials`)。
- ほかに `letter_mats[12]` (文字ごとの質感。今はダイアログから使っていない)、`groove_mats[5]` (溝の底)。
- シェーダの式: GGX ハイライト＋split-sum の環境マップ (正距円筒 HDR、ミップ = 粗さ)＋多重散乱の補正＋クリスタルの屈折 (赤緑青で屈折率をずらす)。`core/src/lighting.cpp` の `shade_surface` と同じ式の写し。
- 半透明: 「後ろが透けて見える質感」を使う物は `DrawItem::blend` で不透明の後に奥から描く (S4-2)。番号で描く形 (モデル) は半透明の範囲を持たない。
- 裏面カリングは画面全体で 1 つ (`FrameParams::culling`、今はいつもオン)。モデルの両面は三角形を裏向きにもう 1 枚足して作る。
- 影のパス (`shadow.hlsl`) は位置だけ (UV なし・ピクセルシェーダなし)。
- テクスチャは **まだ描かない**。画像を読むのは環境マップだけ (`plugin/render/env_loader`: .hdr は core の `parse_radiance_hdr`、PNG/JPG/BMP は WIC、パス・更新日時・大きさで作り置き 3 個)。
- エディタと本体は **別の D3D11 デバイス** (エディタは自分で `D3D11CreateDevice`、本体は本体のデバイス)。GPU の資源はデバイスごと。

### 1.4 読み込み

- glTF (cgltf): base color・metallic・roughness・emissive (+emissive_strength)・doubleSided・古い SpecularGlossiness。テクスチャ頼みの質感は「金属粗さ画像あり → 金属 0、発光画像あり → 光らせない」で逃がしている。画像は `base_color_texture` の名前だけ、UV は `ModelPart::uvs` に持つ (描画には渡していない)。法線・AO・透過・alpha mode・KHR_texture_transform は読まない。
- OBJ (自前): `.mtl` の Kd・Ke・Pr・Pm・Tr (読むだけ)・map_Kd (名前だけ)。
- SVG: 色ごとの平らな形。質感は色の順。
- 読み込み時に `material_from_model` でシーンの質感にする。「質感を読み直し」あり。

### 1.5 エディタの質感の UI

- 図形・押し出し・回転体・スイープ: 枠ごとに「プリセットの一覧から選ぶ」コンボ＋カラーメタルの色だけ。**金属感・粗さなどは触れない**。
- モデル: 質感ごとに名前・種類 (ファイルの値 / プリセット)・色・金属感・粗さ。
- 質感の一覧・作成・複製・削除・並び替え・プレビューは無い。

---

## 2. 改修が必要なファイル

| 層 | ファイル | 改修の中身 |
|---|---|---|
| core データ | `scene3d/scene.hpp` `scene.cpp` | `Material` を全項目に・`TextureSlot`・`resolve_material` を全項目に・`copy_without_animation` |
| core 保存 | `scene3d/scene_io.cpp` `docs/scene-format.md` | 版 5、新しい項目、版 4 以前の読み替え |
| core キー | `scene3d/animation.cpp` | キーを打てる質感の項目を足す |
| core 一覧の操作 | `scene3d/object_edit.*` (＋新しい `material_edit.*`) | 作成・複製・削除・名前・並び替え・コピー＆ペースト・使用中/未使用・割り当て。自動で消す動きをやめる |
| core 描画の値 | `text3d/pbr.hpp` `pbr.cpp` `lighting.cpp` | `PbrMaterial` に項目を足し、`shade_surface` を新しい式に (シェーダと同じ式) |
| core 形 | `text3d/mesh.hpp`・各形の生成 (`extrude` `bevel` `border` `basic_shape` `revolve` `sweep` `model` `boolean`) | 頂点に UV (M1-4)。text3d の部品を変える所は `docs/ported-from-3dtext.md` に書く |
| core フレーム | `scene3d/frame.*` | オブジェクトの質感を「枠 → 質感の番号」の表で返す (36 の制限を外す) |
| plugin 描画 | `render/d3d_renderer.*` `shaders/scene.hlsl` `shadow.hlsl` | 質感ごとの描き分け・Alpha Mode・両面・テクスチャ・UV・影の Mask |
| plugin テクスチャ | 新しい `render/texture_cache.*` | 読み込み・作り置き・sRGB/リニア・ミップ・解放 (環境マップの読み込みと部品を共有) |
| plugin 本体 | `scene3d/scene_renderer.cpp` `media_object.cpp` | DrawItem に質感の範囲・テクスチャ |
| plugin エディタ | `scene3d/editor.cpp` (＋新しい `material_panel.cpp`) `ui_widgets.*` `ui_theme.*` | 下の区画の質感のタブ・右の設定の質感の項目・テクスチャのスロット・サムネイル・プレビュー |
| 見た目のテスト | `render_test/scenes.cpp` `baseline/` | `materials_*` のシーン |
| 説明 | `docs/m1-*.md` `UI_GUIDE.md` (4 章・用語表) | |

---

## 3. 既存機能との依存関係 (壊さないために見る所)

1. **`_text_*` の質感とダイアログ**: ダイアログの「文字の質感」「側面の質感」「粗さの倍率」「質感の色」・縁取りの質感はトラックバーで動く。これは残す (7 章の未決 2)。
2. **文字の効果は面の番号 (slot) で当てる**: グラデ・シャイン・模様・溝・虹色の「当てる面」は `face` の縁・面のビット。描き分けても `face` は今のまま残す。
3. **溝の底「1 つ内側と同じ」** は `materials[slot - 4]` (1 つ内側の縁の側面) を読む → 36 枠の表は「縁・面 → 質感の値」として残す。
4. **文字アニメの半透明の文字**は文字ごとの範囲で奥から描く (`TranslucentRange`)。描き分けの範囲と重なる。
5. **変形 (S6-5)** は頂点シェーダで位置と法線を動かす (`scene.hlsl` `shadow.hlsl` と core の `deform_point`)。UV は動かさない。法線マップの接線は 5.3 のとおり画面の微分で作るので、変形に自動で付いていく。
6. **くり抜き・合体 (#33)** は頂点の値を元の三角形から補間する → UV を頂点に足せば同じく補間される。
7. **キー**: 質感の id を `<id>.<項目>` で指す。複製・削除・コピー＆ペーストでキーも一緒に扱う。
8. **ShapeWorker の作り置き**: 質感の値は形の作り置きの鍵に入っていない (描くときに決める) ので、質感を変えても形は作り直さない。UV を足しても鍵は変わらない (UV は形から決まる)。
9. **ライト・影の式** (`sample_light` `shadow_visibility`) は core とシェーダの写し。質感の改修では式を変えない (変えるときは「修正・変更」の側と相談)。

---

## 4. 新しいデータ構造 (版 5)

### 4.1 Material

```cpp
enum class AlphaMode : std::uint8_t { Opaque, Mask, Blend };
enum class TextureKind : std::uint8_t {  // スロット
    BaseColor, Metallic, Roughness, MetallicRoughness, Normal, Occlusion, Emission, Opacity, Height, Count };
enum class TextureWrap : std::uint8_t { Repeat, Mirror, Clamp };
enum class TextureProjection : std::uint8_t { Uv, Planar, Box };  // Box = 三面投影 (UV の無い形・モデルにも貼れる)

struct TextureSlot {
    AssetPath file;            // 外部ファイル (プロジェクトからの相対)。空ならなし
    int image = -1;            // 0 以上ならモデルに埋め込まれた画像の番号 (file はモデルのファイル)
    bool enabled = true;
    float strength = 1.0f;     // チャンネルの強さ (法線は Normal Scale、AO は Occlusion Strength と同じ意味)
    Vec2 scale{1, 1}, offset{0, 0};
    float rotation = 0.0f;     // 度
    TextureWrap wrap = TextureWrap::Repeat;
    // Metallic / Roughness / Opacity / Height で読むチャンネル (0 R, 1 G, 2 B, 3 A)。glTF の金属粗さ画像は金属 = B、粗さ = G
    int channel = 0;
};

struct Material {
    std::string id, name;
    std::optional<text3d::MaterialPreset> preset;  // どのプリセットから作ったか (表示用。値は下にすべて書く)
    // 基本
    Vec3 base_color{1, 1, 1};     // リニア
    float opacity = 1.0f;         // Opacity = Alpha (同じ 1 つの値。仮定 9.4)
    float metallic = 1.0f, roughness = 0.25f;
    // PBR
    float specular = 1.0f;        // 非金属の F0 の倍率 (KHR_materials_specular の specular。1 = 屈折率どおり)
    float ior = 1.5f;
    float occlusion = 1.0f;       // AO の強さ (AO 画像があるとき)
    float normal_scale = 1.0f;
    // Transmission / Refraction (今の独自機能を残す)
    float transmission = 0.0f, refraction = 1.0f, dispersion = 0.0f, thickness = 0.0f, see_through = 0.0f;
    float iridescence = 0.0f, film_thickness = 400.0f;  // 今の虹色 (プリセットでは使わないが値は残す)
    // Emission
    Vec3 emission{0, 0, 0};       // 色 (リニア。版 4 の emission と同じ意味・同じキー)
    float emission_strength = 1.0f;
    // その他
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float alpha_cutoff = 0.5f;
    bool double_sided = false;    // true = 裏面カリングなし (Backface Culling はこの逆。1 つの値で持つ)
    TextureProjection projection = TextureProjection::Uv;
    std::array<TextureSlot, (size_t)TextureKind::Count> textures{};
};
```

- **版 5 で変わる意味**: 版 4 までは「`preset` の値から始めて 4 つで上書き」で、透過などはプリセットの中に隠れていた。版 5 は **全部の値を書く** (preset は表示用のラベル)。版 4 以前を読むときは、`preset` の全部の値 (透過・屈折率・分散・透けて見える割合・虹色も) から始めて書かれた 4 つで上書きし、版 5 の値にする (`scene_io` の読み替え＋テスト)。古いプラグインが版 5 を読むと透過などを黙って落とすので、版を上げて読ませない。
- 新しい項目は既定値と同じなら書かない (シーンデータを短く)。
- キーを打てる項目: `base_color` `opacity` `metallic` `roughness` `specular` `ior` `transmission` `refraction` `dispersion` `thickness` `see_through` `emission` `emission_strength` `normal_scale` `occlusion`、テクスチャの `tex.<スロット>.offset` `rotation` `strength` (流れる模様・ホログラムの走査線のため)。

### 4.2 参照の関係

- オブジェクトは今と同じく id で質感を指す (`FaceMaterialIds`・`Border::material`・`ModelProps::materials`)。データの形は変えない。
- **質感は自動で消さない**。一覧で明示的に作る・消す。未使用も残り、一覧に「未使用」と出す。「未使用を削除」のコマンドを置く。
- 枠で「プリセットを選ぶ」は「そのプリセットの新しい質感を作って割り当てる」に変える (枠には一覧の質感とプリセットの両方を出す)。
- オブジェクトの複製は **質感を共有** (Element 3D・Blender と同じ)。別にしたいときは枠の「単独にする」(その枠の質感を複製して付け替える)。← 仮定 9.3
- オブジェクト単位の上書き: 「単独にする」で足りるので、上書きの層 (オブジェクトに色・不透明度だけ持たせる) は M1 では作らない。必要になったら M1-10 で決める。
- 質感の削除: 使っている枠は「既定の質感 (前面と同じ)」に戻し、キー・コントロールの結び付けも消す。id は使い回さない。
- 質感の複製: 値とキー (宛先を新しい id に) を写す。
- コピー＆ペースト: シーンデータと同じ JSON (1 行) をクリップボードへ。貼るときは新しい id を振る (別の 3Dシーンにも貼れる)。
- 並び替え: `Scene::materials` の順 = 一覧の順 (描画には影響しない)。

### 4.3 描く値 (core)

- `text3d::PbrMaterial` に `opacity` `specular` `refraction` `thickness` `emission_strength` などを足し、`resolve_material` が全部写す。`shade_surface` (core) と `scene.hlsl` を同じ式に保つ。
- オブジェクトの質感は「縁・面の枠 (36) → 質感の番号」と「質感の番号 → 描く値・テクスチャ」の 2 つの表で返す (モデルの 36 の制限を外す)。

### 4.4 M1-1 で実装したこと・決めたこと (12/21)

- `Material` は 4.1 の項目のうち **テクスチャ (`TextureSlot`・`projection`) 以外** を持つ。テクスチャと投影は M1-4・M1-5 で足す (項目を足すだけなので版は 5 のまま)。
- 描画は今の項目だけ (`resolve_material` が base_color・metallic・roughness・emission・transmission・ior・dispersion・see_through・iridescence・film_thickness を写す)。`emission_strength` は今も発光に掛ける (既定 1 なので見た目は同じ)。ほかの新しい項目 (opacity・specular・alpha_mode・double_sided など) は M1-2 で描く。
- `apply_preset_values` (core) がプリセットの全部の値を写す。版 4 以前の読み替え・`make_preset_material`・既定のシーンがこれを使う。プリセットに無い項目は既定値に戻す。
- 一覧の操作は `core/include/scene3d/material_edit.hpp`: 使用数 (`material_use_counts`。1 回でシーン全体を数える)・未使用・作成・複製・削除・未使用を削除・名前・並び替え・コピー＆ペースト・枠への割り当て・共有を解除 (`make_slot_material_unique`)。
- **自動で消す動きをやめた**: オブジェクトの削除・枠を「前面と同じ」に戻す・モデルの質感を読み直して減ったとき、質感は消さずに未使用で残す。M1-3 の一覧の「未使用を削除」まで、未使用の質感はシーンデータに残る。
- **複製は質感を共有** (キーも増やさない)。**コピー＆ペーストは今までどおり質感を新しい id で作る** (別のシーンから貼っても同じに見えるように)。
- 枠でプリセットを選んだとき: その枠だけが使っている質感なら値を変え、共有していれば新しい質感を作ってその枠に付ける (ほかの物を変えない。選び直すたびに未使用が増えないように 4.2 を少し変えた)。
- 「単独にする」のボタンの名前は UI_GUIDE 5 章 (ボタンは体言止め) に合わせて **「共有を解除」**。共有している枠 (2 か所以上) の下にだけ出す (図形・押し出し・回転体・スイープの枠、モデルの質感)。元のシーンで複製するので、値とキーを写して Undo で戻る。
- モデルの質感も枠で指せる: `material_slot` の `kSlotModel + i` = ファイルの i 番目の質感。

### 4.5 M1-2 で実装したこと・決めたこと (12/21)

- 描く値 (`text3d::PbrMaterial`) に 不透明度・スペキュラー・屈折の強さ・透明の扱い (`text3d::AlphaMode`。`scene3d::AlphaMode` は同じ型)・しきい値・両面 を足し、`resolve_material` が写す。厚み・AO・法線の強さは M1-5/M1-6 まで描かない。
- 式 (core とシェーダで同じ): 非金属の F0 = `dielectric_f0(ior) × specular` (1 まで。`dielectric_specular_f0`、透過のフレネルにも)。屈折の強さは 屈折で曲がる量 (透けて見える割合を減らす bend) と 屈折した向きの強調 (`kRefractionBoost`) に掛ける。出力 (乗算済みの色とα) に `material_alpha` (不透明 1・切り抜き 0/1・半透明 = 不透明度) を掛ける。
- **不透明では不透明度を使わない** (glTF の OPAQUE と同じ)。半透明で不透明度 1 は不透明として描く。不透明度 0 と、しきい値未満の切り抜きは描かない (影も落とさない)。テクスチャが無いので、切り抜きは今は「全部見える / 全部見えない」(画像で切り抜くのは M1-5)。
- 描き分け (`text3d/material_draw`): 質感ごとの「描き方」(不透明 / 半透明 / 見えない × 裏面カリングの有無) が違う所だけ範囲に分ける。値だけ違う質感は今までどおり b0 の 36 枠から読む。
  - 面の枠で質感が決まる形: 使っている枠の描き方がみな同じなら全体を 1 回 (三角形の並びを変えない = 既存の見た目と同じ)。違うときだけ三角形を枠の順に並べた番号 (数え上げ、作り置き。d3d_renderer の `ensure_slot_order`) で範囲ごとに描く。
  - 読み込んだモデル: 塊 (`ExtrudedGlyph::material`) の並びのまま質感の範囲 (`material_ranges`)。36 個目までは枠の値、37 個目以降は範囲の質感 (cbuffer b2 `Range`) で描く → **36 個の上限をなくした** (読み込み・保存・SVG の上限も外した)。
  - 描く順: 物の中で 不透明の範囲 → 半透明の範囲 (乗算済みα、深度は書く)。物の順は「透けるもの」(`has_translucent` = 透けて見える割合か半透明) を後に奥から。
- glTF の doubleSided とオブジェクトの「両面」は今の「裏向きの三角形を足す」のまま (古いシーンの互換)。質感の `double_sided` へ移すのは M1-9 (読み込みの質感)。
- 文字アニメのフェード中の文字は、両面の質感があれば裏面カリングなしで描く。切り抜きで見えない面は深度だけ書く (色は出ない。M1-10 で見直す)。

### 4.6 M1-3 で実装したこと・決めたこと (12/21)

- **下の区画のタブ**: 区画の左上に「タイムライン」「質感」(`ui::tab`)。どちらを開いているか・一覧の列・サムネイルの大きさはエディタの設定 (シーンに入れない。このセッションの間だけ。ほかの区画の幅と同じ)。
- **質感の一覧**: 上の列 = 新規・複製・削除・コピー・ペースト・未使用を削除・サムネイルの大きさ (64〜160px)・(?) に操作の説明。左の列 = シーン / プリセット / 未使用 (数付き)。格子 = 球のサムネイル＋名前＋使用中の数。区画が低くて 1 行しか入らないときは横に流す。ダブルクリック・F2 で名前、右クリックでメニュー、シーンの列ではドラッグで並び替え、キー (Delete・Ctrl+D・Ctrl+C・Ctrl+V) は一覧にキーボードが向いているときだけ。プリセットとして保存 (M1-8)・PBR セットの読み込み (M1-5b) はまだボタンを出さない。
- **右の設定**: 選んだ質感 (`Selection::Material`) は 種類と名前・使用中の数 → プレビュー (球 / 箱 / 文字。エディタの表示の設定で履歴に積まない) → 基本 (名前・プリセット・基本色・不透明度・金属感・粗さ)／PBR (スペキュラー・屈折率・法線の強さ・AO)／透過 (透過・屈折・分散・透けて見える割合・厚み)／発光 (発光色・発光の強さ)／その他 (透明の扱い・切り抜きのしきい値・両面・虹色・膜の厚さ)。法線の強さ・AO・厚みは描画に効かないので薄くして理由を出す (M1-5・M1-6)。プリセット (`Selection::Preset`) は値を変えられず、プレビューと「シーンに追加」だけ。
- **不透明度を下げたら半透明に** (M1-2 の案を採用): 透明の扱いが不透明で、不透明度を 1 以上から 1 未満にしたとき半透明にする (`follow_opacity`)。前から 1 未満・切り抜き・半透明のときは変えない。
- **サムネイル・プレビュー**: core の `make_material_preview_scene` (正方形 256 の小さなシーン: 形 1 つ・既定のキーライト・元のシーンの環境と露出・効果なし) をエディタのデバイスで描く (`plugin/scene3d/material_thumbs.*`)。鍵 = そのシーンの 1 行の JSON (`material_preview_key`) で、質感・環境・形・大きさが変わったときだけ描き直す。描くのは次のフレームの初めに 1 つは必ず、あとは 12ms まで。600 フレーム使われなかった絵は捨てる。その時間の値 (キーで動く質感) で描く。
- **ドラッグ＆ドロップ**: 一覧のサムネイルを視点へ落とすと `pick_surface` (pick_object と同じ当て方で面の種類・塊の質感の番号も返す) → `material_slot_at` で枠を決めて割り当て (`drop_material`)。Shift なら `material_slots_of` (そのオブジェクトの全部の枠)。ドラッグ中は当たるオブジェクトを太い枠で囲み、運んでいる吹き出しに「〇〇 の側面に割り当て」と出す。右の設定の質感の枠の行 (サムネイル・名前の一覧) にも落とせる。プリセットを落とすと、そのプリセットの新しい質感 (名前 = プリセットの名前) を作って割り当てる。落としても選択は変えない (続けて落とせるように)。
- **割り当てられない物**: ダイアログの文字 (3Dテキスト) は質感をダイアログの項目から毎回作るので、今は落とせない (吹き出しに理由)。9.2 の扱いは M1-10 で決める。ライト・グループ・ロックしている物も落とせない。
- **オブジェクトの質感の枠の行**: 左に小さなサムネイル (押すと質感のタブでその質感を選ぶ)、右に名前の一覧 (「前面と同じ」など・シーンの質感・「プリセットから作る」)。図形の「質感」もこの行にした。モデルは質感ごとの見出しの一番上にこの行を足し、今までの項目 (名前・種類 = ファイルの値 / プリセット・色・金属感・粗さ) は残す。カラーメタルの色の行・「共有を解除」は今までどおり。
- タイムラインの質感のキーの名前を右の設定と同じに (基本色・発光色・スペキュラー など)。

---

## 5. 描画の設計

### 5.1 質感ごとに描き分ける

- 形の三角形を **質感の番号ごとにまとめて並べ**、DrawItem に範囲 (`first` `count` `material`) を持たせる。範囲ごとに小さな cbuffer (b2: 質感 1 つ＋テクスチャの印＋UV の変換) とテクスチャを差し替えて Draw する。
- 並べ替えは形を GPU の頂点にするとき (`to_gpu_vertices`) に 1 回だけ (数え上げの並べ替え、O(N))。作り置きの頂点と一緒に残す。
- cbuffer b0 の `materials[36]` は残す (文字の効果・溝の底「1 つ内側と同じ」・文字ごとの質感が縁・面の値を読むため)。
- **36 の制限**: モデルは頂点の `face` に質感の番号を入れていた (`model_material_face`)。描き分けると範囲が質感を決めるので、モデルの質感は何個でもよい。
- S0 の計測では Draw の回数は重さに効かなかった (文字は質感の種類 = 多くて 10 程度)。前後の GPU ms・CPU ms を出して確かめる。

### 5.2 Alpha Mode・両面

- Opaque: 今のまま。
- Mask: ピクセルシェーダで `clip(α − cutoff)`。影のパスにも UV と不透明度の画像が要るので、Mask の範囲だけ影のパスにピクセルシェーダ付きの変種を使う。
- Blend: 今の「奥から並べて乗算済みαで混ぜる」(S4-2 の `blend`) に乗せる。不透明度 < 1 か不透明度の画像があるものは Blend の範囲として後に描く。
- 両面: 範囲ごとにラスタライザの状態 (裏面カリングあり / なし) を替える。モデルの「両面」(オブジェクトの項目) と glTF の doubleSided は質感の `double_sided` に移す (オブジェクトの値は互換のため残し、オンなら全部の質感を両面として扱う)。裏を向いた面は今と同じく法線を返して照らす。

### 5.3 UV と接線

- 頂点に **UV (2 floats) だけ** を足す (60B → 68B)。558 万三角形の OBJ (番号で描く・頂点共有) で +8B × 頂点数。前後のメモリと形の時間を出す。
- **接線は持たない**: 法線マップは画面の微分 (`ddx` `ddy` の位置と UV) から接線の向きを作る (Schüler の cotangent frame。three.js などが接線の無い形で使う方式)。頂点が増えず、変形・文字アニメ・くり抜きにもそのまま付いていく。glTF の TANGENT や MikkTSpace で焼いた法線マップとの差は小さいが、気になれば M1-9 で TANGENT を読む案を足す。
- 作った形の UV:
  - 文字・押し出し・パス・SVG の前面・背面: 平面投影 (形全体の外接矩形 → 0〜1。テクスチャ 1 枚が文字列全体にかかる。UV のスケールで繰り返し)。
  - 側面・ベベル: u = 輪郭に沿った長さ、v = 奥行き (縁取りごと)。
  - 図形: それぞれ自然な UV (箱 = 面ごと、球 = 経度・緯度、円柱・円錐 = 角度・高さ＋ふた、トーラス = 2 つの角度、板 = 平面)。
  - 回転体 = (断面の長さ, 角度)、スイープ = (断面の周長, レールの長さ)。
  - モデル: ファイルの UV (無ければ三面投影を既定にする)。
  - くり抜き・合体: 元の三角形から補間 (今の補間に UV を足す)。
- 投影の選択: 質感の `projection` = UV / 平面 / 三面投影 (Box)。平面・三面投影は形の座標 (rest) と法線からピクセルシェーダで作るので UV は使わない。

### 5.4 テクスチャ

- 読み込み (plugin): PNG / JPG / JPEG / BMP / TIFF / GIF は WIC、.hdr は core の `parse_radiance_hdr`、glTF の埋め込み画像はメモリから WIC (`IWICStream`)。環境マップの読み込みと部品を共有する。
- 形式: 8 ビットは `R8G8B8A8_TYPELESS` で 1 回だけ作り、色のスロット (Base Color・Emission) は `_UNORM_SRGB`、データのスロット (Metallic・Roughness・Normal・AO・Opacity・Height) は `_UNORM` の **ビューを 2 つ** 作る (同じ画像を色とデータの両方に使っても 1 回だけ読む)。HDR は `R16G16B16A16_FLOAT` (リニア)。ミップは作る (`GenerateMips`)。
- 作り置き: 鍵 = パス＋更新日時＋大きさ (埋め込みは モデルのファイルの鍵＋画像の番号)。デバイスごと (エディタと本体は別のデバイス)。デコードした画素は CPU 側で共有し、GPU の資源はデバイスごとに作る。参照の数と最近使ったフレームで管理し、使われなくなったら一定のフレーム後に解放＋メモリ上限 (既定 1GB) を超えたら古い順に解放。
- 見つからない・読めないとき: そのスロットは無いものとして描き、エディタのスロットにエラー色で理由を出す (モデルの「代わりの箱」と同じ考え方)。
- サンプラー: Repeat / Mirror / Clamp × 異方性 (16x) の 3 つを作っておく。
- シェーダ: スロットごとに `[branch] if (tex_bits & BIT)` で読む (使わないスロットは読まない)。UV の変換 (スケール・オフセット・回転) は cbuffer の 2×3 行列。fxc の時間を前後で比べ、伸びすぎたら「テクスチャあり / なし」の 2 変種に分ける。

### 5.5 Height / Displacement

- 本物の変位はテッセレーションか形を細かく切って動かす必要があり重い。**視差 (Parallax Occlusion Mapping)** で見た目だけにするのを第一案にする (最後の PR)。

---

## 6. UI の構成案

画面の 4 区画 (左 = 一覧、中央 = 視点、右 = 設定、下 = タイムライン) は変えない。**下の区画を「タイムライン / 質感」のタブで切り替え、質感の項目は右の設定で調節する** (12/21 ゆむさんの案で決定。Cinema 4D の質感の一覧と同じ並び。別窓の案はやめた)。

- **下の区画の「質感」タブ**
  - 上の列: 新規・複製・削除・プリセットとして保存・コピー・ペースト・未使用を削除・PBR セットを読み込み (6.1)・サムネイルの大きさ
  - 左の細い列で切り替え: **シーン** (このシーンの質感) / **プリセット** (内蔵とユーザーのプリセット) / **未使用** (シーンの質感のうち、どこからも使われていないもの)
  - 一覧: **球のサムネイルを格子に並べ、下に名前** (12/20 ゆむさんの要望。Element 3D の一覧のような見た目)。使用中の数は名前の横に薄く出す。
    ドラッグで並び替え・ダブルクリックで名前を変更・右クリックで上の列と同じメニュー
  - 区画の高さは今のタイムラインの境目のドラッグで変える。サムネイルの大きさ (64〜160px) も変えられる。低いときは格子が横に流れる
  - タブはタイムラインの見出しの左に「タイムライン」「質感」と並べる。どちらを開いていたかはエディタの設定として覚える (シーンには入れない)
- **選ぶと右の設定に質感の項目が出る**
  - 右の設定は「最後にクリックした物」を出す。一覧・視点でオブジェクトを選べばオブジェクトの項目、質感の一覧で質感を選べば質感の項目
  - 紛れないよう、右の設定の一番上に種類と名前を出す。質感のときはその下に **プレビュー球** (改修指示の「中央のプレビュー」の代わり。
    形は 球 / 箱 / 文字 を選べる。**質感が変わったときだけ描き直す**。UI_GUIDE 6 章)
  - 項目は折りたたみの見出しに分ける: 基本 (名前・基本色・不透明度・金属感・粗さ)／PBR (スペキュラー・屈折率・法線の強さ・AO)／透過 (透過・屈折率・屈折・分散・厚み・透けて見える割合)／発光 (発光色・発光の強さ・画像)／テクスチャ (9 スロット)／その他 (両面・透明の扱い・切り抜きのしきい値・投影)
  - テクスチャのスロット: サムネイル (48px)・ファイル名・有効のスイッチ・解除・「詳細」を開くと UV の拡大率・ずらし・回転・繰り返し・強さ・チャンネル
  - キーを打てる項目は ◆ (今の時間のキーの有無)。質感の項目のキーは、タイムラインに戻ったとき **選んでいる質感の行** として出す
    (オブジェクトの質感のキーは、そのオブジェクトの行の下にも出す。「修正・変更」のタイムラインの折りたたみと合わせる)
- **ドラッグ＆ドロップで割り当て** (12/20 ゆむさんの要望): 一覧のサムネイルを視点の立体へドラッグすると、離した所の面に割り当てる。
  離した所の三角形の `face` (縁・面の種類) から枠を決める (文字・押し出しなら 前面 / ベベル / 側面 / 背面 / 縁取り N、
  モデルならその三角形の質感スロット、図形は全部)。Shift を押しながら離すと、そのオブジェクトの全部の枠に割り当てる。
  ドラッグ中は視点の下の物の枠を明るくして、どこに入るかを見せる。右の設定の「質感」の枠へのドロップも受ける。
  **プリセットのサムネイルを落とすと、そのプリセットの新しい質感を作って割り当てる**。
  当たりは今の `pick_object` (形の三角形で当てる) を、三角形の face も返すように広げて使う
- **オブジェクトの項目の「質感」の見出し**: 枠ごとに質感のサムネイル (小)＋名前のコンボ (シーンの質感＋プリセットから作る＋前面と同じ)・単独にするボタン。
  サムネイルをクリックすると下の区画を「質感」タブにし、その質感を選ぶ
- 操作の説明 (ドラッグ＆ドロップ・Shift など) は本文に並べず、区画の 1 行目の右の (?) に 1 操作 1 行 (12/21 ゆむさんの決まり。`ui::help_mark`)
- 言葉: **項目名は日本語** (12/20 ゆむさんの指定。6.2 の表)。長い説明はヘルプマーク (?) (`ui::help_mark`、PR #36 で入った)

### 6.1 ネットで配布されている HDRI と PBR テクスチャ (12/20 ゆむさんの要望)

- **PBR テクスチャのセット** (ambientCG・Poly Haven・Quixel などで配られる 1 つの質感 = 数枚の画像の組):
  「PBR セットを読み込み」でフォルダか画像を複数選ぶと、ファイル名の語から自動でスロットに振り分けて質感を 1 つ作る。
  名前は共通の部分 (例 `Wood049`)。振り分けの語 (大文字小文字・区切り `_` `-` ` ` は区別しない):
  | スロット | 語 |
  |---|---|
  | 基本色 | color, col, basecolor, base_color, albedo, diffuse, diff |
  | 金属感 | metal, metallic, metalness |
  | 粗さ | rough, roughness (gloss / glossiness なら反転して読む) |
  | 金属感・粗さ | arm, orm (R = AO, G = 粗さ, B = 金属感。glTF と同じ並び) |
  | 法線 | normal, nor, nrm, normalgl, normaldx, nor_gl, nor_dx |
  | AO | ao, ambientocclusion, occlusion |
  | 発光 | emission, emissive, emit |
  | 不透明度 | opacity, alpha, mask |
  | 高さ | height, disp, displacement, bump |
  - 法線マップの緑の向き: OpenGL 式 (glTF・ambientCG の NormalGL・Poly Haven の nor_gl) と DirectX 式 (NormalDX・nor_dx) がある。
    名前に dx / gl があればそれで決め、無ければ OpenGL 式とする。法線のスロットに「緑を反転 (DirectX)」のスイッチを置く。
  - 同じセットの解像度違い (1K・2K・4K) が同じフォルダにあれば、大きい方を使う。
  - 読み込みの対応形式: PNG・JPG・JPEG・BMP・TIFF・TGA (WIC で読めるもの。TGA は WIC が読めないので小さな読み込みを足す)・HDR・EXR。
    16 ビットの PNG・TIFF (高さ・法線でよくある) は 16 ビットのまま `R16G16B16A16_UNORM` で持つ。
- **HDRI** (Poly Haven などの環境の画像): 今の「環境 → ファイル」で .hdr・.png・.jpg・.bmp は読める。足すもの:
  - **.exr** (配布の HDRI で一番多い形式)。tinyexr (BSD-3-Clause、ヘッダ 1 つ) を `third_party/` に版を固定して同梱し、core で読む
    (windows.h に依存しないので Linux CI でテストできる)。テクスチャの .exr も同じ読み込みを使う。
  - 大きな HDRI (8K・16K) は読むときに環境マップの大きさ (横 1024〜4096、設定) に縮める (今は横 1024)。読み込みの ms を出す。
  - 環境の画像も質感の一覧と同じく **サムネイルの格子** で選べるようにする (「最近使った HDRI」。パスはプロジェクトからの相対で保存)。

### 6.2 項目名 (日本語)

既存の UI の呼び方 (金属感・粗さ・発光) に合わせ、専門用語はカタカナのまま (UI_GUIDE 5 章)。用語表に足す。

| 改修指示の名前 | 項目名 |
|---|---|
| Material Name | 名前 |
| Base Color / Albedo | 基本色 |
| Metallic | 金属感 |
| Roughness | 粗さ |
| Opacity / Alpha | 不透明度 |
| Emission / Emission Color / Strength | 発光 / 発光色 / 発光の強さ |
| Specular | スペキュラー |
| IOR | 屈折率 |
| Normal / Normal Scale | 法線マップ / 法線の強さ |
| Ambient Occlusion | AO |
| Transmission | 透過 |
| Refraction | 屈折 |
| Dispersion | 分散 |
| Thickness | 厚み |
| See Through | 透けて見える割合 |
| Height / Displacement | 高さ |
| Double Sided / Backface Culling | 両面 (オフ = 裏面カリング) |
| Alpha Mode (Opaque / Mask / Blend) | 透明の扱い (不透明 / 切り抜き / 半透明) |
| Alpha Cutoff | 切り抜きのしきい値 |
| UV Scale / Offset / Rotation / Tiling | UV の拡大率 / ずらし / 回転 / 繰り返し (繰り返し・鏡・端で止める) |
| テクスチャ / スロット | テクスチャ / スロット (そのまま) |

---

## 7. 実装の優先順位 (1 行 = 1 PR の目安)

引継ぎ資料 6 章の M1 から、**実機で早く触れるように質感のタブ (UI) を前へ** 動かした (★)。

| PR | 中身 | 見た目のテスト |
|---|---|---|
| M1-1 | **データの形**: Material を全項目に (テクスチャ以外)、版 5 と版 4 以前の読み替え、キー、一覧の操作を core に (作成・複製・削除・名前・並び替え・コピー＆ペースト・使用中/未使用・単独にする)、自動で消す動きをやめる。描画は今の項目だけ (新しい項目は既定値なので見た目は変わらない) | 既存シーン差 0 |
| M1-2 | **描画の作り変え**: 質感ごとの描き分け (36 の制限を外す)、新しい項目すべて (Opacity・Specular・IOR・Emission の強さ・Refraction・Thickness・Normal Scale は M1-4 から)、Alpha Mode (Opaque / Blend。Mask は M1-4 から)・両面を質感ごとに。fxc 時間・GPU ms・CPU ms の前後 | 既存差 0 ＋ `materials_basic` |
| ★M1-3 | **質感のタブ (テクスチャ以外)**: 下の区画の「タイムライン / 質感」の切り替え、一覧 (球のサムネイルの格子・シーン / プリセット / 未使用)、右の設定の質感の項目とプレビュー球、上の列の操作、プリセット (今の 13 個) の適用、オブジェクトの枠の選び直し、**視点の立体へのドラッグ＆ドロップで割り当て**。プレビューとサムネイルは球のオフスクリーン描画。UI_GUIDE 4 章を書き換え | UI チェック表 ＋ `material_preview` |
| M1-4 | **UV**: 頂点に UV、全部の形で UV を作る、投影 (UV / 平面 / 三面投影) | 既存差 0 |
| M1-5 | **テクスチャ**: 読み込み・作り置き・解放、9 スロットのうち Height 以外を描く (UV の変換・強さ・有効/無効・チャンネル)、Mask を影にも、窓のスロット (サムネイル・ファイル名) | `materials_textures` |
| M1-5b | **PBR セットと HDRI の読み込み** (6.1): ファイル名からの自動振り分け・法線の緑の向き・EXR (tinyexr)・TGA・16 ビット、環境の HDRI のサムネイルの格子 | `materials_pbr_set` |
| M1-6 | **透過・屈折の整理**: Transmission・IOR・Refraction・Dispersion・Thickness・See Through を項目として編集でき、プリセットの値と同じに描ける | `materials_glass` |
| M1-7 | **割り当て**: モデルのメッシュ / 質感スロットに一覧の質感、複数に一括、スロットの追加・削除・解除 | — |
| M1-8 | **プリセット**: 内蔵 (Gold・Silver・Chrome・Copper・Aluminum・Glass・Plastic・Rubber・Ceramic・Wood・Concrete・Emissive・Hologram ＋今のピンクゴールド・クリスタル・ダイヤ・カラーメタル) とユーザーの保存・読み込み | `materials_presets` |
| M1-9 | **読み込みの質感**: glTF の全テクスチャ・埋め込み画像・KHR (texture_transform・transmission・ior・emissive_strength・specular・dispersion・volume)・alpha mode、OBJ の map_* と PBR 拡張 (Pr Pm Ke map_Bump norm …)。読み込み時に作る・読み直し・差し替え | `models` 更新 |
| M1-10 | **全オブジェクトへの適用の総点検**: 文字 (ダイアログ)・図形・押し出し・パス・回転体・スイープ・モデル・くり抜き・合体のすべてで 割り当て・描画・保存/読み込み・Undo・キー・変形・影。文字の効果と質感の関係の整理 | 全シーン ＋ `materials_all` |
| M1-11 | **Height**: 視差 (POM) | `materials_height` |

各 PR は「ビルド・CI 4 つ・見た目のテスト (既存差 0)」を通してから次へ。M1-1 は PR #33 (くり抜き・合体) と `scene.hpp` `scene_io.cpp` `editor.cpp` が重なるので、#33 が先にマージされればその上に作り直す。

---

## 8. 技術的な問題点

1. **頂点が増える**: UV で 60B → 68B。巨大なモデルの GPU メモリが約 13% 増える。接線を持たないことで 84B にはしない。
2. **text3d の部品の変更**: `MeshVertex` に UV を足すと、移植した部品 (押し出し・ベベル・縁取り・文字の形) の生成コードに手が入る。式は変えず UV を足すだけにし、`ported-from-3dtext.md` の「3Dtext と中身が違うファイル」に書く。
3. **文字アニメの半透明 × 質感の範囲**: 半透明の文字は文字ごとに「深度 → 色」の 2 回描く。範囲が質感でも分かれるので、文字アニメの頂点を作るときに文字の中でさらに質感ごとに並べる。
4. **シェーダのコンパイル時間**: scene.psmain は今 約 1.9 秒。テクスチャ 9 スロット・Mask・視差で分岐が増える。`[unroll]` を使わず `[branch]`、前後の fxc 時間を CI のログで比べる。
5. **2 つのデバイス**: エディタと本体はデバイスが別なので、テクスチャの GPU 資源は 2 回作る (デコードは 1 回で共有)。サムネイル・プレビューはエディタのデバイスで描く。
6. **GPU なしの PC (WARP)**: テクスチャの読みと異方性フィルタは WARP で重い。プレビュー中は異方性を下げる案を計測で決める。
7. **Mask の影**: 影のパスにピクセルシェーダが要る (今は無い)。Mask の範囲だけ別の変種で描き、ほかは今の速さのまま。
8. **Blend と並べ替え**: 物の中の面どうしの前後は並べ替えない (今と同じ「物ごとに奥から」)。複雑な半透明モデルでは前後が崩れることがある (多くの 3D ソフトと同じ制限)。
9. **プリセットの Wood・Concrete**: 画像が要る。同梱の画像を探すか (ライセンス CC0 のもの)、core で手続き的に作る (木目・コンクリートのノイズ) か。← 9.5
10. **サムネイルの数**: 質感が多いと球を全部描くのが重い。サムネイル (96px 程度) は質感が変わったときだけ、1 フレームに数個ずつ描いて作り置く (UI_GUIDE 6 章)。テクスチャの読み込み中は灰色の球。
11. **配布物の形式の差**: 法線の緑の向き (OpenGL / DirectX)、粗さか光沢か、ARM / ORM のまとめ画像、16 ビット・EXR。6.1 の表で振り分け、外れたときは手で付け替えられる。
12. **Hologram**: Element 3D にも無い独自の見た目。Blend＋Emission＋見る角度で強くなる縁の光 (フレネル)＋走査線 (テクスチャのオフセットのキー) で作る案。フレネルの縁の光は新しい項目になる。
13. **ダイアログの文字の質感**: ダイアログの項目 (トラックバー) と一覧の質感がぶつかる。← 9.2
14. **版 5 を取る順番**: 「修正・変更」のカメラのオブジェクト化は版 6 を取る (12/20 そのスレッドと合意)。

---

## 9. 仮定と未決 (実装はおすすめの案で進め、違えば直す)

1. **質感の一覧の置き場所** (12/21 決定): 下の区画をタイムラインとタブで切り替え、項目は右の設定 (6 章)。別窓・左の一覧のタブの案はやめた。
2. **ダイアログの文字の質感**: 今のダイアログの質感はそのまま残す。エディタで `_text` の枠に一覧の質感を割り当てたら、そちらが勝つ (ダイアログの質感の項目は薄くして「エディタの質感を使用中」と出す)。一覧には `_text_*` を「ダイアログ」として読み取り専用で出し、「一覧の質感にする」で写して割り当てられる。
3. **複製は質感を共有**、別にするのは「単独にする」(Element 3D・Blender と同じ)。今は図形・押し出しを複製すると質感も複製している。
4. **項目の重なり**: Opacity と Alpha は同じ 1 つの値。Refraction は「屈折の強さ」(0 = 曲がらずまっすぐ透ける、1 = IOR どおり)。Specular は KHR_materials_specular の specular (非金属の F0 の倍率)。Thickness は KHR_materials_volume の厚み (色の吸収の深さ。Base Color の色で吸収)。Normal Scale と Normal スロットの強さは同じ値。
5. **Wood・Concrete の画像**: core で手続き的に作る (ライセンスの心配がなく、テストできる)。
6. **項目名の言葉**: 日本語にする (12/20 決定)。6.2 の表の呼び方で進める。
7. **ユーザープリセットの保存場所**: `%APPDATA%\scene3d\material_presets\*.json` (プラグインのフォルダは書き込めないことがある)。テクスチャのパスはプリセットでは絶対パス。
8. **オブジェクト単位の上書き**: 「単独にする」で代える。上書きの層は作らない。
