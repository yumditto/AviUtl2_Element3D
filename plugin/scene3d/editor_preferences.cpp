// 「エディタの設定」の窓と、使う人ごとのファイル: 設定 (settings.json)・区画の配置 (editor_layout.json) (M2-64。docs/code-map.md)
//
// どちらも %APPDATA%\scene3d に置き、シーンには入れない。中身の読み書きの決まりは core (editor_settings.hpp・editor_layout.hpp)
#include "editor_internal.hpp"

#include <algorithm>

#include "common.hpp"
#include "perf_panel.hpp"

namespace scene3d::plugin::editor {

namespace {

const wchar_t* const kSettingsFile = L"settings.json";
const wchar_t* const kLayoutFile = L"editor_layout.json";

// 窓の左の分類の番号 (draw_settings_window の kPages の順)
constexpr int kKeysPage = 2;
constexpr int kPresetsPage = 3;

EditorSettings g_settings_read;   // ファイルにある値 (最後に読んだ・書いた)
EditorSettings g_settings_tried;  // 最後に書こうとした値 (書けなかったときに、毎フレーム書き直さない)
EditorArrangement g_layout_tried;

enum class ReadResult { Ok, Missing, Failed };
ReadResult read_user_file(const std::wstring& path, std::string& out) {
    if (path.empty()) return ReadResult::Failed;
    if (read_file_bytes(path, out)) return ReadResult::Ok;
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes != INVALID_FILE_ATTRIBUTES) return ReadResult::Failed;
    const DWORD why = GetLastError();
    return why == ERROR_FILE_NOT_FOUND || why == ERROR_PATH_NOT_FOUND ? ReadResult::Missing : ReadResult::Failed;
}

// 壊れた設定のファイルを、日時の付いた名前に変えて残す
bool set_aside_broken(const std::wstring& path) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const std::wstring name = format(L"settings.broken-%04d%02d%02d-%02d%02d%02d.json", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    if (!MoveFileExW(path.c_str(), user_file(name).c_str(), MOVEFILE_REPLACE_EXISTING)) return false;
    notify(L"エディタの設定のファイルが壊れていたので、初めの値で開きました (元のファイルは " + name + L" として残しました)");
    log_warn(L"[scene3d] " + from_utf8(g.notice));
    return true;
}

void load_settings() {
    const std::wstring path = user_file(kSettingsFile);
    std::string text;
    if (read_user_file(path, text) == ReadResult::Failed) {
        notify(L"エディタの設定のファイルを読めないので、初めの値で開きました");
        log_warn(L"[scene3d] " + from_utf8(g.notice));
    }
    const EditorSettingsFile file = read_editor_settings(text);
    if (file.broken) set_aside_broken(path);
    g.settings = g_settings_read = g_settings_tried = file.values;
    rebuild_keymap();
}

// 書く直前に読み直し、自分が変えた項目だけを書く (AviUtl2 を 2 つ開いていても、もう一方の変更を消さない)
void save_settings() {
    if (g.settings == g_settings_tried) return;
    g_settings_tried = g.settings;
    const std::wstring path = user_file(kSettingsFile);
    std::string current;
    bool ok = read_user_file(path, current) != ReadResult::Failed;  // 読めないファイルには上書きしない
    if (ok && read_editor_settings(current).broken) {
        ok = set_aside_broken(path);
        current.clear();
        g_settings_read = EditorSettings{};  // 新しいファイルには、初めの値と違う項目を全部書く
    }
    if (ok) ok = write_file_atomic(path, merge_editor_settings(current, g_settings_read, g.settings));
    if (ok) {
        g_settings_read = g.settings;
    } else {
        notify(L"エディタの設定を保存できません (次に変えたときに、もう一度保存します)");
        log_warn(L"[scene3d] " + from_utf8(g.notice));
    }
}

void save_arrangement() {
    if (g.arrange == g_layout_tried) return;
    g_layout_tried = g.arrange;
    if (const std::wstring path = user_file(kLayoutFile); !path.empty()) write_file_atomic(path, write_arrangement(g.arrange));
}

//---------------------------------------------------------------------
//	窓の中身
//---------------------------------------------------------------------
void general_page() {
    static const EditorSettings kInitial;
    EditorSettings& s = g.settings;
    ui::prop_row("本体に反映", "オフ: 離したときに本体へ反映 (軽い)。オン: ドラッグ中も 0.15 秒ごとに反映。上の帯のスイッチと同じ");
    ui::check("##live", &s.live_update);
    static const char* const kWheelNames[] = {"カメラ位置", "レンズ (画角)"};
    int wheel = s.wheel_lens ? 1 : 0;
    ui::prop_row("ホイール", "視点の上でホイールを回したときの動き。Ctrl を押しながら回すと、もう一方になります");
    if (ui::combo("##wheel", &wheel, kWheelNames, 2).changed) s.wheel_lens = wheel == 1;
    ui::prop_row("大きさを保つ", "画角を変えても、注視点の大きさを保ちます (カメラ位置が前後に動きます。レンズのような動き)");
    ui::check("##keep", &s.lens_keep_size);
    ui::prop_row("処理時間", "視点と形を描くのにかかった時間を、視点の左下に出します");
    ui::check("##timing", &s.show_timing);
    ui::note("視点の上で: 右ドラッグ = 回り込み / 中ドラッグか Shift + 右ドラッグ = 平行移動 / ホイール = 上で選んだ動き (Ctrl で逆)");
    EditorSettings initial = kInitial;
    initial.view = s.view;  // 「視点」「ショートカットキー」「プリセット」のページの項目はそのまま
    initial.keys = s.keys;
    initial.presets = s.presets;
    const bool changed = !(s == initial);
    ui::begin_disabled(!changed);
    if (ui::button("初めに戻す", changed ? "「全般」の項目を全部、初めの値に戻します" : "どれも初めの値です")) s = initial;
    ui::end_disabled();
    if (ui::section("画面の配置")) {
        if (ui::button("配置を初めに戻す", "区画の大きさ・下と右のタブ・視点を広げた状態・見出しの開閉を、初めの状態に戻します (3 つの作業とも)")) {
            reset_arrangement();
        }
    }
}

// 「視点」: 絵の見せ方。どれもプレビューだけで、シーンにも出力にも入らない (M2-66)
void view_page() {
    static const ViewSettings kInitial;
    ViewSettings& v = g.settings.view;
    draw_backdrop_settings(BackdropPlace::Large);
    ui::menu_separator();
    ui::prop_row("グリッド", "床 (y = 0 の面) の線と、X・Z の軸。視点の右下のボタンと同じ");
    ui::check("##grid", &v.grid);
    ui::prop_row("出力の枠", "描画カメラ・本体のカメラで見ているとき、出力に写る範囲を線で囲み、外側を暗くします。視点の右下のボタンと同じ");
    ui::check("##frame", &v.frame);
    draw_snap_steps(true);
    ViewSettings initial = kInitial;
    initial.background.image = v.background.image;  // 選んだ画像と、使った色は残す
    initial.background.recent_colors = v.background.recent_colors;
    const bool changed = !(v == initial);
    ui::begin_disabled(!changed);
    if (ui::button("初めに戻す", changed ? "「視点」の項目を全部、初めの値に戻します (最近使った色と、画像のファイルは残します)" : "どれも初めの値です")) v = initial;
    ui::end_disabled();
}

void perf_page(bool locked) {
    ui::begin_disabled(locked);  // 本体の描画と重なると、正しく測れない
    if (draw_perf_panel([hwnd = g.hwnd] { InvalidateRect(hwnd, nullptr, FALSE); })) stop_playback();
    ui::end_disabled();
}

}  // namespace

void draw_snap_steps(bool one_row) {
    static const ViewSettings kInitial;
    ViewSettings& v = g.settings.view;
    struct Step {
        const char* name;
        const char* help;
        const char* id;
        float* value;
        ui::Num num;
        float reset;
    };
    const Step steps[] = {
        {"位置", "移動のグリッドの間隔", "##move", &v.snap_move, {0.5f, 0.1f, 10000.0f, "%.1f", "px"}, kInitial.snap_move},
        {"角度", "回転の刻み", "##angle", &v.snap_angle, {0.5f, 0.1f, 360.0f, "%.1f", "°"}, kInitial.snap_angle},
        {"拡大率", "拡大縮小の刻み", "##scale", &v.snap_scale, {0.5f, 0.1f, 10000.0f, "%.1f", "%", 100.0f}, kInitial.snap_scale},
    };
    if (!one_row) {
        for (const Step& s : steps) {
            ui::prop_row(s.name, s.help);
            ui::drag_number(s.id, s.value, s.num, s.reset);
        }
        return;
    }
    ui::prop_row("スナップの刻み", "左から、位置・角度・拡大率。左の道具の「スナップ」の右クリックと同じ");
    const float gap = ui::px(ui::space::s);
    const float width = std::floor((ImGui::GetContentRegionAvail().x - gap * 2.0f) / 3.0f);
    for (const Step& s : steps) {
        if (&s != steps) ImGui::SameLine(0.0f, gap);
        ui::drag_number_width(s.id, s.value, s.num, s.reset, width);
        ui::help((std::string(s.name) + ": " + s.help).c_str());
    }
}

LayoutRules layout_rules() {
    LayoutRules r;
    r.top_bar = ui::kTopBarHeight;
    r.tools = ui::kToolsWidth;
    r.initial = {ui::kOutlinerWidth, ui::kInspectorWidth, ui::kBottomHeight};
    r.min = {ui::kOutlinerMin, ui::kInspectorMin, ui::kBottomMin};
    r.max = {ui::kOutlinerMax, ui::kInspectorMax, 0.0f};
    r.bottom_max_ratio = ui::kBottomMaxRatio;
    r.bottom_anime = ui::kBottomAnime;
    r.view_min_width = ui::kViewMinWidth;
    r.main_min_height = ui::kMainMinHeight;
    return r;
}

void load_preferences() {
    load_settings();
    // 区画の配置: 無い・壊れていれば初めの配置 (知らせない)
    std::string text;
    const bool found = read_user_file(user_file(kLayoutFile), text) == ReadResult::Ok;
    g.arrange = found ? read_arrangement(text, layout_rules()) : initial_arrangement(layout_rules());
    g_layout_tried = g.arrange;
}

void save_preferences() {
    save_settings();
    save_arrangement();
}

void open_places_page() {
    g.settings_open = true;
    g.settings_page = kPresetsPage;
}

void draw_settings_window(bool locked) {
    if (!g.settings_open) {
        leave_keys_page();
        leave_presets_page();
        return;
    }
    struct Page {
        ui::Icon icon;
        const char* name;
    };
    static constexpr Page kPages[] = {{ui::Icon::General, "全般"}, {ui::Icon::ViewFrame, "視点"}, {ui::Icon::Keyboard, "ショートカットキー"}, {ui::Icon::Folder, "プリセット"}, {ui::Icon::Gauge, "計測"}};
    // 窓が小さければ、入る大きさまで縮める。開いたとき・エディタの大きさが変わったときに真ん中へ置く
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    static ImVec2 placed_in;
    const bool resized = placed_in.x != vp->WorkSize.x || placed_in.y != vp->WorkSize.y;
    placed_in = vp->WorkSize;
    const float margin = ui::px(ui::space::s);
    const ImVec2 most(std::max(vp->WorkSize.x - margin * 2.0f, 1.0f), std::max(vp->WorkSize.y - margin * 2.0f, 1.0f));
    const ImVec2 size(std::min(ui::px(ui::kSettingsWidth), most.x), std::min(ui::px(ui::kSettingsHeight), most.y));
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + (vp->WorkSize.x - size.x) * 0.5f, vp->WorkPos.y + (vp->WorkSize.y - size.y) * 0.5f),
                            resized ? ImGuiCond_Always : ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(size);
    if (ImGui::Begin("エディタの設定", &g.settings_open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar)) {
        ui::remember_sections(nullptr);  // この窓の見出しは覚えない
        ImGui::BeginChild("##pages", ImVec2(ui::px(ui::kSettingsList), 0.0f));
        for (int i = 0; i < static_cast<int>(std::size(kPages)); ++i) {
            if (ui::nav_item(kPages[i].icon, kPages[i].name, g.settings_page == i)) g.settings_page = i;
        }
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("##page", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
        if (g.settings_page != kKeysPage) leave_keys_page();
        if (g.settings_page != kPresetsPage) leave_presets_page();
        switch (g.settings_page) {
            case 0: general_page(); break;
            case 1: view_page(); break;
            case kKeysPage: draw_keys_page(); break;
            case kPresetsPage: draw_presets_page(); break;
            default: perf_page(locked); break;
        }
        ImGui::EndChild();
    }
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows)) {
        g.place_now = place::kNone;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !g.popup_open && !g.typing && !g.dragging) g.settings_open = false;
    }
    ImGui::End();
}

}  // namespace scene3d::plugin::editor
