#pragma once
// 3Dシーン core: オブジェクトとして追加できる物の表 (M2-65。docs/m3-ui.md の「PR 4」)
//
// 追加メニュー (分類・名前・説明・別名) と、一覧の「種類」での検索は、どちらもこの 1 つの表から作る。
// 足すとき: add_catalog.cpp の表に 1 行。新しい ObjectType なら、プラグインの add_item_later (足す関数) と object_icon (絵) にも足す
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "scene3d/text_search.hpp"

namespace scene3d {

// 追加メニューの左の列の順
enum class AddCategory { Shape, Text, Model, Light, Camera, Volume, Motes, Group };
inline constexpr int kAddCategoryCount = 8;
const char* add_category_label(AddCategory category);

struct AddItem {
    const char* id;        // 「最近」のファイルに書く名前。変えない
    AddCategory category;
    const char* heading;   // 分類の中の見出し (「立体」。無ければ空)
    const char* name;      // 画面の名前
    const char* help;
    ObjectType type;
    // type の中の種類: 図形・押し出し・ライト・煙と雲・浮遊物はその enum の番号、スイープ 1 = 螺旋、文字 1 = ダイアログの文字、
    // グループ (Empty) 1 = くり抜き・合体
    int kind;
    SearchText search;     // name と別名
};

// 表の全部 (分類の順。同じ見出しのものは続けて並ぶ)
std::span<const AddItem> add_items();
const AddItem* find_add_item(std::string_view id);
const AddItem& add_item(ObjectType type, int kind = 0);

// 検索 (名前・別名・分類)。よく合う順、同じなら表の順
std::vector<const AddItem*> search_add_items(const SearchQuery& query);
// 分類の名前と別名 (自作のプリセットなど、表に無い物を探すとき)
const SearchText& add_category_search(AddCategory category);

// オブジェクトの分類
AddCategory add_category_of(const Object& object);
// 種類の名前 (「円柱」「スポットライト」。種類を分けていない物は分類の名前「モデル」「煙・雲」)
const char* object_kind_label(const Object& object);
// 一覧の検索: オブジェクトの名前と種類。name: 一覧に出している名前
bool object_matches(const SearchQuery& query, const Object& object, std::string_view name);

// 最近足した物 (新しい順)。同じ物は 1 つにして、kRecentAddCount 個まで
inline constexpr std::size_t kRecentAddCount = 4;
void remember_added(std::vector<std::string>& recent, std::string id);

}  // namespace scene3d
