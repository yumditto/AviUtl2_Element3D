// 「エディタの設定」の「プリセット」のページ: 参照先 (プリセットや素材を探す場所) を足す・並べ替える・保存先を選ぶ (M2-71。docs/code-map.md)
//
// ここは設定 (g.settings.presets) を変えるだけ。読み直すのは update_presets (editor_presets.cpp)、ファイルに書くのは save_preferences
#include "editor_internal.hpp"

#include <algorithm>
#include <cmath>

#include "common.hpp"
#include "image_file.hpp"
#include "preset_hub.hpp"
#include "scene3d/asset_path.hpp"

namespace scene3d::plugin::editor {

namespace {

constexpr const char* kPlacePayload = "SCENE3D_PLACE";  // 並べ替えで運ぶ参照先 (中身は場所)
constexpr const char* kDropHint = "フォルダやファイルを、エクスプローラーからここへドラッグしても足せます";
constexpr int kSamples = 5;  // 「一覧での見え方」の数

struct Tab {
    PresetKind kind;
    const char* name;
    const char* help;
};
constexpr Tab kTabs[] = {
    {PresetKind::Material, "質感", "読めるもの: 自作のプリセット・PBR セットの画像 (color・normal・roughness などの名前) が入ったフォルダ"},
    {PresetKind::Model, "モデル", "読めるもの: 自作のプリセット・glTF・GLB・OBJ・SVG"},
    {PresetKind::Environment, "環境マップ", "読めるもの: 自作のプリセット・HDR・EXR・PNG・JPG などの画像"},
};
static_assert(std::size(kTabs) == kPresetKinds);

std::string g_picked;   // 選んでいる参照先 (空 = いつもの場所)
std::string g_message;  // 足した・足せなかった知らせ (ドラッグの説明の所に出す)
bool g_message_warn = false;
bool g_accepting = false;  // エクスプローラーからのドラッグを受け取っている

void say(std::string text, bool warn) {
    g_message = std::move(text);
    g_message_warn = warn;
    request_frame();
}

void add_places(PresetKind kind, const std::vector<std::wstring>& paths) {
    PresetPlaces& places = g.settings.places(kind);
    std::vector<std::string> added, listed, refused;
    for (const std::wstring& path : paths) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        PresetPlace place;
        place.path = normalize_path(u8(path));
        place.folder = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
        const std::string name = place_name(place.path), where = place.path;
        if (!place.folder && !is_preset_file_name(kind, place.path)) {
            refused.push_back(name);
        } else if (add_preset_place(places, std::move(place), usual_place(kind).path)) {
            added.push_back(name);
            g_picked = where;
        } else {
            listed.push_back(name);
            g_picked = path_key(where) == path_key(usual_place(kind).path) ? std::string() : where;
        }
    }
    if (!refused.empty()) return say("「" + refused.front() + "」" + (refused.size() > 1 ? "など " + count_text(refused.size()) + " 個" : "") + "は、ここでは読めない種類のファイルです", true);
    if (!added.empty()) return say(added.size() == 1 ? "「" + added.front() + "」を足しました" : count_text(added.size()) + " 個を足しました", false);
    if (!listed.empty()) say("「" + listed.front() + "」は、もう一覧にあります", true);
}

void choose_folder_later(PresetKind kind) {
    later([kind] {
        std::wstring folder;
        if (choose_folder(g.hwnd, L"プリセットの参照先に足すフォルダ", folder)) add_places(kind, {folder});
    });
}
void choose_files_later(PresetKind kind) {
    later([kind] {
        const wchar_t* const filter = kind == PresetKind::Model ? kModelFileFilter : text3d::win::kImageFileFilter;
        std::vector<std::wstring> files;
        if (choose_open_paths(g.hwnd, L"プリセットの参照先に足すファイル", filter, files)) add_places(kind, files);
    });
}

const PresetGroup* group_at(const PresetShelf& shelf, const std::string& path) {
    for (const PresetGroup& group : shelf.groups().list) {
        if (path_key(group.source.path) == path_key(path)) return &group;
    }
    return nullptr;
}

// 行の下の文。warn: 注意の色にする
std::string place_note(const PresetPlace* place, const PresetGroup* group, bool save, bool& warn) {
    const std::string reach = !place             ? std::string(kUsualPlaceName)
                              : !place->folder   ? std::string("ファイル")
                              : place->depth > 0 ? std::to_string(place->depth) + " 段下まで"
                                                 : std::string("この中だけ");
    if (!group) return "オフ・" + reach;
    const PlaceContents* c = group->contents.get();
    if (!c || c->state == PlaceContents::State::Unread || c->state == PlaceContents::State::Reading) {
        return "読んでいます… " + count_text(c ? c->found : 0) + " 件";
    }
    if (c->state == PlaceContents::State::Missing) {
        warn = true;
        return "見つかりません。つなぐと一覧に戻ります";
    }
    if (save && !c->write_error.empty()) {
        warn = true;
        return "保存できません: " + c->write_error;
    }
    if (c->found > c->items.size()) {
        warn = true;
        return count_text(c->found) + " 件のうち " + count_text(c->items.size()) + " 件を読みました・" + reach;
    }
    if (c->cut) {
        warn = true;
        return "フォルダが多すぎるため、途中までの " + count_text(c->items.size()) + " 件です・" + reach;
    }
    const std::string count = count_text(c->items.size()) + " 件";
    if (!place) return reach + "・" + count;
    return place->folder || c->items.size() != 1 ? count + "・" + reach : reach;
}

// 保存先に選べない理由 (選べれば空)
std::string save_block(const PresetPlace& place, const PresetGroup* group) {
    if (!place.folder) return "保存先にできるのは、フォルダだけです";
    if (!group) return "オンにすると、保存先に選べます";
    const PlaceContents* c = group->contents.get();
    if (!c || c->state == PlaceContents::State::Unread) return "読み終わると選べます";
    if (c->state == PlaceContents::State::Missing) return "見つからないので、保存先にできません";
    return c->write_error;
}

// 今の場所は、本体のデータのフォルダから下だけを出す (全部は、マウスを乗せると出る)
std::string short_usual(const std::string& path) {
    const std::size_t at = path_key(path).rfind("plugin\\scene3d");
    return at == std::string::npos ? path : path.substr(at);
}

struct Change {
    enum class What { None, Toggle, SaveHere, Remove, Move } what = What::None;
    std::string path;  // 空 = いつもの場所
    std::size_t from = 0, to = 0;
};

void row_menu(PresetKind kind, const PresetPlaces& places, const PresetPlace* place, const PresetGroup* group, const std::string& where, Change& change) {
    if (!ui::begin_menu("##menu")) return;
    const std::string path = place ? place->path : std::string();
    const bool save = place ? places.save_place() == place : !places.save_place();
    const std::string why = save ? "今の保存先です" : place ? save_block(*place, group) : std::string();
    if (ui::command("保存先にする", nullptr, why.empty() ? "新しいプリセットを、ここに保存します" : why.c_str(), why.empty())) change = {Change::What::SaveHere, path};
    if (ui::command("場所を開く", nullptr, where.c_str())) {
        place || !where.empty() ? open_place_later(where, !place || place->folder) : open_save_place_later(kind);
    }
    if (place) {
        const std::size_t at = static_cast<std::size_t>(place - places.added.data());
        ui::menu_separator();
        if (ui::command("上へ", nullptr, at > 0 ? nullptr : "いつもの場所の次が、一番上です", at > 0)) change = {Change::What::Move, path, at, at - 1};
        const bool below = at + 1 < places.added.size();
        if (ui::command("下へ", nullptr, below ? nullptr : "一番下にあります", below)) change = {Change::What::Move, path, at, at + 1};
        ui::menu_separator();
        if (ui::command("一覧から外す", nullptr, "ファイルは消しません")) change = {Change::What::Remove, path};
    }
    ui::end_menu();
}

void apply(PresetPlaces& places, const Change& change) {
    PresetPlace* place = change.path.empty() ? nullptr : places.find(change.path);
    if (change.what == Change::What::None || (!change.path.empty() && !place)) return;
    switch (change.what) {
        case Change::What::None: return;
        case Change::What::Toggle: {
            bool& on = place ? place->on : places.usual_on;
            on = !on;
            const bool save = place ? place == places.save_place() : !places.save_place();
            if (save && !on) return say("保存先をオフにしました。新しいプリセットは保存できますが、一覧には出ません", true);
            break;
        }
        case Change::What::SaveHere:
            places.save_to = change.path;
            return say("新しいプリセットを「" + (place ? place_name(place->path) : std::string(kUsualPlaceName)) + "」に保存します", false);
        case Change::What::Remove: {
            const std::string name = place_name(place->path);
            const bool save = place == places.save_place();
            remove_preset_place(places, change.path);
            g_picked.clear();
            return say("「" + name + "」を一覧から外しました (ファイルは消していません)" + (save ? "。保存先は、いつもの場所に戻りました" : ""), false);
        }
        case Change::What::Move: move_preset_place(places, change.from, change.to); break;
    }
    say({}, false);
}

// 参照先の行 (一番上はいつもの場所)
Change draw_rows(PresetKind kind, const PresetPlaces& places, const PresetShelf& shelf) {
    Change change;
    const std::string usual = usual_place(kind).path;
    std::vector<std::pair<ImVec2, ImVec2>> boxes;  // 足した場所の行の四角
    const float gap = ui::px(ui::kPlaceGap);
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, gap);
    const auto row = [&](const PresetPlace* place) {
        const std::string where = place ? place->path : usual, path = place ? place->path : std::string();
        const PresetGroup* group = group_at(shelf, where);
        ui::PlaceRow r;
        const std::string shown = place ? where : where.empty() ? std::string("(場所が分かりません)") : short_usual(where);
        r.folder = !place || place->folder;
        r.path = shown.c_str();
        r.save = place ? place == places.save_place() : !places.save_place();
        const std::string note = place_note(place, group, r.save, r.warn);
        r.note = note.c_str();
        r.busy = group && (!group->contents || group->contents->state == PlaceContents::State::Unread || group->contents->state == PlaceContents::State::Reading);
        r.on = group != nullptr;
        r.weak = !group || place_lost(*group);
        r.selected = path_key(g_picked) == path_key(path);
        if (place) {
            r.drag_type = kPlacePayload;
            r.drag_payload = path;
        }
        const ui::PlaceRowResult hit = ui::place_row(where.c_str(), r);
        if (place) boxes.emplace_back(hit.mn, hit.mx);
        ImGui::PushID(where.c_str());
        if (hit.pressed || hit.menu) g_picked = path;
        if (hit.menu) ui::open_menu("##menu");
        row_menu(kind, places, place, group, where, change);
        ImGui::PopID();
        if (hit.toggled) change = {Change::What::Toggle, path};
        if (hit.opened) place ? open_place_later(where, place->folder) : open_place_later(to_utf8(usual_preset_folder(kind)), true);
    };
    row(nullptr);
    for (const PresetPlace& p : places.added) row(&p);
    ImGui::PopStyleVar();

    // 並べ替え: 行の上半分 = その前、下半分 = その後ろ
    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    if (!payload || !payload->IsDataType(kPlacePayload)) return change;
    const std::string_view moved(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
    const std::size_t count = places.added.size();
    std::size_t from = 0;
    while (from < count && places.added[from].path != moved) ++from;
    if (from == count) return change;
    for (std::size_t i = 0; i < count; ++i) {
        const auto [mn, mx] = boxes[i];
        bool dropped = false;
        ImGui::PushID(static_cast<int>(i));
        const ui::DropSpot spot = ui::drop_spot("##drop", kPlacePayload, ImVec2(mn.x, mn.y - gap * 0.5f), ImVec2(mx.x, mx.y + gap * 0.5f), mx.y - mn.y + gap, false, nullptr, &dropped);
        ImGui::PopID();
        if (spot == ui::DropSpot::None) continue;
        const std::size_t slot = i + (spot == ui::DropSpot::After ? 1u : 0u), to = slot > from ? slot - 1 : slot;
        if (to == from) continue;
        ui::drop_line(mn.x, mx.x, spot == ui::DropSpot::After ? mx.y + gap * 0.5f : mn.y - gap * 0.5f);
        if (dropped) change = {Change::What::Move, places.added[from].path, from, to};
    }
    ui::drag_scroll(kPlacePayload);
    return change;
}

// 選んでいる参照先の設定
Change draw_picked(PresetPlaces& places, PresetPlace* place, const PresetGroup* group) {
    Change change;
    if (!place) {
        if (places.save_place()) {
            ui::prop_row("保存先", "新しいプリセットを、ここに保存します (画像・モデルのファイルごと)。保存先のプリセットだけ、名前の変更と削除ができます");
            bool save = false;
            if (ui::check("##save", &save)) change.what = Change::What::SaveHere;
        }
        return change;
    }
    const bool is_save = place == places.save_place();
    const std::string why = is_save ? std::string() : save_block(*place, group);
    ui::prop_row("保存先", why.empty() ? "新しいプリセットを、ここに保存します (画像・モデルのファイルごと)。保存先のプリセットだけ、名前の変更と削除ができます" : why.c_str());
    ui::begin_disabled(!why.empty());
    bool save = is_save;
    if (ui::check("##save", &save)) change = {Change::What::SaveHere, save ? place->path : std::string()};
    if (!why.empty()) ui::help(why.c_str());
    ui::end_disabled();
    if (place->folder) {
        ui::prop_row("見る深さ", "フォルダの何段下まで探すか。0 なら、そのフォルダの中だけ。深くすると、読む時間が長くなります。保存先は、1 段は必ず見ます");
        static const ui::SegmentItem kDepths[] = {{"0"}, {"1"}, {"2"}, {"3"}, {"4"}, {"5"}};
        static_assert(std::size(kDepths) == kMaxPlaceDepth + 1);
        ui::segmented("##depth", &place->depth, kDepths, static_cast<int>(std::size(kDepths)), ImGui::GetContentRegionAvail().x);
    }
    if (ui::button("一覧から外す", "この参照先を一覧から外します (ファイルは消しません)")) change = {Change::What::Remove, place->path};
    return change;
}

// 一覧に何も出ない理由
const char* why_empty(const PresetShelf& shelf, const PresetGroup* group) {
    if (!group) return "オフの参照先は、一覧に出ません";
    if (place_lost(*group)) return "見つかりません";
    if (!group->contents || group->contents->state != PlaceContents::State::Ready) return "読んでいます…";
    if (group->contents->items.empty()) return "読める物がありません";
    // 読めた物があるのに出ない: 上限に達したか、先の参照先に同じ物がある
    return shelf.groups().found > shelf.groups().shown ? "一覧に出せる数の上限に達しました。上の行へドラッグすると、先に出ます" : "同じ物が、先の参照先に出ています";
}

// 選んでいる参照先の、初めの何個か
void draw_samples(PresetKind kind, const PresetShelf& shelf, const PresetGroup* group, const std::string& name) {
    const std::string sub = name + "  " + (group ? place_state(*group, group->items.size()) : std::string("オフ"));
    ui::list_heading("一覧での見え方", sub.c_str());
    if (!group || group->items.empty()) {
        ui::note(why_empty(shelf, group));
        return;
    }
    const float gap = ui::px(ui::space::s), w = std::floor((ImGui::GetContentRegionAvail().x - gap * static_cast<float>(kSamples - 1)) / static_cast<float>(kSamples));
    const ImVec2 image(w, kind == PresetKind::Environment ? std::floor(w * 0.5f) : w);
    ui::CellGrid grid(ui::thumbnail_cell_size(image), gap, kSamples);
    grid.cells(std::min(static_cast<int>(group->items.size()), kSamples), [&](int i) {
        const PresetItem& p = *group->items[static_cast<std::size_t>(i)];
        const PresetThumbnails::Thumb thumb = item_thumb(kind, p, w - ui::px(ui::space::xs) * 2.0f);
        const std::string help = p.name() + "\n" + (thumb.error.empty() ? p.file : thumb.error);
        ui::thumbnail_cell("##cell", thumb.tex, image, p.name().c_str(), thumb.error.empty() ? item_mark(p) : "(読めません)", false, help.c_str());
    });
}

}  // namespace

void draw_presets_page() {
    if (!g_accepting) {
        DragAcceptFiles(g.hwnd, TRUE);
        g_accepting = true;
        g_message.clear();
    }
    // 上の行: 種類と、足すボタン
    int tab = static_cast<int>(std::find_if(std::begin(kTabs), std::end(kTabs), [](const Tab& t) { return t.kind == g.places_kind; }) - std::begin(kTabs));
    ui::SegmentItem items[std::size(kTabs)];
    float widest = 0.0f;
    for (std::size_t i = 0; i < std::size(kTabs); ++i) {
        items[i] = {kTabs[i].name, nullptr, kTabs[i].help};
        widest = std::max(widest, ui::button_width(kTabs[i].name));
    }
    const float gap = ui::px(ui::space::s), add_folder = ui::primary_button_width("フォルダ"), add_file = ui::button_width("＋ ファイル");
    const float right = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x;
    if (ui::segmented("##kind", &tab, items, static_cast<int>(std::size(items)), widest * static_cast<float>(std::size(items)))) {
        if (g.places_kind != kTabs[tab].kind) {
            g.places_kind = kTabs[tab].kind;
            g_picked.clear();
            g_message.clear();
        }
    }
    const PresetKind kind = g.places_kind;
    ui::same_line_or_wrap(add_folder + gap + add_file, gap);
    ImGui::SetCursorPosX(std::max(right - add_folder - gap - add_file, ImGui::GetCursorPosX()));
    if (ui::primary_button("##folder", ui::Icon::Plus, "フォルダ", "フォルダを参照先に足します (中のフォルダも、見る深さまで探します)")) choose_folder_later(kind);
    ImGui::SameLine(0.0f, gap);
    if (ui::button("＋ ファイル", "ファイルを 1 つずつ参照先に足します (いくつでも選べます)")) choose_files_later(kind);

    PresetPlaces& places = g.settings.places(kind);
    const PresetShelf& shelf = show_shelf(kind);
    if (!g_picked.empty() && !places.find(g_picked)) g_picked.clear();
    Change change = draw_rows(kind, places, shelf);
    if (g_message.empty()) {
        ui::note(kDropHint);
    } else {
        g_message_warn ? ui::warn(g_message.c_str()) : ui::note(g_message.c_str());
    }
    if (const std::string cut = cut_note(shelf.groups()); !cut.empty()) ui::warn(cut.c_str());

    PresetPlace* place = g_picked.empty() ? nullptr : places.find(g_picked);
    const std::string where = place ? place->path : usual_place(kind).path;
    const PresetGroup* group = group_at(shelf, where);
    const std::string name = place ? place_name(place->path) : std::string(kUsualPlaceName);
    if (place || places.save_place()) ui::list_heading("選んだ参照先", name.c_str());
    if (const Change c = draw_picked(places, place, group); c.what != Change::What::None) change = c;
    draw_samples(kind, shelf, group, name);
    apply(places, change);
}

void leave_presets_page() {
    if (!g_accepting) return;
    g_accepting = false;
    DragAcceptFiles(g.hwnd, FALSE);
}

void drop_places(HDROP drop) {
    std::vector<std::wstring> paths;
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        std::wstring path(DragQueryFileW(drop, i, nullptr, 0), L'\0');
        DragQueryFileW(drop, i, path.data(), static_cast<UINT>(path.size() + 1));
        paths.push_back(std::move(path));
    }
    DragFinish(drop);
    if (g_accepting && !paths.empty()) add_places(g.places_kind, paths);
}

}  // namespace scene3d::plugin::editor
