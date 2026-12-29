#include "scene3d/editor_settings.hpp"

#include <algorithm>
#include <utility>

#include "scene3d/json.hpp"

namespace scene3d {

namespace {

struct Item {
    const char* group;  // 設定の窓の分類
    const char* key;
    bool EditorSettings::*value;
};
constexpr Item kItems[] = {
    {"general", "live_update", &EditorSettings::live_update},
    {"general", "wheel_lens", &EditorSettings::wheel_lens},
    {"general", "lens_keep_size", &EditorSettings::lens_keep_size},
    {"general", "show_timing", &EditorSettings::show_timing},
};

// ファイルの中身。空ならオブジェクト、読めなければ broken
json::Value parse_file(std::string_view text, bool& broken) {
    broken = false;
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos) return json::Object{};
    json::ParseError error;
    json::Value root = json::parse(text, &error);
    broken = !error.message.empty() || !root.is_object();
    return broken ? json::Value{json::Object{}} : root;
}

void erase_key(json::Value& from, std::string_view key) {
    json::Object members = from.as_object();
    std::erase_if(members, [&](const json::Member& m) { return m.key == key; });
    from = std::move(members);
}

}  // namespace

EditorSettingsFile read_editor_settings(std::string_view text) {
    EditorSettingsFile out;
    const json::Value root = parse_file(text, out.broken);
    for (const Item& item : kItems) {
        const json::Value* group = root.find(item.group);
        const json::Value* v = group ? group->find(item.key) : nullptr;
        if (v) out.values.*item.value = v->as_bool(out.values.*item.value);
    }
    return out;
}

std::string merge_editor_settings(std::string_view current, const EditorSettings& before, const EditorSettings& now) {
    static const EditorSettings kInitial;
    bool broken = false;
    json::Value root = parse_file(current, broken);
    const EditorSettings& from = broken ? kInitial : before;
    for (const Item& item : kItems) {
        const bool value = now.*item.value;
        if (value == from.*item.value) continue;
        const json::Value* found = root.find(item.group);
        json::Value group = found && found->is_object() ? *found : json::Value{json::Object{}};
        if (value == kInitial.*item.value) {
            erase_key(group, item.key);
        } else {
            group.set(item.key, value);
        }
        if (group.as_object().empty()) {
            erase_key(root, item.group);
        } else {
            root.set(item.group, std::move(group));
        }
    }
    return json::write(root) + "\n";
}

}  // namespace scene3d
