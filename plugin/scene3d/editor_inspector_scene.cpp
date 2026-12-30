// 右の設定: シーン全体 (効果・環境・大気・霧・コントロール・設定) (docs/code-map.md)
#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <numbers>

#include "common.hpp"
#include "scene3d/recent_files.hpp"
#include "text3d/ray_sampling.hpp"

namespace scene3d::plugin::editor {

namespace {

// 効果の見出しと、1 行目のオンとオフ。見出しが開いていれば true (続けて項目を並べ、end_effect で閉じる)。
// オフの間は項目を薄くする。強さが 0% なだけのときは (スイッチはオフに見せるが) 強さの欄をそのまま動かせる
bool begin_effect(SceneEffect effect, bool enabled, const char* what) {
    const bool reveal = g.reveal_effect == effect;
    if (reveal) ui::open_next_section();
    bool on = effect_on(g.eval, effect);
    if (!ui::section(effect_label(effect), true, on ? percent_summary(effect_strength(g.eval, effect) / 100.0f) : on_off_summary(false))) return false;
    if (reveal) {
        ui::scroll_here();
        g.reveal_effect.reset();
        request_frame();
    }
    ui::note(what);
    ImGui::PushID(static_cast<int>(effect));
    if (check("使う", "オフにすると、下の値を残したまま掛けません。強さが 0% のときはオフです", &on)) set_effect_on(g.eval, effect, on);
    ui::begin_disabled(!enabled && !on);
    return true;
}
void end_effect() {
    ui::end_disabled();
    ImGui::PopID();
}

}  // namespace

void draw_effects_inspector() {
    static const Effects kDef;
    Effects& fx = g.eval.effects;
    const auto help = [](bool enabled, const char* text) { return unless(enabled, "「使う」をオンにすると使えます", text); };
    if (begin_effect(SceneEffect::Bloom, fx.bloom.enabled, "明るい所 (発光する縁・強いハイライト) が周りににじみます")) {
        const bool on = fx.bloom.enabled;
        num_key("強さ##bloom", help(on, "0% ならにじみません"), &fx.bloom.intensity, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f), kDef.bloom.intensity,
                "effects.bloom.intensity");
        num_key("しきい値##bloom", help(on, "これより明るい所だけがにじみます。1 = 白"), &fx.bloom.threshold,
                ui::Num{0.01f, 0.0f, 10.0f, "%.2f"}.use(0.0f, 4.0f), kDef.bloom.threshold, "effects.bloom.threshold");
        num_key("広がり##bloom", help(on, "にじみが広がる大きさ"), &fx.bloom.scatter, percent(0.2f, 0.0f, 100.0f), kDef.bloom.scatter,
                "effects.bloom.scatter");
        end_effect();
    }
    if (begin_effect(SceneEffect::Glint, fx.glint.enabled, "強いハイライトから星形に伸びる光の筋です")) {
        const bool on = fx.glint.enabled;
        num_key("強さ##glint", help(on, "0% なら筋は出ません"), &fx.glint.intensity, percent(1.0f, 0.0f, 5000.0f).use(0.0f, 200.0f), kDef.glint.intensity,
                "effects.glint.intensity");
        num_key("しきい値##glint", help(on, "これより明るい所から筋が出ます。1 = 白"), &fx.glint.threshold,
                ui::Num{0.01f, 0.0f, 20.0f, "%.2f"}.use(0.0f, 4.0f), kDef.glint.threshold, "effects.glint.threshold");
        int_num("本数", help(on, "1 つの光から出る筋の数"), &fx.glint.rays, 0.05f, 2, text3d::kMaxGlintRays, "本", kDef.glint.rays, {0, text3d::kMaxGlintRays});
        num_key("角度", help(on, "筋の向き"), &fx.glint.angle, {0.5f, -360.0f, 360.0f, "%.1f", "°"}, kDef.glint.angle,
                "effects.glint.angle");
        num_key("長さ", help(on, "筋の長さ (画像の高さに対する割合)"), &fx.glint.length, percent(0.05f, 0.0f, 50.0f), kDef.glint.length,
                "effects.glint.length");
        num_key("間隔", help(on, "筋を出す光どうしの間隔 (画像の高さに対する割合)。0% なら間引かない (明るい所すべてから筋が出る)"),
                &fx.glint.spacing, percent(0.05f, 0.0f, 12.0f), kDef.glint.spacing, "effects.glint.spacing");
        end_effect();
    }
    if (begin_effect(SceneEffect::AmbientOcclusion, fx.ao.enabled, "文字の付け根や縁取りのすき間など、光が届きにくい所を暗くします")) {
        const bool on = fx.ao.enabled;
        num_key("強さ##ao", help(on, "0% なら暗くしません"), &fx.ao.strength, percent(0.5f, 0.0f, 100.0f), kDef.ao.strength,
                "effects.ao.strength");
        num_key("範囲##ao", help(on, "どこまでのすき間を調べるか (シーンの単位。文字の大きさ 200 なら 10〜50 くらい)"), &fx.ao.radius,
                ui::Num{0.5f, 1.0f, 1000.0f, "%.1f", "px"}.use(0.0f, 100.0f), kDef.ao.radius, "effects.ao.radius");
        end_effect();
    }
}

namespace {

// 環境の格子 (M1-5b): 用意された景色と、最近使った画像 (HDRI) を小さな絵で選ぶ
constexpr std::size_t kRecentEnvironments = 24;
const wchar_t* const kRecentEnvironmentFile = L"recent_environments.txt";

std::vector<std::string>& recent_environments() {
    if (!g.recent_env_loaded) {
        g.recent_env_loaded = true;
        std::string text;
        if (read_file_bytes(user_file(kRecentEnvironmentFile), text)) g.recent_env = read_recent_files(text, kRecentEnvironments);
    }
    return g.recent_env;
}
void save_recent_environments() {
    const std::wstring path = user_file(kRecentEnvironmentFile);
    if (path.empty() || !write_file_atomic(path, write_recent_files(g.recent_env))) {
        log_warn(L"[scene3d] 最近使った環境の画像の一覧を保存できません");
    }
}
void choose_environment_later() {
    later([] {
        std::vector<std::wstring> chosen;
        if (!choose_open_paths(g.hwnd, L"環境の画像", text3d::win::kImageFileFilter, chosen)) return;
        std::vector<std::string>& recent = recent_environments();
        for (auto it = chosen.rbegin(); it != chosen.rend(); ++it) {
            add_recent_file(recent, u8(*it), kRecentEnvironments);
        }
        g.thumbs_of(PresetKind::Environment).recheck();
        save_recent_environments();
        g.scene.environment.file = make_asset_path(u8(chosen.front()), project_file());  // プロジェクトからの相対
        g.view_dirty = true;
        g.pending_commit = true;
    });
}

// ---- 環境マップのプリセット (M2-32) ----
void save_environment_preset() {
    Scene s;
    s.environment = g.eval.environment;  // 今の時間の値 (見えているとおり)
    std::string name = kEnvNames[static_cast<int>(s.environment.preset)];
    if (!s.environment.file.empty()) {
        name = asset_file_name(s.environment.file);
        name.resize(std::min(name.size(), name.find_last_of('.')));
    }
    save_preset_later(PresetKind::Environment, std::move(name), std::move(s), true);  // 環境には名前が無いので、続けて付けられるように
}

// 今の環境の画像の絶対パス (見つかった候補。無ければ最初の候補)。画像でなければ空。
// ファイルを探すのは遅いことがある (ネットワークの場所など) ので、同じ画像なら 1 秒に 1 回だけ
std::string current_environment_file(const Environment& e) {
    if (e.file.empty()) return {};
    static AssetPath asked;
    static std::string asked_project, found;
    static double asked_at = -1.0;
    const std::string project = project_file();
    const double now = ImGui::GetTime();
    if (asked_at >= 0.0 && now >= asked_at && now < asked_at + 1.0 && asked == e.file && asked_project == project) return found;
    asked = e.file;
    asked_project = project;
    asked_at = now;
    const std::vector<std::string> candidates = asset_candidates(e.file, project);
    const auto it = std::find_if(candidates.begin(), candidates.end(), [](const std::string& c) { return stat_file(c).has_value(); });
    found = it != candidates.end() ? *it : candidates.empty() ? e.file.path : candidates.front();
    return found;
}

// 背景の画像が画面よりずっと粗い (ぼかし 0 でもぼやける) ときに、理由と要る細かさを知らせる
void draw_backdrop_note() {
    constexpr float kEnough = 2.5f;  // この倍率までの引き伸ばしなら、くっきり見える
    if (g.backdrop_width <= 0) return;
    const float w = static_cast<float>(std::max(g.shown.settings.width, 1)), h = static_cast<float>(std::max(g.shown.settings.height, 1));
    const float full = 2.0f * std::numbers::pi_v<float> * make_frame_camera(active_camera(g.shown), w, h, h).focal_px;  // 画面と同じ細かさになる、1 周の画素の数
    if (static_cast<float>(g.backdrop_width) * kEnough >= full) return;
    char text[160];
    if (g.backdrop_width >= text3d::win::kBackdropWidth) {
        std::snprintf(text, sizeof(text), "画角が狭いため、背景はぼやけます (画像の横は %d px まで使います)", text3d::win::kBackdropWidth);
    } else {
        std::snprintf(text, sizeof(text), "画像の横が %d px のため、背景はぼやけます (この画角では %s以上の画像がおすすめ)", g.backdrop_width,
                      full > 4096.0f * kEnough ? "8K" : full > 2048.0f * kEnough ? "4K" : "2K");
    }
    ui::note(text);
}

// 今使っている物: 参照先のプリセット (画像なら同じファイル、用意された景色・大気なら全部の値が同じもの) か、画像
struct EnvironmentUse {
    std::uint64_t version = 0;
    std::string current;  // 今の画像の絶対パス (画像でなければ空)
    Environment environment;
    PresetItemPtr preset, file;  // 同じプリセット・参照先の中の同じ画像
};
const EnvironmentUse& environment_use(const PresetShelf& shelf, const Environment& e, const std::string& current) {
    static EnvironmentUse use;
    if (use.version == shelf.version() && use.current == current && use.environment == e) return use;
    use = {shelf.version(), current, e, nullptr, nullptr};
    const std::string id = path_key(current);
    for (const PresetGroup& group : shelf.groups().list) {
        for (const PresetItemPtr& p : group.items) {
            if (!is_preset_file(*p)) continue;
            const Environment& x = p->preset.scene.environment;
            if (x.file.empty() ? current.empty() && x == e : !current.empty() && path_key(x.file.path) == id) use.preset = p;
        }
    }
    if (!current.empty() && !use.preset) use.file = shelf.find(current);
    return use;
}

// 参照先の物の 1 マス。押すと、プリセットなら環境の全部の値をその値に (キーはそのまま)、画像なら画像だけを替える
void environment_cell(Environment& e, const PresetItem& p, ImVec2 image, bool selected) {
    const bool preset = is_preset_file(p);
    const bool renaming = g.renaming_material == preset_mark(PresetKind::Environment, p.key());
    const PresetThumbnails::Thumb thumb = item_thumb(PresetKind::Environment, p, image.x);
    const std::string help_text = (preset ? p.name() + "\n" : std::string()) + (thumb.error.empty() ? p.file : thumb.error);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ui::thumbnail_cell("##cell", thumb.tex, image, renaming ? "" : p.name().c_str(),
                                            renaming ? nullptr : thumb.error.empty() ? item_mark(p) : "(読めません)", selected, help_text.c_str());
    if (pressed && !renaming && !(selected && !preset) && !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {  // 右クリックはメニューだけ
        if (preset) {
            Scene placed;
            placed.environment = p.preset.scene.environment;
            place_preset_assets(placed, project_file());
            e = placed.environment;
        } else {
            e.file = make_asset_path(p.file, project_file());
        }
        track(true);
    }
    if (ui::begin_item_menu("##menu")) {
        preset_item_commands(PresetKind::Environment, p, false);
        ui::end_menu();
    }
    if (renaming && cell_rename_input(at, image)) rename_preset_later(PresetKind::Environment, p.key(), g.rename_text);
}

// 最近使った画像の 1 マス (参照先に無いもの)
void recent_environment_cell(Environment& e, const std::string& f, ImVec2 image, bool selected) {
    const PresetThumbnails::Thumb thumb = g.thumbs_of(PresetKind::Environment).environment(f);
    const std::string name = asset_file_name(AssetPath{f, {}});
    const std::string help_text = thumb.error.empty() ? f : f + "\n" + thumb.error;
    const bool pressed = ui::thumbnail_cell("##cell", thumb.tex, image, name.c_str(), thumb.error.empty() ? nullptr : "(読めません)", selected, help_text.c_str());
    if (pressed && !selected && !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
        e.file = make_asset_path(f, project_file());
        track(true);
    }
    if (ui::begin_item_menu("##menu")) {
        if (ui::command("ファイルのフォルダを開く", nullptr, f.c_str())) open_place_later(f, false);
        const bool listed = std::any_of(g.recent_env.begin(), g.recent_env.end(), [&](const std::string& r) { return same_file_path(r, f); });
        if (ui::command("一覧から削除", nullptr, listed ? "一覧から外します (ファイルは消しません)" : "一覧にまだ無い画像です", listed)) {
            later([f] {
                if (remove_recent_file(g.recent_env, f)) save_recent_environments();
            });
        }
        ui::end_menu();
    }
}

// compact: 「概要」の小さな格子 (画像を足すボタンと、見出し・検索・選んだ画像の細かさは出さない)
void draw_environment_grid(Environment& e, bool compact) {
    PresetShelf& shelf = show_shelf(PresetKind::Environment);
    const std::string current = current_environment_file(e);
    const EnvironmentUse& use = environment_use(shelf, e, current);
    // 小さな格子は 2 段しか見えないので、出したときに、使っているマスまで流す
    static int compact_frame = -1;
    static bool reveal = false;
    if (compact) {
        if (compact_frame < ImGui::GetFrameCount() - 1) reveal = true;
        compact_frame = ImGui::GetFrameCount();
    }
    if (!compact) {
        if (ui::button("画像を選択...", "周りの景色の画像 (.hdr・.exr・.png など) を選んで使います。何枚も選ぶと、全部を下の一覧に足します")) {
            choose_environment_later();
        }
        ui::same_line_button("プリセットとして保存");
        if (ui::button("プリセットとして保存",
                       "今の環境の全部の値 (明るさ・回転・大気・色・背景など) と画像を、自作のプリセットとして保存します (キーは含みません)。"
                       "元の画像を消しても、ほかのプロジェクトでも使えます")) {
            save_environment_preset();
        }
        shelf_tools(shelf, ImGui::GetContentRegionAvail().x);
    }
    const PresetGroups& groups = compact ? shelf.groups() : shelf.filtered();
    const SearchQuery query(compact ? std::string() : shelf.query);
    const bool everywhere = compact || shelf.only.empty();
    const bool headings = !compact && shelf.groups().list.size() > 1;
    std::vector<int> scenes;  // 用意された景色
    for (int p = 0; p < text3d::kEnvPresetCount && everywhere; ++p) {
        const SearchText name(kEnvNames[p]);
        if (query.empty() || query.match({&name})) scenes.push_back(p);
    }
    // 最近使った画像のうち、参照先に無いもの。今の画像がどこにも無ければ (ほかの PC で作ったプロジェクトなど) 先頭に出す
    std::vector<const std::string*> recent;
    if (everywhere) {
        const auto add = [&](const std::string& f) {
            const SearchText name(asset_file_name(AssetPath{f, {}}));
            if (query.empty() || query.match({&name})) recent.push_back(&f);
        };
        const std::vector<std::string>& used = recent_environments();
        const auto same = [&](const std::string& f) { return same_file_path(f, current); };
        if (!current.empty() && !use.preset && !use.file && std::none_of(used.begin(), used.end(), same)) add(current);
        for (const std::string& f : used) {
            if (!shelf.find(f)) add(f);
        }
    }

    const float gap = ui::px(ui::space::s);
    const float bar = ImGui::GetStyle().ScrollbarSize;
    const float avail = std::max(ImGui::GetContentRegionAvail().x - bar, 1.0f);
    const int columns = compact ? ui::kEnvOverviewColumns : std::max(1, static_cast<int>((avail + gap) / (ui::px(ui::kEnvThumbMin) + gap)));
    const float w = std::floor((avail - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns));
    const ImVec2 image(w, std::floor(w * 0.5f));
    // 高さ: 中身の分。段の数が多ければ、中で流す
    const float row = ui::thumbnail_cell_size(image).y + ImGui::GetStyle().ItemSpacing.y;
    const auto rows_of = [columns](std::size_t n) { return static_cast<int>((n + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns)); };
    int rows = 0, titles = 0;
    std::size_t total = scenes.size() + recent.size();
    for (const PresetGroup& group : groups.list) {
        total += group.items.size();
        rows += rows_of(group.items.size());
        titles += place_titled(shelf, group) ? 1 : 0;
    }
    if (headings) {
        rows += rows_of(scenes.size()) + rows_of(recent.size());
        titles += (scenes.empty() ? 0 : 1) + (recent.empty() ? 0 : 1);
    } else {
        rows = rows_of(total);
        titles = 0;
    }
    const float full = row * static_cast<float>(rows) + static_cast<float>(titles) * (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y + gap);
    const float most = row * static_cast<float>(compact ? ui::kEnvOverviewRows : ui::kEnvGridRows) + (headings ? ImGui::GetFrameHeight() : 0.0f);
    ui::begin_thumbnail_grid("##environments", std::clamp(full, row, most));
    if (total == 0 && titles == 0) ui::note("見つかりません");
    {
        ui::CellGrid grid(ui::thumbnail_cell_size(image), gap, columns);
        if (headings && !scenes.empty()) grid.heading("用意された景色", count_text(scenes.size()) + " 件");
        ImGui::PushID("scenes");
        grid.cells(static_cast<int>(scenes.size()), [&](int i) {
            const int p = scenes[static_cast<std::size_t>(i)];
            const auto preset = static_cast<text3d::EnvPreset>(p);
            const bool selected = current.empty() && !use.preset && e.preset == preset;
            const ImTextureID tex = g.thumbs_of(PresetKind::Environment).environment(preset).tex;
            if (ui::thumbnail_cell("##cell", tex, image, kEnvNames[p], nullptr, selected) && !selected && !ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
                e.preset = preset;
                e.file = AssetPath{};
                track(true);
            }
        });
        ImGui::PopID();
        const PresetItemPtr& used = use.preset ? use.preset : use.file;
        if (reveal && compact && used) {
            g.reveal_preset = preset_mark(PresetKind::Environment, used->key());
            reveal = false;
        }
        for (const PresetGroup& group : groups.list) {
            ImGui::PushID(group.source.path.c_str());
            if (headings && place_titled(shelf, group)) grid.heading(group.name.c_str(), place_state(group, group.items.size()), place_lost(group));
            shelf_cells(grid, PresetKind::Environment, group, [&](const PresetItemPtr& p) { environment_cell(e, *p, image, p == used); });
            ImGui::PopID();
        }
        if (headings && !recent.empty()) grid.heading("最近使った画像", count_text(recent.size()) + " 件");
        const auto in_use = std::find_if(recent.begin(), recent.end(), [&](const std::string* f) { return !current.empty() && !used && same_file_path(*f, current); });
        const int at = in_use == recent.end() ? -1 : static_cast<int>(in_use - recent.begin());
        const bool show = reveal && compact && at >= 0;
        if (show) {
            reveal = false;
            request_frame();
        }
        ImGui::PushID("recent");
        grid.cells(static_cast<int>(recent.size()), [&](int i) { recent_environment_cell(e, *recent[static_cast<std::size_t>(i)], image, i == at); }, show ? at : -1, show);
        ImGui::PopID();
    }
    ui::end_thumbnail_grid();
    if (!e.file.empty() && !compact) {
        ui::prop_row("画像", "プロジェクトファイルからの相対で持ちます (保存前に選んだものは絶対パス)。画像をやめるときは、上の一覧の用意された景色を選びます");
        ui::value_text(e.file.path.c_str());
        const std::string error = g.thumbs_of(PresetKind::Environment).environment(current).error;
        if (!error.empty()) ui::error((error + " (用意された景色で描いています)").c_str());
        static const char* const kNames[] = {"1024", "2048", "4096"};
        int index = e.resolution >= 4096 ? 2 : e.resolution >= 2048 ? 1 : 0;
        ui::prop_row("解像度", "画像を何 px の幅で使うか。大きいほど、鏡のような面 (粗さが 0 に近い金属) の映り込みが細かくなります。"
                               "変えたときの読み込みとメモリが増えます (4096 は 1024 の約 16 倍)。"
                               "小さな物や曲がりの強い面では、細かい映り込みがちらつきやすくなります。"
                               "背景に出す景色はこの設定に関係なく、画像のままの細かさ (横 8192 px まで) で描きます");
        const ui::Edit c = ui::combo("##env_resolution", &index, kNames, 3);
        if (c.changed) e.resolution = 1024 << index;
        track(c);
    }
}

// 大気 (M2-22): 太陽と空気から空を計算で作る
void draw_atmosphere_rows(EnvironmentAtmosphere& a) {
    static const EnvironmentAtmosphere kDef;
    const text3d::Atmosphere& def = kDef.sky;
    num_key("太陽の高さ", "地平線からの角度。0° で日の出・日の入り、マイナスで夜になります。左右の向きは上の「回転」で変えます", &a.sky.sun_elevation,
            {0.1f, -90.0f, 90.0f, "%.1f", "°"}, def.sun_elevation, "environment.atmosphere.sun_elevation");
    num_key("太陽の大きさ", "見かけの直径 (本物は約 0.5°)。大きいほど影のふちがぼけます。0 なら太陽を描きません", &a.sky.sun_size,
            ui::Num{0.02f, 0.0f, 60.0f, "%.2f", "°"}.use(0.0f, 10.0f), def.sun_size, "environment.atmosphere.sun_size");
    check("太陽で照らす", "太陽の向きと色で物を照らします。オフなら空の光だけです", &a.sun_light);
    const auto help = [&a](const char* text) { return a.sun_light ? text : "「太陽で照らす」をオンにすると使えます"; };
    ui::begin_disabled(!a.sun_light);
    num_key("太陽の光の強さ", help("物を照らす光だけの強さ (空の明るさは変わりません)"), &a.sun_intensity, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f),
            kDef.sun_intensity, "environment.atmosphere.sun_intensity");
    check("太陽の影", help("太陽の光で影を落とします"), &a.sun_shadows);
    ui::end_disabled();
    num_key("空気の濃さ", "濃いほど空が明るく青くなり、低い太陽が赤くなります", &a.sky.air, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f), def.air,
            "environment.atmosphere.air");
    num_key("もやの濃さ", "濃いほど白くかすみ、太陽のまわりが広く光ります", &a.sky.dust, percent(1.0f, 0.0f, 10000.0f).use(0.0f, 1000.0f), def.dust,
            "environment.atmosphere.dust");
    num_key("オゾンの濃さ", "濃いほど、日の出・日の入りの空の上の方が青くなります", &a.sky.ozone, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f), def.ozone,
            "environment.atmosphere.ozone");
    srgb_key("地面の色", "地平線より下の色。物の下側への照り返しにもなります", &a.sky.ground, "environment.atmosphere.ground");
}

}  // namespace

void draw_environment_basics(Environment& e, bool compact) {
    static const Environment kDef;
    draw_environment_grid(e, compact);
    num_key("明るさ", "環境からの光の強さ", &e.intensity, ui::Num{0.01f, 0.0f, 16.0f, "%.2f"}.use(0.0f, 2.0f), kDef.intensity, "environment.intensity");
    num_key("回転", "景色を左右に回します", &e.rotation, ui::Num{0.5f, -3600.0f, 3600.0f, "%.1f", "°"}.use(0.0f, 360.0f), kDef.rotation,
            "environment.rotation");
}

void draw_environment_inspector() {
    static const Environment kDef;
    Environment& e = g.eval.environment;
    if (!ui::section("環境")) return;
    ui::note("周りの景色からの光と映り込みです");
    draw_environment_basics(e, false);
    if (e.uses_atmosphere() && ui::section("大気")) draw_atmosphere_rows(e.atmosphere);
    if (ui::section("詳細##env", false)) {
        text3d::EnvAdjust& a = e.adjust;
        const text3d::EnvAdjust& def = kDef.adjust;
        num_key("映り込みの強さ", "物に映り込む景色だけの強さ (拡散と背景は変わりません)", &a.reflection, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f), def.reflection,
                "environment.reflection");
        num_key("拡散の強さ", "金属でない面を照らす、周りの光だけの強さ (映り込みと背景は変わりません)", &a.diffuse,
                percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f), def.diffuse, "environment.diffuse");
        srgb_key("色", "景色に掛ける色。白で元のまま", &a.tint, "environment.color");
        num_key("彩度", "0% で白黒になります", &a.saturation, percent(0.5f, 0.0f, 300.0f).use(0.0f, 200.0f), def.saturation, "environment.saturation");
        num_key("コントラスト", "景色の平均の明るさを中心に、明暗の差を変えます", &a.contrast, percent(0.5f, 0.0f, 300.0f).use(0.0f, 200.0f), def.contrast,
                "environment.contrast");
        num_key("傾き X", "景色を前後に傾けます (回転より先に掛かります)", &a.tilt_x, {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.tilt_x,
                "environment.tilt_x");
        num_key("傾き Z", "景色を左右に傾けます (回転より先に掛かります)", &a.tilt_z, {0.5f, -3600.0f, 3600.0f, "%.1f", "°"}, def.tilt_z,
                "environment.tilt_z");
    }
    EnvironmentBackground& bg = e.background;
    if (!ui::section("背景", true, on_off_summary(bg.show))) return;
    check("背景に出す", "周りの景色を物の後ろに描きます。本体の画像は全面が埋まります (「3D配置」で本体の 3D 空間に置いている間は出ません)", &bg.show);
    if (bg.show) draw_backdrop_note();
    draw_backdrop_settings(BackdropPlace::Compact);
    const auto help = [&bg](const char* text) { return bg.show ? text : "「背景に出す」をオンにすると使えます"; };
    ui::begin_disabled(!bg.show);
    num_key("ぼかし##bg", help("背景の景色だけをぼかします (映り込みは変わりません)"), &bg.blur, percent(0.5f, 0.0f, 100.0f),
            kDef.background.blur, "environment.background.blur");
    num_key("明るさ##bg", help("背景の景色だけの明るさ。100% で映り込みと同じ明るさ"), &bg.brightness, percent(0.5f, 0.0f, 1000.0f).use(0.0f, 200.0f),
            kDef.background.brightness, "environment.background.brightness");
    num_key("不透明度##bg", help("下げると、下のレイヤーが透けて見えます"), &bg.opacity, percent(0.5f, 0.0f, 100.0f),
            kDef.background.opacity, "environment.background.opacity");
    ui::end_disabled();
}

// 霧と光の筋 (M2-54。docs/m2-volume.md)
void draw_fog_inspector() {
    static const Fog kDef;
    Fog& f = g.eval.fog;
    bool on = effect_on(g.eval, SceneEffect::Fog);
    if (!ui::section("霧", true, on_off_summary(on))) return;
    if (check("霧を出す", "シーン全体に霧を掛けます。ライトの光が物で切れた所は、光の筋になります。細かさは「プレビュー」と「出力の品質」の「霧・煙・雲」で選びます", &on)) {
        set_effect_on(g.eval, SceneEffect::Fog, on);
    }
    const auto help = [&f](const char* text) { return unless(f.enabled, "「霧を出す」をオンにすると使えます", text); };
    ui::begin_disabled(!f.enabled);
    const ui::Num rate = ui::Num{0.5f, 0.0f, 1000.0f, "%.0f", "%"}.use(0.0f, 200.0f);
    srgb_key("色", help("霧の粒の色。照らす光の色に掛かります"), &f.color, "fog.color");
    num_key("濃さ", help("1000px 先の物が隠れる割合"), &f.density, {0.2f, 0.0f, 100.0f, "%.1f", "%"}, kDef.density, "fog.density");
    num_key("始まりの距離", help("視点からこの距離までは霧が出ません"), &f.start, {5.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.start, "fog.start");
    num_key("終わりの距離", help("これより遠くには霧がありません。短いほど、光の筋が細かくなります"), &f.range, {10.0f, 1.0f, 100000.0f, "%.0f", "px"}, kDef.range,
            "fog.range");
    ui::end_disabled();
    if (ui::section("高さ##fog")) {
        ui::begin_disabled(!f.enabled);
        num_key("薄くなる高さ", help("「基準の高さ」からこれだけ上がると、ほとんど消えます。0 でどの高さも同じ濃さ"), &f.height_fade,
                {2.0f, 0.0f, 100000.0f, "%.0f", "px"}, kDef.height_fade, "fog.height_fade");
        const bool layered = f.height_fade > 0.0f;
        ui::begin_disabled(!layered);
        num_key("基準の高さ", help(unless(layered, "「薄くなる高さ」が 0 より大きいときに使います", "この高さ (Y) より上ほど薄くなります。床の Y に合わせると、床にたまる霧になります")),
                &f.height_base, {1.0f, 0.0f, 0.0f, "%.0f", "px"}, kDef.height_base, "fog.height_base");
        ui::end_disabled();
        ui::end_disabled();
    }
    if (ui::section("ムラ##fog")) {
        ui::begin_disabled(!f.enabled);
        num_key("強さ##mottle", help("濃い所と薄い所を作ります。0% で一様な霧。上げるほど描くのが重くなります"), &f.noise, {0.5f, 0.0f, 100.0f, "%.0f", "%"}, kDef.noise,
                "fog.noise");
        const bool mottled = f.noise > 0.0f;
        const auto mottle_help = [&](const char* text) { return help(unless(mottled, "ムラの「強さ」が 0% より大きいときに使います", text)); };
        ui::begin_disabled(!mottled);
        num_key("大きさ##mottle", mottle_help("濃い所のまとまりの大きさ"), &f.noise_size, ui::Num{2.0f, 10.0f, 100000.0f, "%.0f", "px"}.use(0.0f, 1000.0f), kDef.noise_size, "fog.noise_size");
        vec3_key("流れ", mottle_help("ムラが動く向きと、1 秒に進む距離 (px/秒)"), &f.noise_speed, {0.5f, 0.0f, 0.0f, "%.0f"}, kDef.noise_speed, "fog.noise_speed");
        num_key("変化", mottle_help("その場で形が変わる速さ。360° で元の形に戻ります"), &f.noise_change, {0.2f, -3600.0f, 3600.0f, "%.0f", "°/秒"}, kDef.noise_change,
                "fog.noise_change");
        ui::end_disabled();
        ui::end_disabled();
    }
    if (ui::section("光##fog")) {
        ui::begin_disabled(!f.enabled);
        num_key("ライトの光", help("ライトが霧を照らす強さ。光の筋の明るさになります。ライトごとの強さは、ライトの設定の「光の筋」で変えます"), &f.light, rate, kDef.light, "fog.light");
        num_key("向きの偏り", help("＋ ほど、光源の方を見たときに霧が明るくなります。0% でどの向きから見ても同じ"), &f.anisotropy, {0.5f, -95.0f, 95.0f, "%.0f", "%"},
                kDef.anisotropy, "fog.anisotropy");
        num_key("周りの光", help("環境と環境光が霧を照らす強さ"), &f.ambient, rate, kDef.ambient, "fog.ambient");
        num_key("発光", help("光がなくても、霧の「色」で光らせる強さ"), &f.glow, rate, kDef.glow, "fog.glow");
        ui::end_disabled();
    }
}

// 描き方の品質の項目 (「出力の品質」と、上の帯の「プレビュー」)。rays: レイトレーシングを選べるか (出力だけ。M2-34)
void draw_quality_rows(RenderQuality& q, bool rays) {
    static const char* const kMsaaNames[] = {"なし", "2倍", "4倍", "8倍"};
    static const int kMsaaValues[] = {1, 2, 4, 8};
    static const char* const kSsaaNames[] = {"なし", "2×2", "3×3"};
    if (rays) {
        static const char* const kRayNames[] = {"なし", "16回", "32回", "64回", "128回", "256回"};  // なし + kRayPassCounts の順
        constexpr auto& kPasses = text3d::kRayPassCounts;
        static_assert(std::size(kRayNames) == kPasses.size() + 1);
        const auto passes_of = [](int i) { return i == 0 ? 0 : text3d::kRayPassCounts[static_cast<std::size_t>(i - 1)]; };
        int at = 0;
        while (at < static_cast<int>(kPasses.size()) && passes_of(at) < q.ray_passes) ++at;
        ui::prop_row("レイトレース",
                     "光線を追って描きます (試作)。物どうしの映り込み、ガラスの屈折、光の回り込みが本物に近くなります。\n"
                     "回数が多いほど粒が減り、その分だけ重くなります");
        const ui::Edit r = ui::combo("##ray_passes", &at, kRayNames, static_cast<int>(std::size(kRayNames)));
        if (r.changed) {
            q.ray_passes = passes_of(at);
            if (at > 0) text3d::win::warm_up_ray_shaders();  // 初めて描くときに待たないように
        }
        track(r);
        if (q.ray_passes > 0) ui::note("エディタの視点には出ません。出力か、ダイアログの「品質」を「常に本番」にすると出ます");
    }
    // レイトレースは縁・影・ぼけも光線で描くので、下の設定は使わない
    const bool raster = !rays || q.ray_passes <= 0;
    const char* const kRasterOnly = "レイトレースが「なし」のときに使います";
    ui::begin_disabled(!raster);
    int idx = 0;
    for (int i = 0; i < 4; ++i) {
        if (kMsaaValues[i] == q.msaa) idx = i;
    }
    ui::prop_row("アンチエイリアス", unless(raster, kRasterOnly, "縁のギザギザを減らします。倍率を上げると重くなります"));
    const ui::Edit a = ui::combo("##msaa", &idx, kMsaaNames, 4);
    if (a.changed) q.msaa = kMsaaValues[idx];
    track(a);
    int ss = std::clamp(q.ssaa, 1, 3) - 1;
    ui::prop_row("高品質の縮小", unless(raster, kRasterOnly, "大きく描いてから縮小して、細かい所をきれいにします。とても重くなります"));
    const ui::Edit b = ui::combo("##ssaa", &ss, kSsaaNames, 3);
    if (b.changed) q.ssaa = ss + 1;
    track(b);
    static const char* const kShadowNames[] = {"1024", "2048", "4096"};
    int sm = q.shadow_map <= 1024 ? 0 : (q.shadow_map <= 2048 ? 1 : 2);
    ui::prop_row("影の解像度", unless(raster, kRasterOnly, "ライトの影の細かさ (px)。上げると縁がきれいになり、GPU のメモリを多く使います"));
    const ui::Edit c = ui::combo("##shadow_map", &sm, kShadowNames, 3);
    if (c.changed) q.shadow_map = 1024 << sm;
    track(c);
    static const char* const kCrystalNames[] = {"軽い", "標準", "高品質"};  // CrystalQuality の順
    combo_enum("クリスタル",
               unless(raster, kRasterOnly,
               "クリスタルやガラスなど、光が通る質感の描き方。「軽い」は表面だけから計算します。\n"
               "「標準」は中の屈折と反射をたどり、奥の面や後ろの物が曲がって見えます。\n"
               "「高品質」はさらに細かくたどり、分散の虹も出します。画面に大きく写るほど重くなるので、出力向きです。\n"
               "エディタで動かしている間は、軽く描きます"),
               &q.crystal, kCrystalNames, kCrystalQualityCount);
    static const char* const kReflectionNames[] = {"なし", "標準", "高品質"};  // ReflectionQuality の順
    combo_enum("映り込み",
               unless(raster, kRasterOnly,
               "金属やつやのある面に、ほかのオブジェクトを映します。「なし」は周りの環境だけが映ります。\n"
               "「高品質」は映った縁がなめらかになり、映った金属の中にもほかのオブジェクトが映ります。\n"
               "エディタで動かしている間は、軽く描きます"),
               &q.reflection, kReflectionNames, kReflectionQualityCount);
    static const char* const kFogNames[] = {"軽い", "標準", "高品質"};  // FogQuality の順
    static_assert(std::size(kFogNames) == kFogQualityCount);
    ui::end_disabled();  // 霧・煙・雲はレイトレースでも使う
    combo_enum("霧・煙・雲",
               "霧と光の筋、煙・雲の細かさ。上げるほど光の筋の縁や煙の輪郭がくっきりし、GPU のメモリを多く使います。\n"
               "どれも出していないシーンでは、どれを選んでも重さは同じです。エディタで動かしている間は「軽い」で描きます",
               &q.fog, kFogNames, kFogQualityCount);
    ui::begin_disabled(!raster);
    static const char* const kDofNames[] = {"軽い", "標準", "高品質"};  // DofQuality の順
    combo_enum("被写界深度",
               unless(raster, kRasterOnly,
               "ぼけの描き方。「軽い」は約半分の重さで、大きくぼけた光に輪の模様が少し出ます。\n"
               "「高品質」はレンズの位置をずらして何十回も描いて平均します。手前のぼけの裏や、重なった物の縁が正しくなります。\n"
               "描く回数だけ重くなるので、出力向きです。エディタで動かしている間は「標準」で描きます (縁もなめらかになるので、アンチエイリアスと高品質の縮小は使いません)"),
               &q.dof, kDofNames, kDofQualityCount);
    if (q.dof == DofQuality::High) {
        static const char* const kViewNames[] = {"19回", "37回", "61回", "91回"};  // kDofLensViewCounts の順
        constexpr auto& kViews = text3d::kDofLensViewCounts;
        static_assert(std::size(kViewNames) == kViews.size());
        int at = 0;
        while (at + 1 < static_cast<int>(kViews.size()) && kViews[static_cast<std::size_t>(at)] < q.dof_views) ++at;
        ui::prop_row("描く回数", "多いほどなめらかで、重くなります。大きくぼかすときは増やします");
        const ui::Edit d = ui::combo("##dof_views", &at, kViewNames, static_cast<int>(kViews.size()));
        if (d.changed) q.dof_views = kViews[static_cast<std::size_t>(at)];
        track(d);
    }
    ui::end_disabled();
}

void draw_settings_inspector() {
    static const Settings kDef;
    Settings& s = g.eval.settings;
    if (ui::section("大きさと時間")) {
        int size[2] = {s.width, s.height};
        const int size_def[2] = {kDef.width, kDef.height};
        ui::prop_row("大きさ", "出力する画像の幅と高さ");
        const ui::Edit c = ui::drag_int2("##size", size, 1.0f, 16, text3d::win::kMaxTextureSize, "px", size_def);
        if (c.changed) {
            s.width = size[0];
            s.height = size[1];
        }
        track(c);
        float fps = static_cast<float>(s.fps);
        if (num("フレームレート", "1 秒あたりのフレーム (コマ) の数", &fps, {0.1f, 1.0f, 240.0f, "%.2f", "fps"},
                static_cast<float>(kDef.fps))) {
            s.fps = fps;
        }
        float dur = static_cast<float>(s.duration);
        if (num("長さ", "シーンの長さ。再生はこの長さで先頭に戻ります", &dur, {0.05f, 0.0f, 3600.0f, "%.2f", "秒"},
                static_cast<float>(kDef.duration))) {
            s.duration = dur;
        }
        if (ui::button("本体のシーンに同期", "大きさとフレームレートを本体のシーンと同じにします")) {
            const Settings h = host_settings();
            s.width = h.width;
            s.height = h.height;
            s.fps = h.fps;
            track(true);
        }
    }
    if (ui::section("出力の品質", false)) draw_quality_rows(g.eval.render.final, true);
}

void draw_controls_inspector() {
    ui::note("本体の「コントロール1〜4」のトラックバーで、シーンの好きな値を動かせます。"
             "値 = ずらし + 倍率 × コントロールの値 (キーより優先)");
    static const Control kDef;
    static const ControlBinding kBind;
    std::vector<Control>& cs = g.eval.controls;
    const std::vector<std::string>& targets = cached_targets();
    int remove = -1;
    for (std::size_t i = 0; i < cs.size() && i < kControlCount; ++i) {
        Control& c = cs[i];
        ImGui::PushID(static_cast<int>(i));
        char title[48];
        std::snprintf(title, sizeof(title), "コントロール%d###control", static_cast<int>(i) + 1);
        if (!ui::section(title)) {
            ImGui::PopID();
            continue;
        }
        if (g.has_host_time) {
            char buf[48];
            std::snprintf(buf, sizeof(buf), "本体の値: %.2f", static_cast<double>(g.host_time.controls[i]));
            ui::note(buf);
        }
        text_row("名前", nullptr, &c.name);
        num("既定値", "本体がまだ描いていないときに使う値", &c.default_value, {0.1f, 0.0f, 0.0f, "%.2f"}, kDef.default_value);
        float range[2] = {c.min, c.max};
        const float range_def[2] = {kDef.min, kDef.max};
        ui::prop_row("範囲", "本体の値をこの範囲に収めます (最小・最大)");
        const ui::Edit rc = ui::drag_float2("##range", range, {0.1f, 0.0f, 0.0f, "%.2f"}, range_def);
        if (rc.changed) {
            c.min = range[0];
            c.max = range[1];
        }
        track(rc);
        for (std::size_t b = 0; b < c.bindings.size(); ++b) {
            ControlBinding& bd = c.bindings[b];
            ImGui::PushID(static_cast<int>(b));
            ui::prop_row("動かす値", "このコントロールで動かすシーンの値");
            if (ui::begin_combo("##target", cached_label(bd.target).c_str())) {
                for (const std::string& t : targets) {
                    if (ui::menu_item(cached_label(t).c_str(), nullptr, t == bd.target) && t != bd.target) {
                        bd.target = t;
                        bd.index = 0;
                        track(true);
                    }
                }
                ui::end_combo();
            }
            const int dims = property_info(g.eval, bd.target).dims;
            if (dims > 1) {
                int axis = std::clamp(bd.index, 0, dims - 1);
                ui::prop_row("成分", "X・Y・Z のどれを動かすか");
                const ui::Edit e = ui::combo("##axis", &axis, kAxisNames, dims);
                if (e.changed) bd.index = axis;
                track(e);
            }
            num("倍率", "コントロールの値に掛ける数", &bd.scale, {0.01f, 0.0f, 0.0f, "%.3f"}, kBind.scale);
            num("ずらし", "掛けた後に足す数", &bd.offset, {0.1f, 0.0f, 0.0f, "%.2f"}, kBind.offset);
            const bool drop = ui::small_button("割り当てを解除");
            ImGui::PopID();
            if (drop) {
                c.bindings.erase(c.bindings.begin() + static_cast<std::ptrdiff_t>(b));
                track(true);
                break;
            }
        }
        if (ui::button("値を割り当て") && !targets.empty()) {
            ControlBinding bd;
            bd.target = targets.front();
            c.bindings.push_back(bd);
            track(true);
        }
        ImGui::SameLine();
        if (ui::button("コントロールを削除", "後ろのコントロールは番号が 1 つずつ前に詰まります")) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) {
        cs.erase(cs.begin() + remove);
        track(true);
    }
    if (cs.size() < kControlCount && ui::button("コントロールを追加")) {
        Control c;
        c.id = make_unique_id(g.eval, "k");
        c.name = "コントロール" + std::to_string(cs.size() + 1);
        cs.push_back(c);
        track(true);
    }
}

}  // namespace scene3d::plugin::editor
