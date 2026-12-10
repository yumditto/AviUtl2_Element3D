#pragma once
// 3Dシーン プラグイン: メディアオブジェクトとエディタで共有するもの
#include "aviutl2_sdk.hpp"

#include <dwrite_2.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>

#include "scene3d/animation.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "scene3d/text_look.hpp"

namespace scene3d::plugin {

// メディアオブジェクトの設定項目の名前 (エディタからも読み書きする)
// シーン (カメラ・環境・効果など。文字以外) を 1 行の JSON で入れる見えない項目
inline constexpr wchar_t kItemSceneData[] = L"シーンデータ";
inline constexpr wchar_t kItemInternal[] = L"内部データ";

// 汎用データ項目「内部データ」の中身。エディタが revision を変えると、本体がこのオブジェクトを描き直す
struct InternalData {
    std::int32_t version = 1;
    std::uint32_t revision = 0;
    std::uint32_t reserved[6] = {};
};

struct PluginState {
    EDIT_HANDLE* edit = nullptr;
    Microsoft::WRL::ComPtr<IDWriteFactory2> dwrite;
    SharedShapeCache shapes{32};  // 本番の形 (エディタとメディアオブジェクトで共有)
};
PluginState& state();

// 本体の編集情報からシーンの基準の設定を作る (新しいシーン用)
Settings settings_from_edit_info(const EDIT_INFO& info);

// エディタへの知らせ (エディタの窓のスレッドへ渡す。メディアオブジェクトのボタンから呼ぶ)
void editor_open_object(OBJECT_HANDLE object);
// メディアオブジェクトが描き終えた (エディタは本体が読んだ版を知る)
void editor_notify_rendered(OBJECT_HANDLE object);

// メディアオブジェクトが最後に描いたダイアログの文字 (エディタが同じ文字を描くため)。
// version は中身が変わるたびに増える
void publish_text_look(OBJECT_HANDLE object, const TextLook& look);
bool find_text_look(OBJECT_HANDLE object, TextLook& out, std::uint64_t& version);
void forget_text_look(OBJECT_HANDLE object);

// メディアオブジェクトが最後に描いた時間 (エディタが本体のカーソルに合わせるため)
inline constexpr std::size_t kControlCount = 4;
struct ObjectTime {
    double scene_time = 0.0;   // シーン時間 (秒)
    double object_time = 0.0;  // オブジェクトの先頭からの秒
    std::array<float, kControlCount> controls{};  // 本体の「コントロール1〜4」の値
    TimeMode mode = TimeMode::Elapsed;
    double offset = 0.0;         // 開始のずらし (秒)
    double speed = 100.0;        // 速さ (%)
    double fps = 60.0;           // 本体のシーンのフレームレート
    int frame_start = 0;         // 本体のシーン基準の、オブジェクトの開始・終了フレーム
    int frame_end = 0;
    int layer = 0;
    bool operator==(const ObjectTime&) const = default;
};
void publish_object_time(OBJECT_HANDLE object, const ObjectTime& time);
bool find_object_time(OBJECT_HANDLE object, ObjectTime& out, std::uint64_t& version);

// 「シーンデータ」の中身 → シーン。空なら文字を置かないシーン (大きさ等は fallback)。
// 読めなければ error に理由を入れ、文字を置かないシーンを返す
Scene scene_from_item_data(const char* data, const Settings& fallback, std::string& error);

}  // namespace scene3d::plugin
