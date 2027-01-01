// 追加メニュー: 分類・検索・最近足した物から選んで、オブジェクトを足す (M2-65。docs/code-map.md)
//
// 開くのは「追加」のボタン・Shift+A・右クリックの「オブジェクトを追加」の 3 つで、どれも open_add_menu。
// 何が並ぶか (名前・分類・別名・説明) は core の表 (add_catalog.cpp)。ここは、その絵 (kind_icon) と足す関数 (add_item_later) を結ぶ
#include "editor_internal.hpp"

#include <algorithm>

#include "common.hpp"

namespace scene3d::plugin::editor {

ui::Icon kind_icon(ObjectType type, int kind) {
    using enum ui::Icon;
    constexpr ui::Icon kSolids[kBasicShapeKindCount] = {Box, Sphere, Cylinder, Cone, Plane, Torus, Gem, Quartz};
    constexpr ui::Icon kProfiles[kProfileKindCount] = {Rectangle, Ellipse, Polygon, Star, Heart, Path};
    constexpr ui::Icon kLights[kLightTypeCount] = {LightSun, LightPoint, LightSpot, LightArea, LightAmbient};
    constexpr ui::Icon kVolumes[kVolumePresetCount] = {Smoke, Cloud};
    constexpr ui::Icon kMotes[kMotesPresetCount] = {Dust, Glow, Snow};
    const auto pick = [kind](const auto& icons) { return icons[static_cast<std::size_t>(std::clamp(kind, 0, static_cast<int>(std::size(icons)) - 1))]; };
    switch (type) {
        case ObjectType::Shape: return pick(kSolids);
        case ObjectType::Extrude: return pick(kProfiles);
        case ObjectType::Revolve: return Revolve;
        case ObjectType::Sweep: return kind == 1 ? Helix : Sweep;
        case ObjectType::Text: return Text;
        case ObjectType::Model: return Model;
        case ObjectType::Light: return pick(kLights);
        case ObjectType::Camera: return Camera;
        case ObjectType::Volume: return pick(kVolumes);
        case ObjectType::Motes: return pick(kMotes);
        case ObjectType::Empty: break;
    }
    return kind == 1 ? Boolean : Folder;
}

ui::Icon object_icon(const Object& o) {
    int kind = 0;
    switch (o.type) {
        case ObjectType::Shape: kind = static_cast<int>(o.shape.kind); break;
        case ObjectType::Extrude: kind = static_cast<int>(o.extrude.kind); break;
        case ObjectType::Light: kind = static_cast<int>(o.light.type); break;
        case ObjectType::Volume: kind = static_cast<int>(VolumePreset::Cloud); break;  // 煙と雲は、足した後は同じ物
        case ObjectType::Empty: kind = o.boolean ? 1 : 0; break;
        case ObjectType::Text:
        case ObjectType::Model:
        case ObjectType::Revolve:
        case ObjectType::Sweep:
        case ObjectType::Camera:
        case ObjectType::Motes: break;
    }
    return kind_icon(o.type, kind);
}

namespace {

ObjectKind item_kind(const AddItem& item) {
    switch (item.type) {
        case ObjectType::Light: return ObjectKind::Light;
        case ObjectType::Camera: return ObjectKind::Camera;
        case ObjectType::Empty: return item.kind == 1 ? ObjectKind::BooleanGroup : ObjectKind::Group;
        default: return ObjectKind::Solid;
    }
}

void add_item_later(const AddItem& item) {
    switch (item.type) {
        case ObjectType::Shape: add_shape_later(static_cast<BasicShapeKind>(item.kind)); break;
        case ObjectType::Extrude: add_extrude_later(static_cast<ProfileKind>(item.kind)); break;
        case ObjectType::Revolve: add_revolve_later(); break;
        case ObjectType::Sweep: item.kind == 1 ? add_helix_later() : add_sweep_later(); break;
        case ObjectType::Text: item.kind == 1 ? add_dialog_text_later() : add_text_later(); break;
        case ObjectType::Model: add_model_later(); break;
        case ObjectType::Light: add_light_later(static_cast<LightType>(item.kind)); break;
        case ObjectType::Camera: add_camera_later(); break;
        case ObjectType::Volume: add_volume_later(static_cast<VolumePreset>(item.kind)); break;
        case ObjectType::Motes: add_motes_later(static_cast<MotesPreset>(item.kind)); break;
        case ObjectType::Empty: add_group_later(item.kind == 1); break;
    }
}

const char* const kTextAddedHelp = "3Dテキスト (ダイアログ) は 1 つだけです。もう追加しています";
constexpr std::string_view kModelId = "model:";  // 「最近」に残す、モデルの一覧の物 (後ろに preset.json かファイルのパス)

// メニューに並べる 1 つ: 表の物か、モデルの一覧の物 (自作のプリセット・フォルダに置いたファイル)
struct Entry {
    const AddItem* item = nullptr;
    PresetItemPtr model;        // モデルの一覧の物
    const char* place = "";     // その参照先 (見出し。参照先が 1 つだけなら空)

    std::string id() const { return item ? std::string(item->id) : std::string(kModelId) + model->key(); }
    const char* heading() const { return item ? item->heading : place; }
    bool enabled() const { return !item || item->type != ObjectType::Text || item->kind != 1 || !find_object(g.scene, kTextObjectId); }
    ui::MenuCell cell() const {
        ui::MenuCell c{};
        c.enabled = enabled();
        if (item) {
            c.icon = kind_icon(item->type, item->kind);
            c.icon_color = kind_style(item_kind(*item)).icon;
            c.name = item->name;
            c.help = c.enabled ? item->help : kTextAddedHelp;
        } else {
            c.icon = ui::Icon::Model;
            c.icon_color = kind_style(ObjectKind::Solid).icon;
            c.name = model->name().c_str();
            c.help = model->file.c_str();
        }
        return c;
    }
};

// 「最近」の名前から。もう無い物 (消したプリセット・つながっていない参照先の物) なら nullopt
std::optional<Entry> recent_entry(const std::string& id) {
    if (const AddItem* item = find_add_item(id)) return Entry{item, nullptr, ""};
    if (!id.starts_with(kModelId)) return std::nullopt;
    const PresetItemPtr p = g.shelf(PresetKind::Model).find(std::string_view(id).substr(kModelId.size()));
    return p ? std::optional(Entry{nullptr, p, ""}) : std::nullopt;
}

enum class Zone { Grid, Categories, Recent };

struct Menu {
    bool opening = false;
    std::optional<ImVec2> at;  // 左上の場所 (無ければマウスの所)
    std::string query;
    AddCategory category = AddCategory::Shape;
    // キーボードで選んでいる所
    Zone zone = Zone::Grid;
    int cursor = 0;  // 格子の中の番号
    int recent = 0;
    bool follow = false;  // 選んでいるマスが見えるように流す (キーで動いたとき)
} menu;

// 今並べる物。検索中は、分類をまたいで合うものだけ
std::vector<Entry> entries() {
    std::vector<Entry> out;
    const PresetGroups& models = g.shelf(PresetKind::Model).groups();
    const SearchQuery query(menu.query);
    if (!query.empty()) {
        for (const AddItem* item : search_add_items(query)) out.push_back({item, nullptr, ""});
        for (const PresetGroup& group : models.list) {
            for (const PresetItemPtr& p : group.items) {
                if (query.match({&p->search, &add_category_search(AddCategory::Model)})) out.push_back({nullptr, p, ""});
            }
        }
        return out;
    }
    for (const AddItem& item : add_items()) {
        if (item.category == menu.category) out.push_back({&item, nullptr, ""});
    }
    if (menu.category != AddCategory::Model) return out;
    for (const PresetGroup& group : models.list) {
        for (const PresetItemPtr& p : group.items) out.push_back({nullptr, p, models.list.size() > 1 ? group.name.c_str() : ""});
    }
    return out;
}

void show_category(AddCategory category) {
    menu.query.clear();
    menu.cursor = 0;
    menu.follow = true;
    menu.category = category;
}

void choose(const Entry& e) {
    if (!e.enabled()) {
        notify(from_utf8(kTextAddedHelp));
        return;
    }
    remember_added(g.arrange.recent_adds, e.id());
    g.outliner_query.clear();  // 足した物が、一覧の絞り込みで隠れないように
    if (e.item) {
        add_item_later(*e.item);
    } else {
        add_model_item_later(e.model->key());
    }
    ui::close_menu();
}

// 矢印・Tab・Enter・Esc。sections: 見出しごとのマスの数
void handle_keys(const ui::MenuKeys& keys, const std::vector<Entry>& list, std::span<const int> sections, std::span<const Entry> recent) {
    const bool searching = !menu.query.empty();
    const int categories = kAddCategoryCount, now = static_cast<int>(menu.category);
    const auto turn = [&](int step) { show_category(static_cast<AddCategory>((now + step + categories) % categories)); };
    if (keys.escape) {
        if (searching) {
            menu.query.clear();
            menu.cursor = 0;
        } else {
            ui::close_menu();
        }
        return;
    }
    if (keys.enter) {
        if (menu.zone == Zone::Recent && menu.recent < static_cast<int>(recent.size())) {
            choose(recent[static_cast<std::size_t>(menu.recent)]);
        } else if (menu.zone == Zone::Categories) {
            menu.zone = Zone::Grid;
        } else if (menu.cursor < static_cast<int>(list.size())) {
            choose(list[static_cast<std::size_t>(menu.cursor)]);
        }
        return;
    }
    if (keys.tab != 0 && !searching) {
        turn(keys.tab);
        menu.zone = Zone::Grid;
        return;
    }
    if (keys.dx == 0 && keys.dy == 0) return;
    switch (menu.zone) {
        case Zone::Categories:
            if (keys.dy != 0) turn(keys.dy);
            if (keys.dx > 0) menu.zone = Zone::Grid;
            break;
        case Zone::Recent:
            menu.recent = std::clamp(menu.recent + keys.dx, 0, std::max(static_cast<int>(recent.size()) - 1, 0));
            if (keys.dy < 0) menu.zone = Zone::Grid;
            break;
        case Zone::Grid: {
            const GridStep step = step_in_grid(sections, ui::kAddMenuColumns, menu.cursor, keys.dx, keys.dy);
            menu.cursor = step.at;
            menu.follow = true;
            if (step.exit == GridExit::Left && !searching) menu.zone = Zone::Categories;
            if (step.exit == GridExit::Down && !recent.empty()) menu.zone = Zone::Recent;
            break;
        }
    }
}

void draw_categories(float height) {
    ImGui::BeginChild("##categories", ImVec2(ui::px(ui::kAddMenuList), height));
    for (int i = 0; i < kAddCategoryCount; ++i) {
        const auto category = static_cast<AddCategory>(i);
        if (ui::nav_item(add_category_label(category), menu.query.empty() && menu.category == category)) {
            show_category(category);
            menu.zone = Zone::Grid;
        }
    }
    ImGui::EndChild();
}

void draw_grid(const std::vector<Entry>& list, std::span<const int> sections, float height) {
    ImGui::BeginChild("##grid", ImVec2(0.0f, height));
    if (list.empty()) ui::note("見つかりません");
    const float gap = ui::px(ui::space::s), full = ImGui::GetContentRegionAvail().x;
    const float w = std::floor((full - gap * static_cast<float>(ui::kAddMenuColumns - 1)) / static_cast<float>(ui::kAddMenuColumns));
    const ImVec2 size(w, std::floor(ui::px(ui::kMenuCellHeight)));
    int pressed = -1;
    const auto draw = [&](int i) {
        const Entry& e = list[static_cast<std::size_t>(i)];
        ui::MenuCell cell = e.cell();
        cell.selected = menu.zone == Zone::Grid && menu.cursor == i;
        std::string broken;
        if (e.model) {
            // 一覧と同じ大きさで頼む (大きさを変えると描き直しになる)
            const PresetThumbnails::Thumb thumb = item_thumb(PresetKind::Model, *e.model, library_cell_size() - ui::px(ui::space::xs) * 2.0f);
            cell.image = thumb.tex;
            if (!thumb.error.empty()) cell.help = (broken = e.model->name() + "\n" + thumb.error).c_str();
        }
        if (e.item && e.item->type == ObjectType::Light && e.item->kind == static_cast<int>(LightType::Directional)) {
            cell.name = "ディレクショナル\nライト";  // 1 行に入らない
        }
        if (e.item && e.item->type == ObjectType::Text && e.item->kind == 1) cell.name = "3Dテキスト\n(ダイアログ)";
        if (ui::menu_cell("##cell", cell, size)) pressed = i;
        if (ui::item_pointed()) {
            menu.zone = Zone::Grid;
            menu.cursor = i;
        }
    };
    // 見出しごとに並べる
    int from = 0;
    for (const int count : sections) {
        const char* heading = list[static_cast<std::size_t>(from)].heading();
        if (menu.query.empty() && *heading) {
            if (from > 0) ImGui::Dummy(ImVec2(0.0f, ui::px(ui::space::xs)));
            ui::note(heading);
        }
        const int cursor = menu.zone == Zone::Grid && menu.cursor >= from && menu.cursor < from + count ? menu.cursor - from : -1;
        ImGui::PushID(from);
        ui::CellGrid grid(size, gap, ui::kAddMenuColumns, gap);
        grid.cells(count, [&](int i) { draw(from + i); }, cursor, cursor >= 0 && menu.follow);
        ImGui::PopID();
        from += count;
    }
    menu.follow = false;
    if (pressed >= 0) choose(list[static_cast<std::size_t>(pressed)]);
    if (menu.query.empty() && menu.category == AddCategory::Model && list.size() == 1) {
        ui::note("一覧のモデルを右クリック → 「プリセットとして保存」で保存したものと、参照先のファイルが、ここに並びます");
    }
    ImGui::EndChild();
}

void draw_recent(std::span<const Entry> recent) {
    ui::note_inline("最近");
    ImGui::SameLine(0.0f, ui::px(ui::space::m));
    if (recent.empty()) {
        ui::note_inline("足した物が、ここに並びます");
        return;
    }
    // 全部は入らないときだけ、同じ幅に縮める
    const float gap = ui::px(ui::space::s), room = ImGui::GetContentRegionAvail().x - gap * static_cast<float>(recent.size() - 1);
    std::vector<float> widths;
    float total = 0.0f;
    for (const Entry& e : recent) total += widths.emplace_back(ui::menu_chip_width(e.cell().name));
    for (std::size_t i = 0; i < recent.size(); ++i) {
        if (i > 0) ImGui::SameLine(0.0f, gap);
        ui::MenuCell cell = recent[i].cell();
        cell.selected = menu.zone == Zone::Recent && menu.recent == static_cast<int>(i);
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ui::menu_chip("##recent", cell, total > room ? std::min(widths[i], room / static_cast<float>(recent.size())) : widths[i]);
        if (ui::item_pointed()) {
            menu.zone = Zone::Recent;
            menu.recent = static_cast<int>(i);
        }
        ImGui::PopID();
        if (pressed) choose(recent[i]);
    }
}

}  // namespace

void open_add_menu(std::optional<ImVec2> at) {
    menu = Menu{};
    menu.opening = true;
    menu.at = at;
    g.shelf(PresetKind::Model).open();  // 検索と「最近」に、参照先の物も出す
    request_frame();
}

void draw_add_menu() {
    if (menu.opening) {
        menu.opening = false;
        if (!menu.at) {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            menu.at = ImGui::IsMousePosValid() ? ImGui::GetIO().MousePos : vp->GetWorkCenter();
        }
        ui::open_menu("##add_menu");
    }
    if (!menu.at || !ui::begin_sized_menu("##add_menu", *menu.at, ImVec2(ui::px(ui::kAddMenuWidth), ui::px(ui::kAddMenuHeight)))) return;
    const ui::MenuKeys keys = ui::take_menu_keys();
    if (ui::search_input("##find", &menu.query, "名前で探す", ImGui::GetContentRegionAvail().x, true)) {
        menu.zone = Zone::Grid;
        menu.cursor = 0;
        menu.follow = true;
    }
    if (menu.category == AddCategory::Model || !menu.query.empty()) show_shelf(PresetKind::Model);
    std::vector<Entry> recent;
    for (const std::string& id : g.arrange.recent_adds) {
        if (std::optional<Entry> e = recent_entry(id)) recent.push_back(std::move(*e));
    }
    const auto sections_of = [](const std::vector<Entry>& list) {
        std::vector<int> counts;
        const char* heading = nullptr;
        for (const Entry& e : list) {
            const char* h = menu.query.empty() ? e.heading() : "";
            if (counts.empty() || std::string_view(h) != heading) counts.push_back(0);
            heading = h;
            ++counts.back();
        }
        return counts;
    };
    std::vector<Entry> list = entries();
    handle_keys(keys, list, sections_of(list), recent);
    list = entries();  // 分類・検索が変わったかもしれない
    menu.cursor = std::clamp(menu.cursor, 0, std::max(static_cast<int>(list.size()) - 1, 0));

    const float gap = ui::px(ui::space::s), foot = ImGui::GetFrameHeight() + gap * 2.0f;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + gap - ImGui::GetStyle().ItemSpacing.y);
    const float height = std::max(ImGui::GetContentRegionAvail().y - foot, ui::px(ui::kMinArea));
    draw_categories(height);
    ImGui::SameLine(0.0f, ui::px(ui::space::m));
    draw_grid(list, sections_of(list), height);
    // 下: 最近足した物
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + gap - ImGui::GetStyle().ItemSpacing.y);
    const ImVec2 line = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(line, ImVec2(line.x + ImGui::GetContentRegionAvail().x, line.y), ImGui::GetColorU32(ui::color::border), ui::px(ui::kLine));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + gap);
    draw_recent(recent);
    ui::end_menu();
}

}  // namespace scene3d::plugin::editor
