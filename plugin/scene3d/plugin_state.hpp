#pragma once
// 3Dシーン プラグイン: メディアオブジェクトとエディタで共有するもの
#include "aviutl2_sdk.hpp"

#include <dwrite_2.h>
#include <wrl/client.h>

#include <array>
#include <chrono>
#include <cstdint>

#include "scene3d/animation.hpp"
#include "scene3d/host_camera.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"
#include "text_items.hpp"

namespace scene3d::plugin {

// メディアオブジェクトの設定項目の名前 (エディタからも読み書きする)
// シーン (カメラ・環境・効果など。文字以外) を 1 行の JSON で入れる見えない項目
inline constexpr wchar_t kItemSceneData[] = L"シーンデータ";
inline constexpr wchar_t kItemInternal[] = L"内部データ";

// 汎用データ項目「内部データ」の中身。エディタが revision を変えると、本体がこのオブジェクトを描き直す
struct InternalData {
    std::int32_t version = 1;
    std::uint32_t revision = 0;
    std::uint32_t flags = 0;  // kInternalFlag* (前は reserved[0]。古いデータでは 0)
    std::uint32_t reserved[5] = {};
};
// 置いた直後にカメラ制御の対象から外した印。M2-18 からは外さない (3D配置) ので付けないが、古いデータに残っている
inline constexpr std::uint32_t kInternalFlagDefaultsApplied = 1u;

struct PluginState {
    EDIT_HANDLE* edit = nullptr;
    Microsoft::WRL::ComPtr<IDWriteFactory2> dwrite;
    SharedShapeCache shapes{32};  // 本番の形 (エディタとメディアオブジェクトで共有)
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();  // プラグインが読み込まれた時間 (最初の絵までを測る)
};
PluginState& state();

// 開いているプロジェクトファイルのパス (UTF-8。まだ保存していなければ空)。外部ファイルの相対パスの基準。
// 本体がプロジェクトを読んだとき・保存するときに知らせる (register_project_load_handler / save_handler)
void set_project_file(const std::wstring& path);
std::string project_file();

// 本体の編集情報からシーンの基準の設定を作る (新しいシーン用)
Settings settings_from_edit_info(const EDIT_INFO& info);

// エディタへの知らせ (エディタの窓のスレッドへ渡す。メディアオブジェクトのボタンから呼ぶ)
void editor_open_object(OBJECT_HANDLE object);
// メディアオブジェクトが描き終えた (エディタは本体が読んだ版を知る)
void editor_notify_rendered(OBJECT_HANDLE object);

// メディアオブジェクトが最後に描いたダイアログの文字 (エディタが同じ文字を描くため)。
// version は中身が変わるたびに増える。values はそのときのダイアログの項目の値 (エディタで項目を見せる・変えるため)
void publish_text_look(OBJECT_HANDLE object, const TextLook& look, const TextItemValues& values);
bool find_text_look(OBJECT_HANDLE object, TextLook& out, std::uint64_t& version, TextItemValues* values = nullptr);
void forget_text_look(OBJECT_HANDLE object);

// 本体のカメラから作ったカメラ (エディタの「本体のカメラで見る」用。比べられるように数だけ持つ)
struct LinkedCamera {
    bool valid = false;
    float eye[3] = {};
    float target[3] = {};
    float fov = 40.0f;
    float roll = 0.0f;
    bool operator==(const LinkedCamera&) const = default;
};
LinkedCamera linked_camera_from(const Camera& c);
void apply_linked_camera(const LinkedCamera& l, Camera& c);

// ダイアログ「3D配置」: 本体の 3D 空間に置くか (M2-18)
enum class HostPlacement { Auto = 0, On = 1, Off = 2 };  // 自動 = カメラ制御が効いているときだけ

// メディアオブジェクトが最後に描いた時間 (エディタが本体のカーソルに合わせるため)
inline constexpr std::size_t kControlCount = 4;
struct ObjectTime {
    double scene_time = 0.0;   // シーン時間 (秒)
    double object_time = 0.0;  // オブジェクトの先頭からの秒
    double object_total = 0.0; // オブジェクトの長さ (秒)。エディタがダイアログの文字アニメ・シャインを自分の時間で動かすのに使う
    std::array<float, kControlCount> controls{};  // 本体の「コントロール1〜4」の値
    TimeMode mode = TimeMode::Elapsed;
    double offset = 0.0;         // 開始のずらし (秒)
    double speed = 100.0;        // 速さ (%)
    double fps = 60.0;           // 本体のシーンのフレームレート
    int frame_start = 0;         // 本体のシーン基準の、オブジェクトの開始・終了フレーム
    int frame_end = 0;
    int layer = 0;
    // 本体のカメラ制御との連携
    bool link_camera = false;    // ダイアログ「本体のカメラに合わせる」
    HostPlacement placement = HostPlacement::Auto;  // ダイアログ「3D配置」(M2-18)
    bool host_space = false;     // 本体の 3D 空間に置いて描いた
    bool controlled = false;     // 本体のカメラ制御が効いている
    int camera_mode = 0;         // 本体のカメラ制御の状態 (CAMERA_MODE: 0 = 対象外 / 1 = 対象 / 2 = 対象・編集用の視点)
    LinkedCamera host_camera;    // 本体のカメラで描いたとき、そのカメラ
    bool operator==(const ObjectTime&) const = default;
};
void publish_object_time(OBJECT_HANDLE object, const ObjectTime& time);
bool find_object_time(OBJECT_HANDLE object, ObjectTime& out, std::uint64_t& version);

// 本体のカメラ (カメラ制御に付けたカメラ効果スクリプト「3Dシーンのカメラ」が、描くたびに知らせる)。
// 同じ描画 (scene_id と rendering_id が同じ) の中で、カメラ制御の後に 3Dシーンのオブジェクトが読む
inline constexpr wchar_t kScriptModuleName[] = L"scene3d";
void publish_host_camera(int scene_id, std::int64_t rendering_id, const HostCamera& camera);
bool find_host_camera(int scene_id, std::int64_t rendering_id, HostCamera& out);
// スクリプトから一度でも知らせが来たか (来ていなければ、スクリプトを付けていない)
bool host_camera_script_seen();

// 「シーンデータ」の中身 → シーン。空なら文字を置かないシーン (大きさ等は fallback)。
// 読めなければ error に理由を入れ、文字を置かないシーンを返す
Scene scene_from_item_data(const char* data, const Settings& fallback, std::string& error);

}  // namespace scene3d::plugin
