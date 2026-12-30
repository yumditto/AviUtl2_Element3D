// プリセットの参照先 (M2-71) のテスト: 設定の並びと、足した場所からファイルを探す索引
#include <doctest.h>

#include <string>
#include <vector>

#include "scene3d/asset_index.hpp"
#include "scene3d/asset_path.hpp"
#include "scene3d/editor_settings.hpp"
#include "scene3d/preset_places.hpp"
#include "scene3d/thumb_cache.hpp"
#include "temp_dir.hpp"

using namespace scene3d;
using scene3d::test::TempDir;

namespace {

PresetPlace folder(const char* path, int depth = kPlaceDepth) { return {path, true, true, depth}; }

std::string utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

}  // namespace

TEST_CASE("参照先: 足す・外す・並べ替え。同じ場所は 1 回だけ") {
    PresetPlaces p;
    const char* usual = "C:\\ProgramData\\aviutl2\\Plugin\\scene3d\\Material";
    CHECK(add_preset_place(p, folder("D:/素材/PBR/"), usual));
    CHECK(add_preset_place(p, folder("\\\\server\\share\\tex", 9), usual));
    CHECK(add_preset_place(p, {"E:\\木.json", false}, usual));
    CHECK_FALSE(add_preset_place(p, folder("d:\\素材\\pbr"), usual));
    CHECK_FALSE(add_preset_place(p, folder("c:\\programdata\\AviUtl2\\plugin\\scene3d\\material"), usual));
    CHECK_FALSE(add_preset_place(p, folder("tex"), usual));
    REQUIRE(p.added.size() == 3);
    CHECK((p.added[0].path == "D:\\素材\\PBR"));
    CHECK(p.added[1].depth == kMaxPlaceDepth);

    move_preset_place(p, 0, 2);
    CHECK((p.added[2].path == "D:\\素材\\PBR"));
    move_preset_place(p, 2, 1);
    CHECK((p.added[1].path == "D:\\素材\\PBR"));
    move_preset_place(p, 0, 5);
    REQUIRE(p.added.size() == 3);

    // 保存先を外したら、いつもの場所へ戻す
    p.save_to = p.added[1].path;
    REQUIRE(p.save_place());
    remove_preset_place(p, p.added[0].path);
    CHECK(p.save_place());
    remove_preset_place(p, p.save_to);
    CHECK(p.save_to.empty());
    CHECK_FALSE(p.save_place());
    CHECK(p.added.size() == 1);
}

TEST_CASE("参照先: 設定のファイルには、初めの値と違う所だけを書く") {
    EditorSettings now;
    CHECK((merge_editor_settings("", {}, now) == "{}\n"));

    PresetPlaces& m = now.places(PresetKind::Material);
    add_preset_place(m, folder("D:\\素材"), {});
    add_preset_place(m, {"E:\\木.json", false, false}, {});
    add_preset_place(m, folder("F:\\保存", 0), {});
    m.usual_on = false;
    m.save_to = "F:\\保存";
    const std::string text = merge_editor_settings(R"({"presets": {"particle": {"usual": false}}, "view": {"grid": false}})", {}, now);
    // 知らない種類 (新しい版のもの) と、ほかの項目は残す
    CHECK(text.find("\"particle\"") != std::string::npos);
    CHECK(text.find("\"grid\"") != std::string::npos);
    CHECK(text.find("\"model\"") == std::string::npos);
    const EditorSettingsFile read = read_editor_settings(text);
    CHECK_FALSE(read.broken);
    CHECK((read.values.presets == now.presets));

    // 初めに戻すと消える
    EditorSettings back = now;
    back.places(PresetKind::Material) = {};
    const std::string cleared = merge_editor_settings(text, now, back);
    CHECK(cleared.find("\"material\"") == std::string::npos);
    CHECK(cleared.find("\"particle\"") != std::string::npos);
}

TEST_CASE("参照先: 壊れた設定は、読める所だけを使う") {
    const EditorSettings s = read_editor_settings(R"({"presets": {"material": {"save_to": "X:\\無い", "places": [
        {"path": "D:\\a", "depth": 99}, {"path": ""}, 3, {"path": "D:\\A"}, {"path": "E:\\b.json", "file": true}]},
        "model": {"save_to": "E:\\b.svg", "places": [{"path": "E:\\b.svg", "file": true}]}, "environment": 5}})").values;
    const PresetPlaces& m = s.places(PresetKind::Material);
    REQUIRE(m.added.size() == 2);
    CHECK(m.added[0].depth == kMaxPlaceDepth);
    CHECK_FALSE(m.added[1].folder);
    CHECK(m.save_to.empty());                                // 参照先に無い場所へは保存しない
    CHECK(s.places(PresetKind::Model).save_to.empty());      // ファイルへは保存できない
    CHECK((s.places(PresetKind::Environment) == PresetPlaces{}));
}

TEST_CASE("索引: ファイル名と、上の 2 段のフォルダの名前が合うものを探す") {
    AssetIndex index;
    for (const char* p : {"E:\\素材\\木\\oak\\color.jpg", "E:\\素材\\石\\oak\\color.jpg", "E:\\素材\\木\\pine\\color.jpg", "E:\\oak\\normal.png",
                          "E:\\素材\\sky.hdr"}) {
        index.add(p);
    }
    const auto find = [&](const char* wanted) {
        std::vector<std::string> out;
        index.find(wanted, out);
        return out;
    };
    REQUIRE(find("D:\\tex\\木\\OAK\\Color.JPG").size() == 1);
    CHECK((find("D:\\tex\\木\\OAK\\Color.JPG")[0] == "E:\\素材\\木\\oak\\color.jpg"));
    CHECK(find("D:\\tex\\鉄\\oak\\color.jpg").empty());
    CHECK(find("D:\\oak\\color.jpg").size() == 2);        // 1 段しか無ければ 1 段で比べる
    CHECK(find("D:\\tex\\木\\oak\\normal.png").size() == 1);
    CHECK(find("D:\\sky.hdr").empty());                    // 名前だけでは決めない
    CHECK(find("sky.hdr").empty());
    CHECK(find("素材\\sky.hdr").size() == 1);              // プロジェクトからの相対
    CHECK(is_asset_file_name("a.HDR"));
    CHECK(is_asset_file_name("a.glb"));
    CHECK(is_asset_file_name("a.IES"));
    CHECK_FALSE(is_asset_file_name("a.txt"));
}

TEST_CASE("探す順: 参照先から見つけたファイルは最後に足す") {
    static std::vector<std::string> asked;
    set_asset_finder([](const std::vector<std::string>& candidates) {
        asked = candidates;
        return std::string("E:\\素材\\a.png");
    });
    const std::vector<std::string> c = asset_candidates({"tex\\a.png", "D:\\p\\tex\\a.png"}, "C:\\proj\\x.aup2");
    set_asset_finder(nullptr);
    REQUIRE(c.size() == 3);
    CHECK((c[0] == "C:\\proj\\tex\\a.png"));
    CHECK((c[2] == "E:\\素材\\a.png"));
    CHECK(asked.size() == 2);
    CHECK(asset_candidates({"tex\\a.png", "D:\\p\\tex\\a.png"}, "C:\\proj\\x.aup2").size() == 2);
}

TEST_CASE("小さな絵: 残した絵をそのまま読む。鍵が違う・壊れていれば読まない。上限を超えたら古い順に消す") {
    const TempDir t;
    const std::string dir = utf8(t.dir / std::filesystem::path(u8"絵"));
    text3d::Rgba8Image image{8, 4, {}};
    for (int i = 0; i < 8 * 4 * 4; ++i) image.pixels.push_back(static_cast<std::uint8_t>(i * 7));
    ThumbCache cache(dir);
    CHECK_FALSE(cache.load("a"));
    cache.store("a", image);
    const auto got = cache.load("a");
    REQUIRE(got);
    CHECK(got->width == 8);
    CHECK((got->pixels == image.pixels));
    CHECK_FALSE(cache.load("b"));
    CHECK_FALSE(ThumbCache().load("a"));

    // 途中で切れたファイル
    for (const auto& e : std::filesystem::directory_iterator(t.dir / std::filesystem::path(u8"絵"))) std::filesystem::resize_file(e.path(), 30);
    CHECK_FALSE(cache.load("a"));

    // 縮まない絵を、上限を超えるまで
    std::uint32_t seed = 1;
    text3d::Rgba8Image noise{32, 32, {}};
    for (int i = 0; i < 32 * 32 * 4; ++i) noise.pixels.push_back(static_cast<std::uint8_t>((seed = seed * 1664525u + 1013904223u) >> 24));
    const std::string small = utf8(t.dir / "small");
    ThumbCache limited(small, 20000);
    const auto old = std::filesystem::file_time_type::clock::now() - std::chrono::hours(100);
    for (int i = 0; i < 4; ++i) {
        limited.store(std::to_string(i), noise);
        for (const auto& e : std::filesystem::directory_iterator(t.dir / "small")) {
            if (e.last_write_time() > old + std::chrono::hours(50)) std::filesystem::last_write_time(e.path(), old + std::chrono::hours(i));
        }
    }
    CHECK(limited.load("3"));  // 使ったので新しくなる
    limited.store("4", noise);
    CHECK_FALSE(limited.load("0"));
    CHECK(limited.load("3"));
    CHECK(limited.load("4"));
}
