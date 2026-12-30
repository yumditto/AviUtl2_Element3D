// プレビューの背景の設定: 環境のタブ・視点の左上の「表示」・エディタの設定の「視点」の 3 か所で、同じ関数を使う (M2-66。docs/code-map.md)
//
// 値は 1 つ (g.settings.view.background)。プレビューだけのもので、シーンデータにも出力にも入れない。敷くのは view_backdrop.cpp
#include "editor_internal.hpp"

#include <algorithm>

#include "common.hpp"
#include "image_file.hpp"
#include "scene3d/asset_path.hpp"

namespace scene3d::plugin::editor {

namespace {

using Kind = PreviewBackgroundKind;

constexpr ui::Choice kKinds[] = {
    {"灰色", static_cast<int>(Kind::Gray)},   {"市松模様", static_cast<int>(Kind::Checker)},
    {"黒", static_cast<int>(Kind::Black)},    {"白", static_cast<int>(Kind::White)},
    {"グラデーション", static_cast<int>(Kind::Gradient)}, {"画像", static_cast<int>(Kind::Image)},
};
constexpr int kKindCount = static_cast<int>(std::size(kKinds));

int g_shown_frame = -10;                // 設定を最後に出したフレーム (画像の見本を出すため)
std::vector<std::uint32_t> g_recent_before;  // 「+」の窓を開いたときの、最近使った色 (窓の中で選び直す間、途中の色を残さない)

constexpr const char* kCovered = "環境の「背景に出す」がオンなので、隠れて見えません";
bool backdrop_covered() {
    const EnvironmentBackground& env = g.eval.environment.background;
    return g.has_doc && env.show && env.opacity >= 1.0f;
}

void choose_image_later() {
    later([] {
        std::vector<std::wstring> chosen;
        if (!choose_open_paths(g.hwnd, L"プレビューの背景の画像", text3d::win::kImageFileFilter, chosen)) return;
        PreviewBackground& b = g.settings.view.background;
        b.image = u8(chosen.front());
        b.kind = Kind::Image;
        g.backdrop.reload();  // 同じファイルを選び直したら、読み直す
        request_frame();
    });
}

// 見本の絵: 背景を敷き、大きな絵では視点の絵も重ねる
void draw_picture(ImDrawList* dl, Kind kind, ImVec2 mn, ImVec2 mx, bool large) {
    PreviewBackground b = g.settings.view.background;
    b.kind = kind;
    view_backdrop::draw(dl, mn, mx, mn, mx, b, &g.backdrop, ui::px(large ? ui::kBackdropCell : ui::kBackdropCellSmall));
    if (kind == Kind::Image && !g.backdrop.ready()) {
        ui::draw_icon(dl, ui::Icon::Picture, ImVec2((mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f), ui::px(large ? ui::kChoiceIcon : ui::kIconSize),
                      ui::color::text_weak);
        return;
    }
    if (large) draw_view_picture(dl, mn, mx);
}

void rgb_row(const char* label, const char* help, std::uint32_t* rgb, std::uint32_t initial) {
    const auto split = [](std::uint32_t c, float out[3]) {
        for (int i = 0; i < 3; ++i) out[i] = static_cast<float>((c >> (16 - i * 8)) & 0xFFu) / 255.0f;
    };
    float now[3], reset[3];
    split(*rgb, now);
    split(initial, reset);
    ui::prop_row(label, help);
    ImGui::PushID(label);
    if (ui::color_edit("##v", now, reset).changed) {
        std::uint32_t c = 0;
        for (const float v : now) c = c << 8 | static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
        *rgb = c;
    }
    ImGui::PopID();
}

void color_row(PreviewBackground& b, bool large) {
    if (large) ui::prop_row("好きな色", "その色で塗ります。「+」で選んだ色は、新しい順に 8 つ残ります");
    const std::vector<std::uint32_t> shown = b.recent_colors.empty() ? std::vector<std::uint32_t>{b.color} : b.recent_colors;
    const auto at = std::find(shown.begin(), shown.end(), b.color);
    const int selected = b.kind == Kind::Color && at != shown.end() ? static_cast<int>(at - shown.begin()) : -1;
    std::uint32_t made = b.color;
    const ui::Swatches s = ui::color_swatches("##colors", shown.data(), static_cast<int>(shown.size()), selected, &made);
    if (s.pressed >= 0) {
        b.kind = Kind::Color;
        b.color = shown[static_cast<std::size_t>(s.pressed)];
    }
    if (s.opened) g_recent_before = b.recent_colors;
    if (s.edit.changed) {
        b.kind = Kind::Color;
        b.color = made;
    }
    if (s.edit.finished) {
        b.recent_colors = g_recent_before;
        remember_color(b.recent_colors, b.color);
    }
}

void image_rows(PreviewBackground& b) {
    static constexpr const char* kFits[kImageFits] = {"収める", "覆う", "伸ばす"};
    ui::prop_row("ファイル", "出力の枠の中に敷く画像。枠の外は灰色のままです");
    AssetPath file;
    file.path = b.image;
    if (ui::button(asset_file_name(file).c_str(), "ほかの画像を選びます")) choose_image_later();
    if (!g.backdrop.error().empty()) ui::warn(("画像を読めません: " + g.backdrop.error()).c_str());
    ui::prop_row("合わせ方", "収める: 全部が枠に入る大きさ / 覆う: 枠を全部覆う大きさ (はみ出す分は切ります) / 伸ばす: 縦横を別々に枠へ合わせる");
    int fit = static_cast<int>(b.fit);
    if (ui::combo("##fit", &fit, kFits, kImageFits).changed) b.fit = static_cast<ImageFit>(fit);
}

const char* kind_name(const PreviewBackground& b) {
    if (b.kind == Kind::Color) return "好きな色";
    for (const ui::Choice& c : kKinds) {
        if (c.value == static_cast<int>(b.kind)) return c.name;
    }
    return "";
}

}  // namespace

void refresh_backdrop_image() {
    const PreviewBackground& b = g.settings.view.background;
    const bool needed = b.kind == Kind::Image || ImGui::GetFrameCount() - g_shown_frame <= 2;
    g.backdrop.want(needed ? b.image : std::string());
    if (g.backdrop.upload(g.device.Get())) g.extra_frames = std::max(g.extra_frames, 2);
    const bool failed = b.kind == Kind::Image && !g.backdrop.error().empty();
    set_trouble(Trouble::Backdrop, failed ? L"プレビューの背景の画像を読めません: " + from_utf8(g.backdrop.error()) : std::wstring());
}

void switch_backdrop() {
    PreviewBackground& b = g.settings.view.background;
    b.kind = next_background(b);
    if (backdrop_covered()) notify(L"プレビューの背景: " + from_utf8(kind_name(b)) + L" (" + from_utf8(kCovered) + L")");
}

void draw_backdrop_settings(BackdropPlace place) {
    static const PreviewBackground kInitial;
    PreviewBackground& b = g.settings.view.background;
    const bool large = place == BackdropPlace::Large;
    g_shown_frame = ImGui::GetFrameCount();
    const bool covered = backdrop_covered();
    ImGui::PushID("##preview_background");
    ui::caption("プレビューの背景", "プレビューだけ",
                with_keys("視点の、何も無い所に見えるもの。本体の絵・出力・映り込みには出ません。シーンには入らず、このエディタの設定に残ります<。{backdrop_switch} で次の背景に替わります>"));
    if (covered) ui::note(kCovered);
    ui::begin_disabled(covered);
    int kind = static_cast<int>(b.kind);
    if (ui::picture_grid("##kinds", &kind, kKinds, kKindCount, large ? 3 : kKindCount, large, [large](ImDrawList* dl, int i, ImVec2 mn, ImVec2 mx) {
            draw_picture(dl, static_cast<Kind>(kKinds[i].value), mn, mx, large);
        }).changed) {
        if (static_cast<Kind>(kind) == Kind::Image && (b.image.empty() || b.kind == Kind::Image)) {
            choose_image_later();  // 選び終わったら「画像」にする
        } else {
            b.kind = static_cast<Kind>(kind);
        }
    }
    if (!large) ui::note(kind_name(b));
    color_row(b, large);
    if (b.kind == Kind::Gradient) {
        rgb_row("上の色", "出力の枠の上の端の色", &b.gradient_top, kInitial.gradient_top);
        rgb_row("下の色", "出力の枠の下の端の色", &b.gradient_bottom, kInitial.gradient_bottom);
    }
    if (b.kind == Kind::Image) image_rows(b);
    ui::end_disabled();
    ImGui::PopID();
}

}  // namespace scene3d::plugin::editor
