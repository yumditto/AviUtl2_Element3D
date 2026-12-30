// プリセットの参照先を裏で読む (M2-71) のテスト
#include <doctest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#include "scene3d/material_edit.hpp"
#include "scene3d/preset_groups.hpp"
#include "scene3d/preset_reader.hpp"
#include "scene3d/user_preset.hpp"
#include "temp_dir.hpp"

using namespace scene3d;
using scene3d::test::TempDir;
using State = PlaceContents::State;

namespace {

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

// 参照先のパスの形 (\ 区切り)
std::string at(const TempDir& t, const char* name) { return normalize_path(utf8(t.dir / std::filesystem::path(reinterpret_cast<const char8_t*>(name)))); }

PresetSource folder(PresetKind kind, std::string path, int depth = 2) { return {kind, std::move(path), true, depth, false, {}}; }

PlaceContents read_now(const PresetSource& s, const PlaceContents* before = nullptr) {
    return read_place(s, before, [](const PlaceContents&) { return true; });
}

std::vector<std::string> names(const PlaceContents& c) {
    std::vector<std::string> out;
    for (const PresetItemPtr& p : c.items) out.push_back(p->name());
    return out;
}
using Names = std::vector<std::string>;

void save_material(const std::string& folder, const std::string& name, const std::string& image = {}) {
    Material m;
    m.id = "m1";
    m.name = name;
    if (!image.empty()) m.texture(TextureKind::BaseColor).file = make_asset_path(image, "");
    Scene s;
    s.materials.push_back(m);
    REQUIRE(save_stored_preset(folder, PresetKind::Material, name, s, "").ok());
}

bool wait(const PresetReader& r) { return r.wait(std::chrono::steady_clock::now() + std::chrono::seconds(20)); }

}  // namespace

TEST_CASE("参照先を読む: 質感は、保存したプリセット・1 ファイルのプリセット・PBR セット") {
    const TempDir t;
    const std::string image = t.write("元/木.png", "x");
    save_material(utf8(t.dir / "mat"), "金", image);
    save_material(utf8(t.dir / "mat" / "まとめ"), "銀");
    Material old;
    old.name = "前の版";
    t.write("mat/old.json", write_user_preset(old, "", [](const std::string&) { return false; }));
    t.write("mat/関係ない.json", "{\"a\": 1}");
    t.write("mat/読めない.json", "{");
    t.write("mat/Wood049/Wood049_2K_Color.jpg", "c");
    t.write("mat/Wood049/Wood049_2K_Roughness.jpg", "r");
    t.write("mat/Wood049/説明.txt", "");
    t.write("mat/a/b/c/Stone_Color.jpg", "c");
    t.write("mat/$RECYCLE.BIN/Trash_Color.jpg", "c");

    const PlaceContents c = read_now(folder(PresetKind::Material, at(t, "mat")));
    CHECK(c.state == State::Ready);
    CHECK((names(c) == Names{"前の版", "金", "銀", "Wood049"}));
    CHECK(c.found == 4);
    CHECK(c.unreadable.empty());  // 足した場所の関係の無いファイルは黙って飛ばす
    CHECK((c.items[0]->type == PresetItem::Type::Single));
    CHECK((c.items[1]->type == PresetItem::Type::Stored));
    CHECK(c.items[1]->material().id.empty());
    CHECK(is_absolute_path(c.items[1]->material().texture(TextureKind::BaseColor).file.path));
    const PresetItem& pbr = *c.items[3];
    CHECK((pbr.type == PresetItem::Type::PbrSet));
    CHECK((pbr.key() == at(t, "mat/Wood049/Wood049")));
    CHECK((pbr.material().texture(TextureKind::Roughness).file.path == at(t, "mat/Wood049/Wood049_2K_Roughness.jpg")));
    CHECK(pbr.material().metallic == 0.0f);

    // プリセットの中の画像も索引に入る
    REQUIRE(c.files);
    std::vector<std::string> found;
    c.files->find("D:\\x\\金\\files\\木.png", found);
    CHECK(found.size() == 1);

    // 見る深さ
    CHECK(read_now(folder(PresetKind::Material, at(t, "mat"), 0)).items.size() == 1);
    CHECK(read_now(folder(PresetKind::Material, at(t, "mat"), 3)).items.size() == 5);
    // プリセットのフォルダそのものを足したとき
    CHECK((names(read_now(folder(PresetKind::Material, at(t, "mat/金"), 0))) == Names{"金"}));

    // いつもの場所は、読めないものを知らせ、無くても「見つからない」にしない
    PresetSource usual = folder(PresetKind::Material, at(t, "mat"), 1);
    usual.usual = true;
    CHECK(read_now(usual).unreadable.size() == 2);
    usual.path = at(t, "無い");
    usual.single_folders = {at(t, "mat")};
    CHECK(read_now(usual).state == State::Ready);
    CHECK((names(read_now(usual)) == Names{"前の版"}));
    CHECK(read_now(folder(PresetKind::Material, at(t, "無い"))).state == State::Missing);
}

TEST_CASE("参照先を読む: モデル・環境マップと、1 つのファイル") {
    const TempDir t;
    t.write("d/b.glb", "x");
    t.write("d/a.OBJ", "x");
    t.write("d/tex.png", "x");
    t.write("d/sub/sky.hdr", "x");
    t.write("d/sub/Wood_Color.png", "x");
    t.write("d/sub/Wood_Normal.png", "x");
    CHECK((names(read_now(folder(PresetKind::Model, at(t, "d")))) == Names{"a.OBJ", "b.glb"}));
    CHECK((names(read_now(folder(PresetKind::Environment, at(t, "d")))) == Names{"Wood_Color.png", "Wood_Normal.png", "sky.hdr", "tex.png"}));

    const auto file = [&](PresetKind kind, const char* path) { return read_now({kind, at(t, path), false, 0, false, {}}); };
    CHECK((names(file(PresetKind::Model, "d/b.glb")) == Names{"b.glb"}));
    CHECK((names(file(PresetKind::Material, "d/sub/Wood_Normal.png")) == Names{"Wood"}));
    // セットの名前でない画像は、その 1 枚を基本色に
    const PlaceContents one = file(PresetKind::Material, "d/tex.png");
    REQUIRE((names(one) == Names{"tex"}));
    CHECK((one.items[0]->material().texture(TextureKind::BaseColor).file.path == at(t, "d/tex.png")));
    CHECK(file(PresetKind::Model, "d/無い.glb").state == State::Missing);

    CHECK(is_preset_file_name(PresetKind::Material, "D:\\a\\preset.json"));
    CHECK(is_preset_file_name(PresetKind::Material, "D:\\a\\a.png"));
    CHECK_FALSE(is_preset_file_name(PresetKind::Material, "D:\\a\\a.glb"));
    CHECK(is_preset_file_name(PresetKind::Model, "a.svg"));
    CHECK_FALSE(is_preset_file_name(PresetKind::Model, "a.json"));
    CHECK(is_preset_file_name(PresetKind::Environment, "a.exr"));
}

TEST_CASE("参照先を読む: 上限を超えた分は、数だけを数える") {
    const TempDir t;
    std::filesystem::create_directories(t.dir / "many");
    for (std::size_t i = 0; i < kMaxPresetItems + 20; ++i) std::ofstream(t.dir / "many" / (std::to_string(i) + ".svg"));
    const PlaceContents c = read_now(folder(PresetKind::Model, at(t, "many")));
    CHECK(c.items.size() == kMaxPresetItems);
    CHECK(c.found == kMaxPresetItems + 20);
}

TEST_CASE("参照先を読む: 変わっていないプリセットは読み直さない") {
    const TempDir t;
    save_material(utf8(t.dir / "mat"), "金");
    save_material(utf8(t.dir / "mat"), "銀");
    const PresetSource s = folder(PresetKind::Material, at(t, "mat"));
    const PlaceContents first = read_now(s);
    REQUIRE(first.items.size() == 2);
    REQUIRE(rename_stored_preset(first.items[1]->key(), PresetKind::Material, "とても長い名前の白金"));
    const PlaceContents again = read_now(s, &first);
    REQUIRE((names(again) == Names{"とても長い名前の白金", "金"}));
    CHECK(again.items[1] == first.items[0]);
    // 途中でやめる
    CHECK(read_place(s, nullptr, [](const PlaceContents&) { return false; }).state == State::Unread);
}

TEST_CASE("PresetReader: 裏で読み、無くなった場所は「見つからない」、戻ったら一覧に戻る") {
    const TempDir t;
    t.write("a/x.svg", "");
    t.write("b/y.svg", "");
    PresetReader r;
    std::atomic<int> changes{0};
    r.on_change([&] { ++changes; });
    r.set_sources({folder(PresetKind::Model, at(t, "a")), folder(PresetKind::Model, at(t, "b")), folder(PresetKind::Environment, at(t, "a"))});
    REQUIRE(r.contents(PresetKind::Model, at(t, "a")));
    CHECK(r.contents(PresetKind::Model, at(t, "a"))->state == State::Unread);
    CHECK(r.contents(PresetKind::Material, at(t, "a")) == nullptr);
    CHECK(wait(r));

    r.read(PresetKind::Model);
    REQUIRE(wait(r));
    CHECK(changes > 0);
    CHECK((names(*r.contents(PresetKind::Model, at(t, "a"))) == Names{"x.svg"}));
    CHECK(r.contents(PresetKind::Environment, at(t, "a"))->state == State::Unread);
    CHECK(r.find_files("Z:\\b\\y.svg").size() == 1);

    // 足したファイルは、読み直すと出る。深さを変えただけの場所は、前の結果を出したまま読み直しを待つ
    t.write("a/z.svg", "");
    r.set_sources({folder(PresetKind::Model, at(t, "a"), 1), folder(PresetKind::Model, at(t, "b"))});
    CHECK(r.contents(PresetKind::Model, at(t, "a"))->state == State::Unread);
    CHECK(r.contents(PresetKind::Model, at(t, "a"))->items.size() == 1);
    CHECK(r.contents(PresetKind::Model, at(t, "b"))->state == State::Ready);
    CHECK(r.contents(PresetKind::Environment, at(t, "a")) == nullptr);
    r.read(PresetKind::Model);
    REQUIRE(wait(r));
    CHECK(r.contents(PresetKind::Model, at(t, "a"))->items.size() == 2);

    std::filesystem::rename(t.dir / "b", t.dir / "c");
    const auto until = [&](State want) {
        for (int i = 0; i < 400; ++i) {
            r.check(PresetKind::Model);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (r.contents(PresetKind::Model, at(t, "b"))->state == want) return true;
        }
        return false;
    };
    CHECK(until(State::Missing));
    CHECK(r.contents(PresetKind::Model, at(t, "b"))->items.empty());
    CHECK(r.find_files("Z:\\b\\y.svg").empty());
    std::filesystem::rename(t.dir / "c", t.dir / "b");
    CHECK(until(State::Ready));
    CHECK(r.contents(PresetKind::Model, at(t, "b"))->items.size() == 1);
}

TEST_CASE("一覧にまとめる: 重なりは先の参照先に、保存先の中の物は保存先に。検索と絞り込み") {
    const TempDir t;
    save_material(utf8(t.dir / "usual"), "いつもの");
    save_material(utf8(t.dir / "big" / "mine"), "保存した物");
    t.write("big/Wood/Wood_Color.jpg", "c");
    t.write("big/Wood/Wood_Normal.jpg", "n");
    t.write("big/Stone/Stone_Color.jpg", "c");
    const UsualPlace usual{at(t, "usual"), {}};
    PresetPlaces places;
    REQUIRE(add_preset_place(places, {at(t, "big")}, usual.path));
    REQUIRE(add_preset_place(places, {at(t, "big/Wood")}, usual.path));
    REQUIRE(add_preset_place(places, {at(t, "big/mine"), true, true, 0}, usual.path));
    PresetReader r;
    const auto read = [&] {
        r.set_sources(preset_sources(PresetKind::Material, places, usual));
        r.read(PresetKind::Material);
        REQUIRE(wait(r));
        return group_presets(PresetKind::Material, places, usual, r);
    };
    const auto names_of = [](const PresetGroup& g) {
        Names out;
        for (const PresetItemPtr& p : g.items) out.push_back(p->name());
        return out;
    };
    PresetGroups all = read();
    REQUIRE(all.list.size() == 4);
    CHECK((all.list[0].name == kUsualPlaceName));
    CHECK(all.list[0].save);
    CHECK((names_of(all.list[1]) == Names{"保存した物", "Stone", "Wood"}));
    CHECK(all.list[2].items.empty());
    CHECK(all.list[3].items.empty());  // 深さ 0 なので、中のプリセットは見ない
    CHECK(all.shown == 4);
    CHECK(all.found == 4);

    places.save_to = at(t, "big/mine");
    all = read();
    CHECK_FALSE(all.list[0].save);
    CHECK((names_of(all.list[1]) == Names{"Stone", "Wood"}));
    CHECK(all.list[3].save);
    CHECK((names_of(all.list[3]) == Names{"保存した物"}));  // 保存先は 1 段は見る
    const std::string key = all.list[3].items[0]->key();
    REQUIRE(all.find(key));
    CHECK(all.group_of(key) == &all.list[3]);
    CHECK_FALSE(all.find("D:\\無い"));

    // 検索 (フォルダの名前でも) と、参照先での絞り込み
    PresetGroups hit = filter_presets(all, SearchQuery("wood"), {});
    REQUIRE(hit.list.size() == 1);
    CHECK((names_of(hit.list[0]) == Names{"Wood"}));
    hit = filter_presets(all, SearchQuery(""), at(t, "big/mine"));
    REQUIRE(hit.list.size() == 1);
    CHECK(hit.shown == 1);

    // 名前を変えた・消した・保存した後は、読み直さずに見せる
    r.replace(PresetKind::Material, places.save_to, key, renamed_item(*all.list[3].items[0], "あたらしい"));
    all = group_presets(PresetKind::Material, places, usual, r);
    CHECK((names_of(all.list[3]) == Names{"あたらしい"}));
    CHECK((all.list[3].items[0]->material().name == "あたらしい"));
    CHECK_FALSE(filter_presets(all, SearchQuery("あたら"), {}).list.empty());
    r.replace(PresetKind::Material, places.save_to, {}, read_preset_item(PresetKind::Material, all.list[0].items[0]->key()));
    all = group_presets(PresetKind::Material, places, usual, r);
    CHECK((names_of(all.list[3]) == Names{"あたらしい", "いつもの"}));
    CHECK(all.list[0].items.empty());
    r.replace(PresetKind::Material, places.save_to, key, nullptr);
    CHECK(r.contents(PresetKind::Material, places.save_to)->items.size() == 1);
    CHECK(r.contents(PresetKind::Material, places.save_to)->found == 1);

    // オフの場所は読まない
    places.usual_on = false;
    places.added[0].on = false;
    all = read();
    REQUIRE(all.list.size() == 2);
    CHECK((names_of(all.list[0]) == Names{"Wood"}));
    CHECK((place_name("D:\\") == "D:\\"));
}

namespace {
// つながらない場所の代わり: 1 本のスレッドを、やめさせるまで止める
std::atomic<bool> g_stuck{false}, g_interrupted{false};
std::string stuck_write_error(const std::string& folder) {
    if (folder.find("stuck") == std::string::npos) return "書けません";
    g_stuck = true;
    while (!g_interrupted) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return {};
}
struct HooksGuard {
    HooksGuard() {
        g_stuck = g_interrupted = false;
        set_io_hooks({[]() -> void* { return &g_stuck; }, [](void*) { g_interrupted = true; }, nullptr, stuck_write_error});
    }
    HooksGuard(const HooksGuard&) = delete;
    HooksGuard& operator=(const HooksGuard&) = delete;
    ~HooksGuard() { set_io_hooks({}); }
};
}  // namespace

TEST_CASE("PresetReader: 応答の無い場所があっても待たせない。終わるときは、待っている読み書きをやめさせる") {
    const TempDir t;
    t.write("stuck/x.svg", "");
    const HooksGuard hooks;
    PresetReader r;
    r.set_sources({folder(PresetKind::Model, at(t, "stuck"))});
    r.read(PresetKind::Model);
    CHECK_FALSE(r.wait(std::chrono::steady_clock::now() + std::chrono::milliseconds(50)));
    CHECK(r.contents(PresetKind::Model, at(t, "stuck"))->state == State::Reading);
    r.set_sources({});  // 外しても待たない
    CHECK(wait(r));
    while (!g_stuck) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    r.stop();
    CHECK(g_interrupted);
    // 止めた後も、また使える
    t.write("ok/x.svg", "");
    r.set_sources({folder(PresetKind::Model, at(t, "ok"))});
    r.read(PresetKind::Model);
    REQUIRE(wait(r));
    CHECK((r.contents(PresetKind::Model, at(t, "ok"))->write_error == "書けません"));
}
