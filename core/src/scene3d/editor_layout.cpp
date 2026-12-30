#include "scene3d/editor_layout.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "scene3d/add_catalog.hpp"
#include "scene3d/json.hpp"

namespace scene3d {

namespace {

// とても小さな窓で、下の区画と右の設定が取ってよい割合 (残りは視点)
constexpr float kBottomShare = 0.5f;
constexpr float kInspectorShare = 0.55f;
constexpr float kOverShare = 0.9f;  // 視点の上に重ねて出す一覧の、幅の上限

// 大きさを範囲に収める。数でなければ初めの値
float in_range(float v, float initial, float lo, float hi) {
    return std::isfinite(v) ? std::clamp(v, lo, std::max(lo, hi)) : initial;
}

}  // namespace

EditorLayout layout_editor(float width, float height, const PanelSizes& sizes, bool view_wide, const LayoutRules& rules) {
    EditorLayout out;
    const float w = std::max(width, 1.0f), h = std::max(height, 1.0f);
    const float top = std::min(rules.top_bar, h);
    const float rest = h - top;                        // 上の帯の下
    const float tools = std::min(rules.tools, w);
    const float avail = w - tools;                     // 道具の列の右
    out.top_bar = {0.0f, 0.0f, w, top};

    // 下の区画: 範囲に収め、上の段の高さが足りなければ min まで縮める。とても低い窓では半分まで
    out.limit.bottom = std::max(std::min(h * rules.bottom_max_ratio, rest - rules.main_min_height), rules.min.bottom);
    out.limit.bottom = std::min(out.limit.bottom, std::max(rest * kBottomShare, rest - rules.main_min_height));
    float bottom = std::min(in_range(sizes.bottom, rules.initial.bottom, rules.min.bottom, out.limit.bottom), out.limit.bottom);

    // 一覧・右の設定: 範囲に収め、視点の幅が足りなければ、一覧、右の設定の順に縮める。それでも足りなければ一覧を隠す
    const float want_outliner = in_range(sizes.outliner, rules.initial.outliner, rules.min.outliner, rules.max.outliner);
    const float want_inspector = in_range(sizes.inspector, rules.initial.inspector, rules.min.inspector, rules.max.inspector);
    float outliner = want_outliner, inspector = want_inspector;
    const auto shrink = [&](float& size, float min) {
        const float lack = outliner + inspector + rules.view_min_width - avail;
        if (lack > 0.0f) size -= std::min(lack, size - min);
    };
    shrink(outliner, rules.min.outliner);
    shrink(inspector, rules.min.inspector);
    if (outliner + inspector + rules.view_min_width > avail) {
        out.outliner_hidden = true;
        outliner = 0.0f;
        inspector = want_inspector;
        shrink(inspector, rules.min.inspector);
        inspector = std::min(inspector, avail * kInspectorShare);
    }
    out.limit.outliner = std::clamp(avail - inspector - rules.view_min_width, rules.min.outliner, rules.max.outliner);
    out.limit.inspector = std::clamp(avail - outliner - rules.view_min_width, rules.min.inspector, rules.max.inspector);

    if (view_wide) outliner = inspector = bottom = 0.0f;
    const float main = rest - bottom;
    out.tools = {0.0f, top, tools, main};
    out.outliner = {tools, top, outliner, main};
    out.view = {tools + outliner, top, avail - outliner - inspector, main};
    out.inspector = {w - inspector, top, inspector, main};
    out.bottom = {0.0f, top + main, w, bottom};
    if (view_wide) out.outliner_hidden = false;  // 隠しているのは使う人が選んだから
    out.outliner_over = {tools, top, std::min(want_outliner, avail * kOverShare), main};
    return out;
}

TopBarLayout layout_top_bar(float width, float left, float right, float tabs, float menu, float gap) {
    // 窓の真ん中に置く。左右のまとまりに当たるなら、間に収まる所まで寄せる
    const float from = left + gap, to = width - right - gap;
    TopBarLayout out;
    out.as_menu = to - from < tabs;
    const float w = out.as_menu ? menu : tabs;
    out.x = std::max(std::min((width - w) * 0.5f, to - w), from);
    return out;
}

float tool_button_size(float height, int count, float gap, float fixed, float size, float min) {
    if (count <= 0) return size;
    const float n = static_cast<float>(count);
    return std::clamp((height - fixed - gap * (n - 1.0f)) / n, std::min(min, size), size);
}

GridStep step_in_grid(std::span<const int> sections, int columns, int at, int dx, int dy) {
    // 行ごとに、始めのマスとマスの数
    struct Row {
        int first, count;
    };
    std::vector<Row> rows;
    int total = 0;
    columns = std::max(columns, 1);
    for (const int n : sections) {
        for (int i = 0; i < n; i += columns) rows.push_back({total + i, std::min(columns, n - i)});
        total += std::max(n, 0);
    }
    if (total == 0) return {0, dy > 0 ? GridExit::Down : dy < 0 ? GridExit::Up : dx < 0 ? GridExit::Left : GridExit::None};
    at = std::clamp(at, 0, total - 1);
    std::size_t row = 0;
    while (at >= rows[row].first + rows[row].count) ++row;
    const int column = at - rows[row].first;
    if (dx < 0) return column > 0 ? GridStep{at - 1} : GridStep{at, GridExit::Left};
    if (dx > 0) return {column + 1 < rows[row].count ? at + 1 : at};
    if (dy < 0 && row == 0) return {at, GridExit::Up};
    if (dy > 0 && row + 1 == rows.size()) return {at, GridExit::Down};
    if (dy == 0) return {at};
    const Row& next = rows[dy < 0 ? row - 1 : row + 1];
    return {next.first + std::min(column, next.count - 1)};
}

//---------------------------------------------------------------------
//	覚えておく区画の状態
//---------------------------------------------------------------------
namespace {

constexpr const char* kWorkspaceKeys[kWorkspaceCount] = {"layout", "material", "anime"};
constexpr const char* kBottomTabKeys[kBottomTabCount] = {"timeline", "materials", "models"};
// 右の設定にタブの列を足したとき (M2-67) に、初めの幅を広げた分。前のファイルの幅も、同じだけ広げて読む
constexpr float kInspectorWidened = 20.0f;
constexpr const char* kObjectTabKeys[kObjectTabCount] = {"place", "material", "modifier", "text_anim", "effect",
                                                         "light", "shadow",   "lens",     "blur",      "look"};

template <typename Enum, std::size_t N>
void read_name(const json::Value* v, const char* const (&names)[N], Enum& out) {
    if (!v || !v->is_string()) return;
    for (std::size_t i = 0; i < N; ++i) {
        if (v->as_string() == names[i]) out = static_cast<Enum>(i);
    }
}

void read_size(const json::Value& from, const char* key, float& out, float lo, float hi) {
    const json::Value* v = from.find(key);
    if (v && v->is_number()) out = in_range(static_cast<float>(v->as_number()), out, lo, hi);
}

}  // namespace

EditorArrangement initial_arrangement(const LayoutRules& rules) {
    EditorArrangement a;
    for (WorkspacePanels& p : a.spaces) p.sizes = rules.initial;
    a.spaces[static_cast<std::size_t>(Workspace::Material)].tab = BottomTab::Materials;
    a.spaces[static_cast<std::size_t>(Workspace::Material)].object_tab = ObjectTab::Material;
    a.spaces[static_cast<std::size_t>(Workspace::Anime)].sizes.bottom = rules.bottom_anime;
    return a;
}

std::string write_arrangement(const EditorArrangement& a) {
    json::Value root;
    root.set("workspace", kWorkspaceKeys[static_cast<std::size_t>(a.workspace)]);
    root.set("view_wide", a.view_wide);
    json::Value spaces;
    for (std::size_t i = 0; i < a.spaces.size(); ++i) {
        const WorkspacePanels& p = a.spaces[i];
        json::Value v;
        v.set("outliner", p.sizes.outliner);
        v.set("inspector", p.sizes.inspector);
        v.set("bottom", p.sizes.bottom);
        v.set("bottom_tab", kBottomTabKeys[static_cast<std::size_t>(p.tab)]);
        v.set("object_tab", kObjectTabKeys[static_cast<std::size_t>(p.object_tab)]);
        spaces.set(kWorkspaceKeys[i], std::move(v));
    }
    root.set("workspaces", std::move(spaces));
    json::Value sections{json::Object{}};
    for (const auto& [name, open] : a.sections) sections.set(name, open);
    root.set("sections", std::move(sections));
    json::Value recent{json::Array{}};
    for (const std::string& id : a.recent_adds) recent.push(id);
    root.set("recent_adds", std::move(recent));
    return json::write(root) + "\n";
}

EditorArrangement read_arrangement(std::string_view text, const LayoutRules& rules) {
    EditorArrangement a = initial_arrangement(rules);
    json::ParseError error;
    const json::Value root = json::parse(text, &error);
    if (!error.message.empty() || !root.is_object()) return a;
    read_name(root.find("workspace"), kWorkspaceKeys, a.workspace);
    if (const json::Value* v = root.find("view_wide")) a.view_wide = v->as_bool();
    if (const json::Value* spaces = root.find("workspaces")) {
        for (std::size_t i = 0; i < a.spaces.size(); ++i) {
            const json::Value* v = spaces->find(kWorkspaceKeys[i]);
            if (!v) continue;
            WorkspacePanels& p = a.spaces[i];
            read_size(*v, "outliner", p.sizes.outliner, rules.min.outliner, rules.max.outliner);
            read_size(*v, "inspector", p.sizes.inspector, rules.min.inspector, rules.max.inspector);
            read_size(*v, "bottom", p.sizes.bottom, rules.min.bottom, 1.0e5f);  // 上限は窓の高さで決まる
            read_name(v->find("bottom_tab"), kBottomTabKeys, p.tab);
            const json::Value* tab = v->find("object_tab");
            read_name(tab, kObjectTabKeys, p.object_tab);
            if (!tab && v->find("inspector")) p.sizes.inspector = std::min(p.sizes.inspector + kInspectorWidened, rules.max.inspector);
        }
    }
    if (const json::Value* sections = root.find("sections")) {
        for (const json::Member& m : sections->as_object()) {
            if (m.value.is_bool()) a.sections[m.key] = m.value.as_bool();
        }
    }
    if (const json::Value* recent = root.find("recent_adds")) {
        for (const json::Value& id : recent->as_array()) {
            if (id.is_string() && a.recent_adds.size() < kRecentAddCount) a.recent_adds.push_back(id.as_string());
        }
    }
    return a;
}

}  // namespace scene3d
