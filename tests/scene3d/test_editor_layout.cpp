// エディタの画面の割り付け・覚えておく区画の状態・プレビューの品質のまとめ (M2-64)
#include <doctest.h>

#include <cmath>
#include <limits>
#include <string>

#include "scene3d/editor_layout.hpp"
#include "scene3d/preview_quality.hpp"

using namespace scene3d;

namespace {

// docs/UI_GUIDE.md の「大きさ」の表 (plugin の ui_theme.hpp と同じ値)
LayoutRules guide() {
    LayoutRules r;
    r.top_bar = 44.0f;
    r.tools = 48.0f;
    r.initial = {248.0f, 392.0f, 240.0f};
    r.min = {180.0f, 300.0f, 120.0f};
    r.max = {420.0f, 560.0f, 0.0f};
    r.bottom_max_ratio = 0.6f;
    r.bottom_anime = 360.0f;
    r.view_min_width = 320.0f;
    r.main_min_height = 236.0f;
    return r;
}

// 区画がすき間なく並び、窓からはみ出さない
void check_tiled(const EditorLayout& l, float w, float h) {
    CHECK(l.top_bar.w == doctest::Approx(w));
    CHECK(l.tools.y == doctest::Approx(l.top_bar.bottom()));
    CHECK(l.outliner.x == doctest::Approx(l.tools.right()));
    CHECK(l.view.x == doctest::Approx(l.outliner.right()));
    CHECK(l.inspector.x == doctest::Approx(l.view.right()));
    CHECK(l.inspector.right() == doctest::Approx(w));
    CHECK(l.bottom.y == doctest::Approx(l.view.bottom()));
    CHECK(l.bottom.bottom() == doctest::Approx(h));
    CHECK(l.bottom.w == doctest::Approx(w));
    for (const PanelRect& r : {l.top_bar, l.tools, l.outliner, l.view, l.inspector, l.bottom}) {
        CHECK(r.w >= 0.0f);
        CHECK(r.h >= 0.0f);
    }
}

}  // namespace

TEST_CASE("画面の割り付け: 広い窓では初めの大きさのまま") {
    const LayoutRules r = guide();
    for (const auto& [w, h] : {std::pair{1920.0f, 1080.0f}, {2560.0f, 1440.0f}, {1280.0f, 720.0f}}) {
        const EditorLayout l = layout_editor(w, h, r.initial, false, r);
        check_tiled(l, w, h);
        CHECK(l.top_bar.h == 44.0f);
        CHECK(l.tools.w == 48.0f);
        CHECK(l.outliner.w == 248.0f);
        CHECK(l.inspector.w == 392.0f);
        CHECK(l.bottom.h == 240.0f);
        CHECK_FALSE(l.outliner_hidden);
    }
}

TEST_CASE("画面の割り付け: 狭い窓では一覧、右の設定の順に縮め、視点を 320 残す") {
    const LayoutRules r = guide();
    // 48 + 248 + 320 + 392 = 1008 でちょうど
    EditorLayout l = layout_editor(1008.0f, 700.0f, r.initial, false, r);
    CHECK(l.outliner.w == 248.0f);
    CHECK(l.view.w == 320.0f);
    // 960: 一覧だけ縮む
    l = layout_editor(960.0f, 600.0f, r.initial, false, r);
    check_tiled(l, 960.0f, 600.0f);
    CHECK(l.outliner.w == 200.0f);
    CHECK(l.inspector.w == 392.0f);
    CHECK(l.view.w == 320.0f);
    // 900: 一覧は 180 まで、残りは右の設定
    l = layout_editor(900.0f, 600.0f, r.initial, false, r);
    CHECK(l.outliner.w == 180.0f);
    CHECK(l.inspector.w == 352.0f);
    CHECK(l.view.w == 320.0f);
    // 48 + 180 + 320 + 300 = 848 でぎりぎり
    l = layout_editor(848.0f, 600.0f, r.initial, false, r);
    CHECK_FALSE(l.outliner_hidden);
    CHECK(l.outliner.w == 180.0f);
    CHECK(l.inspector.w == 300.0f);
    // それより狭ければ一覧を隠し、右の設定は入る所まで戻す
    l = layout_editor(847.0f, 600.0f, r.initial, false, r);
    check_tiled(l, 847.0f, 600.0f);
    CHECK(l.outliner_hidden);
    CHECK(l.outliner.w == 0.0f);
    CHECK(l.inspector.w == 392.0f);
    CHECK(l.view.w >= 320.0f);
    CHECK(l.outliner_over.x == 48.0f);
    CHECK(l.outliner_over.w == 248.0f);
    // 960×600 の窓の 150% 表示 = 640×400。視点は 292 (実際の画素では 438)
    l = layout_editor(640.0f, 400.0f, r.initial, false, r);
    check_tiled(l, 640.0f, 400.0f);
    CHECK(l.outliner_hidden);
    CHECK(l.inspector.w == 300.0f);
    CHECK(l.view.w * 1.5f >= 320.0f);
}

TEST_CASE("画面の割り付け: 低い窓では下の区画を縮め、道具の列の高さを残す") {
    const LayoutRules r = guide();
    // 上限は窓の高さの 60%
    PanelSizes tall = r.initial;
    tall.bottom = 5000.0f;
    EditorLayout l = layout_editor(1920.0f, 1080.0f, tall, false, r);
    CHECK(l.bottom.h == doctest::Approx(648.0f));
    CHECK(l.limit.bottom == doctest::Approx(648.0f));
    // 1280×720 の 150% = 853×480: 480 - 44 - 236 = 200
    l = layout_editor(853.0f, 480.0f, r.initial, false, r);
    CHECK(l.bottom.h == doctest::Approx(200.0f));
    CHECK(l.tools.h == doctest::Approx(236.0f));
    // 960×600 の 150%: 下の区画は一番低い 120
    l = layout_editor(640.0f, 400.0f, r.initial, false, r);
    CHECK(l.bottom.h == doctest::Approx(120.0f));
    // とても小さい窓でも、はみ出さない・負にならない
    for (const auto& [w, h] : {std::pair{400.0f, 250.0f}, {200.0f, 120.0f}, {40.0f, 30.0f}, {1.0f, 1.0f}, {0.0f, 0.0f}}) {
        l = layout_editor(w, h, r.initial, false, r);
        check_tiled(l, std::max(w, 1.0f), std::max(h, 1.0f));
        CHECK(l.view.h >= l.bottom.h - 0.01f);
        l = layout_editor(w, h, r.initial, true, r);
        check_tiled(l, std::max(w, 1.0f), std::max(h, 1.0f));
    }
}

TEST_CASE("画面の割り付け: 視点を広げると、一覧・右の設定・下の区画が無くなる") {
    const LayoutRules r = guide();
    const EditorLayout l = layout_editor(1280.0f, 720.0f, r.initial, true, r);
    check_tiled(l, 1280.0f, 720.0f);
    CHECK(l.outliner.w == 0.0f);
    CHECK(l.inspector.w == 0.0f);
    CHECK(l.bottom.h == 0.0f);
    CHECK(l.view.w == 1280.0f - 48.0f);
    CHECK(l.view.h == 720.0f - 44.0f);
    // 狭い窓でも「幅が足りない」とは扱わない
    CHECK_FALSE(layout_editor(640.0f, 400.0f, r.initial, true, r).outliner_hidden);
}

TEST_CASE("画面の割り付け: 境目のドラッグの上限は、ほかの区画を縮めない所まで") {
    const LayoutRules r = guide();
    EditorLayout l = layout_editor(1280.0f, 720.0f, r.initial, false, r);
    CHECK(l.limit.outliner == 420.0f);
    CHECK(l.limit.inspector == 560.0f);
    l = layout_editor(1100.0f, 720.0f, r.initial, false, r);
    CHECK(l.limit.outliner == 1100.0f - 48.0f - 392.0f - 320.0f);
    CHECK(l.limit.inspector == 1100.0f - 48.0f - 248.0f - 320.0f);
    // 上限まで広げても、もう一方は動かない
    PanelSizes s = r.initial;
    s.inspector = l.limit.inspector;
    const EditorLayout wide = layout_editor(1100.0f, 720.0f, s, false, r);
    CHECK(wide.outliner.w == 248.0f);
    CHECK(wide.view.w == 320.0f);
}

TEST_CASE("画面の割り付け: 数でない大きさは初めの値") {
    const LayoutRules r = guide();
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    const EditorLayout l = layout_editor(1920.0f, 1080.0f, {nan, inf, nan}, false, r);
    CHECK(l.outliner.w == 248.0f);
    CHECK(l.inspector.w == 392.0f);
    CHECK(l.bottom.h == 240.0f);
}

TEST_CASE("上の帯: 作業の切り替えは真ん中。入らなければ寄せ、それでも入らなければメニュー") {
    TopBarLayout t = layout_top_bar(1280.0f, 80.0f, 330.0f, 240.0f, 120.0f, 8.0f);
    CHECK_FALSE(t.as_menu);
    CHECK(t.x == 520.0f);
    t = layout_top_bar(760.0f, 80.0f, 330.0f, 240.0f, 120.0f, 8.0f);  // 真ん中 260〜500 は右に当たる
    CHECK_FALSE(t.as_menu);
    CHECK(t.x == 760.0f - 330.0f - 8.0f - 240.0f);
    t = layout_top_bar(640.0f, 80.0f, 330.0f, 240.0f, 120.0f, 8.0f);
    CHECK(t.as_menu);
    CHECK(t.x == 640.0f - 330.0f - 8.0f - 120.0f);
    t = layout_top_bar(300.0f, 80.0f, 330.0f, 240.0f, 120.0f, 8.0f);  // とても狭い: 左のまとまりには重ねない
    CHECK(t.as_menu);
    CHECK(t.x == 88.0f);
}

TEST_CASE("道具の列: 高さに入りきらなければボタンを小さくする") {
    CHECK(tool_button_size(400.0f, 7, 4.0f, 32.0f, 32.0f, 24.0f) == 32.0f);
    const float s = tool_button_size(236.0f, 7, 4.0f, 32.0f, 32.0f, 24.0f);
    CHECK(s < 32.0f);
    CHECK(s * 7.0f + 4.0f * 6.0f + 32.0f <= doctest::Approx(236.0f));
    CHECK(tool_button_size(50.0f, 7, 4.0f, 32.0f, 32.0f, 24.0f) == 24.0f);
}

TEST_CASE("追加メニューの格子: 矢印で動く。見出しごとに行を改める") {
    // 4 列。見出し 1 = 8 個 (2 行)、見出し 2 = 9 個 (3 行、最後は 1 個)
    const int sections[] = {8, 9};
    const auto step = [&](int at, int dx, int dy) { return step_in_grid(sections, 4, at, dx, dy); };
    CHECK(step(0, 1, 0).at == 1);
    CHECK(step(1, -1, 0).at == 0);
    CHECK(step(3, 1, 0).at == 3);  // 行の右の端で止まる
    CHECK(step(2, 0, 1).at == 6);
    CHECK(step(6, 0, 1).at == 10);  // 次の見出しの 1 行目
    CHECK(step(10, 0, -1).at == 6);
    CHECK(step(14, 0, 1).at == 16);  // 短い行では、その行の最後
    CHECK(step(16, 0, -1).at == 12);
    // 端から出る
    CHECK(step(4, -1, 0).exit == GridExit::Left);
    CHECK(step(1, 0, -1).exit == GridExit::Up);
    CHECK(step(16, 0, 1).exit == GridExit::Down);
    CHECK(step(5, 0, 1).exit == GridExit::None);
    // 1 つも無いとき・範囲の外の番号でも壊れない
    CHECK(step_in_grid({}, 4, 3, 0, 1).exit == GridExit::Down);
    CHECK(step(99, 0, 0).at == 16);
}

TEST_CASE("覚えておく区画の状態: 初めの値") {
    const EditorArrangement a = initial_arrangement(guide());
    CHECK(a.workspace == Workspace::Layout);
    CHECK_FALSE(a.view_wide);
    CHECK(a.spaces[0].tab == BottomTab::Timeline);
    CHECK(a.spaces[1].tab == BottomTab::Materials);
    CHECK(a.spaces[2].tab == BottomTab::Timeline);
    CHECK(a.spaces[0].object_tab == ObjectTab::Place);
    CHECK(a.spaces[1].object_tab == ObjectTab::Material);
    CHECK(a.spaces[0].sizes.bottom == 240.0f);
    CHECK(a.spaces[2].sizes.bottom == 360.0f);
    CHECK(a.sections.empty());
}

TEST_CASE("覚えておく区画の状態: 書いて読むと同じ") {
    const LayoutRules r = guide();
    EditorArrangement a = initial_arrangement(r);
    a.workspace = Workspace::Anime;
    a.view_wide = true;
    a.now().sizes = {200.5f, 410.0f, 500.0f};
    a.now().tab = BottomTab::Models;
    a.now().object_tab = ObjectTab::Look;
    a.sections = {{"設定/影", false}, {"一覧/シーン", false}, {"設定/詳細##env", true}};
    a.recent_adds = {"gem", "preset:C:\\素材\\ロゴ.e3dpreset"};
    CHECK(read_arrangement(write_arrangement(a), r) == a);
}

TEST_CASE("覚えておく区画の状態: 右のタブが無い前のファイルは、右の設定をタブの列の分だけ広げて読む") {
    const LayoutRules r = guide();
    const EditorArrangement a = read_arrangement(
        R"({"workspaces": {"layout": {"inspector": 372}, "material": {"inspector": 555}, "anime": {"inspector": 372, "object_tab": "blur"}}})", r);
    CHECK(a.spaces[0].sizes.inspector == r.initial.inspector);
    CHECK(a.spaces[1].sizes.inspector == r.max.inspector);
    CHECK(a.spaces[2].sizes.inspector == 372.0f);  // もう広げた後
    CHECK(a.spaces[1].object_tab == ObjectTab::Material);  // 初めの値
}

TEST_CASE("覚えておく区画の状態: 壊れたファイル・分からない値") {
    const LayoutRules r = guide();
    const EditorArrangement initial = initial_arrangement(r);
    for (const char* text : {"", "{", "[1,2]", "null", "{\"workspace\": 3, \"workspaces\": 5, \"sections\": [1]}", "\xff\xfe"}) {
        CAPTURE(text);
        CHECK(read_arrangement(text, r) == initial);
    }
    const EditorArrangement a = read_arrangement(
        R"({"workspace": "simulation", "view_wide": "yes", "workspaces": {"layout": {"outliner": 9999, "inspector": -5, "bottom": "x",
            "bottom_tab": "particles", "object_tab": "deform"}, "material": {"object_tab": "text_anim"}, "later": {}},
            "sections": {"a": false, "b": 3},
            "recent_adds": ["box", 3, "text", "gem", "snow", "camera"], "later": 1})", r);
    CHECK(a.workspace == Workspace::Layout);
    CHECK_FALSE(a.view_wide);
    CHECK(a.spaces[0].sizes == PanelSizes{420.0f, 300.0f, 240.0f});
    CHECK(a.spaces[0].tab == BottomTab::Timeline);
    CHECK(a.spaces[0].object_tab == ObjectTab::Place);  // 知らない名前
    CHECK(a.spaces[1].object_tab == ObjectTab::TextAnim);
    CHECK(a.sections == std::map<std::string, bool>{{"a", false}});
    CHECK(a.recent_adds == std::vector<std::string>{"box", "text", "gem", "snow"});  // 4 つまで
}

TEST_CASE("プレビューの品質のまとめ: 標準は初めの値と同じ") {
    CHECK(preview_preset_of(RenderSettings{}.preview) == PreviewPreset::Standard);
    CHECK(preview_preset_of(RenderQuality{}) == PreviewPreset::Standard);
}

TEST_CASE("プレビューの品質のまとめ: 入れたまとめが分かり、1 つでも変えるとカスタム") {
    for (int i = 0; i < kPreviewPresetCount; ++i) {
        const auto preset = static_cast<PreviewPreset>(i);
        RenderQuality q;
        q.ssaa = 3;
        q.ray_passes = 64;
        q.dof_views = 91;
        apply_preview_preset(q, preset);
        CHECK(preview_preset_of(q) == preset);
        CHECK(q.ray_passes == 64);  // まとめに入らない値は残る
        CHECK(q.dof_views == 91);
        CHECK(q.ssaa == 1);
        const auto custom = [&](auto change) {
            RenderQuality v = q;
            change(v);
            CHECK_FALSE(preview_preset_of(v).has_value());
        };
        custom([](RenderQuality& v) { v.msaa = 1; });
        custom([](RenderQuality& v) { v.ssaa = 2; });
        custom([](RenderQuality& v) { v.crystal = CrystalQuality::High; });
        custom([](RenderQuality& v) { v.reflection = ReflectionQuality::High; });
        custom([](RenderQuality& v) { v.dof = DofQuality::High; });
    }
}
