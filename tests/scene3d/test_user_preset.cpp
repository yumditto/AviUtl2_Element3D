// ユーザーのプリセット (M1-8) のテスト
#include <doctest.h>

#include <string>
#include <utility>
#include <vector>

#include "scene3d/material_edit.hpp"
#include "scene3d/material_preset.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/user_preset.hpp"
#include "text3d/builtin_image.hpp"

using namespace scene3d;

namespace {

const auto kAll = [](const std::string&) { return true; };
const auto kNone = [](const std::string&) { return false; };

}  // namespace

TEST_CASE("ユーザーのプリセット: 保存して読むと全部の値が戻る") {
    for (const text3d::MaterialPreset p : listed_presets()) {
        CAPTURE(static_cast<int>(p));
        Material m = make_named_preset(p, "自分の質感");
        m.id = "m7";
        m.roughness = 0.37f;
        m.double_sided = true;
        const std::optional<Material> back = read_user_preset(write_user_preset(m, "C:\\work\\a.aup2", kAll), "ファイル名");
        REQUIRE(back);
        CHECK(back->id.empty());
        CHECK((back->name == "自分の質感"));
        // もう一度書いて同じ中身になる = 全部の値が戻った。内蔵の画像 (builtin:...) もそのまま
        const auto text = [](Material x) {
            Scene one;
            x.id = "m1";
            one.materials.push_back(std::move(x));
            return write_scene_compact(one);
        };
        CHECK((text(*back) == text(m)));
    }
}

TEST_CASE("ユーザーのプリセット: 画像は絶対パスで持ち、シーンに入れるとプロジェクトからの相対になる") {
    Material m;
    m.name = "木";
    m.texture(TextureKind::BaseColor).file = make_asset_path("C:\\work\\tex\\wood.png", "C:\\work\\a.aup2");
    m.texture(TextureKind::BaseColor).scale_x = 3.0f;
    REQUIRE((m.texture(TextureKind::BaseColor).file.path == "tex\\wood.png"));

    const std::optional<Material> back = read_user_preset(write_user_preset(m, "C:\\work\\a.aup2", kAll), "");
    REQUIRE(back);
    CHECK((back->texture(TextureKind::BaseColor).file.path == "C:\\work\\tex\\wood.png"));
    CHECK(back->texture(TextureKind::BaseColor).scale_x == 3.0f);

    const Material placed = place_user_preset(*back, "C:\\work\\b\\b.aup2");
    CHECK((placed.texture(TextureKind::BaseColor).file.path == "..\\tex\\wood.png"));
    CHECK((placed.texture(TextureKind::BaseColor).file.absolute == "C:\\work\\tex\\wood.png"));
    const Material unsaved = place_user_preset(*back, "");
    CHECK((unsaved.texture(TextureKind::BaseColor).file.path == "C:\\work\\tex\\wood.png"));
}

TEST_CASE("ユーザーのプリセット: プロジェクトを移したあとは、見つかった方の画像を使う") {
    Material m;
    m.texture(TextureKind::Normal).file = {"tex\\n.png", "C:\\old\\tex\\n.png"};
    const auto path = [&](const std::function<bool(const std::string&)>& exists) {
        return read_user_preset(write_user_preset(m, "D:\\new\\a.aup2", exists), "")->texture(TextureKind::Normal).file.path;
    };
    CHECK((path([](const std::string& p) { return p == "D:\\new\\tex\\n.png"; }) == "D:\\new\\tex\\n.png"));
    CHECK((path([](const std::string& p) { return p == "C:\\old\\tex\\n.png"; }) == "C:\\old\\tex\\n.png"));
    CHECK((path(kNone) == "D:\\new\\tex\\n.png"));
}

TEST_CASE("ユーザーのプリセット: 読めないファイルと名前の無い質感") {
    CHECK_FALSE(read_user_preset("", "a"));
    CHECK_FALSE(read_user_preset("ただの文字", "a"));
    CHECK_FALSE(read_user_preset(write_scene_compact(Scene{}), "a"));
    Material m;
    m.name.clear();
    const std::string text = write_user_preset(m, "", kAll);
    CHECK((read_user_preset(text, "金の板")->name == "金の板"));
    CHECK((read_user_preset(text, "")->name == "質感"));
}

TEST_CASE("ユーザーのプリセット: ファイルの名前は Windows で使えるものにする") {
    CHECK((preset_file_name("金") == "金.json"));
    CHECK((preset_file_name("金/赤:\"1\"") == "金_赤__1_.json"));
    CHECK((preset_file_name("  a. . ") == "a.json"));
    CHECK((preset_file_name("...") == "質感.json"));
    CHECK((preset_file_name("") == "質感.json"));
    CHECK((preset_file_name("con") == "_con.json"));
    CHECK((preset_file_name("COM1.x") == "_COM1.x.json"));
    CHECK((preset_file_name("COM10") == "COM10.json"));
    CHECK((preset_file_name("..\\..\\a") == ".._.._a.json"));
}

TEST_CASE("ユーザーのプリセット: 重ならない名前") {
    const std::vector<std::string> taken{"金", "金 2"};
    CHECK((unique_preset_name("金", taken, kNone) == "金 3"));
    CHECK((unique_preset_name(" 銀 ", taken, kNone) == "銀"));
    CHECK((unique_preset_name("", taken, kNone) == "質感"));
    // 名前は違うがファイルの名前が同じになるもの
    CHECK((unique_preset_name("a/b", taken, [](const std::string& f) { return f == "a_b.json"; }) == "a/b 2"));
    // 長い名前は文字の途中で切らず、番号も付けられる
    std::string longer;
    for (int i = 0; i < 100; ++i) longer += "金";
    const std::string cut = unique_preset_name(longer, {}, kNone);
    CHECK(cut.size() == 120);
    const std::vector<std::string> same{cut};
    const std::string second = unique_preset_name(longer, same, [&](const std::string& f) { return f == preset_file_name(cut); });
    CHECK((second == cut + " 2"));
    CHECK((preset_file_name(second) == second + ".json"));
}

TEST_CASE("ユーザーのプリセット: シーンに足す・枠の値にする") {
    Scene s;
    Material mine;
    mine.name = "自分の";
    mine.roughness = 0.21f;
    const std::string id = add_material(s, mine);
    REQUIRE(find_material(s, id));
    CHECK((find_material(s, id)->name == "自分の"));
    CHECK(find_material(s, id)->roughness == 0.21f);

    const std::string gold = add_material(s, "金", text3d::MaterialPreset::Gold);
    Object a;
    a.id = "o1";
    a.type = ObjectType::Extrude;
    a.materials.front = gold;
    s.objects.push_back(a);
    // この枠だけの質感: 値だけ変わる
    CHECK((set_slot_values(s, s.objects[0], kSlotFront, mine) == gold));
    CHECK(s.materials.size() == 2);
    CHECK((find_material(s, gold)->name == "金"));
    CHECK(find_material(s, gold)->roughness == 0.21f);
    CHECK_FALSE(find_material(s, gold)->preset);
    // 共有している質感: ほかの枠は変えず、新しい質感になる
    s.objects[0].materials.side = gold;
    mine.roughness = 0.9f;
    const std::string made = set_slot_values(s, s.objects[0], kSlotFront, mine);
    CHECK(made != gold);
    CHECK((s.objects[0].materials.front == made));
    CHECK((s.objects[0].materials.side == gold));
    CHECK(find_material(s, gold)->roughness == 0.21f);
    CHECK((find_material(s, made)->name == "自分の"));
    // 無い枠
    CHECK(set_slot_values(s, s.objects[0], kSlotBorder + 5, mine).empty());
    CHECK(s.materials.size() == 3);
}
