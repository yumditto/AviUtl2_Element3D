#pragma once
// 3Dシーン core: エディタの設定 (M2-64。docs/m3-ui.md の「PR 3」)
//
// 使う人ごとの、エディタの見え方と使い方だけの値。シーンには入れない (出力の絵を変える値は置かない)。
// %APPDATA%\scene3d\settings.json に、初めの値から変えた項目だけを書く (置き場所とファイルの読み書きはプラグイン側)。
// 項目を足すとき: EditorSettings に値を足し、editor_settings.cpp の表に名前を足す
#include <array>
#include <string>
#include <string_view>

#include "scene3d/key_bindings.hpp"
#include "scene3d/preset_places.hpp"
#include "scene3d/preview_background.hpp"
#include "scene3d/view_pivot.hpp"

namespace scene3d {

// 「視点」の分類 (M2-66)
struct ViewSettings {
    PreviewBackground background;  // プレビューの背景
    bool grid = true;              // 床のグリッド
    bool frame = true;             // 出力の枠 (描画カメラ・本体のカメラで見ているとき)
    // スナップの刻み (初めの値は gizmo.hpp の GizmoSnap と同じ)
    float snap_move = 10.0f;   // px
    float snap_angle = 15.0f;  // 度
    float snap_scale = 0.1f;   // 拡大率 (1 = 100%)
    // 右ドラッグ・ホイールの中心 (M2-74)
    OrbitPivot orbit_pivot = OrbitPivot::Selection;
    WheelPivot wheel_pivot = WheelPivot::Cursor;
    bool pivot_render_camera = false;  // 描画カメラで見ているときも使う (オフなら、描画カメラでは注視点)
    bool operator==(const ViewSettings&) const = default;
};

// エディタの再生のしかた
struct PlaySettings {
    // タイムラインの再生ボタンの右クリックで選ぶ (M2-75)
    bool once = false;             // false = 範囲を繰り返す / true = 1 回で止まる
    bool return_to_start = false;  // 止めたら、再生を始めた時間に戻る
    // 先読み (M2-76)。「エディタの設定」の「全般」で選ぶ
    bool cache = true;    // 再生で描いたコマをメモリに残し、次の周はそれを出す
    int cache_mb = 1024;  // 使うメモリの上限 (kPlayCacheSizes のどれか)
    bool cache_idle = false;  // 手を止めている間に、再生範囲を先に描いておく (M2-78)
    bool operator==(const PlaySettings&) const = default;
};

inline constexpr std::array<int, 6> kPlayCacheSizes{256, 512, 1024, 2048, 4096, 8192};  // MB

struct EditorSettings {
    // 全般
    bool live_update = false;    // ドラッグ中も本体に反映
    bool wheel_lens = false;     // ホイール: false = カメラ位置 (近づく・離れる) / true = レンズ (画角)。Ctrl で逆
    bool lens_keep_size = true;  // 画角を変えても注視点の面の大きさを保つ (視点を前後に動かす)
    bool show_timing = false;    // 処理時間を視点の左下に出す
    ViewSettings view;
    PlaySettings play;
    KeyChanges keys;  // ショートカットキー: 初めから変えた命令だけ (M2-70)
    std::array<PresetPlaces, kPresetKinds> presets;  // プリセットの参照先: 種類ごと (M2-71)
    bool operator==(const EditorSettings&) const = default;

    PresetPlaces& places(PresetKind kind) { return presets[static_cast<std::size_t>(kind)]; }
    const PresetPlaces& places(PresetKind kind) const { return presets[static_cast<std::size_t>(kind)]; }
};

struct EditorSettingsFile {
    EditorSettings values;
    bool broken = false;  // JSON として読めない (values は初めの値)
};
// text が空なら (ファイルがまだ無い) 初めの値
EditorSettingsFile read_editor_settings(std::string_view text);

// ファイルの今の中身 current に、before から now へ変わった項目だけを書き足したもの。
// 初めの値に戻した項目は消す。ほかの項目 (別の AviUtl2 が変えたもの・知らないもの) はそのまま残す。
// current が壊れていれば、初めの値と違う項目だけの新しい中身
std::string merge_editor_settings(std::string_view current, const EditorSettings& before, const EditorSettings& now);

}  // namespace scene3d
