#include "ui_theme.hpp"

#include <windows.h>

#include <initializer_list>
#include <string>

#include "common.hpp"

namespace scene3d::plugin::ui {

namespace {

Fonts g_fonts;

// 書体のファイル。bold が無ければ見出しも本文と同じ書体。index = .ttc の中の番号
struct FontFiles {
    const wchar_t* regular;
    const wchar_t* bold;
    int index;
};

// 読みやすい順。BIZ UDPゴシックは BIZ-UDGothic*.ttc の 2 番目 (1 番目は等幅の BIZ UDゴシック) と仮定
constexpr FontFiles kFontFiles[] = {
    {L"NotoSansJP-Regular.ttf", L"NotoSansJP-Bold.ttf", 0},
    {L"NotoSansJP-Regular.otf", L"NotoSansJP-Bold.otf", 0},
    {L"BIZ-UDGothicR.ttc", L"BIZ-UDGothicB.ttc", 1},
    {L"YuGothM.ttc", L"YuGothB.ttc", 0},
    {L"meiryo.ttc", L"meiryob.ttc", 0},
    {L"msgothic.ttc", nullptr, 0},
};

bool exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

// Windows のフォントフォルダと、ユーザーごとに入れたフォントのフォルダ
std::wstring find_font(const wchar_t* name) {
    if (!name) return {};
    wchar_t dir[MAX_PATH] = {};
    GetWindowsDirectoryW(dir, MAX_PATH);
    std::wstring path = std::wstring(dir) + L"\\Fonts\\" + name;
    if (exists(path)) return path;
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        path = std::wstring(dir) + L"\\Microsoft\\Windows\\Fonts\\" + name;
        if (exists(path)) return path;
    }
    return {};
}

ImFont* add_font(const std::wstring& path, int index, float size) {
    ImFontConfig cfg;
    cfg.FontNo = static_cast<ImU32>(index);
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(to_utf8(path).c_str(), size, &cfg);
}

}  // namespace

const Fonts& fonts() { return g_fonts; }

void load_fonts() {
    for (const FontFiles& f : kFontFiles) {
        const std::wstring regular = find_font(f.regular);
        if (regular.empty()) continue;
        ImFont* body = add_font(regular, f.index, kFontBody);
        if (!body) continue;
        g_fonts.body = body;
        const std::wstring bold = find_font(f.bold);
        g_fonts.heading = bold.empty() ? nullptr : add_font(bold, f.index, kFontHeading);
        if (!g_fonts.heading) g_fonts.heading = body;
        return;
    }
    g_fonts.body = ImGui::GetIO().Fonts->AddFontDefault();
    g_fonts.heading = g_fonts.body;
    log_warn(L"[scene3d] 日本語のフォントが見つからないため、エディタの日本語が表示できません");
}

void apply_style(float dpi) {
    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    ImGui::StyleColorsDark(&st);

    // 余白 (4 の倍数。横に並ぶ部品の間 8、設定の行と行の間 4)。入力欄・ボタンの高さは、文字の上下の余白で kFrameHeight にする
    st.WindowPadding = ImVec2(space::s, space::s);
    st.FramePadding = ImVec2(space::s, (kFrameHeight - kFontBody) * 0.5f);
    st.ItemSpacing = ImVec2(space::s, space::xs);
    st.ItemInnerSpacing = ImVec2(space::xs, space::xs);
    st.CellPadding = ImVec2(space::xs, space::xs);
    st.TouchExtraPadding = ImVec2(0.0f, 0.0f);
    st.IndentSpacing = space::l;
    // 使えない (薄い) 部品にも説明を出す (使えない理由を help に書くため)
    st.HoverFlagsForTooltipMouse |= ImGuiHoveredFlags_AllowWhenDisabled;
    st.SeparatorTextPadding = ImVec2(space::l, space::xs);
    st.SeparatorTextBorderSize = kLine;
    st.ScrollbarSize = kScrollbar;
    st.GrabMinSize = kGrabMin;
    // 角の丸み (入力欄 5、ボタンと行 6、カード・メニュー・窓 8)。ボタンの丸みは ui_widgets の button で替える
    st.FrameRounding = kRadiusFrame;
    st.GrabRounding = kRadiusFrame;
    st.TabRounding = kRadiusButton;
    st.SelectableRounding = kRadiusButton;
    st.MenuItemRounding = kRadiusButton;
    st.DragDropTargetRounding = kRadiusButton;
    st.WindowRounding = kRadiusCard;
    st.ChildRounding = kRadiusCard;
    st.PopupRounding = kRadiusCard;
    st.ScrollbarRounding = kRadiusCard;
    // 一覧の行は文字より高いので、縦の真ん中に書く
    st.SelectableTextAlign = ImVec2(0.0f, 0.5f);
    // 線
    st.WindowBorderSize = kLine;
    st.ChildBorderSize = 0.0f;  // 区画は灰色の濃さの違いで分ける
    st.PopupBorderSize = kLine;
    st.FrameBorderSize = 0.0f;

    ImVec4* c = st.Colors;
    const auto set = [&](ImGuiCol idx, ImU32 col) { c[idx] = vec4(col); };
    set(ImGuiCol_Text, color::text);
    set(ImGuiCol_TextDisabled, color::text_weak);
    set(ImGuiCol_WindowBg, color::bg);
    set(ImGuiCol_ChildBg, color::panel);
    set(ImGuiCol_PopupBg, color::raised);
    set(ImGuiCol_Border, color::border);
    c[ImGuiCol_BorderShadow] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);
    set(ImGuiCol_FrameBg, color::frame);
    set(ImGuiCol_FrameBgHovered, color::frame_hover);
    set(ImGuiCol_FrameBgActive, color::frame_active);
    set(ImGuiCol_TitleBg, color::bg);
    set(ImGuiCol_TitleBgActive, color::panel);
    set(ImGuiCol_TitleBgCollapsed, color::bg);
    set(ImGuiCol_MenuBarBg, color::panel);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.0f);  // 置いた所の色のまま
    set(ImGuiCol_ScrollbarGrab, color::scroll_grab);
    set(ImGuiCol_ScrollbarGrabHovered, color::raised_active);
    set(ImGuiCol_ScrollbarGrabActive, color::text_weak);
    set(ImGuiCol_CheckMark, color::accent);
    set(ImGuiCol_CheckboxSelectedBg, color::frame);
    set(ImGuiCol_SliderGrab, color::text_weak);
    set(ImGuiCol_SliderGrabActive, color::accent);
    set(ImGuiCol_Button, color::raised);
    set(ImGuiCol_ButtonHovered, color::raised_hover);
    set(ImGuiCol_ButtonActive, color::raised_active);
    // 行・メニューの項目: 選んだものは青、マウスが乗ったものは灰色 (選んだ行に乗ったときの青は ui_widgets の selectable)
    set(ImGuiCol_Header, color::accent_bg);
    set(ImGuiCol_HeaderHovered, color::raised_hover);
    set(ImGuiCol_HeaderActive, color::raised_active);
    set(ImGuiCol_Separator, color::border);
    set(ImGuiCol_SeparatorHovered, color::accent_bg_active);
    set(ImGuiCol_SeparatorActive, color::accent);
    set(ImGuiCol_ResizeGrip, color::scroll_grab);
    set(ImGuiCol_ResizeGripHovered, color::accent_bg_active);
    set(ImGuiCol_ResizeGripActive, color::accent);
    set(ImGuiCol_InputTextCursor, color::text);
    set(ImGuiCol_TabHovered, color::raised_hover);
    set(ImGuiCol_Tab, color::panel);
    set(ImGuiCol_TabSelected, color::raised);
    set(ImGuiCol_TabSelectedOverline, color::accent);
    set(ImGuiCol_TabDimmed, color::panel);
    set(ImGuiCol_TabDimmedSelected, color::raised);
    set(ImGuiCol_TabDimmedSelectedOverline, color::border);
    set(ImGuiCol_PlotLines, color::accent);
    set(ImGuiCol_PlotLinesHovered, color::text);
    set(ImGuiCol_PlotHistogram, color::accent);
    set(ImGuiCol_PlotHistogramHovered, color::text);
    set(ImGuiCol_TableHeaderBg, color::raised);
    set(ImGuiCol_TableBorderStrong, color::border);
    set(ImGuiCol_TableBorderLight, color::border);
    set(ImGuiCol_TableRowBg, color::panel);
    set(ImGuiCol_TableRowBgAlt, color::raised);
    set(ImGuiCol_TextLink, color::accent);
    set(ImGuiCol_TextSelectedBg, color::accent_bg_active);
    set(ImGuiCol_TreeLines, color::tree_line);
    set(ImGuiCol_DragDropTarget, color::accent);
    set(ImGuiCol_DragDropTargetBg, color::accent_veil);  // 中身の上に重なる
    set(ImGuiCol_UnsavedMarker, color::text);
    set(ImGuiCol_NavCursor, color::accent);
    set(ImGuiCol_NavWindowingHighlight, color::accent);
    set(ImGuiCol_NavWindowingDimBg, color::shade);
    set(ImGuiCol_ModalWindowDimBg, color::shade);

    // 高 DPI: 余白・丸みを拡大し、文字も同じ倍率で大きくする
    st.ScaleAllSizes(dpi);
    st.FontScaleDpi = dpi;
}

}  // namespace scene3d::plugin::ui
