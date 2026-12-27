#include "editor.hpp"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "common.hpp"
#include "environment_thumbs.hpp"
#include "glyph_factory.hpp"
#include "height_images.hpp"
#include "material_thumbs.hpp"
#include "model_thumbs.hpp"
#include "perf_panel.hpp"
#include "view_grid_gpu.hpp"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "imgui_stdlib.h"
#include "plugin_state.hpp"
#include "scene3d/arrange.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/gizmo.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/history.hpp"
#include "scene3d/kerning.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/light.hpp"
#include "scene3d/model.hpp"
#include "scene3d/number_input.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/pbr_set.hpp"
#include "scene3d/recent_files.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/material_preview.hpp"
#include "scene3d/object_edit.hpp"
#include "text3d/builtin_image.hpp"
#include "text3d/ray_sampling.hpp"
#include "text3d/surface_shader.hpp"
#include "text3d/tessellate.hpp"
#include "scene3d/scatter_surface.hpp"
#include "scene3d/scene_copies.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape_worker.hpp"
#include "scene3d/text_look.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/volume.hpp"
#include "scene_renderer.hpp"
#include "scene_store.hpp"
#include "text_items.hpp"
#include "ui_theme.hpp"
#include "ui_widgets.hpp"
#include "user_presets.hpp"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

namespace scene3d::plugin {

namespace {

using Microsoft::WRL::ComPtr;
using text3d::Vec3;

constexpr wchar_t kWindowClass[] = L"Scene3DEditorWindow";
constexpr UINT WM_APP_EVENT = WM_APP + 1;     // wparam = EVENT_TYPE
constexpr UINT WM_APP_OPEN = WM_APP + 2;      // lparam = OBJECT_HANDLE (「エディタで開く」)
constexpr UINT WM_APP_SHAPES = WM_APP + 3;    // 裏のスレッドで形が出来た
// 画面を描き終えてから行う処理 (ファイル選択・本体への書き戻し)。これらは中でメッセージを回すことがあり、
// ImGui のフレームの途中で WM_PAINT が入れ子になると壊れるため、フレームの外で行う
constexpr UINT WM_APP_DEFERRED = WM_APP + 4;
constexpr UINT WM_APP_RENDERED = WM_APP + 5;  // メディアオブジェクトが描いた (ダイアログの文字が変わったかもしれない)
constexpr UINT_PTR kFrameTimer = 1;           // 操作中・入力中に画面を描き続けるタイマー
constexpr UINT kFrameTimerMs = 16;
constexpr auto kWheelCommitDelay = std::chrono::milliseconds(400);  // ホイールが止まってから保存するまで
constexpr auto kLiveCommitInterval = std::chrono::milliseconds(150);  // 「ドラッグ中も本体に反映」の間隔
constexpr auto kSeekInterval = std::chrono::milliseconds(60);         // 時間をドラッグ中に本体のカーソルを動かす間隔
constexpr double kThumbBudgetMs = 12.0;  // 質感のサムネイルを 1 フレームに描く時間 (1 つは必ず描く。M1-3)
constexpr int kMaxViewportSize = 4096;

const char* const kEnvNames[] = {"スタジオ", "暖色スタジオ", "ネオン", "屋外", "黒バック", "大気"};
static_assert(std::size(kEnvNames) == text3d::kEnvPresetCount, "EnvPreset と合わせる");

// 文字はダイアログで編集する (エディタでは見るのと、質感・ベベルの形の切り替えだけ)。
// エディタはシーン全体 (カメラ・ライティング・環境・効果・設定) を受け持つ
// Object = 一覧のオブジェクト (sel_id)。ダイアログの文字 (_text) は Text
// Material = 質感の一覧で選んだシーンの質感、Preset = 質感の一覧で選んだプリセット (M1-3)
enum class Selection { None, Text, TextAnim, Object, Camera, Lighting, Environment, Fog, Effects, Controls, Settings, Material, Preset };
// 質感の一覧の左の列 (M1-3)
enum class MaterialList { Scene, Presets, Unused };
// 質感を運ぶドラッグ＆ドロップの種類。中身は「m:<質感の id>」か「p:<プリセットの番号>」
constexpr const char* kMaterialPayload = "SCENE3D_MATERIAL";
// モデルの一覧から視点へのドラッグ (M2-33)。中身は preset.json かモデルのファイルの絶対パス
constexpr const char* kModelPayload = "SCENE3D_MODEL";
// 下の区画のタブ
enum class BottomTab { Timeline, Materials, Models };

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
    // エディタだけの再生 (本体は動かさない。止めたときに本体のカーソルを合わせる)
    bool playing = false;
    std::chrono::steady_clock::time_point play_wall{};
    double play_from = 0.0;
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
    bool live_update = false;  // ドラッグ中も本体に反映
    bool wheel_lens = false;   // ホイール: false = カメラ位置 (近づく・離れる) / true = レンズ (画角)。Ctrl で逆
    bool lens_keep_size = true;  // 画角を変えても注視点の面の大きさを保つ (レンズ。視点を前後に動かす)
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
    std::wstring status;

    // 表示用の名前 (タイムライン・コントロールの一覧)。変わったときだけ作る (invalidate_labels で作り直す)
    std::unordered_map<std::string, std::string> label_cache;
    std::vector<std::string> targets_cache;
    bool targets_cached = false;

    // 選択
    Selection sel = Selection::None;
    std::string sel_id;  // sel == Object のときのオブジェクトの id
    // 選んでいるオブジェクト (Ctrl / Shift + クリックで複数。ダイアログの文字は _text)。最後に選んだもの = sel
    std::vector<std::string> picked;
    std::unordered_set<std::string> collapsed;  // 一覧で閉じている親 (このセッションの間だけ覚える)
    std::unordered_set<std::string> timeline_closed;  // タイムラインで閉じている持ち主の行 (M2-4。このセッションの間だけ)
    bool outliner_focused = false;  // 一覧にキーボードが向いている (Delete で消す)
    bool view_focused = false;      // 視点にキーボードが向いている
    bool timeline_focused = false;  // タイムラインにキーボードが向いている (Alt+[ / ] を受ける)
    BasicShapeKind tool_shape = BasicShapeKind::Box;  // 一覧の上の図形のアイコンで追加する図形 (右クリックで選ぶ)
    LightType tool_light = LightType::Point;          // 一覧の上のライトのアイコンで追加するライト (右クリックで選ぶ)
    VolumePreset tool_volume = VolumePreset::Smoke;   // 一覧の上の煙・雲のアイコンで追加するもの (右クリックで選ぶ。M2-55)
    MotesPreset tool_motes = MotesPreset::Dust;       // 浮遊物のアイコンも (M2-56)
    ProfileKind tool_profile = ProfileKind::Star;     // 一覧の上の押し出しのアイコンで追加する形 (右クリックで選ぶ)
    // 視点のギズモ (S4-3)
    GizmoMode gizmo_mode = GizmoMode::Move;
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
    // スナップ・吸着 (エディタだけの設定。このセッションの間だけ覚える)
    bool snap_grid = false;     // スナップ (Ctrl で一時的に逆)
    bool uv_checker = false;    // 視点を UV の市松模様で描く (M1-4。視点の右クリックでオン・オフ。エディタを開いている間だけ覚える)
    bool show_grid = true;      // 視点の床のグリッド (12/22。視点の右クリックでオン・オフ。エディタを開いている間だけ覚える)
    bool snap_objects = false;  // 吸着
    GizmoSnap snap_steps;       // 刻み
    // 整列
    bool align_to_active = false;  // 基準: 最後に選んだもの (false: 選んだもの全体)
    Spacing spacing = Spacing::Centers;
    // 次の確定で、シーンデータと同じ操作で書くダイアログの文字の配置 (kPlace* の mask)
    unsigned pending_place = 0;

    // 右の設定の幅・下のタイムラインの高さ (px。境目のドラッグで変える。0 なら初めの値。このセッションの間だけ覚える)
    float inspector_w = 0.0f;
    float timeline_h = 0.0f;

    // 質感の窓 (M1-3)。下の区画のタブ・一覧の列・サムネイルの大きさはエディタの設定 (シーンに入れない。このセッションの間だけ)
    BottomTab bottom_tab = BottomTab::Timeline;
    MaterialList material_list = MaterialList::Scene;
    float thumb_size = 0.0f;        // サムネイルの大きさ (100% 表示の px。0 なら初めの値)
    std::string sel_material;       // sel == Material のときの質感の id
    std::string sel_preset;         // sel == Preset のときのプリセットの鍵 (preset_key・user_preset_key)
    UserPresets user_presets;       // ユーザーのプリセット (M1-8)
    PreviewShape preview_shape = PreviewShape::Auto;  // 右の設定のプレビューの形
    std::string renaming_material;  // 格子で名前を変えている質感の id (プリセットならプリセットの鍵)
    std::string rename_text;
    // モデルの一覧 (M2-33)
    StoredPresets model_presets{PresetKind::Model, [](std::string_view name) { return model_format_of(name) != ModelFormat::Unknown; }, 2};
    ModelThumbnails model_thumbs;
    std::string sel_model;  // 選んでいるマス (preset.json かモデルのファイルの絶対パス)
    bool materials_focused = false;  // 質感の一覧にキーボードが向いている (Delete・Ctrl+C など)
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
    EnvironmentThumbnails env_thumbs;
    std::vector<std::string> recent_env;
    StoredPresets env_presets{PresetKind::Environment, is_image_file_name, 1};  // 環境マップのプリセット (M2-32)
    int env_grid_frame = -1;  // 環境の格子を最後に出したフレーム (出し直したときにフォルダを読み直す)
    bool recent_env_loaded = false;
    std::vector<ComPtr<ID3D11ShaderResourceView>> texture_used;  // このフレームの画面に出す絵 (画面を描き終わるまで放さない)
    std::uint64_t texture_revision = 0;
    int backdrop_width = 0;  // 視点の背景に描いた環境の画像の横 (px)。描いていなければ 0
    std::wstring texture_errors;  // 視点で最後に知らせた、読めない画像
    int texture_open = -1;  // 設定を開いているスロット (TextureKind。-1 = なし)

    int extra_frames = 2;  // 入力の後に描く回数 (ImGui はホバーなどの反映に 1〜2 フレーム要る)
    bool in_frame = false;  // ImGui のフレームの途中
    bool live_push = false;
    std::vector<std::function<void()>> deferred;  // フレームの外で行う処理
};
Editor g;

// オブジェクトの最新の形 (まだ無ければ null)。描画・枠・当たり判定と、散布で置く面 (M2-50) に使う
std::shared_ptr<const BuiltShape> worker_shape(const Object& o) { return g.worker ? g.worker->shape(o.id) : nullptr; }

//---------------------------------------------------------------------
//	小物
//---------------------------------------------------------------------
std::string u8(const std::wstring& s) { return to_utf8(s); }

void request_frame() {
    g.extra_frames = std::max(g.extra_frames, 2);
    if (g.hwnd) InvalidateRect(g.hwnd, nullptr, FALSE);
}


// フレームを描き終えてから行う (WM_APP_DEFERRED)
void later(std::function<void()> fn) { g.deferred.push_back(std::move(fn)); }


//---------------------------------------------------------------------
//	時間
//---------------------------------------------------------------------
double edit_fps() {
    const double fps = g.has_host_time ? g.host_time.fps : g.scene.settings.fps;
    return fps > 0.0 ? fps : 60.0;
}
// 同じ時間とみなす幅 (半フレーム)
double key_tolerance() { return 0.5 / edit_fps(); }
// フレームの境目に合わせる
double snap_time(double t) { return std::max(std::round(t * edit_fps()) / edit_fps(), 0.0); }

// 本体の「コントロール1〜4」の値 (まだ本体が描いていなければ、シーンの既定値)
std::span<const float> host_controls() {
    if (!g.has_host_time) return {};
    const std::size_t n = std::min(g.scene.controls.size(), kControlCount);
    return std::span<const float>(g.host_time.controls.data(), n);
}

// その瞬間のシーンを作り直す
void refresh_eval() { g.eval = evaluate(g.scene, g.time, host_controls()); }

// メディアオブジェクトが描いた時間を読む (本体のカーソルが動いた・再生中)
void refresh_host_time() {
    ObjectTime t;
    std::uint64_t version = 0;
    if (!g.object || !find_object_time(g.object, t, version)) return;
    if (g.has_host_time && version == g.host_time_version) return;
    g.host_time = t;
    g.host_time_version = version;
    g.has_host_time = true;
    if (!g.scrubbing && !g.seek_pending && !g.playing) g.time = t.scene_time;
    g.view_dirty = true;
}

//---------------------------------------------------------------------
//	本体とのやり取り
//---------------------------------------------------------------------
// 本体の現在のシーンの設定 (新しいシーン用)
Settings host_settings() {
    Settings s;
    if (state().edit && state().edit->get_edit_info) {
        EDIT_INFO info{};
        state().edit->get_edit_info(&info, static_cast<int>(sizeof(info)));
        s = settings_from_edit_info(info);
    }
    return s;
}

// 選択中のオブジェクトを調べ直す
void refresh_focus() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param) return;
    struct Param {
        OBJECT_HANDLE focus = nullptr;
        bool ours = false;
        std::string data;
    } p;
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        q.focus = es->get_focus_object ? es->get_focus_object() : nullptr;
        if (!q.focus || !es->find_effect) return;
        EFFECT_HANDLE effect = es->find_effect(q.focus, kFilterName);
        q.ours = effect != nullptr;
        if (effect && es->get_effect_item_value) {
            if (const char* v = es->get_effect_item_value(effect, kItemSceneData)) q.data = v;
        }
    });
    g.focus = p.focus;
    g.focus_is_ours = p.ours;
    g.focus_data = std::move(p.data);
    if (edit->get_edit_state) g.edit_state = edit->get_edit_state();
}

// このオブジェクトを描き直させる (内部データの版を変える。本体の Undo に 1 つ積まれる)
bool bump_host_revision() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return false;
    struct Param {
        OBJECT_HANDLE object = nullptr;
        bool ok = false;
    } p;
    p.object = g.object;
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_data_value) return;
        InternalData d;
        if (es->get_effect_data_value) es->get_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
        d.version = 1;
        ++d.revision;
        q.ok = es->set_effect_data_value(effect, kItemInternal, &d, static_cast<int>(sizeof(d)));
    });
    return called && p.ok;
}

// 本体が持つフォント (本体のフォントフォルダの分を含む) を、裏のスレッドで使えるように覚える
void remember_scene_fonts() {
    EDIT_HANDLE* edit = state().edit;
    if (!g.glyphs || !edit || !edit->call_read_section_param) return;
    std::vector<std::string> wanted;
    if (g.has_look && !g.look.text.font.empty() && !g.glyphs->knows_font(g.look.text.font)) {
        wanted.push_back(g.look.text.font);
    }
    // 制御文字 <s…,フォント> のフォントも
    if (g.has_look) {
        for (const text3d::RichStyle& st : text3d::parse_control_tags(utf8_to_utf32(g.look.text.string)).styles) {
            if (!st.font.empty() && !g.glyphs->knows_font(st.font) &&
                std::find(wanted.begin(), wanted.end(), st.font) == wanted.end()) {
                wanted.push_back(st.font);
            }
        }
    }
    if (wanted.empty()) return;
    struct Param {
        std::vector<std::string>* names;
        DWriteGlyphFactory* glyphs;
    } p{&wanted, g.glyphs.get()};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (!es->get_font) return;
        for (const std::string& n : *q.names) {
            const std::wstring w = from_utf8(n);
            q.glyphs->remember_font(n, es->get_font(w.c_str()));
        }
    });
}

//---------------------------------------------------------------------
//	シーンを開く・保存する・確定する
//---------------------------------------------------------------------
// 表示用の名前を作り直させる (確定・開く・元に戻す・やり直す。名前・値の数が変わるのはこのときだけ)
void invalidate_labels() {
    g.label_cache.clear();
    g.targets_cache.clear();
    g.targets_cached = false;
}

void close_document() {
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.has_doc = false;
    g.loaded_data.clear();
    g.scene = Scene{};
    g.committed = Scene{};
    g.committed_host.reset();
    g.pending_items.clear();
    g.pending_items_reset = false;
    g.text_before_reset.clear();
    g.raw_texts.clear();
    g.history.clear();
    g.has_host_time = false;
    g.host_time_version = 0;
    g.time = 0.0;
    g.playing = false;
    g.key_target.clear();
    g.key_index = -1;
    g.item_editing = -1;
    g.item_pending = -1;
    g.items = TextItemValues{};
    g.path_open = false;
    g.sel_material.clear();
    g.sel_preset.clear();
    g.renaming_material.clear();
    g.view_dirty = true;
}

void select_first() {
    const bool text = find_object(g.scene, kTextObjectId) != nullptr;
    g.sel = text ? Selection::Text : Selection::None;
    g.sel_id.clear();
    g.picked.clear();
    if (text) g.picked.push_back(kTextObjectId);
}

void read_text_tracks();
bool same_vec3(Vec3 a, Vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

HostState host_state_now();

// ダイアログの文字を読み直す。変わっていれば描き直す
void refresh_look() {
    if (g.item_editing >= 0) return;  // エディタで項目を変えている間は、変えた値の見た目のまま
    TextLook look;
    TextItemValues items;
    std::uint64_t version = 0;
    if (!g.object || !find_text_look(g.object, look, version, &items)) {
        if (g.has_look) {
            g.has_look = false;
            g.request_shapes = true;
            g.view_dirty = true;
        }
        return;
    }
    if (g.has_look && version == g.look_version) return;
    g.look = std::move(look);
    g.items = std::move(items);
    g.look_version = version;
    g.has_look = true;
    // 本体が描き直した値 (エディタで書いた値か、ダイアログで変えた値) を次の操作の「前」にする
    if (!g.gizmo_dragging) g.committed_host = host_state_now();
    read_text_tracks();
    remember_scene_fonts();
    g.request_shapes = true;
    g.view_dirty = true;
}

// 本体のカメラ制御と連携している (本体が最後に描いたとき、本体のカメラで描いた)
bool host_camera_linked() { return g.has_host_time && g.host_time.host_camera.valid; }

// 「本体のカメラで見る」がオンで、視点を本体のカメラに固定している
bool showing_host_camera() { return g.view_host_camera && host_camera_linked(); }

// 視点を描画カメラで見ている (本体のカメラで見ているときも。本体のカメラは描画カメラを置き換えるため)。
// 本体のカメラ制御と連携している間は、エディットカメラでは見られない (12/22 ゆむさん)。連携が切れたら前の選択に戻る
bool viewing_render_camera() { return g.view_render || host_camera_linked(); }

// 視点で見るカメラ (ワールドの値)。scene: 描くなら g.shown、編集なら g.eval。
// 描画カメラで見ていてカメラが 1 台も無ければ、本体と同じ正面 1000 の既定のカメラ
Camera view_cam_in(const Scene& scene) {
    if (!viewing_render_camera()) return g.edit_cam;
    return active_camera(scene).value_or(Camera{});
}

// ダイアログの文字アニメ・自動のシャインを、エディタの時間に合わせ直した見た目。
// 本体が知らせた見た目は本体のカーソルの時間で進み具合が決まっているので、エディタ内の再生では
// エディタの時間 → オブジェクトの時間に直して決め直す (時間の指定が直接指定なら直せないのでそのまま)
TextLook look_at_editor_time() {
    TextLook look = g.look;
    if (!g.has_host_time) return look;
    const ObjectTime& h = g.host_time;
    if (!(h.object_total > 0.0)) return look;  // 古い知らせ (長さなし)
    const std::optional<double> ot =
        object_time_for_scene_time(h.mode, g.time, h.offset, h.speed, g.scene.settings.duration, h.object_time);
    if (!ot) return look;
    resolve_text_anim(look, *ot, h.object_total);
    resolve_shine_time(look, *ot);
    return look;
}

// 描くシーン: シーン (文字以外) + ダイアログの文字。まだ本体が描いていなければ文字なし
void update_shown() {
    const Scene at = evaluate(g.scene, g.time, host_controls());
    if (g.has_look) {
        g.shown = compose_text_scene(at, look_at_editor_time());
        apply_text_animators(g.scene, g.time, g.shown);  // エディタの文字アニメはエディタの時間で動く
        // ピボットを変えたがダイアログの位置はまだ前のピボットのまま: 見た目の場所を保つ位置で描く
        for (Object& o : g.shown.objects) {
            if (o.id != kTextObjectId || same_vec3(o.transform.pivot, g.text_pivot_host)) continue;
            const Vec3 pivot = o.transform.pivot;
            o.transform.pivot = g.text_pivot_host;
            move_pivot_keep_place(o.transform, pivot);
        }
    } else {
        g.shown = at;
        // ダイアログの文字がまだ届いていない: その項目 (中身なし) だけ外す。エディタで足した文字は描く
        std::erase_if(g.shown.objects, [](const Object& o) { return o.id == kTextObjectId; });
    }
    if (showing_host_camera()) {
        // 本体が最後に描いたときのカメラで見る (本体のカーソルの時間のカメラ。描画カメラを置き換える)
        Camera c = active_camera(g.shown).value_or(Camera{});
        apply_linked_camera(g.host_time.host_camera, c);
        override_active_camera(g.shown, c);
    }
}

// このオブジェクトを本体のカメラ制御の対象にする (3D配置)・対象から外す (本体のカメラで 2 回写されないように)。本体の Undo に積まれる
void set_camera_target(bool on) {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        bool on;
        bool ok = false;
    } p{g.object, on};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (!es->set_object_flag) return;
        const bool same = es->get_object_flag && es->get_object_flag(q.object, OBJECT_FLAG_TYPE::ENABLE_CAMERA) == q.on;
        if (!same) es->set_object_flag(q.object, OBJECT_FLAG_TYPE::ENABLE_CAMERA, q.on);
        q.ok = true;
    });
    if (!called || !p.ok) g.status = L"カメラ制御の対象を変えられません (再生・出力中?)";
}

// ダイアログの文字の項目 index (text_item_infos の番号) に、エディタで変えた値を書く
// (本体の Undo に 1 つ積まれ、オブジェクトが描き直される)。書けなければ本体の値へ戻す
struct ItemWrite {
    int written = 0;
    int moving = 0;       // トラックバーに移動が付いていて書かなかった
    int unsupported = 0;  // 書き方が分からない
    int failed = 0;
    std::wstring first_bad;  // 書けなかった項目の名前 (知らせる用)
};

// es の中で、ダイアログの文字の項目 (text_item_infos の番号) に今の値 (g.items) を書く
ItemWrite write_items_in(EDIT_SECTION* es, EFFECT_HANDLE effect, const std::vector<std::size_t>& indices) {
    ItemWrite r;
    const std::vector<TextItemInfo>& infos = text_item_infos();
    for (const std::size_t i : indices) {
        if (i >= infos.size() || i >= g.items.values.size()) continue;
        const LPCWSTR name = infos[i].name;
        const auto bad = [&](int& counter) {
            ++counter;
            if (r.first_bad.empty()) r.first_bad = name;
        };
        if (!effect || !es->set_effect_item_value) {
            bad(r.failed);
            continue;
        }
        TRACK_INFO info{};
        if (infos[i].kind == ItemKind::Track && es->get_effect_track_info &&
            es->get_effect_track_info(effect, name, &info, static_cast<int>(sizeof(info))) && info.mode) {
            bad(r.moving);
            continue;
        }
        const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, name) : nullptr;
        if (infos[i].kind == ItemKind::Text) {
            if (current && g.text_before_reset.find(L'\n') != std::wstring::npos) {
                g.raw_texts[g.text_before_reset] = current;
            }
            g.text_before_reset.clear();
        }
        std::string v = text_item_value_text(i, g.items.values[i], current);
        if (v.empty() && infos[i].kind == ItemKind::Text) {
            if (const auto raw = g.raw_texts.find(g.items.values[i].str); raw != g.raw_texts.end()) v = raw->second;
        }
        if (v.empty()) {
            bad(r.unsupported);
        } else if (es->set_effect_item_value(effect, name, v.c_str())) {
            ++r.written;
        } else {
            bad(r.failed);
        }
    }
    return r;
}

// 書けなかった項目があれば知らせ、本体が最後に描いた値へ戻す
void report_item_write(const ItemWrite& r) {
    if (r.unsupported > 0) {
        g.status = L"この値はダイアログで変えてください: " + r.first_bad;
    } else if (r.moving > 0) {
        g.status = L"トラックバーに移動が付いている値は、ダイアログで変えてください: " + r.first_bad;
    } else if (r.failed > 0) {
        g.status = L"本体のダイアログを書き換えられません (再生・出力中?): " + r.first_bad;
    } else {
        return;
    }
    g.look_version = 0;
    refresh_look();
}

//---------------------------------------------------------------------
//	ダイアログの文字の配置 (位置・回転・拡大率) をエディタから書き戻す
//---------------------------------------------------------------------
constexpr unsigned kPlacePosition = 0x07u, kPlaceRotation = 0x38u, kPlaceScale = 0x40u;
constexpr double kPlaceMin[7] = {-100000.0, -100000.0, -100000.0, -3600.0, -3600.0, -3600.0, 0.0};
constexpr double kPlaceMax[7] = {100000.0, 100000.0, 100000.0, 3600.0, 3600.0, 3600.0, 10000.0};

// シーンの _text のピボット (無ければ 0)
Vec3 text_slot_pivot(const Scene& s) {
    const Object* o = find_object(s, kTextObjectId);
    return o ? o->transform.pivot : Vec3{0.0f, 0.0f, 0.0f};
}

// 配置の項目 i (kTextPlaceItems の並び) に書く値
double place_value(const Transform& t, int i) {
    switch (i) {
        case 0: return t.position.x;
        case 1: return t.position.y;
        case 2: return t.position.z;
        case 3: return t.rotation.x;
        case 4: return t.rotation.y;
        case 5: return t.rotation.z;
        default: return static_cast<double>(t.scale.x) * 100.0;
    }
}

// 今の値 (エイリアスの書き方) と同じ小数の桁数で書く
std::string place_text(const char* current, double v) {
    int decimals = 2;
    if (current) {
        const char* dot = std::strchr(current, '.');
        decimals = dot ? static_cast<int>(std::strlen(dot + 1)) : 0;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.*f", std::clamp(decimals, 0, 4), v);
    return buf;
}

struct PlaceWrite {
    int written = 0;
    int moving = 0;  // トラックバーに移動が付いていて書かなかった
    int failed = 0;
};
// es の中で、ダイアログの文字の配置の mask の項目を書く。トラックバーに移動が付いている項目は書かない
PlaceWrite write_place_items(EDIT_SECTION* es, EFFECT_HANDLE effect, unsigned mask, const Transform& t) {
    PlaceWrite r;
    if (!effect || !es->set_effect_item_value) {
        r.failed = 1;
        return r;
    }
    for (int i = 0; i < 7; ++i) {
        if (!(mask & (1u << i))) continue;
        const wchar_t* item = kTextPlaceItems[i];
        TRACK_INFO info{};
        if (es->get_effect_track_info && es->get_effect_track_info(effect, item, &info, static_cast<int>(sizeof(info))) &&
            info.mode) {
            ++r.moving;
            continue;
        }
        const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, item) : nullptr;
        if (current && std::strchr(current, ',')) {  // 移動ありの書き方 (念のため)
            ++r.moving;
            continue;
        }
        const std::string v = place_text(current, std::clamp(place_value(t, i), kPlaceMin[i], kPlaceMax[i]));
        if (es->set_effect_item_value(effect, item, v.c_str())) {
            ++r.written;
        } else {
            ++r.failed;
        }
    }
    return r;
}

void report_place_write(const PlaceWrite& r) {
    if (r.moving > 0) {
        g.status = L"文字の配置のトラックバーに移動が付いている値は、ダイアログで変えてください";
    } else if (r.failed > 0) {
        g.status = L"本体のダイアログの文字の配置を書き換えられません (再生・出力中?)";
    }
}

// ダイアログの文字の配置のどの項目にトラックバーの移動が付いているか読む
void read_text_tracks() {
    g.text_moving = 0;
    g.item_moving.assign(text_item_infos().size(), 0);
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        unsigned moving = 0;
        std::vector<char> items;
    } p{g.object, 0u, std::vector<char>(text_item_infos().size(), 0)};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->get_effect_track_info) return;
        for (int i = 0; i < 7; ++i) {
            TRACK_INFO info{};
            if (es->get_effect_track_info(effect, kTextPlaceItems[i], &info, static_cast<int>(sizeof(info))) && info.mode) {
                q.moving |= 1u << i;
            }
        }
        // エディタで見せる項目 (文字アニメ以外のトラックバー)
        const std::vector<TextItemInfo>& infos = text_item_infos();
        for (std::size_t i = 0; i < infos.size(); ++i) {
            if (infos[i].kind != ItemKind::Track || infos[i].anim) continue;
            TRACK_INFO info{};
            if (es->get_effect_track_info(effect, infos[i].name, &info, static_cast<int>(sizeof(info))) && info.mode) {
                q.items[i] = 1;
            }
        }
    });
    g.text_moving = p.moving;
    g.item_moving = std::move(p.items);
}

// シーンデータは変えずに、ダイアログの文字の配置 (mask) と項目 (items) を書く
// (本体の Undo に 1 つ積まれ、オブジェクトが描き直される)
void write_text_state(unsigned mask, Transform t, const std::vector<std::size_t>& items) {
    EDIT_HANDLE* edit = state().edit;
    PlaceWrite r;
    ItemWrite ir;
    r.failed = mask != 0 ? 1 : 0;
    ir.failed = items.empty() ? 0 : 1;
    if (edit && edit->call_edit_section_param && g.object) {
        struct Param {
            OBJECT_HANDLE object;
            unsigned mask;
            const Transform* t;
            const std::vector<std::size_t>* items;
            PlaceWrite r;
            ItemWrite ir;
        } p{g.object, mask, &t, &items, {}, {}};
        if (edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
                auto& q = *static_cast<Param*>(param);
                EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
                if (q.mask != 0) q.r = write_place_items(es, effect, q.mask, *q.t);
                if (!q.items->empty()) q.ir = write_items_in(es, effect, *q.items);
            })) {
            r = p.r;
            ir = p.ir;
        } else if (ir.failed > 0) {
            ir.first_bad = L"(呼び出し)";
        }
    }
    if (r.moving > 0 || r.failed > 0) {
        report_place_write(r);
        g.look_version = 0;  // 本体が最後に描いた値へ戻す
        refresh_look();
    } else {
        g.status.clear();
    }
    report_item_write(ir);
}

//---------------------------------------------------------------------
//	ダイアログの文字の項目を出す・隠す (見えないチェック「3Dテキスト」)
//---------------------------------------------------------------------
bool item_is_on(const char* v) { return v && std::atoi(v) != 0; }

// es の中で、チェックが違っていれば書く
void write_text_enabled(EDIT_SECTION* es, EFFECT_HANDLE effect, bool on) {
    if (!effect || !es->set_effect_item_value) return;
    const char* current = es->get_effect_item_value ? es->get_effect_item_value(effect, kItemTextEnabled) : nullptr;
    if (current && item_is_on(current) == on) return;
    if (!es->set_effect_item_value(effect, kItemTextEnabled, on ? "1" : "0")) {
        log_warn(L"[scene3d] ダイアログの「3Dテキスト」を書き換えられません");
    }
}

// 開いたシーンに合わせる (古いプロジェクトはチェックが無くオフなので、開いたときに 1 回だけ書く。本体の Undo に積まれる)
void sync_text_enabled() {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_read_section_param || !edit->call_edit_section_param || !g.object) return;
    struct Param {
        OBJECT_HANDLE object;
        bool on;
        bool differs = false;
    } p{g.object, find_object(g.scene, kTextObjectId) != nullptr};
    edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->get_effect_item_value) return;
        q.differs = item_is_on(es->get_effect_item_value(effect, kItemTextEnabled)) != q.on;
    });
    if (!p.differs) return;
    edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        write_text_enabled(es, es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr, q.on);
    });
}

// 「シーンデータ」の中身 → 編集中のシーン
Scene scene_of_data(const std::string& data) {
    std::string error;
    Scene s = scene_from_item_data(data.c_str(), host_settings(), error);
    if (!error.empty()) {
        g.status = L"シーンデータを読めません (既定のシーンにしました): " + from_utf8(error);
        log_warn(L"[scene3d] " + g.status);
    }
    return s;
}

// エディットカメラを描画カメラの場所・向き・画角にする (被写界深度は使わない。名前・id は持たない)
void reset_edit_camera() {
    const Scene at = evaluate(g.scene, g.time, host_controls());
    Camera c = active_camera(at).value_or(Camera{});
    c.id.clear();
    c.name.clear();
    c.dof = false;
    g.edit_cam = c;
    g.view_dirty = true;
}

// オブジェクトのシーンを開く (data = そのオブジェクトの「シーンデータ」)
void open_document(OBJECT_HANDLE object, const std::string& data) {
    invalidate_labels();
    if (g.has_doc && g.object == object) {
        if (data == g.loaded_data) return;
        // 本体の Undo などで外から変わった: 読み直す (エディタの履歴は残す)
        g.scene = scene_of_data(data);
        g.committed = g.scene;
        g.committed_host = host_state_now();
        g.loaded_data = data;
        g.text_pivot_host = text_slot_pivot(g.scene);  // 本体の Undo ではダイアログの位置も一緒に戻る
        g.request_shapes = true;
        g.view_dirty = true;
        return;
    }
    close_document();
    g.status.clear();
    g.has_doc = true;
    g.object = object;
    g.scene = scene_of_data(data);
    g.committed = g.scene;
    g.loaded_data = data;
    g.text_pivot_host = text_slot_pivot(g.scene);
    reset_edit_camera();
    g.view_render = active_camera_object(g.scene) != nullptr;  // カメラが 1 台も無ければ、動かせるエディットカメラから
    sync_text_enabled();
    select_first();
    g.has_look = false;
    refresh_look();
    refresh_host_time();
    g.request_shapes = true;
    g.view_dirty = true;
}

// 「シーンデータ」を書き換える (本体の Undo に積まれ、オブジェクトが描き直される)
// place_mask が 0 でなければ、同じ操作でダイアログの文字の配置も書く (本体の Undo 1 回で両方戻るように)
// items が空でなければ、同じ操作でダイアログの文字の項目 (エディタで変えた値・元に戻した値) も書く
bool write_scene_data(const std::string& data, bool text_enabled, unsigned place_mask = 0,
                      const Transform* place = nullptr, PlaceWrite* place_result = nullptr,
                      const std::vector<std::size_t>* items = nullptr, ItemWrite* item_result = nullptr) {
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param || !g.object) return false;
    struct Param {
        OBJECT_HANDLE object;
        const std::string* data;
        unsigned place_mask;
        const Transform* place;
        PlaceWrite place_result;
        bool text_enabled;
        const std::vector<std::size_t>* items;
        ItemWrite item_result;
        bool ok = false;
        bool same = true;
    } p{g.object, &data, place ? place_mask : 0u, place, {}, text_enabled, items, {}};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
        if (!effect || !es->set_effect_item_value) return;
        q.ok = es->set_effect_item_value(effect, kItemSceneData, q.data->c_str());
        if (q.ok && q.place_mask != 0) q.place_result = write_place_items(es, effect, q.place_mask, *q.place);
        if (q.ok && q.items && !q.items->empty()) q.item_result = write_items_in(es, effect, *q.items);
        // 3Dテキストを追加・削除した: ダイアログの文字の項目を出す・隠す (同じ操作で。本体の Undo 1 回で両方戻る)
        if (q.ok) write_text_enabled(es, effect, q.text_enabled);
        // 書いた値がそのまま読み戻せるか (文字列の項目の長さや文字の制限が分からないため確かめる)
        if (q.ok && es->get_effect_item_value) {
            const char* back = es->get_effect_item_value(effect, kItemSceneData);
            q.same = back && *q.data == back;
        }
    });
    if (called && p.ok && !p.same) {
        log_warn(L"[scene3d] シーンデータが書いたとおりに保存されていません (長さ " + std::to_wstring(data.size()) +
                 L" バイト)。この表示が出たら教えてください");
    }
    if (place_result) *place_result = p.place_result;
    if (item_result) *item_result = p.item_result;
    return called && p.ok;
}

// 本体へ今の中身を渡す (live: ドラッグ中の途中経過。「シーンデータ」は書き換えない)
void push_to_host(bool live) {
    if (!g.object) return;
    if (live) {
        SceneStore::instance().publish(g.object, std::make_shared<const Scene>(g.scene));
        bump_host_revision();
        return;
    }
    const std::string data = write_scene_compact(g.scene);
    const bool unchanged = data == g.loaded_data;
    // ギズモ・整列でダイアログの文字も動かした: 同じ操作でダイアログの文字の配置も書く (本体の Undo 1 回で戻るように)
    const unsigned extra = g.has_look ? g.pending_place : 0u;
    g.pending_place = 0;
    // エディタで変えた・元に戻したダイアログの文字の項目も、同じ操作で書く
    std::vector<std::size_t> items;
    if (g.has_look || g.pending_items_reset) items.swap(g.pending_items);
    g.pending_items.clear();
    g.pending_items_reset = false;
    std::sort(items.begin(), items.end());
    items.erase(std::unique(items.begin(), items.end()), items.end());
    ItemWrite item_result;
    const bool had_live = SceneStore::instance().get(g.object).scene != nullptr;
    // ダイアログの文字のピボットが変わった: 見た目の場所を保つよう、ダイアログの位置も同じ操作で書く
    const Vec3 pivot = text_slot_pivot(g.scene);
    const bool pivot_moved = !unchanged && g.has_look && find_object(g.scene, kTextObjectId) &&
                             !same_vec3(pivot, g.text_pivot_host);
    Transform place = g.look.transform;
    if (pivot_moved) {
        place.pivot = g.text_pivot_host;
        move_pivot_keep_place(place, pivot);
    }
    PlaceWrite place_result;
    const unsigned place_mask = (pivot_moved ? kPlacePosition : 0u) | extra;
    const bool written =
        unchanged || write_scene_data(data, find_object(g.scene, kTextObjectId) != nullptr, place_mask, &place,
                                      &place_result, &items, &item_result);
    if (written) {
        g.loaded_data = data;
        SceneStore::instance().release(g.object);
        // 値は同じだがドラッグ中に途中のシーンを送っていた: 本体を項目の中身に戻して描き直させる
        if (unchanged && had_live) bump_host_revision();
        g.status.clear();
        // シーンデータは同じ: 文字の配置・項目だけ書く
        if (unchanged && (extra != 0 || !items.empty())) write_text_state(extra, place, items);
        if (!unchanged && !items.empty()) report_item_write(item_result);
        if (!unchanged) {
            // 書けた位置は、本体が描き直すまでの間もエディタで使う (書けなければ文字の見た目が動く)
            if (pivot_moved && place_result.written == 3) g.look.transform.position = place.position;
            if (place_mask != 0) report_place_write(place_result);
            if (extra != 0 && (place_result.moving > 0 || place_result.failed > 0)) {
                g.look_version = 0;  // 書けなかった文字の配置は、本体が最後に描いた値へ戻す
                refresh_look();
            }
            g.text_pivot_host = pivot;
            g.view_dirty = true;
        }
    } else {
        if (extra != 0 || !items.empty()) {
            g.look_version = 0;
            refresh_look();
        }
        g.status = g.edit_state == EDIT_HANDLE::EDIT_STATE_EDIT
                       ? L"本体へ反映できませんでした (オブジェクトが消えた?)"
                       : L"再生・出力中は本体へ反映できません (止めると反映します)";
    }
}

// 元に戻す・やり直すでダイアログの文字の親が変わった (グループ化・解除・親を変えたのを戻した): ダイアログの
// 「文字の配置」はエディタの履歴に入っていないので、見た目の場所を保つ値 (= 操作の前の値) を同じ操作で書く
void keep_text_place(const Scene& before) {
    const Object* a = find_object(before, kTextObjectId);
    const Object* b = find_object(g.scene, kTextObjectId);
    if (!a || !b || a->parent == b->parent || !g.has_look) return;
    if (!same_vec3(a->transform.pivot, g.text_pivot_host) || !same_vec3(b->transform.pivot, g.text_pivot_host)) return;
    Scene from = evaluate(before, g.time, host_controls());
    Scene to = evaluate(g.scene, g.time, host_controls());
    for (Scene* sc : {&from, &to}) {
        for (Object& o : sc->objects) {
            if (o.id != kTextObjectId) continue;
            o.transform.position = g.look.transform.position;
            o.transform.rotation = g.look.transform.rotation;
            o.transform.scale = g.look.transform.scale;
        }
    }
    const std::optional<Transform> t = transform_keeping_world(from, to, kTextObjectId);
    if (!t) return;
    Transform& look = g.look.transform;
    const float sc = (t->scale.x + t->scale.y + t->scale.z) / 3.0f;  // ダイアログの拡大率は 1 つ
    unsigned mask = 0;
    if (!same_vec3(t->position, look.position)) mask |= kPlacePosition;
    if (!same_vec3(t->rotation, look.rotation)) mask |= kPlaceRotation;
    if (sc != look.scale.x) mask |= kPlaceScale;
    look.position = t->position;
    look.rotation = t->rotation;
    look.scale = {sc, sc, sc};
    g.pending_place |= mask;
}

// ダイアログの配置の項目 (kTextPlaceItems) の番号。配置の項目でなければ -1
int place_slot(std::size_t index) {
    static std::vector<int> slots;
    const std::vector<TextItemInfo>& infos = text_item_infos();
    if (slots.size() != infos.size()) {
        slots.assign(infos.size(), -1);
        for (std::size_t i = 0; i < infos.size(); ++i) {
            for (int k = 0; k < 7; ++k) {
                if (infos[i].name && std::wcscmp(infos[i].name, kTextPlaceItems[k]) == 0) slots[i] = k;
            }
        }
    }
    return index < slots.size() ? slots[index] : -1;
}

// 今のダイアログの文字の項目の値 (元に戻すの履歴に一緒に覚える)。配置はギズモで動かした値 (g.look) にする。
// 本体がまだ描いていなければ空
HostState host_state_now() {
    if (!g.has_look || g.items.values.size() != text_item_infos().size()) return {};
    TextItemValues v = g.items;
    for (std::size_t i = 0; i < v.values.size(); ++i) {
        const int k = place_slot(i);
        if (k >= 0) v.values[i].num = place_value(g.look.transform, k);
    }
    return v;
}

// 操作 1 つ分のダイアログの文字の項目 (前と後)。元に戻すとき、この操作で変わった項目だけを戻す
// (ダイアログで直接変えたほかの項目は戻さない)
struct ItemsStep {
    TextItemValues before, after;
};

// 1 つの操作を確定する: 元に戻すの履歴に積み、保存し、本体に描き直させる。
// ダイアログの文字の項目 (エディタで変えた値・ギズモ・整列・親子で動かした配置) も一緒に覚える (エディタの元に戻すで戻るように)
void commit() {
    if (!g.has_doc) return;
    invalidate_labels();
    HostState after = host_state_now();
    HostState step;
    const auto* b = std::any_cast<TextItemValues>(&g.committed_host);
    const auto* a = std::any_cast<TextItemValues>(&after);
    if (b && a && b->values.size() == a->values.size() && !(b->values == a->values)) step = ItemsStep{*b, *a};
    g.history.commit(g.committed, std::move(step));
    g.committed = g.scene;
    g.committed_host = std::move(after);
    remember_scene_fonts();
    push_to_host(false);
}

void apply_items_local();

// エディタで変えられる項目 (文字アニメ・見えない項目・色のリストは除く)。元に戻すで書くのはこれだけ
bool undoable_item(std::size_t i) {
    const TextItemInfo& in = text_item_infos()[i];
    if (in.anim || !in.name || std::wcscmp(in.name, kItemTextEnabled) == 0) return false;
    switch (in.kind) {
        case ItemKind::Track:
        case ItemKind::Check:
        case ItemKind::Select:
        case ItemKind::Color:
        case ItemKind::Font:
        case ItemKind::Text: return true;
        default: return false;
    }
}

// 元に戻す・やり直すで、その操作で変わったダイアログの文字の項目を戻した先の値にし、シーンデータと同じ操作で書く。
// 操作に項目の値が無い (本体がまだ描いていなかった・項目を変えていない) なら false
bool restore_host_state(const HostState& op, bool undo_step) {
    const ItemsStep* st = std::any_cast<ItemsStep>(&op);
    if (!st || !g.has_look) return false;  // 3Dテキストが無くても戻す (追加で初めの値にした項目。隠れているだけ)
    const TextItemValues& to = undo_step ? st->before : st->after;
    const TextItemValues& from = undo_step ? st->after : st->before;
    const HostState now_state = host_state_now();
    const TextItemValues* now = std::any_cast<TextItemValues>(&now_state);
    if (!now || to.values.size() != now->values.size() || from.values.size() != now->values.size()) return false;
    TextItemValues next = *now;
    unsigned mask = 0;
    for (std::size_t i = 0; i < to.values.size(); ++i) {
        if (to.values[i] == from.values[i] || to.values[i] == now->values[i] || !undoable_item(i)) continue;
        next.values[i] = to.values[i];
        const int k = place_slot(i);
        if (k >= 0) {
            mask |= 1u << k;  // 配置はギズモと同じ書き方 (トラックバーの移動・ピボットを見る)
        } else {
            g.pending_items.push_back(i);
        }
    }
    if (mask == 0 && g.pending_items.empty()) return true;
    g.items = std::move(next);
    apply_items_local();     // 見た目 (配置も) を戻した値で作り直す
    remember_scene_fonts();  // フォントを戻したときのため (形を作る裏のスレッドで使えるように)
    g.pending_place |= mask;
    return true;
}

// 元に戻す・やり直す (undo_step: true = 元に戻す)
void step_history(bool undo_step) {
    if (!g.has_doc) return;
    const Scene before = g.scene;
    HostState op;
    if (!(undo_step ? g.history.undo(g.scene, &op) : g.history.redo(g.scene, &op))) return;
    // その操作で変わったダイアログの項目を戻す。覚えていない (本体がまだ描いていなかった) 操作で 3Dテキストの親が
    // 変わったなら、見た目の場所を保つ値に
    if (!restore_host_state(op, undo_step)) keep_text_place(before);
    invalidate_labels();
    g.committed = g.scene;
    g.committed_host = host_state_now();
    g.request_shapes = true;
    g.view_dirty = true;
    push_to_host(false);
}

void undo() { step_history(true); }
void redo() { step_history(false); }

// 選択中のオブジェクトが変わった・「エディタで開く」が押された・本体で何か変わった: そのシーンを開く
void follow_focus(bool forced, OBJECT_HANDLE forced_object) {
    refresh_focus();
    if (forced && forced_object && forced_object != g.focus) {
        // ボタンから: 選択がまだ移っていなくても、押されたオブジェクトを開く
        g.focus = forced_object;
        g.focus_is_ours = true;
        g.focus_data.clear();
        EDIT_HANDLE* edit = state().edit;
        if (edit && edit->call_read_section_param) {
            struct Param {
                OBJECT_HANDLE object;
                std::string data;
            } p{forced_object, {}};
            edit->call_read_section_param(&p, [](void* param, EDIT_SECTION* es) {
                auto& q = *static_cast<Param*>(param);
                EFFECT_HANDLE effect = es->find_effect ? es->find_effect(q.object, kFilterName) : nullptr;
                if (effect && es->get_effect_item_value) {
                    if (const char* v = es->get_effect_item_value(effect, kItemSceneData)) q.data = v;
                }
            });
            g.focus_data = std::move(p.data);
        }
    }
    if (g.focus && g.focus_is_ours) {
        open_document(g.focus, g.focus_data);
    }
    request_frame();
}

//---------------------------------------------------------------------
//	D3D11 と ImGui の用意
//---------------------------------------------------------------------
bool ensure_device() {
    if (g.swap_chain) return true;
    if (!g.device_error.empty()) return false;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &g.device, nullptr,
                                   &g.context);
    if (FAILED(hr)) {
        // GPU が無い PC 向けに WARP (CPU) で作る
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &g.device, nullptr,
                               &g.context);
    }
    if (FAILED(hr)) {
        g.device_error = format(L"D3D11CreateDevice 失敗 hr=0x%08lX", static_cast<unsigned long>(hr));
        log_warn(L"[scene3d] " + g.device_error);
        return false;
    }
    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    hr = g.device.As(&dxgi_device);
    if (SUCCEEDED(hr)) hr = dxgi_device->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (SUCCEEDED(hr)) hr = factory->CreateSwapChainForHwnd(g.device.Get(), g.hwnd, &desc, nullptr, nullptr, &g.swap_chain);
    if (FAILED(hr)) {
        g.device_error = format(L"スワップチェーン作成 失敗 hr=0x%08lX", static_cast<unsigned long>(hr));
        log_warn(L"[scene3d] " + g.device_error);
        g.device.Reset();
        g.context.Reset();
        return false;
    }
    return true;
}

bool ensure_imgui() {
    if (g.imgui_ready) return true;
    if (!ensure_device()) return false;
    try {
        text3d::win::warm_up_style_shaders();  // 質感のシェーダーの種類を選んだときに待たないように、裏で作っておく
        text3d::win::warm_up_crystal_shaders();
        text3d::win::warm_up_reflection_shaders();
        text3d::win::warm_up_fog_shaders();
        text3d::win::warm_up_volume_shaders();
        text3d::win::warm_up_motes_shaders();
    } catch (...) {
        // スレッドを作れなければ使うときに作る
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;  // 画面の配置は保存しない
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ui::apply_style(ImGui_ImplWin32_GetDpiScaleForHwnd(g.hwnd));  // 色・余白・角の丸み (ui_theme.hpp)
    ui::load_fonts();
    ImGui_ImplWin32_Init(g.hwnd);
    ImGui_ImplDX11_Init(g.device.Get(), g.context.Get());
    // 視点のグリッドを物で隠す (12/22)。作れなければ今まで通り線を重ねるだけ
    view_grid_gpu::init(g.device.Get(), [] { return g.renderer.depth_view(); });
    g.imgui_ready = true;
    return true;
}

void ensure_back_buffer() {
    RECT rc{};
    GetClientRect(g.hwnd, &rc);
    const UINT w = static_cast<UINT>(std::max<LONG>(rc.right - rc.left, 1));
    const UINT h = static_cast<UINT>(std::max<LONG>(rc.bottom - rc.top, 1));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    g.swap_chain->GetDesc1(&desc);
    if (g.back_rtv && desc.Width == w && desc.Height == h) return;
    g.back_rtv.Reset();
    if (desc.Width != w || desc.Height != h) g.swap_chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    ComPtr<ID3D11Texture2D> back;
    if (SUCCEEDED(g.swap_chain->GetBuffer(0, IID_PPV_ARGS(&back)))) {
        g.device->CreateRenderTargetView(back.Get(), nullptr, &g.back_rtv);
    }
}

bool ensure_view_texture(int w, int h) {
    w = std::clamp(w, 1, kMaxViewportSize);
    h = std::clamp(h, 1, kMaxViewportSize);
    if (g.view_tex && g.view_w == w && g.view_h == h) return true;
    g.view_tex.Reset();
    g.view_srv.Reset();
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(w);
    td.Height = static_cast<UINT>(h);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(g.device->CreateTexture2D(&td, nullptr, &g.view_tex))) return false;
    if (FAILED(g.device->CreateShaderResourceView(g.view_tex.Get(), nullptr, &g.view_srv))) {
        g.view_tex.Reset();
        return false;
    }
    if (!g.view_blend) {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA,
                              D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        g.device->CreateBlendState(&bd, &g.view_blend);
    }
    g.view_w = w;
    g.view_h = h;
    g.view_dirty = true;
    return true;
}

// moving: 値・視点・時間を動かしている途中か、再生中
void render_view(bool moving) {
    if (!g.view_tex || !g.has_doc || (!g.view_dirty && (moving || !g.view_light))) return;
    g.view_dirty = false;
    const auto t0 = std::chrono::steady_clock::now();
    SceneRenderInput in;
    in.scene = &g.shown;
    in.owner = &g;
    in.quality = g.shown.render.preview;
    in.quality.ssaa = 1;  // エディタは表示の大きさで描くので、高品質の縮小はしない
    in.quality.ray_passes = 0;  // レイトレーシングは出力だけ (M2-34)
    // 何十回も描く被写界深度の「高品質」は、止まってから描く。動かしている間は「標準」
    g.view_light = moving && in.quality.dof == DofQuality::High;
    if (g.view_light) in.quality.dof = DofQuality::Standard;
    in.moving = moving;
    in.wait_shaders = false;
    const Camera view = view_cam_in(g.shown);
    in.camera = &view;
    in.uv_checker = g.uv_checker;
    in.guard = text3d::win::StateGuard::Manual;  // 自前のデバイスなので軽い方で
    in.shape_of = worker_shape;
    SceneRenderReport report;
    if (!g.renderer.render(g.view_tex.Get(), in, report)) {
        g.status = L"描画に失敗: " + report.render.error;
    }
    // クリスタル・映り込み・霧・煙も、動かしている間は軽く描く
    if (moving && (report.render.crystals > 0 || report.render.reflections > 0 || report.render.fog_cells > 0 || report.render.volumes > 0)) {
        g.view_light = true;
    }
    g.crystal_pending = report.render.crystal_pending;
    g.reflection_pending = report.render.reflection_pending;
    g.fog_pending = report.render.fog_pending;
    g.volume_pending = report.render.volume_pending;
    g.motes_pending = report.render.motes_pending;
    if (const int width = static_cast<int>(report.render.backdrop_width); width != g.backdrop_width) {
        g.backdrop_width = width;
        g.extra_frames = std::max(g.extra_frames, 2);  // 右の設定の知らせ (draw_backdrop_note) を出し直す
    }
    // 読めない質感の画像は、変わったときに 1 回だけ知らせる (詳しくは右の設定のスロット)
    if (std::wstring bad = report.texture_error_text(g.shown); bad != g.texture_errors) {
        g.texture_errors = std::move(bad);
        if (!g.texture_errors.empty()) g.status = L"質感の画像を読めません: " + g.texture_errors;
    }
    g.view_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

//---------------------------------------------------------------------
//	画面: 編集の確定の見張り
//---------------------------------------------------------------------
// 値の部品の結果を見る。changed: 値が変わった (形が変わるかもしれないので形を頼み直す)。
// finished: 変え終わった (ドラッグ・入力欄は離したとき、選択・スイッチ・ボタンは押したとき) → 確定する
void track(const ui::Edit& e) {
    if (e.changed) {
        g.request_shapes = true;
        g.view_dirty = true;
        g.edited = true;
    }
    if (e.finished) g.pending_commit = true;
}
// ボタンなど、押したらすぐ確定する変更
void track(bool changed) {
    ui::Edit e;
    e.changed = e.finished = changed;
    track(e);
}

//---------------------------------------------------------------------
//	画面: 右の設定の 1 行 (名前の左のキーの印・キーを打つ値)
//---------------------------------------------------------------------
// target のどれかの成分がコントロールに結び付いているか (1 から始まるコントロールの番号。無ければ 0)
int bound_control(const std::string& target) {
    for (std::size_t c = 0; c < g.scene.controls.size(); ++c) {
        for (const ControlBinding& b : g.scene.controls[c].bindings) {
            if (b.target == target) return static_cast<int>(c) + 1;
        }
    }
    return 0;
}

// キーを打てる値の行を始める。キーの印 (◇ / ◆) を押すと今の時間にキーを打つ (キーがあれば消す)。
// コントロールで動かしている値は、値の部品を薄くする (end_key_row で戻す)
void key_row(const char* label, const char* help, const std::string& target) {
    const Track* tr = find_track(g.scene, target);
    const int key = tr ? find_key(*tr, g.time, key_tolerance()) : -1;
    const int control = bound_control(target);
    const ui::KeyMark mark = control > 0 ? ui::KeyMark::Control
                             : key >= 0  ? ui::KeyMark::OnKey
                             : tr        ? ui::KeyMark::Animated
                                         : ui::KeyMark::Off;
    if (ui::prop_row(label, help, mark, control)) {
        if (key >= 0) {
            remove_key(g.scene, target, key);
        } else {
            const std::vector<float> v = read_property(g.eval, target);
            set_key(g.scene, target, snap_time(g.time), v, key_tolerance());
        }
        g.view_dirty = true;
        g.request_shapes = true;
        g.pending_commit = true;
    }
    ui::begin_disabled(control > 0);
}
void end_key_row() { ui::end_disabled(); }

// 数値 1 つ (キーを打てない)
bool num(const char* label, const char* help, float* v, const ui::Num& n, float reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_number("##v", v, n, reset);
    ImGui::PopID();
    track(e);
    return e.changed;
}
// 数値 1 つ (キーを打てる)
bool num_key(const char* label, const char* help, float* v, const ui::Num& n, float reset, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_number("##v", v, n, reset);
    end_key_row();
    ImGui::PopID();
    track(e);
    return e.changed;
}
// 色 (sRGB で持つ値。初めは白。キーを打てる)
void srgb_key(const char* label, const char* help, Vec3* v, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float rgb[3] = {v->x, v->y, v->z};
    const float white[3] = {1.0f, 1.0f, 1.0f};
    const ui::Edit e = ui::color_edit("##v", rgb, white);
    if (e.changed) *v = {rgb[0], rgb[1], rgb[2]};
    ImGui::PopID();
    end_key_row();
    track(e);
}
// X・Y・Z (キーを打てる)
// link: 値の左にリンクのアイコン (オンなら 3 つが同じ比率で動く)
bool vec3_key(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset, const std::string& target,
              bool* link = nullptr) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float a[3] = {v->x, v->y, v->z};
    const float r[3] = {reset.x, reset.y, reset.z};
    const ui::Edit e = ui::drag_vec3("##v", a, n, r, link);
    if (e.changed) *v = {a[0], a[1], a[2]};
    end_key_row();
    ImGui::PopID();
    track(e);
    return e.changed;
}
// 整数 1 つ (キーを打てない)
bool int_num(const char* label, const char* help, int* v, float speed, int lo, int hi, const char* unit, int reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_int("##v", v, speed, lo, hi, unit, reset);
    ImGui::PopID();
    track(e);
    return e.changed;
}
// オン・オフ
bool check(const char* label, const char* help, bool* v) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::check("##v", v);
    ImGui::PopID();
    track(e);
    return e.changed;
}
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
// 文字の入力
bool text_row(const char* label, const char* help, std::string* s) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::text_input("##v", s);
    ImGui::PopID();
    track(e);
    return e.changed;
}

//---------------------------------------------------------------------
//	画面: 左 (一覧)
//---------------------------------------------------------------------
// id を最後に選んだもの (設定に出すもの) にする。選んでいるものの並びは変えない
void make_active(const std::string& id) {
    if (id == kTextObjectId) {
        g.sel = Selection::Text;
        g.sel_id.clear();
    } else {
        g.sel = Selection::Object;
        g.sel_id = id;
    }
}

void select_object(const std::string& id) {
    make_active(id);
    g.picked.assign(1, id);
}

// 選んでいるオブジェクト (シーンにあるものだけ。最後 = 設定に出すもの)
std::vector<std::string> picked_ids() {
    std::vector<std::string> out;
    if (g.sel != Selection::Object && g.sel != Selection::Text) return out;
    const std::string active = g.sel == Selection::Text ? std::string(kTextObjectId) : g.sel_id;
    for (const std::string& id : g.picked) {
        if (id != active && find_object(g.eval, id)) out.push_back(id);
    }
    if (find_object(g.eval, active)) out.push_back(active);
    return out;
}

bool is_picked(const std::string& id) {
    if (g.sel != Selection::Object && g.sel != Selection::Text) return false;
    return std::find(g.picked.begin(), g.picked.end(), id) != g.picked.end();
}

// Ctrl + クリック: 選ぶ・外す
void toggle_pick(const std::string& id) {
    std::vector<std::string> ids = picked_ids();
    const auto it = std::find(ids.begin(), ids.end(), id);
    if (it == ids.end()) {
        ids.push_back(id);
    } else if (ids.size() > 1) {
        ids.erase(it);
    }
    g.picked = ids;
    make_active(ids.back());
}

// 一覧の行 (親の下に子。閉じた親の子は出さない)
std::vector<TreeRow> outliner_rows() {
    return tree_rows(g.eval, [](const std::string& id) { return g.collapsed.count(id) > 0; });
}

// Shift + クリック (一覧): 最後に選んだものから id までの行 (一覧に見えている並び) をまとめて選ぶ
void range_pick(const std::string& id) {
    const std::vector<std::string> ids = picked_ids();
    if (ids.empty()) {
        select_object(id);
        return;
    }
    const std::vector<TreeRow> rows = outliner_rows();
    const auto index = [&](const std::string& x) {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (g.eval.objects[rows[i].index].id == x) return i;
        }
        return rows.size();
    };
    const std::size_t a = index(ids.back()), b = index(id);
    if (a >= rows.size() || b >= rows.size()) {
        select_object(id);
        return;
    }
    g.picked.clear();
    for (std::size_t i = std::min(a, b); i <= std::max(a, b); ++i) {
        const std::string& x = g.eval.objects[rows[i].index].id;
        if (x != id) g.picked.push_back(x);
    }
    g.picked.push_back(id);
    make_active(id);
}

// Ctrl+A: オブジェクトを全部選ぶ (最後に選んでいたものはそのまま)
void select_all() {
    if (g.eval.objects.empty()) return;
    const std::vector<std::string> before = picked_ids();
    g.picked.clear();
    for (const Object& o : g.eval.objects) {
        if (before.empty() || o.id != before.back()) g.picked.push_back(o.id);
    }
    if (!before.empty()) g.picked.push_back(before.back());
    make_active(g.picked.back());
}

// クリックで選ぶ (Ctrl: 足す・外す、Shift: 一覧では範囲・視点では足す・外す)
void click_select(const std::string& id, bool in_list) {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl || (io.KeyShift && !in_list)) {
        toggle_pick(id);
    } else if (io.KeyShift) {
        range_pick(id);
    } else {
        select_object(id);
    }
}

Object* eval_object(std::string_view id) {
    for (Object& o : g.eval.objects) {
        if (o.id == id) return &o;
    }
    return nullptr;
}

// 文字ごとのカーニング (M2-10) の選んでいる文字
// 文字を選べるオブジェクト (選んでいる文字のオブジェクト。描くシーン g.shown のもの)。無ければ null
const Object* letter_owner() {
    const std::string active = g.sel == Selection::Text     ? std::string(kTextObjectId)
                               : g.sel == Selection::Object ? g.sel_id
                                                            : std::string();
    if (active.empty()) return nullptr;
    const Object* o = find_object(g.shown, active);
    return o && o->type == ObjectType::Text ? o : nullptr;
}

// 選んでいる文字を今の選択・文字列に合わせる (持ち主が選ばれていない・文字列が変わったら空)
void sync_letters() {
    const Object* o = letter_owner();
    if (!o) {
        if (!g.letter_dragging) g.letters.clear();
        return;
    }
    const std::string text = kerning_text(display_text(o->text.string));
    if (o->id != g.letters_of || text != g.letters_text) {
        g.letters.clear();
        g.letters_of = o->id;
        g.letters_text = text;
    }
}

// カーニングを書き換える所 (g.eval のオブジェクト。ダイアログの文字はシーンデータの項目)。番号は今の文字列に合わせる。
// ロック中なら null
Object* kerning_slot(const Object& shown) {
    Object* slot = eval_object(shown.id);
    if (!slot || is_locked(g.eval, *slot)) return nullptr;
    remap_kerning(slot->kerning, display_text(shown.text.string));
    return slot;
}

// 描くシーンのダイアログの文字 (ギズモで動かしている間、値を直接書き換える)
Object* shown_text() {
    for (Object& o : g.shown.objects) {
        if (o.id == kTextObjectId) return &o;
    }
    return nullptr;
}

// 一覧の形が変わる操作 (足す・消す・複製・貼り付け) の後: 描き直して確定する
void structure_changed() {
    g.request_shapes = true;
    g.view_dirty = true;
    g.pending_commit = true;
}

void add_shape_later(BasicShapeKind kind) {
    later([kind] {
        select_object(add_shape(g.scene, kind));
        structure_changed();
    });
}

void open_path_editor(const std::string& id, int part = 0);

void add_extrude_later(ProfileKind kind) {
    later([kind] {
        const std::string id = add_extrude(g.scene, kind);
        select_object(id);
        structure_changed();
        if (kind == ProfileKind::Path) open_path_editor(id);  // 足したらすぐ描けるように
    });
}

void add_revolve_later() {
    later([] {
        const std::string id = add_revolve(g.scene);
        select_object(id);
        structure_changed();
        open_path_editor(id);  // 足したらすぐ断面を描けるように
    });
}

void add_sweep_later() {
    later([] {
        const std::string id = add_sweep(g.scene);
        select_object(id);
        structure_changed();
        open_path_editor(id, 0);  // 足したらすぐレールを描けるように
    });
}

void add_helix_later() {
    later([] {
        select_object(add_helix(g.scene));
        structure_changed();
    });
}

void add_light_later(LightType type) {
    later([type] {
        select_object(add_light(g.scene, type));
        structure_changed();
    });
}

void add_volume_later(VolumePreset preset) {
    later([preset] {
        select_object(add_volume(g.scene, preset));
        structure_changed();
    });
}

void add_motes_later(MotesPreset preset) {
    later([preset] {
        select_object(add_motes(g.scene, preset));
        structure_changed();
    });
}

// カメラを足す (M2-1): 今の視点のカメラの場所・向き・画角で。足したカメラを描画カメラにする
void add_camera_later() {
    later([] {
        Camera world = view_cam_in(g.eval);
        world.id.clear();
        world.name.clear();
        select_object(add_camera(g.scene, world, true));
        structure_changed();
    });
}

// モデルのファイルを選ぶ (glTF・OBJ・SVG)。選ばなければ空
std::wstring choose_model_file() {
    std::wstring chosen;
    if (!choose_open_path(g.hwnd, L"モデル",
                          L"モデル (*.gltf;*.glb;*.obj;*.svg)\0*.gltf;*.glb;*.obj;*.svg\0glTF (*.gltf;*.glb)\0*.gltf;*.glb\0"
                          L"OBJ (*.obj)\0*.obj\0SVG (*.svg)\0*.svg\0すべてのファイル (*.*)\0*.*\0",
                          chosen)) {
        return {};
    }
    return chosen;
}

// 選んだファイルを読む (エディタとメディアオブジェクトの共有の作り置きに入る。裏のスレッドは同じものを使う)
std::shared_ptr<const ModelFile> load_model(const std::string& path) {
    const std::optional<FileStamp> stamp = stat_file(path);
    if (!stamp) {
        auto f = std::make_shared<ModelFile>();
        f->format = model_format_of(path);
        f->error = "ファイルが見つかりません";
        return f;
    }
    return state().shapes.models.get(*stamp);
}

void add_model_later() {
    later([] {
        const std::wstring chosen = choose_model_file();
        if (chosen.empty()) return;
        const std::string path = u8(chosen);
        const std::shared_ptr<const ModelFile> file = load_model(path);
        // 読めなくても足す (代わりの箱と理由を出す。ファイルを選び直せる)
        select_object(add_model(g.scene, make_asset_path(path, project_file()), *file));
        structure_changed();
    });
}

// 選んでいるもののうち、ダイアログの文字以外 (複製・コピーできるもの)
std::vector<std::string> picked_shapes() {
    std::vector<std::string> ids = picked_ids();
    std::erase(ids, std::string(kTextObjectId));
    return ids;
}

// 足した・貼ったものを選ぶ
void select_added(const std::vector<std::string>& added) {
    if (added.empty()) return;
    g.picked = added;
    make_active(added.back());
}

void duplicate_later() {
    // 親と子を一緒に選んでいたら親だけ (子は親と一緒に複製される)
    const std::vector<std::string> ids = topmost(g.scene, picked_shapes());
    if (ids.empty()) return;
    later([ids] {
        std::vector<std::string> added;
        for (const std::string& id : ids) {
            std::string a = duplicate_object(g.scene, id);
            if (!a.empty()) added.push_back(std::move(a));
        }
        if (added.empty()) return;
        select_added(added);
        structure_changed();
    });
}

void copy_selection() {
    // グループ・親は中身 (子孫) も一緒に。ダイアログの文字はコピーに入らない
    const std::vector<std::string> top = topmost(g.scene, picked_shapes());
    if (top.empty()) return;
    const std::vector<std::string> ids = with_descendants(g.scene, top);
    ImGui::SetClipboardText(copy_objects(g.scene, ids).c_str());
}

void paste_later() {
    const char* clip = ImGui::GetClipboardText();
    std::string text = clip ? clip : "";
    later([text = std::move(text)] {
        const std::vector<std::string> added = paste_objects(g.scene, text);
        if (added.empty()) {
            g.status = L"貼り付けられるオブジェクトがありません";
            return;
        }
        select_added(added);
        structure_changed();
    });
}

//---------------------------------------------------------------------
//	親子・グループ (S4-4)
//---------------------------------------------------------------------
// 親子を変える操作 (op が変えたら true)。見た目の場所を保つよう位置・回転・拡大率を直す (core hierarchy)。
// ダイアログの文字の位置・回転・拡大率はダイアログの値なので、操作の前にシーンへ入れておき、変わった分を
// シーンデータと同じ操作でダイアログの「文字の配置」へ書く (本体の Undo 1 回で両方戻る)
bool hierarchy_op(const std::function<bool(Scene&)>& op) {
    Scene s = g.scene;
    const auto text_of = [](Scene& sc) -> Object* {
        for (Object& o : sc.objects) {
            if (o.id == kTextObjectId) return &o;
        }
        return nullptr;
    };
    Object* text = text_of(s);
    // ダイアログの位置が今のピボットのものなら (ピボットを変えて確定前でなければ)、ダイアログの値で直せる
    const bool text_live = text && g.has_look && same_vec3(text->transform.pivot, g.text_pivot_host);
    if (text_live) {
        text->transform.position = g.look.transform.position;
        text->transform.rotation = g.look.transform.rotation;
        text->transform.scale = g.look.transform.scale;
    }
    if (!op(s)) return false;
    if (text_live) {
        if (Object* t = text_of(s)) {
            Transform& look = g.look.transform;
            const Vec3 sv = t->transform.scale;
            const float sc = (sv.x + sv.y + sv.z) / 3.0f;  // ダイアログの拡大率は 1 つ (親の拡大率が軸ごとに違えば平均)
            unsigned mask = 0;
            if (!same_vec3(t->transform.position, look.position)) mask |= kPlacePosition;
            if (!same_vec3(t->transform.rotation, look.rotation)) mask |= kPlaceRotation;
            if (sc != look.scale.x || sv.x != sv.y || sv.y != sv.z) mask |= kPlaceScale;
            look.position = t->transform.position;
            look.rotation = t->transform.rotation;
            look.scale = {sc, sc, sc};
            g.pending_place |= mask;
            // シーンデータのダイアログの文字には位置・回転・拡大率を持たない (ピボットだけ)
            t->transform.position = {0.0f, 0.0f, 0.0f};
            t->transform.rotation = {0.0f, 0.0f, 0.0f};
            t->transform.scale = {1.0f, 1.0f, 1.0f};
        }
    }
    g.scene = std::move(s);
    structure_changed();
    return true;
}

// 選んでいるもののうちロックしていないもの (親のロックも見る)。ロック中のものがあれば locked = true
std::vector<std::string> picked_unlocked(bool* locked = nullptr) {
    std::vector<std::string> ids;
    for (const std::string& id : picked_ids()) {
        const Object* o = find_object(g.eval, id);
        if (!o) continue;
        if (is_locked(g.eval, *o)) {
            if (locked) *locked = true;
        } else {
            ids.push_back(id);
        }
    }
    return ids;
}

void slide_picked_to_now(bool start);

// 出す範囲 (M2-5): 選んだオブジェクトの始め (start) / 終わりを今の時間に (AE の Alt+[ / Alt+])
void trim_picked(bool start) {
    const double t = snap_time(g.time);
    bool changed = false, blocked = false;
    for (const std::string& id : picked_unlocked()) {
        Object* o = id == kTextObjectId ? nullptr : eval_object(id);  // 3Dテキストの範囲は本体のオブジェクトの長さ
        if (!o) continue;
        if (start) {
            if (o->time_out >= 0.0f && time_reached(t, static_cast<double>(o->time_out))) {
                blocked = true;
                continue;
            }
            const std::vector<std::string> one{id};
            move_edge_keys(g.scene, one, static_cast<double>(o->time_in), t, key_tolerance());  // 端のキーもついていく
            o->time_in = static_cast<float>(t);
        } else {
            const double in = o->time_in;
            if (t <= in + same_time_width(in)) {
                blocked = true;
                continue;
            }
            if (o->time_out >= 0.0f) {
                const std::vector<std::string> one{id};
                move_edge_keys(g.scene, one, static_cast<double>(o->time_out), t, key_tolerance());
            }
            o->time_out = static_cast<float>(t);
        }
        changed = true;
    }
    if (changed) track(true);
    if (blocked) g.status = L"始めは終わりより前、終わりは始めより後にだけ置けます";
}

// 選んだオブジェクトを今の時間で 2 つに分ける (AE の Ctrl+Shift+D)。ロック中・3Dテキストは分けない
void split_later() {
    std::vector<std::string> ids = topmost(g.scene, picked_unlocked());
    std::erase(ids, std::string(kTextObjectId));
    if (ids.empty()) return;
    const double t = snap_time(g.time);
    later([ids, t] {
        std::vector<std::string> added;
        for (const std::string& id : ids) {
            std::string a = split_object(g.scene, id, t);
            if (!a.empty()) added.push_back(std::move(a));
        }
        if (added.empty()) {
            g.status = L"今の時間が出す範囲の中 (端を除く) にあるオブジェクトだけ分けられます";
            return;
        }
        select_added(added);
        structure_changed();
    });
}

// ids (ドラッグで運んだもの・選んでいるもの) の親を parent にする。見た目の場所は変えない
void set_parent_later(std::vector<std::string> ids, std::string parent) {
    later([ids = std::move(ids), parent = std::move(parent)] {
        bool refused = false;
        const bool changed = hierarchy_op([&](Scene& s) {
            bool any = false;
            for (const std::string& id : topmost(s, ids)) {
                const Object* o = find_object(s, id);
                if (!o || o->parent == parent) continue;
                if (is_locked(s, *o) || !can_set_parent(s, id, parent)) {
                    refused = true;
                    continue;
                }
                any |= set_parent_keep_world(s, id, parent, g.time, host_controls());
            }
            return any;
        });
        if (refused) {
            g.status = L"ロック中のもの・自分の中 (子や孫) には移せません";
        } else if (changed) {
            g.status.clear();
        }
        if (changed && !parent.empty()) g.collapsed.erase(parent);  // 入れた先を開いて見せる
    });
}

// タイムラインの名前のドラッグ (M2-15): ids を target の前・後ろ (同じ親の中) か、グループの中へまとめて動かす。見た目の場所は変えない
void move_objects_later(std::vector<std::string> ids, std::string target, DropPlace place) {
    later([ids = std::move(ids), target = std::move(target), place] {
        const Object* at = find_object(g.scene, target);
        if (!at) return;
        const std::string parent = place == DropPlace::Into ? target : at->parent;
        std::vector<std::string> free;
        bool refused = false;
        for (const std::string& id : topmost(g.scene, ids)) {
            const Object* o = find_object(g.scene, id);
            if (!o || id == target) continue;
            // 同じ親の中の並べ替えはロック中でもできる (見た目は変わらない)
            if (!can_set_parent(g.scene, id, parent) || (o->parent != parent && is_locked(g.scene, *o))) {
                refused = true;
                continue;
            }
            free.push_back(id);
        }
        const bool changed = !free.empty() && hierarchy_op([&](Scene& s) {
            return move_objects(s, free, target, place, g.time, host_controls());
        });
        if (refused) {
            g.status = L"ロック中のもの・自分の中 (子や孫) には移せません";
        } else if (changed) {
            g.status.clear();
        }
        if (changed && place == DropPlace::Into) g.collapsed.erase(target);  // 一覧でも、入れた先を開いて見せる
    });
}

// 吸着・整列で使う形の外接直方体とワールド行列 (グループは中身全体。形の無いものはピボットの点)
Body body_of(const Scene& scene, const Object& o, bool scattered = true);

// Ctrl+G: 選んでいるものを新しいグループにまとめる。原点は中身の外接直方体の中心。
// boolean があれば、くり抜き・合体のグループにまとめる (一覧の順で 1 つめが元、ほかはその組み合わせ方。S6-6)
void group_later(std::optional<BooleanOp> boolean = std::nullopt) {
    bool locked = false;
    const std::vector<std::string> ids = picked_unlocked(&locked);
    if (locked) g.status = L"ロック中のものはグループにまとめられません";
    if (ids.empty()) return;
    later([ids, boolean] {
        hierarchy_op([&](Scene& s) {
            const std::vector<std::string> top = topmost(s, ids);
            if (top.empty()) return false;
            // 中身の外接直方体 (ワールド) の中心。ダイアログの文字は描くシーン (g.shown) の値で
            std::optional<text3d::Bounds> box;
            for (const std::string& id : top) {
                const Object* o = find_object(g.shown, id);
                if (!o) continue;
                const text3d::Bounds b = world_bounds(body_of(g.shown, *o));
                if (!box) {
                    box = b;
                } else {
                    box->min = {std::min(box->min.x, b.min.x), std::min(box->min.y, b.min.y), std::min(box->min.z, b.min.z)};
                    box->max = {std::max(box->max.x, b.max.x), std::max(box->max.y, b.max.y), std::max(box->max.z, b.max.z)};
                }
            }
            const Vec3 center = box ? (box->min + box->max) * 0.5f : Vec3{0.0f, 0.0f, 0.0f};
            const std::string gid = boolean ? make_boolean_group(s, top, *boolean, center, g.time, host_controls())
                                            : group_objects(s, top, center, g.time, host_controls());
            if (gid.empty()) return false;
            select_object(gid);
            return true;
        });
    });
}

// Ctrl+Shift+G: 選んでいるグループを解除する (中身はグループの親へ。見た目は変わらない)。中身を選ぶ
void ungroup_later() {
    std::vector<std::string> groups;
    for (const std::string& id : picked_unlocked()) {
        const Object* o = find_object(g.eval, id);
        if (o && is_group(*o)) groups.push_back(id);
    }
    if (groups.empty()) return;
    later([groups] {
        std::vector<std::string> contents;
        hierarchy_op([&](Scene& s) {
            for (const std::string& id : groups) {
                for (std::string& c : ungroup(s, id, g.time, host_controls())) contents.push_back(std::move(c));
            }
            return true;
        });
        if (!contents.empty()) {
            select_added(contents);
        } else {
            g.sel = Selection::None;
            g.sel_id.clear();
            g.picked.clear();
        }
    });
}

// 空のグループを足す (選んでいるものがあれば、その中身にはせず一番上に)。boolean: くり抜き・合体のグループ (S6-6)
void add_group_later(bool boolean = false) {
    later([boolean] {
        select_object(boolean ? add_boolean_group(g.scene) : add_group(g.scene));
        structure_changed();
    });
}

void delete_later() {
    bool locked = false;
    const std::vector<std::string> ids = picked_unlocked(&locked);
    if (locked) g.status = L"ロック中のオブジェクトは削除できません (一覧でロック解除してください)";
    if (ids.empty()) return;
    later([ids] {
        const bool changed = hierarchy_op([&](Scene& s) {
            // グループは中身も消す (ロック中の中身は残す)。ほかの親を消したときの子は残し、上の親へ移す
            std::vector<std::string> doomed;
            for (const std::string& id : ids) {
                const Object* o = find_object(s, id);
                if (!o) continue;
                const std::string one[1] = {id};
                for (const std::string& d : is_group(*o) ? with_descendants(s, one) : std::vector<std::string>{id}) {
                    const Object* x = find_object(s, d);
                    if (x && (d == id || !x->locked) && std::find(doomed.begin(), doomed.end(), d) == doomed.end()) {
                        doomed.push_back(d);
                    }
                }
            }
            return delete_keep_children(s, doomed, g.time, host_controls()) > 0;
        });
        if (!changed) return;
        std::erase_if(g.picked, [&](const std::string& id) { return !find_object(g.scene, id); });
        const bool active_gone = (g.sel == Selection::Object && !find_object(g.scene, g.sel_id)) ||
                                 ((g.sel == Selection::Text || g.sel == Selection::TextAnim) &&
                                  !find_object(g.scene, kTextObjectId));
        if (active_gone) {
            if (!g.picked.empty() && g.sel != Selection::TextAnim) {
                make_active(g.picked.back());
            } else {
                g.sel = Selection::None;
                g.sel_id.clear();
                g.picked.clear();
            }
        }
    });
}

// 行の右クリックのメニュー (選んでいるものに対して。ダイアログの文字は複製・コピーできない)
void add_object_menu();

// モデルのプリセット (M2-33) の保存
const char* const kSaveModelHelp =
    "モデルのファイル (使う .bin・.mtl・画像も) と、大きさ・回転・質感・変形の今の値を、自作のプリセットとして保存します (位置とキーは含みません)。"
    "元のファイルを消しても、ほかのプロジェクトでも使えます";
void save_model_preset_later(const std::string& id);
// 選んでいるモデル (最後にクリックしたものがモデルでなければ null)
const Object* picked_model() {
    const Object* o = g.sel == Selection::Object ? find_object(g.eval, g.sel_id) : nullptr;
    return o && o->type == ObjectType::Model ? o : nullptr;
}

// 選んだ形をくり抜き・合体のグループにまとめるときの説明 (BooleanOp の順)
const char* const kBooleanOpGroupHelp[kBooleanOpCount] = {
    "一覧で一番上の形から、ほかの形をくり抜きます (穴の壁はくり抜いた形の質感)",
    "選んだ形を 1 つの形に合体します (重なった所の面は消えます)",
    "選んだ形の重なった所だけを残します",
};

void object_menu() {
    const bool shapes = !picked_shapes().empty();
    const char* text_help = "3Dテキスト (ダイアログの文字) は 1 つだけなので複製・コピーできません";
    add_object_menu();
    if (ui::command("複製", "Ctrl+D", shapes ? nullptr : text_help, shapes)) duplicate_later();
    if (ui::command("コピー", "Ctrl+C", shapes ? nullptr : text_help, shapes)) copy_selection();
    if (ui::command("貼り付け", "Ctrl+V", "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
    if (const Object* o = picked_model(); o && ui::command("プリセットとして保存", nullptr, kSaveModelHelp)) save_model_preset_later(o->id);
    const std::vector<std::string> free = picked_unlocked();
    bool has_group = false, has_parent = false;
    for (const std::string& id : free) {
        const Object* o = find_object(g.eval, id);
        has_group |= o && is_group(*o);
        has_parent |= o && !o->parent.empty();
    }
    const char* locked_help = "ロック中は変更できません";
    if (ui::command("グループ化", "Ctrl+G", free.empty() ? locked_help : "選んだものを 1 つのグループにまとめます (見た目は変わりません)",
                    !free.empty())) {
        group_later();
    }
    // くり抜き・合体 (S6-6): 選んだ形をまとめる。一覧で上の形が元
    const bool two = free.size() >= 2;
    if (ui::begin_submenu("くり抜き・合体", two)) {
        for (int i = 0; i < kBooleanOpCount; ++i) {
            const auto op = static_cast<BooleanOp>(i);
            if (ui::command(boolean_op_label(op), nullptr, kBooleanOpGroupHelp[i])) group_later(op);
        }
        ui::end_submenu();
    }
    if (ui::command("グループ解除", "Ctrl+Shift+G",
                    has_group ? "中身をグループの外へ出し、グループを消します (見た目は変わりません)" : "グループを選んでいません",
                    has_group)) {
        ungroup_later();
    }
    if (ui::command("親子を解除", nullptr, has_parent ? "親から外して一番上へ (見た目は変わりません)" : "親のあるものを選んでいません",
                    has_parent)) {
        set_parent_later(free, "");
    }
    if (ui::command("削除", "Delete", free.empty() ? "ロック中は削除できません" : "グループは中身も削除します", !free.empty())) {
        delete_later();
    }
}

// タイムラインのオブジェクトの行 (範囲のバー) の右クリックのメニュー (12/22 ゆむさん: カットはタイムラインで操作する)。
// カット (始め・終わりを今の時間に・分割)、専用の窓 (パス・断面・レール) を開く、削除
void timeline_object_menu(const Object& o) {
    const std::vector<std::string> free = picked_unlocked();
    const char* locked_why = "ロック中は変更できません";
    if (ui::command("始めを今の時間に", "Alt+[", free.empty() ? locked_why : "今の時間から出します (前を切る。始めのキーもついていく)",
                    !free.empty())) {
        trim_picked(true);
    }
    if (ui::command("終わりを今の時間に", "Alt+]", free.empty() ? locked_why : "今の時間の前まで出します (後ろを切る。終わりのキーもついていく)",
                    !free.empty())) {
        trim_picked(false);
    }
    if (ui::command("始めを今の時間へずらす", "[",
                    free.empty() ? locked_why : "範囲とキーをまとめて動かし、始めを今の時間にします (長さは同じ)", !free.empty())) {
        slide_picked_to_now(true);
    }
    if (ui::command("終わりを今の時間へずらす", "]",
                    free.empty() ? locked_why : "範囲とキーをまとめて動かし、終わりを今の時間にします (長さは同じ)", !free.empty())) {
        slide_picked_to_now(false);
    }
    if (ui::command("今の時間で分割", "Ctrl+Shift+D",
                    free.empty() ? locked_why : "今の時間で前と後ろの 2 つに分けます (名前・キーは同じ。3Dテキストは分けません)",
                    !free.empty())) {
        split_later();
    }
    // 専用の窓 (パスの窓)
    const bool path_extrude = o.type == ObjectType::Extrude && o.extrude.kind == ProfileKind::Path;
    if (path_extrude || o.type == ObjectType::Revolve || o.type == ObjectType::Sweep) ui::menu_separator();
    if (path_extrude && ui::command("パスを編集", nullptr, "パスの窓を開きます")) open_path_editor(o.id);
    if (o.type == ObjectType::Revolve && ui::command("断面を編集", nullptr, "パスの窓を開きます")) open_path_editor(o.id);
    if (o.type == ObjectType::Sweep) {
        if (ui::command("レールを編集", nullptr, "パスの窓でレールを開きます")) open_path_editor(o.id, 0);
        if (o.sweep.section_kind == SweepSectionKind::Path && ui::command("断面を編集", nullptr, "パスの窓で断面を開きます")) {
            open_path_editor(o.id, 1);
        }
    }
    ui::menu_separator();
    if (ui::command("削除", "Delete", free.empty() ? "ロック中は削除できません" : "グループは中身も削除します", !free.empty())) {
        delete_later();
    }
}

// 一覧に出す名前
const char* object_label(const Object& o) {
    if (!o.name.empty()) return o.name.c_str();
    if (o.id == kTextObjectId) return "3Dテキスト";
    if (is_boolean_group(o)) return "くり抜き・合体";
    return is_group(o) ? "グループ" : "(名前なし)";
}

// 種類ごとの色 (バー・選んだときのバー・まとまりの帯) と名前 (M2-14)
struct KindStyle {
    ImU32 bar, picked, band;  // band: 0 ならまとまりにしない
    const char* label;
};
const KindStyle& kind_style(ObjectKind kind) {
    static const KindStyle kSolid{ui::color::kind_solid, ui::color::kind_solid_picked, 0, "立体物"};
    static const KindStyle kCamera{ui::color::kind_camera, ui::color::kind_camera_picked, 0, "カメラ"};
    static const KindStyle kLight{ui::color::kind_light, ui::color::kind_light_picked, 0, "ライト"};
    static const KindStyle kGroup{ui::color::kind_group, ui::color::kind_group_picked, ui::color::kind_group_band, "グループ"};
    static const KindStyle kBoolean{ui::color::kind_boolean, ui::color::kind_boolean_picked, ui::color::kind_boolean_band,
                                    "くり抜き・合体"};
    switch (kind) {
        case ObjectKind::Camera: return kCamera;
        case ObjectKind::Light: return kLight;
        case ObjectKind::Group: return kGroup;
        case ObjectKind::BooleanGroup: return kBoolean;
        default: return kSolid;
    }
}

// くり抜き・合体の中の形の、組み合わせ方 (元・引く・足す・重なり。モディファイアがオフなら「オフ」)。scene の id を指す
constexpr const char* kBadgeOff = "オフ";
std::unordered_map<std::string_view, const char*> boolean_badges(const Scene& scene) {
    std::unordered_map<std::string_view, const char*> out;
    for (const Object& o : scene.objects) {
        if (can_combine(o)) {  // モディファイアの「くり抜き・合体」(M2-46)
            for (std::size_t i = 0; i < o.deforms.size(); ++i) {
                const Deformer& d = o.deforms[i];
                if (!d.combines() || boolean_step_of(o, d.object) != static_cast<int>(i)) continue;
                if (const Object* tool = find_object(scene, d.object); tool && tool->parent == o.id) {
                    out[tool->id] = d.enabled ? boolean_op_label(d.op) : kBadgeOff;
                }
            }
        }
        const std::vector<const Object*> ops = boolean_operands(scene.objects, o);
        for (std::size_t i = 0; i < ops.size(); ++i) out[ops[i]->id] = i == 0 ? "元" : boolean_op_label(ops[i]->boolean_op);
    }
    return out;
}

// 印の説明 (一覧・タイムライン)
std::string badge_help(const char* badge) {
    if (badge == kBadgeOff) return "親のモディファイアの「くり抜き・合体」がオフなので、組み合わせず、描きません";
    return std::string("「") + badge + "」は、くり抜き・合体での組み合わせ方";
}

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
        bool ends;  // この行で終わる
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
            if (rows[i].kind && rows[i].kind->band != 0) inside.push_back({i, rows[i].kind->band, false});
            bands[i] = inside;
            const int next = i + 1 < rows.size() ? rows[i + 1].depth : 0;
            for (Band& b : bands[i]) b.ends = next <= rows[b.group].depth;
        }
    }
    // 行 i の親子の線: 親の三角の下から、子の行へ。グループ・くり抜き・合体は種類の色。x0: 段 0 の三角の左、step: 1 段の字下げ、
    // top〜bottom: 行の上 (前の行とのすき間も) から下まで、mid: 行の真ん中、x1: 横の線の右の端
    void draw_guides(ImDrawList* dl, std::size_t i, float x0, float step, float top, float mid, float bottom, float x1) const {
        for (const TreeGuide& guide : guides[i]) {
            const Row& up = rows[guide.ancestor];
            const bool colored = up.kind && up.kind->band != 0;
            const ImU32 col = colored ? up.kind->picked : ui::color::border;
            const float line = ui::px(colored ? ui::kLineBold : ui::kLine);
            const float x = std::floor(x0 + step * static_cast<float>(up.depth) + ui::icon_width() * 0.5f);
            dl->AddLine(ImVec2(x, top), ImVec2(x, guide.continues ? bottom : mid), col, line);
            if (guide.joins) dl->AddLine(ImVec2(x, mid), ImVec2(x1, mid), col, line);
        }
    }
};

// 一覧のドラッグで運ぶもの (id を改行でつなぐ)
constexpr char kDragObjects[] = "scene3d_objects";

std::vector<std::string> split_ids(const std::string& s) {
    std::vector<std::string> out;
    std::size_t from = 0;
    while (from <= s.size()) {
        const std::size_t to = s.find('\n', from);
        std::string id = s.substr(from, to == std::string::npos ? std::string::npos : to - from);
        if (!id.empty()) out.push_back(std::move(id));
        if (to == std::string::npos) break;
        from = to + 1;
    }
    return out;
}

// 一覧の 1 行: 開く・閉じる・名前・表示・ロック。行をドラッグして別の行に落とすと、その子にする。
// badge: くり抜き・合体の中の形の組み合わせ方 (名前の右の端に出す。無ければ null)
void object_row(Object& o, float right, const TreeRow& row, const char* badge) {
    ImGui::PushID(o.id.c_str());
    const bool selected = is_picked(o.id);
    const char* name = object_label(o);
    const bool open = g.collapsed.count(o.id) == 0;
    if (ui::tree_toggle("##open", open, row.has_children)) {
        if (open) {
            g.collapsed.insert(o.id);
        } else {
            g.collapsed.erase(o.id);
        }
    }
    if (ui::list_item(name, selected, right, badge, ui::color::kind_boolean_picked)) click_select(o.id, true);
    {
        // 選んでいる行なら選んでいるもの全部を運ぶ
        const std::vector<std::string> ids = selected ? picked_ids() : std::vector<std::string>{o.id};
        std::string payload;
        for (const std::string& id : ids) payload += (payload.empty() ? "" : "\n") + id;
        char label[64];
        if (ids.size() > 1) std::snprintf(label, sizeof(label), "%zu 個", ids.size());
        ui::drag_source(kDragObjects, payload, ids.size() > 1 ? label : name);
        std::string dropped;
        if (ui::drop_target(kDragObjects, &dropped)) set_parent_later(split_ids(dropped), o.id);
    }
    if (badge) ui::help(badge_help(badge).c_str());
    if (ui::begin_item_menu("##menu")) {
        if (!selected) select_object(o.id);  // 選んでいない行なら、その行だけを選ぶ
        object_menu();
        ui::end_menu();
    }
    if (ui::icon_toggle("##visible", ui::Icon::Visible, o.visible,
                        o.visible ? "非表示" : "表示")) {
        o.visible = !o.visible;
        track(true);
    }
    if (ui::icon_toggle("##lock", ui::Icon::Lock, o.locked,
                        o.locked ? "ロック解除" : "ロック (エディタで変更できなくする。見た目は変わらない)")) {
        o.locked = !o.locked;
        track(true);
    }
    ImGui::PopID();
}

void scene_row(const char* label, Selection which) {
    if (ui::list_item(label, g.sel == which)) {
        g.sel = which;
        g.sel_id.clear();
        g.picked.clear();
    }
}

// 3Dテキストを足したとき: ダイアログの文字の項目を初めの値にする (次の確定で、シーンデータと同じ操作で書く)。
// 項目の値は本体のオブジェクトに残っているので、前の版で置いた 3Dシーンや、一度消して足し直したときは、
// 前の値 (前の版の初めの値 = 金・黒の縁取りなど) のまま出てしまうため (12/23 ゆむさん)
void reset_text_items() {
    const std::vector<TextItemInfo>& infos = text_item_infos();
    const bool known = g.has_look && g.items.values.size() == infos.size();
    if (!known) g.items.values.assign(infos.size(), ItemValue{});
    for (std::size_t i = 0; i < infos.size(); ++i) {
        // エディタの「元に戻す」で戻せる項目だけ (文字アニメはそのまま。グラデの色は書けないが、グラデーションがオフに戻る)
        if (!undoable_item(i) || (known && g.items.values[i] == infos[i].initial)) continue;
        if (known && infos[i].kind == ItemKind::Text) g.text_before_reset = g.items.values[i].str;
        g.items.values[i] = infos[i].initial;
        g.pending_items.push_back(i);
    }
    g.pending_items_reset = true;
    if (known) apply_items_local();
}

void add_text_later() {
    later([] {
        if (!add_dialog_text(g.scene)) return;
        reset_text_items();
        select_object(kTextObjectId);
        structure_changed();
    });
}

const char* const kShapeHelp[kBasicShapeKindCount] = {"幅・高さ・奥行きのある箱", "球 (大きさを変えると楕円体)",
                                                       "Y 軸に立つ円柱",          "先が上 (-Y) の円錐",
                                                       "両面の板",                "穴のあいた輪 (トーラス)",
                                                       "カットした宝石 (ブリリアント・ハートなど 10 種)", "六角柱の先がとがった結晶。本数を増やすと群晶 (クラスター)"};
const char* const kLightHelp[kLightTypeCount] = {
    "太陽のように、シーン全体を同じ向きの平行な光で照らします (位置は関係なく、向きだけ)",
    "電球のように、1 点から全方向へ照らします。離れるほど暗くなります",
    "懐中電灯や舞台照明のように、円錐の形に照らします",
    "窓やソフトボックスのように、長方形か円の面から前へ柔らかく照らします",
    "場所・向きに関係なく、影の部分も同じだけ明るくします (周りの景色の映り込みは「環境」)"};
const char* const kExtrudeHelp[kProfileKindCount] = {"長方形の板。角の丸めで角丸の板", "楕円・円の板",
                                                      "正多角形の板 (頂点の数を選べる)", "星の板 (角の数・内側の半径を選べる)",
                                                      "ハートの板", "自分で描いた形の板 (パスの窓で点とハンドルを描く)"};
const char* const kRevolveAddHelp = "描いた断面 (パス) を縦の軸のまわりに回した形 (つぼ・グラス・こま・リングなど)";
const char* const kSweepAddHelp = "描いた断面 (パス) を、描いたレール (正面の線) に沿わせた形 (管・リボン・線・枠など)";
const char* const kHelixAddHelp = "円のレールを何周も回りながら奥へ進む管 (バネの形)。スイープの「巻き数」「奥行き」で作ります";
const char* const kModelAddHelp = "glTF (.gltf / .glb)・OBJ・SVG を読み込みます。SVG は押し出して立体にします";
const char* const kBooleanAddHelp =
    "空のくり抜き・合体のグループ。一覧で中へドラッグした形を、一番上の形から順に引く・足す・重ねて 1 つの形にします";
const char* const kCameraAddHelp = "今の視点の場所・向き・画角でカメラを置き、本体に出すカメラ (描画カメラ) にします";
const char* const kVolumeHelp[kVolumePresetCount] = {
    "立ちのぼる煙。物として置き、大きさ・濃さ・流れを変えられます",
    "もこもこした雲。物として置き、大きさ・濃さ・流れを変えられます",
};
const char* const kMotesHelp[kMotesPresetCount] = {
    "ライトの光に照らされて見えるほこり。光の筋の中に置くと、当たった粒だけが光ります",
    "またたきながら漂う、光る粒。ブルームや被写界深度 (玉ぼけ) と組み合わせると映えます",
    "揺れながら降る雪",
};
const char* const kTextAddHelp = "本体のダイアログの文字を 3D で置きます (1 つだけ)";
const char* const kTextAddedHelp = "3Dテキストはもう追加しています (ダイアログの文字は 1 つだけ)";

// 「オブジェクトを追加」のメニュー (一覧の右クリック)
void add_object_menu() {
    if (!ui::begin_submenu("オブジェクトを追加")) return;
    if (ui::begin_submenu("図形")) {
        for (int k = 0; k < kBasicShapeKindCount; ++k) {
            const auto kind = static_cast<BasicShapeKind>(k);
            if (ui::command(shape_kind_label(kind), nullptr, kShapeHelp[k])) add_shape_later(kind);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("ライト")) {
        for (int t = 0; t < kLightTypeCount; ++t) {
            const auto type = static_cast<LightType>(t);
            if (ui::command(light_type_label(type), nullptr, kLightHelp[t])) add_light_later(type);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("煙・雲")) {
        for (int k = 0; k < kVolumePresetCount; ++k) {
            const auto preset = static_cast<VolumePreset>(k);
            if (ui::command(volume_preset_label(preset), nullptr, kVolumeHelp[k])) add_volume_later(preset);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("浮遊物")) {
        for (int k = 0; k < kMotesPresetCount; ++k) {
            const auto preset = static_cast<MotesPreset>(k);
            if (ui::command(motes_preset_label(preset), nullptr, kMotesHelp[k])) add_motes_later(preset);
        }
        ui::end_submenu();
    }
    if (ui::begin_submenu("押し出し")) {
        for (int k = 0; k < kProfileKindCount; ++k) {
            const auto kind = static_cast<ProfileKind>(k);
            if (ui::command(profile_kind_label(kind), nullptr, kExtrudeHelp[k])) add_extrude_later(kind);
        }
        ui::end_submenu();
    }
    if (ui::command("カメラ", nullptr, kCameraAddHelp)) add_camera_later();
    if (ui::command("回転体", nullptr, kRevolveAddHelp)) add_revolve_later();
    if (ui::command("スイープ", nullptr, kSweepAddHelp)) add_sweep_later();
    if (ui::command("螺旋", nullptr, kHelixAddHelp)) add_helix_later();
    const bool has_text = find_object(g.scene, kTextObjectId) != nullptr;
    if (ui::command("3Dテキスト", nullptr, has_text ? kTextAddedHelp : kTextAddHelp, !has_text)) add_text_later();
    if (ui::command("モデル...", nullptr, kModelAddHelp)) add_model_later();
    if (ui::command("グループ", nullptr, "空のグループ (形の無い親)。一覧で中へドラッグしたものが一緒に動きます")) add_group_later();
    if (ui::command("くり抜き・合体", nullptr, kBooleanAddHelp)) add_group_later(true);
    ui::end_submenu();
}

ui::ToolIcon shape_icon(BasicShapeKind kind) {
    switch (kind) {
        case BasicShapeKind::Box: return ui::ToolIcon::Box;
        case BasicShapeKind::Sphere: return ui::ToolIcon::Sphere;
        case BasicShapeKind::Cylinder: return ui::ToolIcon::Cylinder;
        case BasicShapeKind::Cone: return ui::ToolIcon::Cone;
        case BasicShapeKind::Plane: return ui::ToolIcon::Plane;
        case BasicShapeKind::Torus: return ui::ToolIcon::Torus;
        case BasicShapeKind::Gem: return ui::ToolIcon::Gem;
        case BasicShapeKind::Quartz: return ui::ToolIcon::Quartz;
    }
    return ui::ToolIcon::Box;
}

ui::ToolIcon profile_icon(ProfileKind kind) {
    return static_cast<ui::ToolIcon>(static_cast<int>(ui::ToolIcon::ExtrudeRectangle) + static_cast<int>(kind));
}

// 一覧の上の追加のアイコン: 図形 (左クリックで追加、右クリックで種類) と 3Dテキスト
void draw_add_tools() {
    static std::string shape_help;
    static BasicShapeKind help_kind = BasicShapeKind::Torus;
    if (shape_help.empty() || help_kind != g.tool_shape) {  // 説明は図形を変えたときだけ作る
        help_kind = g.tool_shape;
        shape_help = std::string(shape_kind_label(g.tool_shape)) + "を追加 (右クリックで図形を選ぶ)";
    }
    const int click = ui::tool_icon("##add_shape", shape_icon(g.tool_shape), shape_help.c_str());
    if (click == 1) add_shape_later(g.tool_shape);
    if (click == 2) ui::open_menu("##shape_kind");
    if (ui::begin_menu("##shape_kind")) {
        for (int k = 0; k < kBasicShapeKindCount; ++k) {
            const auto kind = static_cast<BasicShapeKind>(k);
            if (ui::menu_item(shape_kind_label(kind), kShapeHelp[k], kind == g.tool_shape)) g.tool_shape = kind;
        }
        ui::end_menu();
    }
    static std::string extrude_help;
    static ProfileKind help_profile = ProfileKind::Heart;
    if (extrude_help.empty() || help_profile != g.tool_profile) {
        help_profile = g.tool_profile;
        extrude_help = std::string(profile_kind_label(g.tool_profile)) + "の押し出しを追加 (右クリックで形を選ぶ)";
    }
    const int extrude_click =
        ui::tool_icon("##add_extrude", profile_icon(g.tool_profile), extrude_help.c_str(), true, true);
    if (extrude_click == 1) add_extrude_later(g.tool_profile);
    if (extrude_click == 2) ui::open_menu("##profile_kind");
    if (ui::begin_menu("##profile_kind")) {
        for (int k = 0; k < kProfileKindCount; ++k) {
            const auto kind = static_cast<ProfileKind>(k);
            if (ui::menu_item(profile_kind_label(kind), kExtrudeHelp[k], kind == g.tool_profile)) g.tool_profile = kind;
        }
        ui::end_menu();
    }
    if (ui::tool_icon("##add_revolve", ui::ToolIcon::Revolve, "回転体を追加", true, true) == 1) add_revolve_later();
    if (ui::tool_icon("##add_sweep", ui::ToolIcon::Sweep, "スイープを追加", true, true) == 1) add_sweep_later();
    static std::string light_help;
    static LightType help_light = LightType::Ambient;
    if (light_help.empty() || help_light != g.tool_light) {
        help_light = g.tool_light;
        light_help = std::string(light_type_label(g.tool_light)) + "を追加 (右クリックでライトを選ぶ)";
    }
    const int light_click = ui::tool_icon("##add_light", ui::ToolIcon::Light, light_help.c_str(), true, true);
    if (light_click == 1) add_light_later(g.tool_light);
    if (light_click == 2) ui::open_menu("##light_kind");
    if (ui::begin_menu("##light_kind")) {
        for (int t = 0; t < kLightTypeCount; ++t) {
            const auto type = static_cast<LightType>(t);
            if (ui::menu_item(light_type_label(type), kLightHelp[t], type == g.tool_light)) g.tool_light = type;
        }
        ui::end_menu();
    }
    static std::string volume_help;
    static VolumePreset help_volume = VolumePreset::Cloud;
    if (volume_help.empty() || help_volume != g.tool_volume) {
        help_volume = g.tool_volume;
        volume_help = std::string(volume_preset_label(g.tool_volume)) + "を追加 (右クリックで煙・雲を選ぶ)";
    }
    const int volume_click = ui::tool_icon("##add_volume", ui::ToolIcon::Cloud, volume_help.c_str(), true, true);
    if (volume_click == 1) add_volume_later(g.tool_volume);
    if (volume_click == 2) ui::open_menu("##volume_kind");
    if (ui::begin_menu("##volume_kind")) {
        for (int k = 0; k < kVolumePresetCount; ++k) {
            const auto preset = static_cast<VolumePreset>(k);
            if (ui::menu_item(volume_preset_label(preset), kVolumeHelp[k], preset == g.tool_volume)) g.tool_volume = preset;
        }
        ui::end_menu();
    }
    static std::string motes_help;
    static MotesPreset help_motes = MotesPreset::Snow;
    if (motes_help.empty() || help_motes != g.tool_motes) {
        help_motes = g.tool_motes;
        motes_help = std::string(motes_preset_label(g.tool_motes)) + "を追加 (右クリックで浮遊物を選ぶ)";
    }
    const int motes_click = ui::tool_icon("##add_motes", ui::ToolIcon::Motes, motes_help.c_str(), true, true);
    if (motes_click == 1) add_motes_later(g.tool_motes);
    if (motes_click == 2) ui::open_menu("##motes_kind");
    if (ui::begin_menu("##motes_kind")) {
        for (int k = 0; k < kMotesPresetCount; ++k) {
            const auto preset = static_cast<MotesPreset>(k);
            if (ui::menu_item(motes_preset_label(preset), kMotesHelp[k], preset == g.tool_motes)) g.tool_motes = preset;
        }
        ui::end_menu();
    }
    if (ui::tool_icon("##add_camera", ui::ToolIcon::Camera, "カメラを追加 (今の視点から。描画カメラになります)", true, true) == 1) {
        add_camera_later();
    }
    const bool has_text = find_object(g.scene, kTextObjectId) != nullptr;
    if (ui::tool_icon("##add_text", ui::ToolIcon::Text, has_text ? kTextAddedHelp : "3Dテキストを追加", !has_text, true) == 1) {
        add_text_later();
    }
    if (ui::tool_icon("##add_model", ui::ToolIcon::Model, "モデルを追加 (glTF・OBJ・SVG)", true, true) == 1) add_model_later();
}

// 一覧のオブジェクトの行。グループ・くり抜き・合体のまとまりは、タイムラインと同じ帯と線で見せる (12/23 ゆむさん)
void draw_object_rows(float right) {
    const std::vector<TreeRow> list = outliner_rows();
    const std::unordered_map<std::string_view, const char*> badges = boolean_badges(g.eval);
    std::vector<TreeLook::Row> looks;
    for (const TreeRow& row : list) {
        const Object& o = g.eval.objects[row.index];
        looks.push_back({row.depth, &kind_style(object_kind(o))});
        if (o.id == kTextObjectId) looks.push_back({row.depth + 1, nullptr});  // 文字アニメの行
    }
    const TreeLook look(std::move(looks));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float x0 = ImGui::GetCursorScreenPos().x, x1 = x0 + ImGui::GetContentRegionAvail().x;
    const float step = ImGui::GetStyle().IndentSpacing, gap = ImGui::GetStyle().ItemSpacing.y;
    std::size_t at = 0;
    // 次の行の帯と線を描く (行の上下のすき間の半分ずつも塗って、つながって見せる)。toggle: 三角のある行
    const auto back = [&](bool toggle) {
        const float y = ImGui::GetCursorScreenPos().y, h = ImGui::GetTextLineHeight();
        const float top = std::floor(y - gap * 0.5f), bottom = std::floor(y + h + gap * 0.5f);
        for (const TreeLook::Band& b : look.bands[at]) dl->AddRectFilled(ImVec2(x0, top), ImVec2(x1, bottom), b.color);
        const float left = x0 + step * static_cast<float>(look.rows[at].depth);
        look.draw_guides(dl, at, x0, step, top, std::floor(y + h * 0.5f), bottom, left + (toggle ? 0.0f : ui::icon_width() * 0.6f));
        ++at;
    };
    for (const TreeRow& row : list) {
        Object& o = g.eval.objects[row.index];
        for (int i = 0; i < row.depth; ++i) ui::begin_indent();
        back(row.has_children);
        const auto badge = badges.find(o.id);
        object_row(o, right, row, badge != badges.end() ? badge->second : nullptr);
        if (o.id == kTextObjectId) {
            ui::begin_indent();
            back(true);  // 三角の場所が無いので、線は名前の手前まで
            scene_row("文字アニメ", Selection::TextAnim);
            ui::end_indent();
        }
        for (int i = 0; i < row.depth; ++i) ui::end_indent();
    }
}

void draw_outliner() {
    g.outliner_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    draw_add_tools();
    if (ui::section("オブジェクト")) {
        const float right = (ui::icon_width() + ui::px(ui::space::xs)) * 2.0f;
        if (g.eval.objects.empty()) ui::note("右クリック → オブジェクトを追加、または上のアイコンで追加");
        draw_object_rows(right);
        std::string dropped;
        if (ui::drop_space("##drop_top", kDragObjects, "ここに置くと一番上へ", &dropped)) set_parent_later(split_ids(dropped), "");
    }
    if (ui::section("シーン")) {
        scene_row("視点", Selection::Camera);
        scene_row("ライティング", Selection::Lighting);
        scene_row("環境", Selection::Environment);
        scene_row("霧", Selection::Fog);
        scene_row("効果", Selection::Effects);
        scene_row("コントロール", Selection::Controls);
        scene_row("設定", Selection::Settings);
    }
    // 何も無い所の右クリック
    if (ui::begin_area_menu("##outliner_menu")) {
        add_object_menu();
        if (ui::command("貼り付け", "Ctrl+V", "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
        ui::end_menu();
    }
}

//---------------------------------------------------------------------
//	画面: 右 (設定)
//---------------------------------------------------------------------
// エディタだけの設定 (シーンには入らない。元に戻すの履歴にも積まない)
bool option(const char* label, const char* help, bool* v) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const bool c = ui::check("##v", v).changed;
    ImGui::PopID();
    return c;
}

//---------------------------------------------------------------------
//	ダイアログの文字の項目 (文字アニメ以外。値はダイアログのもの)
//---------------------------------------------------------------------
// 項目の説明 (名前ごと。前置き「縁取り1::」などを除いた名前)
const char* item_help(const std::string& label) {
    static const std::unordered_map<std::string, const char*> helps = {
        {"テキスト", "表示する文字。<s> などの制御文字も使えます"},
        {"フォント", "文字の書体。一覧の上の欄で絞り込めます"},
        {"サイズ", "文字の大きさ"},
        {"字間", "文字と文字の間を広げる・詰める量"},
        {"行間", "行と行の間を広げる・詰める量"},
        {"揃え", "複数行のときの行の揃え方"},
        {"奥行き", "文字の厚み"},
        {"ベベルの形", "文字の角の削り方"},
        {"ベベルの向き", "ベベルを前面だけに付けるか、前後に付けるか (前後なら縁取りのベベルも背面に付きます)"},
        {"ベベルの幅", "角を削る幅 (文字の内側への量)"},
        {"ベベルの深さ", "角を削る深さ (奥行きの方向の量)"},
        {"ベベルの段数", "ベベルの曲面の細かさ。0 で形と大きさから自動で決めます"},
        {"ベベルのくびれ", "ベベルが内側へ曲がる角 (「3」「8」の真ん中など) の形"},
        {"ベベルの精度", "ベベルの形を作る細かさ。高いほどきれいで重くなります"},
        {"文字の質感", "文字の面と側面の質感"},
        {"質感の色", "カラーメタルの色"},
        {"粗さの倍率", "質感の粗さに掛ける倍率。大きいほど映り込みがぼやけます"},
        {"グラデーション", "文字に色のグラデーションを付けます"},
        {"グラデの色", "グラデーションの色と位置"},
        {"グラデの角度", "グラデーションの向き。0 で上から下"},
        {"グラデの範囲", "文字列全体に 1 つか、文字ごとに付けるか"},
        {"グラデを当てる所", "グラデーションを付ける面"},
        {"グラデの合わせ方", "質感の色を置き換えるか、掛けるか"},
        {"文字の発光", "文字が光る強さ。100% を超えるとブルームでにじみます"},
        {"発光の色の決め方", "決めた色で光るか、面の色で光るか"},
        {"発光の色", "光る色"},
        {"強さ", "効果の強さ"},
        {"位置", "光の帯の位置。0〜100% で文字の上を通ります"},
        {"流れる時間", "光の帯が通り過ぎる時間。0 なら位置で決めます"},
        {"開始", "光の帯が流れ始める時間"},
        {"間隔", "次に流れるまでの時間。0 なら 1 回だけ"},
        {"角度", "向きの角度"},
        {"幅", "光の帯の幅"},
        {"ぼかし", "光の帯の縁のぼかし"},
        {"色", "色 (カラーメタル・柄のときに使います)"},
        {"当てる所", "効果を付ける面"},
        {"模様の数", "使う模様の数"},
        {"種類", "模様の種類"},
        {"大きさ", "模様の大きさ"},
        {"縁取りの数", "文字の外側に重ねる縁取りの本数"},
        {"縁取りの角", "縁取りの角の形"},
        {"太さ", "縁取りの太さ"},
        {"奥ずらし", "縁取りを内側のものより奥へずらす量"},
        {"厚み", "縁取りの厚み。0 で文字と同じ"},
        {"ベベル", "縁取りの角を削る量。0 でなし"},
        {"質感", "縁取りの質感"},
        {"発光", "縁取りが光る強さ。100% を超えるとブルームでにじみます"},
        {"厚みの分割数", "縁取りの側面を等間隔の溝で分ける数"},
        {"分割の幅", "分割の溝の幅"},
        {"分割の深さ", "分割の溝の深さ。100% で底まで切ります"},
        {"分割の底の質感", "底まで切った溝の底に見える質感"},
        {"分割の底の色", "底の質感に掛ける色"},
        {"分割の底の高さ", "底まで切ったときの底の面の出っ張り。負なら下げます"},
        {"文字のX", "文字の位置 (横)"},
        {"文字のY", "文字の位置 (縦)"},
        {"文字のZ", "文字の位置 (奥行き)"},
        {"X軸回転", "文字の X 軸の回転"},
        {"Y軸回転", "文字の Y 軸の回転"},
        {"Z軸回転", "文字の Z 軸の回転"},
        {"文字の拡大率", "文字の拡大率"},
    };
    const auto it = helps.find(label);
    return it != helps.end() ? it->second : "ダイアログの同じ名前の項目と同じ値です";
}

// 本体のフォントの一覧 (本体のフォントフォルダの分も含む。ダイアログのフォントの一覧と同じ)。初めて使うときに読む
const std::vector<std::string>& host_font_names() {
    static std::vector<std::string> names;
    static bool loaded = false;
    if (loaded) return names;
    loaded = true;
    EDIT_HANDLE* edit = state().edit;
    if (edit && edit->enum_font_name) {
        edit->enum_font_name(&names, [](void* param, LPCWSTR name) {
            if (name && *name) static_cast<std::vector<std::string>*>(param)->push_back(to_utf8(name));
        });
    }
    return names;
}

const char* item_format(double step) {
    if (step >= 1.0) return "%.0f";
    if (step >= 0.1) return "%.1f";
    if (step >= 0.01) return "%.2f";
    return "%.3f";
}

Vec3 code_to_rgb(int code) {
    return {static_cast<float>((code >> 16) & 0xff) / 255.0f, static_cast<float>((code >> 8) & 0xff) / 255.0f,
            static_cast<float>(code & 0xff) / 255.0f};
}
int rgb_to_code(const float rgb[3]) {
    const auto c = [](float v) { return static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return (c(rgb[0]) << 16) | (c(rgb[1]) << 8) | c(rgb[2]);
}

// エディタで変えた項目の値で、文字の見た目を作り直す (文字アニメ・時間制御のカーブは本体が知らせたまま)
void apply_items_local() {
    TextLook look = text_look_from_values(g.items);
    look.anim = g.look.anim;
    g.look = std::move(look);
    g.request_shapes = true;
    g.view_dirty = true;
}

// 3Dテキストの枠 slot に一覧の質感を割り当てているか (M1-10)
bool text_slot_assigned(int slot) {
    Object* o = eval_object(kTextObjectId);
    const std::string* id = o ? material_slot(*o, slot) : nullptr;
    return id && !id->empty();
}

// 一覧の質感を割り当てたので効かなくなったダイアログの質感の項目か (docs/m1-material-design.md 4.20)。
// 割り当てていない面は前面と同じになるので、前面に割り当てれば文字の質感の項目は全部効かない
bool text_item_replaced(const wchar_t* name) {
    if (!g.has_look || !name) return false;
    const bool front = text_slot_assigned(kSlotFront);
    const std::wstring_view n(name);
    if (n == kItemMaterial || n == kItemMaterialColor) return front;
    const int borders = std::clamp(g.look.border_count, 0, text3d::kMaxBorderLayers);
    if (n == kItemRoughnessScale) {
        // 粗さの倍率は縁取りと、溝の底の質感にも掛かる
        bool all = front;
        for (int i = 0; i < borders && all; ++i) {
            const BorderLook& b = g.look.borders[static_cast<std::size_t>(i)];
            all = text_slot_assigned(kSlotBorder + i) && (b.splits <= 0 || b.split_material < 0);
        }
        return all;
    }
    for (int i = 0; i < borders; ++i) {
        const std::wstring prefix = L"縁取り" + std::to_wstring(i + 1) + L"::";
        if (n.rfind(prefix, 0) != 0) continue;
        const std::wstring_view item = n.substr(prefix.size());
        if (!text_slot_assigned(kSlotBorder + i)) return false;
        // 縁取りの色・発光はグラデーションにも使う (グラデーションは割り当てた質感の上にもかかる)
        const bool gradient = i < text3d::kEffectBorderLayers && g.look.borders[static_cast<std::size_t>(i)].gradient;
        return item == L"質感" || (!gradient && (item == L"色" || item == L"発光(%)"));
    }
    return false;
}

// ダイアログの文字の項目 1 つ。値を変えている間はエディタの中だけで見た目を変え、変え終わったらダイアログへ書く
void item_row(std::size_t i) {
    const TextItemInfo& in = text_item_infos()[i];
    ItemValue& v = g.items.values[i];
    const bool moving = i < g.item_moving.size() && g.item_moving[i];
    std::string help = item_help(in.label);
    if (in.kind == ItemKind::Track && !in.zero_display.empty()) help += "。0 は「" + in.zero_display + "」";
    if (moving) help += "。トラックバーに移動が付いているので、ダイアログで変えます";
    const bool replaced = text_item_replaced(in.name);
    if (replaced) help += "。エディタの質感を使用中なので効きません (「質感」の割り当てを解除すると効きます)";
    ui::prop_row(in.label.c_str(), help.c_str());
    ImGui::PushID(static_cast<int>(i));
    ui::begin_disabled(moving || replaced);
    ui::Edit e;
    switch (in.kind) {
        case ItemKind::Track: {
            float x = static_cast<float>(v.num);
            const float speed = std::clamp(static_cast<float>((in.hi - in.lo) / 2000.0), static_cast<float>(in.step), 1.0f);
            const ui::Num n{speed, static_cast<float>(in.lo), static_cast<float>(in.hi), item_format(in.step),
                            in.unit.empty() ? nullptr : in.unit.c_str()};
            e = ui::drag_number("##v", &x, n, static_cast<float>(in.initial.num));
            if (e.changed) v.num = x;
            break;
        }
        case ItemKind::Check: {
            bool b = v.num != 0.0;
            e = ui::check("##v", &b);
            if (e.changed) v.num = b ? 1.0 : 0.0;
            break;
        }
        case ItemKind::Select: {
            const int cur = static_cast<int>(std::lround(v.num));
            const char* preview = "?";
            for (const SelectChoice& c : in.choices) {
                if (c.value == cur) preview = c.label.c_str();
            }
            if (ui::begin_combo("##v", preview)) {
                for (const SelectChoice& c : in.choices) {
                    if (ui::menu_item(c.label.c_str(), nullptr, c.value == cur) && c.value != cur) {
                        v.num = c.value;
                        e.changed = e.finished = true;
                    }
                }
                ui::end_combo();
            }
            break;
        }
        case ItemKind::Color: {
            const Vec3 c = code_to_rgb(static_cast<int>(std::lround(v.num)));
            const Vec3 r = code_to_rgb(static_cast<int>(std::lround(in.initial.num)));
            float rgb[3] = {c.x, c.y, c.z};
            const float reset[3] = {r.x, r.y, r.z};
            e = ui::color_edit("##v", rgb, reset);
            if (e.changed) v.num = rgb_to_code(rgb);
            break;
        }
        case ItemKind::Font: {
            std::string name = u8(v.str);
            e = ui::search_combo("##v", &name, host_font_names());
            if (e.changed) v.str = from_utf8(name);
            break;
        }
        case ItemKind::Text: {
            std::string text = u8(v.str);
            if (v.str.find(L'\n') != std::wstring::npos) {
                ui::value_text(text.c_str());
                ui::help("複数行の文字はダイアログで変えます");
                break;
            }
            e = ui::text_input("##v", &text);
            if (e.changed) v.str = from_utf8(text);
            break;
        }
        case ItemKind::ColorList: {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%zu 色", v.stops.size());
            ui::value_text(buf);
            ui::help("色と位置はダイアログで変えます");
            break;
        }
        default: break;
    }
    ui::end_disabled();
    ImGui::PopID();
    if (e.changed) {
        g.item_editing = static_cast<int>(i);
        if (in.kind == ItemKind::Font) {
            // 新しいフォントを、形を作る裏のスレッドで使えるように覚えてから形を頼む
            // (本体のフォントフォルダの分もあるので本体から読む。本体を呼ぶのでフレームの外で)
            later([] {
                apply_items_local();
                remember_scene_fonts();
            });
        } else {
            apply_items_local();
        }
    }
    if (e.finished) g.item_pending = static_cast<int>(i);
}

// 変え終わった項目をダイアログへ書く (色を選ぶ窓・一覧が閉じてから。1 回の変更 = 本体の Undo 1 回)
void flush_item_pending() {
    if (g.item_pending < 0 || ImGui::IsAnyItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) return;
    const auto i = static_cast<std::size_t>(g.item_pending);
    g.item_pending = -1;
    later([i] {
        g.item_editing = -1;
        // 確定でシーンデータと同じ操作で書く (エディタの元に戻すの履歴にも積む)
        g.pending_items.push_back(i);
        g.pending_commit = true;
    });
}

// ダイアログのグループごとに項目を並べる。place = true なら「文字の配置」だけ、false ならそれ以外
// (並びは UI_GUIDE の 位置・回転・大きさ → 形 → 質感 → 効果 にするため、配置だけ先に出す)
void draw_text_material_rows();  // 下で定義 (一覧の質感の割り当て。M1-10)

void draw_dialog_items(bool place) {
    const std::vector<TextItemInfo>& infos = text_item_infos();
    if (g.items.values.size() != infos.size()) return;
    bool in_place = false;
    bool open = !place;  // グループの前の項目 (テキスト〜揃え) は「文字」にまとめる
    bool first = true;
    for (std::size_t i = 0; i < infos.size(); ++i) {
        const TextItemInfo& in = infos[i];
        if (in.kind == ItemKind::Group) {
            in_place = in.name && std::wcscmp(in.name, L"文字の配置") == 0;
            open = false;
            if (in.anim || in.label.empty() || in_place != place || text_item_hidden(i, g.items)) continue;
            if (!place) open = ui::section(in.label.c_str(), in.group_open);
            else open = true;
            if (open && !place && in.name && std::wcscmp(in.name, kGroupTextMaterial) == 0) draw_text_material_rows();
            continue;
        }
        if (in.anim || in.name == nullptr || std::wcscmp(in.name, kItemTextEnabled) == 0) continue;
        if (in_place != place) continue;
        if (first) {
            first = false;
            if (!place && open) open = ui::section("文字");
        }
        if (!open || text_item_hidden(i, g.items)) continue;
        item_row(i);
    }
}

// X・Y・Z (キーを打てない)
bool vec3_row(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    float a[3] = {v->x, v->y, v->z};
    const float r[3] = {reset.x, reset.y, reset.z};
    const ui::Edit e = ui::drag_vec3("##v", a, n, r);
    if (e.changed) *v = {a[0], a[1], a[2]};
    ImGui::PopID();
    track(e);
    return e.changed;
}

Body body_of(const Scene& scene, const Object& o, bool scattered);

// 形 (グループは中身全体) の外接直方体 (オブジェクトの座標)。まだ無ければ nullopt。
// 自分の散布の写しは入れない (ピボットを合わせる相手は、元の 1 つ)
std::optional<text3d::Bounds> local_bounds(const std::string& id) {
    const Object* o = find_object(g.shown, id);
    if (!o) return std::nullopt;
    const text3d::Bounds b = body_of(g.shown, *o, false).bounds;
    if (same_vec3(b.min, b.max)) return std::nullopt;
    return b;
}

// 「ピボットを中心へ」「ピボットを底へ」(形の外接直方体から。グループは中身全体)。set に新しいピボットを渡す
void pivot_buttons(const std::string& id, const std::function<void(Vec3)>& set) {
    const std::optional<text3d::Bounds> bounds = local_bounds(id);
    ui::prop_row("##pivot_tools");
    ui::begin_disabled(!bounds);
    if (ui::small_button("ピボットを中心へ", "形 (グループは中身全体) の外接直方体の中心へ (見た目は動かない)") && bounds) {
        set((bounds->min + bounds->max) * 0.5f);
        track(true);
    }
    ImGui::SameLine();
    if (ui::small_button("ピボットを底へ", "形 (グループは中身全体) の底 (Y の一番下) の真ん中へ (見た目は動かない)") && bounds) {
        const text3d::Bounds& b = *bounds;
        set({(b.min.x + b.max.x) * 0.5f, b.max.y, (b.min.z + b.max.z) * 0.5f});
        track(true);
    }
    ui::end_disabled();
}

// 「親」: 選ぶと親と一緒に動く (見た目の場所は変えない。位置・回転・拡大率を親の座標に直す)
void parent_row(const std::string& id) {
    const Object* o = find_object(g.eval, id);
    if (!o) return;
    const Object* p = o->parent.empty() ? nullptr : find_object(g.eval, o->parent);
    ui::prop_row("親", "親と一緒に動きます。位置・回転・拡大率は親の座標になります (変えても見た目の場所は動きません)");
    if (!ui::begin_combo("##parent", p ? object_label(*p) : "なし")) return;
    if (ui::menu_item("なし", "一番上へ", !p) && p) set_parent_later({id}, "");
    for (const TreeRow& row : tree_rows(g.eval)) {  // 開いたときだけ作る
        const Object& c = g.eval.objects[row.index];
        if (!can_set_parent(g.eval, id, c.id)) continue;  // 自分と自分の中 (子・孫) は選べない
        std::string label;
        for (int i = 0; i < row.depth; ++i) label += "　";  // 一覧と同じ字下げ
        label += object_label(c);
        ImGui::PushID(c.id.c_str());
        if (ui::menu_item(label.c_str(), nullptr, p == &c) && p != &c) set_parent_later({id}, c.id);
        ImGui::PopID();
    }
    ui::end_combo();
}

void draw_object_shadow_section(ShadowFlags& f);  // 下で定義 (オブジェクトの影)
void draw_modifier_section(Object& o);            // 下で定義 (モディファイア。S6-5・M2-46)

bool in_boolean(const Object& o);                // 下で定義 (くり抜き・合体の中の形か)
void draw_boolean_operand_section(Object& o);
void draw_kerning_section(const Object& shown);  // 下で定義 (文字ごとのカーニング。M2-10)

void draw_text_inspector() {
    if (!find_object(g.eval, kTextObjectId)) {
        ui::note("3Dテキストはありません (一覧の右クリック → オブジェクトを追加 → 3Dテキスト)");
        return;
    }
    ui::note("ここで変えた値はダイアログにも書きます (Ctrl+Z でも本体の「元に戻す」でも戻せます)。文字アニメはダイアログで変えます。");
    if (!g.has_look) {
        ui::note("本体のプレビューにこのオブジェクトが一度表示されると、ここに文字が出ます。");
        return;
    }
    const Object* text_obj = find_object(g.eval, kTextObjectId);
    const bool locked = text_obj && is_locked(g.eval, *text_obj);
    if (locked) ui::note("ロック中 (一覧でロック解除すると変更できます)");
    if (ui::section("配置")) {
        ui::begin_disabled(locked);
        // ダイアログの「文字の配置」は親の座標 (親を変えると、見た目の場所を保つようダイアログの値も書き換える)
        parent_row(kTextObjectId);
        draw_dialog_items(true);
        ui::end_disabled();
        Object* slot = eval_object(kTextObjectId);
        ui::begin_disabled(locked || !slot);
        if (slot) {
            // ダイアログの位置は前のピボットのまま: 見た目の場所を保つ位置で描き、確定のときにダイアログの位置を書く
            vec3_row("ピボット", "回転・拡大縮小の中心 (文字の座標)。変えても見た目は動きません (ダイアログの位置をずらします)",
                     &slot->transform.pivot, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f});
            pivot_buttons(kTextObjectId, [slot](Vec3 p) { slot->transform.pivot = p; });
        }
        ui::end_disabled();
    }
    ui::begin_disabled(locked);
    draw_dialog_items(false);
    // くり抜き・合体・モディファイア・ライトの影はシーンデータに持つ (ダイアログに項目が無い)
    if (Object* slot = eval_object(kTextObjectId); slot && in_boolean(*slot) && ui::section("くり抜き・合体")) {
        draw_boolean_operand_section(*slot);
    }
    if (Object* slot = eval_object(kTextObjectId); slot && ui::section("モディファイア")) draw_modifier_section(*slot);
    if (const Object* shown = find_object(g.shown, kTextObjectId); shown && ui::section("カーニング")) {
        draw_kerning_section(*shown);
    }
    if (Object* slot = eval_object(kTextObjectId); slot && ui::section("影")) draw_object_shadow_section(slot->shadow);
    ui::end_disabled();
    flush_item_pending();
}

// 本体のカメラ制御との連携の状態
void draw_host_camera_section() {
    if (!g.has_host_time) {
        ui::note("本体がまだこのオブジェクトを描いていません");
        return;
    }
    const ObjectTime& h = g.host_time;
    const bool target = h.camera_mode != static_cast<int>(CAMERA_MODE::OFF);
    if (h.host_camera.valid) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s (画角 %.1f°・傾き %.1f°)",
                      h.host_space ? "3D配置: 本体の 3D 空間に置いています" : "本体のカメラで描いています",
                      static_cast<double>(h.host_camera.fov), std::abs(h.host_camera.roll) < 0.05f ? 0.0 : static_cast<double>(h.host_camera.roll));
        ui::note(buf);
    } else if (h.placement == HostPlacement::Off) {
        ui::note("ダイアログの「3D配置」がオフです");
    } else if (h.placement == HostPlacement::On || h.controlled) {
        ui::warn("3D配置で描けませんでした (理由は本体のログ)");
    } else if (target) {
        ui::note("本体にカメラ制御を置くと、本体の 3D 空間に置きます");
    } else {
        ui::note("カメラ制御の対象でないため、シーンのカメラで描いています");
    }
    ui::begin_disabled(!h.host_camera.valid);
    if (option("本体のカメラで見る",
               h.host_camera.valid ? "視点を本体のカーソルの時間のカメラにします。その間はマウスでカメラを動かせません。オフの間は描画カメラで見ます"
                                   : "本体のカメラ制御と連携していないため使えません",
               &g.view_host_camera)) {
        g.view_dirty = true;
    }
    ui::end_disabled();
    if (!target && h.placement != HostPlacement::Off && (h.host_space || !h.host_camera.valid)) {
        if (h.host_space) ui::warn("カメラ制御の対象でないため、本体のカメラでは動きません");
        if (ui::button("カメラ制御の対象にする")) later([] { set_camera_target(true); });
    } else if (!h.host_space && h.host_camera.valid && h.camera_mode == static_cast<int>(CAMERA_MODE::ON)) {
        ui::warn("このオブジェクトがカメラ制御の対象なので、2 回写されます");
        if (ui::button("カメラ制御から除外")) later([] { set_camera_target(false); });
    }
}

// エディットカメラの値 (シーンの外。描き直すだけで、確定・元に戻すの履歴には積まない)
bool edit_cam_num(const char* label, const char* help, float* v, const ui::Num& n, float reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    const ui::Edit e = ui::drag_number("##v", v, n, reset);
    ImGui::PopID();
    if (e.changed) g.view_dirty = true;
    return e.changed;
}
bool edit_cam_vec3(const char* label, const char* help, Vec3* v, const ui::Num& n, Vec3 reset) {
    ui::prop_row(label, help);
    ImGui::PushID(label);
    float a[3] = {v->x, v->y, v->z};
    const float r[3] = {reset.x, reset.y, reset.z};
    const ui::Edit e = ui::drag_vec3("##v", a, n, r);
    if (e.changed) {
        *v = {a[0], a[1], a[2]};
        g.view_dirty = true;
    }
    ImGui::PopID();
    return e.changed;
}

const char* fov_help() {
    return g.lens_keep_size
               ? "縦に写る範囲の角度。大きくすると広角 (遠近が強い)。注視点の大きさは保ちます (カメラ位置が前後に動きます)"
               : "縦に写る範囲の角度。大きくすると広角。カメラ位置はそのままなので、絵が小さくなります";
}

// 描画カメラを id のカメラにする (シーンの値。元に戻すの履歴に積む)
void set_render_camera(const std::string& id) {
    if (g.eval.active_camera == id) return;
    g.eval.active_camera = id;
    track(true);
}

const char* const kEditCameraLinked = "本体のカメラ制御と連携している間は使えません";

// 一覧の「視点」: 視点のカメラ (エディットカメラ・描画カメラ)、本体のカメラ制御、マウスの操作 (M2-1)
void draw_camera_inspector() {
    static const Camera kDef;
    const bool render_view = viewing_render_camera();
    const bool linked = host_camera_linked();
    ui::note(showing_host_camera() ? "視点: 本体のカメラ (「本体のカメラ制御」で切り替えます)"
             : linked              ? "視点: 描画カメラ (本体には本体のカメラで出ます)"
             : render_view         ? "視点: 描画カメラ (視点の右クリックのメニューで切り替えます)"
                                   : "視点: エディットカメラ (視点の右クリックのメニューで切り替えます)");
    if (ui::section("エディットカメラ")) {
        ui::note(linked ? kEditCameraLinked
                        : "作業用の視点です。シーンには保存せず、本体にも出ません (本体には描画カメラで出ます)");
        ui::begin_disabled(linked);
        Camera& c = g.edit_cam;
        edit_cam_vec3("位置", "エディットカメラの場所", &c.position, {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.position);
        edit_cam_vec3("注視点", "エディットカメラが見ている点。カメラはいつもここを向きます", &c.target,
                      {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.target);
        const float fov_before = c.fov;
        if (edit_cam_num("画角", fov_help(), &c.fov, {0.1f, 1.0f, 170.0f, "%.1f", "°"}, kDef.fov) && g.lens_keep_size) {
            c.position = dolly_zoom_eye(c.position, c.target, fov_before, c.fov);
        }
        edit_cam_num("傾き", "視線のまわりに回します。正で絵が時計回りに回ります", &c.roll, {0.1f, -180.0f, 180.0f, "%.1f", "°"},
                     kDef.roll);
        if (ui::button("正面へ", "位置・注視点・画角・傾きを初めの値に戻します")) {
            c.position = kDef.position;
            c.target = kDef.target;
            c.fov = kDef.fov;
            c.roll = kDef.roll;
            g.view_dirty = true;
        }
        if (ui::button("描画カメラに合わせる", "エディットカメラを描画カメラと同じ場所・向き・画角にします")) reset_edit_camera();
        ui::end_disabled();
        if (ui::button("カメラを追加", kCameraAddHelp)) add_camera_later();
    }
    if (ui::section("描画カメラ")) {
        // 一覧のカメラから選ぶ (本体に出すカメラ)
        std::vector<const Object*> cams;
        for (const Object& o : g.eval.objects) {
            if (o.type == ObjectType::Camera) cams.push_back(&o);
        }
        if (cams.empty()) {
            ui::note("カメラがありません (本体には正面の既定のカメラで出ます)");
            if (ui::button("カメラを追加##render", kCameraAddHelp)) add_camera_later();
        } else {
            const Object* active = active_camera_object(g.eval);
            std::vector<const char*> names;
            int cur = 0;
            for (std::size_t i = 0; i < cams.size(); ++i) {
                names.push_back(cams[i]->name.c_str());
                if (cams[i] == active) cur = static_cast<int>(i);
            }
            ui::prop_row("カメラ", "本体に出すカメラ (一覧のカメラ)。カメラの設定で「描画カメラにする」を押しても変えられます");
            if (ui::combo("##render_camera", &cur, names.data(), static_cast<int>(names.size())).changed) {
                set_render_camera(cams[static_cast<std::size_t>(cur)]->id);
            }
            if (ui::button("カメラの設定", "一覧で描画カメラを選びます (位置・画角・被写界深度など)")) {
                const std::string id = cams[static_cast<std::size_t>(cur)]->id;
                later([id] { select_object(id); });
            }
        }
    }
    if (ui::section("本体のカメラ制御", false)) draw_host_camera_section();
    if (ui::section("詳細", false)) {
        option("大きさを保つ", "画角を変えても、注視点の大きさを保ちます (カメラ位置が前後に動きます。レンズのような動き)",
               &g.lens_keep_size);
        static const char* const kWheelNames[] = {"カメラ位置", "レンズ (画角)"};
        int wheel = g.wheel_lens ? 1 : 0;
        ui::prop_row("ホイール", "視点の上でホイールを回したときの動き。Ctrl を押しながら回すと、もう一方になります");
        if (ui::combo("##wheel", &wheel, kWheelNames, 2).changed) g.wheel_lens = wheel == 1;
        ui::note("視点の上で: 右ドラッグ = 回り込み / 中ドラッグか Shift + 右ドラッグ = 平行移動 / ホイール = 上で選んだ動き (Ctrl で逆)");
    }
}

// カメラのオブジェクト (M2-1): 位置・向き (拡大率は使わない)。
// 「注視点を向ける」がオンなら注視点を向き、オフなら回転で向く (M2-1c。ライトと同じ形)
void draw_camera_place_section(Object& o) {
    static const Camera kDef;
    const std::string& id = o.id;
    vec3_key("位置", "カメラの場所 (親の座標。親が無ければ X 右・Y 下・Z 奥)", &o.transform.position,
             {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.position, id + ".position");
    const bool aiming = o.camera.aim;
    ui::begin_disabled(aiming);
    vec3_key("回転",
             aiming ? "注視点を向けている間は使いません (向きは位置と注視点で決まります)"
                    : "カメラの向き。回転 0 で奥 (+Z) を見ます (X → Y → Z の順に回す角度。視線まわりは傾きで回します)",
             &o.transform.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".rotation");
    ui::end_disabled();
    if (check("注視点を向ける",
              "オンにすると、位置や注視点をキーで動かしても、いつも注視点を向きます。オフにすると回転で向きます "
              "(切り替えた時は今の向きのまま)",
              &o.camera.aim)) {
        // 切り替えた時は今の向きのまま (今の時間の値で、回転か注視点を合わせる)
        const Object* e = find_object(g.eval, o.id);
        const Object& now = e ? *e : o;
        const Vec3 pos = now.transform.position;
        if (o.camera.aim) {
            Object off = now;
            off.camera.aim = false;
            o.camera.target = camera_look_point(off);
        } else {
            const Vec3 dir = now.camera.target - pos;
            if (text3d::length(dir) > 1e-3f) o.transform.rotation = rotation_toward(dir);
        }
    }
    ui::begin_disabled(!aiming);
    vec3_key("注視点",
             aiming ? "カメラが見ている点 (位置と同じ座標)。キーで動かすとカメラも向きを変えます"
                    : "「注視点を向ける」がオンのときに使います (オフの間も、ピントの距離が 0 のときの距離に使います)",
             &o.camera.target, {1.0f, 0.0f, 0.0f, "%.1f"}, kDef.target, id + ".target");
    ui::end_disabled();
    if (ui::button("正面へ", "位置・向き・画角・傾きを初めの値に戻します")) {
        o.transform.position = kDef.position;
        o.transform.rotation = Vec3{0.0f, 0.0f, 0.0f};
        o.camera.target = kDef.target;
        o.camera.fov = kDef.fov;
        o.camera.roll = kDef.roll;
        track(true);
    }
    if (ui::button("エディットカメラから", "このカメラを、今のエディットカメラの場所・向き・画角にします (被写界深度はそのまま)")) {
        Camera w = world_camera(g.eval, o);
        w.position = g.edit_cam.position;
        w.target = g.edit_cam.target;
        w.fov = g.edit_cam.fov;
        w.roll = g.edit_cam.roll;
        set_world_camera(g.eval, o, w);
        track(true);
    }
}

// シーンの幅 / 高さ
float scene_aspect(const Scene& s) {
    return static_cast<float>(std::max(s.settings.width, 1)) / static_cast<float>(std::max(s.settings.height, 1));
}

// カメラのオブジェクト: 画角・傾きと、描画カメラの指定
void draw_camera_lens_section(Object& o) {
    static const Camera kDef;
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    const float fov_before = c.fov;
    bool lens = num_key("画角", fov_help(), &c.fov, {0.1f, 1.0f, 170.0f, "%.1f", "°"}, kDef.fov, id + ".fov");
    const float aspect = scene_aspect(g.eval);
    float mm = focal_length_mm(c.fov, aspect);
    if (num_key("焦点距離", "画角を、35 mm 判のカメラのレンズの長さで表した値 (キーは画角と同じもの)。長いほど望遠になり、絞りで決めるぼけも大きくなります",
                &mm, {0.2f, 1.0f, 2000.0f, "%.1f", "mm"}, focal_length_mm(kDef.fov, aspect), id + ".fov")) {
        c.fov = fov_from_focal_length(mm, aspect);
        lens = true;
    }
    if (lens && g.lens_keep_size) {
        // レンズ: 注視点の大きさを保って、遠近の強さだけ変える (広げると近づいて遠近が強くなる)
        o.transform.position = dolly_zoom_eye(o.transform.position, c.target, fov_before, c.fov);
    }
    num_key("傾き", "視線のまわりに回します。正で絵が時計回りに回ります", &c.roll, {0.1f, -180.0f, 180.0f, "%.1f", "°"},
            kDef.roll, id + ".roll");
    const Object* active = active_camera_object(g.eval);
    if (active && active->id == o.id) {
        ui::note("描画カメラです (本体にはこのカメラで出ます)");
    } else if (ui::button("描画カメラに指定", "本体にこのカメラで出します")) {
        set_render_camera(o.id);
    }
}

// ピントを合わせる相手を選ぶ行: (なし・) 注視点・距離・一覧のオブジェクト (self = カメラ自身は選べない)。変えたら true
bool focus_target_row(const char* label, const char* help, const std::string& self, bool allow_none, FocusTarget* target, std::string* id) {
    const Object* now = *target == FocusTarget::Object ? find_object(g.eval, *id) : nullptr;
    const char* const shown = *target == FocusTarget::None       ? "なし"
                              : *target == FocusTarget::LookAt   ? "注視点"
                              : *target == FocusTarget::Distance ? "距離"
                              : now                              ? object_label(*now)
                                                                 : "(見つかりません)";
    bool changed = false;
    ui::prop_row(label, help);
    ImGui::PushID(label);
    if (ui::begin_combo("##v", shown)) {
        const auto plain = [&](const char* name, FocusTarget t, const char* what) {
            if (ui::menu_item(name, what, *target == t) && *target != t) {
                *target = t;
                changed = true;
            }
        };
        if (allow_none) plain("なし", FocusTarget::None, "ピントを送りません");
        plain("注視点", FocusTarget::LookAt, "カメラが見ている点");
        plain("距離", FocusTarget::Distance, "カメラからの奥行きを数値で決めます");
        ui::menu_separator();
        for (const TreeRow& row : tree_rows(g.eval)) {  // 開いたときだけ作る
            const Object& o = g.eval.objects[row.index];
            if (o.id == self) continue;
            std::string name;
            for (int i = 0; i < row.depth; ++i) name += "　";  // 一覧と同じ字下げ
            name += object_label(o);
            ImGui::PushID(o.id.c_str());
            if (ui::menu_item(name.c_str(), nullptr, now == &o) && now != &o) {
                *target = FocusTarget::Object;
                *id = o.id;
                changed = true;
            }
            ImGui::PopID();
        }
        ui::end_combo();
    }
    ImGui::PopID();
    return changed;
}

// 使えない項目の説明: 理由を先に出す
const char* unless(bool usable, const char* reason, const char* help) { return usable ? help : reason; }

// カメラのオブジェクト: 被写界深度 (どこにピントが合うか。M2-25b)
void draw_camera_focus_section(Object& o) {
    static const DofProps kDef;
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    check("有効", "ピントの合う奥行きから外れた所をぼかします", &c.dof);
    if (c.dof && !viewing_render_camera()) ui::note("視点では、描画カメラで見ているときだけぼけます");
    ui::begin_disabled(!c.dof);
    Camera before = world_camera(g.eval, o);  // 送り・ずらしの前
    before.pull = 0.0f;
    before.focus_offset = 0.0f;
    if (focus_target_row("ピント対象", "ピントを合わせる相手。オブジェクトなら動いても追いかけます (ピボットの奥行き)", id, false, &c.focus_target,
                         &c.focus_object)) {
        // 数値にしたときは、今の時間のピントの所から始める
        if (c.focus_target == FocusTarget::Distance) c.focus = std::round(camera_focus_depth(g.eval, before));
        track(true);
    }
    const bool by_distance = c.focus_target == FocusTarget::Distance;
    ui::begin_disabled(!by_distance);
    num_key("ピントの距離", unless(by_distance, "ピント対象が「距離」のときに使います", "カメラからピントが合う所までの奥行き。0 なら注視点に合わせます"),
            &c.focus, {1.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.focus, id + ".focus");
    ui::end_disabled();
    num_key("ずらし", "合わせた所から、手前 (−) か奥 (+) へずらします", &c.focus_offset, {0.5f, -100000.0f, 100000.0f, "%.0f", "px"},
            kDef.focus_offset, id + ".focus_offset");
    num_key("ピントの幅", "完全に合っている奥行きの幅。この中はぼけません", &c.focus_range, {0.5f, 0.0f, 100000.0f, "%.0f", "px"},
            kDef.focus_range, id + ".focus_range");

    if (focus_target_row("送り先", "ピント送り (フォーカスプル) で、ピントを移す相手", id, true, &c.pull_target, &c.pull_object)) track(true);
    const bool pulls = c.pull_target != FocusTarget::None, to_distance = c.pull_target == FocusTarget::Distance;
    ui::begin_disabled(!to_distance);
    num_key("送り先の距離", unless(to_distance, "送り先が「距離」のときに使います", "カメラから、ピントを移す先までの奥行き"), &c.pull_focus,
            {1.0f, 1.0f, 100000.0f, "%.0f", "px"}, kDef.pull_focus, id + ".pull_focus");
    ui::end_disabled();
    ui::begin_disabled(!pulls);
    num_key("ピント送り", unless(pulls, "「送り先」を選ぶと使えます", "0% でピント対象、100% で送り先に合います。キーで動かします"), &c.pull,
            {0.5f, 0.0f, 100.0f, "%.1f", "%"}, kDef.pull, id + ".pull");
    ui::end_disabled();
    if (c.dof) {
        // 今の時間に、ピントが合って見える範囲 (ぼけの半径が 1 px まで)
        const Camera w = world_camera(g.eval, o);
        const text3d::DofParams p =
            camera_dof_params(w, static_cast<float>(g.eval.settings.width), static_cast<float>(g.eval.settings.height), 1.0f);
        const text3d::DofSharpRange r = text3d::dof_sharp_range(w.focus_depth, p, 1.0f);
        char text[160];
        if (std::isfinite(r.to)) {
            std::snprintf(text, sizeof(text), "ピント: カメラから %.0f px。%.0f〜%.0f px がくっきり見えます", w.focus_depth, r.from, r.to);
        } else {
            std::snprintf(text, sizeof(text), "ピント: カメラから %.0f px。%.0f px より奥がくっきり見えます", w.focus_depth, r.from);
        }
        ui::note(text);
    }
    ui::end_disabled();
}

// カメラのオブジェクト: ぼけの大きさ (ピントから外れた所がどれだけ広がるか。M2-25b)
void draw_camera_blur_section(Object& o) {
    static const DofProps kDef;
    static const char* const kModes[] = {"ぼけの強さ", "絞り"};  // BlurMode の順
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    if (!c.dof) ui::note("被写界深度が無効なので使いません");
    ui::begin_disabled(!c.dof);
    const auto far_radius = [&] {  // 一番奥 (無限に遠い所) のぼけの半径 (出力の px)
        const Camera w = world_camera(g.eval, o);
        return text3d::dof_empty_radius(
            w.focus_depth, camera_dof_params(w, static_cast<float>(g.eval.settings.width), static_cast<float>(g.eval.settings.height), 1.0f));
    };
    const float before = far_radius();
    if (combo_enum("決め方", "絞り = 本物のレンズと同じ決まり方 (ピントから離れるほどゆるやかに増えます)。ぼけの強さ = 半径を直接決めます",
                   &c.blur_mode, kModes, kBlurModeCount) &&
        c.blur_mode == BlurMode::Amount && c.aperture <= 0.0f) {
        c.aperture = std::round(before);  // 0 のままだとぼけが消えるので、今の一番奥のぼけから始める
    }
    const bool lens = c.blur_mode == BlurMode::Lens;
    const char* const kLensOnly = "決め方が「絞り」のときに使います";
    const char* const kAmountOnly = "決め方が「ぼけの強さ」のときに使います";
    ui::begin_disabled(!lens);
    num_key("絞り", unless(lens, kLensOnly, "レンズの F 値。小さいほど大きくぼけます。焦点距離 (「カメラ」) が長いほど、同じ F 値でも大きくぼけます"), &c.f_stop,
            {0.02f, 0.1f, 64.0f, "F%.1f"}, kDef.f_stop, id + ".f_stop");
    num_key("最大ぼけ半径", unless(lens, kLensOnly, "ぼけの半径の上限 (出力の px)。小さいほど軽くなります"), &c.blur_max,
            {0.2f, 0.0f, text3d::kDofMaxBlur, "%.1f", "px"}, kDef.blur_max, id + ".blur_max");
    ui::end_disabled();
    ui::begin_disabled(lens);
    num_key("ぼけの強さ", unless(!lens, kAmountOnly, "一番ぼけた所のぼけの半径 (出力の px)。0 ならぼかしません"), &c.aperture,
            {0.1f, 0.0f, text3d::kDofMaxBlur, "%.1f", "px"}, kDef.aperture, id + ".aperture");
    num_key("ぼけきるまで", unless(!lens, kAmountOnly, "ピントの幅の端から、一番ぼけるまでの奥行き。0 なら幅の外はすぐぼけます"), &c.focus_falloff,
            {1.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.focus_falloff, id + ".focus_falloff");
    ui::end_disabled();
    num_key("手前のぼけ", "ピントより手前のぼけの大きさ (前ボケ)。100% でそのまま、0% なら手前はぼけません", &c.blur_near,
            {0.5f, 0.0f, 400.0f, "%.0f", "%"}, kDef.blur_near, id + ".blur_near");
    if (c.dof) {
        char text[96];
        std::snprintf(text, sizeof(text), "一番奥のぼけの半径: %.1f px", far_radius());
        ui::note(text);
    }
    ui::end_disabled();
}

// カメラのオブジェクト: ぼけの形 (広がった光の形と質感。M2-25c)
void draw_camera_bokeh_section(Object& o) {
    static const DofProps kDef;
    static const char* const kShapes[] = {"円", "多角形"};  // ApertureShape の順
    const std::string& id = o.id;
    CameraProps& c = o.camera;
    if (!c.dof) ui::note("被写界深度が無効なので使いません");
    ui::begin_disabled(!c.dof);
    combo_enum("絞り形状", "ぼけた光の形。強い光や金属の照り返しに、はっきり出ます", &c.aperture_shape, kShapes, kApertureShapeCount);
    const bool polygon = c.aperture_shape == ApertureShape::Polygon;
    const char* const kPolygonOnly = "絞り形状が「多角形」のときに使います";
    ui::begin_disabled(!polygon);
    int_num("羽根の枚数", unless(polygon, kPolygonOnly, "多角形の角の数"), &c.blades, 0.05f, kMinBlades, kMaxBlades, "枚", kDef.blades);
    num_key("羽根の回転", unless(polygon, kPolygonOnly, "多角形の向き。0 で角の 1 つが真上"), &c.blade_rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"},
            kDef.blade_rotation, id + ".blade_rotation");
    num_key("羽根の丸み", unless(polygon, kPolygonOnly, "辺のふくらみ。100% で円になります"), &c.blade_round, {0.5f, 0.0f, 100.0f, "%.0f", "%"},
            kDef.blade_round, id + ".blade_round");
    ui::end_disabled();
    num_key("縦横比", "幅 ÷ 高さ。1 より小さいと縦長 (映画のアナモルフィックレンズ)、大きいと横長", &c.bokeh_aspect, {0.005f, 0.1f, 10.0f, "%.2f", "倍"},
            kDef.bokeh_aspect, id + ".bokeh_aspect");
    num_key("縁の明るさ", "＋ で縁の光る輪、− で中心が明るくやわらかいぼけ", &c.bokeh_rim, {0.5f, -100.0f, 100.0f, "%.0f", "%"},
            kDef.bokeh_rim, id + ".bokeh_rim");
    ui::end_disabled();
}

// ライティング: 露出と、シーンのライトのまとめ (ライトそのものは一覧のオブジェクトで設定する。S4-5)
void draw_lighting_inspector() {
    static const Effects kFx;
    if (ui::section("明るさ")) {
        num_key("露出", "全体の明るさ。1 でそのまま", &g.eval.effects.exposure, {0.01f, 0.0f, 8.0f, "%.2f"},
                kFx.exposure, "effects.exposure");
    }
    if (!ui::section("ライト")) return;
    const LightRig rig = resolve_lights(g.eval);
    if (rig.fallback) {
        ui::note("ライトが無いので、既定のキーライト (左上手前からのディレクショナル) で照らしています。"
                 "ライトを追加すると既定のキーライトは消えます");
    } else {
        char text[96];
        std::snprintf(text, sizeof(text), "照らしているライト: %zu 個%s", rig.lights.size(),
                      rig.ambient.x + rig.ambient.y + rig.ambient.z > 0.0f ? " + 環境光" : "");
        ui::note(text);
        if (rig.sun) ui::note("大気の太陽を含みます (「環境」の「大気」で設定)");
    }
    if (rig.dropped > 0) {
        char text[128];
        std::snprintf(text, sizeof(text), "ライトは %d 個までです (環境光は数えません)。一覧の下の %d 個は照らしません",
                      kMaxLights, rig.dropped);
        ui::warn(text);
    }
    {
        int shadows = 0;
        for (const ShadeLight& l : rig.lights) shadows += l.shadows ? 1 : 0;
        if (shadows > 0) {
            char text[96];
            std::snprintf(text, sizeof(text), "影を落としているライト: %d 個", shadows);
            ui::note(text);
        }
    }
    if (rig.shadow_dropped > 0) {
        char text[160];
        std::snprintf(text, sizeof(text), "影を落とせるライトは %d 個までです。一覧の下の %d 個は影なしで照らします",
                      kMaxShadowLights, rig.shadow_dropped);
        ui::warn(text);
    }
    ui::note("周りの景色の映り込み (HDRI) は「環境」で変えます");
    if (ui::button("ライトを追加")) ui::open_menu("##add_light_menu");
    if (ui::begin_menu("##add_light_menu")) {
        for (int t = 0; t < kLightTypeCount; ++t) {
            const auto type = static_cast<LightType>(t);
            if (ui::menu_item(light_type_label(type), kLightHelp[t], false)) add_light_later(type);
        }
        ui::end_menu();
    }
}

// % で見せる値 (中は割合)
ui::Num percent(float speed, float lo, float hi) { return {speed, lo, hi, "%.1f", "%", 100.0f}; }

// 下で定義 (イージングの一覧・曲線の窓)
const char* ease_label(Ease e);
bool ease_menu_items(Ease& ease, const char* hold_help);
bool has_curve_shape(Ease e);
bool curve_window_button(Ease e);
void open_curve_for_key();
void open_curve_for_anim(const std::string& id);
// 「止める」の説明 (キーと、文字アニメの登場・退場で、切り替わる時間の言い方が違う。M2-57)
constexpr const char* kHoldKeyHelp = "次のキーまで値を変えず、次のキーの時間で切り替える";
constexpr const char* kHoldAnimHelp = "1 つずつ、動き終わる時間まで変えず、そこで一度に切り替える";

// 文字アニメ (エディタ): 登場・退場とディレイを上から順に重ねる。値は ◇ でキーを打てる
const char* text_anim_kind_label(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance: return "登場・退場";
        case TextAnimKind::Arc: return "弧に並べる";
        case TextAnimKind::Wiggle: return "ゆらぎ";
        case TextAnimKind::Wave: return "波";
        case TextAnimKind::Scatter: return "ばらつき";
        case TextAnimKind::Range: return "範囲";
        case TextAnimKind::Typewriter: return "タイプライター";
        case TextAnimKind::Delay: break;
    }
    return "ディレイ";
}

const char* text_anim_kind_help(TextAnimKind kind) {
    switch (kind) {
        case TextAnimKind::Entrance:
            return "始まりから長さの間に、1 文字ずつ「変形した状態 → 元の位置」(登場) か「元の位置 → 変形した状態」(退場) へ動かす";
        case TextAnimKind::Arc: return "文字を 3 次元の弧 (円) に沿って並べる。曲げ・向き・送りにキーを打てる";
        case TextAnimKind::Wiggle: return "文字を 1 つずつばらばらに、なめらかに揺らす。揺れ幅にキーを打って強弱を付けられる";
        case TextAnimKind::Wave: return "揺れが文字の順に伝わる波。揺れ幅・揺れ / 秒・波長にキーを打てる";
        case TextAnimKind::Scatter:
            return "文字ごとにランダムにずらす。幅にキーを打って 0 へ戻すと、ばらばらの所から集まる";
        case TextAnimKind::Range:
            return "始まり〜終わりの文字だけに変形をかける。オフセットにキーを打つと、変形が文字の上を流れる";
        case TextAnimKind::Typewriter: return "始まりから 1 文字ずつ出す (退場なら 1 文字ずつ消す)";
        case TextAnimKind::Delay: break;
    }
    return "位置・回転などにキーを打って作った動きを、1 文字ずつ遅らせて同じように動かす";
}

void draw_text_anim_inspector() {
    static const char* const kUnits[] = {"文字", "文字 (空白を除く)", "単語", "行", "全体"};
    static const char* const kOrders[] = {"先頭から", "末尾から", "ランダム", "中央から", "外側から"};
    static const char* const kDirections[] = {"登場", "退場"};
    static const char* const kRangeShapes[] = {"四角", "上り", "下り", "三角", "丸", "なめらか"};
    // 追加のメニューの並び (出す・消す → 一部だけ → 揺らす → 並べる)
    static const TextAnimKind kKinds[] = {TextAnimKind::Entrance, TextAnimKind::Typewriter, TextAnimKind::Delay,
                                          TextAnimKind::Range,    TextAnimKind::Wave,       TextAnimKind::Wiggle,
                                          TextAnimKind::Scatter,  TextAnimKind::Arc};
    // 種類ごとの初めの値 (右クリックで戻す値)。TextAnimKind の番号の順
    static const std::vector<TextAnimator> kDefs = [] {
        std::vector<TextAnimator> v;
        for (int k = 0; k < kTextAnimKindCount; ++k) v.push_back(make_text_animator(static_cast<TextAnimKind>(k), {}));
        return v;
    }();
    ui::note("文字を 1 文字ずつ動かします。上から順に重ねてかかります (ダイアログの文字アニメはその前)。"
             "値の左の ◇ でキーを打てます。");
    std::vector<TextAnimator>& list = g.eval.text_animators;
    const bool full = static_cast<int>(list.size()) >= kMaxTextAnimators;
    const auto add = [&](TextAnimKind kind) {
        TextAnimator a = make_text_animator(kind, make_unique_id(g.eval, "textanim"));
        if (kind == TextAnimKind::Entrance || kind == TextAnimKind::Typewriter) a.start = static_cast<float>(snap_time(g.time));
        list.push_back(std::move(a));
        track(true);
    };
    ui::begin_disabled(full);
    if (ui::button("文字アニメを追加", full ? "文字アニメはこれ以上追加できません" : "種類を選んで追加します")) ui::open_menu("##add");
    ui::end_disabled();
    if (full) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "文字アニメは %d つまでです", kMaxTextAnimators);
        ui::note(buf);
    }
    if (ui::begin_menu("##add")) {
        for (const TextAnimKind kind : kKinds) {
            if (ui::menu_item(text_anim_kind_label(kind), text_anim_kind_help(kind))) add(kind);
        }
        ui::end_menu();
    }
    if (list.empty()) {
        ui::note("まだありません。「文字アニメを追加」で追加します。");
        return;
    }
    int remove = -1, move_up = -1;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        TextAnimator& a = list[static_cast<std::size_t>(i)];
        const TextAnimator& def = kDefs[static_cast<std::size_t>(std::clamp(static_cast<int>(a.kind), 0, kTextAnimKindCount - 1))];
        ImGui::PushID(a.id.c_str());
        const bool entrance = a.kind == TextAnimKind::Entrance;
        const bool arc = a.kind == TextAnimKind::Arc;
        const bool wiggle = a.kind == TextAnimKind::Wiggle;
        char title[128];
        std::snprintf(title, sizeof(title), "%d. %s%s###head", i + 1, text_anim_kind_label(a.kind), a.enabled ? "" : " (オフ)");
        if (!ui::section(title)) {
            ImGui::PopID();
            continue;
        }
        check("使う", "オフにすると、この文字アニメをかけません", &a.enabled);
        ui::begin_disabled(i == 0);
        if (ui::small_button("上へ")) move_up = i;
        ui::end_disabled();
        ImGui::SameLine();
        ui::begin_disabled(i + 1 >= static_cast<int>(list.size()));
        if (ui::small_button("下へ")) move_up = i + 1;
        ui::end_disabled();
        ImGui::SameLine();
        if (ui::small_button("削除")) remove = i;

        const ui::Num move_num{0.5f, 0.0f, 0.0f, "%.1f"};
        const ui::Num angle_num{0.5f, 0.0f, 0.0f, "%.1f", "°"};
        if (arc) {
            num_key("曲げ", "文字列の幅を何度の弧にするか。0 でまっすぐ、360 で 1 周 (輪)。負で逆へ曲がる", &a.bend,
                    {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.bend, a.id + ".bend");
            num_key("曲げる向き", "0 = 両端が奥へ (円柱の外側)、90 = 下へ (虹の形)、-90 = 上へ、180 = 手前へ", &a.bend_direction,
                    {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.bend_direction, a.id + ".bend_direction");
            num_key("送り", "文字を弧に沿って送る (輪にしたときに回す)", &a.arc_rotate, {0.5f, -36000.0f, 36000.0f, "%.1f", "°"},
                    def.arc_rotate, a.id + ".arc_rotate");
            check("向きを合わせる", "文字の向きを弧に合わせる", &a.arc_align);
            vec3_key("中心", "弧の曲がらない所 (文字列の中心) をずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        if (wiggle) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            int_num("乱数", "揺れ方を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            num_key("揺れ / 秒", "1 秒に何回揺れるか", &a.wiggle_speed, {0.02f, 0.0f, 100.0f, "%.2f"}, def.wiggle_speed,
                    a.id + ".wiggle_speed");
            num_key("そろい具合", "0% で文字ごとにばらばら、100% で全部の文字が同じ揺れ", &a.wiggle_correlation,
                    {0.5f, 0.0f, 100.0f, "%.1f", "%"}, def.wiggle_correlation, a.id + ".wiggle_correlation");
            ui::note("下の値は揺れ幅です (0 の欄は揺れません)");
            vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
            vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
            num_key("拡大率", nullptr, &a.wiggle_scale, {0.5f, 0.0f, 1000.0f, "%.1f", "%"}, def.wiggle_scale,
                    a.id + ".wiggle_scale");
            vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        // 順番 (と、ランダムなら乱数)
        const auto order_row = [&](const char* help) {
            combo_enum("順番", help, &a.order, kOrders, 5);
            if (a.order == text3d::AnimOrder::Random) {
                int_num("乱数", "ランダムの順番を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            }
        };
        if (a.kind == TextAnimKind::Wave) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            order_row("どこから波が伝わるか");
            num_key("揺れ / 秒", "1 秒に何回揺れるか。負で波が逆へ進む", &a.wiggle_speed, {0.02f, -100.0f, 100.0f, "%.2f"},
                    def.wiggle_speed, a.id + ".wiggle_speed");
            num_key("波長", "1 つの波が何単位 (文字・単語など) 分か。0 で全部が同じに揺れる", &a.wave_length,
                    {0.05f, 0.0f, 1000.0f, "%.2f"}, def.wave_length, a.id + ".wave_length");
            ui::note("下の値は揺れ幅です (0 の欄は揺れません)");
            vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
            vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
            num_key("拡大率", nullptr, &a.wiggle_scale, {0.5f, 0.0f, 1000.0f, "%.1f", "%"}, def.wiggle_scale,
                    a.id + ".wiggle_scale");
            vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        if (a.kind == TextAnimKind::Scatter) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            int_num("乱数", "ずらし方を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            ui::note("下の値はばらつきの幅です (0 の欄はずらしません)");
            vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
            vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
            num_key("拡大率", nullptr, &a.wiggle_scale, {0.5f, 0.0f, 1000.0f, "%.1f", "%"}, def.wiggle_scale,
                    a.id + ".wiggle_scale");
            num_key("不透明度", "文字ごとに 100% からこの値まで下げる", &a.scatter_opacity, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                    def.scatter_opacity, a.id + ".scatter_opacity");
            vec3_key("中心", "回転・拡大の中心を、文字の中心からずらす", &a.pivot, move_num, def.pivot, a.id + ".pivot");
            ImGui::PopID();
            continue;
        }
        if (a.kind == TextAnimKind::Typewriter) {
            combo_enum("単位", "1 つとして出すまとまり", &a.unit, kUnits, 5);
            order_row("どこから出すか");
            combo_enum("向き", "登場: 1 つずつ出す。退場: 1 つずつ消す", &a.direction, kDirections, 2);
            num_key("始まり", "1 つ目が出る時間", &a.start, {0.01f, -10000.0f, 10000.0f, "%.2f", "秒"}, def.start,
                    a.id + ".start");
            num_key("速さ", "1 秒に出す文字 (単位) の数", &a.type_speed, {0.1f, 0.0f, 1000.0f, "%.1f", "/秒"}, def.type_speed,
                    a.id + ".type_speed");
            num("フェード", "1 つが出きるまでの時間。0 でぱっと出る", &a.type_fade, {0.005f, 0.0f, 10.0f, "%.2f", "秒"},
                def.type_fade);
            ImGui::PopID();
            continue;
        }
        if (a.kind == TextAnimKind::Range) {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            order_row("並べる順。範囲の 0% がこの順の先頭");
            num_key("始まり", "範囲の始まり。0% = 先頭、100% = 最後", &a.range_start, {0.2f, -1000.0f, 1000.0f, "%.1f", "%"},
                    def.range_start, a.id + ".range_start");
            num_key("終わり", "範囲の終わり", &a.range_end, {0.2f, -1000.0f, 1000.0f, "%.1f", "%"}, def.range_end,
                    a.id + ".range_end");
            num_key("オフセット", "始まりと終わりを一緒にずらす。キーを打つと範囲が文字の上を流れる", &a.range_offset,
                    {0.2f, -1000.0f, 1000.0f, "%.1f", "%"}, def.range_offset, a.id + ".range_offset");
            combo_enum("形", "範囲の中のかかり方。四角は一様、上り・下りは端へ向けて強く、三角・丸・なめらかは真ん中が一番強い",
                       &a.range_shape, kRangeShapes, text3d::kRangeShapeCount);
            ui::note("下の値は範囲の中の変形です");
        } else {
            combo_enum("単位", "1 つとして動かすまとまり", &a.unit, kUnits, 5);
            combo_enum("順番", "どこから動き始めるか", &a.order, kOrders, 5);
            if (a.order == text3d::AnimOrder::Random) {
                int_num("乱数", "ランダムの順番を変える番号", &a.seed, 0.2f, 1, 100000, nullptr, def.seed);
            }
        }
        if (entrance) {
            combo_enum("向き", "登場: 変形した状態から元の位置へ。退場: 元の位置から変形した状態へ", &a.direction, kDirections, 2);
            num_key("始まり", "動き始める時間", &a.start, {0.01f, -10000.0f, 10000.0f, "%.2f", "秒"}, def.start, a.id + ".start");
            num_key("長さ", "全部の文字が動き終わるまでの時間", &a.duration, {0.01f, 0.0f, 10000.0f, "%.2f", "秒"}, def.duration,
                    a.id + ".duration");
            num_key("重なり", "100% で全部同時、0% で前の文字が終わってから次", &a.overlap, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                    def.overlap, a.id + ".overlap");
            ui::prop_row("カーブ", "1 文字ずつのイージング。ダイアログの文字アニメの「カーブ」と同じもの");
            if (ui::begin_combo("##ease", ease_label(a.curve.ease))) {
                const bool c = ease_menu_items(a.curve.ease, kHoldAnimHelp);
                if (c && has_curve_shape(a.curve.ease)) open_curve_for_anim(a.id);
                track(c);
                ui::end_combo();
            }
            if (has_curve_shape(a.curve.ease)) check("反転", "イージングを前後に裏返す", &a.curve.reverse);
            if (curve_window_button(a.curve.ease)) open_curve_for_anim(a.id);
            ui::note(a.direction == text3d::AnimDirection::In ? "下の値は動き始めの状態です (そこから元の位置へ)"
                                                              : "下の値は動き終わりの状態です (元の位置から)");
        } else if (a.kind == TextAnimKind::Delay) {
            num_key("ディレイ", "1 文字ごとの遅れ。2 文字目はこの秒数、3 文字目は 2 倍遅れて同じ動きをする", &a.delay,
                    {0.002f, -10.0f, 10.0f, "%.3f", "秒"}, def.delay, a.id + ".delay");
            ui::note("下の値にキーを打って動きを作ります (1 文字目の動き)");
        }
        vec3_key("位置", nullptr, &a.position, move_num, def.position, a.id + ".position");
        vec3_key("回転", nullptr, &a.rotation, angle_num, def.rotation, a.id + ".rotation");
        num_key("拡大率", nullptr, &a.scale, {0.5f, 0.0f, 10000.0f, "%.1f", "%"}, def.scale, a.id + ".scale");
        num_key("不透明度", nullptr, &a.opacity, {0.5f, 0.0f, 100.0f, "%.1f", "%"}, def.opacity, a.id + ".opacity");
        vec3_key("中心", "回転・拡大の中心を、文字の中心 (単位が「全体」なら文字列の中心) からずらす", &a.pivot, move_num,
                 def.pivot, a.id + ".pivot");
        ImGui::PopID();
    }
    if (move_up > 0) {
        std::swap(list[static_cast<std::size_t>(move_up - 1)], list[static_cast<std::size_t>(move_up)]);
    } else if (remove >= 0) {
        list.erase(list.begin() + remove);
    }
    if (move_up > 0 || remove >= 0) track(true);
}

void draw_effects_inspector() {
    static const Effects kDef;
    Effects& fx = g.eval.effects;
    if (ui::section("ブルーム")) {
        ui::note("明るい所 (発光する縁・強いハイライト) が周りににじみます");
        num_key("強さ##bloom", "0% ならにじみません", &fx.bloom.intensity, percent(0.5f, 0.0f, 1000.0f), kDef.bloom.intensity,
                "effects.bloom.intensity");
        num_key("しきい値##bloom", "これより明るい所だけがにじみます。1 = 白", &fx.bloom.threshold,
                {0.01f, 0.0f, 10.0f, "%.2f"}, kDef.bloom.threshold, "effects.bloom.threshold");
        num_key("広がり##bloom", "にじみが広がる大きさ", &fx.bloom.scatter, percent(0.2f, 0.0f, 100.0f), kDef.bloom.scatter,
                "effects.bloom.scatter");
    }
    if (ui::section("グリント")) {
        ui::note("強いハイライトから星形に伸びる光の筋です");
        num_key("強さ##glint", "0% なら筋は出ません", &fx.glint.intensity, percent(1.0f, 0.0f, 5000.0f), kDef.glint.intensity,
                "effects.glint.intensity");
        num_key("しきい値##glint", "これより明るい所から筋が出ます。1 = 白", &fx.glint.threshold,
                {0.01f, 0.0f, 20.0f, "%.2f"}, kDef.glint.threshold, "effects.glint.threshold");
        int_num("本数", "1 つの光から出る筋の数", &fx.glint.rays, 0.05f, 2, text3d::kMaxGlintRays, "本", kDef.glint.rays);
        num_key("角度", "筋の向き", &fx.glint.angle, {0.5f, -360.0f, 360.0f, "%.1f", "°"}, kDef.glint.angle,
                "effects.glint.angle");
        num_key("長さ", "筋の長さ (画像の高さに対する割合)", &fx.glint.length, percent(0.05f, 0.0f, 50.0f), kDef.glint.length,
                "effects.glint.length");
        num_key("間隔", "筋を出す光どうしの間隔 (画像の高さに対する割合)。0% なら間引かない (明るい所すべてから筋が出る)",
                &fx.glint.spacing, percent(0.05f, 0.0f, 12.0f), kDef.glint.spacing, "effects.glint.spacing");
    }
    if (ui::section("すき間の陰り")) {
        ui::note("文字の付け根や縁取りのすき間など、光が届きにくい所を暗くします");
        num_key("強さ##ao", "0% なら暗くしません", &fx.ao.strength, percent(0.5f, 0.0f, 100.0f), kDef.ao.strength,
                "effects.ao.strength");
        num_key("範囲##ao", "どこまでのすき間を調べるか (シーンの単位。文字の大きさ 200 なら 10〜50 くらい)", &fx.ao.radius,
                {0.5f, 1.0f, 1000.0f, "%.1f"}, kDef.ao.radius, "effects.ao.radius");
    }
}

// 環境の格子 (M1-5b): 用意された景色と、最近使った画像 (HDRI) を小さな絵で選ぶ
constexpr std::size_t kRecentEnvironments = 24;
const wchar_t* const kRecentEnvironmentFile = L"recent_environments.txt";

std::vector<std::string>& recent_environments() {
    if (!g.recent_env_loaded) {
        g.recent_env_loaded = true;
        std::string text;
        if (read_file_bytes(user_file(kRecentEnvironmentFile), text)) g.recent_env = read_recent_files(text, kRecentEnvironments);
    }
    return g.recent_env;
}
void save_recent_environments() {
    const std::wstring path = user_file(kRecentEnvironmentFile);
    if (path.empty() || !write_file_atomic(path, write_recent_files(g.recent_env))) {
        log_warn(L"[scene3d] 最近使った環境の画像の一覧を保存できません");
    }
}
void choose_environment_later() {
    later([] {
        std::vector<std::wstring> chosen;
        if (!choose_open_paths(g.hwnd, L"環境の画像", text3d::win::kImageFileFilter, chosen)) return;
        std::vector<std::string>& recent = recent_environments();
        for (auto it = chosen.rbegin(); it != chosen.rend(); ++it) {
            add_recent_file(recent, u8(*it), kRecentEnvironments);
            g.env_thumbs.forget(*it);
        }
        save_recent_environments();
        g.scene.environment.file = make_asset_path(u8(chosen.front()), project_file());  // プロジェクトからの相対
        g.view_dirty = true;
        g.pending_commit = true;
    });
}

// ---- ユーザーのプリセットの共通の部品 (M2-31。質感・環境マップ) ----
const char* const kUserPresetMark = "自作";  // 一覧の名前の右の印
const char* const kPresetFolderHelp =
    "自作のプリセットの場所 (1 つ 1 フォルダ)。フォルダごと渡せば、ほかの人も画像・モデルのファイルごと使えます。もらったものを入れたら、一覧を開き直すと出ます";

// 自作のプリセットを消せるか (directory: プリセットのフォルダ。空ならファイルを持たない)。ファイルごと消えるので、このシーンが使っている間は消せない
bool preset_deletable(const std::string& directory) {
    return directory.empty() || !scene_uses_directory(g.scene, directory, project_file());
}
const char* preset_delete_help(bool deletable) {
    return deletable ? "プリセットをファイル (画像・モデル) ごとごみ箱へ移します。ほかのプロジェクトで使っていると、見つからなくなります"
                     : "このシーンがプリセットのファイルを使っているため、削除できません";
}
// 保存の結果を知らせる (一緒に写した・見つからなかったファイルの数も)
void show_preset_saved(const PresetSaveResult& r, const std::string& name) {
    if (!r.ok()) {
        g.status = L"プリセットを保存できません: " + from_utf8(r.error);
        log_warn(L"[scene3d] " + g.status);
        return;
    }
    g.status = L"プリセット「" + from_utf8(name) + L"」を保存しました";
    if (r.files > 0) g.status += format(L" (ファイル %d 個)", r.files);
    if (!r.missing.empty()) {
        g.status += format(L"。見つからないファイル %d 個は含まれていません: ", static_cast<int>(r.missing.size())) + from_utf8(r.missing.front());
    }
}
void show_preset_deleted(bool ok, const std::string& name) {
    g.status = L"プリセット「" + from_utf8(name) + (ok ? L"」をごみ箱へ移しました" : L"」を削除できません");
}
void open_preset_folder(const std::wstring& folder) {
    if (folder.empty() || !open_folder(folder)) g.status = L"プリセットのフォルダを開けません";
}
// 格子のマス (左上 at、画像の大きさ image) の名前の所に入力欄を重ねる。名前が決まったら true (g.rename_text)
bool cell_rename_input(ImVec2 at, ImVec2 image) {
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + image.y));
    const ui::Edit e = ui::rename_input("##rename", &g.rename_text, image.x);
    if (e.finished) g.renaming_material.clear();
    ImGui::SetCursorScreenPos(cursor);
    return e.finished;
}

// ---- 環境マップのプリセット (M2-32) ----
const std::string kEnvironmentPresetKey = "e:";  // 名前を変えている印 (g.renaming_material) の先頭

void start_rename_environment(const StoredPreset& p) {
    g.renaming_material = kEnvironmentPresetKey + p.path;
    g.rename_text = p.name;
}
void save_environment_preset_later() {
    later([] {
        Scene s;
        s.environment = g.eval.environment;  // 今の時間の値 (見えているとおり)
        std::string name = kEnvNames[static_cast<int>(s.environment.preset)];
        if (!s.environment.file.empty()) {
            name = asset_file_name(s.environment.file);
            name.resize(std::min(name.size(), name.find_last_of('.')));
        }
        const PresetSaveResult r = g.env_presets.save(name, std::move(s), project_file());
        const StoredPreset* saved = r.ok() ? g.env_presets.find(r.path) : nullptr;
        show_preset_saved(r, saved ? saved->name : name);
        if (saved) start_rename_environment(*saved);  // 環境には名前が無いので、続けて付けられるように
    });
}

// ---- モデルのプリセット (M2-33) ----
void save_model_preset_later(const std::string& id) {
    later([id] {
        const Object* o = find_object(g.eval, id);  // 今の時間の値 (見えているとおり)
        if (!o || o->type != ObjectType::Model) return;
        const std::string name = o->name.empty() ? std::string("モデル") : o->name;
        const PresetSaveResult r = g.model_presets.save(name, model_preset_scene(g.eval, id), project_file());
        const StoredPreset* saved = r.ok() ? g.model_presets.find(r.path) : nullptr;
        show_preset_saved(r, saved ? saved->name : name);
        if (saved) g.sel_model = saved->path;
    });
}
// 一覧のマス (key: preset.json かモデルのファイルの絶対パス) をシーンの at に足して選ぶ
void add_model_item_later(const std::string& key, Vec3 at = {}) {
    later([key, at] {
        if (const StoredPreset* p = g.model_presets.find(key)) {
            const std::vector<std::string> added = add_preset_objects(g.scene, *p, project_file(), at);
            if (added.empty()) {
                g.status = L"プリセットをシーンに追加できません";
                return;
            }
            select_added(added);
        } else {
            const std::string id = add_model(g.scene, make_asset_path(key, project_file()), *load_model(key));
            g.scene.objects.back().transform.position = at;
            select_object(id);
        }
        structure_changed();
    });
}

// 今の環境の画像の絶対パス (見つかった候補。無ければ最初の候補)。画像でなければ空。
// ファイルを探すのは遅いことがある (ネットワークの場所など) ので、同じ画像なら 1 秒に 1 回だけ
std::string current_environment_file(const Environment& e) {
    if (e.file.empty()) return {};
    static AssetPath asked;
    static std::string asked_project, found;
    static double asked_at = -1.0;
    const std::string project = project_file();
    const double now = ImGui::GetTime();
    if (asked_at >= 0.0 && now >= asked_at && now < asked_at + 1.0 && asked == e.file && asked_project == project) return found;
    asked = e.file;
    asked_project = project;
    asked_at = now;
    const std::vector<std::string> candidates = asset_candidates(e.file, project);
    const auto it = std::find_if(candidates.begin(), candidates.end(), [](const std::string& c) { return stat_file(c).has_value(); });
    found = it != candidates.end() ? *it : candidates.empty() ? e.file.path : candidates.front();
    return found;
}

// 背景の画像が画面よりずっと粗い (ぼかし 0 でもぼやける) ときに、理由と要る細かさを知らせる
void draw_backdrop_note() {
    constexpr float kEnough = 2.5f;  // この倍率までの引き伸ばしなら、くっきり見える
    if (g.backdrop_width <= 0) return;
    const float w = static_cast<float>(std::max(g.shown.settings.width, 1)), h = static_cast<float>(std::max(g.shown.settings.height, 1));
    const float full = 2.0f * std::numbers::pi_v<float> * make_frame_camera(active_camera(g.shown), w, h, h).focal_px;  // 画面と同じ細かさになる、1 周の画素の数
    if (static_cast<float>(g.backdrop_width) * kEnough >= full) return;
    char text[160];
    if (g.backdrop_width >= text3d::win::kBackdropWidth) {
        std::snprintf(text, sizeof(text), "画角が狭いため、背景はぼやけます (画像の横は %d px まで使います)", text3d::win::kBackdropWidth);
    } else {
        std::snprintf(text, sizeof(text), "画像の横が %d px のため、背景はぼやけます (この画角では %s以上の画像がおすすめ)", g.backdrop_width,
                      full > 4096.0f * kEnough ? "8K" : full > 2048.0f * kEnough ? "4K" : "2K");
    }
    ui::note(text);
}

// 環境マップのプリセットの 1 マス。押すと環境の全部の値をその値にする (キーはそのまま)
void environment_preset_cell(Environment& e, const StoredPreset& p, ImVec2 image, bool selected) {
    const Environment& x = p.scene.environment;
    const std::string key = kEnvironmentPresetKey + p.path;
    const bool renaming = g.renaming_material == key;
    EnvironmentThumbnails::Thumb thumb;
    if (ImGui::IsRectVisible(ui::thumbnail_cell_size(image))) thumb = g.env_thumbs.get(x, from_utf8(x.file.path));
    const std::string help_text = thumb.error.empty() ? p.name : p.name + "\n" + u8(thumb.error);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ui::thumbnail_cell("##cell", thumb.tex, image, renaming ? "" : p.name.c_str(),
                                            renaming ? nullptr : thumb.error.empty() ? kUserPresetMark : "(読めません)", selected,
                                            help_text.c_str());
    if (pressed && !renaming && !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {  // 右クリックはメニューだけ
        Scene placed;
        placed.environment = x;
        place_preset_assets(placed, project_file());
        e = placed.environment;
        track(true);
    }
    if (ui::begin_item_menu("##menu")) {
        if (ui::command("名前を変更")) start_rename_environment(p);
        if (ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) {
            later([path = p.path] { open_preset_folder(directory_of(from_utf8(path))); });
        }
        ui::menu_separator();
        const bool deletable = preset_deletable(parent_directory(p.path));
        if (ui::command("削除", nullptr, preset_delete_help(deletable), deletable)) {
            later([path = p.path, name = p.name] { show_preset_deleted(g.env_presets.remove(path), name); });
        }
        ui::end_menu();
    }
    if (!renaming) return;
    if (!ImGui::IsRectVisible(at, ImVec2(at.x + 1.0f, at.y + ui::thumbnail_cell_size(image).y))) ImGui::SetScrollHereY();  // 保存した直後
    if (cell_rename_input(at, image) && !g.rename_text.empty() && g.rename_text != p.name) {
        later([path = p.path, name = g.rename_text] {
            if (!g.env_presets.rename(path, name)) g.status = L"プリセットの名前を変えられません";
        });
    }
}

void draw_environment_grid(Environment& e) {
    const std::string current = current_environment_file(e);
    // 出し直したら、フォルダに足したプリセットも出す
    if (g.env_grid_frame != ImGui::GetFrameCount() - 1) g.env_presets.reload();
    g.env_grid_frame = ImGui::GetFrameCount();
    const std::vector<StoredPreset>& presets = g.env_presets.list();
    // 今使っているプリセット: 画像なら同じファイル、用意された景色・大気なら全部の値が同じもの
    const StoredPreset* active = nullptr;
    for (const StoredPreset& p : presets) {
        const Environment& x = p.scene.environment;
        if (x.file.empty() ? current.empty() && x == e : !current.empty() && same_file_path(x.file.path, current)) active = &p;
    }
    // 画像: フォルダにそのまま置いたもの、最近使ったもの (重なりは除く)。今の画像がどこにも無ければ (ほかの PC で作った
    // プロジェクトなど) 先頭に出す
    std::vector<std::string> files = g.env_presets.files();
    const std::size_t in_folder = files.size();
    const auto has_file = [&](const std::string& f) {
        return std::any_of(files.begin(), files.end(), [&](const std::string& x) { return same_file_path(x, f); });
    };
    for (const std::string& f : recent_environments()) {
        if (!has_file(f)) files.push_back(f);
    }
    const bool lone = !current.empty() && !active && !has_file(current);
    if (lone) files.insert(files.begin(), current);

    if (ui::button("画像を選択...", "周りの景色の画像 (.hdr・.exr・.png など) を選んで使います。何枚も選ぶと、全部を下の一覧に足します")) {
        choose_environment_later();
    }
    ui::same_line_button("プリセットとして保存");
    if (ui::button("プリセットとして保存",
                   "今の環境の全部の値 (明るさ・回転・大気・色・背景など) と画像を、自作のプリセットとして保存します (キーは含みません)。"
                   "元の画像を消しても、ほかのプロジェクトでも使えます")) {
        save_environment_preset_later();
    }
    const float gap = ui::px(ui::space::s);
    const float bar = ImGui::GetStyle().ScrollbarSize;
    const float avail = std::max(ImGui::GetContentRegionAvail().x - bar, 1.0f);
    const int columns = std::max(1, static_cast<int>((avail + gap) / (ui::px(ui::kEnvThumbMin) + gap)));
    const float w = std::floor((avail - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    const ImVec2 image(w, std::floor(w * 0.5f));
    const float row = ui::thumbnail_cell_size(image).y + ImGui::GetStyle().ItemSpacing.y;
    const int rows = (text3d::kEnvPresetCount + static_cast<int>(presets.size() + files.size()) + columns - 1) / columns;
    ui::begin_thumbnail_grid("##environments", row * static_cast<float>(std::min(rows, ui::kEnvGridRows)));
    int n = 0;
    const auto next_cell = [&] {
        if (n % columns != 0) ImGui::SameLine(0.0f, gap);
        ImGui::PushID(n++);
    };
    for (int p = 0; p < text3d::kEnvPresetCount; ++p) {
        next_cell();
        const auto preset = static_cast<text3d::EnvPreset>(p);
        const bool selected = current.empty() && !active && e.preset == preset;
        if (ui::thumbnail_cell("##cell", g.env_thumbs.get(preset).tex, image, kEnvNames[p], nullptr, selected) && !selected &&
            !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            e.preset = preset;
            e.file = AssetPath{};
            track(true);
        }
        ImGui::PopID();
    }
    for (const StoredPreset& p : presets) {
        next_cell();
        environment_preset_cell(e, p, image, &p == active);
        ImGui::PopID();
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string& f = files[i];
        next_cell();
        // 見えている分だけ読む (流して見えたときに読み始める)
        EnvironmentThumbnails::Thumb thumb;
        if (ImGui::IsRectVisible(ui::thumbnail_cell_size(image))) thumb = g.env_thumbs.get(from_utf8(f));
        const bool selected = !current.empty() && !active && same_file_path(f, current);
        const std::string name = asset_file_name(AssetPath{f, {}});
        const std::string help_text = thumb.error.empty() ? f : f + "\n" + u8(thumb.error);
        const bool pressed = ui::thumbnail_cell("##cell", thumb.tex, image, name.c_str(), thumb.error.empty() ? nullptr : "(読めません)",
                                                selected, help_text.c_str());
        if (pressed && !selected && !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {  // 右クリックはメニューだけ
            e.file = make_asset_path(f, project_file());
            track(true);
        }
        if (ui::begin_item_menu("##menu")) {
            const std::size_t at = i - (lone ? 1 : 0);  // lone で先頭に足した分をずらす (i = 0 なら大きな数になり、フォルダの外)
            if (at < in_folder && ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) {
                later([f] { open_preset_folder(directory_of(from_utf8(f))); });
            }
            const bool listed = std::any_of(g.recent_env.begin(), g.recent_env.end(), [&](const std::string& r) { return same_file_path(r, f); });
            if (ui::command("一覧から削除", nullptr, listed ? "一覧から外します (ファイルは消しません)" : "一覧にまだ無い画像です", listed)) {
                later([f] {
                    if (remove_recent_file(g.recent_env, f)) save_recent_environments();
                });
            }
            ui::end_menu();
        }
        ImGui::PopID();
    }
    ui::end_thumbnail_grid();
    if (!e.file.empty()) {
        ui::prop_row("画像", "プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)。画像をやめるときは、上の一覧の用意された景色を選びます");
        ui::value_text(e.file.path.c_str());
        const std::wstring error = g.env_thumbs.get(from_utf8(current)).error;
        if (!error.empty()) ui::error((u8(error) + " (用意された景色で描いています)").c_str());
        static const char* const kNames[] = {"1024", "2048", "4096"};
        int index = e.resolution >= 4096 ? 2 : e.resolution >= 2048 ? 1 : 0;
        ui::prop_row("解像度", "画像を何 px の幅で使うか。大きいほど、鏡のような面 (粗さが 0 に近い金属) の映り込みが細かくなります。"
                               "変えたときの読み込みとメモリが増えます (4096 は 1024 の約 16 倍)。"
                               "小さな物や曲がりの強い面では、細かい映り込みがちらつきやすくなります。"
                               "背景に出す景色はこの設定に関係なく、画像のままの細かさ (横 8192 px まで) で描きます");
        const ui::Edit c = ui::combo("##env_resolution", &index, kNames, 3);
        if (c.changed) e.resolution = 1024 << index;
        track(c);
    }
}

// 大気 (M2-22): 太陽と空気から空を計算で作る
void draw_atmosphere_rows(EnvironmentAtmosphere& a) {
    static const EnvironmentAtmosphere kDef;
    const text3d::Atmosphere& def = kDef.sky;
    num_key("太陽の高さ", "地平線からの角度。0° で日の出・日の入り、マイナスで夜になります。左右の向きは上の「回転」で変えます", &a.sky.sun_elevation,
            {0.1f, -90.0f, 90.0f, "%.1f", "°"}, def.sun_elevation, "environment.atmosphere.sun_elevation");
    num_key("太陽の大きさ", "見かけの直径 (本物は約 0.5°)。大きいほど影のふちがぼけます。0 なら太陽を描きません", &a.sky.sun_size,
            {0.02f, 0.0f, 60.0f, "%.2f", "°"}, def.sun_size, "environment.atmosphere.sun_size");
    check("太陽で照らす", "太陽の向きと色で物を照らします。オフなら空の光だけです", &a.sun_light);
    const auto help = [&a](const char* text) { return a.sun_light ? text : "「太陽で照らす」をオンにすると使えます"; };
    ui::begin_disabled(!a.sun_light);
    num_key("太陽の光の強さ", help("物を照らす光だけの強さ (空の明るさは変わりません)"), &a.sun_intensity, percent(0.5f, 0.0f, 1000.0f),
            kDef.sun_intensity, "environment.atmosphere.sun_intensity");
    check("太陽の影", help("太陽の光で影を落とします"), &a.sun_shadows);
    ui::end_disabled();
    num_key("空気の濃さ", "濃いほど空が明るく青くなり、低い太陽が赤くなります", &a.sky.air, percent(0.5f, 0.0f, 1000.0f), def.air,
            "environment.atmosphere.air");
    num_key("もやの濃さ", "濃いほど白くかすみ、太陽のまわりが広く光ります", &a.sky.dust, percent(1.0f, 0.0f, 10000.0f), def.dust,
            "environment.atmosphere.dust");
    num_key("オゾンの濃さ", "濃いほど、日の出・日の入りの空の上の方が青くなります", &a.sky.ozone, percent(0.5f, 0.0f, 1000.0f), def.ozone,
            "environment.atmosphere.ozone");
    srgb_key("地面の色", "地平線より下の色。物の下側への照り返しにもなります", &a.sky.ground, "environment.atmosphere.ground");
}

void draw_environment_inspector() {
    static const Environment kDef;
    Environment& e = g.eval.environment;
    if (!ui::section("環境")) return;
    ui::note("周りの景色からの光と映り込みです");
    draw_environment_grid(e);
    num_key("明るさ", "環境からの光の強さ", &e.intensity, {0.01f, 0.0f, 16.0f, "%.2f"}, kDef.intensity, "environment.intensity");
    num_key("回転", "景色を左右に回します", &e.rotation, {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, kDef.rotation,
            "environment.rotation");
    if (e.uses_atmosphere() && ui::section("大気")) draw_atmosphere_rows(e.atmosphere);
    if (ui::section("詳細##env", false)) {
        text3d::EnvAdjust& a = e.adjust;
        const text3d::EnvAdjust& def = kDef.adjust;
        num_key("映り込みの強さ", "物に映り込む景色だけの強さ (拡散と背景は変わりません)", &a.reflection, percent(0.5f, 0.0f, 1000.0f), def.reflection,
                "environment.reflection");
        num_key("拡散の強さ", "金属でない面を照らす、周りの光だけの強さ (映り込みと背景は変わりません)", &a.diffuse,
                percent(0.5f, 0.0f, 1000.0f), def.diffuse, "environment.diffuse");
        srgb_key("色", "景色に掛ける色。白で元のまま", &a.tint, "environment.color");
        num_key("彩度", "0% で白黒になります", &a.saturation, percent(0.5f, 0.0f, 300.0f), def.saturation, "environment.saturation");
        num_key("コントラスト", "景色の平均の明るさを中心に、明暗の差を変えます", &a.contrast, percent(0.5f, 0.0f, 300.0f), def.contrast,
                "environment.contrast");
        num_key("傾き X", "景色を前後に傾けます (回転より先に掛かります)", &a.tilt_x, {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.tilt_x,
                "environment.tilt_x");
        num_key("傾き Z", "景色を左右に傾けます (回転より先に掛かります)", &a.tilt_z, {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.tilt_z,
                "environment.tilt_z");
    }
    if (!ui::section("背景")) return;
    EnvironmentBackground& bg = e.background;
    check("背景に出す", "周りの景色を物の後ろに描きます。本体の画像は全面が埋まります (「3D配置」で本体の 3D 空間に置いている間は出ません)", &bg.show);
    if (bg.show) draw_backdrop_note();
    const auto help = [&bg](const char* text) { return bg.show ? text : "「背景に出す」をオンにすると使えます"; };
    ui::begin_disabled(!bg.show);
    num_key("ぼかし##bg", help("背景の景色だけをぼかします (映り込みは変わりません)"), &bg.blur, percent(0.5f, 0.0f, 100.0f),
            kDef.background.blur, "environment.background.blur");
    num_key("明るさ##bg", help("背景の景色だけの明るさ。100% で映り込みと同じ明るさ"), &bg.brightness, percent(0.5f, 0.0f, 1000.0f),
            kDef.background.brightness, "environment.background.brightness");
    num_key("不透明度##bg", help("下げると、下のレイヤーが透けて見えます"), &bg.opacity, percent(0.5f, 0.0f, 100.0f),
            kDef.background.opacity, "environment.background.opacity");
    ui::end_disabled();
}

// 霧と光の筋 (M2-54。docs/m2-volume.md)
void draw_fog_inspector() {
    static const Fog kDef;
    Fog& f = g.eval.fog;
    if (!ui::section("霧")) return;
    check("霧を出す", "シーン全体に霧を掛けます。ライトの光が物で切れた所は、光の筋になります。細かさは「設定」の品質の「霧・煙・雲」で選びます", &f.enabled);
    const auto help = [&f](const char* text) { return unless(f.enabled, "「霧を出す」をオンにすると使えます", text); };
    ui::begin_disabled(!f.enabled);
    const ui::Num rate{0.5f, 0.0f, 1000.0f, "%.0f", "%"};
    srgb_key("色", help("霧の粒の色。照らす光の色に掛かります"), &f.color, "fog.color");
    num_key("濃さ", help("1000px 先の物が隠れる割合"), &f.density, {0.2f, 0.0f, 100.0f, "%.1f", "%"}, kDef.density, "fog.density");
    num_key("始まりの距離", help("視点からこの距離までは霧が出ません"), &f.start, {5.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.start, "fog.start");
    num_key("終わりの距離", help("これより遠くには霧がありません。短いほど、光の筋が細かくなります"), &f.range, {10.0f, 1.0f, 100000.0f, "%.0f", "px"}, kDef.range,
            "fog.range");
    ui::end_disabled();
    if (ui::section("高さ##fog")) {
        ui::begin_disabled(!f.enabled);
        num_key("薄くなる高さ", help("「基準の高さ」からこれだけ上がると、ほとんど消えます。0 でどの高さも同じ濃さ"), &f.height_fade,
                {2.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.height_fade, "fog.height_fade");
        const bool layered = f.height_fade > 0.0f;
        ui::begin_disabled(!layered);
        num_key("基準の高さ", help(unless(layered, "「薄くなる高さ」が 0 より大きいときに使います", "この高さ (Y) より上ほど薄くなります。床の Y に合わせると、床にたまる霧になります")),
                &f.height_base, {1.0f, 0.0f, 0.0f, "%.0f", "px"}, kDef.height_base, "fog.height_base");
        ui::end_disabled();
        ui::end_disabled();
    }
    if (ui::section("ムラ##fog")) {
        ui::begin_disabled(!f.enabled);
        num_key("強さ##mottle", help("濃い所と薄い所を作ります。0% で一様な霧。上げるほど描くのが重くなります"), &f.noise, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.noise,
                "fog.noise");
        const bool mottled = f.noise > 0.0f;
        const auto mottle_help = [&](const char* text) { return help(unless(mottled, "ムラの「強さ」が 0% より大きいときに使います", text)); };
        ui::begin_disabled(!mottled);
        num_key("大きさ##mottle", mottle_help("濃い所のまとまりの大きさ"), &f.noise_size, {2.0f, 10.0f, 100000.0f, "%.0f", "px"}, kDef.noise_size, "fog.noise_size");
        vec3_key("流れ", mottle_help("ムラが動く向きと、1 秒に進む距離 (px/秒)"), &f.noise_speed, {0.5f, 0.0f, 0.0f, "%.0f"}, kDef.noise_speed, "fog.noise_speed");
        num_key("変化", mottle_help("その場で形が変わる速さ。360° で元の形に戻ります"), &f.noise_change, {0.2f, -3600.0f, 3600.0f, "%.0f", "°/秒"}, kDef.noise_change,
                "fog.noise_change");
        ui::end_disabled();
        ui::end_disabled();
    }
    if (ui::section("光##fog")) {
        ui::begin_disabled(!f.enabled);
        num_key("ライトの光", help("ライトが霧を照らす強さ。光の筋の明るさになります。ライトごとの強さは、ライトの設定の「光の筋」で変えます"), &f.light, rate, kDef.light, "fog.light");
        num_key("向きの偏り", help("＋ ほど、光源の方を見たときに霧が明るくなります。0% でどの向きから見ても同じ"), &f.anisotropy, {0.5f, -95.0f, 95.0f, "%.0f", "%"},
                kDef.anisotropy, "fog.anisotropy");
        num_key("周りの光", help("環境と環境光が霧を照らす強さ"), &f.ambient, rate, kDef.ambient, "fog.ambient");
        num_key("発光", help("光がなくても、霧の「色」で光らせる強さ"), &f.glow, rate, kDef.glow, "fog.glow");
        ui::end_disabled();
    }
}

void stop_playback();

void draw_settings_inspector() {
    static const Settings kDef;
    Settings& s = g.eval.settings;
    if (ui::section("大きさと時間")) {
        int size[2] = {s.width, s.height};
        const int size_def[2] = {kDef.width, kDef.height};
        ui::prop_row("大きさ", "出力する画像の幅と高さ");
        const ui::Edit c = ui::drag_int2("##size", size, 1.0f, 16, text3d::win::kMaxTextureSize, "px", size_def);
        if (c.changed) {
            s.width = size[0];
            s.height = size[1];
        }
        track(c);
        float fps = static_cast<float>(s.fps);
        if (num("フレームレート", "1 秒あたりのフレーム (コマ) の数", &fps, {0.1f, 1.0f, 240.0f, "%.2f", "fps"},
                static_cast<float>(kDef.fps))) {
            s.fps = fps;
        }
        float dur = static_cast<float>(s.duration);
        if (num("長さ", "シーンの長さ。再生はこの長さで先頭に戻ります", &dur, {0.05f, 0.0f, 3600.0f, "%.2f", "秒"},
                static_cast<float>(kDef.duration))) {
            s.duration = dur;
        }
        if (ui::button("本体のシーンに同期", "大きさとフレームレートを本体のシーンと同じにします")) {
            const Settings h = host_settings();
            s.width = h.width;
            s.height = h.height;
            s.fps = h.fps;
            track(true);
        }
    }
    static const char* const kMsaaNames[] = {"なし", "2倍", "4倍", "8倍"};
    static const int kMsaaValues[] = {1, 2, 4, 8};
    static const char* const kSsaaNames[] = {"なし", "2×2", "3×3"};
    // rays: レイトレーシングを選べるか (出力だけ。M2-34)
    const auto quality = [](RenderQuality& q, bool rays) {
        if (rays) {
            static const char* const kRayNames[] = {"なし", "16回", "32回", "64回", "128回", "256回"};  // なし + kRayPassCounts の順
            constexpr auto& kPasses = text3d::kRayPassCounts;
            static_assert(std::size(kRayNames) == kPasses.size() + 1);
            const auto passes_of = [](int i) { return i == 0 ? 0 : text3d::kRayPassCounts[static_cast<std::size_t>(i - 1)]; };
            int at = 0;
            while (at < static_cast<int>(kPasses.size()) && passes_of(at) < q.ray_passes) ++at;
            ui::prop_row("レイトレース",
                         "光線を追って描きます (試作)。物どうしの映り込み、ガラスの屈折、光の回り込みが本物に近くなります。\n"
                         "回数が多いほど粒が減り、その分だけ重くなります");
            const ui::Edit r = ui::combo("##ray_passes", &at, kRayNames, static_cast<int>(std::size(kRayNames)));
            if (r.changed) {
                q.ray_passes = passes_of(at);
                if (at > 0) text3d::win::warm_up_ray_shaders();  // 初めて描くときに待たないように
            }
            track(r);
            if (q.ray_passes > 0) ui::note("エディタの視点には出ません。出力か、ダイアログの「品質」を「常に本番」にすると出ます");
        }
        // レイトレースは縁・影・ぼけも光線で描くので、下の設定は使わない
        const bool raster = !rays || q.ray_passes <= 0;
        const char* const kRasterOnly = "レイトレースが「なし」のときに使います";
        ui::begin_disabled(!raster);
        int idx = 0;
        for (int i = 0; i < 4; ++i) {
            if (kMsaaValues[i] == q.msaa) idx = i;
        }
        ui::prop_row("アンチエイリアス", unless(raster, kRasterOnly, "縁のギザギザを減らします。倍率を上げると重くなります"));
        const ui::Edit a = ui::combo("##msaa", &idx, kMsaaNames, 4);
        if (a.changed) q.msaa = kMsaaValues[idx];
        track(a);
        int ss = std::clamp(q.ssaa, 1, 3) - 1;
        ui::prop_row("高品質の縮小", unless(raster, kRasterOnly, "大きく描いてから縮小して、細かい所をきれいにします。とても重くなります"));
        const ui::Edit b = ui::combo("##ssaa", &ss, kSsaaNames, 3);
        if (b.changed) q.ssaa = ss + 1;
        track(b);
        static const char* const kShadowNames[] = {"1024", "2048", "4096"};
        int sm = q.shadow_map <= 1024 ? 0 : (q.shadow_map <= 2048 ? 1 : 2);
        ui::prop_row("影の解像度", unless(raster, kRasterOnly, "ライトの影の細かさ (px)。上げると縁がきれいになり、GPU のメモリを多く使います"));
        const ui::Edit c = ui::combo("##shadow_map", &sm, kShadowNames, 3);
        if (c.changed) q.shadow_map = 1024 << sm;
        track(c);
        static const char* const kCrystalNames[] = {"軽い", "標準", "高品質"};  // CrystalQuality の順
        combo_enum("クリスタル",
                   unless(raster, kRasterOnly,
                   "クリスタルやガラスなど、光が通る質感の描き方。「軽い」は表面だけから計算します。\n"
                   "「標準」は中の屈折と反射をたどり、奥の面や後ろの物が曲がって見えます。\n"
                   "「高品質」はさらに細かくたどり、分散の虹も出します。画面に大きく写るほど重くなるので、出力向きです。\n"
                   "エディタで動かしている間は、軽く描きます"),
                   &q.crystal, kCrystalNames, kCrystalQualityCount);
        static const char* const kReflectionNames[] = {"なし", "標準", "高品質"};  // ReflectionQuality の順
        combo_enum("映り込み",
                   unless(raster, kRasterOnly,
                   "金属やつやのある面に、ほかのオブジェクトを映します。「なし」は周りの環境だけが映ります。\n"
                   "「高品質」は映った縁がなめらかになり、映った金属の中にもほかのオブジェクトが映ります。\n"
                   "エディタで動かしている間は、軽く描きます"),
                   &q.reflection, kReflectionNames, kReflectionQualityCount);
        static const char* const kFogNames[] = {"軽い", "標準", "高品質"};  // FogQuality の順
        static_assert(std::size(kFogNames) == kFogQualityCount);
        ui::end_disabled();  // 霧・煙・雲はレイトレースでも使う
        combo_enum("霧・煙・雲",
                   "霧と光の筋、煙・雲の細かさ。上げるほど光の筋の縁や煙の輪郭がくっきりし、GPU のメモリを多く使います。\n"
                   "どれも出していないシーンでは、どれを選んでも重さは同じです。エディタで動かしている間は「軽い」で描きます",
                   &q.fog, kFogNames, kFogQualityCount);
        ui::begin_disabled(!raster);
        static const char* const kDofNames[] = {"軽い", "標準", "高品質"};  // DofQuality の順
        combo_enum("被写界深度",
                   unless(raster, kRasterOnly,
                   "ぼけの描き方。「軽い」は約半分の重さで、大きくぼけた光に輪の模様が少し出ます。\n"
                   "「高品質」はレンズの位置をずらして何十回も描いて平均します。手前のぼけの裏や、重なった物の縁が正しくなります。\n"
                   "描く回数だけ重くなるので、出力向きです。エディタで動かしている間は「標準」で描きます (縁もなめらかになるので、アンチエイリアスと高品質の縮小は使いません)"),
                   &q.dof, kDofNames, kDofQualityCount);
        if (q.dof == DofQuality::High) {
            static const char* const kViewNames[] = {"19回", "37回", "61回", "91回"};  // kDofLensViewCounts の順
            constexpr auto& kViews = text3d::kDofLensViewCounts;
            static_assert(std::size(kViewNames) == kViews.size());
            int at = 0;
            while (at + 1 < static_cast<int>(kViews.size()) && kViews[static_cast<std::size_t>(at)] < q.dof_views) ++at;
            ui::prop_row("描く回数", "多いほどなめらかで、重くなります。大きくぼかすときは増やします");
            const ui::Edit d = ui::combo("##dof_views", &at, kViewNames, static_cast<int>(kViews.size()));
            if (d.changed) q.dof_views = kViews[static_cast<std::size_t>(at)];
            track(d);
        }
        ui::end_disabled();
    };
    if (ui::section("プレビューの品質", false)) {
        ImGui::PushID("preview");
        quality(g.eval.render.preview, false);
        ImGui::PopID();
    }
    if (ui::section("出力の品質", false)) {
        ImGui::PushID("final");
        quality(g.eval.render.final, true);
        ImGui::PopID();
    }
    if (draw_perf_section([hwnd = g.hwnd] { InvalidateRect(hwnd, nullptr, FALSE); })) stop_playback();
}

//---------------------------------------------------------------------
//	プロパティの名前 (タイムライン・コントロールの一覧に出す)
//---------------------------------------------------------------------
const char* const kEaseNames[] = {
    "直線", "止める", "加速", "減速", "加減速", "加速 (強)", "減速 (強)", "加減速 (強)",
    "加速 (なめらか)", "減速 (なめらか)", "加減速 (なめらか)", "少し戻ってから進む", "行き過ぎて戻る",
    "戻って行き過ぎる", "ベジェ曲線", "Elastic", "Bounce",
};
static_assert(std::size(kEaseNames) == static_cast<std::size_t>(Ease::Count), "Ease と合わせる");
// 選べるイージング (12/10 ゆむさん指定の 5 つと順番)。加速・減速は本体の移動と同じ 2 乗。
// ほかの種類は読み込んだキーにあれば名前を出して残す (データとしては今までどおり使える)
// 12/11 要望で Elastic・Bounce を追加 (グラフで形を変えられる)。12/27 指示書 01 で「止める」を最後に追加 (M2-57)
constexpr Ease kEaseMenu[] = {Ease::Linear, Ease::Bezier,  Ease::Elastic,   Ease::Bounce,
                              Ease::InQuad, Ease::OutQuad, Ease::InOutQuad, Ease::Hold};
const char* ease_label(Ease e) {
    const int i = static_cast<int>(e);
    return i >= 0 && i < static_cast<int>(Ease::Count) ? kEaseNames[i] : "?";
}
// イージングを選ぶ一覧。選んだら true。hold_help: 「止める」の説明 (kHoldKeyHelp か kHoldAnimHelp)
bool ease_menu_items(Ease& ease, const char* hold_help) {
    bool changed = false;
    for (const Ease e : kEaseMenu) {
        if (ui::menu_item(ease_label(e), e == Ease::Hold ? hold_help : nullptr, ease == e) && ease != e) {
            ease = e;
            changed = true;
        }
    }
    return changed;
}
const char* const kAxisNames[] = {"X", "Y", "Z"};

// 変形の値の名前 (右の設定と同じ)
std::string deform_value_label(DeformType type, const std::string& field) {
    if (field == "amount") {
        if (type == DeformType::Taper) return "強さ";
        if (type == DeformType::Wave) return "振幅";
        if (type == DeformType::Noise) return "強さ";
        return "角度";
    }
    if (type == DeformType::Noise) {
        if (field == "wavelength") return "大きさ";
        if (field == "phase") return "変化";
        if (field == "axes") return "軸ごとの強さ";
        if (field == "offset") return "ずらし";
    }
    if (type == DeformType::Scatter) {
        if (field == "size") return "範囲";
        if (field == "count") return "数";
        if (field == "density") return "密度";
        if (field == "spacing") return "間隔";
        if (field == "rotation") return "回転";
        if (field == "rotation_random") return "ランダム回転";
        if (field == "scale_min") return "最小の拡大率";
        if (field == "scale_max") return "最大の拡大率";
        if (field == "slope") return "傾きの上限";
        if (field == "align") return "面に沿わせる";
        if (field == "lift") return "面からの高さ";
    }
    if (field == "direction") return "向き";
    if (field == "base") return "基点";
    if (field == "wavelength") return "波長";
    if (field == "phase") return "位相";
    return field;
}

// 値の名前を「持ち主」(オブジェクト・環境・効果など) と「値」に分ける
// 文字の番号の名前 (M2-10): 「3 文字目「C」」。text は制御文字を除いた文字列 (UTF-8)
std::string letter_label(const std::string& text, int index) {
    const std::u32string t = utf8_to_utf32(text);
    std::string out = std::to_string(index + 1) + " 文字目";
    if (index < 0 || static_cast<std::size_t>(index) >= t.size()) return out;
    const char32_t c = t[static_cast<std::size_t>(index)];
    if (c == U' ' || c == U'\u3000' || c == U'\t') return out + " (空白)";
    if (c == U'\n' || c == U'\r') return out + " (改行)";
    return out + "「" + kerning_text(std::u32string_view(&c, 1)) + "」";
}

void property_label_parts(const Scene& s, const std::string& target, std::string& who_out, std::string& what_out) {
    const std::size_t dot = target.find('.');
    if (dot == std::string::npos) {
        who_out.clear();
        what_out = target;
        return;
    }
    const std::string id = target.substr(0, dot);
    const std::string name = target.substr(dot + 1);
    struct Name {
        const char* key;
        const char* label;
    };
    static const Name kNames[] = {
        {"position", "位置"}, {"target", "注視点"}, {"fov", "画角"}, {"roll", "傾き"}, {"focus", "ピントの距離"}, {"aperture", "ぼけの強さ"},
        {"color", "色"}, {"direction", "向き"}, {"intensity", "強さ"}, {"cone", "広がり"}, {"rotation", "回転"},
        {"light.color", "色"}, {"light.intensity", "強さ"}, {"light.cone", "コーン角"}, {"light.feather", "フェザー"},
        {"light.target", "注視点"}, {"light.width", "幅"}, {"light.height", "高さ"}, {"light.radius", "半径"}, {"light.falloff_distance", "減衰の距離"},
        {"light.shadow_darkness", "影の暗さ"}, {"light.shadow_diffusion", "影の拡散"},
        {"light.caustics", "集光模様"}, {"light.fog", "光の筋"},
        // 煙・雲 (M2-55)
        {"volume.size", "範囲の大きさ"}, {"volume.edge", "縁のぼかし"}, {"volume.color", "色"}, {"volume.density", "濃さ"},
        {"volume.noise", "ムラの強さ"}, {"volume.noise_size", "ムラの大きさ"}, {"volume.puff", "もこもこ"},
        {"volume.noise_speed", "ムラの流れ"}, {"volume.noise_change", "ムラの変化"}, {"volume.light", "ライトの光"},
        {"volume.anisotropy", "向きの偏り"}, {"volume.ambient", "周りの光"}, {"volume.shadow", "自分の影"},
        {"volume.glow_color", "発光の色"}, {"volume.glow", "発光"},
        // 浮遊物 (M2-56)
        {"motes.size", "範囲の大きさ"}, {"motes.edge", "縁のぼかし"}, {"motes.count", "数"}, {"motes.mote_size", "粒の大きさ"},
        {"motes.size_random", "大きさのばらつき"}, {"motes.color", "色"}, {"motes.opacity", "不透明度"}, {"motes.soft", "粒のぼかし"},
        {"motes.flow", "流れ"}, {"motes.flow_random", "流れのばらつき"}, {"motes.sway", "ゆらぎ"}, {"motes.sway_speed", "ゆらぎの速さ"},
        {"motes.twinkle", "またたき"}, {"motes.twinkle_speed", "またたきの速さ"}, {"motes.light", "ライトの光"},
        {"motes.anisotropy", "向きの偏り"}, {"motes.ambient", "周りの光"}, {"motes.glow_color", "発光の色"}, {"motes.glow", "発光"},
        {"scale", "拡大率"}, {"base_color", "色"}, {"emission", "発光"}, {"metallic", "金属感"},
        {"roughness", "粗さ"}, {"exposure", "露出"}, {"bloom.intensity", "ブルームの強さ"},
        {"bloom.threshold", "ブルームのしきい値"}, {"bloom.scatter", "ブルームの広がり"},
        {"glint.intensity", "グリントの強さ"}, {"glint.threshold", "グリントのしきい値"},
        {"glint.angle", "グリントの角度"}, {"glint.length", "グリントの長さ"}, {"glint.spacing", "グリントの間隔"},
        {"ao.strength", "陰りの強さ"}, {"ao.radius", "陰りの範囲"},
        {"focus_range", "ピントの幅"}, {"focus_falloff", "ぼけきるまで"}, {"focus_offset", "ピントのずらし"}, {"pull", "ピント送り"},
        {"pull_focus", "送り先の距離"}, {"f_stop", "絞り"}, {"blur_max", "最大ぼけ半径"}, {"blur_near", "手前のぼけ"},
        {"blade_rotation", "羽根の回転"}, {"blade_round", "羽根の丸み"}, {"bokeh_aspect", "縦横比"}, {"bokeh_rim", "縁の明るさ"},
        {"text.size", "サイズ"}, {"text.depth", "奥行き"}, {"text.letter_spacing", "字間"},
        {"text.line_spacing", "行間"}, {"bevel.width", "ベベルの幅"}, {"bevel.depth", "ベベルの深さ"},
        {"opacity", "不透明度"}, {"pivot", "中心"}, {"delay", "ディレイ"}, {"start", "始まり"}, {"duration", "長さ"},
        {"overlap", "重なり"}, {"bend", "曲げ"}, {"bend_direction", "曲げる向き"}, {"arc_rotate", "送り"},
        {"shape.size", "大きさ"}, {"shape.roundness", "角の丸み"}, {"model.depth", "奥行き"},
        {"shape.gem.table", "テーブル"}, {"shape.gem.crown", "クラウンの高さ"}, {"shape.gem.girdle", "ガードルの厚み"},
        {"shape.quartz.tip", "先の長さ"}, {"shape.quartz.irregular", "不揃い"}, {"shape.quartz.spread", "広がり"},
        {"wiggle_speed", "揺れ / 秒"}, {"wiggle_correlation", "そろい具合"}, {"wiggle_scale", "拡大率の揺れ"},
        {"wave_length", "波長"}, {"scatter_opacity", "不透明度のばらつき"}, {"range_start", "始まり"},
        {"range_end", "終わり"}, {"range_offset", "オフセット"}, {"type_speed", "速さ"},
        {"sweep.start", "始め"}, {"sweep.end", "終わり"}, {"sweep.twist", "ねじり"}, {"sweep.scale", "終わりの大きさ"},
        {"sweep.radius", "半径"}, {"sweep.depth", "奥行き"}, {"sweep.turns", "巻き数"},
        {"sweep.coil_start", "始めの半径"}, {"sweep.coil_start_range", "始めの長さ"},
        {"sweep.coil_end", "終わりの半径"}, {"sweep.coil_end_range", "終わりの長さ"},
        // 質感 (版 5)
        {"specular", "スペキュラー"}, {"ior", "屈折率"}, {"transmission", "透過"}, {"refraction", "屈折"},
        {"dispersion", "分散"}, {"thickness", "厚み"}, {"see_through", "透けて見える割合"},
        {"emission_strength", "発光の強さ"}, {"emission_edge", "フレネル"}, {"normal_scale", "法線の強さ"}, {"height_scale", "高さの強さ"}, {"occlusion", "AO"},
        {"iridescence", "虹色"}, {"film_thickness", "膜の厚さ"}, {"alpha_cutoff", "切り抜きのしきい値"},
        // 質感のシェーダーの種類 (M2-26)
        {"toon.border", "トゥーンのしきい値"}, {"toon.softness", "トゥーンのぼかし"}, {"toon.highlight", "トゥーンのハイライト"},
        {"toon.shadow_color", "トゥーンの影の色"}, {"fresnel.color", "輪郭の色"}, {"fresnel.brightness", "輪郭の明るさ"},
        {"fresnel.strength", "輪郭の強さ"}, {"fresnel.power", "輪郭の鋭さ"}, {"velvet.color", "毛足の色"},
        {"velvet.strength", "毛足の強さ"}, {"velvet.roughness", "毛足の粗さ"},
        {"clearcoat.color", "コートの色"}, {"clearcoat.strength", "コートの強さ"}, {"clearcoat.roughness", "コートの粗さ"},
        {"hairline.anisotropy", "筋の異方性"}, {"hairline.angle", "筋の角度"}, {"hairline.streak", "筋の濃さ"},
        {"hairline.size", "筋の太さ"}, {"glitter.color", "ラメの色"}, {"glitter.density", "ラメの量"},
        {"glitter.size", "ラメの間隔"}, {"glitter.strength", "ラメの明るさ"}, {"glitter.spread", "ラメのばらつき"},
        {"subsurface.color", "散乱の色"}, {"subsurface.strength", "散乱の強さ"}, {"subsurface.spread", "散乱の広さ"},
        {"subsurface.through", "裏からの光"}, {"halftone.color", "網点の色"}, {"halftone.size", "網点の間隔"},
        {"halftone.angle", "網点の角度"}, {"halftone.border", "網点のしきい値"}, {"halftone.highlight", "網点のハイライト"},
    };
    std::string what = name;
    for (const Name& n : kNames) {
        if (name == n.key) what = n.label;
    }
    if (name.rfind("borders.", 0) == 0) what = "縁取り" + std::to_string(std::atoi(name.c_str() + 8) + 1) + "の太さ";
    std::string who = id;
    if (id == "environment") {
        who = "環境";
        if (name == "intensity") what = "明るさ";
        if (name == "tilt_x") what = "傾き X";
        if (name == "tilt_z") what = "傾き Z";
        if (name == "reflection") what = "映り込みの強さ";
        if (name == "diffuse") what = "拡散の強さ";
        if (name == "saturation") what = "彩度";
        if (name == "contrast") what = "コントラスト";
        if (name == "atmosphere.sun_elevation") what = "太陽の高さ";
        if (name == "atmosphere.sun_size") what = "太陽の大きさ";
        if (name == "atmosphere.sun_intensity") what = "太陽の光の強さ";
        if (name == "atmosphere.air") what = "空気の濃さ";
        if (name == "atmosphere.dust") what = "もやの濃さ";
        if (name == "atmosphere.ozone") what = "オゾンの濃さ";
        if (name == "atmosphere.ground") what = "地面の色";
        if (name == "background.blur") what = "背景のぼかし";
        if (name == "background.brightness") what = "背景の明るさ";
        if (name == "background.opacity") what = "背景の不透明度";
    } else if (id == "fog") {
        who = "霧";
        if (name == "density") what = "濃さ";
        if (name == "start") what = "始まりの距離";
        if (name == "range") what = "終わりの距離";
        if (name == "height_fade") what = "薄くなる高さ";
        if (name == "height_base") what = "基準の高さ";
        if (name == "noise") what = "ムラの強さ";
        if (name == "noise_size") what = "ムラの大きさ";
        if (name == "noise_speed") what = "ムラの流れ";
        if (name == "noise_change") what = "ムラの変化";
        if (name == "light") what = "ライトの光";
        if (name == "anisotropy") what = "向きの偏り";
        if (name == "ambient") what = "周りの光";
        if (name == "glow") what = "発光";
    } else if (id == "effects") {
        who = "効果";
    } else {
        for (const Material& m : s.materials) {
            if (m.id != id) continue;
            who = m.name.empty() ? "質感" : m.name;
            // 右の設定の質感の項目と同じ名前 (M1-3)
            if (name == "base_color") what = "基本色";
            if (name == "emission") what = "発光色";
            // 画像 (M1-5): tex.<スロット>.<名前> → 「基本色の画像のずらし」
            for (int k = 0; k < kTextureKindCount; ++k) {
                const auto kind = static_cast<TextureKind>(k);
                const std::string prefix = "tex." + std::string(texture_key(kind)) + ".";
                if (name.rfind(prefix, 0) != 0) continue;
                const std::string field = name.substr(prefix.size());
                what = std::string(texture_label(kind)) + "の画像の" +
                       (field == "offset" ? "ずらし" : field == "scale" ? "拡大率" : field == "rotation" ? "回転" : "強さ");
            }
        }
        for (const Object& o : s.objects) {
            if (o.id != id) continue;
            who = o.name.empty() ? "オブジェクト" : o.name;
            if (name == "pivot") what = "ピボット";
            // 文字ごとのカーニング (M2-10): kern.<id> → 「カーニング (3 文字目「C」)」
            if (name.rfind("kern.", 0) == 0) {
                what = "カーニング";
                for (const LetterKern& l : o.kerning.letters) {
                    if (l.id != name.substr(5)) continue;
                    what += " (" + letter_label(o.kerning.text, l.index) + ")";
                }
            }
            // 変形 (S6-5): deform.<id>.<名前> → 「1. 曲げの角度」(右の設定の見出しと同じ番号)
            if (name.rfind("deform.", 0) == 0) {
                const std::size_t d2 = name.find('.', 7);
                const std::string did = name.substr(7, d2 == std::string::npos ? std::string::npos : d2 - 7);
                const std::string field = d2 == std::string::npos ? std::string() : name.substr(d2 + 1);
                for (std::size_t i = 0; i < o.deforms.size(); ++i) {
                    const Deformer& d = o.deforms[i];
                    if (d.id != did) continue;
                    what = deform_value_label(d.type, field);
                    what = std::to_string(i + 1) + ". " + deform_type_label(d.type) + "の" + what;
                }
            }
        }
        for (std::size_t i = 0; i < s.text_animators.size(); ++i) {
            const TextAnimator& a = s.text_animators[i];
            if (a.id != id) continue;
            who = "文字アニメ" + std::to_string(i + 1) + " (" + text_anim_kind_label(a.kind) + ")";
            if (name == "wiggle_scale" && a.kind == TextAnimKind::Scatter) what = "拡大率のばらつき";
        }
    }
    who_out = std::move(who);
    what_out = std::move(what);
}

std::string property_label(const Scene& s, const std::string& target) {
    std::string who, what;
    property_label_parts(s, target, who, what);
    return who.empty() ? what : who + ": " + what;
}

// タイムライン・コントロールの一覧に出す名前 (変わったときだけ作る。UI_GUIDE 6 章)
const std::string& cached_label(const std::string& target) {
    auto it = g.label_cache.find(target);
    if (it == g.label_cache.end()) it = g.label_cache.emplace(target, property_label(g.scene, target)).first;
    return it->second;
}
// タイムラインの行の名前: 値だけ (持ち主の行の下に出すので持ち主は付けない。M2-4)
const std::string& cached_value_label(const std::string& target) {
    const std::string key = "\x01" + target;
    auto it = g.label_cache.find(key);
    if (it == g.label_cache.end()) {
        std::string who, what;
        property_label_parts(g.scene, target, who, what);
        it = g.label_cache.emplace(key, std::move(what)).first;
    }
    return it->second;
}
// タイムラインの持ち主の行の名前 (オブジェクト・環境・効果・質感・文字アニメ)
const std::string& cached_owner_label(const std::string& id) {
    const std::string key = "\x02" + id;
    auto it = g.label_cache.find(key);
    if (it == g.label_cache.end()) {
        std::string who, what;
        property_label_parts(g.scene, id + ".", who, what);
        it = g.label_cache.emplace(key, std::move(who)).first;
    }
    return it->second;
}
// コントロールで動かせる値の一覧
const std::vector<std::string>& cached_targets() {
    if (!g.targets_cached) {
        g.targets_cache = list_properties(g.eval);
        g.targets_cached = true;
    }
    return g.targets_cache;
}

void draw_controls_inspector() {
    ui::note("本体の「コントロール1〜4」のトラックバーで、シーンの好きな値を動かせます。"
             "値 = ずらし + 倍率 × コントロールの値 (キーより優先)");
    static const Control kDef;
    static const ControlBinding kBind;
    std::vector<Control>& cs = g.eval.controls;
    const std::vector<std::string>& targets = cached_targets();
    int remove = -1;
    for (std::size_t i = 0; i < cs.size() && i < kControlCount; ++i) {
        Control& c = cs[i];
        ImGui::PushID(static_cast<int>(i));
        char title[48];
        std::snprintf(title, sizeof(title), "コントロール%d###control", static_cast<int>(i) + 1);
        if (!ui::section(title)) {
            ImGui::PopID();
            continue;
        }
        if (g.has_host_time) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "本体の値: %.2f", static_cast<double>(g.host_time.controls[i]));
            ui::note(buf);
        }
        text_row("名前", nullptr, &c.name);
        num("既定値", "本体がまだ描いていないときに使う値", &c.default_value, {0.1f, 0.0f, 0.0f, "%.2f"}, kDef.default_value);
        float range[2] = {c.min, c.max};
        const float range_def[2] = {kDef.min, kDef.max};
        ui::prop_row("範囲", "本体の値をこの範囲に収めます (最小・最大)");
        const ui::Edit rc = ui::drag_float2("##range", range, {0.1f, 0.0f, 0.0f, "%.2f"}, range_def);
        if (rc.changed) {
            c.min = range[0];
            c.max = range[1];
        }
        track(rc);
        for (std::size_t b = 0; b < c.bindings.size(); ++b) {
            ControlBinding& bd = c.bindings[b];
            ImGui::PushID(static_cast<int>(b));
            ui::prop_row("動かす値", "このコントロールで動かすシーンの値");
            if (ui::begin_combo("##target", cached_label(bd.target).c_str())) {
                for (const std::string& t : targets) {
                    if (ui::menu_item(cached_label(t).c_str(), nullptr, t == bd.target) && t != bd.target) {
                        bd.target = t;
                        bd.index = 0;
                        track(true);
                    }
                }
                ui::end_combo();
            }
            const int dims = property_info(g.eval, bd.target).dims;
            if (dims > 1) {
                int axis = std::clamp(bd.index, 0, dims - 1);
                ui::prop_row("成分", "X・Y・Z のどれを動かすか");
                const ui::Edit e = ui::combo("##axis", &axis, kAxisNames, dims);
                if (e.changed) bd.index = axis;
                track(e);
            }
            num("倍率", "コントロールの値に掛ける数", &bd.scale, {0.01f, 0.0f, 0.0f, "%.3f"}, kBind.scale);
            num("ずらし", "掛けた後に足す数", &bd.offset, {0.1f, 0.0f, 0.0f, "%.2f"}, kBind.offset);
            const bool drop = ui::small_button("割り当てを解除");
            ImGui::PopID();
            if (drop) {
                c.bindings.erase(c.bindings.begin() + static_cast<std::ptrdiff_t>(b));
                track(true);
                break;
            }
        }
        if (ui::button("値を割り当て") && !targets.empty()) {
            ControlBinding bd;
            bd.target = targets.front();
            c.bindings.push_back(bd);
            track(true);
        }
        ImGui::SameLine();
        if (ui::button("コントロールを削除", "後ろのコントロールは番号が 1 つずつ前に詰まります")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) {
        cs.erase(cs.begin() + remove);
        track(true);
    }
    if (cs.size() < kControlCount && ui::button("コントロールを追加")) {
        Control c;
        c.id = make_unique_id(g.eval, "k");
        c.name = "コントロール" + std::to_string(cs.size() + 1);
        cs.push_back(c);
        track(true);
    }
}

const char* shape_size_help(BasicShapeKind kind) {
    switch (kind) {
        case BasicShapeKind::Box: return "幅・高さ・奥行き";
        case BasicShapeKind::Sphere: return "X・Y・Z の直径 (違うと楕円の玉)";
        case BasicShapeKind::Cylinder: return "X・Z = 直径、Y = 高さ";
        case BasicShapeKind::Cone: return "X・Z = 底の直径、Y = 高さ";
        case BasicShapeKind::Plane: return "幅・高さ (Z は使いません)";
        case BasicShapeKind::Torus: return "X・Y = 外の直径、Z = 輪の太さ";
        case BasicShapeKind::Gem: return "X・Y = 正面から見た幅・高さ、Z = 奥行き";
        case BasicShapeKind::Quartz: return "X・Z = 太さ、Y = 高さ (群晶では真ん中の 1 本の大きさ)";
    }
    return nullptr;
}

// 宝石 (M2-43): カットと割合
void draw_gem_rows(Object& o) {
    GemShape& gem = o.shape.gem;
    const std::string id = o.id + ".shape.";
    static const char* kCuts[kGemCutCount];
    if (!kCuts[0]) {
        for (int k = 0; k < kGemCutCount; ++k) kCuts[k] = gem_cut_label(static_cast<GemCut>(k));
    }
    const GemCut before = gem.cut;
    if (combo_enum("カット", "宝石の削り方。変えると、大きさの比率と下の割合がそのカットの標準になります", &gem.cut, kCuts, kGemCutCount) &&
        gem.cut != before) {
        // 一番長い辺はそのまま。キーを打っている値は変えない
        const GemDefaults from = gem_defaults(before), to = gem_defaults(gem.cut);
        const auto longest = [](Vec3 v) { return std::max({v.x, v.y, v.z}); };
        const auto free = [&](const char* name) { return !find_track(g.scene, id + name); };
        if (free("size")) o.shape.size = to.size * (longest(o.shape.size) / longest(from.size));
        if (free("gem.table")) gem.table = to.shape.table;
        if (free("gem.crown")) gem.crown = to.shape.crown;
        if (free("gem.girdle")) gem.girdle = to.shape.girdle;
    }
    const GemDefaults def = gem_defaults(gem.cut);
    const bool table = gem_uses_table(gem.cut);
    const char* none = "ローズカット・ブリオレットには無い部分です";
    ui::begin_disabled(!table);
    num_key("テーブル", table ? "上の平らな面の大きさ (輪郭に対する割合)" : none, &gem.table, {0.2f, 5.0f, 95.0f, "%.1f", "%"}, def.shape.table,
            id + "gem.table");
    num_key("クラウンの高さ", table ? "輪郭より上の部分の高さ (奥行きに対する割合)。残りが下の部分 (パビリオン)" : none, &gem.crown,
            {0.2f, 1.0f, 95.0f, "%.1f", "%"}, def.shape.crown, id + "gem.crown");
    ui::end_disabled();
    const bool girdle = gem_uses_girdle(gem.cut);
    ui::begin_disabled(!girdle);
    num_key("ガードルの厚み", girdle ? "輪郭の帯の厚み (奥行きに対する割合)" : "ブリオレットには無い部分です", &gem.girdle,
            {0.1f, 0.0f, 95.0f, "%.1f", "%"}, def.shape.girdle, id + "gem.girdle");
    ui::end_disabled();
}

// 水晶 (M2-43)
void draw_quartz_rows(Object& o) {
    static const QuartzShape kDef;
    QuartzShape& q = o.shape.quartz;
    const std::string id = o.id + ".shape.quartz.";
    int_num("本数", "2 本以上で、真ん中の結晶のまわりに生えた群晶 (クラスター) になります", &q.count, 0.1f, 1, kMaxQuartzCount, nullptr, kDef.count);
    const bool cluster = q.count > 1;
    ui::begin_disabled(!cluster);
    num_key("広がり", cluster ? "一番外の結晶の傾き" : "本数が 2 以上のときに使います", &q.spread, {0.5f, 0.0f, 85.0f, "%.1f", "°"}, kDef.spread, id + "spread");
    ui::end_disabled();
    int_num("角の数", "柱の面の数。水晶は 6", &q.sides, 0.05f, kMinQuartzSides, kMaxQuartzSides, nullptr, kDef.sides);
    num_key("先の長さ", "とがった部分の長さ (高さに対する割合)", &q.tip, {0.2f, 1.0f, q.double_ended ? 50.0f : 99.0f, "%.1f", "%"}, kDef.tip, id + "tip");
    check("両端", "下の端もとがらせます。角の数 4・先の長さ 50%・不揃い 0% で正八面体", &q.double_ended);
    num_key("不揃い", "面の大きさのばらつき。0% で正確な角柱", &q.irregular, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.irregular, id + "irregular");
    const bool random = q.irregular > 0.0f || cluster;
    ui::begin_disabled(!random);
    int_num("乱数", random ? "ばらつきと並び方を変える番号" : "不揃いが 0% で 1 本のときは使いません", &q.seed, 0.2f, 1, 100000, nullptr, kDef.seed);
    ui::end_disabled();
}

void draw_shape_section(Object& o) {
    BasicShape& sh = o.shape;
    static const char* kKinds[kBasicShapeKindCount];
    if (!kKinds[0]) {
        for (int k = 0; k < kBasicShapeKindCount; ++k) kKinds[k] = shape_kind_label(static_cast<BasicShapeKind>(k));
    }
    const BasicShapeKind before = sh.kind;
    if (combo_enum("種類", "図形の種類。大きさの意味は種類で変わります", &sh.kind, kKinds, kBasicShapeKindCount) &&
        sh.kind != before && !find_track(g.scene, o.id + ".shape.size")) {
        sh.size = default_shape_size(sh.kind, sh.gem.cut);  // 種類ごとの初めの大きさに (キーを打っていれば変えない)
    }
    vec3_key("大きさ", shape_size_help(sh.kind), &sh.size, {1.0f, 0.0f, 100000.0f, "%.1f"}, default_shape_size(sh.kind, sh.gem.cut),
             o.id + ".shape.size", &sh.size_link);
    if (sh.kind == BasicShapeKind::Gem) draw_gem_rows(o);
    if (sh.kind == BasicShapeKind::Quartz) draw_quartz_rows(o);
    const bool seg = shape_uses_segments(sh);
    ui::begin_disabled(!seg);
    int_num("分割", seg ? "周方向の分割数。多いほどなめらかで、少し重くなります" : "まわりに丸い所が無い形では使いません",
            &sh.segments, 0.2f, kMinShapeSegments, kMaxShapeSegments, nullptr, 48);
    ui::end_disabled();
    const bool rings = shape_uses_rings(sh.kind);
    ui::begin_disabled(!rings);
    int_num("縦の分割", rings ? "球の縦方向・円環の断面の分割数" : "球・円環だけで使います", &sh.rings, 0.2f,
            kMinShapeSegments, kMaxShapeSegments, nullptr, 24);
    ui::end_disabled();
    const bool round = shape_uses_roundness(sh.kind);
    ui::begin_disabled(!round);
    num_key("角の丸み", round ? "角の丸みの半径。大きすぎると収まる大きさに縮めます" : "立方体・円柱・円錐だけで使います",
            &sh.roundness, {0.5f, 0.0f, 100000.0f, "%.1f"}, 0.0f, o.id + ".shape.roundness");
    ui::end_disabled();
    ui::begin_disabled(!round || sh.roundness <= 0.0f);
    int_num("丸みの分割", round ? "角の丸みの分割数 (角の丸みが 0 のときは使いません)" : "立方体・円柱・円錐だけで使います",
            &sh.round_segments, 0.1f, 1, 32, nullptr, 6);
    ui::end_disabled();
}

// 質感を指している枠の数 (1 フレームに 1 回だけ数える。M1-1)
int material_users(const std::string& id) {
    static int frame = -1;
    static std::unordered_map<std::string, int> counts;
    if (frame != ImGui::GetFrameCount()) {
        frame = ImGui::GetFrameCount();
        counts = material_use_counts(g.eval);
    }
    const auto it = counts.find(id);
    return it == counts.end() ? 0 : it->second;
}

// 枠の質感をほかの枠・物と共有しているときの「共有を解除」(M1-1。複製した物は質感を共有する)。
// 押したら元のシーンで質感を複製して (値とキー) この枠だけを付け替える
void unshare_material_button(Object& o, int slot) {
    const std::string* id = material_slot(o, slot);
    if (!id || id->empty() || is_reserved_material(*id)) return;
    const int users = material_users(*id);
    if (users < 2) return;
    char help[256];
    std::snprintf(help, sizeof(help), "この質感は %d か所で共有しています。この枠だけ質感を複製して付け替えます (キーも写します)", users);
    ImGui::PushID(slot);
    if (ui::button("共有を解除", help)) {
        later([oid = o.id, slot] {
            for (Object& x : g.scene.objects) {
                if (x.id == oid && !make_slot_material_unique(g.scene, x, slot).empty()) structure_changed();
            }
        });
    }
    ImGui::PopID();
}

//---------------------------------------------------------------------
//	質感の窓 (M1-3): サムネイル・プレビュー・ドラッグ＆ドロップ (docs/m1-material-design.md 6 章)
//---------------------------------------------------------------------
void material_color_row(Material& m, const char* label, const char* help);  // 下で定義

// 一覧に出す内蔵のプリセット (M1-8。ダイアログの文字の質感より多い)
const std::vector<SelectChoice>& preset_choices() {
    static const std::vector<SelectChoice> presets = [] {
        std::vector<SelectChoice> c;
        for (const text3d::MaterialPreset p : listed_presets()) c.push_back({std::string(preset_label(p)), static_cast<int>(p)});
        return c;
    }();
    return presets;
}
// 名前 (今は一覧に出さない昔のプリセットも)
const char* preset_name(int value) { return preset_label(static_cast<text3d::MaterialPreset>(value)).data(); }
// プリセットの鍵 (選択・ドラッグの中身・サムネイル): 内蔵 = 「p:<番号>」、自作 = 「u:<ファイルの絶対パス>」 (M1-8)
const std::string kBuiltinPresetKey = "p:";
const std::string kUserPresetKey = "u:";
const char* const kNoMaterial = "なし";      // 前面の枠に質感を割り当てていない (白 (非金属) で描く。M2-12)

std::string preset_key(int value) { return kBuiltinPresetKey + std::to_string(value); }
std::string user_preset_key(const UserPreset& p) { return kUserPresetKey + p.file; }
bool is_user_preset_key(const std::string& key) { return key.starts_with(kUserPresetKey); }
const UserPreset* find_user_preset(const std::string& key) {
    return is_user_preset_key(key) ? g.user_presets.find(key.substr(kUserPresetKey.size())) : nullptr;
}
// プリセットの値の質感 (id は空。画像は今のプロジェクトからの相対)。無い鍵なら空
std::optional<Material> preset_material_of(const std::string& key) {
    if (const UserPreset* p = find_user_preset(key)) return place_user_preset(p->material, project_file());
    if (!key.starts_with(kBuiltinPresetKey)) return std::nullopt;
    const int v = std::atoi(key.c_str() + kBuiltinPresetKey.size());
    if (v < 0 || v >= text3d::kMaterialPresetCount) return std::nullopt;
    return make_named_preset(static_cast<text3d::MaterialPreset>(v));
}
// メニューに自作のプリセットを並べる (下に区切り線)。押されたもの (無ければ null)
const UserPreset* user_preset_commands(const char* help) {
    const UserPreset* picked = nullptr;
    for (const UserPreset& p : g.user_presets.list()) {
        ImGui::PushID(p.file.c_str());
        if (ui::command(p.material.name.c_str(), kUserPresetMark, help)) picked = &p;
        ImGui::PopID();
    }
    if (!g.user_presets.list().empty()) ui::menu_separator();
    return picked;
}

// メニューに内蔵のプリセットを並べる (宝石は数が多いので「宝石」の中に)。current: チェックを付けるもの。押されたもの (無ければ null)
const SelectChoice* builtin_preset_commands(const char* help, int current = -1) {
    const SelectChoice* picked = nullptr;
    const auto item = [&](const SelectChoice& c) {
        if (ui::command_check(c.label.c_str(), c.value == current, help)) picked = &c;
    };
    const auto gem = [](const SelectChoice& c) { return is_gem_preset(static_cast<text3d::MaterialPreset>(c.value)); };
    const std::vector<SelectChoice>& all = preset_choices();
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (!gem(all[i])) {
            item(all[i]);
        } else if ((i == 0 || !gem(all[i - 1])) && ui::begin_submenu("宝石")) {
            for (std::size_t k = i; k < all.size() && gem(all[k]); ++k) item(all[k]);
            ui::end_submenu();
        }
    }
    return picked;
}

// プレビューの文字の書体 (ダイアログの文字と同じ。無ければ既定)
std::string preview_font() { return g.has_look ? g.look.text.font : std::string(); }

// 質感のサムネイル (球か宝石。描けていなければ 0。size: px)。in_row: 枠の行の小さな絵 (一覧の絵と大きさが違うので別に持つ)
ImTextureID material_thumb(const Material& m, float size, bool in_row = false) {
    const int n = std::max(static_cast<int>(std::lround(size)), 1);
    return g.thumbs.get((in_row ? "s:" : "m:") + m.id, make_material_preview_scene(g.eval, m, PreviewShape::Auto), n);
}
ImTextureID preset_thumb(const std::string& key, float size) {
    const int n = std::max(static_cast<int>(std::lround(size)), 1);
    std::optional<Material> m = preset_material_of(key);
    if (!m) return {};
    m->id = "_preset";
    return g.thumbs.get(key, make_material_preview_scene(g.eval, *m, PreviewShape::Auto), n);
}

// 質感を選んで右の設定に出す (下の区画は質感のタブにして、その質感の見える列へ)
void select_material(const std::string& id) {
    g.sel = Selection::Material;
    g.sel_material = id;
    g.sel_preset.clear();
}
void open_material(const std::string& id) {
    g.bottom_tab = BottomTab::Materials;
    if (g.material_list == MaterialList::Presets ||
        (g.material_list == MaterialList::Unused && material_users(id) > 0)) {
        g.material_list = MaterialList::Scene;
    }
    select_material(id);
}

// 運んでいる質感 (「m:<id>」か、プリセットの鍵「p:<番号>」「u:<ファイル>」)
struct MaterialDrag {
    std::string id;
    std::optional<Material> make;  // プリセット: 落としたら作る新しい質感
    std::string name;              // 運んでいる物の名前
    const Material* made() const { return make ? &*make : nullptr; }
};
std::optional<MaterialDrag> parse_material_drag(const std::string& payload) {
    if (payload.size() < 3 || payload[1] != ':') return std::nullopt;
    MaterialDrag d;
    if (payload[0] == 'm') {
        d.id = payload.substr(2);
        const Material* m = find_material(g.eval, d.id);
        if (!m) return std::nullopt;
        d.name = m->name;
        return d;
    }
    d.make = preset_material_of(payload);
    if (!d.make) return std::nullopt;
    d.name = d.make->name;
    return d;
}

// プリセットを割り当てるとき (メニューから)
MaterialDrag preset_drag(const std::string& key) {
    MaterialDrag d;
    d.make = preset_material_of(key);
    if (d.make) d.name = d.make->name;
    return d;
}

// 枠の名前 (前面・ベベル…・縁取りN・モデルは「質感N」)
std::string slot_name(const Object& o, int slot) {
    if (slot >= kSlotModel) return "質感" + std::to_string(slot - kSlotModel + 1);
    if (slot >= kSlotBorder) return "縁取り" + std::to_string(slot - kSlotBorder + 1);
    return material_slot_label(o, slot);
}

// 3Dテキストの縁取りの枠を、ダイアログの縁取りの数だけ用意する (元のシーンに。割り当てる前に呼ぶ。M1-10)
void reserve_text_slots() {
    if (!g.has_look) return;
    for (Object& x : g.scene.objects) {
        if (x.id == kTextObjectId) reserve_text_borders(x, g.look.border_count);
    }
}

// 落とした質感を枠に割り当てる (元のシーンで。プリセットならその新しい質感を作る。Undo 1 回で戻る)
void drop_material_later(const std::string& object_id, std::vector<int> slots, const MaterialDrag& drag) {
    later([object_id, slots = std::move(slots), drag] {
        reserve_text_slots();
        for (Object& x : g.scene.objects) {
            if (x.id != object_id) continue;
            // 選択は変えない (続けてほかのプリセット・面へ落とせるように)。作った質感は一覧の「シーン」に出る
            if (drop_material(g.scene, x, slots, drag.id, drag.made()).empty()) return;
            structure_changed();
            return;
        }
    });
}

// オブジェクトの全部の枠にまとめて割り当てる (M1-7。元のシーンで。Undo 1 回で戻る)
void assign_objects_later(std::vector<std::string> ids, const MaterialDrag& drag) {
    later([ids = std::move(ids), drag] {
        reserve_text_slots();
        if (!assign_material_to_objects(g.scene, ids, drag.id, drag.made()).empty()) structure_changed();
    });
}

// 質感の一覧の右クリック: 最後に選んでいたオブジェクトにまとめて割り当てる (質感を選ぶとオブジェクトの選択は隠れるが、覚えている)
void assign_picked_command(const MaterialDrag& drag) {
    const std::vector<std::string> targets = material_targets(g.eval, g.picked);
    std::string label = "オブジェクトに割り当て";
    if (targets.size() == 1) {
        const Object* o = find_object(g.eval, targets.front());
        label = "「" + (o->name.empty() ? std::string("オブジェクト") : o->name) + "」に割り当て";
    } else if (targets.size() >= 2) {
        label = "選択中の " + std::to_string(targets.size()) + " 個に割り当て";
    }
    label += "###assign_picked";
    if (ui::command(label.c_str(), nullptr,
                    targets.empty() ? "先に一覧か視点でオブジェクトを選びます (ロック中の物には割り当てられません)"
                                    : "全部の面に割り当てます。グループなら中の物すべて",
                    !targets.empty())) {
        assign_objects_later(targets, drag);
    }
}

// 直前の部品 (質感の枠の行) を、質感を落とす先にする
void slot_drop_target(const Object& o, int slot) {
    std::string payload;
    const ui::DropPeek peek = ui::drop_peek(kMaterialPayload, &payload);
    if (!peek.hovering) return;
    const std::optional<MaterialDrag> drag = parse_material_drag(payload);
    if (!drag) return;
    const ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    ImGui::GetWindowDrawList()->AddRect(mn, mx, ui::color::accent, ui::px(ui::kRadiusFrame), 0, ui::px(ui::kLineBold));
    g.drop_hint = slot_name(o, slot) + "に割り当て" + (drag->make ? " (新しい質感)" : "");
    if (peek.dropped) drop_material_later(o.id, {slot}, *drag);
}

// 運んでいる質感の吹き出し: 名前と、落とす先 (視点・枠の行が同じフレームの前に書いた説明)
std::string drag_label(const std::string& name) { return g.drop_hint.empty() ? name : name + "\n" + g.drop_hint; }

// 質感の枠の 1 行: サムネイル (押すと一覧でその質感を選ぶ) + 質感の名前の一覧 (シーンの質感・プリセットから作る・同じ)。
// 一覧の質感を落としても割り当てる。same: 空のときの名前 (「前面と同じ」など。前面は null = 「なし」)。
// 前面が空 = 「なし」: 白 (非金属) で描く (M2-12。サムネイルもその質感)。
// dialog: 3Dテキストの、この枠のダイアログの質感 (空のときのサムネイルと「ダイアログの質感から作る」。M1-10)
void slot_material_row(Object& o, int slot, const char* label, const char* help, const char* same,
                       const Material* dialog = nullptr) {
    const std::string* id = material_slot(o, slot);
    if (!id) return;
    const Material* m = id->empty() ? nullptr : find_material(g.eval, *id);
    const std::string current = m ? m->id : std::string();
    const char* empty_name = same ? same : kNoMaterial;
    const char* preview = m ? (m->name.empty() ? "(名前なし)" : m->name.c_str()) : empty_name;
    ui::prop_row(label, help);
    ImGui::PushID(label);
    static const Material kNone = [] {
        Material x = make_named_preset(kUnassignedLook);
        x.id = "_none";  // サムネイルの鍵
        return x;
    }();
    const Material* pictured = m ? m : dialog ? dialog : same ? nullptr : &kNone;
    if (ui::image_button("##thumb", pictured ? material_thumb(*pictured, ImGui::GetFrameHeight(), true) : ImTextureID{},
                         m ? "下の質感の一覧でこの質感を選び、右の設定に項目を出します" : nullptr) &&
        m) {
        open_material(current);
    }
    slot_drop_target(o, slot);
    ImGui::SameLine(0.0f, ui::px(ui::space::xs));
    if (ui::begin_combo("##material", preview)) {
        // 割り当ての解除 (M1-7): 枠を空にする。質感は消えず、一覧に残る
        if (ui::menu_item(empty_name,
                          same ? "割り当てを解除します (質感は一覧に残ります)"
                               : "割り当てを解除して白 (非金属) にします (質感は一覧に残ります)",
                          !m) &&
            m) {
            assign_slot_material(g.eval, o, slot, {});
            track(true);
        }
        std::string pick;
        for (const Material& x : g.eval.materials) {
            if (is_reserved_material(x.id)) continue;
            ImGui::PushID(x.id.c_str());
            if (ui::menu_item(x.name.empty() ? "(名前なし)" : x.name.c_str(), nullptr, x.id == current) && x.id != current) {
                pick = x.id;
            }
            ImGui::PopID();
        }
        if (!pick.empty()) {
            assign_slot_material(g.eval, o, slot, pick);
            track(true);
        }
        if (ui::command("新しい質感", nullptr, "白 (非金属) の新しい質感を一覧に作って割り当てます。値は左の絵を押して変えます")) {
            Material fresh = kNone;
            fresh.name = o.name;
            drop_material_later(o.id, {slot}, MaterialDrag{{}, fresh, fresh.name});
        }
        if (dialog && ui::command("ダイアログの質感から作る", nullptr,
                                  "ダイアログの質感と同じ値の新しい質感を一覧に作って割り当てます。画像や透過などの細かい設定ができます")) {
            drop_material_later(o.id, {slot}, MaterialDrag{{}, *dialog, dialog->name});
        }
        if (ui::begin_submenu("プリセットから作る")) {
            constexpr const char* slot_help =
                "この枠だけの質感なら値をプリセットにし、ほかと共有していればプリセットの新しい質感を作ります";
            if (const UserPreset* p = user_preset_commands(slot_help)) {
                set_slot_values(g.eval, o, slot, place_user_preset(p->material, project_file()));
                track(true);
            }
            if (const SelectChoice* c = builtin_preset_commands(slot_help)) {
                // カラーメタルにしたときは今の色を引き継ぐ (白い金属に色を掛けるので base_color = 色)
                const Vec3 color = m ? m->base_color : Vec3{1.0f, 1.0f, 1.0f};
                set_slot_material(g.eval, o, slot, static_cast<text3d::MaterialPreset>(c->value), color);
                track(true);
            }
            ui::end_submenu();
        }
        ui::end_combo();
    }
    slot_drop_target(o, slot);
    ImGui::PopID();
    const std::string* after = material_slot(o, slot);  // 作り直したかもしれない
    Material* mm = nullptr;
    for (Material& x : g.eval.materials) {
        if (after && !after->empty() && x.id == *after) mm = &x;
    }
    if (mm && mm->preset == text3d::MaterialPreset::ColorMetal) {
        const std::string color_label = std::string(label) + "の色";
        material_color_row(*mm, color_label.c_str(), "金属の色");
    }
    unshare_material_button(o, slot);
}

// 3Dテキストの面・縁取りの質感 (M1-10)。割り当てた枠はダイアログの質感より優先する
void draw_text_material_rows() {
    Object* o = eval_object(kTextObjectId);
    if (!o || !g.has_look) return;
    reserve_text_borders(*o, g.look.border_count);
    constexpr const char* kDialog = "ダイアログの質感";
    const auto row = [&](int slot, const char* label, const char* help, const char* same, bool own) {
        std::optional<Material> dialog = text_look_material(g.look, slot);
        if (dialog) dialog->id = "_dialog" + std::to_string(slot);  // サムネイルの鍵
        slot_material_row(*o, slot, label, help, same, own && dialog ? &*dialog : nullptr);
    };
    row(kSlotFront, "前面", "手前の面の質感。質感の一覧から割り当てると、下のダイアログの質感より優先します。ほかの面の「前面と同じ」もこれ",
        kDialog, true);
    row(kSlotBevel, "ベベル", "角を削った面の質感", "前面と同じ", false);
    row(kSlotSide, "側面", "まわりの面の質感", "前面と同じ", false);
    row(kSlotBack, "背面", "奥の面の質感", "側面と同じ", false);
    const int borders = std::clamp(g.look.border_count, 0, text3d::kMaxBorderLayers);
    for (int i = 0; i < borders; ++i) {
        const std::string label = "縁取り" + std::to_string(i + 1);
        row(kSlotBorder + i, label.c_str(), "この縁の質感 (全部の面)。割り当てると、縁取りの項目の質感・色・発光より優先します", kDialog, true);
    }
}

void draw_shape_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "質感", "全部の面の質感。下の質感の一覧からドラッグしても割り当てられます", nullptr);
}

// ワールドの点を、オブジェクトの位置と同じ座標 (親があれば親の座標) にする
Vec3 point_in_parent(const Object& o, Vec3 world) {
    const Object* parent = o.parent.empty() ? nullptr : find_object(g.eval, o.parent);
    if (!parent) return world;
    const text3d::Mat4 pw = world_matrix(g.eval, *parent);
    // pw の 3x3 (回転・拡大率) で解く (クラメルの公式)
    const float a = pw.m[0][0], b = pw.m[0][1], c = pw.m[0][2];
    const float d = pw.m[1][0], e = pw.m[1][1], f = pw.m[1][2];
    const float h = pw.m[2][0], i = pw.m[2][1], j = pw.m[2][2];
    const float det = a * (e * j - f * i) - b * (d * j - f * h) + c * (d * i - e * h);
    if (std::fabs(det) < 1e-12f) return world;
    const Vec3 v = world - Vec3{pw.m[0][3], pw.m[1][3], pw.m[2][3]};
    return {(v.x * (e * j - f * i) - b * (v.y * j - f * v.z) + c * (v.y * i - e * v.z)) / det,
            (a * (v.y * j - f * v.z) - v.x * (d * j - f * h) + c * (d * v.z - v.y * h)) / det,
            (a * (e * v.z - v.y * i) - b * (d * v.z - v.y * h) + v.x * (d * i - e * h)) / det};
}

// ライトを、ワールドの点 target へ向ける (親があれば親の座標の回転にする)
void aim_light_at(Object& o, Vec3 target) {
    const text3d::Mat4 w = world_matrix(g.eval, o);
    const Vec3 dir = target - Vec3{w.m[0][3], w.m[1][3], w.m[2][3]};
    if (text3d::length(dir) <= 1e-3f) return;
    Vec3 local = dir;
    if (const Object* parent = o.parent.empty() ? nullptr : find_object(g.eval, o.parent)) {
        const text3d::Mat4 pw = world_matrix(g.eval, *parent);
        text3d::Mat3 r;
        for (int c = 0; c < 3; ++c) {
            const Vec3 axis = text3d::normalize(Vec3{pw.m[0][c], pw.m[1][c], pw.m[2][c]});
            r.m[0][c] = axis.x;
            r.m[1][c] = axis.y;
            r.m[2][c] = axis.z;
        }
        local = text3d::transpose(r) * dir;
    }
    o.transform.rotation = rotation_toward(local);
    track(true);
}

// ライトの位置・向き (拡大率・ピボットは使わない)
void draw_light_place_section(Object& o) {
    const std::string& id = o.id;
    const LightType t = o.light.type;
    const bool place_matters = t == LightType::Point || t == LightType::Spot || t == LightType::Area;
    vec3_key("位置",
             place_matters ? "ライトの場所 (親の座標。親が無ければ X 右・Y 下・Z 奥)"
                           : "視点に出る印の場所です (照らし方には関係しません)",
             &o.transform.position, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".position");
    const bool aims = light_has_direction(o.light);
    const bool aiming = aims && o.light.aim;
    constexpr const char* kNoAim = "ポイントライト (配光なし)・環境光は向きが関係しません";
    ui::begin_disabled(!aims || aiming);
    vec3_key("回転",
             !aims     ? kNoAim
             : aiming ? "注視点を向けている間は使いません (向きは位置と注視点で決まります)"
                      : "照らす向き。回転 0 で奥 (+Z) へ照らします (X → Y → Z の順に回す角度)",
             &o.transform.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".rotation");
    ui::end_disabled();
    ui::begin_disabled(!aims);
    if (check("注視点を向ける",
              aims ? "オンにすると、位置や注視点をキーで動かしても、いつも注視点を照らし続けます (回転は使いません)" : kNoAim,
              &o.light.aim) &&
        o.light.aim) {
        // オンにした時は今の向きのまま (注視点を今照らしている方向の先に置く。距離はカメラの注視点まで)
        const Object* e = find_object(g.eval, o.id);
        const Vec3 fwd = light_forward(e ? e->transform.rotation : o.transform.rotation);
        float dist = 1000.0f;
        {
            const Camera cam = view_cam_in(g.eval);
            const text3d::Mat4 w = world_matrix(g.eval, e ? *e : o);
            const float d = text3d::length(cam.target - Vec3{w.m[0][3], w.m[1][3], w.m[2][3]});
            if (d > 1.0f) dist = d;
        }
        o.light.target = o.transform.position + fwd * dist;
    }
    ui::begin_disabled(!aiming);
    vec3_key("注視点",
             aiming ? "照らす先の点 (位置と同じ座標。親があれば親の座標)。キーで動かすとライトも向きを変えます"
                    : "「注視点を向ける」がオンのときに使います",
             &o.light.target, {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".light.target");
    ui::end_disabled();
    if (ui::button("カメラの注視点へ", !aims    ? kNoAim
                                      : aiming ? "注視点を視点のカメラの注視点に合わせます"
                                               : "視点のカメラの注視点を照らす向きにします (回転を変えます)")) {
        const Camera cam = view_cam_in(g.eval);
        if (aiming) {
            o.light.target = point_in_parent(o, cam.target);
            track(true);
        } else {
            aim_light_at(o, cam.target);
        }
    }
    ui::end_disabled();
}

// ライトの値 (種類ごとに使う項目だけ)
void draw_light_section(Object& o) {
    static const LightProps kDef;
    LightProps& l = o.light;
    const std::string& id = o.id;
    static const char* kTypes[kLightTypeCount];
    if (!kTypes[0]) {
        for (int t = 0; t < kLightTypeCount; ++t) kTypes[t] = light_type_label(static_cast<LightType>(t));
    }
    combo_enum("種類", "照らし方の種類", &l.type, kTypes, kLightTypeCount);
    srgb_key("色", "光の色", &l.color, id + ".light.color");
    num_key("強さ",
            l.type == LightType::Ambient ? "影の部分も含めて、全体を底上げする明るさ"
                                         : "光の強さ。100% で既定のキーライトと同じ明るさ",
            &l.intensity, {1.0f, 0.0f, 10000.0f, "%.0f", "%", 100.0f}, l.type == LightType::Ambient ? 0.3f : kDef.intensity,
            id + ".light.intensity");
    if (l.type == LightType::Spot) {
        num_key("コーン角", "円錐の開きの角度", &l.cone, {0.5f, 1.0f, 179.0f, "%.1f", "°"}, kDef.cone, id + ".light.cone");
        num_key("フェザー", "縁をぼかす幅 (コーン角に対する割合)。0 でくっきり", &l.feather, {0.5f, 0.0f, 100.0f, "%.1f", "%"},
                kDef.feather, id + ".light.feather");
    }
    if (l.type == LightType::Area) {
        static const char* const kShapes[] = {"長方形", "円"};
        combo_enum("形", "光る面の形", &l.area_shape, kShapes, 2);
        const bool disc = l.area_shape == AreaShape::Disc;
        num_key(disc ? "直径" : "幅", disc ? "光る円の直径" : "光る面の幅", &l.width, {1.0f, 0.0f, 100000.0f, "%.1f"}, kDef.width,
                id + ".light.width");
        ui::begin_disabled(disc);
        num_key("高さ", disc ? "円では使いません" : "光る面の高さ", &l.height, {1.0f, 0.0f, 100000.0f, "%.1f"}, kDef.height,
                id + ".light.height");
        ui::end_disabled();
        ui::note("面が大きいほど、映り込みのハイライトと影が広く柔らかくなります");
    }
    if (l.type == LightType::Point || l.type == LightType::Spot || l.type == LightType::Area) {
        static const char* const kFalloffs[] = {"なし", "なめらか", "逆 2 乗"};
        combo_enum("減衰", "離れるほど暗くする方法。逆 2 乗は実際の光と同じ減り方です", &l.falloff, kFalloffs, kLightFalloffCount);
        const bool off = l.falloff == LightFalloff::None;
        ui::begin_disabled(off);
        num_key("半径", off ? "減衰が「なし」のときは使いません" : "この距離までは暗くなりません", &l.radius,
                {1.0f, 0.0f, 100000.0f, "%.0f"}, kDef.radius, id + ".light.radius");
        ui::end_disabled();
        const bool smooth = l.falloff == LightFalloff::Smooth;
        ui::begin_disabled(!smooth);
        num_key("減衰の距離", smooth ? "半径の外で、光が 0 になるまでの距離" : "減衰が「なめらか」のときだけ使います",
                &l.falloff_distance, {1.0f, 0.0f, 100000.0f, "%.0f"}, kDef.falloff_distance, id + ".light.falloff_distance");
        ui::end_disabled();
    }
    if (l.type == LightType::Directional) ui::note("太陽のように、どこにも同じ向き・同じ強さで当たります");
    if (l.type == LightType::Ambient) {
        ui::note("周りの景色の映り込み (HDRI) は「環境」で変えます");
    } else {
        const bool fog = g.eval.fog.enabled;
        ui::begin_disabled(!fog);
        num_key("光の筋", unless(fog, "「霧」の「霧を出す」がオンのときに使えます", "このライトが霧を照らす強さ。物の明るさは変わりません。影を落とすライトでは、物で切れた所が筋になります"),
                &l.fog, {1.0f, 0.0f, 1000.0f, "%.0f", "%"}, kDef.fog, id + ".light.fog");
        ui::end_disabled();
    }
}

// 3 桁ごとに , を入れる
std::string with_commas(std::size_t n) {
    std::string d = std::to_string(n);
    for (int i = static_cast<int>(d.size()) - 3; i > 0; i -= 3) d.insert(static_cast<std::size_t>(i), ",");
    return d;
}

// 配光 (IES ファイル。M2-23): ポイント・スポットの、向きごとの明るさ
void choose_light_profile_later(const std::string& id) {
    later([id] {
        std::wstring chosen;
        if (!choose_open_path(g.hwnd, L"配光 (IES ファイル)", L"IES ファイル (*.ies)\0*.ies\0すべてのファイル (*.*)\0*.*\0", chosen)) return;
        for (Object& x : g.scene.objects) {
            if (x.id == id) x.light.ies = make_asset_path(u8(chosen), project_file());
        }
        g.view_dirty = true;
        g.pending_commit = true;
    });
}

void draw_light_profile_section(Object& o) {
    LightProps& l = o.light;
    const bool has = !l.ies.empty();
    ui::prop_row("IES ファイル", "照明器具の向きごとの明るさを測ったファイルです。プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
    ui::value_text(has ? asset_shown_path(l.ies).c_str() : "(なし)");
    if (ui::button("ファイルを選択...", "照明のメーカーなどが配っている .ies を選びます。強さ 100% は、一番明るい向きの明るさになります")) {
        choose_light_profile_later(o.id);
    }
    ImGui::SameLine();
    ui::begin_disabled(!has);
    if (ui::button("配光を解除", has ? "どの向きも同じ明るさに戻します" : "ファイルを選んでいません")) {
        l.ies = {};
        track(true);
    }
    ui::end_disabled();
    const std::shared_ptr<const LightProfile> p = load_light_profile(l.ies, project_file());
    if (!p) return;  // 選んでいない・今解除した
    if (!p->ok()) {
        ui::error((p->error + " (配光なしで照らしています)").c_str());
        return;
    }
    char text[160];
    std::snprintf(text, sizeof(text), "最大光度 %s cd・光束 %s lm・ビーム角 %.0f°",
                  with_commas(static_cast<std::size_t>(p->max_candela + 0.5f)).c_str(),
                  with_commas(static_cast<std::size_t>(p->lumens + 0.5f)).c_str(), static_cast<double>(p->beam_angle));
    ui::note(text);
    // 配光曲線: 下 = 照らす向き
    constexpr float kPi = 3.14159265f;
    const auto plane = [&p](float phi) {
        return [&p, phi](float angle) { return p->at(std::fabs(angle), angle >= 0.0f ? phi : phi + kPi); };
    };
    ui::polar_plot("##profile", plane(0.0f), plane(kPi * 0.5f));
    ui::note("配光曲線: 下が照らす向き。青 = 左右の面、灰色 = 上下の面");
}

// ライトの影 (S4-6。After Effects のライトの「シャドウを落とす・暗さ・拡散」と同じ)
void draw_light_shadow_section(Object& o) {
    static const LightProps kDef;
    LightProps& l = o.light;
    const std::string& id = o.id;
    if (l.type == LightType::Ambient) {
        ui::note("環境光は影を落としません");
        return;
    }
    check("影を落とす", "このライトで、オブジェクトの影を出します。影を落とせるライトは 8 個まで", &l.casts_shadows);
    ui::begin_disabled(!l.casts_shadows);
    num_key("影の暗さ", "影の中にこのライトの光がどれだけ届かないか。100% で全く届かない", &l.shadow_darkness,
            {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.shadow_darkness, id + ".light.shadow_darkness");
    const char* diffusion_help =
        l.type == LightType::Directional ? "影の縁のぼけ。物から 1000px 離れた所でのぼけの半径。物に近い所ほどくっきり"
        : l.type == LightType::Area      ? "面の大きさに足す、光る所の半径。大きいほど物から離れた影がぼける"
                                         : "光る所の半径。大きいほど物から離れた影がぼける (物に近い所はくっきり)";
    num_key("影の拡散", diffusion_help, &l.shadow_diffusion, {0.5f, 0.0f, 10000.0f, "%.1f", "px"},
            new_light_shadow_diffusion(l.type), id + ".light.shadow_diffusion");
    const RenderSettings& render = g.eval.render;
    const bool crystal = render.preview.crystal != CrystalQuality::Light || render.final.crystal != CrystalQuality::Light;
    ui::begin_disabled(!crystal);
    num_key("集光模様", unless(crystal, "設定の品質の「クリスタル」が標準か高品質のときに使えます",
                               "クリスタルを通った光の強さ。集まった所の明るい模様と、影に付く色。0% でふつうの影"),
            &l.caustics, {1.0f, 0.0f, 1000.0f, "%.0f", "%"}, kDef.caustics, id + ".light.caustics");
    ui::end_disabled();
    ui::end_disabled();
    if (l.type == LightType::Point) ui::note("ポイントライトの影は 6 方向を調べるので、ほかのライトより重くなります");
}

// オブジェクトの影 (S4-6。Element 3D の物ごとの「影を落とす・受ける」と Matte Shadow)
void draw_object_shadow_section(ShadowFlags& f) {
    check("影を落とす", "ライトの影をほかのオブジェクトに落とします", &f.cast);
    ui::begin_disabled(f.only);
    bool receive = f.receive || f.only;
    if (check("影を受ける", f.only ? "影だけのときはいつも受けます" : "ほかのオブジェクトの影を受けます", &receive) && !f.only) {
        f.receive = receive;
    }
    ui::end_disabled();
    check("影だけ", "自分は見えず、受けた影だけを出します。床にすると背景に影を落とせます", &f.only);
}

//---------------------------------------------------------------------
//	読み込んだモデル (S4-7)
//---------------------------------------------------------------------
// 一覧から選ぶ (SelectChoice の値。名前と値が enum の並びと違う一覧)
bool select_row(const char* label, const char* help, int* value, const std::vector<SelectChoice>& choices) {
    const char* preview = "";
    for (const SelectChoice& c : choices) {
        if (c.value == *value) preview = c.label.c_str();
    }
    ui::prop_row(label, help);
    ImGui::PushID(label);
    bool changed = false;
    if (ui::begin_combo("##v", preview)) {
        for (const SelectChoice& c : choices) {
            if (ui::menu_item(c.label.c_str(), nullptr, c.value == *value) && c.value != *value) {
                *value = c.value;
                changed = true;
            }
        }
        ui::end_combo();
    }
    ImGui::PopID();
    track(changed);
    return changed;
}

// 質感の色 (sRGB で見せる。キーを打てる)
void material_color_row(Material& m, const char* label, const char* help) {
    key_row(label, help, m.id + ".base_color");
    ImGui::PushID(label);
    float rgb[3] = {text3d::linear_to_srgb(m.base_color.x), text3d::linear_to_srgb(m.base_color.y),
                    text3d::linear_to_srgb(m.base_color.z)};
    const float reset[3] = {1.0f, 1.0f, 1.0f};
    const ui::Edit e = ui::color_edit("##v", rgb, reset);
    if (e.changed) m.base_color = text3d::srgb_to_linear(Vec3{rgb[0], rgb[1], rgb[2]});
    ImGui::PopID();
    end_key_row();
    track(e);
}

// モデルのファイルを探して読む (見つからなければ null)
std::shared_ptr<const ModelFile> find_model_file(const Object& o) {
    const std::optional<FileStamp> stamp = find_asset(o.model.file, project_file());
    return stamp ? state().shapes.models.get(*stamp) : nullptr;
}

void draw_model_file_section(Object& o, const BuiltShape* shape) {
    ModelProps& m = o.model;
    const ModelFormat format = model_format_of(m.file.path);
    ui::prop_row("ファイル", "プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
    ui::value_text(m.file.empty() ? "(なし)" : m.file.path.c_str());
    if (ui::button("ファイルを選択...", "別のファイルに替えます。質感はファイルのものに読み直します")) {
        later([id = o.id] {
            const std::wstring chosen = choose_model_file();
            if (chosen.empty()) return;
            const std::string path = u8(chosen);
            const std::shared_ptr<const ModelFile> file = load_model(path);
            for (Object& x : g.scene.objects) {
                if (x.id != id) continue;
                x.model.file = make_asset_path(path, project_file());
                reload_model_materials(g.scene, x, *file);
                if (file->ok()) prune_mesh_slots(x, file->meshes);  // 新しいファイルに無いメッシュの割り当ては外す (M1-7)
            }
            structure_changed();
        });
    }
    ImGui::SameLine();
    if (ui::button("再読み込み", "ファイルを書き換えた・見つからなかったファイルを置いたときに読み直します")) {
        g.request_shapes = true;
        g.view_dirty = true;
    }
    if (!shape) {
        ui::note("読み込み中...");
    } else if (!shape->error.empty()) {
        ui::error((shape->error + " (代わりの箱を出しています)").c_str());
    } else if (shape->model) {
        const ModelFile& f = *shape->model;
        std::string info = model_format_label(f.format);
        if (f.format == ModelFormat::Svg) {
            info += "・図形 " + with_commas(f.svg.size());
        } else {
            info += "・" + with_commas(f.triangle_count) + " 三角形";
        }
        info += "・質感 " + std::to_string(f.materials.size());
        if (!f.meshes.empty()) info += "・メッシュ " + with_commas(f.meshes.size());
        ui::note(info.c_str());
        for (const std::string& n : f.notes) ui::warn(n.c_str());
    }
    check("大きさを合わせる",
          "一番長い辺を「大きさ」にし、形の中心を原点に置きます。オフにするとファイルの単位と原点のまま"
          " (別々に書き出した部品の位置関係が合います)",
          &m.fit);
    ui::begin_disabled(!m.fit);
    num("大きさ", m.fit ? "一番長い辺の長さ" : "「大きさを合わせる」がオフのときは使いません", &m.size,
        {1.0f, 0.0f, 100000.0f, "%.1f"}, 400.0f);
    ui::end_disabled();
    ui::begin_disabled(m.fit);
    const bool svg = format == ModelFormat::Svg;
    num("1 単位",
        m.fit ? "「大きさを合わせる」がオンのときは使いません"
        : svg ? "SVG の 1px をシーンのこの長さにします"
              : "ファイルの 1 単位 (glTF は 1m) をシーンのこの長さにします",
        &m.units, {0.1f, 0.001f, 100000.0f, "%.3f"}, svg ? 1.0f : 100.0f);
    ui::end_disabled();
    check("両面", "裏からも見えるようにします (面の向きがそろっていないモデル・薄い板)。ファイルで両面の質感は、オフでも裏から見えます",
          &m.double_sided);
}

// ベベルの行 (SVG のモデル・押し出しで共通。文字のダイアログと同じ項目)
void draw_bevel_rows(Object& o) {
    static const char* const kSides[] = {"なし", "前面のみ", "前後"};
    static const char* const kQuality[] = {"標準", "高", "最高"};
    static const std::vector<SelectChoice> profiles = bevel_profile_choices();
    const std::string& id = o.id;
    combo_enum("ベベルの向き", "角を削る面。前後なら奥の面の角も削ります (縁取りのベベルも)", &o.bevel.sides, kSides, 3);
    const bool on = o.bevel.sides != text3d::BevelSides::None;
    ui::begin_disabled(!on);
    int profile = bevel_profile_dialog_value(o.bevel.profile);
    if (select_row("ベベルの形", "角の削り方 (文字と同じ形)", &profile, profiles)) {
        o.bevel.profile = bevel_profile_from_dialog(profile);
    }
    num_key("ベベルの幅", "角を削る幅 (形の内側への量)", &o.bevel.width, {0.1f, 0.0f, 1000.0f, "%.1f"}, 0.0f,
            id + ".bevel.width");
    num_key("ベベルの深さ", "角を削る深さ (奥行きの方向の量)", &o.bevel.depth, {0.1f, 0.0f, 1000.0f, "%.1f"}, 0.0f,
            id + ".bevel.depth");
    combo_enum("ベベルの精度", "曲線とベベルの細かさ。高いほどきれいで重くなります", &o.bevel.quality, kQuality, 3);
    ui::end_disabled();
}

void draw_model_extrude_section(Object& o) {
    num_key("奥行き", "押し出す厚み", &o.model.depth, {0.5f, 0.0f, 100000.0f, "%.1f"}, 40.0f, o.id + ".model.depth");
    draw_bevel_rows(o);
}

// 質感スロットの名前 (質感 1〜。ファイルの質感の後ろに追加した分が続く) と、付いている質感の名前
std::string model_slot_title(const Object& o, std::size_t index) {
    const std::string* id = material_slot(const_cast<Object&>(o), kSlotModel + static_cast<int>(index));
    const Material* m = id && !id->empty() ? find_material(g.eval, *id) : nullptr;
    return "質感 " + std::to_string(index + 1) + ": " + (m ? (m->name.empty() ? "(名前なし)" : m->name) : index > 0 ? "質感 1 と同じ" : kNoMaterial);
}

// 選んだメッシュに質感を割り当てる (元のシーンで。Undo 1 回で戻る)
void assign_meshes_later(const std::string& object_id, std::vector<std::string> meshes, const MaterialDrag& drag) {
    later([object_id, meshes = std::move(meshes), drag] {
        for (Object& x : g.scene.objects) {
            if (x.id != object_id || meshes.empty()) continue;
            const std::string id = drag.make ? add_material(g.scene, *drag.make) : drag.id;
            if (!assign_mesh_material(g.scene, x, meshes, id).empty()) structure_changed();
            return;
        }
    });
}

// 直前の部品 (メッシュの行・割り当ての一覧) を、質感を落とす先にする
void mesh_drop_target(const Object& o, const std::vector<std::string>& meshes) {
    std::string payload;
    const ui::DropPeek peek = ui::drop_peek(kMaterialPayload, &payload);
    if (!peek.hovering || meshes.empty()) return;
    const std::optional<MaterialDrag> drag = parse_material_drag(payload);
    if (!drag) return;
    ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ui::color::accent,
                                        ui::px(ui::kRadiusFrame), 0, ui::px(ui::kLineBold));
    g.drop_hint = (meshes.size() == 1 ? meshes.front() : std::to_string(meshes.size()) + " 個のメッシュ") + " に割り当て" +
                  (drag->make ? " (新しい質感)" : "");
    if (peek.dropped) assign_meshes_later(o.id, meshes, *drag);
}

// 一覧の行を押したとき (Ctrl: 足す・外す、Shift: 前に押した行からの範囲。オブジェクトの一覧と同じ)
void click_mesh(const std::vector<std::string>& names, std::size_t index) {
    const ImGuiIO& io = ImGui::GetIO();
    const std::string& name = names[index];
    if (io.KeyShift) {
        const auto from = std::find(names.begin(), names.end(), g.mesh_anchor);
        std::size_t a = from == names.end() ? index : static_cast<std::size_t>(from - names.begin());
        std::size_t b = index;
        if (a > b) std::swap(a, b);
        if (!io.KeyCtrl) g.mesh_sel.clear();
        for (std::size_t i = a; i <= b; ++i) g.mesh_sel.insert(names[i]);
        return;
    }
    if (io.KeyCtrl) {
        if (g.mesh_sel.erase(name) == 0) g.mesh_sel.insert(name);
    } else {
        g.mesh_sel = {name};
    }
    g.mesh_anchor = name;
}

// メッシュの一覧と、選んだメッシュの質感 (M1-7)
void draw_model_mesh_section(Object& o, const ModelFile& file) {
    const std::vector<std::string>& names = file.meshes;
    const std::size_t files = o.model.materials.size();
    const std::vector<int> slots = model_mesh_slots(file, o.model);  // 空なら全部ファイルのまま
    const auto slot_of = [&](std::size_t mesh) { return mesh < slots.size() ? slots[mesh] : -1; };
    std::vector<std::string> titles;  // 追加したスロットの名前
    for (std::size_t i = 0; i < o.model.slots.size(); ++i) titles.push_back(model_slot_title(o, files + i));

    std::vector<std::string> picked;  // 選んだメッシュ (ファイルの順)
    int common = -2;                  // 選んだメッシュのスロット (-2 = まだ無い、-3 = ばらばら)
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (!g.mesh_sel.count(names[i])) continue;
        picked.push_back(names[i]);
        common = common == -2 || common == slot_of(i) ? slot_of(i) : -3;
    }
    ui::row_list("##meshes", static_cast<int>(names.size()), ui::kMeshListRows, [&](int row) {
        const auto i = static_cast<std::size_t>(row);
        const int s = slot_of(i);
        const bool selected = g.mesh_sel.count(names[i]) > 0;
        if (ui::list_item_sub(names[i].c_str(), s >= 0 ? titles[static_cast<std::size_t>(s)].c_str() : nullptr, selected)) {
            click_mesh(names, i);
            g.view_dirty = true;
        }
        // 選んだ行に落とせば選んだもの全部、ほかの行ならその 1 つ
        mesh_drop_target(o, selected ? picked : std::vector<std::string>{names[i]});
    });
    const std::string count = std::to_string(picked.size()) + " / " + std::to_string(names.size()) + " 個を選択";
    ui::note_inline("%s", count.c_str());
    ui::help_mark(
        "クリック: 選択\nCtrl+クリック: 追加・解除\nShift+クリック: 範囲を選択\n"
        "質感の一覧からドラッグ: その行 (選んだ行なら選んだもの全部) に割り当て");

    ui::prop_row("質感", "選んだメッシュの質感。割り当てたメッシュは、中の質感が何種類あっても 1 つの質感になります");
    ui::begin_disabled(picked.empty());
    const char* preview = picked.empty() ? "(メッシュを選択)" : common == -3 ? "(複数)" : common < 0 ? "ファイルの質感" : titles[static_cast<std::size_t>(common)].c_str();
    const auto to_slot = [&](std::string slot) {
        later([id = o.id, picked, slot = std::move(slot)] {
            for (Object& x : g.scene.objects) {
                if (x.id == id && assign_mesh_slot(x, picked, slot)) structure_changed();
            }
        });
    };
    if (ui::begin_combo("##mesh_material", preview)) {
        if (ui::menu_item("ファイルの質感", "割り当てを解除して、ファイルのとおりの質感に戻します", common == -1)) to_slot({});
        for (std::size_t i = 0; i < titles.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ui::menu_item(titles[i].c_str(), "追加した質感スロット", common == static_cast<int>(i))) to_slot(o.model.slots[i].id);
            ImGui::PopID();
        }
        ui::menu_separator();
        for (const Material& x : g.eval.materials) {
            if (is_reserved_material(x.id)) continue;
            ImGui::PushID(x.id.c_str());
            if (ui::menu_item(x.name.empty() ? "(名前なし)" : x.name.c_str())) assign_meshes_later(o.id, picked, {x.id, std::nullopt, x.name});
            ImGui::PopID();
        }
        if (ui::begin_submenu("プリセットから作る")) {
            constexpr const char* mesh_help = "プリセットの新しい質感を作って割り当てます";
            if (const UserPreset* p = user_preset_commands(mesh_help)) assign_meshes_later(o.id, picked, preset_drag(user_preset_key(*p)));
            if (const SelectChoice* c = builtin_preset_commands(mesh_help)) assign_meshes_later(o.id, picked, preset_drag(preset_key(c->value)));
            ui::end_submenu();
        }
        ui::end_combo();
    }
    ui::end_disabled();
    mesh_drop_target(o, picked);
}

// 追加した質感スロット (M1-7)。値は質感の一覧で選んで変える (左の絵を押す)
void draw_model_added_slots(Object& o, const ModelFile* file) {
    const std::size_t files = o.model.materials.size();
    for (std::size_t i = 0; i < o.model.slots.size(); ++i) {
        const std::string slot = o.model.slots[i].id;
        const auto users = std::count_if(o.model.meshes.begin(), o.model.meshes.end(), [&](const ModelMeshSlot& m) { return m.slot == slot; });
        const std::string title = model_slot_title(o, files + i) + " (追加)###model_slot_" + slot;
        if (!ui::section(title.c_str())) continue;
        ImGui::PushID(slot.c_str());
        slot_material_row(o, kSlotModel + static_cast<int>(files + i), "質感",
                          "この質感スロットに付ける質感。値は左の絵を押して変えます。下の質感の一覧からドラッグしても割り当てられます",
                          "質感 1 と同じ");
        ui::note_inline("メッシュ %d 個で使用", static_cast<int>(users));
        if (ui::button("質感スロットを削除", "使っているメッシュはファイルの質感に戻ります (質感は一覧に残ります)")) {
            later([id = o.id, slot] {
                for (Object& x : g.scene.objects) {
                    if (x.id == id && remove_model_slot(x, slot)) structure_changed();
                }
            });
        }
        ImGui::PopID();
    }
    const bool can = file && file->meshes.size() >= 2;
    ui::begin_disabled(!can);
    if (ui::button("質感スロットを追加", can ? "メッシュに割り当てるための質感スロットを足します。上の「メッシュ」で選んで割り当てます"
                                             : "メッシュが 2 つ以上あるモデルで使えます (SVG は色ごとの質感を使います)")) {
        later([id = o.id] {
            for (Object& x : g.scene.objects) {
                if (x.id == id && !add_model_slot(x).empty()) structure_changed();
            }
        });
    }
    ui::end_disabled();
}

void draw_model_material_sections(Object& o, const BuiltShape* shape) {
    static const std::vector<SelectChoice> presets = [] {
        std::vector<SelectChoice> c{{"ファイルの値", -1}};
        const std::vector<SelectChoice>& rest = preset_choices();
        c.insert(c.end(), rest.begin(), rest.end());
        return c;
    }();
    const ModelFile* file = shape && shape->model && shape->model->ok() ? shape->model.get() : nullptr;
    for (std::size_t i = 0; i < o.model.materials.size(); ++i) {
        Material* mat = nullptr;
        for (Material& x : g.eval.materials) {
            if (x.id == o.model.materials[i]) mat = &x;
        }
        char title[256];
        std::snprintf(title, sizeof(title), "質感 %zu: %s###model_material%zu", i + 1, mat ? mat->name.c_str() : i > 0 ? "質感 1 と同じ" : kNoMaterial, i);
        if (!ui::section(title, i < 3)) continue;
        ImGui::PushID(static_cast<int>(i));
        // 一覧の質感に付け替える (M1-3)。付け替え・プリセットで質感の並びが変わるので、下の項目は探し直す
        slot_material_row(o, kSlotModel + static_cast<int>(i), "質感",
                          "この質感の枠に付ける質感。下の質感の一覧からドラッグしても割り当てられます",
                          i > 0 ? "質感 1 と同じ" : nullptr);
        mat = nullptr;
        for (Material& x : g.eval.materials) {
            if (x.id == o.model.materials[i]) mat = &x;
        }
        if (!mat) {
            ui::note(i > 0 ? "割り当てなし (質感 1 と同じに描きます)" : "割り当てなし (白 (非金属) で描きます)。「質感を読み直し」で作り直せます");
            ImGui::PopID();
            continue;
        }
        text_row("名前", "質感の名前 (ファイルの質感の名前・SVG は色)", &mat->name);
        int current = mat->preset ? static_cast<int>(*mat->preset) : -1;
        if (select_row("種類", "ファイルの値のままか、プリセットの質感に替えます", &current, presets)) {
            Material n;
            if (current < 0) {
                n = model_file_material(file ? *file : ModelFile{}, i, o.model);
            } else {
                const auto preset = static_cast<text3d::MaterialPreset>(current);
                // カラーメタルは今の色を引き継ぐ (白い金属に色を掛ける)
                n = make_preset_material(mat->id, preset, 1.0f,
                                         preset == text3d::MaterialPreset::ColorMetal ? mat->base_color : Vec3{1.0f, 1.0f, 1.0f});
            }
            n.id = mat->id;
            n.name = mat->name;
            *mat = std::move(n);
        }
        const bool custom = !mat->preset;
        if (custom || *mat->preset == text3d::MaterialPreset::ColorMetal) {
            material_color_row(*mat, "色", custom ? "下地の色 (金属なら映り込みの色)" : "金属の色");
        }
        if (custom) {
            num_key("金属感", "0% = プラスチックなど、100% = 金属", &mat->metallic, percent(0.5f, 0.0f, 100.0f), 0.0f,
                    mat->id + ".metallic");
            num_key("粗さ", "0% = 鏡のようにくっきり映る、100% = つや消し", &mat->roughness, percent(0.5f, 0.0f, 100.0f),
                    0.5f, mat->id + ".roughness");
        }
        ImGui::PopID();
    }
    draw_model_added_slots(o, file);
    if (o.model.materials.size() > 1 || file) {
        if (ui::button("質感を読み直し", "質感をすべてファイルの値と画像に戻します。ファイルの質感の数が変わったときも合わせます")) {
            later([id = o.id] {
                for (Object& x : g.scene.objects) {
                    if (x.id != id) continue;
                    const std::shared_ptr<const ModelFile> f = find_model_file(x);
                    if (f && f->ok()) reload_model_materials(g.scene, x, *f);
                }
                structure_changed();
            });
        }
    }
}

//---------------------------------------------------------------------
//	押し出し (S6-1)
//---------------------------------------------------------------------
const char* extrude_size_help(ProfileKind kind) {
    return profile_uses_sides(kind) ? "外接円の幅・高さと、奥行き" : "幅・高さ・奥行き";
}

void draw_extrude_shape_section(Object& o) {
    ExtrudeProps& e = o.extrude;
    const std::string& id = o.id;
    static const char* kKinds[kProfileKindCount];
    if (!kKinds[0]) {
        for (int k = 0; k < kProfileKindCount; ++k) kKinds[k] = profile_kind_label(static_cast<ProfileKind>(k));
    }
    const ProfileKind before = e.kind;
    if (combo_enum("種類", "押し出す 2D の形", &e.kind, kKinds, kProfileKindCount) && e.kind != before) {
        const ExtrudeProps d = default_extrude(e.kind);
        if (!find_track(g.scene, id + ".extrude.size") && profile_uses_size(e.kind)) {
            e.size = {d.size.x, d.size.y, e.size.z};  // 奥行きはそのまま
        }
        if (profile_uses_sides(e.kind) && !profile_uses_sides(before)) e.sides = d.sides;
        if (e.kind == ProfileKind::Path && e.path.empty()) e.path = d.path;
        if (e.kind == ProfileKind::Path) open_path_editor(id);
    }
    const ExtrudeProps def = default_extrude(e.kind);
    if (e.kind == ProfileKind::Path) {
        // パスは描いた大きさのまま (幅・高さは使わない)。奥行きは大きさのキーの Z
        num_key("奥行き", "押し出す厚み。パスの大きさは描いた px のまま (拡大率で変えられます)", &e.size.z,
                {1.0f, 0.0f, 100000.0f, "%.1f", "px"}, def.size.z, id + ".extrude.size");
        ui::prop_row("パス", "点とハンドルで描いた輪郭。重なった輪郭は穴になります");
        if (ui::button("パスを編集", "パスの窓を開きます")) open_path_editor(id);
    } else {
        vec3_key("大きさ", extrude_size_help(e.kind), &e.size, {1.0f, 0.0f, 100000.0f, "%.1f", "px"}, def.size,
                 id + ".extrude.size");
    }
    const bool sides = profile_uses_sides(e.kind);
    ui::begin_disabled(!sides);
    int_num(e.kind == ProfileKind::Star ? "角の数" : "頂点の数", sides ? "多角形の頂点・星のとがった角の数" : "多角形・星だけで使います",
            &e.sides, 0.1f, kMinProfileSides, kMaxProfileSides, nullptr, def.sides);
    ui::end_disabled();
    const bool inner = profile_uses_inner(e.kind);
    ui::begin_disabled(!inner);
    num_key("内側の半径", inner ? "凹んだ角の位置 (外側の半径に対する割合)。小さいほど鋭い星" : "星だけで使います", &e.inner,
            {0.2f, 1.0f, 100.0f, "%.1f", "%"}, def.inner, id + ".extrude.inner");
    ui::end_disabled();
    const bool corner = profile_uses_corner(e.kind);
    ui::begin_disabled(!corner);
    num_key("角の丸め", corner ? "出た角も凹んだ角も、この半径で丸めます。大きすぎると収まる大きさに縮めます"
                               : "楕円には角がありません",
            &e.corner, {0.2f, 0.0f, 100000.0f, "%.1f", "px"}, 0.0f, id + ".extrude.corner");
    ui::end_disabled();
    num_key("枠", "外の形からこの太さだけ残して中を抜きます (額縁・リング)。0 で中まで", &e.frame,
            {0.2f, 0.0f, 100000.0f, "%.1f", "px"}, 0.0f, id + ".extrude.frame");
}

void draw_extrude_border_section(Object& o) {
    static const char* const kJoins[] = {"丸い", "とがった", "平ら"};  // ダイアログと同じ
    static const std::vector<SelectChoice> profiles = bevel_profile_choices();
    int count = static_cast<int>(o.borders.size());
    if (int_num("縁取りの数", "外側に重ねる縁の数 (内側から順)", &count, 0.05f, 0, text3d::kMaxBorderLayers, nullptr, 0)) {
        count = std::clamp(count, 0, text3d::kMaxBorderLayers);
        while (static_cast<int>(o.borders.size()) > count) o.borders.pop_back();
        while (static_cast<int>(o.borders.size()) < count) {
            Border b;
            b.width = 8.0f;
            o.borders.push_back(b);
        }
    }
    if (o.borders.empty()) return;
    combo_enum("縁取りの角", "縁の角の形", &o.border_join, kJoins, 3);
    for (std::size_t i = 0; i < o.borders.size(); ++i) {
        Border& b = o.borders[i];
        ImGui::PushID(static_cast<int>(i));
        char title[32];
        std::snprintf(title, sizeof(title), "縁取り%zu", i + 1);
        if (!ui::section(title, i < 2)) {
            ImGui::PopID();
            continue;
        }
        num_key("太さ", "縁の太さ (1 つ内側の縁からの幅)", &b.width, {0.1f, 0.0f, 1000.0f, "%.1f", "px"}, 8.0f,
                o.id + ".borders." + std::to_string(i) + ".width");
        num("奥ずらし", "内側の前面から、この縁の前面までの奥行き", &b.step_back, {0.1f, 0.0f, 1000.0f, "%.1f", "px"}, 2.0f);
        num("厚み", "縁の厚み。0 で押し出しの奥行きと同じ", &b.thickness, {0.1f, 0.0f, 100000.0f, "%.1f", "px"}, 0.0f);
        num("ベベル", "縁の角を削る幅と深さ。0 でなし", &b.bevel, {0.1f, 0.0f, 200.0f, "%.1f", "px"}, 0.0f);
        ui::begin_disabled(b.bevel <= 0.0f);
        int profile = bevel_profile_dialog_value(b.bevel_profile);
        if (select_row("ベベルの形", "縁の角の削り方", &profile, profiles)) b.bevel_profile = bevel_profile_from_dialog(profile);
        ui::end_disabled();
        ImGui::PopID();
    }
}

// 面・縁取りの質感 1 つ。same: 「前面と同じ」などの名前 (null なら選べない = 前面)
void draw_extrude_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "前面", "手前の面の質感。ほかの面の「前面と同じ」もこれ", nullptr);
    slot_material_row(o, kSlotBevel, "ベベル", "角を削った面の質感", "前面と同じ");
    slot_material_row(o, kSlotSide, "側面", "まわりの面の質感", "前面と同じ");
    slot_material_row(o, kSlotBack, "背面", "奥の面の質感", "側面と同じ");
    for (std::size_t i = 0; i < o.borders.size(); ++i) {
        char label[32];
        std::snprintf(label, sizeof(label), "縁取り%zu", i + 1);
        slot_material_row(o, kSlotBorder + static_cast<int>(i), label, "この縁の質感 (全部の面)", "前面と同じ");
    }
}

void draw_extrude_sections(Object& o) {
    if (ui::section("形")) draw_extrude_shape_section(o);
    if (ui::section("ベベル")) draw_bevel_rows(o);
    if (ui::section("縁取り")) draw_extrude_border_section(o);
    if (ui::section("質感")) draw_extrude_material_section(o);
}

//---------------------------------------------------------------------
//	回転体 (S6-3)
//---------------------------------------------------------------------
void draw_revolve_shape_section(Object& o) {
    RevolveProps& r = o.revolve;
    const std::string& id = o.id;
    ui::prop_row("断面", "回す線と輪郭 (パス)。縦の軸 (X = 0) の右側を使います。開いた線は厚みの無い面、閉じた輪郭は中の詰まった立体");
    if (ui::button("断面を編集", "パスの窓を開きます")) open_path_editor(id);
    num_key("角度", "回す角度。360 で一周。小さくすると切り口にふたをします (閉じた輪郭のとき)", &r.angle,
            {0.5f, 0.0f, 360.0f, "%.1f", "°"}, 360.0f, id + ".revolve.angle");
    int_num("分割", "一周を何面に分けるか。少ないと角のある柱・宝石のような形 (1 面が 30° を超えると平らな面)", &r.segments, 0.2f,
            kMinRevolveSegments, kMaxRevolveSegments, nullptr, RevolveProps{}.segments);
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(id) : nullptr;
    if (shape && !shape->error.empty()) ui::warn(shape->error.c_str());
}

void draw_revolve_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "表", "外側の面の質感。ほかの面の「表と同じ」もこれ", nullptr);
    slot_material_row(o, kSlotBack, "裏", "開いた線の内側 (裏) の面の質感", "表と同じ");
    slot_material_row(o, kSlotSide, "切り口", "角度が 360 より小さいときの、閉じた輪郭の切り口の質感", "表と同じ");
}

void draw_revolve_sections(Object& o) {
    if (ui::section("形")) draw_revolve_shape_section(o);
    if (ui::section("質感")) draw_revolve_material_section(o);
}

//---------------------------------------------------------------------
//	スイープ (S6-4)
//---------------------------------------------------------------------
void draw_sweep_shape_section(Object& o) {
    SweepProps& w = o.sweep;
    const std::string& id = o.id;
    ui::prop_row("レール", "断面を沿わせる線 (パス)。正面から見た平面に描きます。開いた線でも、閉じた輪でも");
    if (ui::button("レールを編集", "パスの窓でレールを開きます")) open_path_editor(id, 0);
    static const char* const kSections[kSweepSectionKindCount] = {"パス", "円"};
    combo_enum("断面", "レールに沿わせる形。パス = パスの窓で描いた形、円 = 半径の円 (丸い管。パスを描かずに作れます)",
               &w.section_kind, kSections, kSweepSectionKindCount);
    if (w.section_kind == SweepSectionKind::Circle) {
        num_key("半径", "円の断面の半径", &w.radius, {0.2f, kMinSweepRadius, 100000.0f, "%.1f", "px"}, 24.0f,
                id + ".sweep.radius");
    } else {
        ui::prop_row("断面のパス", "原点がレールの上の点、上が手前。閉じた輪郭は中の詰まった管、開いた線は帯");
        if (ui::button("断面を編集", "パスの窓で断面を開きます")) open_path_editor(id, 1);
    }
    check("端を丸める",
          "レールの端 (始め・終わり) の切り口を、断面を縮めながら閉じた丸い頭にします (円の断面なら半球。カプセルの形)。"
          "穴のある断面・開いた断面 (帯)・閉じた輪のレールを一周作るときは変わりません",
          &w.round_ends);
    num_key("始め", "レールのどこから作るか (長さの %)。キーで動かすと線が伸びるように出せます", &w.start,
            {0.2f, 0.0f, 100.0f, "%.1f", "%"}, 0.0f, id + ".sweep.start");
    num_key("終わり", "レールのどこまで作るか (長さの %)", &w.end, {0.2f, 0.0f, 100.0f, "%.1f", "%"}, 100.0f, id + ".sweep.end");
    num_key("ねじり", "レールの始めから終わりまでに断面を回す角度", &w.twist, {0.5f, -36000.0f, 36000.0f, "%.1f", "°"}, 0.0f,
            id + ".sweep.twist");
    num_key("終わりの大きさ", "レールの終わりの断面の大きさ。始めは 100% で、その間は長さに比例して変わります", &w.scale,
            {0.5f, 0.0f, 10000.0f, "%.1f", "%"}, 100.0f, id + ".sweep.scale");
    // 奥行き・巻き数 (12/22 螺旋)
    num_key("奥行き",
            "レールを 1 周 (開いた線は端から端まで) 進む間に奥へ進む量。0 なら正面の平面のまま。円のレールと巻き数で螺旋になります",
            &w.depth, {1.0f, -1000000.0f, 1000000.0f, "%.1f", "px"}, 0.0f, id + ".sweep.depth");
    num_key("巻き数", "閉じたレール (輪) を何周するか (1〜100。半端な数なら途中で終わる)。開いた線では使いません", &w.turns,
            {0.01f, 1.0f, kMaxSweepTurns, "%.2f", "周"}, 1.0f, id + ".sweep.turns");
    // 巻く半径 (M2-16)。閉じたレールだけ
    const bool open_rail = std::none_of(w.rail.begin(), w.rail.end(), [](const PathContour& c) { return c.closed; });
    static const char* const kOpenRail = "閉じたレール (輪) だけで使います。今のレールは開いた線です";
    const auto help = [open_rail](const char* text) { return open_rail ? kOpenRail : text; };
    ui::begin_disabled(open_rail);
    num_key("始めの半径", help("巻き始めの輪の大きさ。100% = 描いたレールのまま、0% = 輪の中心。断面の太さは変わりません"),
            &w.coil_start, {0.5f, 0.0f, kMaxSweepCoil, "%.1f", "%"}, 100.0f, id + ".sweep.coil_start");
    num_key("始めの長さ", help("始めの半径から描いた大きさになるまでの長さ (巻いた全体の %)"), &w.coil_start_range,
            {0.2f, kMinSweepCoilRange, 100.0f, "%.1f", "%"}, 50.0f, id + ".sweep.coil_start_range");
    num_key("終わりの半径", help("巻き終わりの輪の大きさ。100% = 描いたレールのまま、0% = 輪の中心。断面の太さは変わりません"),
            &w.coil_end, {0.5f, 0.0f, kMaxSweepCoil, "%.1f", "%"}, 100.0f, id + ".sweep.coil_end");
    num_key("終わりの長さ", help("描いた大きさから終わりの半径になるまでの長さ (巻いた全体の %)。100% で全体が円すいになります"),
            &w.coil_end_range, {0.2f, kMinSweepCoilRange, 100.0f, "%.1f", "%"}, 50.0f, id + ".sweep.coil_end_range");
    ui::end_disabled();
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(id) : nullptr;
    if (shape && !shape->error.empty()) ui::warn(shape->error.c_str());
}

void draw_sweep_material_section(Object& o) {
    slot_material_row(o, kSlotFront, "表", "外側の面の質感。ほかの面の「表と同じ」もこれ", nullptr);
    slot_material_row(o, kSlotBack, "裏", "開いた断面の裏側の面の質感", "表と同じ");
    slot_material_row(o, kSlotSide, "切り口", "閉じた断面の、レールの端 (始め・終わり) のふたの質感 (端を丸めるときは使いません)",
                      "表と同じ");
}

void draw_sweep_sections(Object& o) {
    if (ui::section("形")) draw_sweep_shape_section(o);
    if (ui::section("質感")) draw_sweep_material_section(o);
}

//---------------------------------------------------------------------
//	変形 (S6-5)
//---------------------------------------------------------------------
const char* deform_type_help(DeformType type) {
    switch (type) {
    case DeformType::Bend: return "軸に沿って弧に曲げます (アーチ・リング)";
    case DeformType::Twist: return "軸のまわりにねじります";
    case DeformType::Taper: return "軸に沿って先を細く (太く) します";
    case DeformType::Wave: return "軸に沿って波のようにうねらせます";
    case DeformType::Noise: return "ノイズの模様に沿って表面をでこぼこにします (岩・溶けた形)";
    case DeformType::Boolean: return "ほかの形で、ここまでの形をくり抜く・足す・重なった所だけ残す";
    case DeformType::Scatter: return "ここまでの形の写しを、範囲の中に大量に並べます (草・岩・木・星)";
    }
    return "";
}

// 向き (曲げ・波打ち) の説明。軸ごとに 0 度・90 度の向きが違う (deform_frame)
const char* deform_direction_help(DeformAxis axis) {
    switch (axis) {
    case DeformAxis::X: return "曲がる・ずれる向き。0 = 上、90 = 奥、180 = 下、-90 = 手前";
    case DeformAxis::Y: return "曲がる・ずれる向き。0 = 右、90 = 奥、180 = 左、-90 = 手前";
    case DeformAxis::Z: return "曲がる・ずれる向き。0 = 上、90 = 右、180 = 下、-90 = 左";
    }
    return "";
}

// 文字ごとのカーニング (M2-10): 選んでいる文字と、カーニングのある文字の横・縦 (キーを打てる)
void draw_kerning_section(const Object& shown) {
    sync_letters();
    Object* slot = kerning_slot(shown);
    ui::note("視点で文字を Shift+クリックして選び、ギズモの矢印で動かします。横はその文字から行の終わりまで、縦はその文字だけが動きます");
    if (!slot) return;
    const bool mine = g.letters_of == shown.id;
    std::vector<int> rows;
    if (mine) rows = g.letters;
    for (const LetterKern& l : slot->kerning.letters) rows.push_back(l.index);
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    if (rows.empty()) ui::note("カーニングのある文字はありません");
    static constexpr const char* kHelp =
        "横: この文字から行の終わりまでをずらす (カーニング)。縦: この文字だけを上下にずらす (ベースラインシフト、下が +)";
    const float zero[2] = {0.0f, 0.0f};
    for (const int i : rows) {
        ImGui::PushID(i);
        const bool picked = mine && std::binary_search(g.letters.begin(), g.letters.end(), i);
        const std::string label = (picked ? "● " : "") + letter_label(slot->kerning.text, i);
        LetterKern* l = find_kern(slot->kerning, i);
        float v[2] = {l ? l->x : 0.0f, l ? l->y : 0.0f};
        ui::Edit e;
        if (l) {
            key_row(label.c_str(), kHelp, shown.id + ".kern." + l->id);
            e = ui::drag_float2("##v", v, {0.5f, 0.0f, 0.0f, "%.1f", "px"}, zero);
            end_key_row();
        } else {
            ui::prop_row(label.c_str(), kHelp);
            e = ui::drag_float2("##v", v, {0.5f, 0.0f, 0.0f, "%.1f", "px"}, zero);
        }
        if (e.changed) {
            LetterKern& w = kern_at(slot->kerning, i);
            w.x = v[0];
            w.y = v[1];
        }
        track(e);
        ImGui::PopID();
    }
    const bool any_picked = mine && !g.letters.empty();
    ui::begin_disabled(slot->kerning.empty());
    if (ui::button("カーニングを削除", any_picked ? "選んでいる文字 (●) のカーニングとキーを消します"
                                                 : "すべての文字のカーニングとキーを消します")) {
        std::erase_if(slot->kerning.letters, [&](const LetterKern& x) {
            return !any_picked || std::binary_search(g.letters.begin(), g.letters.end(), x.index);
        });
        track(true);
    }
    ui::end_disabled();
}

const char* const kBooleanOpLabels[kBooleanOpCount] = {"引く", "足す", "重なり"};

// くり抜き・合体のモディファイア (M2-46) を足す: 新しい図形。すぐに動かせるように、くり抜く形を選ぶ
Body body_of(const Scene& scene, const Object& o, bool scattered);
void add_boolean_shape_later(const std::string& host, BasicShapeKind kind) {
    later([host, kind] {
        const Object* o = find_object(g.eval, host);
        if (!o) return;
        const std::string tool = add_boolean_shape(g.scene, host, kind, BooleanOp::Subtract, body_of(g.eval, *o, false).bounds);
        if (tool.empty()) return;
        g.collapsed.erase(host);  // 入れた先を開いて見せる
        select_object(tool);
        structure_changed();
    });
}
// ほかのオブジェクトを使う (見た目の場所を保って、host の中へ移す)
void add_boolean_object_later(const std::string& host, const std::string& tool) {
    later([host, tool] {
        const bool added = hierarchy_op(
            [&](Scene& s) { return !add_boolean_object(s, host, tool, BooleanOp::Subtract, g.time, host_controls()).empty(); });
        if (!added) return;
        g.collapsed.erase(host);
        select_object(tool);
    });
}

// 「モディファイアを追加」のメニュー
void add_modifier_menu(Object& o) {
    static const DeformType kTypes[] = {DeformType::Bend, DeformType::Twist, DeformType::Taper, DeformType::Wave,
                                        DeformType::Noise};
    static_assert(kMaxDeformers == 8 && kMaxBooleanSteps == 16, "下の説明の数と合わせる");
    const bool group = is_plain_group(o), scattered = scatter_step_count(o) > 0;
    const bool room = deform_count(o) < kMaxDeformers, usable = room && (!group || scattered);
    for (const DeformType t : kTypes) {
        if (ui::command(deform_type_label(t), nullptr,
                        !room     ? "曲げ・ねじり・先細り・波打ち・ノイズは、合わせて 8 つまでです"
                        : !usable ? "ふつうのグループでは、散布の並びに掛けます。先に「散布」を追加します"
                                  : deform_type_help(t),
                        usable)) {
            Deformer d = make_deformer(t);
            d.id = next_deformer_id(o.deforms);
            o.deforms.push_back(std::move(d));
            track(true);
        }
    }
    ui::menu_separator();
    static_assert(kMaxScatterSteps == 1, "下の説明の数と合わせる");
    const bool inside = in_boolean(o), first = scatter_step_count(o) < kMaxScatterSteps;
    if (ui::command(deform_type_label(DeformType::Scatter), nullptr,
                    inside  ? "くり抜き・合体の中の形では使えません。一番外の形かグループに追加します"
                    : first ? deform_type_help(DeformType::Scatter)
                            : "散布は 1 つまでです",
                    first && !inside) &&
        !add_scatter_step(o).empty()) {
        track(true);
    }
    if (group) {
        ui::command(deform_type_label(DeformType::Boolean), nullptr, "ふつうのグループでは使えません。グループの「くり抜き・合体」をオンにします", false);
        return;
    }
    if (boolean_step_count(o) >= kMaxBooleanSteps) {
        ui::command(deform_type_label(DeformType::Boolean), nullptr, "くり抜き・合体は 16 までです", false);
        return;
    }
    if (!ui::begin_submenu(deform_type_label(DeformType::Boolean))) return;
    for (int k = 0; k < kBasicShapeKindCount; ++k) {
        const auto kind = static_cast<BasicShapeKind>(k);
        const bool solid = kind != BasicShapeKind::Plane;
        if (ui::command(shape_kind_label(kind), nullptr,
                        solid ? "新しい図形でくり抜きます。図形はこのオブジェクトの中に入ります" : "厚みが無いので使えません", solid)) {
            add_boolean_shape_later(o.id, kind);
        }
    }
    const std::vector<std::string> others = boolean_tool_choices(g.eval, o);
    if (!others.empty()) ui::menu_separator();
    for (const std::string& id : others) {
        const Object* x = find_object(g.eval, id);
        const bool locked = is_locked(g.eval, *x);
        ImGui::PushID(id.c_str());
        if (ui::command(object_label(*x), nullptr,
                        locked ? "ロック中は使えません" : "このオブジェクトの中へ移して、くり抜きに使います (見た目の場所は変わりません)", !locked)) {
            add_boolean_object_later(o.id, id);
        }
        ImGui::PopID();
    }
    ui::end_submenu();
}

// prefix で始まる値にキーがあるか
bool has_keys_under(const std::string& prefix) {
    return std::any_of(g.scene.animation.begin(), g.scene.animation.end(),
                       [&](const Track& t) { return !t.keys.empty() && t.target.rfind(prefix, 0) == 0; });
}

// くり抜き・合体に使う形 o の注意 (隠れている・閉じていない・重なっていない)。d: o を使う段
void boolean_tool_notes(const Object& o, const Deformer& d) {
    if (!o.visible || !o.in_range) {
        ui::note(o.visible ? "出す範囲の外なので、今は組み合わせていません" : "「表示」がオフなので、組み合わせていません");
        return;
    }
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    if (!res) return;
    if (!res->is_closed(o.id)) {
        ui::warn("閉じた立体ではないので組み合わせに使えません (そのまま出します)");
        return;
    }
    const std::shared_ptr<const BuiltShape>* part = res->find(o.id);
    if (d.enabled && d.op == BooleanOp::Subtract && part && *part && (*part)->mesh && (*part)->mesh->empty()) {
        ui::note("元の形と重なっていないので、くり抜かれていません");
    }
}

// くり抜き・合体のモディファイアの中身
void draw_boolean_modifier(Deformer& d, const Object* tool) {
    combo_enum("組み合わせ方", "ここまでの形との組み合わせ方。引く = くり抜く、足す = 合体、重なり = 重なった所だけ残す", &d.op,
               kBooleanOpLabels, kBooleanOpCount);
    if (!tool) return;
    ui::prop_row("形", "組み合わせる形。一覧ではこのオブジェクトの中にあります。場所・大きさ・質感 (切り口の質感) はこの形の設定で変えます");
    if (ui::button(object_label(*tool), "この形を選びます")) later([id = tool->id] { select_object(id); });
    boolean_tool_notes(*tool, d);
}

// くり抜き・合体のモディファイアの結果と注意 (一番下に出す)
void draw_modifier_result(const Object& o) {
    const std::vector<BooleanStep> steps = boolean_steps(g.eval, o);
    if (steps.empty()) return;
    std::vector<std::string> parts;  // 組み合わせに使う形 (グループなら中の形も)
    for (const BooleanStep& s : steps) parts.push_back(s.tool->id);
    for (const Object* x : boolean_operands(g.eval.objects, o)) parts.push_back(x->id);
    parts = with_descendants(g.eval, parts);
    bool moving = std::any_of(parts.begin(), parts.end(), [](const std::string& id) { return has_keys_under(id + "."); });
    for (std::size_t i = 0; i < steps.back().index && !moving; ++i) moving = has_keys_under(o.id + ".deform." + o.deforms[i].id + ".");
    if (moving) ui::note("くり抜き・合体に使う形か、それより上の変形にキーがあるので、動いている間は形を計算し直します (重くなります)。");
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    if (!res) return;
    if (!res->is_closed(o.id)) ui::warn("閉じた立体ではないので、くり抜き・合体を使えません (組み合わせずにそのまま出します)");
    if (!res->ok || root.object->id != o.id) return;
    char buf[96];
    std::snprintf(buf, sizeof(buf), "三角形 %zu・組み合わせ %.1f ms", res->triangles, res->build_ms);
    ui::note(buf);
}

// 散布の結果: 置けた写しの数と、描く三角形の合計 (組み合わせた形は中の形の分も)
struct ScatterTotal {
    std::size_t copies = 0, triangles = 0;
    std::size_t preview_copies = 0, preview_triangles = 0;  // 「プレビューの数」(M2-53) で減らした分
    std::size_t scene_triangles = 0;  // シーンの散布全部の分
    bool shapes = false;              // 並べる形がある
    bool cut = false;                 // 散布の中の散布が多すぎて切った
};
ScatterTotal scatter_total(const Object& host) {
    ScatterTotal t;
    const SceneIds ids(g.eval);
    SceneCopies scattered(g.eval, worker_shape, &ids);
    const bool group = is_plain_group(host);
    for (const Object& x : g.eval.objects) {
        if (!g.worker || !has_shape(x) || !is_visible(g.eval, x, &ids)) continue;
        const std::shared_ptr<const BuiltShape> shape = g.worker->shape(x.id);
        if (!shape || !shape->mesh || shape->mesh->empty()) continue;
        const std::shared_ptr<const CopyList> copies = scattered.get_all(x, *shape->mesh);
        const bool cut = scattered.cut();
        if (!copies) continue;
        const std::size_t triangles = copies->items.size() * shape->mesh->triangle_count;
        t.scene_triangles += triangles;
        const Object* root = stack_root(g.eval, x, &ids).object;
        if (group ? !is_ancestor(g.eval, host.id, x.id) : (root ? root : &x)->id != host.id) continue;
        t.shapes = true;
        t.triangles += triangles;
        if (const auto shown = scattered.get(x, *shape->mesh)) t.preview_triangles += shown->items.size() * shape->mesh->triangle_count;
        t.cut = t.cut || cut;
    }
    if (t.shapes) {
        t.copies = scattered.placed(host);
        const Deformer* step = scatter_step(host);
        t.preview_copies = step ? preview_copy_count(step->scatter.preview, t.copies) : t.copies;
    }
    return t;
}

// 散布で置く面 (M2-50): 一覧から選ぶ。置けないものは薄くして理由を出す
void scatter_surface_row(const Object& o, ScatterSettings& s) {
    const Object* now = find_object(g.eval, s.surface);
    ui::prop_row("置く面", "写しを置くオブジェクト。グループなら、中の見えている形全部に置きます。表示をオフにしても置けます");
    if (!ui::begin_combo("##scatter_surface", now ? object_label(*now) : "未選択")) return;
    const Object* host = find_object(g.eval, o.id);
    const SceneIds ids(g.eval);
    bool changed = false;
    for (const TreeRow& row : tree_rows(g.eval)) {  // 開いたときだけ作る
        const Object& x = g.eval.objects[row.index];
        if (x.id == o.id || !(has_shape(x) || is_group(x))) continue;
        std::string name;
        for (int i = 0; i < row.depth; ++i) name += "　";  // 一覧と同じ字下げ
        name += object_label(x);
        const bool usable = host && can_scatter_on(g.eval, *host, x, &ids);
        ImGui::PushID(x.id.c_str());
        ui::begin_disabled(!usable);
        if (ui::menu_item(name.c_str(), usable ? nullptr : "散布したものと、このオブジェクトの中のもの・くり抜き・合体に使っている形には置けません", now == &x) && now != &x) {
            s.surface = x.id;
            changed = true;
        }
        ui::end_disabled();
        ImGui::PopID();
    }
    ui::end_combo();
    if (changed) track(true);
}

// 散布で、表面に置くときの設定 (M2-50)
void draw_scatter_surface(const Object& o, ScatterSettings& s, const ScatterSettings& r, const std::string& key) {
    static const char* const kFacings[kSurfaceFacingCount] = {surface_facing_label(SurfaceFacing::All), surface_facing_label(SurfaceFacing::Up),
                                                              surface_facing_label(SurfaceFacing::Front)};
    static const char* const kContacts[kSurfaceContactCount] = {
        surface_contact_label(SurfaceContact::Bottom), surface_contact_label(SurfaceContact::Back), surface_contact_label(SurfaceContact::Pivot)};
    scatter_surface_row(o, s);
    combo_enum("面の向き", "上 = 上を向いた面 (地面・岩の上)、正面 = 置く面のオブジェクトの正面 (文字の前面)、すべて = 全部の面", &s.facing, kFacings,
               kSurfaceFacingCount);
    const bool limited = s.facing != SurfaceFacing::All;
    ui::begin_disabled(!limited);
    num_key("傾きの上限", unless(limited, "「面の向き」が「すべて」のときは使いません", "「面の向き」から、この角度まで傾いた面に置きます"), &s.slope,
            {0.5f, 0.0f, 180.0f, "%.1f", "°"}, r.slope, key + "slope");
    ui::end_disabled();
    num_key("面に沿わせる", "100% で面に垂直に立てます。0% では、傾いた面でもまっすぐ上に立てます", &s.align, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, r.align,
            key + "align");
    combo_enum("付ける所", "写しのどこを面に付けるか。底 = 面に立てる、背面 = 面に貼る (平らな星や文字)、ピボット = ピボットを面の上に置く", &s.contact, kContacts,
               kSurfaceContactCount);
    num_key("面からの高さ", "面から離す距離。負の値で埋めます", &s.lift, {0.5f, -100000.0f, 100000.0f, "%.1f", "px"}, r.lift, key + "lift");
}

// グループの散布で、中の物の並べ方 (M2-51)
void draw_scatter_group(const Object& o, ScatterSettings& s) {
    static const char* const kWays[] = {"まとめる", "混ぜる"};
    int way = s.mix ? 1 : 0;
    ui::prop_row("中の並べ方", "まとめる = 中の物を 1 組のまま並べる (幹 + 葉の木など)、混ぜる = 写しごとに、中の物から 1 つを選んで並べる (草・石・花など。グループの中での位置は使いません)");
    const ui::Edit e = ui::combo("##scatter_mix", &way, kWays, 2);
    if (e.changed) s.mix = way == 1;
    track(e);
    if (!s.mix) return;
    for (const Object* c : mix_choices(g.eval, o)) {
        const auto it = std::find_if(s.weights.begin(), s.weights.end(), [&](const MixWeight& w) { return w.object == c->id; });
        float v = it == s.weights.end() ? 1.0f : it->weight;
        ImGui::PushID(c->id.c_str());
        const std::string name = object_label(*c);  // 長い名前は列に収まらないので、説明にも出す
        const std::string tip = "「" + name + "」が選ばれる割合。ほかの物との比で決まります (2 なら、1 の物の 2 倍)。0 で置きません";
        if (num(("割合: " + name).c_str(), tip.c_str(), &v, {0.02f, 0.0f, 1000.0f, "%.2f"}, 1.0f)) {
            if (it != s.weights.end()) it->weight = v;
            else s.weights.push_back({c->id, v});
        }
        ImGui::PopID();
    }
}

// 散布のモディファイア (M2-49) の中身。key: キーの名前の始め
void draw_scatter_modifier(const Object& o, Deformer& d, const Deformer& def, const std::string& key) {
    static const char* const kAreas[kScatterAreaCount] = {scatter_area_label(ScatterArea::Box), scatter_area_label(ScatterArea::Cylinder),
                                                          scatter_area_label(ScatterArea::Sphere), scatter_area_label(ScatterArea::Surface)};
    static const char* const kBy[] = {"数", "密度"};
    ScatterSettings& s = d.scatter;
    const ScatterSettings& r = def.scatter;
    const ui::Num angle{0.5f, -36000.0f, 36000.0f, "%.1f", "°"}, length{1.0f, 0.0f, 100000.0f, "%.1f", "px"};
    const bool group = is_plain_group(o);
    if (group) draw_scatter_group(o, s);
    combo_enum("範囲の形", "写しを並べる範囲の形。直方体・円柱・球の真ん中はピボットです。オブジェクトの表面 = ほかのオブジェクトの上に置きます", &s.area, kAreas,
               kScatterAreaCount);
    const bool surface = s.on_surface();
    if (surface) {
        draw_scatter_surface(o, s, r, key);
    } else {
        vec3_key("範囲", "範囲の横・縦・奥行き。縦を 0 にすると平らな地面に並びます (「ピボットを底へ」で底がそろいます)", &s.size, length, r.size,
                 key + "size");
    }
    int by = s.by_density ? 1 : 0;
    ui::prop_row("数の決め方", surface ? "数 = 決まった数だけ置く、密度 = 置く面の広さに合わせて数を決める"
                                       : "数 = 決まった数だけ置く、密度 = 範囲の広さに合わせて数を決める");
    const ui::Edit e = ui::combo("##scatter_by", &by, kBy, 2);
    if (e.changed) s.by_density = by == 1;
    track(e);
    if (s.by_density) {
        num_key("密度", surface ? "面の 100 px の正方形の中に置く数"
                                 : "100 px の立方体の中に置く数 (範囲に厚みの無い向きがあれば、100 px の正方形の中の数)", &s.density,
                {0.01f, 0.0f, 10000.0f, "%.2f", "個"}, r.density, key + "density");
    } else {
        num_key("数", "置く数。増やしても、前からある写しは動きません", &s.count, {0.5f, 0.0f, static_cast<float>(kMaxCopies), "%.0f", "個"},
                r.count, key + "count");
    }
    num_key("間隔", "写しの場所どうしを、これより近づけません (大きさは見ません)。入りきらない分は置きません", &s.spacing, length, r.spacing,
            key + "spacing");
    int_num("乱数", "並び方を変える番号。場所・回転・大きさが別の並びになります", &s.seed, 0.2f, 1, 100000, nullptr, r.seed);
    vec3_key("回転", "写し全部を、同じだけその場で回します", &s.rotation, angle, r.rotation, key + "rotation");
    vec3_key("ランダム回転", "写しごとに、± この角度までばらばらに回します", &s.rotation_random, angle, r.rotation_random, key + "rotation_random");
    const ui::Num scale = {0.5f, 0.0f, 100000.0f, "%.1f", "%"};
    num_key("最小の拡大率", "写しごとの大きさを、最小と最大の間でばらばらにします", &s.scale_min, scale, r.scale_min, key + "scale_min");
    num_key("最大の拡大率", "写しごとの大きさを、最小と最大の間でばらばらにします", &s.scale_max, scale, r.scale_max, key + "scale_max");
    num("プレビューの数", "プレビューで描く写しの割合。出力では全部描きます", &s.preview,
        {0.5f, 1.0f, 100.0f, "%.0f", "%"}, r.preview);
    if (in_boolean(o)) {
        ui::warn("くり抜き・合体の中の形なので、この散布は使いません。一番外の形かグループに追加します");
        return;
    }
    const Object* shown = find_object(g.eval, o.id);
    if (!shown || !d.enabled) return;
    if (surface) {
        if (s.surface.empty()) {
            ui::note(group ? "「置く面」を選びます。選ぶまでは、元の 1 組だけを描きます" : "「置く面」を選びます。選ぶまでは、元の 1 つだけを描きます");
            return;
        }
        if (!scatter_surface_object(g.eval, *shown, s)) {
            ui::warn("「置く面」が散布してあるか、このオブジェクトの中にあるか、くり抜き・合体に使われているので置けません。散布せずに描きます");
            return;
        }
    }
    const ScatterTotal total = scatter_total(*shown);
    if (!total.shapes) {  // 形がまだ無い
        if (group) ui::note("グループの中に、見えている形がありません");
        return;
    }
    const int target = scatter_target(s);
    char buf[160];
    if (surface) {
        if (total.copies == 0) ui::note("置ける面がありません。「面の向き」か「傾きの上限」を変えると置けます");
        else if (static_cast<int>(total.copies) < target) {
            std::snprintf(buf, sizeof(buf), "%d 個のうち %zu 個を置いています (間隔が広いか、向きの合う面が少ないため)", target, total.copies);
            ui::note(buf);
        } else if (s.by_density && total.copies >= static_cast<std::size_t>(kMaxCopies)) {
            std::snprintf(buf, sizeof(buf), "写しは %d 個までです", kMaxCopies);
            ui::warn(buf);
        }
    }
    if (total.copies == 0 && (target > 0 || surface)) return;  // 置ける所が無い
    std::snprintf(buf, sizeof(buf), "写し %zu 個・三角形の合計 %zu", total.copies, total.triangles);
    ui::note(buf);
    if (total.preview_triangles < total.triangles) {
        std::snprintf(buf, sizeof(buf), "プレビュー: 写し %zu 個・三角形 %zu", total.preview_copies, total.preview_triangles);
        ui::note(buf);
    }
    if (!surface && static_cast<int>(total.copies) < target) {
        std::snprintf(buf, sizeof(buf), "間隔が広くて入りきらないので、%d 個のうち %zu 個を置いています", target, total.copies);
        ui::note(buf);
    }
    if (s.by_density && scatter_density_count(s) > kMaxCopies) {
        std::snprintf(buf, sizeof(buf), "写しは %d 個までです (この密度では %.0f 個)", kMaxCopies, scatter_density_count(s));
        ui::warn(buf);
    }
    if (total.cut) {
        std::snprintf(buf, sizeof(buf), "散布の中の散布は、1 つの形で %zu 個までです。入りきらない分は描きません", kMaxNestedCopies);
        ui::warn(buf);
    }
    constexpr std::size_t kHeavyTriangles = 3000000;
    if (total.triangles > kHeavyTriangles) ui::warn("三角形の合計が多いので重くなります。数か、形の細かさ (分割・ベベルの段) を減らすと軽くなります。プレビューだけなら「プレビューの数」を下げます");
    if (g.has_host_time && g.host_time.host_space && total.scene_triangles > kHostCopyTriangles) {
        std::snprintf(buf, sizeof(buf), "3D配置では、シーンの散布の三角形を合わせて %zu までに減らして描きます", kHostCopyTriangles);
        ui::warn(buf);
    }
}

// モディファイア: 変形 (S6-5) と「くり抜き・合体」(M2-46)・「散布」(M2-49)。上から順に掛かる
void draw_modifier_section(Object& o) {
    static const char* const kAxes[] = {"X", "Y", "Z"};
    std::vector<Deformer>& list = o.deforms;
    if (ui::button("モディファイアを追加", "種類を選んで追加します。上から順に掛かります")) ui::open_menu("##add_modifier");
    if (ui::begin_menu("##add_modifier")) {
        add_modifier_menu(o);
        ui::end_menu();
    }
    if (list.empty()) {
        ui::note(is_plain_group(o) ? "まだありません。「散布」で、中の物をまとめて、または混ぜて大量に並べます。"
                 : has_shape(o)    ? "まだありません。曲げ・ねじり・先細り・波打ち・ノイズ・くり抜き・合体・散布を、好きな順に重ねます。"
                                   : "まだありません。組み合わせた形全体に、変形・くり抜き・合体・散布を、好きな順に重ねます。");
        return;
    }
    int remove = -1, move_up = -1;
    const Deformer* scatter = in_boolean(o) ? nullptr : scatter_step(o);
    const std::size_t scatter_at = scatter ? static_cast<std::size_t>(scatter - list.data()) : list.size();
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        Deformer& d = list[static_cast<std::size_t>(i)];
        const Deformer def = make_deformer(d.type);
        const Object* tool = d.combines() ? find_object(g.eval, d.object) : nullptr;
        ImGui::PushID(d.id.c_str());
        std::string title = std::to_string(i + 1) + ". " + deform_type_label(d.type);
        if (tool) title += std::string(" (") + object_label(*tool) + ")";
        title += std::string(d.enabled ? "" : " (オフ)") + "###deform";
        if (!ui::section(title.c_str())) {
            ImGui::PopID();
            continue;
        }
        check("使う",
              d.combines()   ? "オフにすると、組み合わせず、組み合わせる形も描きません"
              : d.scatters() ? "オフにすると、写しを並べず、元のまま 1 つ描きます"
                             : "オフにすると、この変形を掛けません",
              &d.enabled);
        // 散布は、くり抜き・合体より後ろにだけ置ける (M2-49)
        const auto at = static_cast<std::size_t>(i);
        const bool up = can_move_step(o, at, -1), down = can_move_step(o, at, 1);
        const bool group = is_plain_group(o);
        const char* const kOrder = group ? "ふつうのグループでは、変形は散布より下にだけ置けます" : "散布は、くり抜き・合体より下にだけ置けます";
        ui::begin_disabled(!up);
        if (ui::small_button("上へ", !up && i > 0 ? kOrder : "先に掛けます")) move_up = i;
        ui::end_disabled();
        ImGui::SameLine();
        ui::begin_disabled(!down);
        if (ui::small_button("下へ", !down && at + 1 < list.size() ? kOrder : "後に掛けます")) move_up = i + 1;
        ui::end_disabled();
        ImGui::SameLine();
        if (ui::small_button("削除", d.combines()   ? "組み合わせをやめます。形は、中のふつうのオブジェクトとして残ります"
                                     : d.scatters() ? "散布とそのキーを消します (写しを並べる前に戻ります)"
                                                    : "この変形とそのキーを消します")) {
            remove = i;
        }
        const std::string key = o.id + ".deform." + d.id + ".";
        if (group && !d.scatters() && at <= scatter_at) {
            ui::note("ふつうのグループでは使いません。「くり抜き・合体」をオンにするか、変形なら散布より下に追加すると使えます");
        }
        if (!d.deforms()) {
            if (d.combines()) draw_boolean_modifier(d, tool);
            else draw_scatter_modifier(o, d, def, key);
            ImGui::PopID();
            continue;
        }
        if (at > scatter_at) ui::note("散布より下なので、写しの場所と向きに掛けます (写し 1 つずつの形は変えません)");
        if (d.type != DeformType::Noise) {
            combo_enum("軸", "変形の軸 (形の座標)。この向きに沿って曲げ・ねじり・先細り・波打ちが変わります", &d.axis, kAxes, 3);
        }
        const ui::Num angle{0.5f, -36000.0f, 36000.0f, "%.1f", "°"};
        switch (d.type) {
        case DeformType::Bend:
            num_key("角度", "基点から両端までで曲げる角度の合計。360 で輪、負で逆へ", &d.amount, angle, def.amount, key + "amount");
            num_key("向き", deform_direction_help(d.axis), &d.direction, angle, def.direction, key + "direction");
            break;
        case DeformType::Twist:
            num_key("角度", "形の端から端までで回す角度。基点は回りません", &d.amount, angle, def.amount, key + "amount");
            break;
        case DeformType::Taper:
            num_key("強さ", "基点から形の長さ 1 つ分離れた所で縮む割合 (基点の両側とも)。100 で点、負で太く", &d.amount,
                    {0.5f, -1000.0f, 1000.0f, "%.1f", "%"}, def.amount, key + "amount");
            break;
        case DeformType::Wave:
            num_key("振幅", "波の高さ", &d.amount, {0.5f, -10000.0f, 10000.0f, "%.1f", "px"}, def.amount, key + "amount");
            num_key("波長", "1 つの波の長さ", &d.wavelength, {1.0f, 1.0f, 100000.0f, "%.1f", "px"}, def.wavelength,
                    key + "wavelength");
            num_key("位相", "波をずらす角度。キーで動かすと波が流れます", &d.phase, angle, def.phase, key + "phase");
            num_key("向き", deform_direction_help(d.axis), &d.direction, angle, def.direction, key + "direction");
            break;
        case DeformType::Noise: {
            static const char* const kKinds[] = {"なめらか", "とがり"};
            const ui::Num shift{1.0f, -100000.0f, 100000.0f, "%.1f", "px"};
            combo_enum("種類", "なめらか = 丸い盛り上がりとへこみ、とがり = 尾根のようにとがった山 (手前・上・右の面に出ます。反対側は谷)",
                       &d.noise, kKinds, 2);
            num_key("強さ", "表面をずらす量。0 で元の形", &d.amount, {0.5f, -10000.0f, 10000.0f, "%.1f", "px"}, def.amount,
                    key + "amount");
            num_key("大きさ", "でこぼこ 1 つの大きさ", &d.wavelength, {1.0f, 1.0f, 100000.0f, "%.1f", "px"}, def.wavelength,
                    key + "wavelength");
            int_num("細かさ", "細かいでこぼこを重ねる段の数。増やすと三角形が増えて重くなります", &d.detail, 0.05f, 1,
                    text3d::kMaxNoiseDetail, "", def.detail);
            num_key("変化", "でこぼこの形を変える角度。キーで動かすとうごめき、360 でちょうど元に戻ります", &d.phase, angle, def.phase,
                    key + "phase");
            vec3_key("ずらし", "でこぼこの模様の位置。キーで動かすと模様が表面を流れます", &d.offset, shift, def.offset,
                     key + "offset");
            vec3_key("軸ごとの強さ", "X・Y・Z の向きへずらす割合。前面だけをでこぼこにするときは X と Y を 0 にします", &d.axes,
                     {0.5f, -1000.0f, 1000.0f, "%.0f", "%"}, def.axes, key + "axes");
            break;
        }
        case DeformType::Boolean:
        case DeformType::Scatter: break;  // 上で出した
        }
        if (d.type == DeformType::Noise) {  // 基点は無い
            ImGui::PopID();
            continue;
        }
        num_key("基点", d.type == DeformType::Wave ? "波の始まる所 (形の範囲の %。0 = 始め、50 = 中心、100 = 終わり)"
                                                   : "動かない所 (形の範囲の %。0 = 始め、50 = 中心、100 = 終わり)",
                &d.base, {0.2f, -1000.0f, 1000.0f, "%.1f", "%"}, def.base, key + "base");
        ImGui::PopID();
    }
    if (move_up > 0) {
        std::swap(list[static_cast<std::size_t>(move_up - 1)], list[static_cast<std::size_t>(move_up)]);
    } else if (remove >= 0) {
        list.erase(list.begin() + remove);
    }
    if (move_up > 0 || remove >= 0) track(true);
    draw_modifier_result(o);
}

//---------------------------------------------------------------------
//	くり抜き・合体 (S6-6)
//---------------------------------------------------------------------
const char* const kBooleanOpHelp =
    "上の形 (ここまでに組み合わせた形) との組み合わせ方。引く = くり抜く、足す = 合体、重なり = 重なった所だけ残す";

// くり抜き・合体のグループの中の形の順番を 1 つ上 (step < 0)・下へ (一番上の形が元)。間にある、組み合わせない物は飛び越す
void move_operand_later(const std::string& id, int step) {
    later([id, step] {
        hierarchy_op([&](Scene& s) {
            const auto place = [&] {
                const Object* o = find_object(s, id);
                const Object* grp = o ? find_object(s, o->parent) : nullptr;
                if (!grp) return std::ptrdiff_t{-1};
                const std::vector<const Object*> ops = boolean_operands(s.objects, *grp);
                return std::find(ops.begin(), ops.end(), o) - ops.begin();
            };
            const std::ptrdiff_t before = place();
            bool moved = false;
            while (move_among_siblings(s, id, step)) {
                moved = true;
                if (place() != before) break;
            }
            return moved;
        });
    });
}

// くり抜き・合体のグループの中の形 1 つの行 (組み合わせ方・並び)。index: 中の形の順番 (0 = 元)
void draw_boolean_operand_rows(Object& o, std::size_t index, std::size_t count, const BooleanShapes* res) {
    if (index == 0) {
        ui::prop_row("組み合わせ方", "一番上の形が元です。下の形をここから引く・足す・重ねます");
        ui::value_text("元");
    } else {
        combo_enum("組み合わせ方", kBooleanOpHelp, &o.boolean_op, kBooleanOpLabels, kBooleanOpCount);
    }
    ui::prop_row("並び", "一覧の中の順番。一番上の形が元になり、上から順に組み合わせます");
    ui::begin_disabled(index == 0);
    if (ui::small_button("上へ", "1 つ上へ (一番上にすると元になります)")) move_operand_later(o.id, -1);
    ui::end_disabled();
    ImGui::SameLine();
    ui::begin_disabled(index + 1 >= count);
    if (ui::small_button("下へ", "1 つ下へ")) move_operand_later(o.id, 1);
    ui::end_disabled();
    if (res && !res->is_closed(o.id)) {
        ui::warn(index == 0 ? "閉じた立体ではないので元にできません (組み合わせずにそのまま出します)"
                            : "閉じた立体ではないので組み合わせに使えません (そのまま出します)");
    }
}

// くり抜き・合体の中の形か: グループの中 (S6-6)・親のモディファイアの「くり抜き・合体」で使う形かグループ (M2-46・47。オフのものも)
bool in_boolean(const Object& o) {
    if (is_boolean_operand(g.eval, o)) return true;
    const Object* host = o.parent.empty() ? nullptr : find_object(g.eval, o.parent);
    return host && can_combine(*host) && can_combine(o) && boolean_step_of(*host, o.id) >= 0;
}

// くり抜き・合体の中の形の設定 (右の設定の「くり抜き・合体」)
void draw_boolean_operand_section(Object& o) {
    Object* grp = eval_object(o.parent);
    if (!grp) return;
    if (const int step = boolean_step_of(*grp, o.id); step >= 0) {
        Deformer& d = grp->deforms[static_cast<std::size_t>(step)];
        combo_enum("組み合わせ方", "元の形との組み合わせ方。引く = くり抜く、足す = 合体、重なり = 重なった所だけ残す", &d.op, kBooleanOpLabels,
                   kBooleanOpCount);
        check("使う", "オフにすると、組み合わせず、この形も描きません", &d.enabled);
        ui::prop_row("元の形", "この形でくり抜く・足す相手。掛ける順番は、元の形の「モディファイア」で変えます");
        if (ui::button(object_label(*grp), "元の形を選びます")) later([id = grp->id] { select_object(id); });
        boolean_tool_notes(o, d);
        return;
    }
    const std::vector<const Object*> ops = boolean_operands(g.eval.objects, *grp);
    const auto it = std::find_if(ops.begin(), ops.end(), [&](const Object* x) { return x->id == o.id; });
    if (it == ops.end()) return;
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    draw_boolean_operand_rows(o, static_cast<std::size_t>(it - ops.begin()), ops.size(), res.get());
}

// くり抜き・合体のグループの設定: オン・オフと、中の形の一覧 (組み合わせ方・並び)・結果
void draw_boolean_group_section(Object& o) {
    check("くり抜き・合体", "中の形を、一番上の形から順に引く・足す・重ねて 1 つの形にします。オフでふつうのグループ", &o.boolean);
    if (!o.boolean) return;
    const std::vector<const Object*> ops = boolean_operands(g.eval.objects, o);
    if (ops.empty()) {
        ui::note("中に形がありません。一覧で形をこの行へドラッグすると中に入ります。");
        return;
    }
    const StackRoot root = stack_root(g.eval, o);
    const std::shared_ptr<const BooleanShapes> res = g.worker && root.object ? g.worker->boolean(root.object->id) : nullptr;
    const bool whole = root.object && root.object->id == o.id && boolean_steps(g.eval, o).empty();  // 段があれば、モディファイアの欄に出す
    std::vector<std::string> ids;
    ids.reserve(ops.size());
    for (const Object* x : ops) ids.push_back(x->id);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        Object* x = eval_object(ids[i]);
        if (!x) continue;
        ImGui::PushID(x->id.c_str());
        char title[160];
        std::snprintf(title, sizeof(title), "%zu. %s%s###operand", i + 1, x->name.empty() ? "(名前なし)" : x->name.c_str(),
                      i == 0 ? " (元)" : "");
        if (ui::section(title)) draw_boolean_operand_rows(*x, i, ids.size(), res.get());
        ImGui::PopID();
    }
    if (ops.size() == 1) ui::note("形が 1 つだけです。2 つめの形から組み合わせます。");
    if (res && res->ok && whole) {
        char buf[96];
        std::snprintf(buf, sizeof(buf), "三角形 %zu・組み合わせ %.1f ms", res->triangles, res->build_ms);
        ui::note(buf);
    }
}

void draw_model_sections(Object& o) {
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(o.id) : nullptr;
    if (ui::section("モデル")) draw_model_file_section(o, shape.get());
    if (model_format_of(o.model.file.path) == ModelFormat::Svg && ui::section("押し出し")) draw_model_extrude_section(o);
    if (g.mesh_owner != o.id) {
        g.mesh_owner = o.id;
        g.mesh_sel.clear();
        g.mesh_anchor.clear();
    }
    const ModelFile* file = shape && shape->model && shape->model->ok() ? shape->model.get() : nullptr;
    if (file && file->meshes.size() >= 2 && ui::section("メッシュ")) draw_model_mesh_section(o, *file);
    draw_model_material_sections(o, shape.get());
}

// 出す範囲 (M2-5。AE のイン・アウト)。キーは打てない (タイムラインのバーの端でも変えられる)
void draw_range_rows(Object& o) {
    const float frame = static_cast<float>(1.0 / edit_fps());
    float in = o.time_in;
    const float in_max = o.time_out >= 0.0f ? std::max(o.time_out - frame, 0.0f) : 100000.0f;
    const std::vector<std::string> one{o.id};
    if (num("始め", "この時間から出します (AE のイン点)。Alt+[ で今の時間に。始めにあるキーもついていきます", &in,
            {0.01f, 0.0f, in_max, "%.2f", "秒"}, 0.0f)) {
        const float v = std::clamp(in, 0.0f, in_max);
        move_edge_keys(g.scene, one, static_cast<double>(o.time_in), static_cast<double>(v), key_tolerance());
        o.time_in = v;
    }
    bool has_out = o.time_out >= 0.0f;
    ui::prop_row("終わり", "この時間の前まで出します (AE のアウト点)。オフなら最後まで。Alt+] で今の時間に。終わりにあるキーもついていきます");
    ImGui::PushID("time_out");
    const ui::Edit on = ui::check("##on", &has_out);
    if (on.changed) {
        o.time_out = has_out ? std::max(static_cast<float>(snap_time(g.time)), o.time_in + frame) : -1.0f;
    }
    track(on);
    if (has_out) {
        ImGui::SameLine();
        float out = o.time_out;
        const ui::Edit e = ui::drag_number("##v", &out, {0.01f, o.time_in + frame, 100000.0f, "%.2f", "秒"}, o.time_in + frame);
        if (e.changed) {
            const float v = std::max(out, o.time_in + frame);
            move_edge_keys(g.scene, one, static_cast<double>(o.time_out), static_cast<double>(v), key_tolerance());
            o.time_out = v;
        }
        track(e);
    }
    ImGui::PopID();
}

// 煙・雲 (M2-55。docs/m2-volume.md)
void draw_volume_sections(Object& o) {
    static const VolumeProps kDef;
    VolumeProps& v = o.volume;
    const std::string id = o.id + ".volume.";
    const ui::Num rate{0.5f, 0.0f, 1000.0f, "%.0f", "%"};
    if (ui::section("範囲")) {
        static const char* const kShapes[] = {volume_shape_label(text3d::VolumeShape::Box), volume_shape_label(text3d::VolumeShape::Sphere),
                                              volume_shape_label(text3d::VolumeShape::Cylinder)};
        combo_enum("形", "煙や雲が出る範囲の形。円柱は縦向きです", &v.shape, kShapes, static_cast<int>(std::size(kShapes)));
        vec3_key("大きさ", "範囲の幅・高さ・奥行き (px)", &v.size, {1.0f, 1.0f, 100000.0f, "%.0f"}, kDef.size, id + "size");
        num_key("縁のぼかし", "範囲の端に向かって薄くします。0% で範囲の形がそのまま出ます", &v.edge, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.edge, id + "edge");
    }
    if (ui::section("色・濃さ")) {
        srgb_key("色", "煙や雲の粒の色。照らす光の色に掛かります", &v.color, id + "color");
        num_key("濃さ", "一番濃い所を 100px 進む間に隠れる割合", &v.density, {0.2f, 0.0f, 100.0f, "%.1f", "%"}, kDef.density, id + "density");
    }
    if (ui::section("ムラ##volume")) {
        num_key("強さ##mottle", "濃い所と薄い所を作ります。0% で一様、100% で輪郭のはっきりした塊になります", &v.noise, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.noise, id + "noise");
        const bool mottled = v.noise > 0.0f;
        const auto help = [mottled](const char* text) { return unless(mottled, "ムラの「強さ」が 0% より大きいときに使います", text); };
        ui::begin_disabled(!mottled);
        num_key("大きさ##mottle", help("一番大きい塊の大きさ"), &v.noise_size, {1.0f, 10.0f, 100000.0f, "%.0f", "px"}, kDef.noise_size, id + "noise_size");
        int_num("細かさ", help("塊に重ねる、小さな凹凸の段の数。多いほど輪郭が細かくなり、少し重くなります"), &v.detail, 0.03f, 1, text3d::kVolumeMaxDetail, "段", kDef.detail);
        num_key("もこもこ", help("0% で筋のような煙、100% で丸い塊が集まった雲の形になります"), &v.puff, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.puff, id + "puff");
        vec3_key("流れ", help("ムラが動く向きと、1 秒に進む距離 (px/秒)。Y が － で上へ流れます。範囲は動きません"), &v.noise_speed, {0.5f, 0.0f, 0.0f, "%.0f"}, kDef.noise_speed, id + "noise_speed");
        num_key("変化", help("その場で形が変わる速さ。360° で元の形に戻ります"), &v.noise_change, {0.2f, -3600.0f, 3600.0f, "%.0f", "°/秒"}, kDef.noise_change, id + "noise_change");
        ui::end_disabled();
    }
    if (ui::section("光##volume")) {
        num_key("ライトの光", "ライトが煙や雲を照らす強さ", &v.light, rate, kDef.light, id + "light");
        num_key("向きの偏り", "＋ ほど、光源の方を見たときに明るくなり、縁が光ります。0% でどの向きから見ても同じ", &v.anisotropy, {0.5f, -95.0f, 95.0f, "%.0f", "%"}, kDef.anisotropy, id + "anisotropy");
        num_key("自分の影", "光が中で弱まる強さ。上げるほど、光の当たらない側が暗くなって立体感が出ます", &v.shadow, rate, kDef.shadow, id + "shadow");
        num_key("周りの光", "環境と環境光が照らす強さ", &v.ambient, rate, kDef.ambient, id + "ambient");
        num_key("発光", "光がなくても光らせる強さ。濃い所ほど明るくなります", &v.glow, rate, kDef.glow, id + "glow");
        const bool glows = v.glow > 0.0f || find_track(g.scene, id + "glow");
        ui::begin_disabled(!glows);
        srgb_key("発光の色", unless(glows, "「発光」が 0% より大きいときに使います", "光らせる色"), &v.glow_color, id + "glow_color");
        ui::end_disabled();
    }
}

// 空気中の浮遊物 (M2-56。docs/m2-volume.md)
void draw_motes_sections(Object& o) {
    static const MotesProps kDef;
    MotesProps& m = o.motes;
    const std::string id = o.id + ".motes.";
    const ui::Num rate{0.5f, 0.0f, 10000.0f, "%.0f", "%"}, percent{0.5f, 0.0f, 100.0f, "%.0f", "%"};
    if (ui::section("範囲")) {
        static const char* const kShapes[] = {volume_shape_label(text3d::VolumeShape::Box), volume_shape_label(text3d::VolumeShape::Sphere),
                                              volume_shape_label(text3d::VolumeShape::Cylinder)};
        combo_enum("形", "粒が漂う範囲の形。円柱は縦向きです", &m.shape, kShapes, static_cast<int>(std::size(kShapes)));
        vec3_key("大きさ", "範囲の幅・高さ・奥行き (px)。流れて端に着いた粒は、反対側から入り直します", &m.size, {1.0f, 1.0f, 100000.0f, "%.0f"}, kDef.size, id + "size");
        num_key("縁のぼかし", "範囲の端に向かって粒を薄くします。流れる粒が端で急に出たり消えたりしません", &m.edge, percent, kDef.edge, id + "edge");
    }
    if (ui::section("粒")) {
        num_key("数", "範囲に漂う粒の数。増やしても、前からある粒は動きません", &m.count, {2.0f, 0.0f, static_cast<float>(text3d::kMaxMotes), "%.0f", "個"}, kDef.count, id + "count");
        num_key("大きさ##mote", "粒の直径。画面で 1px より小さくなる粒は、ちらつかないように 1px に広げて薄くします", &m.mote_size, {0.05f, 0.0f, 10000.0f, "%.1f", "px"}, kDef.mote_size, id + "mote_size");
        num_key("大きさのばらつき", "粒ごとの大きさの違い。100% で 0〜2 倍", &m.size_random, percent, kDef.size_random, id + "size_random");
        srgb_key("色", "粒の色。照らす光の色に掛かります", &m.color, id + "color");
        num_key("不透明度", "後ろを隠す割合。小さなほこりは下げて「ライトの光」を上げると、光の当たった粒だけが見えます", &m.opacity, percent, kDef.opacity, id + "opacity");
        num_key("ぼかし", "粒の縁のやわらかさ。0% で縁のはっきりした丸になります", &m.soft, percent, kDef.soft, id + "soft");
        int_num("乱数", "並び方を変える番号", &m.seed, 0.2f, 1, 100000, nullptr, kDef.seed);
    }
    if (ui::section("動き##motes")) {
        vec3_key("流れ", "粒が動く向きと、1 秒に進む距離 (px/秒)。Y が ＋ で下へ、－ で上へ流れます。範囲は動きません", &m.flow, {0.5f, 0.0f, 0.0f, "%.0f"}, kDef.flow, id + "flow");
        num_key("流れのばらつき", "粒ごとの速さの違い。100% で 0〜2 倍", &m.flow_random, percent, kDef.flow_random, id + "flow_random");
        num_key("ゆらぎ", "粒がふらふら揺れる幅", &m.sway, {0.5f, 0.0f, 10000.0f, "%.0f", "px"}, kDef.sway, id + "sway");
        ui::begin_disabled(!(m.sway > 0.0f));
        num_key("ゆらぎの速さ", unless(m.sway > 0.0f, "「ゆらぎ」が 0px より大きいときに使います", "揺れる速さ。およそ 360° で 1 往復します"), &m.sway_speed, {0.5f, -36000.0f, 36000.0f, "%.0f", "°/秒"}, kDef.sway_speed, id + "sway_speed");
        ui::end_disabled();
        num_key("またたき", "粒ごとに明るくなったり消えたりします。100% で消えるまで暗くなります", &m.twinkle, percent, kDef.twinkle, id + "twinkle");
        ui::begin_disabled(!(m.twinkle > 0.0f));
        num_key("またたきの速さ", unless(m.twinkle > 0.0f, "「またたき」が 0% より大きいときに使います", "明るさが変わる速さ。およそ 360° で 1 回またたきます"), &m.twinkle_speed, {0.5f, -36000.0f, 36000.0f, "%.0f", "°/秒"}, kDef.twinkle_speed, id + "twinkle_speed");
        ui::end_disabled();
    }
    if (ui::section("光##motes")) {
        num_key("ライトの光", "ライトが粒を照らす強さ。物の影に入った粒は暗くなります", &m.light, rate, kDef.light, id + "light");
        num_key("向きの偏り", "＋ ほど、光源の方を見たときに明るくなります。0% でどの向きから見ても同じ", &m.anisotropy, {0.5f, -95.0f, 95.0f, "%.0f", "%"}, kDef.anisotropy, id + "anisotropy");
        num_key("周りの光", "環境と環境光が照らす強さ", &m.ambient, rate, kDef.ambient, id + "ambient");
        num_key("発光", "光がなくても光らせる強さ", &m.glow, rate, kDef.glow, id + "glow");
        const bool glows = m.glow > 0.0f || find_track(g.scene, id + "glow");
        ui::begin_disabled(!glows);
        srgb_key("発光の色", unless(glows, "「発光」が 0% より大きいときに使います", "光らせる色"), &m.glow_color, id + "glow_color");
        ui::end_disabled();
    }
}

// 一覧で選んだオブジェクト (ダイアログの文字のほか)
void draw_object_inspector() {
    Object* o = eval_object(g.sel_id);
    if (!o) {
        ui::note("選択中のオブジェクトはありません");
        return;
    }
    const bool locked = is_locked(g.eval, *o);
    if (ui::section("オブジェクト")) {
        ui::begin_disabled(locked);
        text_row("名前", "一覧に出る名前", &o->name);
        parent_row(o->id);
        ui::end_disabled();
        check("表示", is_group(*o) ? "オフにすると中身も視点・本体に出しません" : "オフにすると視点にも本体にも出しません",
              &o->visible);
        check("ロック", is_group(*o) ? "中身ごとエディタで変更できなくします (見た目は変わりません)"
                                     : "エディタで変更できなくします (見た目は変わりません)",
              &o->locked);
        ui::begin_disabled(locked);
        draw_range_rows(*o);
        ui::end_disabled();
    }
    if (o->locked) {
        ui::note("ロック中 (「ロック」を外すと変更できます)");
    } else if (locked) {
        ui::note("親がロック中 (親のロックを外すと変更できます)");
    }
    if (is_group(*o) && !o->boolean) {
        ui::note("グループ: 動かすと中身が一緒に動きます。一覧で行をこの行へドラッグすると中に入ります。");
    }
    ui::begin_disabled(locked);
    if (o->type == ObjectType::Light) {
        if (ui::section("位置・向き")) draw_light_place_section(*o);
        if (ui::section("ライト")) draw_light_section(*o);
        if ((o->light.type == LightType::Point || o->light.type == LightType::Spot) && ui::section("配光")) draw_light_profile_section(*o);
        if (ui::section("影")) draw_light_shadow_section(*o);
        ui::end_disabled();
        return;
    }
    if (o->type == ObjectType::Camera) {
        if (ui::section("位置・向き")) draw_camera_place_section(*o);
        if (ui::section("カメラ")) draw_camera_lens_section(*o);
        if (ui::section("被写界深度")) draw_camera_focus_section(*o);
        if (ui::section("ぼけの大きさ")) draw_camera_blur_section(*o);
        if (ui::section("ぼけの形")) draw_camera_bokeh_section(*o);
        ui::end_disabled();
        return;
    }
    if (ui::section("位置・回転・大きさ")) {
        const std::string& id = o->id;
        vec3_key("位置", "ピボットの置き場所 (親の座標。親が無ければ X 右・Y 下・Z 奥)", &o->transform.position,
                 {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".position");
        vec3_key("回転", "X → Y → Z の順に回す角度", &o->transform.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"},
                 Vec3{0.0f, 0.0f, 0.0f}, id + ".rotation");
        vec3_key("拡大率", "X・Y・Z の向きごとの大きさの倍率", &o->transform.scale, percent(0.5f, 0.0f, 100000.0f),
                 Vec3{1.0f, 1.0f, 1.0f}, id + ".scale");
        // ピボット: 変えても見た目の場所は動かさない (位置をずらす)
        Vec3 pivot = o->transform.pivot;
        if (vec3_key("ピボット", "回転・拡大縮小の中心 (オブジェクトの座標)。位置はピボットの置き場所です", &pivot,
                     {1.0f, 0.0f, 0.0f, "%.1f"}, Vec3{0.0f, 0.0f, 0.0f}, id + ".pivot")) {
            move_pivot_keep_place(o->transform, pivot);
        }
        Transform& t = o->transform;
        pivot_buttons(id, [&t](Vec3 p) { move_pivot_keep_place(t, p); });
    }
    // くり抜き・合体 (S6-6): グループのオン・オフと中の形の一覧 / 中の形の組み合わせ方
    if (const bool part = in_boolean(*o); (part || is_group(*o)) && ui::section("くり抜き・合体")) {
        if (part) draw_boolean_operand_section(*o);
        if (is_group(*o)) draw_boolean_group_section(*o);
    }
    // くり抜き・合体のグループは、組み合わせた形全体に掛ける (M2-17)。ふつうのグループは散布だけ (M2-51)
    if (is_group(*o) && ui::section("モディファイア")) draw_modifier_section(*o);
    if (o->type == ObjectType::Shape) {
        if (ui::section("形")) draw_shape_section(*o);
        if (ui::section("質感")) draw_shape_material_section(*o);
    }
    if (o->type == ObjectType::Volume) draw_volume_sections(*o);
    if (o->type == ObjectType::Motes) draw_motes_sections(*o);
    if (o->type == ObjectType::Model) draw_model_sections(*o);
    if (o->type == ObjectType::Extrude) draw_extrude_sections(*o);
    if (o->type == ObjectType::Revolve) draw_revolve_sections(*o);
    if (o->type == ObjectType::Sweep) draw_sweep_sections(*o);
    if (has_shape(*o)) {
        if (ui::section("モディファイア")) draw_modifier_section(*o);
        if (ui::section("影")) draw_object_shadow_section(o->shadow);
    }
    ui::end_disabled();
}

//---------------------------------------------------------------------
//	整列 (2 つ以上選んでいるとき)
//---------------------------------------------------------------------
Body body_of(const Scene& scene, const Object& o, bool scattered);

struct AlignItem {
    std::string id;
    bool text = false;
    Body body;
    text3d::Mat3 parent;
    bool movable = false;  // ロック中・ダイアログで動かす値 (トラックバーに移動) なら動かさない (基準にはなる)
};

std::vector<AlignItem> align_items() {
    std::vector<AlignItem> items;
    // 親と子を一緒に選んでいたら親だけ (子は親と一緒に動く)
    for (const std::string& id : topmost(g.eval, picked_ids())) {
        const bool text = id == kTextObjectId;
        if (text && !g.has_look) continue;
        const Scene& sc = text ? g.shown : g.eval;
        const Object* o = find_object(sc, id);
        const Object* slot = find_object(g.eval, id);
        if (!o || !slot) continue;
        bool movable = !is_locked(g.eval, *slot);
        if (text) movable = movable && (g.text_moving & kPlacePosition) == 0 && same_vec3(o->transform.pivot, g.text_pivot_host);
        items.push_back({id, text, body_of(sc, *o), parent_linear(sc, *o), movable});
    }
    return items;
}

// 物ごとに axis の向きへ (ワールドで) 動かす
void move_items(const std::vector<AlignItem>& items, int axis, const std::vector<float>& offsets) {
    bool scene_moved = false, text_moved = false, blocked = false;
    for (std::size_t i = 0; i < items.size() && i < offsets.size(); ++i) {
        if (std::abs(offsets[i]) < 1e-4f) continue;
        const AlignItem& it = items[i];
        if (!it.movable) {
            blocked = true;
            continue;
        }
        Object* o = it.text ? shown_text() : eval_object(it.id);
        if (!o) continue;
        Vec3 w{0.0f, 0.0f, 0.0f};
        (axis == 0 ? w.x : axis == 1 ? w.y : w.z) = offsets[i];
        o->transform.position = o->transform.position + world_to_parent(it.parent, w);
        if (it.text) {
            g.look.transform.position = o->transform.position;
            text_moved = true;
        } else {
            g.edited = true;
            scene_moved = true;
        }
        g.view_dirty = true;
    }
    if (scene_moved) {
        if (text_moved) g.pending_place |= kPlacePosition;
        g.pending_commit = true;
    } else if (text_moved) {
        // 文字の配置だけ: 確定でダイアログへ書く (エディタの元に戻すの履歴にも積む)
        g.pending_place |= kPlacePosition;
        g.pending_commit = true;
    }
    if (blocked) g.status = L"ロック中のオブジェクトと、ダイアログで動かす値の 3Dテキストは動かしていません";
}

void align_axis(int axis, AlignEdge edge) {
    const std::vector<AlignItem> items = align_items();
    if (items.size() < 2) return;
    std::vector<text3d::Bounds> boxes;
    for (const AlignItem& it : items) boxes.push_back(world_bounds(it.body));
    const std::optional<std::size_t> anchor = g.align_to_active ? std::optional<std::size_t>(items.size() - 1) : std::nullopt;
    move_items(items, axis, align_offsets(boxes, axis, edge, anchor));
}

void distribute_axis(int axis) {
    const std::vector<AlignItem> items = align_items();
    if (items.size() < 3) return;
    std::vector<text3d::Bounds> boxes;
    for (const AlignItem& it : items) boxes.push_back(world_bounds(it.body));
    move_items(items, axis, distribute_offsets(boxes, axis, g.spacing));
}

void draw_align_section(std::size_t count) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "%zu 個を選択中 (下の設定は最後に選んだもの)", count);
    ui::note(buf);
    if (!ui::section("整列")) return;
    static const char* const kBase[] = {"選択範囲", "最後に選んだもの"};
    int base = g.align_to_active ? 1 : 0;
    ui::prop_row("基準", "揃える位置を、選んだもの全体の範囲で決めるか、最後に選んだものに合わせるか");
    if (ui::combo("##align_base", &base, kBase, 2).changed) g.align_to_active = base == 1;
    static const char* const kRows[3] = {"X 揃え", "Y 揃え", "Z 揃え"};
    static const char* const kRowHelp[3] = {"左右の位置を揃えます (形の外接直方体の端・中心)",
                                            "上下の位置を揃えます (形の外接直方体の端・中心)",
                                            "奥行きの位置を揃えます (形の外接直方体の端・中心)"};
    static const char* const kEdges[3][3] = {{"左", "中央", "右"}, {"上", "中央", "下"}, {"手前", "中央", "奥"}};
    static const char* const kEdgeHelp[3][3] = {{"左端を揃えます", "中心を揃えます", "右端を揃えます"},
                                                {"上端を揃えます", "中心を揃えます", "下端を揃えます"},
                                                {"手前の端を揃えます", "中心を揃えます", "奥の端を揃えます"}};
    constexpr AlignEdge kEdgeOf[3] = {AlignEdge::Min, AlignEdge::Center, AlignEdge::Max};
    for (int axis = 0; axis < 3; ++axis) {
        ImGui::PushID(axis);
        ui::prop_row(kRows[axis], kRowHelp[axis]);
        for (int e = 0; e < 3; ++e) {
            if (e > 0) ImGui::SameLine();
            if (ui::small_button(kEdges[axis][e], kEdgeHelp[axis][e])) align_axis(axis, kEdgeOf[e]);
        }
        ImGui::PopID();
    }
    static const char* const kSpacing[] = {"中心", "隙間"};
    int sp = g.spacing == Spacing::Gaps ? 1 : 0;
    ui::prop_row("間隔", "等間隔にするとき、中心の間を同じにするか、隣どうしの隙間 (形の外接直方体の間) を同じにするか");
    if (ui::combo("##spacing", &sp, kSpacing, 2).changed) g.spacing = sp == 1 ? Spacing::Gaps : Spacing::Centers;
    const bool enough = count >= 3;
    ui::prop_row("等間隔", "並んだ順に、両端のオブジェクトの間へ等間隔に並べます (両端は動かしません)");
    ui::begin_disabled(!enough);
    static const char* const kAxis[3] = {"X", "Y", "Z"};
    static const char* const kAxisHelp[3] = {"左右に等間隔", "上下に等間隔", "奥行きに等間隔"};
    for (int axis = 0; axis < 3; ++axis) {
        if (axis > 0) ImGui::SameLine();
        ImGui::PushID(axis);
        if (ui::small_button(kAxis[axis], enough ? kAxisHelp[axis] : "3 つ以上選ぶと使えます")) distribute_axis(axis);
        ImGui::PopID();
    }
    ui::end_disabled();
}

//---------------------------------------------------------------------
//	質感の窓 (M1-3): 右の設定の質感の項目
//---------------------------------------------------------------------
Material* eval_material(std::string_view id) {
    for (Material& m : g.eval.materials) {
        if (m.id == id) return &m;
    }
    return nullptr;
}

// プレビュー (右の設定の上。質感が変わったときだけ描き直す)。形は 自動 (一覧と同じ) / 球 / 箱 / 文字 / 宝石
void draw_material_preview(const Material& m) {
    const float size = std::floor(std::min(ImGui::GetContentRegionAvail().x, ui::px(ui::kPreviewSize)));
    const float x = ImGui::GetCursorPosX() + std::floor((ImGui::GetContentRegionAvail().x - size) * 0.5f);
    ImGui::SetCursorPosX(x);
    const ImTextureID tex =
        g.thumbs.get("preview", make_material_preview_scene(g.eval, m, g.preview_shape, preview_font()),
                     std::max(static_cast<int>(size), 1));
    ui::image(tex, size);
    // 形はエディタの表示の設定 (シーンに入れない・元に戻すの履歴に積まない)
    static const char* const kShapes[kPreviewShapeCount] = {"自動", "球", "箱", "文字", "宝石"};  // PreviewShape の順
    ui::prop_row("プレビュー", "プレビューの形 (エディタの表示だけ。シーンには入りません)\n自動 = 光が中を通る質感は宝石、ほかは球 (一覧と同じ)");
    int shape = static_cast<int>(g.preview_shape);
    if (ui::combo("##preview_shape", &shape, kShapes, kPreviewShapeCount)) g.preview_shape = static_cast<PreviewShape>(shape);
}

// 色の行 (sRGB で見せる。キーを打てる)。target のキー
void material_rgb_row(const char* label, const char* help, Vec3* v, Vec3 reset, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float rgb[3] = {text3d::linear_to_srgb(v->x), text3d::linear_to_srgb(v->y), text3d::linear_to_srgb(v->z)};
    const float r[3] = {text3d::linear_to_srgb(reset.x), text3d::linear_to_srgb(reset.y), text3d::linear_to_srgb(reset.z)};
    const ui::Edit e = ui::color_edit("##v", rgb, r);
    if (e.changed) *v = text3d::srgb_to_linear(Vec3{rgb[0], rgb[1], rgb[2]});
    ImGui::PopID();
    end_key_row();
    track(e);
}

// 2 つの数値 (キーを打てる)
bool vec2_key(const char* label, const char* help, float* x, float* y, const ui::Num& n, float reset, const std::string& target) {
    key_row(label, help, target);
    ImGui::PushID(label);
    float v[2] = {*x, *y};
    const float r[2] = {reset, reset};
    const ui::Edit e = ui::drag_float2("##v", v, n, r);
    if (e.changed) {
        *x = v[0];
        *y = v[1];
    }
    end_key_row();
    ImGui::PopID();
    track(e);
    return e.changed;
}

// 画像を選ぶ窓を開き、選んだらスロットに入れる (次のフレームの初めに)
void choose_texture_later(const std::string& material, TextureKind kind) {
    later([material, kind] {
        std::wstring chosen;
        if (!choose_open_path(g.hwnd, L"質感の画像", text3d::win::kImageFileFilter, chosen)) return;
        for (Material& m : g.scene.materials) {
            if (m.id == material) set_texture_file(m, kind, make_asset_path(u8(chosen), project_file()));
        }
        g.texture_open = static_cast<int>(kind);
        structure_changed();
    });
}

// スロットの画像 (視点と同じデバイスの作り置きから)。ファイルが書き換わっていたら視点とサムネイルを描き直す
text3d::win::TextureResult slot_texture(const TextureSlot& t, TextureKind kind) {
    if (!g.device) return {};
    if (!g.textures) g.textures = text3d::win::TextureCache::for_device(g.device.Get());
    text3d::win::TextureRequest req;
    for (const std::string& c : asset_candidates(t.file, project_file())) req.paths.push_back(from_utf8(c));
    req.color = text3d::texture_is_color(kind);
    req.image = t.file.image;
    text3d::win::TextureStats stats;
    std::vector<text3d::win::TextureResult> r = g.textures->get({&req, 1}, stats);
    if (const std::uint64_t rev = g.textures->revision(); rev != g.texture_revision) {
        g.texture_revision = rev;
        g.view_dirty = true;
        g.request_shapes = true;  // 高さの画像で彫った形 (M2-29)
        g.thumbs.refresh();
        g.extra_frames = std::max(g.extra_frames, 2);
    }
    // 視点の描画は画面を組んだ後・出す前なので、そこで作り置きが入れ替わっても絵が消えないように持っておく
    if (r.front().thumb) g.texture_used.push_back(r.front().thumb);
    return std::move(r.front());
}

struct TextureSlotInfo {
    TextureKind kind;
    const char* help;
};
constexpr TextureSlotInfo kTextureSlots[] = {
    {TextureKind::BaseColor, "面の色の画像。基本色に掛けます。画像のαは、透明の扱いが切り抜き・半透明のとき不透明度に掛けます"},
    {TextureKind::Metallic, "金属感の画像 (白 = 金属)。金属感に掛けます"},
    {TextureKind::Roughness, "粗さの画像 (白 = つや消し)。粗さに掛けます"},
    {TextureKind::MetallicRoughness, "金属感 (青) と粗さ (緑) を 1 枚にまとめた画像 (ORM・ARM・glTF)。赤の AO は、同じ画像を AO にも入れると使えます"},
    {TextureKind::Normal, "細かい凹凸の画像 (法線マップ)。強さは PBR の「法線の強さ」"},
    {TextureKind::Height, "高さの画像 (白 = 面の高さ、黒 = 奥)。見る向きに合わせて模様がずれ、面がへこんで見えます。PBR の「形も凹凸」をオンにすると、形と輪郭も変わります。法線の画像が無ければ、陰影もこの画像から付けます。強さは PBR の「高さの強さ」"},
    {TextureKind::Occlusion, "すき間の陰りの画像。周りから来る光だけを減らします。強さは PBR の「AO」"},
    {TextureKind::Emission, "光る所の画像。発光色と発光の強さに掛けます"},
    {TextureKind::Opacity, "不透明度の画像 (白 = 不透明)。不透明度に掛けます。透明の扱いが切り抜き・半透明のときに効きます"},
};

// テクスチャのスロット (M1-5): 1 行 = 小さな絵 (押すと設定を開く) + ファイルの名前 (画像を選ぶ・シーンの画像・解除)
void draw_texture_slots(Material& m) {
    static const char* const kWraps[text3d::kTextureWrapCount] = {"繰り返し", "鏡", "端で止める"};
    static const char* const kChannels[] = {"赤", "緑", "青", "アルファ"};
    const TextureSlot def;
    for (const TextureSlotInfo& info : kTextureSlots) {
        const TextureKind kind = info.kind;
        const int index = static_cast<int>(kind);
        TextureSlot& t = m.texture(kind);
        const std::string label(texture_label(kind));
        ImGui::PushID(index);
        ui::prop_row(label.c_str(), info.help);
        text3d::win::TextureResult image;
        if (!t.file.empty()) image = slot_texture(t, kind);
        const bool open = g.texture_open == index && !t.file.empty();
        if (t.file.empty()) {
            if (ui::add_image_button("##add", "画像を選択")) choose_texture_later(m.id, kind);
        } else if (ui::image_button("##thumb",
                                    static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(image.thumb.Get())),
                                    open ? "この画像の設定を閉じる" : "この画像の設定を開く")) {
            g.texture_open = open ? -1 : index;
        }
        ImGui::SameLine(0.0f, ui::px(ui::space::xs));
        const std::string path = asset_shown_path(t.file);
        const std::string name = t.file.empty() ? "なし" : asset_file_name(t.file);
        if (ui::begin_combo("##file", name.c_str())) {
            if (ui::menu_item("画像を選択...")) choose_texture_later(m.id, kind);
            if (!t.file.empty() && ui::menu_item("画像を解除")) {
                set_texture_file(m, kind, {});
                track(true);
            }
            // シーンで使っている画像 (ORM を AO にも入れる など)
            std::optional<AssetPath> pick;
            for (const AssetPath& a : scene_textures(g.eval)) {
                const std::string shown = asset_shown_path(a);
                ImGui::PushID(shown.c_str());
                if (ui::menu_item(shown.c_str(), nullptr, a == t.file) && !(a == t.file)) pick = a;
                ImGui::PopID();
            }
            if (pick) {
                set_texture_file(m, kind, *pick);
                g.texture_open = index;
                track(true);
            }
            ui::end_combo();
        }
        if (!t.file.empty() && !image.error.empty()) {
            ui::error((u8(image.error) + " (この画像なしで描いています): " + path).c_str());
        }
        if (open && !t.file.empty()) {
            const std::string key = m.id + ".tex." + std::string(texture_key(kind)) + ".";
            ui::prop_row("ファイル", text3d::is_builtin_image_path(t.file.path) ? "内蔵の画像です (ファイルは要りません)"
                                     : t.file.image >= 0 ? "モデルのファイルに埋め込まれた画像です。別の画像にするときは、上の一覧の「画像を選択...」"
                                                         : "プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)");
            const std::string size =
                image.width > 0 ? " (" + std::to_string(image.width) + "×" + std::to_string(image.height) + ")" : std::string();
            ui::value_text((path + size).c_str());
            check("有効", "オフにすると、画像を外さずに効かなくします", &t.enabled);
            if (kind != TextureKind::Normal && kind != TextureKind::Occlusion && kind != TextureKind::Height) {
                num_key("強さ", "0% = 効かない、100% = 画像どおり", &t.strength, percent(0.5f, 0.0f, 100.0f), def.strength,
                        key + "strength");
            }
            vec2_key("拡大率", "UV の拡大率 (横・縦)。2 にすると画像が 2 枚ずつ並び、半分の大きさに見えます", &t.scale_x, &t.scale_y,
                     {0.01f, -1000.0f, 1000.0f, "%.2f"}, 1.0f, key + "scale");
            vec2_key("ずらし", "画像の位置 (横・縦)。100% で画像 1 枚分。キーを打つと模様が流れます", &t.offset_x, &t.offset_y,
                     {0.5f, 0.0f, 0.0f, "%.1f", "%", 100.0f}, 0.0f, key + "offset");
            num_key("回転", "画像の中心のまわりの回転。正で時計回り", &t.rotation, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, def.rotation,
                    key + "rotation");
            combo_enum("貼り方", "画像の外側の描き方。鏡 = 1 枚ごとに裏返して並べる", &t.wrap, kWraps, text3d::kTextureWrapCount);
            const bool data = kind == TextureKind::Metallic || kind == TextureKind::Roughness || kind == TextureKind::Occlusion ||
                              kind == TextureKind::Opacity || kind == TextureKind::Height;
            if (data) combo_enum("チャンネル", "画像のどの色の値を使うか。白黒の画像なら赤のまま", &t.channel, kChannels, 4);
            if (kind == TextureKind::Normal) {
                check("DirectX 式", "凹凸が逆に見えるときにオン (緑の向きを裏返す)。オフ = OpenGL 式", &t.invert);
            } else if (kind == TextureKind::Roughness) {
                check("反転", "光沢 (グロス・スムースネス) の画像を粗さとして使うときにオン", &t.invert);
            } else if (kind == TextureKind::Height) {
                check("反転", "白 = 奥の画像 (深さ) を使うときや、凹凸が逆に見えるときにオン", &t.invert);
            } else if (data) {
                check("反転", "白と黒を入れ替えます", &t.invert);
            }
            if (ui::button("UV をほかの画像にも適用", "この拡大率・ずらし・回転・貼り方を、この質感のほかの画像にも写します (キーは写しません)") &&
                copy_texture_uv(m, kind) > 0) {
                track(true);
            }
        }
        ImGui::PopID();
    }
}

// シェーダーの種類 (M2-26・27。text3d::ShaderType の順)
const char* const kShaderNames[text3d::kShaderTypeCount] = {"標準",   "クリアコート",     "ヘアライン", "ラメ",         "ベルベット",
                                                            "サブサーフェス", "フレネル", "トゥーン",   "ハーフトーン", "フラット"};

// 選んでいる種類だけの設定 (標準とフラットには無い)
void draw_shader_section(Material& m, const Material& def) {
    const std::string& id = m.id;
    if (m.shader == ShaderType::Clearcoat && ui::section("クリアコート")) {
        material_rgb_row("コートの色", "下の質感に掛かる、透明な膜の色。白 = 透明。金属に濃い色を重ねるとキャンディ塗装になります", &m.clearcoat.color,
                         def.clearcoat.color, id + ".clearcoat.color");
        num_key("コートの強さ", "膜の映り込みと色の強さ。0% = 標準と同じ", &m.clearcoat.strength, percent(0.5f, 0.0f, 100.0f),
                def.clearcoat.strength, id + ".clearcoat.strength");
        num_key("コートの粗さ", "膜の映り込みのぼけ。下の質感の「粗さ」とは別です", &m.clearcoat.roughness, percent(0.5f, 0.0f, 100.0f),
                def.clearcoat.roughness, id + ".clearcoat.roughness");
    }
    if (m.shader == ShaderType::Hairline && ui::section("ヘアライン")) {
        static const char* const kShapes[text3d::kHairlineShapeCount] = {"直線", "円 (正面)", "円 (縦の軸)"};
        combo_enum("筋の形",
                   "直線 = 平行な筋、円 (正面) = 正面の中心のまわりの円 (文字・板)、円 (縦の軸) = 縦の軸のまわりの円 (円柱・回転体)",
                   &m.hairline.shape, kShapes, text3d::kHairlineShapeCount);
        const bool straight = m.hairline.shape == text3d::HairlineShape::Straight;
        ui::begin_disabled(!straight);
        num_key("筋の角度", straight ? "筋の向き。0° = 横、正で時計回り" : "筋の向き。0° = 横、正で時計回り\n筋の形が「直線」のときに効きます",
                &m.hairline.angle, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, def.hairline.angle, id + ".hairline.angle");
        ui::end_disabled();
        num_key("異方性", "映り込みを、筋に直角な向きへ伸ばす強さ。0% = 標準と同じ丸いハイライト", &m.hairline.anisotropy,
                percent(0.5f, 0.0f, 100.0f), def.hairline.anisotropy, id + ".hairline.anisotropy");
        num_key("筋の濃さ", "筋 1 本ずつの明暗の差", &m.hairline.streak, percent(0.5f, 0.0f, 100.0f), def.hairline.streak,
                id + ".hairline.streak");
        num_key("筋の太さ", "筋 1 本の太さ。画面で細かくなりすぎると、平らに見えます", &m.hairline.size, {0.02f, 0.1f, 1000.0f, "%.1f", "px"},
                def.hairline.size, id + ".hairline.size");
    }
    if (m.shader == ShaderType::Glitter && ui::section("ラメ")) {
        material_rgb_row("ラメの色", "粒の色", &m.glitter.color, def.glitter.color, id + ".glitter.color");
        num_key("量", "粒の数。0% = 標準と同じ", &m.glitter.density, percent(0.5f, 0.0f, 100.0f), def.glitter.density,
                id + ".glitter.density");
        num_key("間隔", "粒の並ぶ間隔。粒の大きさも一緒に変わります", &m.glitter.size, {0.05f, 0.1f, 1000.0f, "%.1f", "px"}, def.glitter.size,
                id + ".glitter.size");
        num_key("明るさ", "粒の映り込みに掛ける倍率。上げるとブルームでにじみます", &m.glitter.strength, {0.01f, 0.0f, 100.0f, "%.2f"},
                def.glitter.strength, id + ".glitter.strength");
        num_key("ばらつき", "粒の向きのばらつき。0% = 全部の粒が面と同じ向き、100% = ばらばら", &m.glitter.spread, percent(0.5f, 0.0f, 100.0f),
                def.glitter.spread, id + ".glitter.spread");
    }
    if (m.shader == ShaderType::Subsurface && ui::section("サブサーフェス")) {
        material_rgb_row("散乱の色", "中で散った光の色。明るい成分ほど、影の側へ広くにじみます", &m.subsurface.color, def.subsurface.color,
                         id + ".subsurface.color");
        num_key("散乱の強さ", "光が影の側へにじむ強さ。0% = 標準の拡散と同じ", &m.subsurface.strength, percent(0.5f, 0.0f, 100.0f),
                def.subsurface.strength, id + ".subsurface.strength");
        num_key("散乱の広さ", "光がにじむ広さ", &m.subsurface.spread, percent(0.5f, 0.0f, 100.0f), def.subsurface.spread,
                id + ".subsurface.spread");
        num_key("裏からの光", "後ろから当たる光が透けて見える強さ (耳・ろうそく・葉)。形の厚みは見ません", &m.subsurface.through,
                percent(0.5f, 0.0f, 1000.0f), def.subsurface.through, id + ".subsurface.through");
    }
    if (m.shader == ShaderType::Halftone && ui::section("ハーフトーン")) {
        material_rgb_row("点の色", "暗い所の網点で基本色に掛ける色。黒なら点は真っ黒", &m.halftone.color, def.halftone.color, id + ".halftone.color");
        num_key("間隔", "網点の間隔。画面の高さが 1080px のときの大きさで、解像度を変えても見た目は同じです", &m.halftone.size,
                {0.1f, 3.0f, 1000.0f, "%.1f", "px"}, def.halftone.size, id + ".halftone.size");
        num_key("角度", "網点の並ぶ向き", &m.halftone.angle, {0.5f, 0.0f, 0.0f, "%.1f", "°"}, def.halftone.angle, id + ".halftone.angle");
        num_key("しきい値", "この明るさより明るい所には点が出ません。上げると点が広がります", &m.halftone.border,
                percent(0.5f, 1.0f, 1000.0f), def.halftone.border, id + ".halftone.border");
        num_key("ハイライト", "強い映り込みを白く塗る強さ。大きさは「粗さ」で変わります", &m.halftone.highlight, percent(0.5f, 0.0f, 100.0f),
                def.halftone.highlight, id + ".halftone.highlight");
    }
    if (m.shader == ShaderType::Toon && ui::section("トゥーン")) {
        int_num("段数", "塗り分ける明るさの段の数", &m.toon.steps, 0.05f, text3d::kMinToonSteps, text3d::kMaxToonSteps, "段", def.toon.steps);
        num_key("しきい値", "この明るさより明るい所が一番明るい段 (基本色) になります。下げると明るい段が広がります", &m.toon.border,
                percent(0.5f, 1.0f, 1000.0f), def.toon.border, id + ".toon.border");
        num_key("ぼかし", "段の境目のぼかし。0% = くっきり、100% = なめらかにつながる", &m.toon.softness, percent(0.5f, 0.0f, 100.0f),
                def.toon.softness, id + ".toon.softness");
        num_key("ハイライト", "強い映り込みを白く塗る強さ。大きさは「粗さ」で変わります", &m.toon.highlight, percent(0.5f, 0.0f, 100.0f),
                def.toon.highlight, id + ".toon.highlight");
        material_rgb_row("影の色", "一番暗い段で基本色に掛ける色。黒なら影は真っ黒、白なら影なし", &m.toon.shadow_color, def.toon.shadow_color,
                         id + ".toon.shadow_color");
    }
    if (m.shader == ShaderType::Fresnel && ui::section("フレネル")) {
        material_rgb_row("輪郭の色", "見る向きに対して傾いた面に重ねる色", &m.fresnel.color, def.fresnel.color, id + ".fresnel.color");
        num_key("輪郭の明るさ", "輪郭の色に掛ける倍率。1 を超えるとブルームでにじみます", &m.fresnel.brightness, {0.01f, 0.0f, 100.0f, "%.2f"},
                def.fresnel.brightness, id + ".fresnel.brightness");
        num_key("強さ", "輪郭の色を重ねる割合。0% = 標準と同じ", &m.fresnel.strength, percent(0.5f, 0.0f, 100.0f), def.fresnel.strength,
                id + ".fresnel.strength");
        num_key("鋭さ", "大きいほど輪郭だけに細く、小さいほど正面まで広がります", &m.fresnel.power, {0.02f, 0.1f, 20.0f, "%.2f"},
                def.fresnel.power, id + ".fresnel.power");
    }
    if (m.shader == ShaderType::Velvet && ui::section("ベルベット")) {
        material_rgb_row("毛足の色", "輪郭や光の横で光る、毛の先の色", &m.velvet.color, def.velvet.color, id + ".velvet.color");
        num_key("毛足の強さ", "毛の先の光の強さ。強いほど下地の色は暗くなります", &m.velvet.strength, percent(0.5f, 0.0f, 1000.0f),
                def.velvet.strength, id + ".velvet.strength");
        num_key("毛足の粗さ", "0% = 輪郭だけが光る、100% = 正面まで広がる", &m.velvet.roughness, percent(0.5f, 0.0f, 100.0f),
                def.velvet.roughness, id + ".velvet.roughness");
    }
}

void draw_material_inspector() {
    Material* m = eval_material(g.sel_material);
    if (!m) {
        ui::note("質感がありません (削除されたか、元に戻しました)。下の質感の一覧から選んでください");
        return;
    }
    const int users = material_users(m->id);
    char uses[64];
    if (users > 0) {
        std::snprintf(uses, sizeof(uses), "使用中 %d か所", users);
    } else {
        std::snprintf(uses, sizeof(uses), "未使用");
    }
    ui::title("質感", m->name.c_str(), uses);
    draw_material_preview(*m);
    const Material def;  // 初めの値 (右クリックで戻す値)
    const std::string& id = m->id;
    // シェーダーの種類が使わない項目 (M2-26。core の resolve_shader)。薄くして、理由を説明に足す
    const bool toon = m->shader == ShaderType::Toon || m->shader == ShaderType::Halftone;
    const text3d::ShaderUses shader_use = text3d::shader_uses(m->shader);
    const std::string unused = std::string("\nシェーダーが「") + kShaderNames[static_cast<int>(m->shader)] + "」のときは使いません";
    const auto shaded_num = [&](bool used, const char* label, const char* help, float* v, const ui::Num& n, float reset, const char* key,
                                bool ready = true) {
        ui::begin_disabled(!used || !ready);
        num_key(label, used ? help : (help + unused).c_str(), v, n, reset, id + key);
        ui::end_disabled();
    };
    if (ui::section("基本")) {
        text_row("名前", "一覧・枠に出る名前", &m->name);
        {
            // プリセットの値にする (id・名前・キーはそのまま)
            const int current = m->preset ? static_cast<int>(*m->preset) : -1;
            const char* preview = m->preset ? preset_name(current) : "(独自)";
            ui::prop_row("プリセット", "選ぶと全部の値をそのプリセットの値にします (名前・キー・選んだ画像はそのまま。木目・コンクリート・ホログラムと自作のプリセットは画像も入れ替えます)");
            if (ui::begin_combo("##preset", preview)) {
                if (const UserPreset* p = user_preset_commands("画像も含めて、全部の値をこのプリセットの値にします")) {
                    replace_material_values(*m, place_user_preset(p->material, project_file()));
                    track(true);
                }
                if (const SelectChoice* c = builtin_preset_commands(nullptr, current)) {
                    apply_preset_values(*m, static_cast<text3d::MaterialPreset>(c->value));
                    track(true);
                }
                ui::end_combo();
            }
        }
        combo_enum("シェーダー",
                   "光の当たり方を絵にする方法\n標準 = 金属・プラスチック・ガラスなど\nクリアコート = つやのある透明な膜を重ねる (車の塗装)\n"
                   "ヘアライン = 磨いた筋に沿って映り込みが伸びる金属\nラメ = 光る粒を散らす\nベルベット = 布のように輪郭が光る\n"
                   "サブサーフェス = 光が中ににじむ (肌・ろう・大理石)\nフレネル = 標準の輪郭に色を重ねる\n"
                   "トゥーン = 明るさを段に分けて塗る\nハーフトーン = 暗い所を網点で塗る\nフラット = 光を受けず基本色のまま",
                   &m->shader, kShaderNames, text3d::kShaderTypeCount);
        material_rgb_row("基本色", "金属では映り込みの色、金属でなければ下地の色", &m->base_color, def.base_color, id + ".base_color");
        {
            const float before = m->opacity;
            if (num_key("不透明度",
                        "下げると後ろが透けます。透明の扱いが「不透明」のときに下げると「半透明」に切り替えます",
                        &m->opacity, percent(0.5f, 0.0f, 100.0f), 1.0f, id + ".opacity")) {
                follow_opacity(*m, before);
            }
        }
        shaded_num(shader_use.metallic, "金属感",
                   toon ? "0% = 当たる光の明るさで段が決まる、100% = 映り込みの明るさで段が決まる" : "0% = プラスチックなど、100% = 金属",
                   &m->metallic, percent(0.5f, 0.0f, 100.0f), def.metallic, ".metallic");
        shaded_num(shader_use.roughness, "粗さ",
                   toon ? "ハイライトと映り込みの大きさ。0% = 小さくくっきり、100% = 出ない" : "0% = 鏡のようにくっきり映る、100% = つや消し",
                   &m->roughness, percent(0.5f, 0.0f, 100.0f), def.roughness, ".roughness");
    }
    draw_shader_section(*m, def);
    if (ui::section("PBR")) {
        shaded_num(shader_use.specular, "スペキュラー", "金属でない面の映り込みの強さ。100% = 屈折率どおり、0% = 映り込みなし", &m->specular,
                   percent(0.5f, 0.0f, 100.0f), def.specular, ".specular");
        shaded_num(shader_use.specular || shader_use.transmission, "屈折率", "金属でない面の映り込みの強さと、透過したときの曲がり方 (水 1.33・ガラス 1.5・ダイヤ 2.42)", &m->ior,
                   {0.005f, 1.0f, 3.0f, "%.3f"}, def.ior, ".ior");
        // 法線マップ・AO の画像に掛ける値 (画像があるときだけ効く)
        ui::begin_disabled(!m->texture(TextureKind::Normal).active());
        num_key("法線の強さ", "法線の画像の凹凸の強さ。テクスチャの「法線」に画像を入れると効きます",
                &m->normal_scale, percent(0.5f, 0.0f, 400.0f), def.normal_scale, id + ".normal_scale");
        ui::end_disabled();
        ui::begin_disabled(!m->texture(TextureKind::Height).active());
        num_key("高さの強さ", "高さの画像の白と黒の差の深さ。画像 1 枚の大きさに対する割合。テクスチャの「高さ」に画像を入れると効きます",
                &m->height_scale, percent(0.1f, 0.0f, 50.0f), def.height_scale, id + ".height_scale");
        check("形も凹凸",
              "高さの画像の分だけ形そのものを彫り、輪郭と影も凹凸にします (薄い所は突き抜けないように浅く彫ります)。オフなら面の模様だけがへこんで見えます。\n"
              "高さの強さや画像のずらしをキーで動かすと、毎フレーム彫り直すので重くなります",
              &m->relief);
        ui::end_disabled();
        shaded_num(shader_use.occlusion, "AO", "AO の画像で陰らせる強さ。テクスチャの「AO」に画像を入れると効きます", &m->occlusion,
                   percent(0.5f, 0.0f, 100.0f), def.occlusion, ".occlusion", m->texture(TextureKind::Occlusion).active());
    }
    if (ui::section("透過")) {
        shaded_num(shader_use.transmission, "透過", "下地の色の代わりに光が中を通ります (ガラス・クリスタル)。金属感が 0% のときに効きます", &m->transmission,
                   percent(0.5f, 0.0f, 100.0f), def.transmission, ".transmission");
        shaded_num(shader_use.transmission, "屈折", "透過した光の曲がり方。0% = 曲がらずまっすぐ透ける、100% = 屈折率どおり", &m->refraction,
                   percent(0.5f, 0.0f, 100.0f), def.refraction, ".refraction");
        shaded_num(shader_use.transmission, "分散", "透過した光の虹色のにじみ (赤と青で屈折率をこの値だけずらす)", &m->dispersion,
                   {0.001f, 0.0f, 0.3f, "%.3f"}, def.dispersion, ".dispersion");
        shaded_num(shader_use.transmission, "透けて見える割合", "透過した面の後ろにある物が見える割合 (クリスタル・ダイヤ)。残りは環境が映ります", &m->see_through,
                   percent(0.5f, 0.0f, 100.0f), def.see_through, ".see_through");
        shaded_num(shader_use.transmission, "厚み", "透過した光が通る深さ。厚いほど中が基本色に濃く染まり (100px ごとに基本色が 1 回掛かる濃さ)、透けて見える後ろのオブジェクトも大きく曲がります。0 なら後ろはまっすぐ透けます",
                   &m->thickness, {0.5f, 0.0f, 10000.0f, "%.1f", "px"}, def.thickness, ".thickness");
    }
    if (ui::section("発光")) {
        material_rgb_row("発光色", "自分で光る色。黒なら光りません", &m->emission, def.emission, id + ".emission");
        num_key("発光の強さ", "発光色に掛ける倍率。1 を超えるとブルームでにじみます", &m->emission_strength,
                {0.01f, 0.0f, 100.0f, "%.2f"}, def.emission_strength, id + ".emission_strength");
        num_key("フレネル", "発光を、輪郭 (見る向きに対して傾いた面) ほど強くする割合。0% = どこも同じ、100% = 輪郭だけ", &m->emission_edge,
                percent(0.5f, 0.0f, 100.0f), def.emission_edge, id + ".emission_edge");
    }
    if (ui::section("テクスチャ")) draw_texture_slots(*m);
    if (ui::section("その他")) {
        static const char* const kAlphaModes[kAlphaModeCount] = {"不透明", "切り抜き", "半透明"};
        combo_enum("透明の扱い",
                   "不透明 = 不透明度を使わない、切り抜き = 不透明度がしきい値より低い所を描かない、半透明 = 不透明度だけ透ける",
                   &m->alpha_mode, kAlphaModes, kAlphaModeCount);
        ui::begin_disabled(m->alpha_mode != AlphaMode::Mask);
        num_key("切り抜きのしきい値", "透明の扱いが「切り抜き」のとき、不透明度がこれより低い所を描きません", &m->alpha_cutoff,
                percent(0.5f, 0.0f, 100.0f), def.alpha_cutoff, id + ".alpha_cutoff");
        ui::end_disabled();
        check("両面", "オンなら面を裏からも描きます (オフ = 裏面カリング。裏から見ると消える)", &m->double_sided);
        static const char* const kProjections[text3d::kUvProjectionCount] = {"UV", "平面", "三面投影"};
        combo_enum("投影",
                   "画像の貼り方。UV = 形ごとの貼り方、平面 = 正面から 1 枚、三面投影 = 前後・左右・上下から (UV の無いモデル向き)。"
                   "視点の右クリックの「UV チェッカー」で見えます",
                   &m->projection, kProjections, text3d::kUvProjectionCount);
        shaded_num(shader_use.iridescence, "虹色", "映り込みの色を薄い膜の干渉の色 (シャボン玉・油膜) にします", &m->iridescence, percent(0.5f, 0.0f, 100.0f),
                   def.iridescence, ".iridescence");
        shaded_num(shader_use.iridescence, "膜の厚さ", "虹色の膜の厚さ。厚さと見る角度で色が変わります", &m->film_thickness,
                   {1.0f, 100.0f, 1200.0f, "%.0f", "nm"}, def.film_thickness, ".film_thickness", m->iridescence > 0.0f);
    }
}

// ユーザーのプリセットの操作 (M1-8)。ファイルの操作なので、シーンの Undo には入らない
const char* const kSavePresetHelp =
    "選んだ質感の今の値と画像を、自作のプリセットとして保存します (キーは含みません)。元の画像を消しても、ほかのプロジェクトでも使えます";

void save_user_preset_later(const std::string& material) {
    later([material] {
        const Material* m = find_material(g.eval, material);  // 今の時間の値 (見えているとおり)
        if (!m) return;
        const PresetSaveResult r = g.user_presets.save(*m, project_file());
        const UserPreset* saved = r.ok() ? g.user_presets.find(r.path) : nullptr;
        show_preset_saved(r, saved ? saved->material.name : m->name);
    });
}
void rename_user_preset_later(const std::string& key, std::string name) {
    later([key, name = std::move(name)] {
        const UserPreset* p = find_user_preset(key);
        if (!p || name.empty() || p->material.name == name) return;
        const std::string file = g.user_presets.rename(p->file, name);
        if (file.empty()) {
            g.status = L"プリセットの名前を変えられません";
            return;
        }
        if (g.sel_preset == key) g.sel_preset = kUserPresetKey + file;
    });
}
void delete_user_preset_later(const std::string& key) {
    later([key] {
        const UserPreset* p = find_user_preset(key);
        if (!p) return;
        if (!preset_deletable(preset_directory(*p))) {  // Delete キー
            g.status = from_utf8(preset_delete_help(false));
            return;
        }
        const std::string name = p->material.name;
        const bool ok = g.user_presets.remove(p->file);
        if (ok && g.sel_preset == key) g.sel_preset.clear();
        show_preset_deleted(ok, name);
    });
}
// key のプリセットのフォルダ (空なら質感のプリセットを保存するフォルダ)
void open_preset_folder_later(const std::string& key = {}) {
    later([key] {
        const UserPreset* p = find_user_preset(key);
        open_preset_folder(p ? directory_of(from_utf8(p->file)) : preset_folder(PresetKind::Material));
    });
}

// プリセットを選んだときの右の設定 (値は変えられない。シーンに足すと変えられる)
void add_preset_material_later(const std::string& key) {
    later([key] {
        const std::optional<Material> values = preset_material_of(key);
        if (!values) return;
        const std::string id = add_material(g.scene, *values);
        g.material_list = MaterialList::Scene;
        select_material(id);
        structure_changed();
    });
}

void draw_preset_inspector() {
    std::optional<Material> m = preset_material_of(g.sel_preset);
    if (!m) {
        ui::note("下の質感の一覧から選んでください");
        return;
    }
    const bool user = is_user_preset_key(g.sel_preset);
    ui::title("プリセット", m->name.c_str(), user ? kUserPresetMark : nullptr);
    m->id = "_preset";
    draw_material_preview(*m);
    ui::note("プリセットの値は変えられません。視点の立体へドラッグするか「シーンに追加」で、このプリセットの新しい質感を作ります");
    if (ui::button("シーンに追加", "このプリセットの質感をシーンの質感の一覧に足して選びます")) add_preset_material_later(g.sel_preset);
    if (const UserPreset* p = find_user_preset(g.sel_preset)) {
        ImGui::SameLine();
        const bool deletable = preset_deletable(preset_directory(*p));
        ui::begin_disabled(!deletable);
        if (ui::button("削除", preset_delete_help(deletable))) delete_user_preset_later(g.sel_preset);
        ui::end_disabled();
    }
}

//---------------------------------------------------------------------
//	質感の窓 (M1-3): 下の区画の「質感」タブ (サムネイルの格子)
//---------------------------------------------------------------------
const char* const kMaterialPanelHelp =
    "クリック: 選ぶ (右の設定に項目が出ます)\n"
    "ダブルクリック・F2: 名前を変更\n"
    "視点の立体へドラッグ: 離した所の面 (前面・ベベル・側面・縁取りなど) に割り当て\n"
    "Shift を押しながら離す: そのオブジェクトの全部の面に割り当て (選択中の物の上なら、選択中の全部)\n"
    "Ctrl を押しながら離す: モデルのそのメッシュだけに割り当て\n"
    "右クリック: 選択中のオブジェクトにまとめて割り当て\n"
    "右の設定の質感の行へドラッグ: その枠に割り当て\n"
    "プリセットを落とす: そのプリセットの新しい質感を作って割り当て\n"
    "プリセットとして保存: 画像ごと、プリセットの列に自作のプリセットとして足す (F2: 名前を変更 / Delete: 削除)\n"
    "シーンの列でドラッグ: 並び替え\n"
    "Delete: 削除 / Ctrl+D: 複製 / Ctrl+C・Ctrl+V: コピー・ペースト";

void new_material_later() {
    later([] {
        const std::string id = add_material(g.scene, "質感");
        g.material_list = MaterialList::Scene;
        select_material(id);
        structure_changed();
    });
}
// PBR セットの読み込み (M1-5b): フォルダか画像を選ぶ → ファイルの名前でスロットに振り分けて、セットごとに質感を作る
constexpr int kPbrFolderDepth = 2;               // 選んだフォルダの中のフォルダを見る段 (名前/textures/ など)
constexpr std::size_t kPbrFolderFiles = 4000;    // 見るファイルの数の上限 (間違えて大きなフォルダを選んだとき用)

void load_pbr_sets(const std::vector<PbrSet>& sets) {
    if (sets.empty()) {
        g.status = L"PBR セットが見つかりません (ファイル名の color・normal・roughness などで見分けます)";
        return;
    }
    std::string last;
    for (const PbrSet& set : sets) last = add_pbr_set(g.scene, set, project_file());
    g.status = format(L"PBR セットから質感を %d 個作りました", static_cast<int>(sets.size()));
    g.material_list = MaterialList::Scene;
    select_material(last);
    structure_changed();
}
void load_pbr_folder_later() {
    later([] {
        std::wstring folder;
        if (!choose_folder(g.hwnd, L"PBR セットのフォルダ", folder)) return;
        std::vector<std::string> files;
        for (const std::wstring& f : list_files(folder, kPbrFolderDepth, kPbrFolderFiles)) files.push_back(u8(f));
        load_pbr_sets(find_pbr_sets(files));
    });
}
void load_pbr_images_later() {
    later([] {
        std::vector<std::wstring> chosen;
        if (!choose_open_paths(g.hwnd, L"PBR セットの画像", text3d::win::kImageFileFilter, chosen)) return;
        std::vector<std::string> files;
        if (chosen.size() == 1) {
            // 1 枚だけなら、同じフォルダの同じセットの画像も集める
            for (const std::wstring& f : list_files(directory_of(chosen.front()), 0, kPbrFolderFiles)) files.push_back(u8(f));
            load_pbr_sets(find_pbr_set_of(u8(chosen.front()), files));
            return;
        }
        for (const std::wstring& f : chosen) files.push_back(u8(f));
        load_pbr_sets(find_pbr_sets(files));
    });
}
const char* const kPbrFolderHelp = "フォルダの中の画像を、ファイル名でスロットに振り分けます。セットが何組もあれば、それぞれ質感を作ります";
const char* const kPbrImagesHelp = "1 枚だけ選ぶと、同じフォルダの同じセットの画像も集めます";
void duplicate_material_later(const std::string& id) {
    later([id] {
        const std::string copy = duplicate_material(g.scene, id);
        if (copy.empty()) return;
        if (g.material_list == MaterialList::Unused) g.material_list = MaterialList::Scene;  // 複製は未使用でも見える列へ
        select_material(copy);
        structure_changed();
    });
}
void delete_material_later(const std::string& id) {
    later([id] {
        if (!delete_material(g.scene, id)) return;
        if (g.sel == Selection::Material && g.sel_material == id) g.sel_material.clear();
        invalidate_labels();
        structure_changed();
    });
}
void copy_material(const std::string& id) {
    const std::string ids[] = {id};
    ImGui::SetClipboardText(copy_materials(g.scene, ids).c_str());
}
void paste_material_later() {
    const char* clip = ImGui::GetClipboardText();
    std::string text = clip ? clip : "";
    later([text = std::move(text)] {
        const std::vector<std::string> added = paste_materials(g.scene, text);
        if (added.empty()) {
            g.status = L"貼り付けられる質感がありません";
            return;
        }
        g.material_list = MaterialList::Scene;
        select_material(added.back());
        structure_changed();
    });
}
void remove_unused_later() {
    later([] {
        if (remove_unused_materials(g.scene) == 0) return;
        if (g.sel == Selection::Material && !find_material(g.scene, g.sel_material)) g.sel_material.clear();
        invalidate_labels();
        structure_changed();
    });
}
void rename_material_later(const std::string& id, std::string name) {
    later([id, name = std::move(name)] {
        const Material* m = find_material(g.scene, id);
        if (!m || m->name == name) return;
        rename_material(g.scene, id, name);
        invalidate_labels();
        structure_changed();
    });
}
void move_material_later(const std::string& id, const std::string& before) {
    later([id, before] {
        int to = -1;
        for (std::size_t i = 0; i < g.scene.materials.size(); ++i) {
            if (g.scene.materials[i].id == before) to = static_cast<int>(i);
        }
        if (to < 0 || id == before) return;
        move_material(g.scene, id, to);
        structure_changed();
    });
}
void start_rename(const Material& m) {
    g.renaming_material = m.id;
    g.rename_text = m.name;
}
void start_rename_preset(const UserPreset& p) {
    g.renaming_material = user_preset_key(p);
    g.rename_text = p.material.name;
}
// 格子の 1 マス (シーンの質感)。index: 並び替えの先 (シーンの列だけ)
void material_cell(const Material& m, float size, bool reorder) {
    ImGui::PushID(m.id.c_str());
    const bool selected = g.sel == Selection::Material && g.sel_material == m.id;
    const int users = material_users(m.id);
    char sub[16] = "";
    if (users > 0) std::snprintf(sub, sizeof(sub), "%d", users);
    const float pad = ui::px(ui::space::xs);
    const ImTextureID tex = material_thumb(m, size - pad * 2.0f);
    const bool renaming = g.renaming_material == m.id;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ui::thumbnail_cell("##cell", tex, size, renaming ? "" : (m.name.empty() ? "(名前なし)" : m.name.c_str()), sub, selected)) {
        select_material(m.id);
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) start_rename(m);
    ui::drag_source(kMaterialPayload, "m:" + m.id, drag_label(m.name).c_str());
    if (reorder) {
        std::string payload;
        if (ui::drop_target(kMaterialPayload, &payload) && payload.rfind("m:", 0) == 0) move_material_later(payload.substr(2), m.id);
    }
    if (ui::begin_item_menu("##menu")) {
        select_material(m.id);
        assign_picked_command({m.id, std::nullopt, m.name});
        ui::menu_separator();
        if (ui::command("名前を変更", "F2")) start_rename(m);
        if (ui::command("複製", "Ctrl+D")) duplicate_material_later(m.id);
        if (ui::command("プリセットとして保存", nullptr, kSavePresetHelp)) save_user_preset_later(m.id);
        if (ui::command("コピー", "Ctrl+C")) copy_material(m.id);
        if (ui::command("ペースト", "Ctrl+V")) paste_material_later();
        ImGui::Separator();
        if (ui::command("削除", "Delete", users > 0 ? "使っている枠は割り当てなし (なし・前面と同じ など) に戻ります" : nullptr)) {
            delete_material_later(m.id);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, ImVec2(size, size))) rename_material_later(m.id, g.rename_text);
    ImGui::PopID();
}

// プリセットの 1 マス。user: 自作のプリセット (名前の変更と削除ができる)。内蔵なら null
void preset_cell(const std::string& key, const std::string& name, float size, const UserPreset* user) {
    ImGui::PushID(key.c_str());
    const bool selected = g.sel == Selection::Preset && g.sel_preset == key;
    const bool renaming = user && g.renaming_material == key;
    const float pad = ui::px(ui::space::xs);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const auto select = [&] {
        g.sel = Selection::Preset;
        g.sel_preset = key;
    };
    if (ui::thumbnail_cell("##cell", preset_thumb(key, size - pad * 2.0f), size, renaming ? "" : name.c_str(),
                           user && !renaming ? kUserPresetMark : nullptr, selected)) {
        select();
    }
    if (user && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) start_rename_preset(*user);
    ui::drag_source(kMaterialPayload, key, drag_label(name).c_str());
    if (ui::begin_item_menu("##menu")) {
        select();
        if (ui::command("シーンに追加", nullptr, "このプリセットの質感をシーンの質感の一覧に足します")) add_preset_material_later(key);
        assign_picked_command(preset_drag(key));
        if (user) {
            ui::menu_separator();
            if (ui::command("名前を変更", "F2")) start_rename_preset(*user);
            if (ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) open_preset_folder_later(key);
            ui::menu_separator();
            const bool deletable = preset_deletable(preset_directory(*user));
            if (ui::command("削除", "Delete", preset_delete_help(deletable), deletable)) delete_user_preset_later(key);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, ImVec2(size, size))) rename_user_preset_later(key, g.rename_text);
    ImGui::PopID();
}

// 下の区画の一覧の共通の部品 (質感・モデル)
// サムネイルの大きさの欄 (名前・値・単位・(?) をまとめて折り返す)
void thumb_size_field() {
    const float field_w = ImGui::GetFontSize() * ui::kThumbSizeFieldEm;
    ui::same_line_or_wrap(ImGui::CalcTextSize("大きさpx").x + field_w + ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x * 3.0f,
                          ui::px(ui::space::l));
    ui::note_inline("大きさ");
    ui::help("サムネイルの大きさ (エディタの表示だけ)");
    ImGui::SameLine();
    if (g.thumb_size <= 0.0f) g.thumb_size = ui::kThumbSize;
    ui::drag_number_width("##thumb_size", &g.thumb_size, {0.5f, ui::kThumbMin, ui::kThumbMax, "%.0f", "px"}, ui::kThumbSize, field_w);
}
// 残りの場所いっぱいの格子 (低くて 1 行しか入らないときは横に流す)
class ThumbnailGrid {
public:
    ThumbnailGrid(const char* id, float size) {
        const ImVec2 cell = ui::thumbnail_cell_size(size);
        const bool flow_x = ImGui::GetContentRegionAvail().y < cell.y * 2.0f + gap_ * 3.0f;
        ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_None,
                          flow_x ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_None);
        if (!flow_x) columns_ = std::max(1, static_cast<int>((ImGui::GetContentRegionAvail().x + gap_) / (cell.x + gap_)));
    }
    ~ThumbnailGrid() { ImGui::EndChild(); }
    ThumbnailGrid(const ThumbnailGrid&) = delete;
    ThumbnailGrid& operator=(const ThumbnailGrid&) = delete;
    // 次のマスを置く場所へ
    void next() {
        if (count_ % columns_ != 0) ImGui::SameLine(0.0f, gap_);
        ++count_;
    }
    bool empty() const { return count_ == 0; }

private:
    float gap_ = ui::px(ui::space::s);
    int columns_ = std::numeric_limits<int>::max();
    int count_ = 0;
};

void draw_material_panel() {
    const Material* selm = g.sel == Selection::Material ? find_material(g.eval, g.sel_material) : nullptr;
    const std::vector<std::string> unused = unused_materials(g.eval);
    // 上の列: 操作 (窓が狭ければ折り返す)
    if (ui::button("新規", "新しい質感 (白い金属) を一覧に足します")) new_material_later();
    ui::same_line_button("PBR セット");
    if (ui::button("PBR セット", "ネットで配布されている PBR テクスチャのセット (1 つの質感 = 数枚の画像) から質感を作ります")) {
        ui::open_menu("##pbr_set");
    }
    if (ui::begin_menu("##pbr_set")) {
        if (ui::menu_item("フォルダを読み込み...", kPbrFolderHelp)) load_pbr_folder_later();
        if (ui::menu_item("画像を読み込み...", kPbrImagesHelp)) load_pbr_images_later();
        ui::end_menu();
    }
    ui::same_line_button("複製");
    ui::begin_disabled(!selm);
    if (ui::button("複製", "選んだ質感を値とキーごと複製します (Ctrl+D)") && selm) duplicate_material_later(selm->id);
    ui::same_line_button("削除");
    if (ui::button("削除", "選んだ質感を削除します。使っている枠は割り当てなし (なし・前面と同じ など) に戻ります (Delete)") && selm) {
        delete_material_later(selm->id);
    }
    ui::same_line_button("プリセットとして保存");
    if (ui::button("プリセットとして保存", kSavePresetHelp) && selm) save_user_preset_later(selm->id);
    ui::same_line_button("コピー");
    if (ui::button("コピー", "選んだ質感をクリップボードへ (別の 3Dシーンにも貼れます。Ctrl+C)") && selm) copy_material(selm->id);
    ui::end_disabled();
    ui::same_line_button("ペースト");
    if (ui::button("ペースト", "クリップボードの質感を新しい質感として足します (Ctrl+V)")) paste_material_later();
    ui::same_line_button("未使用を削除");
    {
        char help[128];
        std::snprintf(help, sizeof(help), "どこからも使われていない質感をすべて削除します (%zu 個)", unused.size());
        ui::begin_disabled(unused.empty());
        if (ui::button("未使用を削除", help)) remove_unused_later();
        ui::end_disabled();
    }
    thumb_size_field();
    ui::help_mark(kMaterialPanelHelp);

    // 左の細い列: シーン / プリセット / 未使用
    std::size_t scene_count = 0;
    for (const Material& m : g.eval.materials) scene_count += is_reserved_material(m.id) ? 0 : 1;
    ImGui::BeginChild("##material_lists", ImVec2(ui::px(ui::kMaterialListWidth), 0.0f), ImGuiChildFlags_Borders);
    const auto list_row = [](const char* label, std::size_t n, MaterialList which, const char* help) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s  %zu###%s", label, n, label);
        const bool pressed = ui::list_item(buf, g.material_list == which);
        if (pressed) g.material_list = which;
        ui::help(help);
        return pressed;
    };
    list_row("シーン", scene_count, MaterialList::Scene, "このシーンの質感");
    if (list_row("プリセット", preset_choices().size() + g.user_presets.list().size(), MaterialList::Presets,
                 "用意してある質感と自作のプリセット (落とすと新しい質感を作って割り当て)")) {
        later([] { g.user_presets.reload(); });  // フォルダに足したファイルも出す
    }
    list_row("未使用", unused.size(), MaterialList::Unused, "シーンの質感のうち、どこからも使われていないもの");
    ImGui::EndChild();
    ImGui::SameLine();

    const float size = std::floor(ui::px(std::clamp(g.thumb_size, ui::kThumbMin, ui::kThumbMax)));
    ThumbnailGrid grid("##material_grid", size);
    g.materials_focused = ImGui::IsWindowFocused();
    switch (g.material_list) {
        case MaterialList::Scene:
            for (const Material& m : g.eval.materials) {
                if (is_reserved_material(m.id)) continue;
                grid.next();
                material_cell(m, size, true);
            }
            if (grid.empty()) ui::note("質感はまだありません。「新規」か、プリセットを視点の立体へドラッグすると作れます");
            break;
        case MaterialList::Presets:
            for (const UserPreset& p : g.user_presets.list()) {
                grid.next();
                preset_cell(user_preset_key(p), p.material.name, size, &p);
            }
            for (const SelectChoice& c : preset_choices()) {
                grid.next();
                preset_cell(preset_key(c.value), c.label, size, nullptr);
            }
            break;
        case MaterialList::Unused:
            for (const std::string& id : unused) {
                if (const Material* m = find_material(g.eval, id)) {
                    grid.next();
                    material_cell(*m, size, false);
                }
            }
            if (grid.empty()) ui::note("未使用の質感はありません");
            break;
    }
    // 何も無い所の右クリック
    if (ui::begin_area_menu("##material_area")) {
        if (ui::command("新規")) new_material_later();
        if (ui::begin_submenu("PBR セット")) {
            if (ui::command("フォルダを読み込み...", nullptr, kPbrFolderHelp)) load_pbr_folder_later();
            if (ui::command("画像を読み込み...", nullptr, kPbrImagesHelp)) load_pbr_images_later();
            ui::end_submenu();
        }
        if (ui::command("ペースト", "Ctrl+V")) paste_material_later();
        if (ui::command("未使用を削除", nullptr, nullptr, !unused.empty())) remove_unused_later();
        if (ui::command("プリセットのフォルダを開く", nullptr, kPresetFolderHelp)) open_preset_folder_later();
        ui::end_menu();
    }
    // キー (一覧にキーボードが向いていて、名前を打っていないとき)
    if (g.materials_focused && g.renaming_material.empty() && !ImGui::GetIO().WantTextInput) {
        if (selm) {
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) delete_material_later(selm->id);
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) duplicate_material_later(selm->id);
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) copy_material(selm->id);
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) start_rename(*selm);
        } else if (g.sel == Selection::Preset && g.material_list == MaterialList::Presets) {
            if (const UserPreset* p = find_user_preset(g.sel_preset)) {
                if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) delete_user_preset_later(g.sel_preset);
                if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) start_rename_preset(*p);
            }
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) paste_material_later();
    }
}

//---------------------------------------------------------------------
//	モデルの一覧 (M2-33): 下の区画の「モデル」タブ
//---------------------------------------------------------------------
const char* const kModelPanelHelp =
    "クリック: 選ぶ\n"
    "ダブルクリック: シーンに追加\n"
    "視点へドラッグ: 離した所に追加\n"
    "F2: 名前を変更 / Delete: 削除 (自作のプリセットだけ)\n"
    "Plugin\\scene3d\\Model に置いた glTF・OBJ・SVG のファイルも並びます";

void start_rename_model(const StoredPreset& p) {
    g.renaming_material = p.path;
    g.rename_text = p.name;
}
void rename_model_preset_later(const std::string& path, std::string name) {
    later([path, name = std::move(name)] {
        const StoredPreset* p = g.model_presets.find(path);
        if (!p || name.empty() || p->name == name) return;
        if (!g.model_presets.rename(path, name)) g.status = L"プリセットの名前を変えられません";
    });
}
void delete_model_preset_later(const std::string& path) {
    later([path] {
        const StoredPreset* p = g.model_presets.find(path);
        if (!p) return;
        if (!preset_deletable(parent_directory(path))) {  // Delete キー
            g.status = from_utf8(preset_delete_help(false));
            return;
        }
        const std::string name = p->name;
        const bool ok = g.model_presets.remove(path);
        if (ok && g.sel_model == path) g.sel_model.clear();
        show_preset_deleted(ok, name);
        g.model_thumbs.refresh();
    });
}

// 一覧の 1 マス。preset: 自作のプリセット (フォルダに置いたファイルなら null)
void model_cell(const std::string& key, const std::string& name, float size, const StoredPreset* preset) {
    ImGui::PushID(key.c_str());
    const bool renaming = preset && g.renaming_material == key;
    const ImVec2 image(size, size);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    // 見えているマスだけ読む (大きなモデルもあるため)
    ModelThumbnails::Thumb thumb;
    if (ImGui::IsRectVisible(ui::thumbnail_cell_size(size))) {
        const int px = static_cast<int>(size - ui::px(ui::space::xs) * 2.0f);
        thumb = preset ? g.model_thumbs.get(*preset, px) : g.model_thumbs.get(key, px);
    }
    const char* mark = renaming ? nullptr : !thumb.error.empty() ? "(読めません)" : preset ? kUserPresetMark : nullptr;
    const std::string help = thumb.error.empty() ? name : name + "\n" + thumb.error;
    if (ui::thumbnail_cell("##cell", thumb.tex, image, renaming ? "" : name.c_str(), mark, g.sel_model == key, help.c_str())) g.sel_model = key;
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) add_model_item_later(key);
    ui::drag_source(kModelPayload, key, drag_label(name).c_str());
    if (ui::begin_item_menu("##menu")) {
        g.sel_model = key;
        if (ui::command("シーンに追加", nullptr, "選んでいるモデルを原点に足します")) add_model_item_later(key);
        ui::menu_separator();
        if (preset && ui::command("名前を変更", "F2")) start_rename_model(*preset);
        if (ui::command(preset ? "プリセットのフォルダを開く" : "ファイルのフォルダを開く", nullptr, preset ? kPresetFolderHelp : nullptr)) {
            later([key] { open_preset_folder(directory_of(from_utf8(key))); });
        }
        if (preset) {
            ui::menu_separator();
            const bool deletable = preset_deletable(parent_directory(key));
            if (ui::command("削除", "Delete", preset_delete_help(deletable), deletable)) delete_model_preset_later(key);
        }
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, image)) rename_model_preset_later(key, g.rename_text);
    ImGui::PopID();
}

void draw_model_panel() {
    const std::vector<StoredPreset>& presets = g.model_presets.list();
    const std::vector<std::string>& files = g.model_presets.files();
    const StoredPreset* picked = g.model_presets.find(g.sel_model);
    const bool any_picked = picked || std::find(files.begin(), files.end(), g.sel_model) != files.end();
    // 上の列: 操作 (窓が狭ければ折り返す)
    ui::begin_disabled(!any_picked);
    if (ui::button("シーンに追加", "選んだモデルを原点に足します (視点へドラッグすると、離した所に足します)")) add_model_item_later(g.sel_model);
    ui::end_disabled();
    const Object* model = picked_model();
    ui::same_line_button("プリセットとして保存");
    ui::begin_disabled(!model);
    if (ui::button("プリセットとして保存", model ? kSaveModelHelp : "モデルのオブジェクトを選ぶと保存できます") && model) save_model_preset_later(model->id);
    ui::end_disabled();
    ui::same_line_button("フォルダを開く");
    if (ui::button("フォルダを開く", kPresetFolderHelp)) later([] { open_preset_folder(preset_folder(PresetKind::Model)); });
    thumb_size_field();
    ui::help_mark(kModelPanelHelp);

    const float size = std::floor(ui::px(std::clamp(g.thumb_size, ui::kThumbMin, ui::kThumbMax)));
    ThumbnailGrid grid("##model_grid", size);
    g.materials_focused = ImGui::IsWindowFocused();
    for (const StoredPreset& p : presets) {
        grid.next();
        model_cell(p.path, p.name, size, &p);
    }
    for (const std::string& f : files) {
        grid.next();
        model_cell(f, asset_file_name({f, {}}), size, nullptr);
    }
    if (presets.empty() && files.empty()) {
        ui::note("モデルを選んで「プリセットとして保存」を押すと並びます。「フォルダを開く」で開いた所に glTF・OBJ・SVG を置いても並びます");
    }
    // キー (一覧にキーボードが向いていて、名前を打っていないとき)
    if (picked && g.materials_focused && g.renaming_material.empty() && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) delete_model_preset_later(picked->path);
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) start_rename_model(*picked);
    }
}

// 下の区画のタブ (タイムライン / 質感 / モデル)。同じ行に続けて区画の中身の 1 行目を置く
void draw_bottom_tabs() {
    const auto tab = [](const char* label, BottomTab which, const char* help) {
        const bool pressed = ui::tab(label, g.bottom_tab == which, help);
        if (pressed) g.bottom_tab = which;
        return pressed;
    };
    tab("タイムライン", BottomTab::Timeline, "キーとイージング");
    ImGui::SameLine(0.0f, 0.0f);
    tab("質感", BottomTab::Materials, "質感の一覧 (サムネイルを視点の立体へドラッグで割り当て)");
    ImGui::SameLine(0.0f, 0.0f);
    if (tab("モデル", BottomTab::Models, "モデルのプリセットの一覧 (サムネイルを視点へドラッグでシーンに追加)")) {
        later([] {  // フォルダに足したファイルも出す
            g.model_presets.reload();
            g.model_thumbs.refresh();
        });
    }
    ImGui::SameLine(0.0f, ui::px(ui::space::l));
}

void draw_inspector() {
    if (g.sel == Selection::Object || g.sel == Selection::Text) {
        const std::size_t n = picked_ids().size();
        if (n >= 2) draw_align_section(n);
    }
    switch (g.sel) {
        case Selection::Text:
            draw_text_inspector();
            return;
        case Selection::TextAnim:
            draw_text_anim_inspector();
            return;
        case Selection::Object:
            draw_object_inspector();
            return;
        case Selection::Lighting:
            draw_lighting_inspector();
            return;
        case Selection::Effects:
            draw_effects_inspector();
            return;
        case Selection::Camera:
            draw_camera_inspector();
            return;
        case Selection::Environment:
            draw_environment_inspector();
            return;
        case Selection::Fog:
            draw_fog_inspector();
            return;
        case Selection::Controls:
            draw_controls_inspector();
            return;
        case Selection::Settings:
            draw_settings_inspector();
            return;
        case Selection::Material:
            draw_material_inspector();
            return;
        case Selection::Preset:
            draw_preset_inspector();
            return;
        case Selection::None:
            break;
    }
    ui::note("左の一覧から選んでください");
}

//---------------------------------------------------------------------
//	画面: 中 (視点)
//---------------------------------------------------------------------
// 視点のカメラ (描く大きさ size。render_view と同じ写り方)
FrameCamera view_camera(ImVec2 size) {
    const float scene_h = static_cast<float>(std::max(g.scene.settings.height, 1));
    const Camera c = view_cam_in(g.shown);
    return make_frame_camera(&c, size.x, size.y, scene_h, size.y / scene_h);
}

// 視点のライト・カメラの印 (形の無いライト・カメラを視点で見て選ぶため。S4-5・M2-1)
struct LightMark {
    std::string id;
    LightType type = LightType::Point;
    ImVec2 at;                  // 印の場所 (視点の左上から px)
    bool aim = false;           // 照らす向きの線を出す
    ImVec2 aim_to;              // 向きの線の先
    std::vector<ImVec2> outline;  // エリアの面の縁 (閉じた線)
    bool target = false;        // 注視点を向けている (M2-3。選んでいるときだけ注視点の印と線を出す)
    ImVec2 target_at;           // 注視点の場所
    bool camera = false;        // カメラ (M2-1。aim = 見ている向きの線)
    bool active = false;        // 描画カメラ (印を塗る)
    // カメラの枠 (12/22。エディットカメラで見ているとき): 注視点の面で写る範囲の 4 隅 (左上・右上・右下・左下)。
    // 印から 4 隅への線と四角で四角すいを描き、下の面を塗って上下を分かるようにする。隅が視点の後ろなら空
    std::vector<ImVec2> frame;
    std::vector<ImVec2> focus;  // 被写界深度が有効なとき: ピントが合う面の 4 隅 (選んでいるときだけ出す。M2-25b)
};

// 見えるライト・カメラの印 (視点の後ろのものは出さない。描画カメラで見ているとき、そのカメラは視点そのものなので出ない)
std::vector<LightMark> light_marks(ImVec2 size) {
    std::vector<LightMark> out;
    const FrameCamera cam = view_camera(size);
    const auto project = [&](Vec3 p, ImVec2& at) {
        const text3d::ScreenPoint sp = text3d::project_to_screen(cam.view_proj, p, size.x, size.y);
        at = ImVec2(sp.x, sp.y);
        return sp.visible;
    };
    const Object* active_cam = active_camera_object(g.shown);
    for (const Object& o : g.shown.objects) {
        if (o.type == ObjectType::Camera && is_visible(g.shown, o)) {
            if (viewing_render_camera() && &o == active_cam) continue;
            const Camera c = world_camera(g.shown, o);
            LightMark m;
            m.id = o.id;
            m.camera = true;
            m.active = &o == active_cam;
            if (!project(c.position, m.at)) continue;
            const Vec3 d = c.target - c.position;
            const float len = text3d::length(d);
            if (len > 1e-3f) {
                const float k = text3d::length(c.position - cam.eye) * ui::px(ui::kLightAim) / std::max(cam.focal_px, 1.0f);
                m.aim = project(c.position + d * (k / len), m.aim_to);
            }
            if (o.camera.aim) m.target = project(c.target, m.target_at);  // オフなら注視点の印は出さない
            if (!viewing_render_camera()) {
                const float aspect = static_cast<float>(std::max(g.shown.settings.width, 1)) /
                                     static_cast<float>(std::max(g.shown.settings.height, 1));
                for (const Vec3& p : camera_frame_corners(c, aspect)) {
                    ImVec2 at;
                    if (!project(p, at)) {
                        m.frame.clear();
                        break;
                    }
                    m.frame.push_back(at);
                }
                if (c.dof && len > 1e-3f) {
                    for (const Vec3& p : camera_frame_corners(c, aspect)) {
                        ImVec2 at;
                        if (!project(c.position + (p - c.position) * (c.focus_depth / len), at)) {
                            m.focus.clear();
                            break;
                        }
                        m.focus.push_back(at);
                    }
                }
            }
            out.push_back(std::move(m));
            continue;
        }
        if (o.type != ObjectType::Light || !is_visible(g.shown, o)) continue;
        const text3d::Mat4 w = world_matrix(g.shown, o);
        const Vec3 pos{w.m[0][3], w.m[1][3], w.m[2][3]};
        LightMark m;
        m.id = o.id;
        m.type = o.light.type;
        if (!project(pos, m.at)) continue;
        const auto axis = [&](int c) { return text3d::normalize(Vec3{w.m[0][c], w.m[1][c], w.m[2][c]}); };
        if (light_has_direction(o.light)) {
            // 画面でいつも同じくらいの長さに見えるよう、視点からの距離に合わせる
            const float k = text3d::length(pos - cam.eye) * ui::px(ui::kLightAim) / std::max(cam.focal_px, 1.0f);
            m.aim = project(pos + axis(2) * k, m.aim_to);
        }
        if (light_aims(o.light)) {
            const text3d::Mat4 pw = parent_world(g.shown, o);
            const text3d::Vec4 t = pw * text3d::Vec4{o.light.target.x, o.light.target.y, o.light.target.z, 1.0f};
            m.target = project(Vec3{t.x, t.y, t.z}, m.target_at);
        }
        if (m.type == LightType::Area) {
            const Vec3 r = axis(0) * (o.light.width * 0.5f);
            const bool disc = o.light.area_shape == AreaShape::Disc;
            const Vec3 u = axis(1) * ((disc ? o.light.width : o.light.height) * 0.5f);
            const int n = disc ? 32 : 4;
            for (int i = 0; i < n; ++i) {
                Vec3 p;
                if (disc) {
                    const float a = static_cast<float>(i) * 6.2831853f / static_cast<float>(n);
                    p = pos + r * std::cos(a) + u * std::sin(a);
                } else {
                    const float sx = (i == 0 || i == 3) ? -1.0f : 1.0f, sy = i < 2 ? -1.0f : 1.0f;
                    p = pos + r * sx + u * sy;
                }
                ImVec2 at;
                if (!project(p, at)) {
                    m.outline.clear();
                    break;
                }
                m.outline.push_back(at);
            }
        }
        out.push_back(std::move(m));
    }
    return out;
}

// 点 (x, y) の近くのライトの印 (一番近いもの)。無ければ空
std::string pick_light_mark(float x, float y, ImVec2 size) {
    const float reach = ui::px(ui::kLightMark) * 1.5f;
    std::string best;
    float best_d = reach * reach;
    for (const LightMark& m : light_marks(size)) {
        const float dx = m.at.x - x, dy = m.at.y - y;
        const float d = dx * dx + dy * dy;
        if (d <= best_d) {
            best_d = d;
            best = m.id;
        }
    }
    return best;
}

void draw_light_marks(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    const float r = ui::px(ui::kLightMark), line = ui::px(ui::kLine);
    const auto at = [&](ImVec2 p) { return ImVec2(pos.x + p.x, pos.y + p.y); };
    for (const LightMark& m : light_marks(size)) {
        const ImU32 col = is_picked(m.id) ? ui::color::accent : ui::color::text;
        if (m.outline.size() >= 2) {
            for (std::size_t i = 0; i < m.outline.size(); ++i) {
                dl->AddLine(at(m.outline[i]), at(m.outline[(i + 1) % m.outline.size()]), col, line);
            }
        }
        if (m.frame.size() == 4) {
            // カメラの枠: 下の面 (印・右下・左下) を薄く塗り、印から 4 隅への線と注視点の面の四角
            dl->AddTriangleFilled(at(m.at), at(m.frame[2]), at(m.frame[3]),
                                  is_picked(m.id) ? ui::color::camera_frame_fill_picked : ui::color::camera_frame_fill);
            for (std::size_t i = 0; i < 4; ++i) {
                dl->AddLine(at(m.at), at(m.frame[i]), col, line);
                dl->AddLine(at(m.frame[i]), at(m.frame[(i + 1) % 4]), col, line);
            }
        }
        if (m.focus.size() == 4 && is_picked(m.id)) {
            for (std::size_t i = 0; i < 4; ++i) dl->AddLine(at(m.focus[i]), at(m.focus[(i + 1) % 4]), ui::color::text_weak, line);
        }
        if (m.aim && m.frame.empty()) dl->AddLine(at(m.at), at(m.aim_to), col, line);
        if (m.target && is_picked(m.id)) {
            // 注視点: 印から注視点への線と、注視点の十字
            const float c = ui::px(ui::kLightMark) * 0.6f;
            const ImVec2 t = at(m.target_at);
            dl->AddLine(at(m.at), t, ui::color::text_weak, line);
            dl->AddLine(ImVec2(t.x - c, t.y), ImVec2(t.x + c, t.y), col, line * 2.0f);
            dl->AddLine(ImVec2(t.x, t.y - c), ImVec2(t.x, t.y + c), col, line * 2.0f);
        }
        // 輪郭を背景の色で縁取って、明るい所でも見えるように
        if (m.camera) {
            ui::camera_glyph(dl, at(m.at), r + line, ui::color::bg, line * 3.0f, m.active);
            ui::camera_glyph(dl, at(m.at), r, col, line, m.active);
            continue;
        }
        ui::light_glyph(dl, at(m.at), r + line, ui::color::bg, line * 3.0f, m.type == LightType::Directional);
        ui::light_glyph(dl, at(m.at), r, col, line, m.type == LightType::Directional);
    }
}

// 視点の点 (視点の左上から px) に写っている、選ぶオブジェクト (グループの中身は一番外のグループ。deeper なら 1 つ中へ)。
// ライト・カメラは印の近く。何も無ければ空
std::string view_target_at(float x, float y, ImVec2 size, bool deeper) {
    // ライト・カメラの印を先に (形が無いので、印の近くをクリックして選ぶ)
    if (std::string light = pick_light_mark(x, y, size); !light.empty()) return light;
    if (!g.worker) return {};
    std::vector<std::shared_ptr<const BuiltShape>> keep;  // 調べ終わるまで形を持っておく
    const FrameCamera camera = view_camera(size);
    const std::optional<SurfaceHit> hit =
        pick_surface(g.shown, camera, size.x, size.y, x, y, [&](const Object& o) -> const text3d::TextMesh* {
            std::shared_ptr<const BuiltShape> shape = g.worker->shape(o.id);
            if (!shape || !shape->mesh) return nullptr;
            keep.push_back(shape);
            return shape->mesh.get();
        }, worker_shape);
    // 煙・雲 (M2-55): 後ろの物を半分より多く隠しているか、後ろに何も無ければ、そちらを選ぶ
    std::string id = pick_volume(g.shown, camera, size.x, size.y, x, y, hit ? hit->depth : std::numeric_limits<float>::infinity());
    if (id.empty() && hit) id = hit->id;
    if (id.empty()) id = pick_motes(g.shown, camera, size.x, size.y, x, y);  // 浮遊物 (M2-56) は、ほかに何も無い所の粒だけ
    if (id.empty()) return {};
    const std::string active = g.sel == Selection::Text ? std::string(kTextObjectId) : g.sel == Selection::Object ? g.sel_id : std::string();
    return click_target(g.shown, id, active, deeper);
}

//---------------------------------------------------------------------
//	文字ごとのカーニング (M2-10)
//---------------------------------------------------------------------
// 選んでいる文字の外接直方体 (文字のオブジェクトの座標)。形がまだ無ければ nullopt
std::optional<text3d::Bounds> picked_letters_bounds(const Object& owner) {
    if (g.letters.empty() || !g.worker) return std::nullopt;
    const std::shared_ptr<const BuiltShape> shape = g.worker->shape(owner.id);
    if (!shape || !shape->mesh) return std::nullopt;
    std::optional<text3d::Bounds> out;
    for (const int i : g.letters) {
        const std::optional<text3d::Bounds> b = letter_bounds(*shape->mesh, static_cast<std::size_t>(i));
        if (!b) continue;
        if (!out) {
            out = b;
            continue;
        }
        out->min = {std::min(out->min.x, b->min.x), std::min(out->min.y, b->min.y), std::min(out->min.z, b->min.z)};
        out->max = {std::max(out->max.x, b->max.x), std::max(out->max.y, b->max.y), std::max(out->max.z, b->max.z)};
    }
    return out;
}

// Shift+クリック: 選んでいる文字のオブジェクトの文字の上なら、その文字を選ぶ・外す。文字の上でなければ false
bool toggle_letter_at(float x, float y, ImVec2 size) {
    const Object* owner = letter_owner();
    if (!owner || !g.worker) return false;
    const std::shared_ptr<const BuiltShape> shape = g.worker->shape(owner->id);
    if (!shape || !shape->mesh) return false;
    const int i = pick_letter(g.shown, *owner, *shape->mesh, view_camera(size), size.x, size.y, x, y, worker_shape);
    if (i < 0) return false;
    sync_letters();
    const auto it = std::find(g.letters.begin(), g.letters.end(), i);
    if (it != g.letters.end()) {
        g.letters.erase(it);
    } else {
        g.letters.insert(std::upper_bound(g.letters.begin(), g.letters.end(), i), i);
    }
    g.view_dirty = true;
    return true;
}

void pick_in_view(float x, float y, ImVec2 size) {
    // 文字ごとのカーニング (M2-10): 選んでいる文字のオブジェクトの文字の上を Shift+クリックすると文字を選ぶ
    if (ImGui::GetIO().KeyShift && toggle_letter_at(x, y, size)) return;
    g.letters.clear();
    // グループの中身は一番外のグループを選ぶ (ダブルクリックで 1 つ中へ)
    const bool deeper = ImGui::GetIO().MouseClickedLastCount[ImGuiMouseButton_Left] >= 2;
    const std::string id = view_target_at(x, y, size, deeper);
    if (!id.empty()) click_select(id, false);
}

// オブジェクトを囲む立体の枠 (形の外接直方体の 12 本の辺。グループは中身全体)
void draw_object_box(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam, const Object& o, float width) {
    const Body body = body_of(g.shown, o);
    if (same_vec3(body.bounds.min, body.bounds.max)) return;
    const auto edges = bounds_edges(body.world, body.bounds, cam, size.x, size.y);
    for (const ScreenEdge& e : edges) {
        if (!e.visible) continue;
        dl->AddLine(ImVec2(pos.x + e.a.x, pos.y + e.a.y), ImVec2(pos.x + e.b.x, pos.y + e.b.y), ui::color::accent, width);
    }
}

// 外接直方体の枠 (太く)
void draw_bounds_box(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam, const text3d::Mat4& world,
                     const text3d::Bounds& b) {
    for (const ScreenEdge& e : bounds_edges(world, b, cam, size.x, size.y)) {
        if (!e.visible) continue;
        dl->AddLine(ImVec2(pos.x + e.a.x, pos.y + e.a.y), ImVec2(pos.x + e.b.x, pos.y + e.b.y), ui::color::accent,
                    ui::px(ui::kLineBold));
    }
}

// 右の設定の一覧で選んだメッシュを囲む枠 (太く。M1-7)。変形は見ない (変形する前の形を囲む)
void draw_mesh_boxes(ImDrawList* dl, ImVec2 pos, ImVec2 size, const FrameCamera& cam) {
    if (g.mesh_sel.empty() || g.sel != Selection::Object || g.sel_id != g.mesh_owner) return;
    const Object* o = find_object(g.shown, g.mesh_owner);
    if (!o || o->type != ObjectType::Model || !is_visible(g.shown, *o)) return;
    const std::shared_ptr<const BuiltShape> shape = g.worker->shape(o->id);
    if (!shape || !shape->model || !shape->model->ok()) return;
    if (g.mesh_boxes_file.lock() != shape->model || g.mesh_boxes_sel != g.mesh_sel || g.mesh_boxes_fit != o->model.fit) {
        g.mesh_boxes_file = shape->model;
        g.mesh_boxes_sel = g.mesh_sel;
        g.mesh_boxes_fit = o->model.fit;
        std::vector<std::uint32_t> ids;
        for (std::size_t i = 0; i < shape->model->meshes.size(); ++i) {
            if (g.mesh_sel.count(shape->model->meshes[i])) ids.push_back(static_cast<std::uint32_t>(i));
        }
        g.mesh_boxes.clear();
        for (const std::optional<text3d::Bounds>& b : model_mesh_bounds(*shape->model, *o, ids)) {
            if (b) g.mesh_boxes.push_back(*b);
        }
    }
    const text3d::Mat4 world = world_matrix(g.shown, *o);
    for (const text3d::Bounds& b : g.mesh_boxes) {
        draw_bounds_box(dl, pos, size, cam, world, model_draw_bounds(*o, b));
    }
}

// 選んでいるオブジェクトを囲む立体の枠 (形の外接直方体の 12 本の辺)。最後に選んだものは太く
void draw_selection_box(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.worker) return;
    const std::vector<std::string> ids = picked_ids();
    if (ids.empty()) return;
    const FrameCamera cam = view_camera(size);
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    for (const std::string& id : ids) {
        const Object* o = find_object(g.shown, id);
        if (!o || !is_visible(g.shown, *o)) continue;
        draw_object_box(dl, pos, size, cam, *o, ui::px(id == ids.back() && ids.size() > 1 ? ui::kLineBold : ui::kLine));
    }
    draw_mesh_boxes(dl, pos, size, cam);
    // 選んでいる文字 (M2-10): 文字ごとの枠 (太く)
    if (const Object* owner = letter_owner(); owner && !g.letters.empty() && g.worker) {
        if (const std::shared_ptr<const BuiltShape> shape = g.worker->shape(owner->id); shape && shape->mesh) {
            const text3d::Mat4 world = world_matrix(g.shown, *owner);
            for (const int i : g.letters) {
                const std::optional<text3d::Bounds> b = letter_bounds(*shape->mesh, static_cast<std::size_t>(i));
                if (!b) continue;
                for (const ScreenEdge& e : bounds_edges(world, *b, cam, size.x, size.y)) {
                    if (!e.visible) continue;
                    dl->AddLine(ImVec2(pos.x + e.a.x, pos.y + e.a.y), ImVec2(pos.x + e.b.x, pos.y + e.b.y), ui::color::accent,
                                ui::px(ui::kLineBold));
                }
            }
        }
    }
    dl->PopClipRect();
}

// 視点へ質感を落とす (M1-3): 離した所の面の枠に割り当てる。Shift を押していればそのオブジェクトの全部の枠
// (選んでいる物の上なら、選んだもの全部)、Ctrl ならモデルのその場所のメッシュだけ (M1-7)。
// ドラッグ中は当たるオブジェクトを太い枠で囲み、運んでいる吹き出しにどこへ入るかを出す
void handle_material_drop(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    std::string payload;
    const ui::DropPeek peek = ui::drop_peek(kMaterialPayload, &payload);
    if (!peek.hovering || !g.worker) return;
    const std::optional<MaterialDrag> drag = parse_material_drag(payload);
    if (!drag) return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const FrameCamera cam = view_camera(size);
    std::vector<std::shared_ptr<const BuiltShape>> keep;  // 調べ終わるまで形を持っておく
    const std::optional<SurfaceHit> hit =
        pick_surface(g.shown, cam, size.x, size.y, mouse.x - pos.x, mouse.y - pos.y, [&](const Object& o) -> const text3d::TextMesh* {
            std::shared_ptr<const BuiltShape> shape = g.worker->shape(o.id);
            if (!shape || !shape->mesh) return nullptr;
            keep.push_back(shape);
            return shape->mesh.get();
        }, worker_shape);
    if (!hit) {
        g.drop_hint = "立体の上で離すと、その面に割り当てます";
        return;
    }
    const Object* o = find_object(g.shown, hit->id);
    if (!o) return;
    if (!accepts_materials(*o)) {
        g.drop_hint = "このオブジェクトには割り当てられません";
        return;
    }
    if (o->locked) {
        g.drop_hint = "ロックしているので変えられません";
        return;
    }
    // Ctrl: モデルのその場所のメッシュだけ (M1-7)
    if (ImGui::GetIO().KeyCtrl && o->type == ObjectType::Model) {
        const std::shared_ptr<const BuiltShape> shape = g.worker->shape(o->id);
        const std::shared_ptr<const ModelFile> file = shape && shape->model && shape->model->ok() ? shape->model : nullptr;
        const int mesh = file && file->meshes.size() >= 2 ? model_mesh_at(*file, *o, hit->triangle) : -1;
        if (mesh < 0) {
            g.drop_hint = "ここではメッシュを選べません (メッシュが 1 つか、くり抜き・合体で切れた面)";
            return;
        }
        const auto index = static_cast<std::uint32_t>(mesh);
        const text3d::Mat4 world = world_matrix(g.shown, *o);
        dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
        for (const std::optional<text3d::Bounds>& b : model_mesh_bounds(*file, *o, std::span<const std::uint32_t>(&index, 1))) {
            if (b) draw_bounds_box(dl, pos, size, cam, world, model_draw_bounds(*o, *b));
        }
        dl->PopClipRect();
        const std::string& name = file->meshes[index];
        g.drop_hint = "メッシュ「" + name + "」に割り当て" + (drag->make ? " (新しい質感)" : "");
        if (peek.dropped) assign_meshes_later(o->id, {name}, *drag);
        return;
    }
    const bool all = ImGui::GetIO().KeyShift;
    // Shift: 選んでいる物の上なら、選んだもの全部 (グループなら中身も)
    if (all) {
        const std::vector<std::string> targets = material_targets(g.eval, picked_ids());
        if (targets.size() >= 2 && std::find(targets.begin(), targets.end(), o->id) != targets.end()) {
            dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
            for (const std::string& id : targets) {
                if (const Object* x = find_object(g.shown, id); x && is_visible(g.shown, *x)) {
                    draw_object_box(dl, pos, size, cam, *x, ui::px(ui::kLineBold));
                }
            }
            dl->PopClipRect();
            g.drop_hint = "選択中の " + std::to_string(targets.size()) + " 個の全部の面に割り当て" + (drag->make ? " (新しい質感)" : "");
            if (peek.dropped) assign_objects_later(targets, *drag);
            return;
        }
    }
    const std::vector<int> slots = all ? material_slots_of(*o) : std::vector<int>{material_slot_at(*o, hit->face, hit->material)};
    if (slots.empty() || slots.front() < 0) {
        g.drop_hint = "この面には割り当てられません";
        return;
    }
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    draw_object_box(dl, pos, size, cam, *o, ui::px(ui::kLineBold));
    dl->PopClipRect();
    const std::string who = o->name.empty() ? std::string("オブジェクト") : o->name;
    g.drop_hint = who + " の" + (all ? std::string("全部の面") : slot_name(*o, slots.front())) + "に割り当て" +
                  (drag->make ? " (新しい質感)" : "") + (all ? "" : "\nShift: 全部の面 (選択中の物の上なら選択中の全部)") +
                  (!all && o->type == ObjectType::Model ? "\nCtrl: このメッシュだけ" : "");
    if (peek.dropped) drop_material_later(o->id, slots, *drag);
}

// 視点へモデルの一覧のマスを落とす (M2-33): 離した所の、Z = 0 の面に置く (面が見えない向きなら原点)
void handle_model_drop(ImVec2 pos, ImVec2 size) {
    std::string key;
    const ui::DropPeek peek = ui::drop_peek(kModelPayload, &key);
    if (!peek.hovering) return;
    g.drop_hint = "離した所 (Z = 0 の面) に置きます";
    if (!peek.dropped) return;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const ViewRay ray = view_ray(view_camera(size), size.x, size.y, {mouse.x - pos.x, mouse.y - pos.y});
    Vec3 at{};
    if (ray.ok && std::fabs(ray.dir.z) > 0.05f) {  // 真横に近いと、とても遠くに置かれる
        const float t = -ray.origin.z / ray.dir.z;
        if (t > 0.0f) at = {std::round(ray.origin.x + ray.dir.x * t), std::round(ray.origin.y + ray.dir.y * t), 0.0f};
    }
    add_model_item_later(key, at);
}

// 吸着・整列・選んだものの枠で使う形の外接直方体とワールド行列。グループは中身全体 (見えるもの)、
// 形がまだ無いものはピボットの点。scattered = false なら、o の散布 (M2-49) の写しを入れない (元の 1 つだけ。中の物の散布は入れる)
Body body_of(const Scene& scene, const Object& o, bool scattered) {
    Body b;
    b.world = world_matrix(scene, o);
    SceneCopies copies(scene, worker_shape);
    const Object* const stop = scattered ? nullptr : &o;  // o より内側の散布は、どちらでも入れる
    if (is_group(o)) {
        std::deque<text3d::Bounds> keep;  // 調べ終わるまで外接直方体を持っておく
        const std::optional<text3d::Bounds> box = subtree_bounds(scene, o, [&](const Object& x) -> const text3d::Bounds* {
            // 変形したくり抜き・合体 (M2-17・M2-46) は、組み合わせる座標で変形した外接直方体 (中の形ごとに囲むと回転の分だけ大きくなる)
            const auto stack_box = [&](const Object* root) -> std::optional<text3d::Bounds> {
                if (!root || root->deforms.empty() || !g.worker) return std::nullopt;
                return deformed_stack_bounds(*root, g.worker->boolean(root->id).get(), copies, stop);
            };
            const Object* root = stack_root(scene, x).object;
            // 組み合わせの一番外が o の中にあるときだけ (o が、ほかの形をくり抜くグループなら、中の形ごとに囲む)
            if (root && root->id != o.id && !is_ancestor(scene, o.id, root->id)) root = nullptr;
            if (x.type == ObjectType::Volume) return &keep.emplace_back(volume_bounds(x.volume));
            if (x.type == ObjectType::Motes) return &keep.emplace_back(motes_bounds(x.motes));
            if (const auto b2 = stack_box(root)) return root == &x ? &keep.emplace_back(model_draw_bounds(x, *b2)) : nullptr;
            std::shared_ptr<const BuiltShape> sh = g.worker ? g.worker->shape(x.id) : nullptr;
            if (!sh || !sh->mesh || sh->mesh->empty()) return nullptr;
            return &keep.emplace_back(model_draw_bounds(x, copies.drawn_bounds(x, *sh->mesh, stop)));  // モデルは見た目の大きさにする
        });
        b.bounds = box ? *box : text3d::Bounds{o.transform.pivot, o.transform.pivot};
        return b;
    }
    if (o.type == ObjectType::Volume) {  // 煙・雲 (M2-55) は範囲
        b.bounds = volume_bounds(o.volume);
        return b;
    }
    if (o.type == ObjectType::Motes) {  // 浮遊物 (M2-56) も
        b.bounds = motes_bounds(o.motes);
        return b;
    }
    const std::shared_ptr<const BuiltShape> shape = g.worker ? g.worker->shape(o.id) : nullptr;
    if (shape && shape->mesh && !shape->mesh->empty()) {
        // 変形 (S6-5) したものは変形した形を囲む
        b.bounds = model_draw_bounds(o, copies.drawn_bounds(o, *shape->mesh, stop));  // モデルは見た目の大きさにする (形は基準の大きさ)
    } else {
        b.bounds = {o.transform.pivot, o.transform.pivot};
    }
    return b;
}

// ギズモで動かすもの (選んでいる・見えている・ロックしていない)。
// ダイアログの文字 (text) の位置・回転・拡大率はダイアログの値なので、描くシーン (g.shown) のものを動かし、
// 離したときにダイアログへ書く
struct GizmoTarget {
    const Scene* scene = nullptr;
    const Object* object = nullptr;
    bool text = false;
    explicit operator bool() const { return object != nullptr; }
};

// id のオブジェクトをギズモで動かせるなら、その場所
GizmoTarget gizmo_target_of(const std::string& id) {
    if (id == kTextObjectId) {
        const Object* slot = find_object(g.eval, kTextObjectId);
        if (!slot || is_locked(g.eval, *slot) || !g.has_look) return {};
        const Object* shown = find_object(g.shown, kTextObjectId);
        if (!shown || !is_visible(g.shown, *shown)) return {};
        return {&g.shown, shown, true};
    }
    const Object* o = eval_object(id);
    if (!o || is_locked(g.eval, *o) || !is_visible(g.eval, *o)) return {};
    // 描画カメラで見ているときの、そのカメラ自身: 視点そのものなのでギズモは出さない (再生中に点滅していた)
    if (o->type == ObjectType::Camera && viewing_render_camera() && o == active_camera_object(g.eval)) return {};
    return {&g.eval, o, false};
}

GizmoTarget gizmo_target() {
    if (g.sel == Selection::Text) return gizmo_target_of(kTextObjectId);
    if (g.sel != Selection::Object) return {};
    return gizmo_target_of(g.sel_id);
}

// ギズモの種類で書き換えるダイアログの文字の配置の項目
unsigned place_mask_of(GizmoMode m) {
    switch (m) {
        case GizmoMode::Move: return kPlacePosition;
        case GizmoMode::Rotate: return kPlaceRotation;
        case GizmoMode::Scale: return kPlaceScale;
    }
    return 0;
}

const char* gizmo_mode_help(GizmoMode m) {
    switch (m) {
        case GizmoMode::Move: return "矢印で X・Y・Z へ、真ん中の四角で画面に平行に動かす (W)";
        case GizmoMode::Rotate: return "リングで X・Y・Z の角度を回す (E)";
        case GizmoMode::Scale: return "四角で軸ごとに、真ん中の四角で 3 つとも拡大縮小 (R)";
    }
    return nullptr;
}

// ダイアログの文字をギズモで動かせない理由 (動かせるなら null)
const wchar_t* text_gizmo_blocked(const Object& shown_text_obj, GizmoMode mode) {
    if ((g.text_moving & place_mask_of(mode)) != 0) {
        return L"文字の配置のトラックバーに移動が付いている値は、ダイアログで変えてください";
    }
    if (!same_vec3(shown_text_obj.transform.pivot, g.text_pivot_host)) {
        return L"ピボットの変更を本体へ反映してから動かしてください";
    }
    return nullptr;
}

// 動かしているオブジェクトに値を入れる (ダイアログの文字は、本体が描き直すまでの間もエディタはこの値で描く)
void set_gizmo_transform(Object& o, Transform t, bool text) {
    if (text) {
        // ダイアログの文字の拡大率は 1 つ: 動かした軸の倍率を 3 つともに使う
        const GizmoHandle h = g.gizmo_drag.handle;
        const float sc = h == GizmoHandle::Y ? t.scale.y : h == GizmoHandle::Z ? t.scale.z : t.scale.x;
        t.scale = {sc, sc, sc};
    }
    const Transform& c = o.transform;
    if (same_vec3(t.position, c.position) && same_vec3(t.rotation, c.rotation) && same_vec3(t.scale, c.scale)) return;
    o.transform = t;
    if (text) {
        g.look.transform.position = t.position;
        g.look.transform.rotation = t.rotation;
        g.look.transform.scale = t.scale;
    } else {
        g.edited = true;
    }
    g.view_dirty = true;
}

Object* gizmo_object(const std::string& id) { return id == kTextObjectId ? shown_text() : eval_object(id); }

// 複数選んでいるとき、一緒に動かすほかのオブジェクトを覚える (ロック中・非表示・動かせない文字は動かさない)
void begin_gizmo_group() {
    g.gizmo_group.clear();
    // 親と子を一緒に選んでいたら親だけを動かす (子は親と一緒に動く)。ギズモの持ち主が選んだ親の子なら、
    // 持ち主は直接動かさない (持ち主の動きの量で親を動かす)
    const std::vector<std::string> top = topmost(g.eval, picked_ids());
    g.gizmo_lead_moves = std::find(top.begin(), top.end(), g.gizmo_id) != top.end() ||
                         !find_object(g.eval, g.gizmo_id);
    for (const std::string& id : top) {
        if (id == g.gizmo_id) continue;
        const GizmoTarget t = gizmo_target_of(id);
        if (!t) continue;
        if (t.text && text_gizmo_blocked(*t.object, g.gizmo_mode)) continue;
        g.gizmo_group.push_back({id, t.object->transform, parent_linear(*t.scene, *t.object)});
    }
}

// ドラッグ中に打った数値 (数字・小数点・符号・四則演算。Backspace で 1 文字消す)
void read_typed_number() {
    if (g.gizmo_drag.mode == GizmoMode::Move && g.gizmo_drag.handle == GizmoHandle::All) return;  // 向きが無い
    ImGuiIO& io = ImGui::GetIO();
    for (ImWchar c : io.InputQueueCharacters) {
        if (c >= 0xFF10 && c <= 0xFF19) c = static_cast<ImWchar>('0' + (c - 0xFF10));  // 全角の数字
        if (c == 0xFF0E) c = '.';
        if (c == 0xFF0D || c == 0x2212) c = '-';
        if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+' || c == '*' || c == '/') {
            g.gizmo_typed += static_cast<char>(c);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !g.gizmo_typed.empty()) g.gizmo_typed.pop_back();
}

// 打った数値 (移動: 単位、回転: 度、拡大縮小: % → 倍率)。読めなければ無し (マウスで動かす)
std::optional<float> typed_amount() {
    if (g.gizmo_typed.empty()) return std::nullopt;
    const bool scale = g.gizmo_drag.mode == GizmoMode::Scale;
    const std::optional<double> v = eval_number(g.gizmo_typed, scale ? 100.0 : 0.0);
    if (!v) return std::nullopt;
    return static_cast<float>(scale ? *v / 100.0 : *v);
}

// 吸着: 動かしているオブジェクト (今の値 t) をほかのオブジェクトの角・面に付ける
Transform snap_move(const Scene& scene, const Object& o, Transform t, ImVec2 size, text3d::Vec2 mouse) {
    Object moved = o;
    moved.transform = t;
    const Body mb = body_of(scene, moved);
    std::vector<Body> others;
    // 動いているもの (選んでいるもの・その中身) とグループ (中身の枠と重なる)、輪郭のない煙・雲と浮遊物には吸い付かない
    const auto moving = [&](const Object& x) {
        if (x.id == o.id || is_picked(x.id) || is_ancestor(g.shown, o.id, x.id)) return true;
        return std::any_of(g.picked.begin(), g.picked.end(), [&](const std::string& p) { return is_ancestor(g.shown, p, x.id); });
    };
    for (const Object& x : g.shown.objects) {
        if (is_group(x) || x.type == ObjectType::Light || x.type == ObjectType::Camera || x.type == ObjectType::Volume || x.type == ObjectType::Motes || moving(x) || !is_visible(g.shown, x)) continue;
        others.push_back(body_of(g.shown, x));
    }
    const GizmoFrame& f = g.gizmo_drag.frame;
    const GizmoHandle h = g.gizmo_drag.handle;
    const int i = h == GizmoHandle::X ? 0 : h == GizmoHandle::Y ? 1 : h == GizmoHandle::Z ? 2 : -1;
    const text3d::Vec4 gp = mb.world * text3d::Vec4{t.pivot.x, t.pivot.y, t.pivot.z, 1.0f};
    const SnapResult r = snap_to_bodies(mb, others, view_camera(size), size.x, size.y, mouse, ui::px(ui::kSnapRadius),
                                        {gp.x, gp.y, gp.z}, i >= 0 ? &f.axes[static_cast<std::size_t>(i)] : nullptr);
    if (r.kind == SnapKind::None) return t;
    g.gizmo_hit = r;
    t.position = t.position + world_to_parent(g.gizmo_drag.parent, r.offset);
    return t;
}

// Esc: ドラッグをやめて動かす前に戻す (元に戻すの履歴にも本体にも残さない)
void cancel_gizmo() {
    g.gizmo_dragging = false;
    g.gizmo_hit = {};
    g.gizmo_typed.clear();
    const bool had_text = g.gizmo_id == kTextObjectId ||
                          std::any_of(g.gizmo_group.begin(), g.gizmo_group.end(),
                                      [](const Editor::GizmoMember& m) { return m.id == kTextObjectId; });
    g.gizmo_group.clear();
    g.scene = g.committed;
    refresh_eval();
    g.eval_before = g.eval;
    g.edited = false;
    if (had_text) {
        g.look_version = 0;  // 本体が最後に描いた値へ戻す
        refresh_look();
    }
    g.view_dirty = true;
    later([] { push_to_host(false); });  // ドラッグ中に本体へ途中のシーンを送っていたら戻す
}

// 離した: 1 回のドラッグ = 元に戻す 1 回分。ダイアログの文字も動かしたなら、シーンデータと同じ操作で書く
void finish_gizmo() {
    g.gizmo_dragging = false;
    g.gizmo_hit = {};
    g.gizmo_typed.clear();
    const unsigned mask = place_mask_of(g.gizmo_drag.mode);
    const auto moved = [](const Transform& a, const Transform& b) {
        return !same_vec3(a.position, b.position) || !same_vec3(a.rotation, b.rotation) || !same_vec3(a.scale, b.scale);
    };
    bool text_moved = false, scene_moved = false;
    if (g.gizmo_id == kTextObjectId) {
        text_moved = moved(g.look.transform, g.gizmo_drag.start);
    } else {
        scene_moved = true;
    }
    for (const Editor::GizmoMember& m : g.gizmo_group) {
        if (m.id == kTextObjectId) {
            text_moved |= moved(g.look.transform, m.start);
        } else {
            scene_moved = true;
        }
    }
    g.gizmo_group.clear();
    if (scene_moved) {
        if (text_moved) g.pending_place |= mask;
        g.pending_commit = true;
    } else if (text_moved) {
        // 文字の配置だけ: 確定でダイアログへ書く (エディタの元に戻すの履歴にも積む)
        g.pending_place |= mask;
        g.pending_commit = true;
    }
}

// ギズモの操作 (視点の InvisibleButton の直後に呼ぶ)。動かした値は eval へ (フレームの終わりにシーンへ戻す)
void handle_gizmo(ImVec2 size, const GizmoFrame& frame, const GizmoTarget& target) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mn = ImGui::GetItemRectMin();
    const text3d::Vec2 mouse{io.MousePos.x - mn.x, io.MousePos.y - mn.y};
    if (!g.gizmo_dragging) {
        g.gizmo_hover = target && ImGui::IsItemHovered()
                            ? hit_gizmo(frame, g.gizmo_mode, mouse, ui::px(ui::kGizmoHit), ui::px(ui::kGizmoCenter))
                            : GizmoHandle::None;
    }
    if (ImGui::IsItemActivated()) g.gizmo_pressed = false;
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && target &&
        g.gizmo_hover != GizmoHandle::None) {
        g.gizmo_pressed = true;
        const bool light = target.object->type == ObjectType::Light;
        const wchar_t* why = target.text ? text_gizmo_blocked(*target.object, g.gizmo_mode) : nullptr;
        if (light && g.gizmo_mode == GizmoMode::Scale) why = L"ライトは拡大縮小しません (エリアライトの大きさは右の設定の幅・高さで変えます)";
        if (light && g.gizmo_mode == GizmoMode::Rotate && light_aims(target.object->light)) {
            why = L"注視点を向けているライトは回せません (右の設定の注視点で向きを変えます)";
        }
        if (target.object->type == ObjectType::Camera && g.gizmo_mode == GizmoMode::Scale) {
            why = L"カメラは拡大縮小しません (写る範囲は画角で変えます)";
        }
        if (target.object->type == ObjectType::Camera && g.gizmo_mode == GizmoMode::Rotate && target.object->camera.aim) {
            why = L"注視点を向けているカメラは回せません (注視点で向きを変えるか、「注視点を向ける」をオフにします)";
        }
        if (why) {
            g.status = why;
        } else {
            g.gizmo_drag = begin_gizmo_drag(*target.scene, *target.object, g.gizmo_mode, g.gizmo_hover, frame, mouse);
            g.gizmo_id = target.object->id;
            g.gizmo_dragging = true;
            g.gizmo_typed.clear();
            g.gizmo_hit = {};
            begin_gizmo_group();
        }
    }
    if (!g.gizmo_dragging) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        cancel_gizmo();
        return;
    }
    const bool text = g.gizmo_id == kTextObjectId;
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        Object* o = gizmo_object(g.gizmo_id);
        if (!o || (text && !g.has_look)) {
            g.gizmo_dragging = false;
            g.gizmo_group.clear();
            return;
        }
        read_typed_number();
        g.gizmo_hit = {};
        Transform t;
        if (const std::optional<float> typed = typed_amount()) {
            t = typed_gizmo(g.gizmo_drag, *typed);
        } else {
            GizmoSnap snap = g.snap_steps;
            snap.on = g.snap_grid != io.KeyCtrl;
            t = drag_gizmo(g.gizmo_drag, view_camera(size), size.x, size.y, mouse, snap);
            if (g.snap_objects && g.gizmo_drag.mode == GizmoMode::Move) {
                t = snap_move(text ? g.shown : g.eval, *o, t, size, mouse);
            }
        }
        if (g.gizmo_lead_moves) set_gizmo_transform(*o, t, text);
        for (const Editor::GizmoMember& m : g.gizmo_group) {
            if (Object* mo = gizmo_object(m.id)) {
                set_gizmo_transform(*mo, follow_gizmo(g.gizmo_drag, t, m.start, m.parent), m.id == kTextObjectId);
            }
        }
        return;
    }
    finish_gizmo();
}

// 選んだ文字を動かすギズモ (M2-10)。持ち主がギズモで動かせて (選んでいる・見えている・ロックしていない)、文字を選んでいれば
// 原点 = 選んだ文字の中心 (ドラッグ中は動かした所)。軸はワールドの X・Y・Z (文字の座標に直して横・縦だけ使う)
std::optional<GizmoFrame> letter_gizmo(ImVec2 size, float length) {
    sync_letters();
    if (g.letters.empty() || g.gizmo_dragging) return std::nullopt;
    const Object* owner = letter_owner();
    if (!owner || !gizmo_target_of(owner->id)) return std::nullopt;
    if (!g.letter_dragging) {
        const std::optional<text3d::Bounds> b = picked_letters_bounds(*owner);
        if (!b) return std::nullopt;
        const text3d::Mat4 w = world_matrix(g.shown, *owner);
        const Vec3 c = (b->min + b->max) * 0.5f;
        const text3d::Vec4 p = w * text3d::Vec4{c.x, c.y, c.z, 1.0f};
        g.letter_center = {p.x, p.y, p.z};
    }
    Object proxy;  // 選んだ文字の中心に置いた、親の無い点 (ギズモの計算だけに使う)
    proxy.transform.position = g.letter_center;
    return make_gizmo(g.shown, proxy, g.gizmo_mode, view_camera(size), size.x, size.y, length);
}

void handle_letter_gizmo(ImVec2 size, const GizmoFrame& frame) {
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 mn = ImGui::GetItemRectMin();
    const text3d::Vec2 mouse{io.MousePos.x - mn.x, io.MousePos.y - mn.y};
    const Object* owner = letter_owner();
    if (!g.letter_dragging) {
        g.gizmo_hover = owner && ImGui::IsItemHovered()
                            ? hit_gizmo(frame, g.gizmo_mode, mouse, ui::px(ui::kGizmoHit), ui::px(ui::kGizmoCenter))
                            : GizmoHandle::None;
    }
    if (ImGui::IsItemActivated()) g.gizmo_pressed = false;
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && owner &&
        g.gizmo_hover != GizmoHandle::None) {
        g.gizmo_pressed = true;
        Object* slot = kerning_slot(*owner);
        if (g.gizmo_mode != GizmoMode::Move) {
            g.status = L"選んだ文字は動かすだけです (移動 W。横はカーニング、縦はベースラインシフト)";
        } else if (!slot) {
            g.status = L"ロック中の文字は動かせません";
        } else {
            Object proxy;
            proxy.transform.position = g.letter_center;
            g.gizmo_drag = begin_gizmo_drag(g.shown, proxy, GizmoMode::Move, g.gizmo_hover, frame, mouse);
            g.letter_dragging = true;
            g.letter_start = slot->kerning;
            const text3d::Mat4 w = world_matrix(g.shown, *owner);
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) g.letter_linear.m[r][c] = w.m[r][c];
            }
        }
    }
    if (!g.letter_dragging) return;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        g.letter_dragging = false;
        cancel_gizmo();  // シーンを確定したときに戻す
        return;
    }
    Object* slot = owner ? eval_object(owner->id) : nullptr;
    if (!slot) {
        g.letter_dragging = false;
        return;
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        GizmoSnap snap = g.snap_steps;
        snap.on = g.snap_grid != io.KeyCtrl;
        const Transform t = drag_gizmo(g.gizmo_drag, view_camera(size), size.x, size.y, mouse, snap);
        const Vec3 moved = t.position - g.gizmo_drag.start.position;
        g.letter_center = t.position;
        const Vec3 d = world_to_parent(g.letter_linear, moved);  // 文字の座標で動かした量
        Kerning k = g.letter_start;
        move_letters(k, g.letters, display_text(owner->text.string), d.x, d.y);
        slot->kerning = std::move(k);
        track(true);
        g.pending_commit = false;  // 離したときに 1 回だけ確定する
        return;
    }
    g.letter_dragging = false;
    g.pending_commit = true;
}

ImU32 axis_color(int i, bool hot) {
    if (hot) return ui::color::text;
    return i == 0 ? ui::color::axis_x : i == 1 ? ui::color::axis_y : ui::color::axis_z;
}

void draw_gizmo(ImDrawList* dl, ImVec2 pos, const GizmoFrame& gz) {
    if (!gz.visible) return;
    const GizmoHandle active = g.gizmo_dragging ? g.gizmo_drag.handle : g.gizmo_hover;
    const auto at = [&](text3d::Vec2 p) { return ImVec2(pos.x + p.x, pos.y + p.y); };
    const ImVec2 o = at(gz.origin);
    const float line = ui::px(ui::kLineBold), tip = ui::px(ui::kGizmoTip);
    constexpr GizmoHandle kAxes[3] = {GizmoHandle::X, GizmoHandle::Y, GizmoHandle::Z};
    for (int i = 0; i < 3; ++i) {
        const auto k = static_cast<std::size_t>(i);
        const ImU32 col = axis_color(i, active == kAxes[i]);
        if (g.gizmo_mode == GizmoMode::Rotate) {
            const std::vector<text3d::Vec2>& ring = gz.rings[k];
            for (std::size_t j = 1; j < ring.size(); ++j) {
                if (std::isnan(ring[j - 1].x) || std::isnan(ring[j].x)) continue;
                dl->AddLine(at(ring[j - 1]), at(ring[j]), col, line);
            }
            continue;
        }
        if (!gz.tip_visible[k]) continue;
        const ImVec2 t = at(gz.tips[k]);
        dl->AddLine(o, t, col, line);
        const float dx = t.x - o.x, dy = t.y - o.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len < 1.0f) continue;
        const ImVec2 d(dx / len, dy / len), n(-d.y, d.x);
        if (g.gizmo_mode == GizmoMode::Move) {
            // 矢印の先
            dl->AddTriangleFilled(ImVec2(t.x + d.x * tip * 1.6f, t.y + d.y * tip * 1.6f),
                                  ImVec2(t.x + n.x * tip * 0.7f, t.y + n.y * tip * 0.7f),
                                  ImVec2(t.x - n.x * tip * 0.7f, t.y - n.y * tip * 0.7f), col);
        } else {
            dl->AddRectFilled(ImVec2(t.x - tip * 0.6f, t.y - tip * 0.6f), ImVec2(t.x + tip * 0.6f, t.y + tip * 0.6f), col);
        }
    }
    if (g.gizmo_mode != GizmoMode::Rotate) {
        const float c = ui::px(ui::kGizmoCenter);
        const ImU32 col = active == GizmoHandle::All ? ui::color::accent : ui::color::text;
        dl->AddRect(ImVec2(o.x - c, o.y - c), ImVec2(o.x + c, o.y + c), col, 0.0f, 0, ui::px(ui::kLine));
    }
}

// ピボット (回転・拡大縮小の中心) の点
void draw_pivot(ImDrawList* dl, ImVec2 pos, const GizmoFrame& gz) {
    if (!gz.visible) return;
    const ImVec2 o(pos.x + gz.origin.x, pos.y + gz.origin.y);
    dl->AddCircleFilled(o, ui::px(ui::kPivotDot), ui::color::text);
    dl->AddCircle(o, ui::px(ui::kPivotDot), ui::color::bg, 0, ui::px(ui::kLine));
}

// ドラッグ中に動かした量 (打っているときは打った数値) をマウスの横に出す
void draw_gizmo_amount(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.gizmo_dragging) return;
    const Object* o = g.gizmo_id == kTextObjectId ? find_object(g.shown, kTextObjectId) : eval_object(g.gizmo_id);
    if (!o) return;
    const Transform& s0 = g.gizmo_drag.start;
    const Transform& now = o->transform;
    const GizmoHandle h = g.gizmo_drag.handle;
    const int i = h == GizmoHandle::X ? 0 : h == GizmoHandle::Y ? 1 : h == GizmoHandle::Z ? 2 : -1;
    const char* const kAxis[3] = {"X", "Y", "Z"};
    const auto comp = [](Vec3 v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
    char buf[128];
    const bool typing = !g.gizmo_typed.empty();
    const char* unit = g.gizmo_drag.mode == GizmoMode::Rotate ? "°" : g.gizmo_drag.mode == GizmoMode::Scale ? "%" : "";
    const char* name = i >= 0 ? kAxis[i] : "XYZ";
    if (typing) {
        std::snprintf(buf, sizeof(buf), "%s  %s%s", name, g.gizmo_typed.c_str(), unit);
    } else if (g.gizmo_drag.mode == GizmoMode::Move) {
        const Vec3 d = g.gizmo_drag.parent * (now.position - s0.position);  // ワールドで動かした量
        if (i >= 0) {
            std::snprintf(buf, sizeof(buf), "%s  %+.1f", name, static_cast<double>(comp(d, i)));
        } else {
            std::snprintf(buf, sizeof(buf), "X %+.1f  Y %+.1f  Z %+.1f", static_cast<double>(d.x),
                          static_cast<double>(d.y), static_cast<double>(d.z));
        }
    } else if (g.gizmo_drag.mode == GizmoMode::Rotate) {
        std::snprintf(buf, sizeof(buf), "%s  %+.1f°", name, static_cast<double>(comp(now.rotation - s0.rotation, std::max(i, 0))));
    } else {
        const int k = std::max(i, 0);
        const float from = comp(s0.scale, k);
        const float ratio = std::abs(from) > 1e-6f ? comp(now.scale, k) / from : 1.0f;
        std::snprintf(buf, sizeof(buf), "%s  %.1f%%", name, static_cast<double>(ratio * 100.0f));
    }
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 ts = ImGui::CalcTextSize(buf);
    const float pad = ui::px(ui::space::xs), off = ui::px(ui::kDragLabelOffset);
    ImVec2 at(io.MousePos.x + off, io.MousePos.y + off);
    at.x = std::min(at.x, pos.x + size.x - ts.x - pad * 2.0f);
    at.y = std::min(at.y, pos.y + size.y - ts.y - pad * 2.0f);
    dl->AddRectFilled(at, ImVec2(at.x + ts.x + pad * 2.0f, at.y + ts.y + pad * 2.0f), ui::color::panel,
                      ui::px(ui::kRadiusFrame));
    dl->AddText(ImVec2(at.x + pad, at.y + pad), typing ? ui::color::accent : ui::color::text, buf);
}

// 吸い付いた所の印 (点: ◇、面: 四角)
void draw_snap_mark(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.gizmo_dragging || g.gizmo_hit.kind == SnapKind::None) return;
    const text3d::ScreenPoint p = text3d::project_to_screen(view_camera(size).view_proj, g.gizmo_hit.at, size.x, size.y);
    if (!p.visible) return;
    const ImVec2 c(pos.x + p.x, pos.y + p.y);
    const float r = ui::px(ui::kSnapMark);
    if (g.gizmo_hit.kind == SnapKind::Point) {
        ui::draw_diamond(dl, c, r, ui::color::accent, true);
    } else {
        dl->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), ui::color::accent, 0.0f, 0, ui::px(ui::kLineBold));
    }
}

// 視点の上の道具: ギズモの種類・スナップ・吸着
void draw_view_tools() {
    constexpr GizmoMode kModes[3] = {GizmoMode::Move, GizmoMode::Rotate, GizmoMode::Scale};
    const char* const kNames[3] = {"移動", "回転", "拡大縮小"};
    for (int i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine();
        if (ui::radio(kNames[i], g.gizmo_mode == kModes[i])) g.gizmo_mode = kModes[i];
        ui::help(gizmo_mode_help(kModes[i]));
    }
    ImGui::SameLine(0.0f, ui::px(ui::space::l));
    ui::check_inline("スナップ", &g.snap_grid,
                     "移動はワールドのグリッド、回転・拡大縮小は刻みで止めます。Ctrl を押している間は逆になります");
    ImGui::SameLine();
    ui::check_inline("吸着", &g.snap_objects,
                     "移動のとき、ほかのオブジェクトの角・面の中心に吸い付き、面の上では面に接するように置きます");
    ImGui::SameLine();
    if (ui::small_button("刻み", "スナップの刻み")) ui::open_menu("##snap_steps");
    if (ui::begin_panel_menu("##snap_steps")) {
        static const GizmoSnap kDef;
        ui::prop_row("位置", "移動のグリッドの間隔");
        ui::drag_number("##move", &g.snap_steps.move, {0.5f, 0.1f, 10000.0f, "%.1f", "px"}, kDef.move);
        ui::prop_row("角度", "回転の刻み");
        ui::drag_number("##angle", &g.snap_steps.angle, {0.5f, 0.1f, 360.0f, "%.1f", "°"}, kDef.angle);
        ui::prop_row("拡大率", "拡大縮小の刻み");
        ui::drag_number("##scale", &g.snap_steps.scale, {0.5f, 0.1f, 10000.0f, "%.1f", "%", 100.0f}, kDef.scale);
        ui::end_menu();
    }
}

// 視点の右クリックのメニュー (一覧の行・何も無い所と同じ中身。M2-2)
// 視点のカメラの切り替え (視点の右クリックのメニューだけに置く。M2-1)
void view_camera_items() {
    const bool host = showing_host_camera(), linked = host_camera_linked();
    const bool has_cam = active_camera_object(g.eval) != nullptr;
    constexpr const char* kHost = "本体のカメラで見ています (「視点」の「本体のカメラ制御」で外せます)";
    if (ui::command_check("エディットカメラ", !viewing_render_camera(),
                          linked ? kEditCameraLinked : "作業用の視点で見ます (マウスで動かしてもシーンは変わりません)",
                          !linked)) {
        g.view_render = false;
        g.view_dirty = true;
    }
    if (ui::command_check("描画カメラ", viewing_render_camera() && !host,
                          host       ? kHost
                          : has_cam ? "本体に出すカメラで見ます (マウスで動かすと描画カメラが動きます)"
                                    : "カメラがありません (オブジェクトを追加 → カメラ)",
                          !host && has_cam)) {
        g.view_render = true;
        g.view_dirty = true;
    }
    if (ui::command_check("グリッド", g.show_grid, "床 (y = 0 の面) のグリッドと X・Z の軸を視点に重ねて出します (描画には出ません)")) {
        g.show_grid = !g.show_grid;
    }
    if (ui::command_check("UV チェッカー", g.uv_checker,
                          "質感の代わりに、画像の貼られ方 (UV) を市松模様で出します (右ほど赤、下ほど緑。描画には出ません)")) {
        g.uv_checker = !g.uv_checker;
        g.view_dirty = true;
    }
    ui::menu_separator();
}

void view_menu() {
    view_camera_items();
    if (g.view_menu_object) {
        object_menu();
        return;
    }
    add_object_menu();
    if (ui::command("貼り付け", "Ctrl+V", "コピーしたオブジェクトを追加します (別の 3Dシーンからも貼れます)")) paste_later();
}

void handle_view_mouse(ImVec2 size) {
    ImGuiIO& io = ImGui::GetIO();
    // 左クリック (ドラッグしていない): そこに写っているオブジェクトを選ぶ
    const float drag = ui::px(ui::kDragThreshold);
    if (ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !g.gizmo_pressed &&
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < drag * drag) {
        const ImVec2 mn = ImGui::GetItemRectMin();
        pick_in_view(io.MousePos.x - mn.x, io.MousePos.y - mn.y, size);
    }
    // 右クリック (ドラッグしていない。右ドラッグは回り込み): 一覧と同じメニュー (M2-2)。
    // オブジェクトの上なら、選んでいなければそれだけを選んで一覧の行のメニュー、何も無い所なら一覧の何も無い所のメニュー
    if (ImGui::IsItemDeactivated() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && !io.KeyShift &&
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < drag * drag) {
        const ImVec2 mn = ImGui::GetItemRectMin();
        const std::string id = view_target_at(io.MousePos.x - mn.x, io.MousePos.y - mn.y, size, false);
        g.view_menu_object = !id.empty();
        if (g.view_menu_object && !is_picked(id)) select_object(id);
        ui::open_menu("##view_menu");
    }
    if (ui::begin_menu("##view_menu")) {
        view_menu();
        ui::end_menu();
    }
    if (showing_host_camera()) {
        // 本体のカメラで見ている間は、エディタのカメラを動かさない
        if (ImGui::IsItemHovered() && ((ImGui::IsMouseDragging(ImGuiMouseButton_Right) && ImGui::IsItemActive()) || io.MouseWheel != 0.0f)) {
            g.status = L"本体のカメラで見ています (カメラを動かすには「本体のカメラで見る」をオフにしてください)";
        }
        return;
    }
    // 描画カメラで見ているときは、描画カメラ (一覧のカメラ) を動かす (キーがあれば今の時間のキーへ)
    Object* render_cam = viewing_render_camera() ? active_camera_object(g.eval) : nullptr;
    if (viewing_render_camera()) {
        const bool moving = ImGui::IsItemHovered() &&
                            ((ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Right) ||
                                                        ImGui::IsMouseDragging(ImGuiMouseButton_Middle))) ||
                             io.MouseWheel != 0.0f);
        if (!render_cam || is_locked(g.eval, *render_cam)) {
            if (moving) {
                g.status = render_cam             ? L"描画カメラがロック中なので動かせません"
                           : host_camera_linked() ? L"描画カメラがありません (カメラを追加してください)"
                                                  : L"描画カメラがありません (右クリックのメニューでエディットカメラに切り替えるか、カメラを追加してください)";
            }
            return;
        }
    }
    Camera c = view_cam_in(g.eval);
    Camera* cam = &c;
    bool moved = false;
    const float scene_h = static_cast<float>(std::max(g.scene.settings.height, 1));
    // 視点の 1px が、注視点の距離で何単位か (出力の焦点距離 × 表示の倍率)
    const float focal_view = text3d::focal_px_from_fov_y(scene_h, std::clamp(cam->fov, 1.0f, 170.0f)) * (size.y / scene_h);

    if (ImGui::IsItemActive() && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        const float dx = io.MouseDelta.x, dy = io.MouseDelta.y;
        const CameraBasis b = camera_basis(cam->position, cam->target);
        const bool pan = ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
                         (ImGui::IsMouseDown(ImGuiMouseButton_Right) && io.KeyShift);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !pan) {
            // 左ドラッグではカメラを動かさない (左クリックはオブジェクトを選ぶ。ドラッグは後で移動に使う)
        } else if (!pan) {
            // 右ドラッグ: 注視点のまわりを回る (向きは本体のカメラ制御に合わせる)
            OrbitAngles a = orbit_angles(cam->target, cam->position);
            if (a.distance > 0.0f) {
                a.yaw_deg += dx * 0.3f;
                a.pitch_deg = std::clamp(a.pitch_deg + dy * 0.3f, -89.0f, 89.0f);
                cam->position = text3d::orbit_eye(cam->target, a.yaw_deg, a.pitch_deg, a.distance);
                moved = true;
            }
        } else {
            // 平行移動 (絵がマウスに付いてくる向き)
            const float dist = text3d::length(cam->target - cam->position);
            const Vec3 shift = (b.right * dx + b.down * dy) * (-dist / focal_view);
            cam->position = cam->position + shift;
            cam->target = cam->target + shift;
            moved = true;
        }
        if (moved && render_cam) g.view_drag_changed = true;
    }
    if (ImGui::IsItemDeactivated() && g.view_drag_changed) {
        g.view_drag_changed = false;
        g.pending_commit = true;
    }
    if (ImGui::IsItemHovered() && io.MouseWheel != 0.0f) {
        if (g.wheel_lens != io.KeyCtrl) {
            // レンズ: 画角を変え、注視点の大きさを保つよう視点を前後に動かす (奥へ回すと広角)
            const float from = std::clamp(cam->fov, 1.0f, 170.0f);
            const float to = std::clamp(from * std::pow(1.1f, -io.MouseWheel), 1.0f, 150.0f);
            cam->fov = to;
            cam->position = dolly_zoom_eye(cam->position, cam->target, from, to);
        } else {
            const Vec3 d = cam->position - cam->target;
            const float scale = std::pow(0.9f, io.MouseWheel);
            const float len = std::clamp(text3d::length(d) * scale, 10.0f, 1.0e6f);
            const float cur = text3d::length(d);
            if (cur > 0.0f) cam->position = cam->target + d * (len / cur);
        }
        moved = true;
        if (render_cam) {
            g.wheel_pending = true;
            g.wheel_deadline = std::chrono::steady_clock::now() + kWheelCommitDelay;
        }
    }
    if (!moved) return;
    g.view_dirty = true;
    if (render_cam) {
        set_world_camera(g.eval, *render_cam, c);
        g.edited = true;
    } else {
        g.edit_cam = c;  // エディットカメラ: シーンの外 (保存しない・元に戻すに積まない)
    }
}

// 視点の床のグリッド (12/22): y = 0 の面の線を視点に重ねる (描いた絵の深度で、物の奥の線は隠す。描画には出ない)。
// セルの幅は視点から注視点までの距離に合わせ、真ん中は注視点の下に寄せる。X・Z の軸は軸の色
void draw_view_grid(ImDrawList* dl, ImVec2 pos, ImVec2 size) {
    if (!g.show_grid) return;
    view_grid_gpu::draw(dl, pos, size, view_camera(size), ui::px(ui::kLine));
}

void draw_view() {
    draw_view_tools();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float aspect = static_cast<float>(std::max(g.scene.settings.width, 1)) /
                         static_cast<float>(std::max(g.scene.settings.height, 1));
    ImVec2 size = avail;
    if (size.x / std::max(size.y, 1.0f) > aspect) {
        size.x = size.y * aspect;
    } else {
        size.y = size.x / aspect;
    }
    size.x = std::max(std::floor(size.x), 1.0f);
    size.y = std::max(std::floor(size.y), 1.0f);
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const ImVec2 pos(cursor.x + std::floor((avail.x - size.x) * 0.5f), cursor.y + std::floor((avail.y - size.y) * 0.5f));
    // 出力の透明な所が分かるよう、周り (一番奥の背景) より少し明るい灰色を敷く
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), ui::color::frame);
    if (ensure_view_texture(static_cast<int>(size.x), static_cast<int>(size.y))) {
        // 視点の絵は乗算済みα。ImGui のふつうの合成だとαが 2 回掛かり、煙や半透明の縁が黒ずむ (M2-55)
        dl->AddCallback([](const ImDrawList*, const ImDrawCmd*) {
            if (g.view_blend) g.context->OMSetBlendState(g.view_blend.Get(), nullptr, 0xffffffffu);
        }, nullptr);
        dl->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<std::uintptr_t>(g.view_srv.Get()))), pos,
                     ImVec2(pos.x + size.x, pos.y + size.y));
        dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_ResetRenderState, nullptr);
    }
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    draw_view_grid(dl, pos, size);
    dl->PopClipRect();
    draw_selection_box(dl, pos, size);
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    draw_light_marks(dl, pos, size);
    dl->PopClipRect();
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("view", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    handle_material_drop(dl, pos, size);
    handle_model_drop(pos, size);
    const float gizmo_len = ui::px(ui::kGizmoLength);
    GizmoTarget target = gizmo_target();
    GizmoFrame gizmo;
    if (const std::optional<GizmoFrame> lg = letter_gizmo(size, gizmo_len)) {
        // 文字を選んでいる (M2-10): オブジェクトのギズモの代わりに、選んだ文字を動かすギズモ
        gizmo = *lg;
        handle_letter_gizmo(size, gizmo);
        if (g.letter_dragging) {
            if (const std::optional<GizmoFrame> now = letter_gizmo(size, gizmo_len)) gizmo = *now;
        }
        target = {};
        dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
        draw_pivot(dl, pos, gizmo);
        draw_gizmo(dl, pos, gizmo);
        dl->PopClipRect();
    } else {
        if (g.letter_dragging) g.pending_commit = true;  // 文字のドラッグの途中で選択が外れた: そこまでを確定
        g.letter_dragging = false;
        if (target) gizmo = make_gizmo(*target.scene, *target.object, g.gizmo_mode, view_camera(size), size.x, size.y, gizmo_len);
        handle_gizmo(size, gizmo, target);
    }
    if (target && g.gizmo_dragging) {
        // 動かした値でギズモを描き直す
        if (const GizmoTarget moved = gizmo_target()) {
            gizmo = make_gizmo(*moved.scene, *moved.object, g.gizmo_mode, view_camera(size), size.x, size.y, gizmo_len);
        }
    }
    dl->PushClipRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), true);
    if (target) {
        draw_pivot(dl, pos, gizmo);
        draw_gizmo(dl, pos, gizmo);
    }
    draw_snap_mark(dl, pos, size);
    draw_gizmo_amount(dl, pos, size);
    dl->PopClipRect();
    handle_view_mouse(size);
}

//---------------------------------------------------------------------
//	画面: 下 (タイムライン)
//---------------------------------------------------------------------
// 本体のカーソルを今の時間へ動かす (フレームの外で。call_edit_section を使うため)
void seek_host() {
    g.seek_pending = false;
    g.last_seek = std::chrono::steady_clock::now();
    if (!g.object || !g.has_host_time) return;
    const ObjectTime& h = g.host_time;
    const std::optional<double> ot =
        object_time_for_scene_time(h.mode, g.time, h.offset, h.speed, g.scene.settings.duration, h.object_time);
    if (!ot) {
        g.status = h.mode == TimeMode::Direct ? L"「時間の指定」が直接指定なので、本体のカーソルは動かしません"
                                              : L"この時間は本体のオブジェクトの前です (開始のずらし・速さを見てください)";
        return;
    }
    EDIT_HANDLE* edit = state().edit;
    if (!edit || !edit->call_edit_section_param) return;
    struct Param {
        OBJECT_HANDLE object;
        double object_time;
        double fps;
        int start, end, layer;
        bool clamped = false;
        bool moved = false;
    } p{g.object, *ot, h.fps, h.frame_start, h.frame_end, h.layer};
    const bool called = edit->call_edit_section_param(&p, [](void* param, EDIT_SECTION* es) {
        auto& q = *static_cast<Param*>(param);
        if (es->get_object_layer_frame) {
            const OBJECT_LAYER_FRAME lf = es->get_object_layer_frame(q.object);
            q.start = lf.start;
            q.end = lf.end;
            q.layer = lf.layer;
        }
        if (!es->set_cursor_layer_frame) return;
        long long frame = q.start + std::llround(q.object_time * q.fps);
        if (frame > q.end) {
            frame = q.end;
            q.clamped = true;
        }
        es->set_cursor_layer_frame(q.layer, static_cast<int>(frame));
        q.moved = true;
    });
    if (!called || !p.moved) {
        g.status = L"本体のカーソルを動かせませんでした (再生・出力中?)";
    } else if (p.clamped) {
        g.status = L"この時間は本体のオブジェクトの後です (カーソルはオブジェクトの終わりに置きました)";
    } else if (g.status.find(L"カーソル") != std::wstring::npos || g.status.find(L"オブジェクトの前") != std::wstring::npos) {
        g.status.clear();
    }
}

void set_time(double t) {
    g.playing = false;
    g.time = snap_time(t);
    g.seek_pending = true;
    g.view_dirty = true;
    g.request_shapes = true;
}

// 再生の長さ: 「設定」の長さ (0 ならキーの最後まで)
double play_length() {
    double len = g.scene.settings.duration;
    if (len <= 0.0) {
        for (const Track& t : g.scene.animation) {
            if (!t.keys.empty()) len = std::max(len, t.keys.back().t);
        }
    }
    return len;
}

void start_playback() {
    if (play_length() <= 0.0) return;
    g.playing = true;
    g.play_from = g.time >= play_length() - 0.5 / edit_fps() ? 0.0 : g.time;
    g.play_wall = std::chrono::steady_clock::now();
    request_frame();
}

void stop_playback() {
    if (!g.playing) return;
    g.playing = false;
    g.time = snap_time(g.time);
    g.seek_pending = true;  // 止めた所へ本体のカーソルを合わせる
    g.view_dirty = true;
    request_frame();
}

// 再生中: 実時間で進め、長さの終わりで先頭に戻る
void advance_playback() {
    if (!g.playing) return;
    const double len = play_length();
    if (len <= 0.0) {
        stop_playback();
        return;
    }
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - g.play_wall).count();
    const double t = std::fmod(g.play_from + elapsed, len);
    const double snapped = snap_time(t);
    if (snapped != g.time) {
        g.time = snapped;
        g.view_dirty = true;
    }
}

double timeline_length() {
    double len = g.scene.settings.duration;
    for (const Track& t : g.scene.animation) {
        if (!t.keys.empty()) len = std::max(len, t.keys.back().t);
    }
    return std::max({len, g.time, 1.0});
}

// 動き方のグラフの点 (横 = 時間、縦 = 進み具合。0〜1 を steps 個に分ける)。
// 「止める」は段の角をそのまま返す (等間隔に計算すると、最後の 1 つが斜めの線になる)
std::vector<ImVec2> ease_graph(const EaseCurve& curve, int steps) {
    if (curve.ease == Ease::Hold) return {ImVec2(0.0f, 0.0f), ImVec2(1.0f, 0.0f), ImVec2(1.0f, 1.0f)};
    std::vector<ImVec2> points;
    points.reserve(static_cast<std::size_t>(steps) + 1);
    for (int i = 0; i <= steps; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(steps);
        points.push_back(ImVec2(u, apply_ease_curve(curve, u)));
    }
    return points;
}

// キーを選んでいるときの設定 (イージング)
void draw_key_panel() {
    Track* tr = find_track(g.scene, g.key_target);
    if (!tr || g.key_index < 0 || g.key_index >= static_cast<int>(tr->keys.size())) {
        g.key_index = -1;
        return;
    }
    Key& k = tr->keys[static_cast<std::size_t>(g.key_index)];
    ImGui::SameLine();
    ui::note_inline("| キー %.2f 秒", k.t);
    ImGui::SameLine();
    const bool last = g.key_index + 1 >= static_cast<int>(tr->keys.size());
    ui::begin_disabled(last);
    if (ui::begin_combo_width("##ease", ease_label(k.ease), ImGui::GetFontSize() * ui::kEaseComboEm)) {
        if (ease_menu_items(k.ease, kHoldKeyHelp)) {
            if (has_curve_shape(k.ease)) open_curve_for_key();
            g.view_dirty = true;
            g.pending_commit = true;
        }
        ui::end_combo();
    }
    ui::help(last ? "最後のキーです (イージングは次のキーまでの値の変わり方)" : "このキーから次のキーまでのイージング");
    ImGui::SameLine();
    if (curve_window_button(k.ease)) open_curve_for_key();
    if (has_curve_shape(k.ease)) {
        ImGui::SameLine();
        if (ui::check_inline("反転", &k.reverse, "イージングを前後に裏返す")) {
            g.view_dirty = true;
            g.pending_commit = true;
        }
    }
    // 動き方の形を小さく描く
    ImGui::SameLine();
    const float h = ImGui::GetFrameHeight();
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(h * 1.6f, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRect(p0, ImVec2(p0.x + h * 1.6f, p0.y + h), ui::color::border);
    const std::vector<ImVec2> graph = ease_graph(last ? EaseCurve{} : k, 24);
    const float pad = !last && k.ease == Ease::Hold ? h * 0.2f : 0.0f;  // 段の縦の線が枠と重ならないように
    ImVec2 prev = p0;
    for (std::size_t i = 0; i < graph.size(); ++i) {
        const ImVec2 q(p0.x + pad + graph[i].x * (h * 1.6f - pad * 2.0f), p0.y + h - std::clamp(graph[i].y, -0.2f, 1.2f) * h * 0.8f - h * 0.1f);
        if (i > 0) dl->AddLine(prev, q, ui::color::accent, ui::px(ui::kLine));
        prev = q;
    }
    ui::end_disabled();
    ImGui::SameLine();
    if (ui::small_button("キーを削除", "選んだキーを削除します (Delete キー)")) {
        remove_key(g.scene, g.key_target, g.key_index);
        g.key_index = -1;
        g.view_dirty = true;
        g.request_shapes = true;
        g.pending_commit = true;
    }
}

// タイムラインの持ち主の行 (M2-4): 一覧のオブジェクト (一覧と同じ並び・字下げ)、文字アニメ (3Dテキストの下)、
// そのほかキーのある持ち主 (質感・環境・効果)。tracks: その持ち主のキーの行 (g.scene.animation の番号)
struct TimelineGroup {
    std::string id;
    int depth = 0;
    bool object = false;
    ObjectKind kind = ObjectKind::Solid;  // object のときの種類 (バーの色。M2-14)
    const char* badge = nullptr;          // くり抜き・合体の中の形: 組み合わせ方 (元・引く・足す・重なり)
    std::vector<std::size_t> tracks;
};

std::vector<TimelineGroup> timeline_groups() {
    std::unordered_map<std::string, std::vector<std::size_t>> by_owner;
    std::vector<std::string> order;  // キーのある持ち主 (出てきた順)
    for (std::size_t i = 0; i < g.scene.animation.size(); ++i) {
        const std::string& t = g.scene.animation[i].target;
        std::string owner = t.substr(0, t.find('.'));
        auto [it, added] = by_owner.try_emplace(owner);
        if (added) order.push_back(std::move(owner));
        it->second.push_back(i);
    }
    std::vector<TimelineGroup> out;
    std::unordered_set<std::string> placed;
    const auto take = [&](const std::string& id, int depth, bool object) {
        TimelineGroup gr;
        gr.id = id;
        gr.depth = depth;
        gr.object = object;
        if (const auto it = by_owner.find(id); it != by_owner.end()) gr.tracks = it->second;
        placed.insert(id);
        out.push_back(std::move(gr));
    };
    const std::unordered_map<std::string_view, const char*> badges = boolean_badges(g.scene);
    for (const TreeRow& row : tree_rows(g.scene)) {
        const Object& o = g.scene.objects[row.index];
        take(o.id, row.depth, true);
        out.back().kind = object_kind(o);
        if (const auto it = badges.find(o.id); it != badges.end()) out.back().badge = it->second;
        if (o.id != kTextObjectId) continue;
        for (const TextAnimator& a : g.scene.text_animators) {
            if (by_owner.count(a.id)) take(a.id, row.depth + 1, false);
        }
    }
    for (const std::string& id : order) {
        if (!placed.count(id)) take(id, 0, false);
    }
    return out;
}

// 持ち主の行を押したとき: 一覧・右の設定でそれを選ぶ
Selection timeline_group_selection(const std::string& id) {
    if (id == "environment") return Selection::Environment;
    if (id == "fog") return Selection::Fog;
    if (id == "effects") return Selection::Effects;
    for (const TextAnimator& a : g.scene.text_animators) {
        if (a.id == id) return Selection::TextAnim;
    }
    return Selection::None;
}
bool timeline_group_selected(const std::string& id) {
    const Selection s = timeline_group_selection(id);
    return s != Selection::None && g.sel == s;
}
void select_timeline_group(const TimelineGroup& gr) {
    if (gr.object) {
        select_object(gr.id);
        return;
    }
    const Selection s = timeline_group_selection(gr.id);
    if (s == Selection::None) return;
    g.sel = s;
    g.sel_id.clear();
    g.picked.clear();
}

// 直前の部品 (行の名前) の説明: 種類・くり抜き・合体での組み合わせ方と、操作 (M2-14)
void timeline_name_help(const TimelineGroup& gr, const char* how) {
    if (!ImGui::IsItemHovered()) return;
    std::string text;
    if (gr.object) text = std::string(kind_style(gr.kind).label) + "\n";
    if (gr.badge) text += badge_help(gr.badge) + "\n";
    text += how;
    ui::help(text.c_str());
}

// 行のバーの絵 (色は種類ごと。選んだ物は明るく、アクセントの枠。M2-14)
void timeline_bar_shape(ImDrawList* dl, float x0, float x1, ImVec2 row, float row_h, const KindStyle& style, bool picked) {
    const ImVec2 a(x0, row.y + row_h * 0.2f), b(std::max(x1, x0 + 1.0f), row.y + row_h * 0.8f);
    dl->AddRectFilled(a, b, picked ? style.picked : style.bar, ui::px(ui::kRadiusFrame));
    if (picked) dl->AddRect(a, b, ui::color::accent, ui::px(ui::kRadiusFrame), 0, ui::px(ui::kLine));
}

// 3Dテキスト (ダイアログの文字) の行のバー (M2-14): 本体のオブジェクトの長さで出るので端は無く、押すと選ぶだけ
void timeline_text_bar(const std::string& id, ImVec2 row, float row_h, float area_x0, float area_w, bool picked) {
    timeline_bar_shape(ImGui::GetWindowDrawList(), area_x0, area_x0 + area_w, row, row_h, kind_style(ObjectKind::Solid), picked);
    ImGui::SetCursorScreenPos(ImVec2(area_x0, row.y + row_h * 0.2f));
    if (ImGui::InvisibleButton("##bar", ImVec2(area_w, row_h * 0.6f), ImGuiButtonFlags_AllowOverlap)) select_object(id);
    ImGui::SetItemTooltip("押して選ぶ (3Dテキストは本体のオブジェクトの長さで出るので、範囲はありません)");
}

// オブジェクトの行の出す範囲のバー (M2-5。AE のレイヤーのバー)。端をドラッグで始め・終わりを変える (フレームに合わせる)
template <class XOf, class TOf>
void timeline_range_bar(Object& o, ImVec2 row, float row_h, float area_x0, float area_w, bool picked, const XOf& x_of,
                        const TOf& t_of) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const bool has_out = o.time_out >= 0.0f;
    const float x0 = std::max(x_of(static_cast<double>(o.time_in)), area_x0);
    const float x1 = has_out ? std::min(x_of(static_cast<double>(o.time_out)), area_x0 + area_w) : area_x0 + area_w;
    timeline_bar_shape(dl, x0, x1, row, row_h, kind_style(object_kind(o)), picked);
    const float hw = ui::px(ui::kTimelineRangeHandle);
    // バー: 左クリックで選ぶ・右クリックでメニュー (12/22)。端の持ち手と、同じ行の閉じた ◆ に重なりを譲る
    {
        const std::string id = o.id;
        const float bx0 = x0 + hw * 0.5f, bx1 = std::max(x1 - hw * 0.5f, bx0 + 1.0f);
        ImGui::SetCursorScreenPos(ImVec2(bx0, row.y + row_h * 0.2f));
        ImGui::InvisibleButton("##bar", ImVec2(bx1 - bx0, row_h * 0.6f),
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_AllowOverlap);
        ImGui::SetItemTooltip("押して選ぶ・ドラッグで範囲とキーをまとめてずらす・右クリックでカットなどのメニュー");
        // 押したら選ぶ (選んでいるものの上なら、ドラッグで選んでいるもの全部をずらせるよう、離すまで選び直さない)
        if (ImGui::IsItemActivated()) {
            if (!is_picked(id)) select_object(id);
            g.slide_ids = is_picked(id) && !is_locked(g.eval, o) ? picked_unlocked() : std::vector<std::string>{};
            g.slide_grab = t_of(ImGui::GetIO().MousePos.x) - static_cast<double>(o.time_in);
            g.slide_moved = false;
        }
        // ドラッグ: 範囲とキーをまとめてずらす (12/22。AE のレイヤーを動かす。フレームに合わせる)
        if (ImGui::IsItemActive() && !g.slide_ids.empty() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::px(ui::kDragThreshold))) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (const Object* so = find_object(g.scene, id)) {
                const double want = std::max(snap_time(t_of(ImGui::GetIO().MousePos.x) - g.slide_grab), 0.0);
                const double delta = want - static_cast<double>(so->time_in);
                if (std::abs(delta) > 1e-9 && slide_objects(g.scene, g.slide_ids, delta) != 0.0) {
                    g.slide_moved = true;
                    g.view_dirty = true;
                    g.request_shapes = true;
                }
            }
        }
        if (ImGui::IsItemDeactivated()) {
            if (g.slide_moved) {
                g.pending_commit = true;
            } else if (ImGui::IsItemHovered()) {
                select_object(id);  // 押して離しただけ: それだけを選ぶ
            }
            g.slide_ids.clear();
            g.slide_moved = false;
        }
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            if (!is_picked(id)) select_object(id);
            ui::open_menu("##bar_menu");
        }
        if (ui::begin_menu("##bar_menu")) {
            if (const Object* mo = find_object(g.eval, id)) timeline_object_menu(*mo);
            ui::end_menu();
        }
    }
    if (is_locked(g.eval, o)) return;
    const double frame = 1.0 / edit_fps();
    for (int end = 0; end < 2; ++end) {
        const float x = end == 0 ? x0 : x1;
        ImGui::SetCursorScreenPos(ImVec2(x - hw * 0.5f, row.y));
        ImGui::InvisibleButton(end == 0 ? "##in" : "##out", ImVec2(hw, row_h));
        const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
        if (hot) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            dl->AddLine(ImVec2(x, row.y + row_h * 0.1f), ImVec2(x, row.y + row_h * 0.9f), ui::color::accent, ui::px(ui::kLineBold));
        }
        ImGui::SetItemTooltip(end == 0 ? "始め %.2f 秒 (ドラッグで変える・Alt+[ で今の時間に。始めのキーもついていく)"
                                       : (has_out ? "終わり %.2f 秒 (ドラッグで変える・Alt+] で今の時間に。終わりのキーもついていく)"
                                                  : "終わりなし (ドラッグで終わりを決める・Alt+] で今の時間に)"),
                              end == 0 ? static_cast<double>(o.time_in) : static_cast<double>(o.time_out));
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
            const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
            if (end == 0) {
                const double hi = has_out ? static_cast<double>(o.time_out) - frame : 1.0e9;
                const float v = static_cast<float>(std::clamp(t, 0.0, std::max(hi, 0.0)));
                if (v != o.time_in) {
                    const std::vector<std::string> one{o.id};
                    move_edge_keys(g.scene, one, static_cast<double>(o.time_in), static_cast<double>(v), key_tolerance());
                    o.time_in = v;
                    g.edited = true;
                    g.view_dirty = true;
                }
            } else {
                const float v = static_cast<float>(std::max(t, static_cast<double>(o.time_in) + frame));
                if (v != o.time_out) {
                    if (has_out) {
                        const std::vector<std::string> one{o.id};
                        move_edge_keys(g.scene, one, static_cast<double>(o.time_out), static_cast<double>(v), key_tolerance());
                    }
                    o.time_out = v;
                    g.edited = true;
                    g.view_dirty = true;
                }
            }
        }
        // 動かしたときだけ確定する (押しただけでは元に戻すの履歴に積まない)
        static float grabbed = 0.0f;
        if (ImGui::IsItemActivated()) grabbed = end == 0 ? o.time_in : o.time_out;
        if (ImGui::IsItemDeactivated() && grabbed != (end == 0 ? o.time_in : o.time_out)) g.pending_commit = true;
    }
}

// 選んだオブジェクトの始め (start) / 終わりが今の時間に来るよう、範囲とキーをまとめてずらす (12/22。AE の [ / ])
void slide_picked_to_now(bool start) {
    std::vector<std::string> ids = topmost(g.scene, picked_unlocked());
    std::erase(ids, std::string(kTextObjectId));
    if (ids.empty()) return;
    const double t = snap_time(g.time);
    later([ids, t, start] {
        const Object* first = find_object(g.scene, ids.front());
        if (!first) return;
        if (!start && first->time_out < 0.0f) {
            g.status = L"終わりの無いオブジェクトは ] でずらせません (Alt+] で終わりを決めてから)";
            return;
        }
        const double from = start ? static_cast<double>(first->time_in) : static_cast<double>(first->time_out);
        if (slide_objects(g.scene, ids, t - from) == 0.0) {
            if (std::abs(t - from) > 1e-9) g.status = L"始めは 0 秒より前にできません";
            return;
        }
        structure_changed();
    });
}

void draw_timeline() {
    const ImGuiStyle& style = ImGui::GetStyle();
    const double fps = edit_fps();

    // 上の行: 再生、前・次のキー、今の時間、選んだキーの設定
    if (ui::button(g.playing ? "停止###play" : "再生###play",
                   "エディタの中だけで再生します (スペースキー)。止めた所へ本体のカーソルを合わせます")) {
        if (g.playing) {
            stop_playback();
        } else {
            start_playback();
        }
    }
    ImGui::SameLine();
    if (ui::arrow_button("##prev", ImGuiDir_Left)) {
        if (const auto t = previous_key_time(g.scene, g.time, key_tolerance())) set_time(*t);
    }
    ui::help("前のキーへ動く");
    ImGui::SameLine();
    if (ui::arrow_button("##next", ImGuiDir_Right)) {
        if (const auto t = next_key_time(g.scene, g.time, key_tolerance())) set_time(*t);
    }
    ui::help("次のキーへ動く");
    ImGui::SameLine();
    ImGui::Text("%.2f 秒 (%lld フレーム)", g.time, static_cast<long long>(std::llround(g.time * fps)));
    if (!g.has_host_time) {
        ImGui::SameLine();
        ui::note_inline("(本体のプレビューにこのオブジェクトが出ると、本体のカーソルに合わせます)");
    } else if (g.host_time.mode == TimeMode::Direct) {
        ImGui::SameLine();
        ui::note_inline("(時間の指定: 直接指定)");
    }
    draw_key_panel();

    // 時間の目盛り (ドラッグで時間を動かす。本体のカーソルも動く)
    const float label_w = ui::px(ui::kTimelineLabelWidth);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float area_x0 = origin.x + label_w;
    const float area_w = std::max(ImGui::GetContentRegionAvail().x - label_w - ui::px(ui::space::s), ui::px(ui::kMinArea));
    const double len = timeline_length();
    const auto x_of = [&](double t) { return area_x0 + static_cast<float>(t / len) * area_w; };
    const auto t_of = [&](float x) { return std::clamp(static_cast<double>((x - area_x0) / area_w) * len, 0.0, len); };
    const float ruler_h = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(area_x0, origin.y));
    ImGui::InvisibleButton("##ruler", ImVec2(area_w, ruler_h));
    if (ImGui::IsItemActive()) {
        g.playing = false;
        g.scrubbing = true;
        const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
        if (t != g.time) set_time(t);
    }
    if (ImGui::IsItemDeactivated()) {
        g.scrubbing = false;
        g.seek_pending = true;
    }
    ui::help("ドラッグで時間を動かす (本体のカーソルも動きます)");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(area_x0, origin.y), ImVec2(area_x0 + area_w, origin.y + ruler_h), ui::color::bg);
    static const double kSteps[] = {0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0, 300.0};
    double step = kSteps[std::size(kSteps) - 1];
    for (const double s : kSteps) {
        if (s / len * area_w >= ui::px(ui::kTimelineTickGap)) {
            step = s;
            break;
        }
    }
    for (int i = 0;; ++i) {
        const double t = step * i;
        if (t > len + 1e-9) break;
        const float x = x_of(t);
        dl->AddLine(ImVec2(x, origin.y + ruler_h * 0.55f), ImVec2(x, origin.y + ruler_h), ui::color::border, ui::px(ui::kLine));
        char buf[24];
        std::snprintf(buf, sizeof(buf), "%gs", t);
        dl->AddText(ImVec2(x + ui::px(ui::space::xs), origin.y), ui::color::text_weak, buf);
    }
    // シーンの長さ (設定の「長さ」) の終わり
    if (g.scene.settings.duration > 0.0 && g.scene.settings.duration < len) {
        const float x = x_of(g.scene.settings.duration);
        dl->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + ruler_h), ui::color::text_weak, ui::px(ui::kLineBold));
    }

    // トラック (1 行 = 1 つのプロパティ)
    const float rows_top = origin.y + ruler_h + style.ItemSpacing.y;
    ImGui::SetCursorScreenPos(ImVec2(origin.x, rows_top));
    ImGui::BeginChild("##tracks", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
    ImDrawList* rdl = ImGui::GetWindowDrawList();
    const float row_h = ImGui::GetFrameHeight();
    if (g.scene.animation.empty()) {
        ui::note("キーはまだありません。右の設定の ◇ を押すと、今の時間にキーを打てます。");
    }
    bool changed_keys = false;
    // まとまりの帯 (M2-14)。行の間のすき間も塗って 1 つの帯に見せる
    const float row_gap = ui::px(ui::space::xs);
    const auto draw_bands = [&](ImVec2 row, const std::vector<TreeLook::Band>& bands, bool last_row) {
        for (const TreeLook::Band& b : bands) {
            const float bottom = row.y + row_h + (b.ends && last_row ? 0.0f : row_gap);
            rdl->AddRectFilled(row, ImVec2(area_x0 + area_w, bottom), b.color);
        }
    };
    // 値 1 つの行 (キーの ◆。indent: 名前の字下げ px)
    const auto track_row = [&](std::size_t ti, float indent, const std::vector<TreeLook::Band>& bands, bool last_row) {
        Track& tr = g.scene.animation[ti];
        ImGui::PushID(static_cast<int>(ti));
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool selected_row = tr.target == g.key_target;
        rdl->AddRectFilled(ImVec2(area_x0, row.y), ImVec2(area_x0 + area_w, row.y + row_h),
                           selected_row ? ui::color::frame : ui::color::bg);
        draw_bands(row, bands, last_row);
        const std::string& label = cached_value_label(tr.target);
        rdl->PushClipRect(row, ImVec2(area_x0 - ui::px(ui::space::xs), row.y + row_h), true);
        rdl->AddText(ImVec2(row.x + indent + ui::px(ui::space::xs), row.y + (row_h - ImGui::GetFontSize()) * 0.5f),
                     selected_row ? ui::color::text : ui::color::text_weak, label.c_str());
        rdl->PopClipRect();
        // キーとキーの間に線 (動いている区間 = 実線、止めている区間 = 破線)
        for (std::size_t k = 1; k < tr.keys.size(); ++k) {
            const float y = row.y + row_h * 0.5f;
            const float from = x_of(tr.keys[k - 1].t), to = x_of(tr.keys[k].t);
            if (tr.keys[k - 1].ease == Ease::Hold) {
                ui::draw_dashed_hline(rdl, from, to, y, ui::px(ui::kTimelineHoldDash), ui::px(ui::kTimelineHoldGap),
                                      ui::color::text_weak, ui::px(ui::kLine));
            } else {
                rdl->AddLine(ImVec2(from, y), ImVec2(to, y), ui::color::text_weak, ui::px(ui::kLine));
            }
        }
        for (std::size_t k = 0; k < tr.keys.size(); ++k) {
            const ImVec2 c(x_of(tr.keys[k].t), row.y + row_h * 0.5f);
            ImGui::SetCursorScreenPos(ImVec2(c.x - row_h * 0.4f, row.y));
            ImGui::PushID(static_cast<int>(k));
            ImGui::InvisibleButton("##key", ImVec2(row_h * 0.8f, row_h),
                                   ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
            const bool selected = selected_row && g.key_index == static_cast<int>(k);
            if (ImGui::IsItemActivated() || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
                g.key_target = tr.target;
                g.key_index = static_cast<int>(k);
            }
            if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ui::open_menu("##keymenu");
            // キーは文字の色、選んだキーはアクセント色 (マウスが乗ると明るく)
            ImU32 col = selected ? ui::color::accent : ui::color::text_weak;
            if (ImGui::IsItemHovered() && !selected) col = ui::color::text;
            ui::draw_diamond(rdl, c, ui::px(ui::kTimelineKeyRadius), col, true);
            if (selected) ui::draw_diamond(rdl, c, ui::px(ui::kTimelineKeyRing), ui::color::accent, false);
            ImGui::SetItemTooltip("%.2f 秒 (ドラッグで移動・右クリックでイージング)", tr.keys[k].t);
            // ドラッグで時間を動かす (動かしている間はキーの番号が変わるので、下でまとめて扱う)
            if (ImGui::IsItemActive() && !g.key_dragging && ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::px(ui::kDragThreshold))) {
                g.key_target = tr.target;
                g.key_index = static_cast<int>(k);
                g.key_dragging = true;
            }
            if (ui::begin_menu("##keymenu")) {
                ui::note_inline("このキーから次のキーまでのイージング");
                if (!changed_keys && ease_menu_items(tr.keys[k].ease, kHoldKeyHelp)) {
                    if (has_curve_shape(tr.keys[k].ease)) {
                        g.key_target = tr.target;
                        g.key_index = static_cast<int>(k);
                        open_curve_for_key();
                    }
                    g.view_dirty = true;
                    g.pending_commit = true;
                }
                ImGui::Separator();
                if (ui::menu_item("キーを削除")) {
                    remove_key(g.scene, tr.target, static_cast<int>(k));
                    g.key_index = -1;
                    g.view_dirty = true;
                    g.request_shapes = true;
                    g.pending_commit = true;
                    changed_keys = true;
                }
                ui::end_menu();
            }
            ImGui::PopID();
            if (changed_keys) break;
        }
        ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h + ui::px(ui::space::xs)));
        ImGui::PopID();
    };
    // 持ち主の行 (M2-4。AE のレイヤーのように、開くと値ごとのキーの行が出る。閉じているときはキーの時間をまとめて出す)
    const float indent_w = ui::icon_width();
    const std::vector<TimelineGroup> groups = timeline_groups();
    std::vector<TreeLook::Row> looks;
    for (const TimelineGroup& gr : groups) looks.push_back({gr.depth, gr.object ? &kind_style(gr.kind) : nullptr});
    const TreeLook look(std::move(looks));
    for (std::size_t gi = 0; gi < groups.size(); ++gi) {
        const TimelineGroup& gr = groups[gi];
        if (changed_keys) break;
        ImGui::PushID(gr.id.c_str());
        const ImVec2 row = ImGui::GetCursorScreenPos();
        const bool has = !gr.tracks.empty();
        const bool open = has && g.timeline_closed.count(gr.id) == 0;
        const bool picked = gr.object ? is_picked(gr.id) : timeline_group_selected(gr.id);
        const float indent = indent_w * static_cast<float>(gr.depth);
        rdl->AddRectFilled(ImVec2(area_x0, row.y), ImVec2(area_x0 + area_w, row.y + row_h), ui::color::bg);
        draw_bands(row, look.bands[gi], !open);
        if (picked) rdl->AddRectFilled(row, ImVec2(area_x0 - ui::px(ui::space::xs), row.y + row_h), ui::color::frame);
        // 開く・閉じる三角と名前 (名前を押すと一覧・右の設定でそれを選ぶ)
        ImGui::SetCursorScreenPos(ImVec2(row.x + indent, row.y + (row_h - ImGui::GetTextLineHeight()) * 0.5f));
        if (ui::tree_toggle("##open", open, has)) {
            if (open) {
                g.timeline_closed.insert(gr.id);
            } else {
                g.timeline_closed.erase(gr.id);
            }
        }
        const ImVec2 name_at = ImGui::GetCursorScreenPos();
        const float name_w = std::max(area_x0 - ui::px(ui::space::xs) - name_at.x, 1.0f);
        ImGui::SetCursorScreenPos(ImVec2(name_at.x, row.y));
        const std::string& name = cached_owner_label(gr.id);
        if (ImGui::InvisibleButton("##name", ImVec2(name_w, row_h))) {
            if (gr.object) {
                click_select(gr.id, true);
            } else {
                select_timeline_group(gr);
            }
        }
        // 名前をドラッグ: 並べ替え・グループへの出し入れ (M2-15)。選んでいる行なら選んでいるもの全部を運ぶ
        if (gr.object) {
            const std::vector<std::string> ids = picked ? picked_ids() : std::vector<std::string>{gr.id};
            std::string payload;
            for (const std::string& id : ids) payload += (payload.empty() ? "" : "\n") + id;
            char label[64];
            if (ids.size() > 1) std::snprintf(label, sizeof(label), "%zu 個", ids.size());
            ui::drag_source(kDragObjects, payload, ids.size() > 1 ? label : name.c_str());
        }
        timeline_name_help(
            gr, !gr.object ? "押すと選びます。左の三角で値ごとのキーの行を開く・閉じる"
                : has      ? "押すと選びます。ドラッグで並べ替え (グループの上に置くと中へ)。左の三角で値ごとのキーの行を開く・閉じる"
                           : "押すと選びます。ドラッグで並べ替え (グループの上に置くと中へ)");
        // くり抜き・合体の中の形: 右の端に組み合わせ方 (元・引く・足す・重なり)
        float name_right = area_x0 - ui::px(ui::space::xs);
        if (gr.badge) {
            const float w = ImGui::CalcTextSize(gr.badge).x;
            rdl->AddText(ImVec2(name_right - w - ui::px(ui::space::xs), row.y + (row_h - ImGui::GetFontSize()) * 0.5f),
                         ui::color::kind_boolean_picked, gr.badge);
            name_right -= w + ui::px(ui::space::s);
        }
        rdl->PushClipRect(ImVec2(name_at.x, row.y), ImVec2(std::max(name_right, name_at.x), row.y + row_h), true);
        rdl->AddText(ImVec2(name_at.x, row.y + (row_h - ImGui::GetFontSize()) * 0.5f),
                     picked || ImGui::IsItemHovered() ? ui::color::text : ui::color::text_weak, name.c_str());
        rdl->PopClipRect();
        if (gr.object && gr.id == kTextObjectId) {
            timeline_text_bar(gr.id, row, row_h, area_x0, area_w, picked);
        } else if (gr.object) {
            if (Object* ro = eval_object(gr.id)) timeline_range_bar(*ro, row, row_h, area_x0, area_w, picked, x_of, t_of);
        }
        if (has && !open) {
            // 閉じている: 値のキーの時間をまとめた ◆ (押すとその時間へ)
            std::vector<double> times;
            for (const std::size_t ti : gr.tracks) {
                for (const Key& k : g.scene.animation[ti].keys) times.push_back(k.t);
            }
            std::sort(times.begin(), times.end());
            double last = -1.0e30;
            int n = 0;
            for (const double t : times) {
                if (t - last <= key_tolerance()) continue;
                last = t;
                const ImVec2 c(x_of(t), row.y + row_h * 0.5f);
                ImGui::SetCursorScreenPos(ImVec2(c.x - row_h * 0.4f, row.y));
                ImGui::PushID(n++);
                if (ImGui::InvisibleButton("##sum", ImVec2(row_h * 0.8f, row_h))) set_time(t);
                ui::draw_diamond(rdl, c, ui::px(ui::kTimelineKeyRadius) * 0.8f,
                                 ImGui::IsItemHovered() ? ui::color::text : ui::color::text_weak, true);
                ImGui::SetItemTooltip("%.2f 秒 (押すとこの時間へ。開くとキーを動かせます)", t);
                ImGui::PopID();
            }
        }
        ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + row_h + ui::px(ui::space::xs)));
        if (open) {
            for (const std::size_t ti : gr.tracks) {
                track_row(ti, indent + indent_w * 2.0f, look.bands[gi], ti == gr.tracks.back());
                if (changed_keys) break;
            }
        }
        // 並べ替えの行き先 (M2-15)
        if (gr.object) {
            const ImVec2 end(area_x0 + area_w, ImGui::GetCursorScreenPos().y - row_gap);
            std::string payload;
            bool dropped = false;
            const ui::DropSpot spot =
                ui::drop_spot("##drop", kDragObjects, row, end, row_h, kind_style(gr.kind).band != 0, &payload, &dropped);
            std::size_t at = gi;
            DropPlace place = DropPlace::Before;
            float line_y = row.y - row_gap * 0.5f;
            if (spot == ui::DropSpot::Into) {
                place = DropPlace::Into;
                ui::drop_frame(row, ImVec2(end.x, row.y + row_h));
            } else if (spot == ui::DropSpot::After) {
                line_y = end.y + row_gap * 0.5f;
                // 次のオブジェクトの行 (文字アニメの行は飛ばす)
                std::size_t next = gi + 1;
                while (next < groups.size() && !groups[next].object && groups[next].depth > gr.depth) ++next;
                const int next_depth = next < groups.size() && groups[next].object ? groups[next].depth : 0;
                if (next_depth > gr.depth) {
                    at = next;  // 開いた親のすぐ下 = 1 つめの子の前
                } else {
                    // 一番後ろの子の下: マウスを左へ寄せると、その親の後ろ (グループの外) へ
                    place = DropPlace::After;
                    const float mouse_x = ImGui::GetIO().MousePos.x;
                    while (groups[at].depth > next_depth && mouse_x < row.x + indent_w * static_cast<float>(groups[at].depth)) {
                        const int depth = groups[at].depth;
                        while (at > 0 && groups[at].depth >= depth) --at;
                    }
                }
            }
            if (spot == ui::DropSpot::Before || spot == ui::DropSpot::After) {
                ui::drop_line(row.x + indent_w * static_cast<float>(groups[at].depth), end.x, line_y);
            }
            if (dropped && spot != ui::DropSpot::None) move_objects_later(split_ids(payload), groups[at].id, place);
        }
        look.draw_guides(rdl, gi, row.x, indent_w, row.y - row_gap, std::floor(row.y + row_h * 0.5f),
                         ImGui::GetCursorScreenPos().y - row_gap, row.x + indent + (has ? 0.0f : indent_w * 0.6f));
        ImGui::PopID();
    }
    // 行の下の空いた所へ: 一番上の段の一番後ろ (グループの外) へ (M2-15)
    if (ImGui::GetDragDropPayload()) {
        const ImVec2 mn = ImGui::GetCursorScreenPos();
        const float bottom = std::max(ImGui::GetWindowPos().y + ImGui::GetWindowSize().y, mn.y + row_h);
        std::size_t last = groups.size();
        for (std::size_t i = 0; i < groups.size(); ++i) {
            if (groups[i].object && groups[i].depth == 0) last = i;
        }
        std::string payload;
        bool dropped = false;
        if (last < groups.size() &&
            ui::drop_spot("##drop_end", kDragObjects, mn, ImVec2(area_x0 + area_w, bottom), row_h, false, &payload, &dropped) !=
                ui::DropSpot::None) {
            ui::drop_line(mn.x, area_x0 + area_w, mn.y - row_gap * 0.5f);
            if (dropped) move_objects_later(split_ids(payload), groups[last].id, DropPlace::After);
        }
    }
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
    ui::drag_scroll(kDragObjects);
    // キーのドラッグ: 選んだキーをマウスの時間へ。別のキーがある時間には置かない (飛び越えはする)
    if (g.key_dragging) {
        Track* dragged = find_track(g.scene, g.key_target);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !dragged || g.key_index < 0 ||
            g.key_index >= static_cast<int>(dragged->keys.size())) {
            g.key_dragging = false;
            g.pending_commit = true;
        } else {
            const double t = snap_time(t_of(ImGui::GetIO().MousePos.x));
            const int other = find_key(*dragged, t, key_tolerance());
            if (t != dragged->keys[static_cast<std::size_t>(g.key_index)].t && (other < 0 || other == g.key_index)) {
                g.key_index = move_key(g.scene, g.key_target, g.key_index, t, key_tolerance());
                g.view_dirty = true;
            }
        }
    }
    // 今の時間の線
    {
        const float x = x_of(g.time);
        const ImVec2 wmin = ImGui::GetWindowPos();
        const ImVec2 wsize = ImGui::GetWindowSize();
        rdl->AddLine(ImVec2(x, wmin.y), ImVec2(x, wmin.y + wsize.y), ui::color::accent, ui::px(ui::kLineBold));
    }
    // Delete キーで選んだキーを消す
    if (g.key_index >= 0 && ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
        remove_key(g.scene, g.key_target, g.key_index);
        g.key_index = -1;
        g.view_dirty = true;
        g.request_shapes = true;
        g.pending_commit = true;
    }
    ImGui::EndChild();
    const float x = x_of(g.time);
    dl->AddLine(ImVec2(x, origin.y), ImVec2(x, origin.y + ruler_h), ui::color::accent, ui::px(ui::kLineBold));
}

//---------------------------------------------------------------------
//	画面: イージングの曲線 (ベジェ曲線・Elastic・Bounce をグラフで編集する窓。「止める」は形を見るだけ)
//---------------------------------------------------------------------
// 形をグラフで編集できる動き方か
bool has_curve_shape(Ease e) { return e == Ease::Bezier || e == Ease::Elastic || e == Ease::Bounce; }
// 曲線の窓に出せる動き方か (「止める」は段の形を見るだけで、編集はできない。M2-57)
bool has_curve_window(Ease e) { return has_curve_shape(e) || e == Ease::Hold; }
// 曲線の窓を開くボタン (窓に出せない動き方なら何も出さない)。押したら true
bool curve_window_button(Ease e) {
    if (has_curve_shape(e)) return ui::small_button("曲線を編集");
    return e == Ease::Hold && ui::small_button("曲線を表示", "段の形を見る (形は決まっているので編集できません)");
}

// 窓で編集している動き方: 選んだキー、または文字アニメ (登場・退場)
EaseCurve* curve_target() {
    if (!g.curve_anim.empty()) {
        for (TextAnimator& a : g.eval.text_animators) {
            if (a.id == g.curve_anim && a.kind == TextAnimKind::Entrance) return &a.curve;
        }
        return nullptr;
    }
    Track* tr = find_track(g.scene, g.key_target);
    if (!tr || g.key_index < 0 || g.key_index >= static_cast<int>(tr->keys.size())) return nullptr;
    return &tr->keys[static_cast<std::size_t>(g.key_index)];
}

// 窓をキーに向けて開く / 文字アニメに向けて開く
void open_curve_for_key() {
    g.curve_anim.clear();
    g.curve_open = true;
}
void open_curve_for_anim(const std::string& id) {
    g.curve_anim = id;
    g.curve_open = true;
}

// 曲線の点の番号。ベジェ曲線: 0 = 始点から出るハンドル、1 = 終点に入るハンドル、
// 2 + 3i = 中継点 i、3 + 3i = その入るハンドル、4 + 3i = その出るハンドル。
// Elastic: 0 = 山の時刻と揺れの減り方のつまみ、1・2 = 山の高さの線の左右の端。Bounce: 0 = 1 回目の谷。
// 位置は反転する前の形で返す (画面に描くときに反転する)
ImVec2 curve_point_pos(const EaseCurve& k, int id) {
    if (k.ease == Ease::Elastic) {
        if (id == 0) return ImVec2(k.elastic.peak, k.elastic.decay);
        return ImVec2(id == 1 ? 0.0f : 1.0f, 1.0f + k.elastic.amplitude);
    }
    if (k.ease == Ease::Bounce) return ImVec2(k.bounce.x, k.bounce.y);
    if (id == 0) return ImVec2(k.bezier[0], k.bezier[1]);
    if (id == 1) return ImVec2(k.bezier[2], k.bezier[3]);
    const CurvePoint& p = k.curve[static_cast<std::size_t>((id - 2) / 3)];
    switch ((id - 2) % 3) {
        case 0: return ImVec2(p.x, p.y);
        case 1: return ImVec2(p.in_x, p.in_y);
        default: return ImVec2(p.out_x, p.out_y);
    }
}
int curve_point_count(const EaseCurve& k) {
    if (k.ease == Ease::Hold) return 0;
    if (k.ease == Ease::Elastic) return 3;
    if (k.ease == Ease::Bounce) return 1;
    return 2 + static_cast<int>(k.curve.size()) * 3;
}

// 点の左右の端 (中継点・ハンドルが時間を戻さないように x を収める範囲)
void curve_neighbors(const EaseCurve& k, std::size_t i, float& lo, float& hi) {
    lo = i == 0 ? 0.0f : k.curve[i - 1].x;
    hi = i + 1 < k.curve.size() ? k.curve[i + 1].x : 1.0f;
}

// ハンドルを連動させる: moved を動かしたら、反対側を一直線に (長さはそのまま)
void mirror_handle(CurvePoint& p, bool moved_out) {
    if (p.split) return;
    const float mx = moved_out ? p.out_x - p.x : p.in_x - p.x;
    const float my = moved_out ? p.out_y - p.y : p.in_y - p.y;
    const float ml = std::sqrt(mx * mx + my * my);
    float& ox = moved_out ? p.in_x : p.out_x;
    float& oy = moved_out ? p.in_y : p.out_y;
    const float ol = std::sqrt((ox - p.x) * (ox - p.x) + (oy - p.y) * (oy - p.y));
    if (ml < 1e-6f) return;
    ox = p.x - mx / ml * ol;
    oy = p.y - my / ml * ol;
}

// (x, y) は反転する前の形の位置
void set_curve_point(EaseCurve& k, int id, float x, float y) {
    if (k.ease == Ease::Elastic) {
        if (id == 0) {
            k.elastic.peak = std::clamp(x, kElasticPeakMin, kElasticPeakMax);
            k.elastic.decay = std::clamp(y, 0.0f, 1.0f);
        } else {
            k.elastic.amplitude = std::clamp(y - 1.0f, 0.0f, kElasticAmplitudeMax);
        }
        return;
    }
    if (k.ease == Ease::Bounce) {
        k.bounce.x = std::clamp(x, 0.05f, 0.98f);
        k.bounce.y = std::clamp(y, 0.02f, 0.99f);
        return;
    }
    y = std::clamp(y, -1.0f, 2.0f);
    if (id == 0 || id == 1) {
        k.bezier[id == 0 ? 0 : 2] = std::clamp(x, 0.0f, 1.0f);
        k.bezier[id == 0 ? 1 : 3] = y;
        return;
    }
    const std::size_t i = static_cast<std::size_t>((id - 2) / 3);
    CurvePoint& p = k.curve[i];
    float lo = 0.0f, hi = 1.0f;
    curve_neighbors(k, i, lo, hi);
    switch ((id - 2) % 3) {
        case 0: {
            // 中継点: ハンドルも一緒に動かす
            const float nx = std::clamp(x, lo + 0.001f, hi - 0.001f);
            const float dx = nx - p.x, dy = y - p.y;
            p.x = nx;
            p.y = y;
            p.in_x += dx;
            p.in_y += dy;
            p.out_x += dx;
            p.out_y += dy;
            break;
        }
        case 1:
            p.in_x = std::clamp(x, lo, p.x);
            p.in_y = y;
            mirror_handle(p, false);
            break;
        default:
            p.out_x = std::clamp(x, p.x, hi);
            p.out_y = y;
            mirror_handle(p, true);
            break;
    }
}

// x の所に中継点を足す (曲線の上に、そこの傾きに沿ったハンドルで)。x は反転する前の形の位置
void add_curve_point(EaseCurve& k, float x) {
    x = std::clamp(x, 0.02f, 0.98f);
    EaseCurve plain = k;
    plain.reverse = false;
    const float y = apply_ease_curve(plain, x);
    const float d = 0.01f;
    const float slope =
        (apply_ease_curve(plain, std::min(x + d, 1.0f)) - apply_ease_curve(plain, std::max(x - d, 0.0f))) / (2.0f * d);
    float lo = 0.0f, hi = 1.0f;
    for (const CurvePoint& p : k.curve) {
        if (p.x < x) lo = p.x;
        else if (p.x > x) {
            hi = p.x;
            break;
        }
    }
    const float h = std::min({0.1f, (x - lo) * 0.5f, (hi - x) * 0.5f});
    CurvePoint p{x, y, x - h, y - slope * h, x + h, y + slope * h, false};
    k.curve.push_back(p);
    std::stable_sort(k.curve.begin(), k.curve.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; });
}

// 曲線を変えたことを知らせる: キーはシーンを直接、文字アニメは画面の値 (g.eval) を変えている
void curve_changed(bool commit) {
    g.view_dirty = true;
    if (!g.curve_anim.empty()) {
        g.edited = true;
        g.request_shapes = true;
    }
    if (commit) g.pending_commit = true;
}

void draw_curve_editor() {
    g.curve_hovered = false;
    if (!g.curve_open) return;
    EaseCurve* target = curve_target();
    if (!target || !has_curve_window(target->ease)) {
        g.curve_open = false;
        g.curve_drag = -1;
        return;
    }
    EaseCurve& k = *target;
    ImGui::SetNextWindowSize(ImVec2(ui::px(ui::kCurveWindowWidth), ui::px(ui::kCurveWindowHeight)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("イージングの曲線", &g.curve_open,
                      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        g.curve_hovered = false;
        ImGui::End();
        return;
    }
    bool changed = false;
    if (!g.curve_anim.empty()) {
        ui::note_inline("文字アニメ (登場・退場) のイージング");
    } else {
        ui::note_inline("%s のキー", cached_label(g.key_target).c_str());
    }
    // 操作の説明はヘルプマーク (?) にまとめる (12/21 ゆむさん)
    ui::help_mark(k.ease == Ease::Bezier
                      ? "・点をドラッグ: 形を変える\n・ダブルクリック: 中継点を追加\n・中継点を右クリック: ハンドル分離・削除\n"
                        "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる"
                  : k.ease == Ease::Hold
                      ? "・形は決まっているので編集できない\n・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動"
                  : k.ease == Ease::Elastic
                      ? "・つまみの左右: 揺れの速さ\n・つまみの上下: 揺れの減り方 (下ほど長く揺れる)\n・横線: 最初の山の高さ\n"
                        "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる"
                      : "・1 回目の谷をドラッグ: 左へ寄せるほど跳ねる回数が増え、下げるほど高く跳ねる\n"
                        "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる");
    // 種類 (ベジェ曲線・Elastic・Bounce・止める) と反転
    for (const Ease e : {Ease::Bezier, Ease::Elastic, Ease::Bounce, Ease::Hold}) {
        if (e != Ease::Bezier) ui::same_line_check(ease_label(e));
        if (ui::radio(ease_label(e), k.ease == e) && k.ease != e) {
            k.ease = e;
            g.curve_drag = -1;
            changed = true;
        }
    }
    ui::same_line_check("反転");
    const bool hold = k.ease == Ease::Hold;
    ui::begin_disabled(hold);
    if (ui::check_inline("反転", &k.reverse,
                         hold ? "「止める」は形が決まっているので反転できません"
                              : "グラフを 180 度回した形にする (最後に行き過ぎる・跳ねる形 ⇄ 最初に行き過ぎる・跳ねる形)")) {
        changed = true;
    }
    ui::end_disabled();
    if (k.ease == Ease::Bezier) {
        if (ui::button("中継点を追加", "いちばん広い区間の真ん中に点を追加します")) {
            // いちばん広い区間の真ん中に
            float best_lo = 0.0f, best_w = -1.0f, prev = 0.0f;
            for (std::size_t i = 0; i <= k.curve.size(); ++i) {
                const float next = i < k.curve.size() ? k.curve[i].x : 1.0f;
                if (next - prev > best_w) {
                    best_w = next - prev;
                    best_lo = prev;
                }
                prev = next;
            }
            add_curve_point(k, best_lo + best_w * 0.5f);
            changed = true;
        }
        ImGui::SameLine();
        if (ui::button("直線")) {
            k.curve.clear();
            k.bezier = {1.0f / 3.0f, 1.0f / 3.0f, 2.0f / 3.0f, 2.0f / 3.0f};
            changed = true;
        }
        ImGui::SameLine();
        if (ui::button("なめらか", "ゆっくり始まり、ゆっくり止まる形にします")) {
            k.curve.clear();
            k.bezier = {0.25f, 0.1f, 0.25f, 1.0f};
            changed = true;
        }
    } else if (k.ease == Ease::Elastic) {
        if (ui::button("リセット")) {
            k.elastic = ElasticShape{};
            changed = true;
        }
    } else if (k.ease == Ease::Bounce) {
        if (ui::button("リセット")) {
            k.bounce = BounceShape{};
            changed = true;
        }
    } else {
        ui::note_inline("形は決まっています (編集できません)");
    }

    // 反転したときは点も 180 度回して描く
    const auto flip = [&](ImVec2 p) { return k.reverse ? ImVec2(1.0f - p.x, 1.0f - p.y) : p; };
    // 表示範囲: 拡大していなければ、曲線とつまみが入るように縦を決める (ドラッグ中は動かさない)
    if (!g.curve_zoomed && g.curve_drag < 0) {
        float lo = -0.25f, hi = 1.25f;
        for (int i = 0; i <= 200; ++i) {
            const float v = apply_ease_curve(k, static_cast<float>(i) / 200.0f);
            lo = std::min(lo, v - 0.1f);
            hi = std::max(hi, v + 0.1f);
        }
        for (int id = 0; id < curve_point_count(k); ++id) {
            const ImVec2 p = flip(curve_point_pos(k, id));
            lo = std::min(lo, p.y - 0.1f);
            hi = std::max(hi, p.y + 0.1f);
        }
        if (k.ease == Ease::Elastic) {  // 山の高さを上げられるように少し余裕を持たせる
            if (k.reverse) lo = std::min(lo, -k.elastic.amplitude - 0.35f);
            else hi = std::max(hi, 1.0f + k.elastic.amplitude + 0.35f);
        }
        g.curve_x0 = 0.0f;
        g.curve_x1 = 1.0f;
        g.curve_y0 = std::max(lo, -3.0f);
        g.curve_y1 = std::min(hi, 4.0f);
    }
    if (g.curve_zoomed) {
        ImGui::SameLine();
        if (ui::small_button("全体を表示")) g.curve_zoomed = false;
    }

    // グラフ: 横 = 時間、縦 = 進み具合
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size(std::max(avail.x, ui::px(ui::kMinArea)), std::max(avail.y, ui::px(ui::kMinArea)));
    const ImVec2 o = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##curve", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    g.curve_hovered = hovered || ImGui::IsItemActive();
    const float pad_l = ui::px(ui::kCurvePadLeft), pad = ui::px(ui::kCurvePad);
    const float gw = size.x - pad_l - pad, gh = size.y - pad * 2.0f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    // Ctrl+ホイール: カーソルの所を中心に拡大縮小。中ドラッグ: 移動
    {
        const ImGuiIO& io = ImGui::GetIO();
        const float sx = (g.curve_x1 - g.curve_x0) / gw, sy = (g.curve_y1 - g.curve_y0) / gh;
        if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) {
            const float mx = g.curve_x0 + (mouse.x - o.x - pad_l) * sx;
            const float my = g.curve_y1 - (mouse.y - o.y - pad) * sy;
            const float f = std::pow(0.8f, io.MouseWheel);
            const float w = std::clamp((g.curve_x1 - g.curve_x0) * f, 0.002f, 4.0f);
            const float h = std::clamp((g.curve_y1 - g.curve_y0) * f, 0.002f, 8.0f);
            const float rx = (mx - g.curve_x0) / (g.curve_x1 - g.curve_x0), ry = (my - g.curve_y0) / (g.curve_y1 - g.curve_y0);
            g.curve_x0 = mx - rx * w;
            g.curve_x1 = g.curve_x0 + w;
            g.curve_y0 = my - ry * h;
            g.curve_y1 = g.curve_y0 + h;
            g.curve_zoomed = true;
        }
        if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
            g.curve_x0 -= io.MouseDelta.x * sx;
            g.curve_x1 -= io.MouseDelta.x * sx;
            g.curve_y0 += io.MouseDelta.y * sy;
            g.curve_y1 += io.MouseDelta.y * sy;
            g.curve_zoomed = true;
        }
    }
    const float x0 = g.curve_x0, x1 = g.curve_x1, y_min = g.curve_y0, y_max = g.curve_y1;
    const auto to_screen = [&](ImVec2 p) {
        return ImVec2(o.x + pad_l + (p.x - x0) / (x1 - x0) * gw, o.y + pad + (y_max - p.y) / (y_max - y_min) * gh);
    };
    const auto from_screen = [&](ImVec2 q) {
        return ImVec2(x0 + (q.x - o.x - pad_l) / gw * (x1 - x0), y_max - (q.y - o.y - pad) / gh * (y_max - y_min));
    };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), ui::color::bg);
    dl->PushClipRect(ImVec2(o.x + pad_l, o.y + pad), ImVec2(o.x + pad_l + gw, o.y + pad + gh), true);
    // グリッド: 見えている幅に合わせて間隔を細かくする (0.25 → 0.1 → 0.05 → …)。さらに 1/5 の細い線
    const auto grid_step = [](float range) {
        static const float kSteps[] = {0.25f, 0.1f, 0.05f, 0.025f, 0.01f, 0.005f, 0.0025f, 0.001f, 0.0005f};
        for (const float st : kSteps) {
            if (range / st >= 4.0f) return st;
        }
        return 0.0002f;
    };
    const float step_x = grid_step(x1 - x0), step_y = grid_step(y_max - y_min);
    const float fine_x = step_x / 5.0f, fine_y = step_y / 5.0f;
    const float fine_min = ui::px(ui::kCurveFineGrid);
    const bool show_fine_x = fine_x / (x1 - x0) * gw >= fine_min, show_fine_y = fine_y / (y_max - y_min) * gh >= fine_min;
    const auto grid_lines = [&](float lo, float hi, float st, bool vertical, ImU32 col, bool labels) {
        for (float v = std::ceil(lo / st) * st; v <= hi; v += st) {
            const bool edge = std::abs(v) < st * 1e-3f || std::abs(v - 1.0f) < st * 1e-3f;
            const ImU32 c = labels && edge ? ui::color::text_weak : col;
            if (vertical) dl->AddLine(to_screen(ImVec2(v, y_min)), to_screen(ImVec2(v, y_max)), c);
            else dl->AddLine(to_screen(ImVec2(x0, v)), to_screen(ImVec2(x1, v)), c);
        }
    };
    if (show_fine_x) grid_lines(x0, x1, fine_x, true, ui::color::panel, false);
    if (show_fine_y) grid_lines(y_min, y_max, fine_y, false, ui::color::panel, false);
    grid_lines(x0, x1, step_x, true, ui::color::border, true);
    grid_lines(y_min, y_max, step_y, false, ui::color::border, true);
    dl->PopClipRect();
    // 縦の目盛りの数字
    for (float v = std::ceil(y_min / step_y) * step_y; v <= y_max; v += step_y) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", std::abs(v) < step_y * 1e-3f ? 0.0 : static_cast<double>(v));
        const ImVec2 q = to_screen(ImVec2(x0, v));
        dl->AddText(ImVec2(o.x + ui::px(ui::space::xs), q.y - ImGui::GetFontSize() * 0.5f), ui::color::text_weak, buf);
    }
    // Alt で合わせるグリッド (見えている細かい方)
    const float snap_x = show_fine_x ? fine_x : step_x, snap_y = show_fine_y ? fine_y : step_y;
    dl->PushClipRect(ImVec2(o.x + pad_l - ui::px(ui::kCurveClipMargin), o.y), ImVec2(o.x + size.x, o.y + size.y), true);
    // 曲線 (実際の計算で描く。Elastic・Bounce は細かく折れるので点を多めに)
    const std::vector<ImVec2> graph = ease_graph(k, k.ease == Ease::Bezier ? 240 : 800);
    ImVec2 prev = to_screen(ImVec2(0.0f, 0.0f));
    for (std::size_t i = 1; i < graph.size(); ++i) {
        const ImVec2 q = to_screen(graph[i]);
        dl->AddLine(prev, q, ui::color::accent, ui::px(ui::kLineBold));
        prev = q;
    }
    // ハンドルの線
    const ImU32 handle_col = ui::color::text_weak;
    const auto line = [&](ImVec2 a, ImVec2 b) { dl->AddLine(to_screen(flip(a)), to_screen(flip(b)), handle_col); };
    if (k.ease == Ease::Bezier) {
        line(ImVec2(0.0f, 0.0f), curve_point_pos(k, 0));
        line(ImVec2(1.0f, 1.0f), curve_point_pos(k, 1));
        for (const CurvePoint& p : k.curve) {
            line(ImVec2(p.in_x, p.in_y), ImVec2(p.x, p.y));
            line(ImVec2(p.x, p.y), ImVec2(p.out_x, p.out_y));
        }
    } else if (k.ease == Ease::Elastic) {
        line(ImVec2(k.elastic.peak, 1.0f), curve_point_pos(k, 0));
        line(curve_point_pos(k, 1), curve_point_pos(k, 2));
    }
    // 点
    const int count = curve_point_count(k);
    int hit = -1;
    float hit_d = ui::px(ui::kCurveHit);
    for (int id = 0; id < count; ++id) {
        const ImVec2 q = to_screen(flip(curve_point_pos(k, id)));
        const float d = std::sqrt((q.x - mouse.x) * (q.x - mouse.x) + (q.y - mouse.y) * (q.y - mouse.y));
        if (d < hit_d) {
            hit_d = d;
            hit = id;
        }
    }
    if (hit < 0 && k.ease == Ease::Elastic) {
        // 山の高さの線は、端でなくても線の上ならつかめる
        const float ly = to_screen(flip(curve_point_pos(k, 1))).y;
        if (std::abs(mouse.y - ly) < ui::px(ui::kCurveLineHit) && mouse.x >= o.x + pad_l && mouse.x <= o.x + pad_l + gw) hit = 1;
    }
    for (int id = 0; id < count; ++id) {
        const ImVec2 q = to_screen(flip(curve_point_pos(k, id)));
        const bool hot = id == hit || id == g.curve_drag || (k.ease == Ease::Elastic && id >= 1 && (hit >= 1 || g.curve_drag >= 1));
        const bool anchor = k.ease != Ease::Bezier || (id >= 2 && (id - 2) % 3 == 0);
        if (anchor) {
            const float r = ui::px(ui::kCurveAnchor);
            dl->AddRectFilled(ImVec2(q.x - r, q.y - r), ImVec2(q.x + r, q.y + r),
                              hot ? ui::color::text : ui::color::accent);
        } else {
            dl->AddCircleFilled(q, ui::px(ui::kCurveHandle), hot ? ui::color::text : handle_col);
        }
    }
    dl->AddCircleFilled(to_screen(ImVec2(0.0f, 0.0f)), ui::px(ui::kCurveEnd), ui::color::text);
    dl->AddCircleFilled(to_screen(ImVec2(1.0f, 1.0f)), ui::px(ui::kCurveEnd), ui::color::text);
    dl->PopClipRect();

    // 操作
    if (ImGui::IsItemActivated() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        g.curve_drag = hit;
        if (hit >= 0) g.curve_drag_from = flip(curve_point_pos(k, hit));
    }
    if (g.curve_drag >= 0 && g.curve_drag < count && ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        // 画面 (反転した後) の位置で決める: Alt でグリッドに合わせ、Shift で縦か横だけに動かす
        ImVec2 q = from_screen(mouse);
        const ImGuiIO& io = ImGui::GetIO();
        if (io.KeyAlt) {
            q.x = std::round(q.x / snap_x) * snap_x;
            q.y = std::round(q.y / snap_y) * snap_y;
        }
        if (io.KeyShift) {
            const ImVec2 a = to_screen(g.curve_drag_from), b = to_screen(q);
            if (std::abs(b.x - a.x) >= std::abs(b.y - a.y)) q.y = g.curve_drag_from.y;
            else q.x = g.curve_drag_from.x;
        }
        const ImVec2 p = flip(q);
        set_curve_point(k, g.curve_drag, p.x, p.y);
        curve_changed(false);
    }
    if (ImGui::IsItemDeactivated() && g.curve_drag >= 0) {
        g.curve_drag = -1;
        curve_changed(true);
    }
    if (k.ease == Ease::Bezier && hovered && hit < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        g.curve_drag = -1;
        add_curve_point(k, flip(from_screen(mouse)).x);
        changed = true;
    }
    static int menu_point = -1;
    if (k.ease == Ease::Bezier && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 2) {
        menu_point = (hit - 2) / 3;
        ui::open_menu("##curvemenu");
    }
    if (ui::begin_menu("##curvemenu")) {
        if (k.ease == Ease::Bezier && menu_point >= 0 && menu_point < static_cast<int>(k.curve.size())) {
            CurvePoint& p = k.curve[static_cast<std::size_t>(menu_point)];
            if (ui::menu_item(p.split ? "ハンドルを連動" : "ハンドルを分離")) {
                p.split = !p.split;
                if (!p.split) mirror_handle(p, true);
                changed = true;
            }
            if (ui::menu_item("中継点を削除")) {
                k.curve.erase(k.curve.begin() + menu_point);
                changed = true;
            }
        }
        ui::end_menu();
    }
    if (changed) curve_changed(true);
    ImGui::End();
}

//---------------------------------------------------------------------
//	画面: パス (S6-2。押し出しの 2D の輪郭・回転体 (S6-3) の断面・スイープ (S6-4) のレールと断面を点とハンドルで描く窓)
//---------------------------------------------------------------------
void open_path_editor(const std::string& id, int part) {
    if (g.path_obj != id || g.path_part != part) {
        g.path_contour = -1;
        g.path_point = -1;
        g.path_new_contour = false;
        g.path_fit = true;
    }
    g.path_obj = id;
    g.path_part = part;
    g.path_open = true;
    g.path_drag = -1;
}

// パスを持つオブジェクトか (押し出しのパス・回転体・スイープ)
bool has_path(const Object* o) {
    return o && (o->type == ObjectType::Revolve || o->type == ObjectType::Sweep ||
                 (o->type == ObjectType::Extrude && o->extrude.kind == ProfileKind::Path));
}
// 窓で編集するパス (スイープは g.path_part でレールか断面)
ProfilePath& object_path(Object& o) {
    if (o.type == ObjectType::Sweep) return g.path_part == 1 ? o.sweep.section : o.sweep.rail;
    return o.type == ObjectType::Revolve ? o.revolve.path : o.extrude.path;
}

// 窓で編集しているパスのオブジェクト (画面の値 g.eval の中)。無い・パスでなければ null
Object* path_target() {
    Object* o = eval_object(g.path_obj);
    return has_path(o) ? o : nullptr;
}

PathPoint* selected_path_point(ProfilePath& path) {
    if (g.path_contour < 0 || g.path_contour >= static_cast<int>(path.size())) return nullptr;
    PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
    if (g.path_point < 0 || g.path_point >= static_cast<int>(c.points.size())) return nullptr;
    return &c.points[static_cast<std::size_t>(g.path_point)];
}

// 選んだ点を消す (点が無くなった輪郭も消す)
void delete_path_point(ProfilePath& path) {
    if (!selected_path_point(path)) return;
    PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
    c.points.erase(c.points.begin() + g.path_point);
    if (c.points.empty()) {
        path.erase(path.begin() + g.path_contour);
        g.path_contour = -1;
        g.path_point = -1;
    } else {
        g.path_point = std::max(g.path_point - 1, 0);
    }
}

// グリッドの間隔 (px): 画面で kPathGridGap 以上空く 1・2・5 × 10^n
float path_grid_step(float zoom) {
    const float want = ui::px(ui::kPathGridGap) / std::max(zoom, 1e-6f);
    float step = std::pow(10.0f, std::floor(std::log10(std::max(want, 1e-3f))));
    for (const float k : {1.0f, 2.0f, 5.0f, 10.0f}) {
        if (step * k >= want) return step * k;
    }
    return step * 10.0f;
}

void draw_path_editor() {
    g.path_hovered = false;
    if (!g.path_open) return;
    // 一覧でほかのパスを選んだら、そのパスを編集する
    if (g.sel == Selection::Object && g.sel_id != g.path_obj) {
        if (has_path(eval_object(g.sel_id))) open_path_editor(g.sel_id, 0);
    }
    Object* o = path_target();
    if (!o) {
        g.path_open = false;
        g.path_drag = -1;
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(ui::px(ui::kPathWindowWidth), ui::px(ui::kPathWindowHeight)), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("パス", &g.path_open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse)) {
        ImGui::End();
        return;
    }
    const bool revolve = o->type == ObjectType::Revolve;  // 回転体の断面: 開いた線も描ける・縦の軸 (X = 0) を出す
    const bool sweep = o->type == ObjectType::Sweep;       // スイープ: レールと断面を切り替える。どちらも開いた線を描ける
    if (!sweep) g.path_part = 0;
    const bool rail = sweep && g.path_part == 0;
    const bool open_ok = revolve || sweep;  // 開いた線を描ける (押し出しはいつも閉じて塗る)
    ProfilePath& path = object_path(*o);
    const bool locked = is_locked(g.eval, *o);
    ui::Edit edit;  // この窓で変えた値 (最後に track)
    const auto changed_now = [&edit] { edit.changed = edit.finished = true; };
    ui::note_inline("%s", o->name.c_str());
    if (locked) {
        ImGui::SameLine();
        ui::note_inline("(ロック中)");
    }
    if (sweep) {
        // スイープ: どちらのパスを描くか
        ImGui::SameLine();
        int part = g.path_part;
        if (ui::radio("レール", part == 0)) part = 0;
        ui::help("断面を沿わせる線 (正面から見た平面)");
        ImGui::SameLine();
        if (ui::radio("断面", part == 1)) part = 1;
        ui::help("レールに沿わせる形 (原点がレールの上の点、上が手前)");
        if (part != g.path_part) open_path_editor(o->id, part);
        if (part == 1 && o->sweep.section_kind == SweepSectionKind::Circle) {
            ui::warn("断面が「円」なので、この断面は使われません (右の設定の断面を「パス」にすると使います)");
        }
    }
    // 操作の説明はヘルプマーク (?) にまとめる (12/21 ゆむさん)
    {
        std::string about;
        if (revolve) about += "・縦の線 (X = 0) が回転の軸。軸の左は使いません\n";
        if (rail) about += "・正面から見た線。断面はこの線に沿って、描いた向き (最初の点から) に進みます\n";
        if (sweep && !rail) about += "・原点 (十字) がレールの上の点。右 = レールの進む向きの右、上 = 手前\n";
        about += g.path_pen ? (open_ok ? "・クリック: 点を追加\n・ドラッグ: ハンドルを引き出す\n・端の点をクリック: そこから足す\n"
                                         "・最初の点をクリック: 閉じる\n・Esc: 選択へ\n"
                                       : "・クリック: 点を追加\n・ドラッグ: ハンドルを引き出す\n・点をクリック: その点の次へ足す\n"
                                         "・Esc: 選択へ\n")
                            : "・ドラッグ: 点・ハンドルを動かす\n・線をダブルクリック: 点を追加\n・点をダブルクリック: なめらか⇄角\n"
                              "・右クリック: メニュー\n・Delete: 点を削除\n・点を選ぶと位置を数値で変えられます\n";
        about += "・Ctrl + ホイール: 拡大縮小\n・中ドラッグ: 移動\n・Shift: 縦か横だけ\n・Alt: グリッドに合わせる";
        ui::help_mark(about.c_str());
    }
    ui::begin_disabled(locked);
    // 道具: 選択 / ペン、輪郭を追加、全体を表示
    if (ui::radio("選択", !g.path_pen)) g.path_pen = false;
    ui::help("点・ハンドルをドラッグで動かす。線をダブルクリックで点を追加");
    ImGui::SameLine();
    if (ui::radio("ペン", g.path_pen)) g.path_pen = true;
    ui::help("クリックで選んだ点の次に点を追加。ドラッグでハンドルを引き出す (なめらかな点)");
    ImGui::SameLine();
    if (ui::button("輪郭を追加", open_ok ? "ペンの次のクリックから新しい線を描きます。最初の点をクリックすると閉じた輪郭になります"
                                         : "ペンの次のクリックから新しい輪郭を描きます。重なった輪郭は穴になります")) {
        g.path_pen = true;
        g.path_new_contour = true;
    }
    ImGui::SameLine();
    if (ui::button("全体を表示")) g.path_fit = true;
    // 選んだ点の値
    if (PathPoint* sel = selected_path_point(path)) {
        float xy[2] = {sel->p.x, sel->p.y};
        const float zero[2] = {0.0f, 0.0f};
        ui::prop_row("点の位置", "選んだ点の X・Y (オブジェクトの座標。原点は形の回転・拡大の中心)");
        const ui::Edit e = ui::drag_float2("##pos", xy, {1.0f, 0.0f, 0.0f, "%.1f", "px"}, zero);
        if (e.changed) sel->p = {xy[0], xy[1]};
        edit.changed |= e.changed;
        edit.finished |= e.finished;
        bool smooth = sel->smooth;
        ui::prop_row("なめらか", "ハンドルを一直線に連動させます。オフにすると角 (ハンドルを消す)");
        if (ui::check("##smooth", &smooth).changed) {
            set_path_point_smooth(path[static_cast<std::size_t>(g.path_contour)], static_cast<std::size_t>(g.path_point), smooth);
            changed_now();
        }
        if (open_ok) {
            bool closed = path[static_cast<std::size_t>(g.path_contour)].closed;
            ui::prop_row("閉じる", rail ? "選んだ点の線を閉じて輪にします (始めと終わりがつながる)"
                                        : "選んだ点の輪郭を閉じます (中の詰まった立体)。オフで開いた線 (厚みの無い面)");
            if (ui::check("##closed", &closed).changed) {
                path[static_cast<std::size_t>(g.path_contour)].closed = closed;
                changed_now();
            }
        }
    }

    // 描く所
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 size(std::max(avail.x, ui::px(ui::kMinArea)), std::max(avail.y, ui::px(ui::kMinArea)));
    const ImVec2 org = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##path", size,
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    g.path_hovered = hovered || active;
    const ImGuiIO& io = ImGui::GetIO();
    // 表示を形に合わせる (原点も入れる)
    if (g.path_fit) {
        text3d::Vec2 lo{0.0f, 0.0f}, hi{0.0f, 0.0f};
        text3d::Vec2 plo, phi;
        if (path_bounds(path, plo, phi)) {
            lo = {std::min(lo.x, plo.x), std::min(lo.y, plo.y)};
            hi = {std::max(hi.x, phi.x), std::max(hi.y, phi.y)};
        } else {
            lo = {-200.0f, -200.0f};
            hi = {200.0f, 200.0f};
        }
        const float pad = ui::px(ui::kPathPad);
        const float w = std::max(hi.x - lo.x, 1.0f), h = std::max(hi.y - lo.y, 1.0f);
        g.path_zoom = std::clamp(std::min((size.x - pad * 2.0f) / w, (size.y - pad * 2.0f) / h), 0.001f, 1000.0f);
        g.path_cx = (lo.x + hi.x) * 0.5f;
        g.path_cy = (lo.y + hi.y) * 0.5f;
        g.path_fit = false;
    }
    const ImVec2 mid(org.x + size.x * 0.5f, org.y + size.y * 0.5f);
    const auto to_screen = [&](text3d::Vec2 p) {
        return ImVec2(mid.x + (p.x - g.path_cx) * g.path_zoom, mid.y + (p.y - g.path_cy) * g.path_zoom);
    };
    const auto from_screen = [&](ImVec2 q) {
        return text3d::Vec2{g.path_cx + (q.x - mid.x) / g.path_zoom, g.path_cy + (q.y - mid.y) / g.path_zoom};
    };
    // Ctrl+ホイール: カーソルの所を中心に拡大縮小。中ドラッグ: 移動
    if (hovered && io.KeyCtrl && io.MouseWheel != 0.0f) {
        const text3d::Vec2 m = from_screen(io.MousePos);
        g.path_zoom = std::clamp(g.path_zoom * std::pow(1.25f, io.MouseWheel), 0.001f, 1000.0f);
        g.path_cx = m.x - (io.MousePos.x - mid.x) / g.path_zoom;
        g.path_cy = m.y - (io.MousePos.y - mid.y) / g.path_zoom;
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) {
        g.path_cx -= io.MouseDelta.x / g.path_zoom;
        g.path_cy -= io.MouseDelta.y / g.path_zoom;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(org, ImVec2(org.x + size.x, org.y + size.y), ui::color::bg);
    dl->PushClipRect(org, ImVec2(org.x + size.x, org.y + size.y), true);
    // グリッド (細かい線と、5 つごとの線) と原点の線
    const float step = path_grid_step(g.path_zoom);
    const text3d::Vec2 v0 = from_screen(org), v1 = from_screen(ImVec2(org.x + size.x, org.y + size.y));
    for (int axis = 0; axis < 2; ++axis) {
        const float lo = axis == 0 ? v0.x : v0.y, hi = axis == 0 ? v1.x : v1.y;
        for (float v = std::ceil(lo / step) * step; v <= hi; v += step) {
            const bool major = std::abs(std::remainder(v, step * 5.0f)) < step * 1e-3f;
            const bool zero = std::abs(v) < step * 1e-3f;
            const ImU32 col = zero ? ui::color::text_weak : major ? ui::color::border : ui::color::panel;
            if (axis == 0) dl->AddLine(to_screen({v, v0.y}), to_screen({v, v1.y}), col);
            else dl->AddLine(to_screen({v0.x, v}), to_screen({v1.x, v}), col);
        }
    }
    {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "グリッド %g px", static_cast<double>(step));
        dl->AddText(ImVec2(org.x + ui::px(ui::space::s), org.y + ui::px(ui::space::xs)), ui::color::text_weak, buf);
    }
    // 形 (角の丸め・枠をかけた結果) を薄く塗る。値が変わったときだけ作り直す
    {
        static std::string cached_key;
        static text3d::FlatShape flat;
        ProfileParams params;
        if (rail) {
            // レール: 塗らない (線だけ)
            params.kind = ProfileKind::Path;
        } else if (open_ok) {
            // 回転体・スイープの断面: 閉じた輪郭だけを塗る (開いた線は面にならない)
            params.kind = ProfileKind::Path;
            for (const PathContour& c : path) {
                if (c.closed) params.path.push_back(c);
            }
        } else {
            params = profile_params(o->extrude);
        }
        // 曲線の細かさは画面の 0.5px 程度 (2 の累乗に丸めて、拡大縮小のたびには作り直さない)
        const float tol = std::exp2(std::round(std::log2(0.5f / std::max(g.path_zoom, 0.001f))));
        std::string key;
        append_profile_key(key, params);
        key += std::to_string(tol);
        if (open_ok) key += 'R';
        if (key != cached_key) {
            cached_key = key;
            flat = params.path.empty() && open_ok ? text3d::FlatShape{} : text3d::tessellate(build_profile_outline(params, tol));
        }
        const ImU32 fill = (ui::color::accent & ~IM_COL32_A_MASK) | (static_cast<ImU32>(ui::kPathFillAlpha) << IM_COL32_A_SHIFT);
        for (std::size_t i = 0; i + 2 < flat.cap_indices.size(); i += 3) {
            dl->AddTriangleFilled(to_screen(flat.cap_vertices[flat.cap_indices[i]]), to_screen(flat.cap_vertices[flat.cap_indices[i + 1]]),
                                  to_screen(flat.cap_vertices[flat.cap_indices[i + 2]]), fill);
        }
    }
    if (sweep && !rail) {
        // スイープの断面: 原点 (レールの上の点) に印
        const ImVec2 o0 = to_screen({0.0f, 0.0f});
        const float r = ui::px(ui::kPathOriginMark);
        dl->AddCircle(o0, r, ui::color::text, 0, ui::px(ui::kLine));
        dl->AddLine(ImVec2(o0.x - r * 1.8f, o0.y), ImVec2(o0.x + r * 1.8f, o0.y), ui::color::text, ui::px(ui::kLine));
        dl->AddLine(ImVec2(o0.x, o0.y - r * 1.8f), ImVec2(o0.x, o0.y + r * 1.8f), ui::color::text, ui::px(ui::kLine));
    }
    if (revolve) {
        // 回転体: 軸の左 (使わない所) を暗くし、軸の線と、軸で折り返した断面 (回した形の輪郭) を薄く出す
        const ImVec2 axis_top = to_screen({0.0f, v0.y}), axis_bottom = to_screen({0.0f, v1.y});
        if (axis_top.x > org.x) {
            const ImU32 cut = (ui::color::bg & ~IM_COL32_A_MASK) | (static_cast<ImU32>(ui::kPathCutAlpha) << IM_COL32_A_SHIFT);
            dl->AddRectFilled(org, ImVec2(std::min(axis_top.x, org.x + size.x), org.y + size.y), cut);
        }
        dl->AddLine(axis_top, axis_bottom, ui::color::text_weak, ui::px(ui::kLineBold));
        const auto mirror = [&](text3d::Vec2 p) { return to_screen({-p.x, p.y}); };
        for (const PathContour& c : path) {
            const std::size_t n = c.points.size();
            for (std::size_t i = 0; i < path_segment_count(c); ++i) {
                const PathPoint& a = c.points[i];
                const PathPoint& b = c.points[(i + 1) % n];
                dl->AddBezierCubic(mirror(a.p), mirror(a.p + a.out), mirror(b.p + b.in), mirror(b.p), ui::color::text_weak,
                                   ui::px(ui::kLine));
            }
        }
    }
    // パスの線 (区間ごとに 3 次ベジェ。開いた輪郭は最後から最初へ戻らない)
    for (const PathContour& c : path) {
        const std::size_t n = c.points.size();
        for (std::size_t i = 0; i < path_segment_count(c); ++i) {
            const PathPoint& a = c.points[i];
            const PathPoint& b = c.points[(i + 1) % n];
            dl->AddBezierCubic(to_screen(a.p), to_screen(a.p + a.out), to_screen(b.p + b.in), to_screen(b.p), ui::color::accent,
                               ui::px(ui::kLineBold));
        }
    }
    // つかめる物: 選んだ点のハンドルと、その前後の点の、選んだ点の側のハンドル
    struct Grip {
        int contour, point, kind;  // kind: 0 = 点、1 = 入るハンドル、2 = 出るハンドル
        ImVec2 at;
    };
    std::vector<Grip> grips;
    for (std::size_t ci = 0; ci < path.size(); ++ci) {
        const PathContour& c = path[ci];
        const int n = static_cast<int>(c.points.size());
        for (int i = 0; i < n; ++i) {
            const PathPoint& p = c.points[static_cast<std::size_t>(i)];
            grips.push_back({static_cast<int>(ci), i, 0, to_screen(p.p)});
        }
        if (static_cast<int>(ci) != g.path_contour || g.path_point < 0 || g.path_point >= n) continue;
        const int s = g.path_point;
        const auto handle = [&](int i, int kind) {
            const PathPoint& p = c.points[static_cast<std::size_t>(i)];
            const text3d::Vec2 h = kind == 1 ? p.in : p.out;
            if (h.x == 0.0f && h.y == 0.0f) return;
            grips.push_back({static_cast<int>(ci), i, kind, to_screen(p.p + h)});
            dl->AddLine(to_screen(p.p), to_screen(p.p + h), ui::color::text_weak);
        };
        handle(s, 1);
        handle(s, 2);
        if (n > 1) {
            if (c.closed || s > 0) handle((s + n - 1) % n, 2);
            if (c.closed || s + 1 < n) handle((s + 1) % n, 1);
        }
    }
    // マウスの下の物 (ハンドルを点より先に)
    int hit = -1;
    float hit_d = ui::px(ui::kCurveHit);
    for (int pass = 0; pass < 2 && hit < 0; ++pass) {
        for (std::size_t i = 0; i < grips.size(); ++i) {
            if ((grips[i].kind == 0) != (pass == 1)) continue;
            const float dx = grips[i].at.x - io.MousePos.x, dy = grips[i].at.y - io.MousePos.y;
            const float d = std::sqrt(dx * dx + dy * dy);
            if (d < hit_d) {
                hit_d = d;
                hit = static_cast<int>(i);
            }
        }
    }
    for (std::size_t i = 0; i < grips.size(); ++i) {
        const Grip& gr = grips[i];
        const bool hot = static_cast<int>(i) == hit;
        const bool selected = gr.kind == 0 && gr.contour == g.path_contour && gr.point == g.path_point;
        if (gr.kind == 0) {
            const float r = ui::px(ui::kCurveAnchor);
            const bool smooth = path[static_cast<std::size_t>(gr.contour)].points[static_cast<std::size_t>(gr.point)].smooth;
            const ImU32 col = hot || selected ? ui::color::text : ui::color::accent;
            if (smooth) {
                if (selected) dl->AddCircleFilled(gr.at, r, col);
                else dl->AddCircle(gr.at, r, col, 0, ui::px(ui::kLineBold));
            } else {
                if (selected) dl->AddRectFilled(ImVec2(gr.at.x - r, gr.at.y - r), ImVec2(gr.at.x + r, gr.at.y + r), col);
                else dl->AddRect(ImVec2(gr.at.x - r, gr.at.y - r), ImVec2(gr.at.x + r, gr.at.y + r), col, 0.0f, 0, ui::px(ui::kLineBold));
            }
        } else {
            dl->AddCircleFilled(gr.at, ui::px(ui::kCurveHandle), hot ? ui::color::text : ui::color::text_weak);
        }
    }
    dl->PopClipRect();

    // つかんだ物の新しい位置 (始めの位置 + マウスの動き): Alt でグリッドに合わせ、Shift で縦か横だけ
    const auto place = [&]() {
        const text3d::Vec2 from = g.path_drag_from;
        text3d::Vec2 q = from + (from_screen(io.MousePos) - g.path_grab);
        if (io.KeyAlt) {
            q.x = std::round(q.x / step) * step;
            q.y = std::round(q.y / step) * step;
        }
        if (io.KeyShift) {
            if (std::abs(q.x - from.x) >= std::abs(q.y - from.y)) q.y = from.y;
            else q.x = from.x;
        }
        return q;
    };
    if (!locked) {
        const bool double_click = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !double_click) {
            g.path_grab = from_screen(io.MousePos);
            // ペンで開いた線の端からもう一方の端をクリック: 閉じる (回転体・スイープ)
            bool closed_now = false;
            if (hit >= 0 && g.path_pen && open_ok && grips[static_cast<std::size_t>(hit)].kind == 0 &&
                grips[static_cast<std::size_t>(hit)].contour == g.path_contour && selected_path_point(path)) {
                PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
                const int n = static_cast<int>(c.points.size());
                const int at = grips[static_cast<std::size_t>(hit)].point;
                if (!c.closed && n >= 3 && ((g.path_point == n - 1 && at == 0) || (g.path_point == 0 && at == n - 1))) {
                    c.closed = true;
                    g.path_point = at;
                    g.path_drag = -1;
                    closed_now = true;
                    changed_now();
                }
            }
            if (closed_now) {
                // 閉じただけ (点は動かさない)
            } else if (hit >= 0) {
                const Grip& gr = grips[static_cast<std::size_t>(hit)];
                g.path_contour = gr.contour;
                g.path_point = gr.point;
                g.path_drag = gr.kind;
                g.path_new_contour = false;
                const PathPoint& p = path[static_cast<std::size_t>(gr.contour)].points[static_cast<std::size_t>(gr.point)];
                g.path_drag_from = gr.kind == 0 ? p.p : p.p + (gr.kind == 1 ? p.in : p.out);
            } else if (g.path_pen) {
                // 点を足す: 選んだ点の次 (無ければ / 新しい輪郭なら、新しい輪郭の最初)
                g.path_drag_from = g.path_grab;
                const text3d::Vec2 q = place();
                PathPoint np;
                np.p = q;
                if (g.path_new_contour || !selected_path_point(path)) {
                    if (static_cast<int>(path.size()) < kMaxPathContours) {
                        path.push_back(PathContour{});
                        path.back().closed = !open_ok;  // 回転体・スイープの新しい線は開いたまま (最初の点をクリックで閉じる)
                        path.back().points.push_back(np);
                        g.path_contour = static_cast<int>(path.size()) - 1;
                        g.path_point = 0;
                    }
                } else {
                    PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
                    if (static_cast<int>(c.points.size()) < kMaxPathPoints) {
                        if (!c.closed && g.path_point == 0 && c.points.size() > 1) {
                            c.points.insert(c.points.begin(), np);  // 開いた線の最初の点から: 前へ伸ばす
                        } else {
                            c.points.insert(c.points.begin() + g.path_point + 1, np);
                            ++g.path_point;
                        }
                    }
                }
                g.path_new_contour = false;
                g.path_drag = 3;
                g.path_drag_from = q;
                g.path_grab = q;
                edit.changed = true;
            } else {
                g.path_contour = -1;
                g.path_point = -1;
            }
        }
        PathPoint* sel = selected_path_point(path);
        if (g.path_drag >= 0 && sel && active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (g.path_drag == 0) {
                const text3d::Vec2 q = place();
                if (q.x != sel->p.x || q.y != sel->p.y) {
                    sel->p = q;
                    edit.changed = true;
                }
            } else if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, ui::px(ui::kDragThreshold))) {
                // ハンドル: 点からの差。ペンで引き出すときは、なめらかな点にして両側へ
                const text3d::Vec2 h = place() - sel->p;
                if (g.path_drag == 3) {
                    sel->smooth = true;
                    sel->out = h;
                    sel->in = h * -1.0f;
                } else {
                    move_path_handle(*sel, g.path_drag == 2, h);
                }
                edit.changed = true;
            }
        }
        if (ImGui::IsItemDeactivated() && g.path_drag >= 0) {
            g.path_drag = -1;
            edit.finished = true;
        }
        if (double_click) {
            g.path_drag = -1;
            if (hit >= 0 && grips[static_cast<std::size_t>(hit)].kind == 0) {
                // 点: なめらか ⇄ 角
                const Grip& gr = grips[static_cast<std::size_t>(hit)];
                PathContour& c = path[static_cast<std::size_t>(gr.contour)];
                set_path_point_smooth(c, static_cast<std::size_t>(gr.point), !c.points[static_cast<std::size_t>(gr.point)].smooth);
                g.path_contour = gr.contour;
                g.path_point = gr.point;
                changed_now();
            } else if (hit < 0 && !g.path_pen) {
                // 線: そこに点を足す (形は変わらない)
                const PathHit h = nearest_path_segment(path, from_screen(io.MousePos));
                if (h.contour >= 0 && h.distance * g.path_zoom < ui::px(ui::kCurveHit)) {
                    PathContour& c = path[static_cast<std::size_t>(h.contour)];
                    if (static_cast<int>(c.points.size()) < kMaxPathPoints) {
                        g.path_contour = h.contour;
                        g.path_point = static_cast<int>(insert_path_point(c, static_cast<std::size_t>(h.segment), h.t));
                        changed_now();
                    }
                }
            }
        }
        // 右クリック: 点のメニュー
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hit >= 0 && grips[static_cast<std::size_t>(hit)].kind == 0) {
            g.path_contour = grips[static_cast<std::size_t>(hit)].contour;
            g.path_point = grips[static_cast<std::size_t>(hit)].point;
            ui::open_menu("##pathmenu");
        }
        if (ui::begin_menu("##pathmenu")) {
            if (PathPoint* p = selected_path_point(path)) {
                PathContour& c = path[static_cast<std::size_t>(g.path_contour)];
                if (ui::menu_item(p->smooth ? "角の点へ" : "なめらかな点へ")) {
                    set_path_point_smooth(c, static_cast<std::size_t>(g.path_point), !p->smooth);
                    changed_now();
                }
                const char* open_help = rail ? "輪を開いた線にします" : "閉じた輪郭を開いた線にします (厚みの無い面)";
                const char* close_help = rail ? "最後の点と最初の点をつなぎます (輪)" : "最後の点と最初の点をつなぎます (中の詰まった立体)";
                if (open_ok && ui::menu_item(c.closed ? "輪郭を開く" : "輪郭を閉じる", c.closed ? open_help : close_help)) {
                    c.closed = !c.closed;
                    changed_now();
                }
                if (ui::menu_item("点を削除")) {
                    delete_path_point(path);
                    changed_now();
                } else if (ui::menu_item("輪郭を削除", "この点の輪郭を全部消します")) {
                    path.erase(path.begin() + g.path_contour);
                    g.path_contour = -1;
                    g.path_point = -1;
                    changed_now();
                }
            }
            ui::end_menu();
        }
        if (ImGui::IsWindowFocused() && !io.WantTextInput) {
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) || ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) {
                if (selected_path_point(path)) {
                    delete_path_point(path);
                    changed_now();
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
                if (g.path_pen) g.path_pen = false;
                else {
                    g.path_contour = -1;
                    g.path_point = -1;
                }
            }
        }
    }
    ui::end_disabled();
    track(edit);
    ImGui::End();
}

//---------------------------------------------------------------------
//	画面: 全体
//---------------------------------------------------------------------
void draw_toolbar() {
    if (g.has_doc) {
        ImGui::BeginDisabled(!g.history.can_undo());
        if (ui::button("元に戻す", "Ctrl + Z")) later(undo);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!g.history.can_redo());
        if (ui::button("やり直す", "Ctrl + Y")) later(redo);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ui::check_inline("ドラッグ中も本体に反映", &g.live_update,
                         "オフ: 離したときに本体へ反映 (軽い)。オン: ドラッグ中も 0.15 秒ごとに反映");
        ImGui::SameLine();
        ui::note_inline("| 視点 %.1fms 形 %.1fms", g.view_ms, g.worker ? g.worker->last_build_ms() : 0.0);
        if (g.worker && !g.worker->idle()) {
            ImGui::SameLine();
            ui::note_inline("| 形を作っています...");
        }
    }
    if (!g.status.empty()) ui::warn(u8(g.status).c_str());
    if (!g.device_error.empty()) ui::error(u8(g.device_error).c_str());
}

void draw_no_document() {
    ImGui::TextWrapped("「3Dシーン」オブジェクトを選ぶと、そのシーンを編集できます。");
    ui::note("本体でメディアオブジェクト「3Dシーン」を追加して選ぶか、「エディタで開く」を押してください。");
}

void draw_ui() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::Begin("##editor", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    // 再生・出力中は編集を受け付けない (本体へ書き戻せないため)
    const bool locked = g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT;
    draw_toolbar();
    if (!g.has_doc) {
        draw_no_document();
        ImGui::End();
        return;
    }
    if (locked) ui::warn("再生・出力中は編集できません");
    ImGui::BeginDisabled(locked);
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float min_area = ui::px(ui::kMinArea);
    const float left_w = ui::px(ui::kOutlinerWidth);
    // 右の設定の幅・下のタイムラインの高さ: 境目のドラッグで変えた値 (窓に収まる範囲に)
    if (g.inspector_w <= 0.0f) g.inspector_w = ui::px(ui::kInspectorWidth);
    if (g.timeline_h <= 0.0f) g.timeline_h = ui::px(ui::kTimelineHeight);
    const float timeline_h = std::clamp(g.timeline_h, min_area, std::max(avail.y - min_area - style.ItemSpacing.y, min_area));
    const float top_h = std::max(avail.y - timeline_h - style.ItemSpacing.y, min_area);
    ImGui::BeginChild("outliner", ImVec2(left_w, top_h), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    draw_outliner();
    ImGui::EndChild();
    ImGui::SameLine();
    const float row_x = ImGui::GetContentRegionAvail().x;  // 一覧の右から窓の右まで
    const float right_w =
        std::clamp(g.inspector_w, min_area, std::max(row_x - min_area - style.ItemSpacing.x, min_area));
    const float mid_w = std::max(row_x - right_w - style.ItemSpacing.x, min_area);
    // 視点はパネルにしない (一番奥の背景のまま)
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ui::color::bg);
    ImGui::BeginChild("view", ImVec2(mid_w, top_h), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    g.view_focused = ImGui::IsWindowFocused();
    draw_view();
    ImGui::EndChild();
    // 視点と右の設定の境目 (左へドラッグで設定が広がる)
    ImGui::SameLine(0.0f, 0.0f);
    if (const float d = ui::splitter("##split_inspector", true, ImVec2(style.ItemSpacing.x, top_h)); d != 0.0f) {
        g.inspector_w = std::max(right_w - d, min_area);
    }
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::BeginChild("inspector", ImVec2(0.0f, top_h), ImGuiChildFlags_Borders);
    draw_inspector();
    ImGui::EndChild();
    // 上の区画とタイムラインの境目 (上へドラッグでタイムラインが広がる)。行の間の余白をつまみにする
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - style.ItemSpacing.y);
    if (const float d = ui::splitter("##split_timeline", false, ImVec2(avail.x, style.ItemSpacing.y)); d != 0.0f) {
        g.timeline_h = std::max(timeline_h - d, min_area);
    }
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - style.ItemSpacing.y);
    ImGui::BeginChild("timeline", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    // 下の区画はタイムラインと質感・モデルの一覧をタブで切り替える (M1-3・M2-33)
    g.timeline_focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    draw_bottom_tabs();
    switch (g.bottom_tab) {
        case BottomTab::Timeline: draw_timeline(); break;
        case BottomTab::Materials: draw_material_panel(); break;
        case BottomTab::Models: draw_model_panel(); break;
    }
    ImGui::EndChild();
    ImGui::EndDisabled();

    // 元に戻す・やり直す (入力欄で文字を打っているときは入力欄の方が優先)
    if (!locked && !ImGui::GetIO().WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && !ImGui::GetIO().KeyCtrl) {
            if (g.playing) {
                stop_playback();
            } else {
                start_playback();
            }
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) later(undo);
        // 一覧の操作 (タイムラインではキーの操作なので、一覧・視点にキーボードが向いているときだけ)
        if (g.outliner_focused || g.view_focused) {
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) duplicate_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_D)) split_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) copy_selection();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V)) paste_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_A)) select_all();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_G)) group_later();
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_G)) ungroup_later();
            if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) delete_later();
            if (!ImGui::GetIO().KeyCtrl) {
                if (ImGui::IsKeyPressed(ImGuiKey_W, false)) g.gizmo_mode = GizmoMode::Move;
                if (ImGui::IsKeyPressed(ImGuiKey_E, false)) g.gizmo_mode = GizmoMode::Rotate;
                if (ImGui::IsKeyPressed(ImGuiKey_R, false)) g.gizmo_mode = GizmoMode::Scale;
            }
        }
        // 出す範囲 (M2-5): Alt+[ / Alt+] (AE と同じ。タイムラインからも)
        if (g.outliner_focused || g.view_focused || g.timeline_focused) {
            if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_LeftBracket)) trim_picked(true);
            if (ImGui::IsKeyChordPressed(ImGuiMod_Alt | ImGuiKey_RightBracket)) trim_picked(false);
            // ずらす (12/22): [ / ] で始め / 終わりを今の時間へ (AE と同じ。範囲とキーをまとめて動かす)
            if (ImGui::IsKeyChordPressed(ImGuiKey_LeftBracket)) slide_picked_to_now(true);
            if (ImGui::IsKeyChordPressed(ImGuiKey_RightBracket)) slide_picked_to_now(false);
        }
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
            ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) {
            later(redo);
        }
    }
    ImGui::End();
    if (!locked) draw_curve_editor();
    if (!locked) draw_path_editor();
}

// 1 フレーム描く
void frame() {
    if (!ensure_imgui()) return;
    ensure_back_buffer();
    if (!g.back_rtv) return;

    // 質感のサムネイル・プレビュー (前のフレームで頼まれた分。M1-3)。このフレームの画面で新しい絵を使う
    if (g.has_doc && g.thumbs.render_pending(g.device.Get(), g.glyphs.get(), kThumbBudgetMs)) {
        g.extra_frames = std::max(g.extra_frames, 1);
    }
    if (g.has_doc && g.model_thumbs.render_pending(g.device.Get(), kThumbBudgetMs)) g.extra_frames = std::max(g.extra_frames, 1);
    if (g.env_thumbs.upload(g.device.Get())) g.extra_frames = std::max(g.extra_frames, 1);
    g.drop_hint.clear();
    g.texture_used.clear();

    g.in_frame = true;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    if (g.has_doc) {
        if (g.playing && g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT) g.playing = false;
        advance_playback();
        refresh_eval();
        g.eval_before = g.eval;
        g.edited = false;
    }
    draw_ui();
    ImGui::Render();
    g.in_frame = false;
    // 画面で変えた値をシーンへ戻す (アニメしている値は今の時間のキーへ)
    if (g.has_doc && g.edited) {
        g.scene = apply_edit(g.scene, g.eval_before, g.eval, snap_time(g.time), key_tolerance());
        g.view_dirty = true;
        stop_playback();  // 値を変えたら止める (動いている時間にキーを打たないように)
    }

    // 操作の確定・形の頼み直し
    const auto now = std::chrono::steady_clock::now();
    const bool interacting = ImGui::IsAnyItemActive();
    if (g.has_doc && (g.request_shapes || g.view_dirty)) update_shown();
    if (g.has_doc) {
        if (g.wheel_pending && now >= g.wheel_deadline && !interacting) {
            g.wheel_pending = false;
            g.pending_commit = true;
        }
        if (!g.pending_commit && g.live_update && interacting && g.view_dirty && now - g.last_live >= kLiveCommitInterval) {
            g.last_live = now;
            g.live_push = true;
        }
        // 本体のカーソルを動かす (時間をドラッグしている間は間引く)
        if (g.seek_pending && (!g.scrubbing || now - g.last_seek >= kSeekInterval)) {
            g.seek_pending = false;
            later(seek_host);
        }
        if (g.worker && (g.request_shapes || interacting != g.interacting)) {
            g.worker->request(g.shown, interacting, project_file());
            g.request_shapes = false;
        }
    }
    g.interacting = interacting;

    if (g.crystal_pending && text3d::win::crystal_shaders_ready()) g.view_dirty = true;
    if (g.reflection_pending && text3d::win::reflection_shaders_ready()) g.view_dirty = true;
    if (g.fog_pending && text3d::win::fog_shaders_ready()) g.view_dirty = true;
    if (g.volume_pending && text3d::win::volume_shaders_ready()) g.view_dirty = true;
    if (g.motes_pending && text3d::win::motes_shaders_ready()) g.view_dirty = true;
    render_view(interacting || g.playing || g.wheel_pending);

    const float clear[4] = {0.08f, 0.08f, 0.09f, 1.0f};
    ID3D11RenderTargetView* rtv = g.back_rtv.Get();
    g.context->OMSetRenderTargets(1, &rtv, nullptr);
    g.context->ClearRenderTargetView(rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    g.swap_chain->Present(1, 0);

    // 操作中・入力中・確定待ちは描き続ける。それ以外は入力が来るまで描かない
    if (!g.deferred.empty() || g.pending_commit || g.live_push) PostMessageW(g.hwnd, WM_APP_DEFERRED, 0, 0);
    if (g.extra_frames > 0) --g.extra_frames;
    const bool keep = interacting || g.playing || ImGui::GetIO().WantTextInput || g.extra_frames > 0 || g.wheel_pending ||
                      (g.worker && !g.worker->idle()) || (g.has_doc && (g.thumbs.pending() || g.model_thumbs.pending() || g.crystal_pending || g.reflection_pending || g.fog_pending || g.volume_pending || g.motes_pending)) || g.env_thumbs.pending();
    if (keep) {
        SetTimer(g.hwnd, kFrameTimer, kFrameTimerMs, nullptr);
    } else {
        KillTimer(g.hwnd, kFrameTimer);
    }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (g.imgui_ready && ImGui::GetCurrentContext()) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return TRUE;
    }
    switch (msg) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            EndPaint(hwnd, &ps);
            if (g.in_frame) return 0;  // 入れ子にしない
            try {
                frame();
            } catch (...) {
                log_warn(L"[scene3d] エディタの描画で例外が発生しました");
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_SIZE:
            request_frame();
            return 0;
        case WM_TIMER:
            if (wparam == kFrameTimer) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_RBUTTONDOWN:
        case WM_LBUTTONDOWN:
        case WM_MBUTTONDOWN:
            // 本体の中にはめ込まれた窓でもキーボード (日本語入力を含む) を受け取れるように
            if (GetFocus() != hwnd) SetFocus(hwnd);
            request_frame();
            break;
        case WM_SYSCOMMAND:
            // 曲線の窓で Alt (グリッドに合わせる) を使うので、本体のメニューを開かない
            if ((wparam & 0xFFF0) == SC_KEYMENU && (g.curve_hovered || g.path_hovered)) return 0;
            // Alt+[ / Alt+] (出す範囲。M2-5) で本体のメニューを開かない・音を鳴らさない
            if ((wparam & 0xFFF0) == SC_KEYMENU && (lparam == '[' || lparam == ']')) return 0;
            break;
        case WM_MOUSEMOVE:
        case WM_MOUSEWHEEL:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
        case WM_MBUTTONUP:
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
            request_frame();
            if (wparam == VK_MENU && (g.curve_hovered || g.path_hovered)) return 0;  // 本体のメニューに Alt を渡さない
            break;
        case WM_CHAR:
        case WM_IME_COMPOSITION:
        case WM_IME_ENDCOMPOSITION:
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_MOUSELEAVE:
            request_frame();
            break;
        case WM_CONTEXTMENU: {
            // エディタの中の右クリックでは、どこでも本体の窓のメニューを出さない (12/14 ゆむさん)。
            // キーボードから (Shift+F10 など) は本体に渡す
            const POINT pt{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (pt.x == -1 && pt.y == -1) break;
            return 0;
        }
        case WM_GETDLGCODE:
            // 矢印キー・Tab・Enter も自分で受け取る (本体のダイアログ処理に取られないように)
            return DLGC_WANTALLKEYS | DLGC_WANTCHARS | DLGC_WANTARROWS | DLGC_WANTTAB;
        case WM_SHOWWINDOW:
            if (wparam) follow_focus(false, nullptr);
            break;
        case WM_APP_EVENT: {
            const auto type = static_cast<EVENT_TYPE>(wparam);
            if (type == EVENT_TYPE::CHANGE_FOCUS_OBJECT || type == EVENT_TYPE::UPDATE_OBJECT) {
                follow_focus(false, nullptr);
            } else if (type == EVENT_TYPE::CHANGE_EDIT_STATE) {
                refresh_focus();
                if (g.edit_state != EDIT_HANDLE::EDIT_STATE_EDIT) cancel_perf();  // 本体の描画と重なると正しく測れず、本体も遅くなる
                if (g.edit_state == EDIT_HANDLE::EDIT_STATE_EDIT && g.status.find(L"再生・出力中") != std::wstring::npos) {
                    g.status.clear();
                    if (g.has_doc) push_to_host(false);  // 止めたら、再生中に反映できなかった分を反映する
                }
                request_frame();
            }
            return 0;
        }
        case WM_APP_OPEN:
            follow_focus(true, reinterpret_cast<OBJECT_HANDLE>(lparam));
            return 0;
        case WM_APP_DEFERRED: {
            try {
                auto tasks = std::move(g.deferred);
                g.deferred.clear();
                for (auto& t : tasks) t();
                if (g.pending_commit) {
                    g.pending_commit = false;
                    g.request_shapes = true;
                    commit();
                } else if (g.live_push) {
                    push_to_host(true);
                }
                g.live_push = false;
            } catch (...) {
                log_warn(L"[scene3d] エディタの処理で例外が発生しました");
            }
            request_frame();
            return 0;
        }
        case WM_APP_RENDERED:
            if (g.has_doc) {
                const std::uint64_t before = g.look_version;
                const bool had = g.has_look;
                const std::uint64_t time_before = g.host_time_version;
                refresh_look();
                refresh_host_time();
                if (g.look_version != before || g.has_look != had || g.host_time_version != time_before) request_frame();
            }
            return 0;
        case WM_APP_SHAPES:
            g.view_dirty = true;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace

//---------------------------------------------------------------------
//	公開
//---------------------------------------------------------------------
void editor_create(HOST_APP_TABLE* host) {
    const HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpfnWndProc = window_proc;
    wc.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&wc)) {
        log_warn(L"[scene3d] エディタの窓のクラスを登録できません");
        return;
    }
    // 親を指定せずに WS_CHILD は作れないので WS_POPUP で作る (SDK サンプル WindowClient.cpp と同じ)
    g.hwnd = CreateWindowExW(0, kWindowClass, kWindowName, WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, 960, 600, nullptr,
                             nullptr, inst, nullptr);
    if (!g.hwnd) {
        log_warn(L"[scene3d] エディタの窓を作れません");
        return;
    }
    g.glyphs = std::make_unique<DWriteGlyphFactory>(state().dwrite.Get());
    const HWND hwnd = g.hwnd;
    g.worker = std::make_unique<ShapeWorker>(*g.glyphs, &state().shapes,
                                             [hwnd] { PostMessageW(hwnd, WM_APP_SHAPES, 0, 0); }, &height_images());
    host->register_window_client(kWindowName, g.hwnd);
}

void editor_on_event(EVENT_TYPE type) {
    if (g.hwnd) PostMessageW(g.hwnd, WM_APP_EVENT, static_cast<WPARAM>(type), 0);
}

void editor_open_object(OBJECT_HANDLE object) {
    if (g.hwnd) PostMessageW(g.hwnd, WM_APP_OPEN, 0, reinterpret_cast<LPARAM>(object));
}

void editor_notify_rendered(OBJECT_HANDLE) {
    // ダイアログの文字が変わったかもしれない (本体のスレッドから。窓のスレッドで調べる)
    if (g.hwnd) PostMessageW(g.hwnd, WM_APP_RENDERED, 0, 0);
}

void editor_shutdown() {
    g.worker.reset();  // 裏のスレッドを止める
    shutdown_perf();
    if (g.imgui_ready) {
        view_grid_gpu::shutdown();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        g.imgui_ready = false;
    }
    if (g.has_doc && g.object) SceneStore::instance().release(g.object);
    g.renderer.reset();
    g.thumbs.reset();
    g.env_thumbs.reset();
    g.model_thumbs.reset();
    g.texture_used.clear();
    g.textures.reset();
    g.view_blend.Reset();
    g.view_srv.Reset();
    g.view_tex.Reset();
    g.back_rtv.Reset();
    g.swap_chain.Reset();
    g.context.Reset();
    g.device.Reset();
    g.glyphs.reset();
}

}  // namespace scene3d::plugin
