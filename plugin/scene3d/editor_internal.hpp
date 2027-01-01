#pragma once
// エディタ (editor.cpp と editor_*.cpp) だけが使う、共通の物 (M2-61。どこに何があるかは docs/code-map.md)
//   - エディタの状態 Editor と、ただ 1 つの実体 g (editor.cpp に置く)
//   - 別のファイルから呼ぶ関数の宣言。働きは、それぞれのファイルの定義の上に書いてある
//   - 2 つ以上のファイルが使う定数・構造体。1 つのファイルだけの物は、その .cpp の無名の名前空間に置く
// エディタの外 (メディアオブジェクトなど) からは include しない。外へ見せる物は editor.hpp と plugin_state.hpp
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "glyph_factory.hpp"
#include "imgui.h"
#include "material_thumbs.hpp"
#include "picture_keeper.hpp"
#include "plugin_state.hpp"
#include "preset_shelf.hpp"
#include "preset_thumbs.hpp"
#include "scene3d/add_catalog.hpp"
#include "scene3d/arrange.hpp"
#include "scene3d/editor_layout.hpp"
#include "scene3d/editor_settings.hpp"
#include "scene3d/effect_switch.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/gizmo.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/history.hpp"
#include "scene3d/inspector_tabs.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/model.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/pbr_set.hpp"
#include "scene3d/play_ahead.hpp"
#include "scene3d/play_cache.hpp"
#include "scene3d/play_range.hpp"
#include "scene3d/preset_groups.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/shape_worker.hpp"
#include "scene3d/solo.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/user_preset.hpp"
#include "scene3d/view_axes.hpp"
#include "scene3d/view_frame.hpp"
#include "scene3d/view_pivot.hpp"
#include "scene3d/volume.hpp"
#include "scene_renderer.hpp"
#include "text_items.hpp"
#include "ui_theme.hpp"
#include "ui_widgets.hpp"
#include "view_backdrop.hpp"
#include "view_grid_gpu.hpp"

namespace scene3d::plugin::editor {

using Microsoft::WRL::ComPtr;
using text3d::Vec3;

const char* const kEnvNames[] = {"スタジオ", "暖色スタジオ", "ネオン", "屋外", "黒バック", "大気"};
static_assert(std::size(kEnvNames) == text3d::kEnvPresetCount, "EnvPreset と合わせる");

// 文字はダイアログで編集する (エディタでは見るのと、質感・ベベルの形の切り替えだけ)。
// エディタはシーン全体 (カメラ・ライティング・環境・効果・設定) を受け持つ
// Object = 一覧のオブジェクト (sel_id)。ダイアログの文字 (_text) は Text
// Material = 質感の一覧で選んだシーンの質感、Preset = 質感の一覧で選んだプリセット (M1-3)
enum class Selection { None, Text, Object, Camera, Lighting, Environment, Fog, Effects, Controls, Settings, Material, Preset };
// 質感の一覧の左の列 (M1-3)
enum class MaterialList { Scene, Presets, Unused };
// 質感を運ぶドラッグ＆ドロップの種類。中身は「m:<質感の id>」か「p:<プリセットの番号>」
constexpr const char* kMaterialPayload = "SCENE3D_MATERIAL";
// モデルの一覧から視点へのドラッグ (M2-33)。中身は preset.json かモデルのファイルの絶対パス
constexpr const char* kModelPayload = "SCENE3D_MODEL";
// モデルを選ぶ窓の、ファイルの種類
inline constexpr wchar_t kModelFileFilter[] =
    L"モデル (*.gltf;*.glb;*.obj;*.svg)\0*.gltf;*.glb;*.obj;*.svg\0glTF (*.gltf;*.glb)\0*.gltf;*.glb\0"
    L"OBJ (*.obj)\0*.obj\0SVG (*.svg)\0*.svg\0すべてのファイル (*.*)\0*.*\0";
// キーが効く場所 (最後に押した区画)。命令の表 (editor_keymap.cpp) が、命令ごとに組み合わせて持つ
namespace place {
constexpr unsigned kObjects = 1u << 0;  // 一覧・視点
constexpr unsigned kBottom = 1u << 1;   // 下の区画 (どのタブでも)
constexpr unsigned kKeys = 1u << 2;     // タイムラインのキーの行
constexpr unsigned kLibrary = 1u << 3;  // 質感・モデルの一覧のマス
constexpr unsigned kCards = 1u << 4;    // 右の設定の、選んでいるカード (モディファイア・文字アニメ)
constexpr unsigned kNone = 0;           // 右の設定・別の窓 (どこでも効く命令だけ)
constexpr unsigned kAnywhere = ~0u;
}  // namespace place

// 視点の下に重ねる知らせ (editor_messages.cpp)。
// 直るまで残すエラー。1 種類に 1 つで、空にすると消える
enum class Trouble {
    Render,      // 描画に失敗
    Textures,    // 質感の画像を読めない
    SceneData,   // シーンデータを読めない
    HostPaused,  // 再生・出力中なので本体へ反映できない (止めたら反映する)
    HostWrite,   // 本体へ反映できない
    Backdrop,    // プレビューの背景の画像を読めない
    Undecided,   // 参照先に同じ名前のファイルが 2 つ以上あって、選べない (M2-71)
    Fonts,       // シーンの文字のフォントが無い (M2-80)
};
constexpr int kTroubleCount = 8;
// 時間で消える注意の種類。Cursor は、本体のカーソルを動かせたら先に消す。PlayAhead は、もう一度先読みを始めたら先に消す
enum class Notice { Other, Cursor, PlayAhead };

struct Editor {
    HWND hwnd = nullptr;

    // 自前のデバイス (本体のデバイスを画面のスレッドから同時に使ってよいか分からないため。3Dtext と同じ)
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swap_chain;
    ComPtr<ID3D11RenderTargetView> back_rtv;
    std::wstring device_error;
    bool imgui_ready = false;

    // 視点 (3D の絵)。シーンか形か大きさが変わったときだけ描き直す
    ComPtr<ID3D11Texture2D> view_tex;
    ComPtr<ID3D11ShaderResourceView> view_srv;
    ComPtr<ID3D11BlendState> view_blend;  // 視点の絵を画面に重ねる合成 (乗算済みα)
    int view_w = 0, view_h = 0;
    // 視点の割り付け (M2-66): 区画の中の、描く絵と出力の枠 (区画の左上から px)。毎フレーム editor_view.cpp が決める
    ViewFrame view_frame;
    bool frame_shown = false;  // 出力の枠を出している (描画カメラ・本体のカメラで見ていて、「出力の枠」がオン)
    BackdropImage backdrop;    // プレビューの背景の画像
    // 向きの印を押したときの動き (kTurnSeconds。エディットカメラを回す)
    std::optional<ViewTurn> view_turn;
    std::chrono::steady_clock::time_point view_turn_start{};
    // 回り込みの途中 (M2-74。視点の右ドラッグ・向きの印のドラッグ)。中心はドラッグの始めに決める (ワールド。空なら注視点)
    struct Orbit {
        std::optional<Vec3> center;
        bool turning = true;  // 中心の点を出す (途中で Shift を押して平行移動している間は出さない)
    };
    std::optional<Orbit> orbit;
    std::optional<Vec3> wheel_center;  // ホイールの中心。続けて回している間 (wheel_until まで) は変えない
    std::chrono::steady_clock::time_point wheel_until{};
    ImVec2 view_label_min{}, view_label_max{};  // 「出力 1920 × 1080」の場所 (画面の座標。知らせと重ねないため)
    ImVec2 view_tools_min{};                    // 右下のボタンの左上
    bool view_dirty = true;
    bool view_light = false;  // 今の視点の絵は、動かしている間の軽い絵 (止まったら描き直す)
    bool crystal_pending = false;  // クリスタルのシェーダを作っている途中 (できたら視点を描き直す。M2-35)
    bool reflection_pending = false;  // 映り込みのシェーダも (M2-39)
    bool fog_pending = false;  // 霧のシェーダも (M2-54)
    bool volume_pending = false;  // 煙・雲のシェーダも (M2-55)
    bool motes_pending = false;   // 浮遊物のシェーダも (M2-56)
    double view_ms = 0.0;
    SceneRenderer renderer;

    std::unique_ptr<DWriteGlyphFactory> glyphs;
    PieceCache pieces;  // 文字分解 (M2-84) の分け方。piece_table_of で引く
    std::size_t pieces_fonts = 0;
    std::unique_ptr<ShapeWorker> worker;

    // 開いているシーン (オブジェクトの「シーンデータ」の中身)
    bool has_doc = false;
    std::string loaded_data;  // 最後に読んだ・書いた「シーンデータ」(本体の Undo などで外から変わったら読み直す)
    Scene scene;      // 編集中 (ドラッグ中の値も入る)
    Scene committed;  // 最後に確定した値 (元に戻すの履歴に積む「操作の前」)
    // その時のダイアログの文字の項目の値 (シーンの外の値。配置はギズモで動かした値。TextItemValues か空)。
    // 次の操作の「前」として、元に戻すの履歴に「後」と一緒に覚える
    HostState committed_host;
    Scene shown;      // 描くシーン = その瞬間のシーン + ダイアログの文字
    // 画面の右 (設定) と視点の操作は「その瞬間のシーン」(eval) を書き換え、フレームの終わりに apply_edit で
    // scene へ戻す (アニメしている値はその時間のキーへ、していない値は元の値へ)
    Scene eval;
    Scene eval_before;
    bool edited = false;

    // 時間 (シーン時間、秒)。本体のカーソルに合わせる (メディアオブジェクトが描いたときに知らせる時間)
    double time = 0.0;
    ObjectTime host_time;
    bool has_host_time = false;
    std::uint64_t host_time_version = 0;
    bool scrubbing = false;    // タイムラインで時間をドラッグ中 (本体からの時間で上書きしない)
    bool seek_pending = false;  // 本体のカーソルを動かす
    // エディタだけの再生 (本体は動かさない。止めたときに本体のカーソルを合わせる。editor_playback.cpp)
    bool playing = false;
    Playback playback;                                  // 今の再生。途中で範囲が変わったら作り直す
    std::chrono::steady_clock::time_point play_wall{};  // それを始めた時刻
    double play_return = 0.0;                           // 再生を始める前の時間
    long long play_passed = 0;                          // 進んだコマの数 (play_wall から)
    long long play_shown = 0, play_skipped = 0;         // 最後の再生で出したコマと、間に合わずに飛ばしたコマ (「処理時間」に出す)
    // 再生範囲 (M2-75)。本体のオブジェクトごとに、AviUtl2 を閉じるまで覚える (シーンにも履歴にも入れない)。無ければ全体
    std::unordered_map<std::int64_t, PlayRange> play_ranges;
    std::int64_t play_object = 0;  // 開いているシーンの鍵
    std::chrono::steady_clock::time_point last_seek{};

    // タイムラインで選んでいるキー
    std::string key_target;
    int key_index = -1;
    bool key_dragging = false;
    // 範囲のバーの真ん中のドラッグ (12/22。ずらす): 動かすオブジェクト・つかんだ所 (始めからの秒)・動かしたか
    std::vector<std::string> slide_ids;
    double slide_grab = 0.0;
    bool slide_moved = false;
    bool curve_open = false;  // 「イージングの曲線」の窓
    int curve_drag = -1;      // 曲線の窓でドラッグ中の点 (curve_point_pos の番号)
    std::string curve_anim;   // 曲線の窓で編集している文字アニメの id (空ならタイムラインで選んだキー)
    // 曲線の窓の表示範囲 (Ctrl+ホイールで拡大したとき。拡大していなければ曲線に合わせて自動)
    bool curve_zoomed = false;
    float curve_x0 = 0.0f, curve_x1 = 1.0f, curve_y0 = -0.25f, curve_y1 = 1.25f;
    ImVec2 curve_drag_from{0.0f, 0.0f};  // ドラッグを始めたときの点の位置 (Shift で縦か横に固定するため)
    bool curve_hovered = false;          // 曲線の窓の上 (Alt を本体のメニューに渡さないため)
    // 「パス」の窓 (S6-2。押し出しのパスを描く)
    bool path_open = false;
    std::string path_obj;      // 編集しているオブジェクトの id
    int path_part = 0;         // スイープ (S6-4) のどちらのパスか: 0 = レール、1 = 断面 (ほかの種類は 0)
    int path_contour = -1;     // 選んだ点 (輪郭の番号・点の番号)
    int path_point = -1;
    int path_drag = -1;        // ドラッグ中: 0 = 点、1 = 入るハンドル、2 = 出るハンドル、3 = ペンで足した点のハンドルを引き出す
    bool path_pen = false;     // ペン: クリックで点を足す
    bool path_new_contour = false;  // 次にペンで足す点から新しい輪郭を始める
    bool path_fit = true;      // 次のフレームで表示を形に合わせる
    float path_cx = 0.0f, path_cy = 0.0f;  // 表示の中心 (オブジェクトの px)
    float path_zoom = 1.0f;                // 1px の画面の大きさ
    text3d::Vec2 path_drag_from{};         // ドラッグを始めたときの、つかんだ物 (点・ハンドルの先) の位置
    text3d::Vec2 path_grab{};              // ドラッグを始めたときのマウスの位置 (オブジェクトの px)
    bool path_hovered = false;             // パスの窓の上 (Alt を本体のメニューに渡さないため)

    // ダイアログの文字 (メディアオブジェクトが最後に描いた値)
    TextLook look;
    bool has_look = false;
    std::uint64_t look_version = 0;
    // ダイアログの文字の配置 (位置・回転・拡大率) の項目で、トラックバーに移動が付いているもの
    // (bit 0〜6 = kTextPlaceItems の並び)。付いている値はエディタから書き換えない
    unsigned text_moving = 0;
    // ダイアログの文字の位置が前提にしているピボット (シーンデータの _text のピボット)。
    // シーンデータのピボットと違う間は、見た目の場所を保つよう位置をずらして描き、確定のときにダイアログの位置も書く
    Vec3 text_pivot_host{0.0f, 0.0f, 0.0f};
    // ダイアログの文字の項目の値 (本体が最後に描いたときの写し。エディタで変えている間はその値)。text_item_infos の並び
    TextItemValues items;
    std::vector<char> item_moving;  // トラックバーに移動が付いている項目 (エディタでは見るだけ)
    int item_editing = -1;          // エディタで変えている項目 (変え終わって書くまで本体からの値で上書きしない)
    int item_pending = -1;          // 変え終わった項目 (選ぶ窓が閉じたらダイアログへ書く)
    std::vector<std::size_t> pending_items;  // 次の確定で、シーンデータと同じ操作でダイアログへ書く項目
    std::wstring text_before_reset;                  // 次の書き込みで初めの値に置き換わる文字
    std::map<std::wstring, std::string> raw_texts;   // 置き換えた複数行の文字と、本体での書き方 (元に戻すときに書く)
    bool pending_items_reset = false;  // pending_items は 3Dテキストの追加で初めの値にするもの (本体がまだ描いていなくても書く)
    History history;
    bool request_shapes = true;  // 形を頼み直す
    bool pending_commit = false;
    bool view_drag_changed = false;
    bool wheel_pending = false;
    std::chrono::steady_clock::time_point wheel_deadline{};
    bool view_menu_object = false;  // 視点の右クリックのメニュー: オブジェクトの上で開いた (M2-2。一覧の行と同じメニュー)
    bool view_host_camera = false;  // 本体のカメラで見る (本体のカメラ制御と連携しているとき)
    // 視点のカメラ (M2-1)。エディットカメラ = 作業用の視点 (このセッションの間だけ。シーンに保存せず、元に戻すの外)。
    // view_render なら描画カメラ (一覧のカメラで本体に出すもの) で見る (マウスで動かすと描画カメラの値が変わる)。
    // 開いたときは描画カメラ (12/22 ゆむさん)。本体のカメラ制御と連携している間は、オフでも描画カメラで見る
    Camera edit_cam;
    bool view_render = true;
    std::chrono::steady_clock::time_point last_live{};
    bool interacting = false;

    // 本体のオブジェクト
    OBJECT_HANDLE object = nullptr;      // 開いているシーンを描いているオブジェクト (内部データを書き換える先)
    OBJECT_HANDLE focus = nullptr;       // 選択中のオブジェクト
    bool focus_is_ours = false;
    std::string focus_data;              // 選択中のオブジェクトの「シーンデータ」
    int edit_state = EDIT_HANDLE::EDIT_STATE_EDIT;

    // 視点の下に重ねる知らせ (editor_messages.cpp)
    std::array<std::string, kTroubleCount> trouble;  // エラー (Trouble の順。空なら無い)
    std::string notice;                              // 注意・終わった知らせ (kMessageSeconds で消える)
    Notice notice_kind = Notice::Other;
    bool notice_done = false;  // 終わった知らせ (「保存しました」など。注意の色にしない)
    std::chrono::steady_clock::time_point shapes_since{};  // 形を作り始めた時刻
    bool shapes_busy = false;

    // 表示用の名前 (タイムライン・コントロールの一覧)。変わったときだけ作る (invalidate_labels で作り直す)
    std::unordered_map<std::string, std::string> label_cache;
    std::vector<std::string> targets_cache;
    bool targets_cached = false;

    // 選択
    Selection sel = Selection::None;
    std::string sel_id;  // sel == Object のときのオブジェクトの id
    // 選んでいるオブジェクト (Ctrl / Shift + クリックで複数。ダイアログの文字は _text)。最後に選んだもの = sel
    std::vector<std::string> picked;
    // 文字アニメ (3Dテキストの設定のタブ): 選んでいるもの (カードか、タイムラインの行) の id。anim_reveal: そのタブを開いて、そのカードまで流す (1 回だけ)
    std::string picked_anim;
    bool anim_reveal = false;
    // 視点の文字がダブルクリックされた: 右の設定の「テキスト」の欄に入力を移す (1 回だけ。M2-82)
    bool text_reveal = false;
    // 縁取りの数を減らしたときに外した縁取り (シーンの文字の id ごと。内側から)。また増やしたら戻す
    std::unordered_map<std::string, std::vector<Border>> removed_borders;
    // モディファイアのカード (M2-68): 選んでいるものの id。reveal: 開いて、そこまで流す (1 回だけ。足したとき)
    std::string picked_modifier;
    bool modifier_reveal = false;
    bool card_delete = false;  // 選んでいるカードを消す (Delete キー。次に並べるとき、editor_cards.cpp が行う)
    std::optional<SceneEffect> reveal_effect;  // 「概要」で名前を押した効果: 「効果」のタブをその見出しまで流す (1 回だけ)
    std::string outliner_query;  // 一覧の「検索」の文字
    std::unordered_set<std::string> collapsed;  // 一覧で閉じている親 (このセッションの間だけ覚える)
    std::unordered_set<std::string> timeline_closed;  // タイムラインで閉じている持ち主の行 (M2-4。このセッションの間だけ)
    // キーボードが向いている区画 (place::)。上の帯・左の道具・境目を押しても、前の区画のまま
    unsigned place = place::kObjects;
    std::optional<unsigned> place_now;  // このフレームで、フォーカスのある区画が書く
    bool popup_open = false;    // このフレームの始めに、メニュー・選ぶ一覧が開いていた
    bool typing = false;        // 同じく、文字を打っていた
    bool dragging = false;      // 同じく、何かをドラッグしていた
    // ソロ表示 (M2-73)。視点に出す物だけを変え、シーンにも履歴にも入れない。始める・終えるのは toggle_solo
    std::optional<Solo> solo;
    // 視点のギズモ (S4-3)
    GizmoMode gizmo_mode = GizmoMode::Move;
    bool select_only = false;  // 道具が「選択」: ギズモを出さず、クリックで選ぶだけ (M2-64)
    GizmoHandle gizmo_hover = GizmoHandle::None;
    bool gizmo_dragging = false;
    bool gizmo_pressed = false;  // 今の左ボタンはギズモの上で押した (離したときにクリックで選ばない)
    GizmoDrag gizmo_drag;
    std::string gizmo_id;  // 動かしているオブジェクト (ダイアログの文字なら _text)
    // 複数選んでいるとき、一緒に動かすほかのオブジェクト (初めの値)
    struct GizmoMember {
        std::string id;
        Transform start;
        text3d::Mat3 parent;
    };
    std::vector<GizmoMember> gizmo_group;
    // ギズモの持ち主を直接動かす。一緒に選んだ親の子なら false (親と一緒に動くので、直接動かすと 2 回動く)
    bool gizmo_lead_moves = true;
    std::string gizmo_typed;     // ドラッグ中に打った数値
    SnapResult gizmo_hit;        // 吸い付いた所 (視点に印を出す)
    // 文字ごとのカーニング (M2-10): 選んでいる文字 (視点で、選んでいる文字のオブジェクトの文字の上を Shift+クリック)。
    // 持ち主の選択が外れる・文字列が変わると空にする
    std::string letters_of;    // 文字のオブジェクトの id
    std::string letters_text;  // 選んだときの文字列 (kerning_text)
    std::vector<int> letters;  // 制御文字を除いた文字列の位置 (小さい順)
    bool letter_dragging = false;
    Kerning letter_start;          // ドラッグを始めたときのカーニング
    text3d::Mat3 letter_linear{};  // 文字のオブジェクトの座標 → ワールドの向き (動かした量を文字の座標に直す)
    Vec3 letter_center{};          // 選んだ文字の中心 (ワールド。ギズモの原点)
    // スナップ・吸着・UV チェッカー (エディタだけ。このセッションの間だけ覚える)
    bool snap_grid = false;     // スナップ (Ctrl で一時的に逆)
    bool uv_checker = false;    // 視点を UV の市松模様で描く (M1-4。視点の左上の「表示」で選ぶ。エディタを開いている間だけ覚える)
    bool snap_objects = false;  // 吸着 (刻み・グリッドは settings.view)
    // 整列
    bool align_to_active = false;  // 基準: 最後に選んだもの (false: 選んだもの全体)
    Spacing spacing = Spacing::Centers;
    // 次の確定で、シーンデータと同じ操作で書くダイアログの文字の配置 (kPlace* の mask)
    unsigned pending_place = 0;

    // 画面の枠 (M2-64)。区画の大きさ・作業・下と右のタブ・視点を広げているか・見出しの開閉。ファイルに残す (editor_preferences.cpp)
    EditorArrangement arrange;
    bool outliner_open = false;  // 狭い窓で隠した一覧を、視点の上に重ねて出している
    // エディタの設定 (M2-64)。使う人ごとの値で、シーンには入れない。ファイルに残す (editor_preferences.cpp)
    EditorSettings settings;
    bool settings_open = false;  // 「エディタの設定」の窓
    int settings_page = 0;       // 窓の左で選んでいる分類

    // 質感の窓 (M1-3)。一覧の列・サムネイルの大きさは、このセッションの間だけ覚える (シーンに入れない)
    MaterialList material_list = MaterialList::Scene;
    float thumb_size = 0.0f;        // サムネイルの大きさ (100% 表示の px。0 なら初めの値)
    std::string sel_material;       // sel == Material のときの質感の id
    std::string sel_preset;         // sel == Preset のときのプリセットの鍵 (preset_key・preset_mark)
    PreviewShape preview_shape = PreviewShape::Auto;  // 右の設定のプレビューの形
    std::string renaming_material;  // 格子で名前を変えている質感の id (プリセットなら preset_mark、一覧のオブジェクトなら「o:<id>」)
    std::string rename_text;
    // プリセットの一覧 (M2-71)。順は PresetKind。参照先は settings.presets
    std::array<PresetShelf, kPresetKinds> shelves{PresetShelf(PresetKind::Environment), PresetShelf(PresetKind::Model), PresetShelf(PresetKind::Material)};
    PresetShelf& shelf(PresetKind kind) { return shelves[static_cast<std::size_t>(kind)]; }
    std::array<PresetThumbnails, kPresetKinds> preset_thumbs{PresetThumbnails(2), PresetThumbnails(1), PresetThumbnails(2)};
    PresetThumbnails& thumbs_of(PresetKind kind) { return preset_thumbs[static_cast<std::size_t>(kind)]; }
    BackgroundTasks file_tasks;    // プリセットの保存・名前の変更・削除 (裏で)
    std::string reveal_preset;     // 一覧の見える所まで流すプリセット (preset_mark。1 回だけ)
    PresetKind places_kind = PresetKind::Material;  // エディタの設定の「プリセット」で見ている種類
    // モデルの一覧 (M2-33)
    std::string sel_model;  // 選んでいるマス (preset.json かモデルのファイルの絶対パス)
    // モデルのメッシュの一覧 (M1-7) で選んでいるメッシュ (名前) と、その持ち主のオブジェクト
    std::set<std::string> mesh_sel;
    std::string mesh_owner;
    std::string mesh_anchor;  // Shift の範囲の始まり
    // 選んだメッシュの外接直方体 (視点の枠。選択・ファイル・大きさの合わせ方が変わったときだけ作る)
    std::vector<text3d::Bounds> mesh_boxes;
    std::weak_ptr<const ModelFile> mesh_boxes_file;  // 消したモデルを持ち続けないように weak
    std::set<std::string> mesh_boxes_sel;
    bool mesh_boxes_fit = true;
    std::string drop_hint;           // 質感をドラッグ中、落とす先の説明 (視点・枠の行が書き、運んでいる吹き出しに出す)
    MaterialThumbnails thumbs;
    // 質感の画像 (M1-5): スロットの小さな絵とエラー (視点の描画と同じ作り置き)
    std::shared_ptr<text3d::win::TextureCache> textures;
    // 環境の格子 (M1-5b)。最近使った画像はエディタの設定 (ユーザーごとのファイル。シーンに入れない)
    std::vector<std::string> recent_env;
    bool recent_env_loaded = false;
    std::vector<ComPtr<ID3D11ShaderResourceView>> texture_used;  // このフレームの画面に出す絵 (画面を描き終わるまで放さない)
    std::uint64_t texture_revision = 0;
    int backdrop_width = 0;  // 視点の背景に描いた環境の画像の横 (px)。描いていなければ 0
    int texture_open = -1;  // 設定を開いているスロット (TextureKind。-1 = なし)

    int extra_frames = 2;  // 入力の後に描く回数 (ImGui はホバーなどの反映に 1〜2 フレーム要る)
    bool in_frame = false;  // ImGui のフレームの途中
    bool live_push = false;
    std::vector<std::function<void()>> deferred;  // フレームの外で行う処理
};
extern Editor g;

//---------------------------------------------------------------------
//	editor_keymap.cpp: 命令の表 (名前・効く場所・キー・実行する関数) と、キーの判定
//---------------------------------------------------------------------
// キーで動く操作の全部 (キーの無い操作も)。並びは表 (kCommands) と同じ
enum class Command {
    // 全体
    Play, PlayAhead, RangeStart, RangeEnd, Undo, Redo, WideView, LiveUpdate, WorkLayout, WorkMaterial, WorkAnime, EditorSettings,
    // 道具
    ToolSelect, ToolMove, ToolRotate, ToolScale, Snap, Magnet, Grid, OutputFrame, CameraSwitch, BackdropSwitch, Solo,
    // オブジェクト
    Add, Duplicate, Split, Copy, Paste, Rename, SelectAll, Group, Ungroup, Delete,
    // タイムライン
    SlideStart, SlideEnd, TrimStart, TrimEnd, DeleteKey, PreviousKey, NextKey,
    // 一覧 (質感・モデル)
    ItemRename, ItemDuplicate, ItemCopy, ItemPaste, ItemDelete,
    // 右の設定のカード
    CardDelete,
};
constexpr int kCommandCount = static_cast<int>(Command::CardDelete) + 1;

const char* command_name(Command c);
unsigned command_places(Command c);  // 効く場所 (place::)
// 今のキー (「Ctrl+Z」。無ければ空)。メニューの右に出す
const char* key_text(Command c);
// 今のキーの全部 (「Ctrl+Y / Ctrl+Shift+Z」)。ボタンの説明に出す
const char* keys_text(Command c);
// 文の中の {命令の id} を今のキーに置き換えたもの。キーが無ければ「命令の名前」になる。
// <…> で囲んだ所は、キーが無ければ消える (「選んだ質感を複製します< ({item_duplicate})>」)。
// pattern は文字列リテラル (場所で覚えて、キーが変わるまで作り直さない)。戻り値は、このフレームの間だけ使う
const char* with_keys(const char* pattern);
// メニューの 1 項目。右に今のキーを出す。label が null なら命令の名前。押されたら true (実行はしない)
bool menu_command(Command c, const char* help = nullptr, bool enabled = true, const char* label = nullptr);
void run_command(Command c);
// 押されたキーの命令を行う (画面を並べ終わった後に 1 回)。locked: 本体が再生・出力中 (表示だけの命令は効く)
void run_shortcuts(bool locked);
// 窓のキーボードのメッセージを誰に渡すか。ImGui にも本体 (DefWindowProc) にも渡す・ImGui にだけ・どちらにも渡さない
enum class KeyRoute { Everyone, ImGuiOnly, Nobody };
KeyRoute route_key_message(UINT msg, WPARAM wparam, LPARAM lparam);

// キーの割り当て (エディタの設定の「ショートカットキー」。M2-70)。表の順は Command と同じ
std::span<const KeyCommand> key_table();
std::span<const ChordPair> keys_now();
void set_key_changes(KeyChanges changes);  // 変えた命令 (g.settings.keys) を置き換える
void rebuild_keymap();                     // g.settings を読み直した後
std::vector<std::string> chord_caps(const KeyChord& chord);  // キーの札 (「Ctrl」「D」。今のキーボードの刻印)
std::string chord_text(const KeyChord& chord);               // 「Ctrl+D」
const std::vector<std::string>& key_caps(Command c, std::size_t slot);  // 今のキーの札 (無ければ空)
// 次に押されたキーを、命令にも本体にも渡さずに受け取る (stop_waiting_key まで)
struct CaughtKey {
    std::optional<KeyChord> chord;
    bool cancelled = false;         // Esc
    const char* refused = nullptr;  // 登録できないキー (理由)
};
void wait_for_key();
void stop_waiting_key();
CaughtKey take_caught_key();

//---------------------------------------------------------------------
//	editor_messages.cpp: 視点の下に重ねる知らせ (注意・エラー・途中の表示) と、処理時間
//---------------------------------------------------------------------
constexpr UINT_PTR kNoticeTimer = 2;  // 注意を消すタイマー (window_proc が expire_notice を呼ぶ)

void notify(std::wstring_view text, Notice kind = Notice::Other);  // 注意。kMessageSeconds で消える
void notify_done(std::wstring_view text, Notice kind = Notice::Other);  // 終わった知らせ (「保存しました」など)
void clear_notice(Notice kind);  // その種類の注意が出ていれば消す
void expire_notice();
void set_trouble(Trouble kind, std::wstring_view text);  // 空なら直った
bool has_trouble(Trouble kind);
// 四角 (画面の座標) の下の端に重ねて描く。locked: 本体が再生・出力中
void draw_messages(ImVec2 mn, ImVec2 mx, bool locked);

//---------------------------------------------------------------------
//	editor_shell.cpp: 画面の枠: 上の帯・左の道具・区画の割り付け・作業の切り替え
//---------------------------------------------------------------------
void draw_ui();
void set_workspace(Workspace w);
void toggle_wide_view();
void reset_arrangement();  // 区画の大きさ・タブ・隠した状態・見出しの開閉を初めに戻す

//---------------------------------------------------------------------
//	editor_preferences.cpp: 「エディタの設定」の窓と、設定・区画の配置のファイル
//---------------------------------------------------------------------
LayoutRules layout_rules();  // 区画の大きさの決まり (ui_theme の値)
void load_preferences();     // 起動したとき 1 回
void save_preferences();     // 変わっていれば書く (操作の途中は呼ばない)
void draw_settings_window(bool locked);
void draw_snap_steps(bool one_row = false);  // スナップの刻みの欄 (左の道具の右クリックと、「視点」のページ)

//---------------------------------------------------------------------
//	editor_preferences_keys.cpp: 「エディタの設定」の「ショートカットキー」のページ (M2-70)
//---------------------------------------------------------------------
void draw_keys_page();
void leave_keys_page();  // ページを出していない間 (キーを待つのをやめる)

//---------------------------------------------------------------------
//	editor_preferences_presets.cpp: 「エディタの設定」の「プリセット」(参照先) のページ (M2-71)
//---------------------------------------------------------------------
void draw_presets_page();
void leave_presets_page();  // ページを出していない間 (エクスプローラーからのドラッグを受け取らない)
void open_places_page();    // 窓を開いて、このページにする (種類は g.places_kind)
void drop_places(HDROP drop);  // WM_DROPFILES

//---------------------------------------------------------------------
//	editor_host.cpp: 本体とのやり取り: 時間・シーンを開く・保存・確定・元に戻す・ダイアログの文字の項目の書き戻し
//---------------------------------------------------------------------
constexpr unsigned kPlacePosition = 0x07u, kPlaceRotation = 0x38u, kPlaceScale = 0x40u;

std::shared_ptr<const BuiltShape> worker_shape(const Object& o);
std::string u8(const std::wstring& s);
void request_frame();
void later(std::function<void()> fn);
double edit_fps();
double key_tolerance();
double snap_time(double t);
std::span<const float> host_controls();
void refresh_eval();
void refresh_host_time();
Settings host_settings();
void refresh_focus();
void remember_scene_fonts();
void invalidate_labels();
bool same_vec3(Vec3 a, Vec3 b);
void refresh_look();
bool host_camera_linked();
bool showing_host_camera();
bool viewing_render_camera();
Camera view_cam_in(const Scene& scene);
Scene shown_at(double time);  // その時間に、視点に描くシーン
std::shared_ptr<const text3d::PieceTable> piece_table_of(const Object& text);  // 文字分解 (M2-84) の分け方
void update_shown();
void toggle_solo();  // 選んでいる物のソロ表示を始める・終える (命令「ソロ表示」)
void end_solo();
bool solo_hides(std::string_view id);  // ソロ表示で隠れている (視点で選べない・動かせない)
void set_camera_target(bool on);
void reset_edit_camera();
void push_to_host(bool live);
void commit();
bool undoable_item(std::size_t i);
void undo();
void redo();
void follow_focus(bool forced, OBJECT_HANDLE forced_object);
Object* eval_object(std::string_view id);
Object* shown_text();
void structure_changed();

//---------------------------------------------------------------------
//	editor_commands.cpp: オブジェクトの選択と、追加・複製・分割・グループ・親子・削除などの操作
//---------------------------------------------------------------------
void select_object(const std::string& id);
void select_scene(Selection which);  // オブジェクトの選択を外して、右の設定にシーンの which を出す (None = 概要)
void deselect_objects();             // 何も無い所のクリック。オブジェクトを選んでいれば外す (右の設定は「概要」)
std::vector<std::string> picked_ids();
bool is_picked(const std::string& id);
std::vector<TreeRow> outliner_rows();
void select_all();
void click_select(const std::string& id, bool in_list);
const Object* letter_owner();
void sync_letters();
Object* kerning_slot(const Object& shown);
void add_shape_later(BasicShapeKind kind);
void add_extrude_later(ProfileKind kind);
void add_revolve_later();
void add_sweep_later();
void add_helix_later();
void add_light_later(LightType type);
void add_volume_later(VolumePreset preset);
void add_motes_later(MotesPreset preset);
void add_camera_later();
std::wstring choose_model_file();
std::shared_ptr<const ModelFile> load_model(const std::string& path);
void add_model_later();
std::vector<std::string> picked_shapes();
void select_added(const std::vector<std::string>& added);
void duplicate_later();
void copy_selection();
void paste_later();
bool hierarchy_op(const std::function<bool(Scene&)>& op);
std::vector<std::string> picked_unlocked(bool* locked = nullptr);
void trim_picked(bool start);
void split_later();
void set_parent_later(std::vector<std::string> ids, std::string parent);
void move_objects_later(std::vector<std::string> ids, std::string target, DropPlace place);
void group_later(std::optional<BooleanOp> boolean = std::nullopt);
void ungroup_later();
void add_group_later(bool boolean = false);
void delete_later();
const Object* picked_model();
void add_text_later();
void add_dialog_text_later();

//---------------------------------------------------------------------
//	editor_fields.cpp: 設定の 1 行 (名前の左のキーの印・数値・色・選ぶ一覧) と、変えた値の確定の見張り
//---------------------------------------------------------------------
void track(const ui::Edit& e);
void track(bool changed);
void key_row(const char* label, const char* help, const std::string& target);
void key_row(const char* label, const char* help, const std::vector<std::string>& targets);
void end_key_row();
bool num(const char* label, const char* help, float* v, const ui::Num& n, float reset);
bool num_key(const char* label, const char* help, float* v, const ui::Num& n, float reset, const std::string& target);
void srgb_key(const char* label, const char* help, Vec3* v, const std::string& target);
bool vec3_key(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset, const std::string& target,
              bool* link = nullptr);
bool int_num(const char* label, const char* help, int* v, float speed, int lo, int hi, const char* unit, int reset, ui::Range usual = {});
bool check(const char* label, const char* help, bool* v);
bool text_row(const char* label, const char* help, std::string* s);
bool option(const char* label, const char* help, bool* v);
bool vec3_row(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset);
const char* unless(bool usable, const char* reason, const char* help);
ui::Num percent(float speed, float lo, float hi);
// 閉じた見出しの右に出す要点: 数 (「3個」。無ければ何も出さない)・割合・オンとオフ
std::string count_summary(std::size_t n, const char* unit);
std::string percent_summary(float ratio);
std::string on_off_summary(bool on);
std::string with_commas(std::size_t n);
bool select_row(const char* label, const char* help, int* value, const std::vector<SelectChoice>& choices);

// 一覧から選ぶ
template <typename Enum>
bool combo_enum(const char* label, const char* help, Enum* value, const char* const* names, int count) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    int cur = static_cast<int>(*value);
    const ui::Edit e = ui::combo("##v", &cur, names, count);
    if (e.changed) *value = static_cast<Enum>(cur);
    ImGui::PopID();
    track(e);
    return e.changed;
}

//---------------------------------------------------------------------
//	editor_labels.cpp: 値の名前 (タイムラインとコントロールの一覧に出す)・イージングの一覧
//---------------------------------------------------------------------
// 「止める」の説明 (キーと、文字アニメの登場・退場で、切り替わる時間の言い方が違う。M2-57)
constexpr const char* kHoldKeyHelp = "次のキーまで値を変えず、次のキーの時間で切り替える";
constexpr const char* kHoldAnimHelp = "1 つずつ、動き終わる時間まで変えず、そこで一度に切り替える";

const char* const kAxisNames[] = {"X", "Y", "Z"};

const char* ease_label(Ease e);
bool ease_menu_items(Ease& ease, const char* hold_help);
std::span<const Ease> ease_menu();  // 選べるイージング (一覧の並び)
std::string letter_label(const std::string& text, int index);
const std::string& cached_label(const std::string& target);
const std::string& cached_value_label(const std::string& target);
const std::string& cached_owner_label(const std::string& id);
const std::vector<std::string>& cached_targets();

//---------------------------------------------------------------------
//	editor_view.cpp: 視点: 3D の絵・選択の枠・ライトとカメラの印・ドラッグで落とす所・マウスの操作
//---------------------------------------------------------------------
void render_view(bool moving, bool play_only);  // play_only: 再生だけで動いている (操作の途中でない)
// 視点の絵を描くときに渡す値
struct ViewRender {
    SceneRenderInput in;  // scene・camera は、呼ぶ側の物を指す
    int width = 0, height = 0;  // 描く先の大きさ
    bool light = false;   // 動かしている間だけ、質を落とした
};
// moving: 動かしている途中か再生中 (少し軽く描く)、size: 先読みで縦横半分に描くとき Half
ViewRender view_render(const Scene& shown, const Camera& camera, bool moving, PictureSize size = PictureSize::Full);
ComPtr<ID3D11Texture2D> make_view_texture(int width, int height);  // その描く先 (作れなければ null)
FrameCamera view_camera(ImVec2 size);
FrameCamera view_camera(const Camera& camera, ImVec2 size);  // g.shown のカメラでなく、camera で見るとき
// 視点の点 (x, y: 描く絵の左上から px) に写っている、一番手前の面 (形の無い煙・雲とライトは除く)
std::optional<SurfaceHit> surface_at(const FrameCamera& camera, float x, float y, ImVec2 size);
std::optional<text3d::Bounds> picked_letters_bounds(const Object& owner);
void draw_view();
// 視点の絵 (枠の中だけ) を四角 mn〜mx に小さく重ねる (縦横比が違えば、四角を覆うように切る)
void draw_view_picture(ImDrawList* dl, ImVec2 mn, ImVec2 mx);

//---------------------------------------------------------------------
//	editor_view_pivot.cpp: 回り込みとホイールの中心 (M2-74)
//---------------------------------------------------------------------
constexpr float kOrbitSpeed = 0.3f;  // 回り込みの、マウス 1px の角度 (度)
constexpr auto kWheelGap = std::chrono::milliseconds(400);  // ホイールが止まったとみなすまで (保存する・中心を決め直す)
// 回り込みの中心を決めて g.orbit に入れる (ドラッグの始めに 1 回)。cursor: カーソルの場所 (描く絵の左上から px)。
// 無ければ (向きの印のドラッグ)、「カーソルの下」の代わりに注視点を使う
void begin_orbit(const ImVec2* cursor = nullptr, ImVec2 size = {});
bool orbit_view(Camera& camera, ImVec2 moved);  // マウスを moved (px) 動かした分だけ、g.orbit の中心のまわりに回す
// ホイールの中心 (空なら注視点)。続けて回している間は、初めに決めた所のまま
std::optional<Vec3> wheel_center(ImVec2 cursor, ImVec2 size);
void draw_orbit_center(ImDrawList* dl, ImVec2 pos, ImVec2 size);  // 回している間の、中心の点

//---------------------------------------------------------------------
//	editor_view_tools.cpp: 視点に重ねる道具: 出力の枠・左上の「カメラ」と「表示」・右上の向きの印・右下のボタン (M2-66)
//---------------------------------------------------------------------
// 枠の外を暗くし、枠の線と「出力 1920 × 1080」を描く。area: 視点の区画、tone: 枠の中の背景の明るさ
void draw_output_frame(ImDrawList* dl, ImVec2 area_min, ImVec2 area_max, const BackdropTone& tone);
void draw_view_tools(ImVec2 area_min, ImVec2 area_max, bool locked);
// 押した向きへの動きの続き (視点を並べる前に、毎フレーム 1 回)。動いていれば true
bool advance_view_turn();
void switch_camera();  // 見るカメラの切り替え (命令「カメラの切り替え」)

//---------------------------------------------------------------------
//	editor_backdrop.cpp: プレビューの背景の設定 (環境のタブ・視点の「表示」・エディタの設定の 3 か所で同じもの) (M2-66)
//---------------------------------------------------------------------
enum class BackdropPlace { Compact, Large };  // 小さな絵を 1 行・大きな絵を 3 列
void draw_backdrop_settings(BackdropPlace place);
void refresh_backdrop_image();  // 選んでいる画像を読む (フレームの始めに 1 回)
void switch_backdrop();         // 次の背景へ (命令「プレビューの背景の切り替え」)

//---------------------------------------------------------------------
//	editor_gizmo.cpp: 視点のギズモ (移動・回転・拡大縮小・文字のカーニング)・吸着・外接直方体
//---------------------------------------------------------------------
// ギズモで動かすもの (選んでいる・見えている・ロックしていない)。
// ダイアログの文字 (text) の位置・回転・拡大率はダイアログの値なので、描くシーン (g.shown) のものを動かし、
// 離したときにダイアログへ書く
struct GizmoTarget {
    const Scene* scene = nullptr;
    const Object* object = nullptr;
    bool text = false;
    explicit operator bool() const { return object != nullptr; }
};

// 吸着・整列で使う形の外接直方体とワールド行列 (グループは中身全体。形の無いものはピボットの点)。
// shown_only: グループの中身のうち、ソロ表示で隠れた物は入れない (選択の枠・吸着の角)
Body body_of(const Scene& scene, const Object& o, bool scattered = true, bool shown_only = false);
GizmoTarget gizmo_target();
void set_gizmo_tool(std::optional<GizmoMode> mode);  // 道具を替える (空なら「選択」)。ギズモのドラッグ中は替えない
void handle_gizmo(ImVec2 size, const GizmoFrame& frame, const GizmoTarget& target);
std::optional<GizmoFrame> letter_gizmo(ImVec2 size, float length);
void handle_letter_gizmo(ImVec2 size, const GizmoFrame& frame);
void draw_gizmo(ImDrawList* dl, ImVec2 pos, const GizmoFrame& gz);
void draw_pivot(ImDrawList* dl, ImVec2 pos, const GizmoFrame& gz);
void draw_gizmo_amount(ImDrawList* dl, ImVec2 pos, ImVec2 size);
void draw_snap_mark(ImDrawList* dl, ImVec2 pos, ImVec2 size);

//---------------------------------------------------------------------
//	editor_text_split.cpp: 1文字ずつに分解・輪郭をパスに変換 (M2-83)
//---------------------------------------------------------------------
void text_split_menu();                  // 右クリックのメニューの項目
void draw_text_part_section(Object& o);  // 右の設定の「元の文字列」
void deform_range_row(Deformer& d);      // 変形のカードの「範囲」

//---------------------------------------------------------------------
//	editor_text_pieces.cpp: 文字分解 (M2-84): 右の設定と、視点の線・パーツの選択
//---------------------------------------------------------------------
void draw_text_pieces(Object& slot);                                // 右の設定の「文字分解」
bool picking_pieces();                                              // 視点の Shift+クリックが、文字ではなくパーツを選ぶか
bool toggle_piece_at(float x, float y, ImVec2 size);                // 視点の Shift+クリック
bool clear_picked_pieces();
void draw_piece_lines(ImDrawList* dl, ImVec2 pos, ImVec2 size);     // 視点の色分けの線
void watch_piece_edits();                                           // 手直しが使えなくなったら知らせる (描くシーンを作り直したとき)

//---------------------------------------------------------------------
//	editor_outliner.cpp: 左の一覧: 検索・行・右クリックのメニュー
//---------------------------------------------------------------------
// 種類ごとの色 (バー・選んだときのバー・まとまりの帯・アイコン) と名前 (M2-14)
struct KindStyle {
    ImU32 bar, picked, band;  // band: 0 ならまとまりにしない
    ImU32 icon;
    const char* label;
};

// 一覧・タイムラインのまとまりの見せ方 (M2-14)。木の並びの行ごとに、背景に重ねる帯 (外側のまとまりから) と、親子の線。
// グループ・くり抜き・合体のグループの行と中身の行に、種類の色を薄く重ねる (グループの中のグループは重なって少し濃くなる)
struct TreeLook {
    struct Row {
        int depth = 0;
        const KindStyle* kind = nullptr;  // オブジェクトの行だけ
    };
    struct Band {
        std::size_t group;  // まとまりの行の番号
        ImU32 color;
    };
    std::vector<Row> rows;
    std::vector<std::vector<Band>> bands;
    std::vector<std::vector<TreeGuide>> guides;

    explicit TreeLook(std::vector<Row> list) : rows(std::move(list)), bands(rows.size()) {
        std::vector<int> depths;
        for (const Row& r : rows) depths.push_back(r.depth);
        guides = tree_guides(depths);
        std::vector<Band> inside;  // 今の行を含むまとまり
        for (std::size_t i = 0; i < rows.size(); ++i) {
            while (!inside.empty() && rows[inside.back().group].depth >= rows[i].depth) inside.pop_back();
            if (rows[i].kind && rows[i].kind->band != 0) inside.push_back({i, rows[i].kind->band});
            bands[i] = inside;
        }
    }
    // 行 i の親子の線: 親の三角の下から、子の行へ。グループ・くり抜き・合体は種類の色。x0: 段 0 の三角の左、step: 1 段の字下げ、
    // top〜bottom: 行の上 (前の行とのすき間も) から下まで、mid: 行の真ん中、x1: 横の線の右の端
    void draw_guides(ImDrawList* dl, std::size_t i, float x0, float step, float top, float mid, float bottom, float x1) const {
        for (const TreeGuide& guide : guides[i]) {
            const Row& up = rows[guide.ancestor];
            const bool colored = up.kind && up.kind->band != 0;
            const ImU32 col = colored ? up.kind->picked : ui::color::tree_line;
            const float line = ui::px(colored ? ui::kLineBold : ui::kLine);
            const float x = std::floor(x0 + step * static_cast<float>(up.depth) + ui::icon_width() * 0.5f);
            dl->AddLine(ImVec2(x, top), ImVec2(x, guide.continues ? bottom : mid), col, line);
            if (guide.joins) dl->AddLine(ImVec2(x, mid), ImVec2(x1, mid), col, line);
        }
    }
};

// 一覧のドラッグで運ぶもの (id を改行でつなぐ)
constexpr char kDragObjects[] = "scene3d_objects";

void object_menu();
void rename_picked();  // 最後に選んだ物の名前を、一覧の行で打つ
void timeline_object_menu(const Object& o);
const char* object_label(const Object& o);
const KindStyle& kind_style(ObjectKind kind);
std::unordered_map<std::string_view, const char*> boolean_badges(const Scene& scene);
std::string badge_help(const char* badge);
std::vector<std::string> split_ids(const std::string& s);
void draw_outliner();

//---------------------------------------------------------------------
//	editor_add_menu.cpp: 追加メニューと、種類ごとの絵
//---------------------------------------------------------------------
// kind: type の中の種類 (AddItem::kind と同じ)
ui::Icon kind_icon(ObjectType type, int kind = 0);
ui::Icon object_icon(const Object& o);
void open_add_menu(std::optional<ImVec2> at = std::nullopt);  // at: 左上の場所。無ければマウスの所
void draw_add_menu();
const char* const kAddMenuHelp = "図形・ライト・カメラなどを選んで足すメニューを開きます";

//---------------------------------------------------------------------
//	editor_inspector.cpp: 右の設定の入口 (タブ・一番上の行)、オブジェクトに共通の設定 (ピボット・親・出す範囲・整列)
//---------------------------------------------------------------------
void pivot_buttons(const std::string& id, const std::function<void(Vec3)>& set);
void parent_row(const std::string& id);
void draw_inspector();

//---------------------------------------------------------------------
//	editor_cards.cpp: 右の設定に縦に積むカード (モディファイア・文字アニメ): 選ぶ・並べ替え・オンとオフ・削除
//---------------------------------------------------------------------
struct StackCard {
    std::string id;    // この並びの中で 1 つだけ
    std::string name;
    std::string sub;   // 名前の右に薄く (組み合わせる形の名前)
    ui::Icon icon;
    ImU32 icon_color;
    bool enabled = true;
    const char* eye_help = nullptr;     // オフにするとどうなるか
    const char* remove_help = nullptr;  // 消すとどうなるか
};
struct CardStack {
    const char* drag_type = "";      // つまみで運ぶ物の種類 (ほかの並びへは落とせない)
    std::string owner;               // 持ち主の id (カードの開閉を、持ち主ごとに覚えるため)
    std::string* picked = nullptr;   // 選んでいるカードの id
    bool reveal = false;             // 選んでいるカードを開いて、見える所まで流す
    bool locked = false;             // ロック中 (呼ぶ側で begin_disabled の中に置く。Delete も効かせない)
    // 番号 from を番号 to へ動かせない理由 (動かせるなら null)
    std::function<const char*(std::size_t from, std::size_t to)> blocked;
    std::function<void(std::size_t)> rows;  // 開いているカードの中の項目
};
// カードにした操作 1 つ。並べ終わった後に、呼ぶ側が値を変える (1 つの操作 = 元に戻す 1 回)
struct CardEdit {
    enum class What { None, Toggle, Move, Remove } what = What::None;
    std::size_t at = 0, to = 0;  // カードの番号。to は動かした後の番号 (Move)
};
CardEdit draw_cards(const CardStack& stack, const std::vector<StackCard>& cards);
// list の index 番目の名前。kind_of の同じ物がほかにもあれば、上から何番目かを後ろに付ける (「曲げ 2」)
template <typename T, typename KindOf>
std::string numbered_name(const char* label, const std::vector<T>& list, std::size_t index, const KindOf& kind_of) {
    std::size_t same = 0, order = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (kind_of(list[i]) != kind_of(list[index])) continue;
        ++same;
        if (i <= index) ++order;
    }
    return same > 1 ? std::string(label) + " " + std::to_string(order) : std::string(label);
}

//---------------------------------------------------------------------
//	editor_inspector_text.cpp: 右の設定: 3Dテキスト (ダイアログの文字・シーンの文字の項目、カーニング)
//---------------------------------------------------------------------
void apply_items_local();
void draw_text_inspector(ObjectTab tab);
void draw_scene_text_items(Object& o, ObjectTab tab);
void draw_text_kerning(const Object& slot);
void flush_text_items();

//---------------------------------------------------------------------
//	editor_inspector_text_anim.cpp: 右の設定: 文字アニメのカードと、追加のメニュー
//---------------------------------------------------------------------
const char* text_anim_kind_label(TextAnimKind kind);
ui::Icon text_anim_icon(TextAnimKind kind);
std::string text_anim_name(const Scene& scene, std::size_t index);  // カードとタイムラインの名前。同じ文字に同じ種類が 2 つ以上あれば番号を付ける
std::string text_anim_full_name(const Scene& scene, std::size_t index);  // どの文字のものかも付けた名前 (「見出し: 波」。ダイアログの文字なら「文字アニメ (波)」)
void add_text_anim_menu(const Object& text);
void draw_text_anim_cards(const Object& text);

//---------------------------------------------------------------------
//	editor_inspector_camera.cpp: 右の設定: 視点とカメラ (場所・レンズ・ピント・ぼけ)、本体のカメラ制御
//---------------------------------------------------------------------
const char* const kEditCameraLinked = "本体のカメラ制御と連携している間は使えません";

void draw_camera_inspector();
std::vector<const Object*> scene_cameras();       // 一覧のカメラ (描画カメラに選べるもの)
void set_render_camera(const std::string& id);  // 描画カメラを替える (シーンの値)
void draw_camera_place_section(Object& o);
void draw_camera_lens_section(Object& o);
void draw_camera_focus_section(Object& o);
void draw_camera_blur_section(Object& o);
void draw_camera_bokeh_section(Object& o);

//---------------------------------------------------------------------
//	editor_inspector_light.cpp: 右の設定: ライティングとライト (場所・配光・影)、オブジェクトの影
//---------------------------------------------------------------------
void draw_lighting_inspector();
void draw_light_place_section(Object& o);
void draw_light_section(Object& o);
void draw_light_profile_section(Object& o);
void draw_light_shadow_section(Object& o);
void draw_object_shadow_section(ShadowFlags& f);
std::string shadow_summary(const ShadowFlags& f);  // 見出しの要点 (落とす・受ける)

//---------------------------------------------------------------------
//	editor_inspector_scene.cpp: 右の設定: シーン全体 (効果・環境・大気・霧・コントロール・設定)
//---------------------------------------------------------------------
void draw_effects_inspector();
void draw_environment_inspector();
// 景色の格子と明るさ・回転 (「環境」のタブと「概要」)。compact: 小さな格子だけにして、画像を足すボタンなどは出さない
void draw_environment_basics(Environment& e, bool compact);
void draw_fog_inspector();
void draw_quality_rows(RenderQuality& q, bool rays);  // 描き方の品質の項目。rays: レイトレースも (出力だけ)
void draw_settings_inspector();
void draw_controls_inspector();

//---------------------------------------------------------------------
//	editor_inspector_overview.cpp: 右の設定: シーンのタブの表と、何も選んでいないときの「概要」
//---------------------------------------------------------------------
// シーンのタブ = 一覧の「シーン」の行。どちらもこの 1 つの表から作る。概要 (Selection::None) は一覧に出さない
struct SceneRow {
    const char* label;
    const char* words;  // 検索の別名
    ui::Icon icon;
    Selection which;
};
std::span<const SceneRow> scene_tabs();  // 概要 + 一覧の 7 行
std::span<const SceneRow> scene_rows();  // 一覧の 7 行
std::string scene_summary();             // 「1920 × 1080・60 fps・5 秒」
void draw_scene_overview();

//---------------------------------------------------------------------
//	editor_inspector_shape.cpp: 右の設定: 図形・宝石・押し出し・回転体・スイープ
//---------------------------------------------------------------------
void draw_shape_section(Object& o);
void draw_bevel_rows(Object& o);
// ベベルの形を選ぶ格子 (絵 = その形の断面の線)。value: ダイアログの値 (bevel_profile_dialog_value)
ui::Edit bevel_profile_grid(int* value, const char* help);
// 種類ごとの見出し。tab のタブに置くものだけを出す (UI_GUIDE の「右の設定のタブ」)
void draw_extrude_sections(Object& o, ObjectTab tab);
void draw_revolve_sections(Object& o, ObjectTab tab);
void draw_sweep_sections(Object& o, ObjectTab tab);

//---------------------------------------------------------------------
//	editor_inspector_material.cpp: 右の設定: 質感 (値・テクスチャ・シェーダー)、質感の枠の行・割り当て・ドラッグ
//---------------------------------------------------------------------
// 運んでいる質感 (「m:<id>」か、プリセットの鍵「p:<番号>」「u:<ファイル>」)
struct MaterialDrag {
    std::string id;
    std::optional<Material> make;  // プリセット: 落としたら作る新しい質感
    std::string name;              // 運んでいる物の名前
    const Material* made() const { return make ? &*make : nullptr; }
};

int material_users(const std::string& id);
ImTextureID material_thumb(const Material& m, float size, bool in_row = false);
ImTextureID preset_thumb(const std::string& key, float size);  // 内蔵のプリセット
Material* eval_material(std::string_view id);  // 無ければ null
void select_material(const std::string& id);
std::optional<MaterialDrag> parse_material_drag(const std::string& payload);
MaterialDrag preset_drag(const std::string& key);
std::string slot_name(const Object& o, int slot);
void drop_material_later(const std::string& object_id, std::vector<int> slots, const MaterialDrag& drag);
void assign_objects_later(std::vector<std::string> ids, const MaterialDrag& drag);
void assign_picked_command(const MaterialDrag& drag);
std::string drag_label(const std::string& name);
void slot_material_row(Object& o, int slot, const char* label, const char* help, const char* same,
                       const Material* item = nullptr);
void draw_text_material_rows(Object& o, const TextLook& look);
void draw_shape_material_section(Object& o);
void material_color_row(Material& m, const char* label, const char* help);
void draw_material_inspector();
void draw_preset_inspector();

//---------------------------------------------------------------------
//	editor_presets.cpp: プリセット: 参照先ごとの一覧と操作 (3 種類の共通の部品)・質感のプリセットの鍵
//---------------------------------------------------------------------
const char* const kUserPresetMark = "自作";  // 一覧の名前の右の印
const char* const kPbrMark = "PBR";          // PBR セットの画像 (押すと、質感の値はその場で作る)
const char* const kPresetFolderHelp =
    "プリセットの場所 (1 つ 1 フォルダ)。フォルダごと渡せば、ほかの人も画像・モデルのファイルごと使えます。もらったものを入れたら、一覧を開き直すと出ます";

const char* const kNoMaterial = "なし";      // 前面の枠に質感を割り当てていない (白 (非金属) で描く。M2-12)

// ユーザーのプリセットの操作 (M1-8)。ファイルの操作なので、シーンの Undo には入らない
const char* const kSavePresetHelp =
    "選んだ質感の今の値と画像を、自作のプリセットとして保存します (キーは含みません)。元の画像を消しても、ほかのプロジェクトでも使えます";

// ---- 一覧と参照先 (M2-31・M2-71。質感・モデル・環境マップ) ----
constexpr UINT WM_APP_PRESETS = WM_APP + 6;     // 参照先を読んだ・保存などが終わった (裏のスレッドから)
constexpr UINT_PTR kPlacesTimer = 3;            // 外した参照先が戻ったかを見るタイマー (一覧を出している間だけ)
void start_presets();                           // 窓を作ったとき
void stop_presets();
void update_presets();                          // フレームの始めに 1 回: 参照先の設定が変わっていれば読み直し、小さな絵を描く
void presets_changed();                         // WM_APP_PRESETS
void check_places();                            // kPlacesTimer
bool presets_pending();                         // 描いている途中の小さな絵がある
PresetShelf& show_shelf(PresetKind kind);       // 一覧を並べる前に毎フレーム
void open_places_later(PresetKind kind);        // エディタの設定の「プリセット」を開く
std::string count_text(std::size_t n);          // 「1,204」
std::string place_state(const PresetGroup& group, std::size_t shown);  // 見出しの右の文字 (件数・読んでいます…・見つかりません)
bool place_lost(const PresetGroup& group);
bool place_titled(const PresetShelf& shelf, const PresetGroup& group);  // 一覧で見出しを付けるか (参照先が 1 つだけ・読み終わって空なら付けない)
std::string cut_note(const PresetGroups& groups);  // 上限を超えて出していない物があるときの説明 (無ければ空)
bool is_preset_file(const PresetItem& item);       // 保存したプリセット (そのまま置いたファイルと PBR セットではない)
const char* item_mark(const PresetItem& item);     // 名前の右の印 (無ければ null)
PresetThumbnails::Thumb item_thumb(PresetKind kind, const PresetItem& item, float size);  // 小さな絵 (見えている物だけ呼ぶ)
// 検索の欄と、参照先で絞るメニューのボタン。幅 width (今の画面の px) の中に並べる (検索の欄が伸び縮みする)
struct ShelfToolsWidth {
    float usual, least;  // ふつうの幅と、一番狭い幅
};
ShelfToolsWidth shelf_tools_width(const PresetShelf& shelf);
void shelf_tools(PresetShelf& shelf, float width);
// 1 つの参照先の物を格子に並べる。index: group.items の番号
void shelf_cells(ui::CellGrid& grid, PresetKind kind, const PresetGroup& group, const std::function<void(const PresetItemPtr&)>& cell);

std::string preset_mark(PresetKind kind, std::string_view key);  // 選んでいる・名前を変えている印 (質感は選択・ドラッグの中身の鍵も)
void start_rename_preset(PresetKind kind, const PresetItem& item);  // できなければ理由を知らせる
void rename_preset_later(PresetKind kind, const std::string& key, std::string name);
void delete_preset_later(PresetKind kind, const std::string& key);
void open_place_later(const std::string& path, bool folder);  // エクスプローラーで開く (folder でなければ、そのファイルのフォルダ)
void open_save_place_later(PresetKind kind);
// 右クリックのメニューの、名前を変更・フォルダを開く・削除 (keys: 一覧の命令のキーを右に出す)
void preset_item_commands(PresetKind kind, const PresetItem& item, bool keys);
std::string preset_delete_block(PresetKind kind, const PresetItem& item);  // 削除できない理由 (できれば空)
extern const char* const kPresetDeleteHelp;
void save_preset_later(PresetKind kind, std::string name, Scene scene, bool rename_after);

bool cell_rename_input(ImVec2 at, ImVec2 image);
const std::vector<SelectChoice>& preset_choices();
const char* preset_name(int value);
std::string preset_key(int value);
bool is_user_preset_key(const std::string& key);
PresetItemPtr find_user_preset(const std::string& key);
std::optional<Material> preset_material_of(const std::string& key);
PresetItemPtr user_preset_commands(const char* help);  // メニューに自作のプリセットを並べる。押されたもの (無ければ null)
const SelectChoice* builtin_preset_commands(const char* help, int current = -1);
void save_user_preset_later(const std::string& material);
void add_preset_material_later(const std::string& key);

//---------------------------------------------------------------------
//	editor_inspector_model.cpp: 右の設定: 読み込んだモデル (ファイル・メッシュ・質感スロット)
//---------------------------------------------------------------------
void assign_meshes_later(const std::string& object_id, std::vector<std::string> meshes, const MaterialDrag& drag);
void draw_model_sections(Object& o, ObjectTab tab);

//---------------------------------------------------------------------
//	editor_inspector_modifiers.cpp: 右の設定: モディファイア (変形・くり抜き・合体・散布)
//---------------------------------------------------------------------
std::string deform_name(const Object& o, std::size_t index);  // カードとタイムラインの名前。同じ種類が 2 つ以上あれば番号を付ける
void add_modifier_menu(Object& o);
void draw_modifier_cards(Object& o);
bool in_boolean(const Object& o);
void draw_boolean_operand_section(Object& o);
void draw_boolean_group_section(Object& o);

//---------------------------------------------------------------------
//	editor_inspector_air.cpp: 右の設定: 煙・雲と浮遊物
//---------------------------------------------------------------------
void draw_volume_sections(Object& o, ObjectTab tab);
void draw_motes_sections(Object& o, ObjectTab tab);

//---------------------------------------------------------------------
//	editor_library.cpp: 下の区画の「質感」「モデル」の一覧 (サムネイルの格子)
//---------------------------------------------------------------------
// モデルのプリセット (M2-33) の保存
const char* const kSaveModelHelp =
    "モデルのファイル (使う .bin・.mtl・画像も) と、大きさ・回転・質感・変形の今の値を、自作のプリセットとして保存します (位置とキーは含みません)。"
    "元のファイルを消しても、ほかのプロジェクトでも使えます";

void save_model_preset_later(const std::string& id);
void add_model_item_later(const std::string& key, Vec3 at = {});
float library_cell_size();  // 質感・モデルの一覧の 1 マスの 1 辺 (今の画面の px)
// tabs_right: 左のタブの右端 (画面の座標)。上の行の高さ・場所は、直前のタブに合わせる
void draw_material_panel(float tabs_right);
void draw_model_panel(float tabs_right);
// 質感・モデルの一覧で選んでいるものへの操作 (命令の表から)
void rename_library_item();
void duplicate_library_item();
void copy_library_item();
void paste_library_item();
void delete_library_item();

//---------------------------------------------------------------------
//	editor_timeline_bar.cpp: タイムラインの上の行: 再生・時間と、選んだキーの設定
//---------------------------------------------------------------------
void draw_timeline_bar(float tabs_right);  // tabs_right: 左のタブの右端 (画面の座標)。行の高さ・場所は、直前のタブに合わせる

//---------------------------------------------------------------------
//	editor_timeline.cpp: タイムライン: 目盛り・行・キー・出す範囲のバー
//---------------------------------------------------------------------
// 時間を並べる範囲 (画面の座標)
struct TimeArea {
    float left = 0.0f, right = 0.0f;  // 名前の列の右端から、区画の右の端まで
    float x0 = 0.0f, w = 1.0f;        // 0 秒の場所と、length 秒の長さ (左右は、端のキーと印が切れないように空ける)
    double length = 1.0;

    float x_of(double t) const { return x0 + static_cast<float>(t / length) * w; }
    double t_of(float x) const { return std::clamp(static_cast<double>((x - x0) / w) * length, 0.0, length); }
};
void seek_host();
std::vector<ImVec2> ease_graph(const EaseCurve& curve, int steps);
void slide_picked_to_now(bool start);
void delete_selected_key();
void go_to_key(bool next);  // 前・次のキーの時間へ
void draw_timeline(float names_right);  // names_right: 名前の列の右端 (画面の座標)

//---------------------------------------------------------------------
//	editor_play_cache.cpp: 再生の先読み (描いたコマを残して、次の周で出す。M2-76)
//---------------------------------------------------------------------
// 今のコマの絵を残してあれば、視点の絵に書いて true。r: 今描くはずの絵。play_only でなければ、いつも false
bool begin_play_picture(const ViewRender& r, bool play_only);
// 描いた絵を残し始める (残してよい絵なら)。shapes_ready: 今の値の形で描けた
void keep_play_picture(const SceneRenderReport& report, bool drawn, bool shapes_ready);
// 再生中に形の値が変わっていたら、形を頼み直す。wait: 出来るまで少し待つ
void follow_play_shapes(bool wait);
bool play_shapes_ready();     // 今の値の形が出来ている
void forget_play_shapes();    // ほかの所が形を頼んだ
void update_play_cache();     // フレームごと: 残し終わった絵を受け取り、今の値での各コマの鍵を確かめる
void clear_play_cache();      // 全部捨てる (シーンを切り替えた・エディタを閉じた)
view_grid_gpu::GridDepth shown_depth();  // 今出している視点の絵の深度
PlayCacheStats play_cache_stats();
// ---- ここから、再生の前に描くとき (editor_play_ahead.cpp) だけが使う ----
PlayCache& play_cache();
FrameKeys& play_keys();        // コマごとの、今の値での鍵 (大きさは Full)
PictureKeeper& play_keeper();
void take_play_pictures();     // 残し終わった絵を受け取る
// 今の値の元 (source_key)。どのコマの鍵も、これが同じ間は変わらない
void refresh_play_source();
PictureKey play_source();
PictureKey play_outside();     // 画像などのファイルとフォントの鍵
bool play_files_settled();     // そのファイルは、しばらく変わっていない (変わった直後は、前の画像で描くことがある)
PictureKey play_frame_key(long long frame);
std::size_t play_raw_bytes();  // 詰める前の 1 枚の大きさ
PictureSize play_size();       // 先に描いた大きさ。半分なら、再生でも半分の絵から出す
void set_play_size(PictureSize size);
// 描いた絵が残してよい物か: 途中 (シェーダの用意ができたら変わる)・足りない (読めない画像などがある)
enum class PictureState { Whole, Making, Broken };
PictureState picture_state(const SceneRenderReport& report);
bool capture_play_picture(ID3D11Texture2D* picture, const Camera& camera, long long frame, const PictureKey& key);  // 残し始める。空きが無ければ false
void save_view_depth();        // 視点と違う絵を描く前に: 視点の絵の深度は同じ所に上書きされるので、写しておく
void count_ahead_picture();

//---------------------------------------------------------------------
//	editor_play_ahead.cpp: 範囲を先に描いておく (「範囲を先読みして再生」・手を止めている間の先読み。M2-78)
//---------------------------------------------------------------------
constexpr UINT_PTR kAheadTimer = 4;  // 手を止めたかを見るタイマー (「自動で先読み」がオンの間だけ)
void toggle_play_ahead();       // 命令「範囲を先読みして再生」。描いている途中か、それで始めた再生の間なら、やめる
bool escape_play_ahead();       // Esc: 描いている途中ならやめて true
void leave_play_ahead();        // 何も知らせずにやめる (描いたコマは残る)
void advance_play_ahead();      // 続きを数枚描く (画面を出した後に、毎フレーム 1 回)
bool play_ahead_busy();         // 続きがある (画面を出し続ける)
void update_idle_timer();
void check_idle_ahead();        // kAheadTimer
void throw_play_pictures();     // 使う人が全部捨てる
void release_play_ahead();      // 終わるとき
// 視点の下の箱 (進み具合か、大きさの選択)。bottom_of: 左の端 x・大きさ size の箱を置ける下の端。出したら上の端
std::optional<float> draw_play_ahead_box(ImVec2 mn, ImVec2 mx, const std::function<float(float x, ImVec2 size)>& bottom_of);
void draw_kept_frames(const TimeArea& area, float top, float h);  // 目盛りの下の青い線

//---------------------------------------------------------------------
//	editor_playback.cpp: エディタの再生と、タイムラインの再生範囲
//---------------------------------------------------------------------
bool can_play();  // 再生の長さがある
void start_playback();
void start_prepared_playback(const std::optional<FrameSpan>& part);  // 先に描いた後。part: 全部は入らなかったとき、描いてある所だけ
bool playing_prepared();            // それで始めた再生の途中
Playback whole_playback();          // 今の範囲の全部を、始めから再生するもの
// stay: 「止めたら始めた時間に戻る」でも、今の時間に止める (値を変えたとき。キーを打った時間から離れないように)
void stop_playback(bool stay = false);
void advance_playback();               // 再生中: 実時間で時間を進める (フレームの始めに)
void schedule_play_frame();            // 再生中: 次のコマの時刻に、もう一度描かせる (フレームの終わりに)
void release_play_clock();             // 終わるとき
void draw_play_menu();                 // 直前の再生ボタンの右クリックのメニュー
void identify_play_object();           // 開いたオブジェクトの再生範囲を使う (g.object を変えたときに)
void set_range_edge(bool start);       // 範囲の始め・終わりを今の時間に
void draw_play_range(const TimeArea& area, float top, float h);                     // 目盛りの上の帯
void shade_outside_range(ImDrawList* dl, const TimeArea& area, float y0, float y1);  // 範囲の外を薄くする

//---------------------------------------------------------------------
//	editor_curve.cpp: イージングの曲線の窓
//---------------------------------------------------------------------
bool has_curve_shape(Ease e);   // 形を変えられる
bool has_curve_window(Ease e);  // 曲線の窓に出せる (「止める」は見るだけ)
const char* curve_window_name(Ease e);  // 窓を開く操作の名前と説明
const char* curve_window_help(Ease e);
bool curve_window_button(Ease e);
void open_curve_for_key();
void open_curve_for_anim(const std::string& id);
void draw_curve_editor();

//---------------------------------------------------------------------
//	editor_path.cpp: パスの窓 (押し出し・回転体の断面・スイープのレール)
//---------------------------------------------------------------------
void open_path_editor(const std::string& id, int part = 0);
void draw_path_editor();

}  // namespace scene3d::plugin::editor
