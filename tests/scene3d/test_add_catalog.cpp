#include <doctest.h>

#include <algorithm>
#include <set>
#include <string>
#include <string_view>

#include "scene3d/add_catalog.hpp"
#include "scene3d/object_edit.hpp"

using namespace scene3d;

namespace {

// 打った文字で見つかる物の名前 (よく合う順。「 / 」で区切る)
std::string names(std::string_view typed) {
    std::string out;
    for (const AddItem* i : search_add_items(SearchQuery(typed))) out += (out.empty() ? "" : " / ") + std::string(i->name);
    return out;
}

std::string first(std::string_view typed) {
    const auto found = search_add_items(SearchQuery(typed));
    return found.empty() ? "" : found.front()->id;
}

}  // namespace

TEST_CASE("文字をそろえる: ひらがな・カタカナ・全角・大文字の違いを無くす") {
    CHECK(fold_text("リッポウタイ") == "りっぽうたい");
    CHECK(fold_text("ｷｭｰﾌﾞ") == fold_text("キューブ"));
    CHECK(fold_text("ﾊﾟｲﾌﾟ") == "ぱいぷ");
    CHECK(fold_text("ＣＵＢＥ") == "cube");
    CHECK(fold_text("3D テキスト") == "3dてきすと");
    CHECK(fold_text("くり抜き・合体") == "くり抜き合体");
    CHECK(fold_text("ヴ") == fold_text("ｳﾞ"));
    CHECK(fold_text("ﾞ").empty());  // 濁点だけでも壊れない
    CHECK(fold_text("").empty());
}

TEST_CASE("検索: 空白で区切ると全部に合うもの。空なら全部") {
    const SearchText name("正面のライト"), kind("エリア", "めんこうげん area");
    CHECK(SearchQuery("").empty());
    CHECK(SearchQuery("　 ").empty());
    CHECK(SearchQuery("ライト area").match({&name, &kind}));
    CHECK_FALSE(SearchQuery("ライト spot").match({&name, &kind}));
    CHECK(SearchQuery("ライト").match({&name, nullptr}));  // 種類の無い物
    // 名前と同じ → 名前の始まり → 別名 → 途中 の順。後ろの相手ほど弱い
    const SearchText box("立方体", "りっぽうたい cube");
    CHECK(*SearchQuery("立方体").match({&box}) < *SearchQuery("立").match({&box}));
    CHECK(*SearchQuery("立").match({&box}) < *SearchQuery("cube").match({&box}));
    CHECK(*SearchQuery("cube").match({&box}) < *SearchQuery("方体").match({&box}));
    CHECK(*SearchQuery("方体").match({&box}) < *SearchQuery("cube").match({&name, &box}));
}

TEST_CASE("追加の表: 読み・カタカナ・英語の別名で見つかる") {
    for (const char* typed : {"りっぽうたい", "リッポウタイ", "りっぽう", "立方体", "cube", "CUBE", "ｷｭｰﾌﾞ", "はこ", "box"}) {
        CAPTURE(typed);
        CHECK(first(typed) == "box");
    }
    CHECK(first("ほうせき") == "gem");
    CHECK(first("gem") == "gem");
    CHECK(first("ダイヤ") == "gem");
    CHECK(first("すいしょう") == "quartz");
    CHECK(first("ドーナツ") == "torus");
    CHECK(first("ばね") == "helix");
    CHECK(first("star") == "extrude_star");
    CHECK(first("つぼ") == "revolve");
    CHECK(first("たいよう") == "light_directional");
    CHECK(first("けむり") == "smoke");
    CHECK(first("ほこり") == "dust");
    CHECK(first("yuki").empty());
    CHECK(first("ゆき") == "snow");
    CHECK(first("svg") == "model_file");
    CHECK(first("くりぬき") == "boolean");
    CHECK(first("くり抜き") == "boolean");
    CHECK(first("text") == "scene_text");  // いくつでも足せる方が先
    CHECK(names("てきすと") == "3Dテキスト / 3Dテキスト (ダイアログ)");
    CHECK(first("ダイアログ") == "text");
    // 分類の名前なら、その分類の全部 (表の順)
    CHECK(names("ライト") == "ディレクショナルライト / ポイントライト / スポットライト / エリアライト / 環境光");
    CHECK(names("押し出し") == "長方形 / 楕円 / 多角形 / 星 / ハート / パス");
    CHECK(names("ぬるぽ").empty());
    CHECK(search_add_items(SearchQuery("")).size() == add_items().size());
}

TEST_CASE("追加の表: 今ある種類が全部あり、名前と id が重ならない") {
    std::set<std::string> ids, texts;
    for (const AddItem& i : add_items()) {
        CAPTURE(i.id);
        CHECK(ids.insert(i.id).second);
        CHECK(texts.insert(i.name).second);
        CHECK(find_add_item(i.id) == &i);
        CHECK(&add_item(i.type, i.kind) == &i);
        CHECK(std::string_view(i.help).size() > 0);
        CHECK(first(i.name) == i.id);  // 自分の名前を打てば、最初に出る
        // カタカナ・漢字の名前には、ひらがなで見つかる別名がある (カタカナは自動)
        CHECK(!i.search.words.empty());
    }
    CHECK(find_add_item("nothing") == nullptr);
    const auto count = [](AddCategory c) {
        return std::count_if(add_items().begin(), add_items().end(), [&](const AddItem& i) { return i.category == c; });
    };
    CHECK(count(AddCategory::Shape) == kBasicShapeKindCount + kProfileKindCount + 3);  // 回転体・スイープ・螺旋
    CHECK(count(AddCategory::Text) == 2);  // シーンの文字とダイアログの文字
    CHECK(count(AddCategory::Model) == 1);  // 自作のプリセットは、この後に並べる
    CHECK(count(AddCategory::Light) == kLightTypeCount);
    CHECK(count(AddCategory::Camera) == 1);
    CHECK(count(AddCategory::Volume) == 2);
    CHECK(count(AddCategory::Motes) == 3);
    CHECK(count(AddCategory::Group) == 2);
    // 分類の順に並ぶ
    CHECK(std::is_sorted(add_items().begin(), add_items().end(), [](const AddItem& a, const AddItem& b) { return a.category < b.category; }));
}

TEST_CASE("一覧の検索: 名前と種類で合う") {
    Object o;
    o.type = ObjectType::Shape;
    o.shape.kind = BasicShapeKind::Gem;
    const auto hit = [&](std::string_view typed, std::string_view name) { return object_matches(SearchQuery(typed), o, name); };
    CHECK(hit("文字の下", "文字の下の石"));
    CHECK(hit("宝石", "文字の下の石"));
    CHECK(hit("ほうせき", "文字の下の石"));
    CHECK(hit("図形", "文字の下の石"));
    CHECK_FALSE(hit("ライト", "文字の下の石"));
    CHECK(hit("石 宝石", "文字の下の石"));
    o.type = ObjectType::Light;
    o.light.type = LightType::Area;
    CHECK(hit("ライト", "正面"));
    CHECK(hit("エリア", "正面"));
    CHECK_FALSE(hit("スポット", "正面"));
    o.type = ObjectType::Empty;
    CHECK(hit("グループ", "まとめ"));
    CHECK_FALSE(hit("くり抜き", "まとめ"));
    o.boolean = true;
    CHECK(hit("くり抜き", "まとめ"));
    o.type = ObjectType::Volume;
    CHECK(hit("けむり", "もや"));
    // 文字は 2 つに分かれる (M2-82)
    o.type = ObjectType::Text;
    o.id = "o1";
    CHECK(hit("てきすと", "大当り"));
    CHECK_FALSE(hit("ダイアログ", "大当り"));
    o.id = kTextObjectId;
    CHECK(hit("てきすと", "大当り"));
    CHECK(hit("ダイアログ", "大当り"));
}

TEST_CASE("最近足した物: 新しい順に 4 つまで。同じ物は前へ") {
    std::vector<std::string> recent;
    for (const char* id : {"box", "gem", "text", "camera", "snow"}) remember_added(recent, id);
    CHECK(recent == std::vector<std::string>{"snow", "camera", "text", "gem"});
    remember_added(recent, "text");
    CHECK(recent == std::vector<std::string>{"text", "snow", "camera", "gem"});
}
