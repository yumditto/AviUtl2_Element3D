#pragma once
// 3Dシーン プラグイン: メディアオブジェクトとエディタで共有するもの
#include "aviutl2_sdk.hpp"

#include <dwrite_2.h>
#include <wrl/client.h>

#include <cstdint>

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

// 「シーンデータ」の中身 → シーン。空なら文字を置かないシーン (大きさ等は fallback)。
// 読めなければ error に理由を入れ、文字を置かないシーンを返す
Scene scene_from_item_data(const char* data, const Settings& fallback, std::string& error);

}  // namespace scene3d::plugin
