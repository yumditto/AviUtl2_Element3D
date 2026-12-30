#include "scene3d/editor_settings.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <utility>

#include "scene3d/json.hpp"

namespace scene3d {

namespace {

// 1 つの項目。read は形の違う値なら何もしない (前の値のまま)
struct Item {
    const char* group;  // 設定の窓の分類
    const char* key;
    json::Value (*write)(const EditorSettings&);
    void (*read)(EditorSettings&, const json::Value&);
};

json::Value write_value(bool v) { return v; }
json::Value write_value(float v) { return v; }
void read_value(const json::Value& v, bool& out) { out = v.as_bool(out); }
void read_value(const json::Value& v, float& out, float low, float high) {
    if (const double d = v.as_number(out); std::isfinite(d)) out = static_cast<float>(std::clamp(d, static_cast<double>(low), static_cast<double>(high)));
}

// 色は "#RRGGBB"
json::Value write_color(std::uint32_t c) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%06X", static_cast<unsigned>(c & 0xFFFFFFu));
    return buf;
}
bool read_color(const json::Value& v, std::uint32_t& out) {
    const std::string& s = v.as_string();
    if (s.size() != 7 || s[0] != '#') return false;
    std::uint32_t c = 0;
    const auto [end, error] = std::from_chars(s.data() + 1, s.data() + s.size(), c, 16);
    if (error != std::errc{} || end != s.data() + s.size()) return false;
    out = c;
    return true;
}

constexpr std::string_view kBackgroundNames[] = {"gray", "checker", "black", "white", "color", "gradient", "image"};
static_assert(std::size(kBackgroundNames) == kPreviewBackgroundKinds);
constexpr std::string_view kFitNames[] = {"contain", "cover", "stretch"};
static_assert(std::size(kFitNames) == kImageFits);
template <typename Enum, std::size_t N>
void read_name(const json::Value& v, const std::string_view (&names)[N], Enum& out) {
    const auto it = std::find(std::begin(names), std::end(names), std::string_view(v.as_string()));
    if (it != std::end(names)) out = static_cast<Enum>(it - std::begin(names));
}

// オンとオフの項目
template <auto Member>
constexpr Item general_flag(const char* key) {
    return {"general", key, [](const EditorSettings& s) { return write_value(s.*Member); },
            [](EditorSettings& s, const json::Value& v) { read_value(v, s.*Member); }};
}
template <auto Member>
constexpr Item view_flag(const char* key) {
    return {"view", key, [](const EditorSettings& s) { return write_value(s.view.*Member); },
            [](EditorSettings& s, const json::Value& v) { read_value(v, s.view.*Member); }};
}
template <auto Member>
constexpr Item background_color(const char* key) {
    return {"view", key, [](const EditorSettings& s) { return write_color(s.view.background.*Member); },
            [](EditorSettings& s, const json::Value& v) { read_color(v, s.view.background.*Member); }};
}

constexpr Item kItems[] = {
    general_flag<&EditorSettings::live_update>("live_update"),
    general_flag<&EditorSettings::wheel_lens>("wheel_lens"),
    general_flag<&EditorSettings::lens_keep_size>("lens_keep_size"),
    general_flag<&EditorSettings::show_timing>("show_timing"),
    view_flag<&ViewSettings::grid>("grid"),
    view_flag<&ViewSettings::frame>("frame"),
    {"view", "snap_move", [](const EditorSettings& s) { return write_value(s.view.snap_move); },
     [](EditorSettings& s, const json::Value& v) { read_value(v, s.view.snap_move, 0.1f, 10000.0f); }},
    {"view", "snap_angle", [](const EditorSettings& s) { return write_value(s.view.snap_angle); },
     [](EditorSettings& s, const json::Value& v) { read_value(v, s.view.snap_angle, 0.1f, 360.0f); }},
    {"view", "snap_scale", [](const EditorSettings& s) { return write_value(s.view.snap_scale); },
     [](EditorSettings& s, const json::Value& v) { read_value(v, s.view.snap_scale, 0.001f, 100.0f); }},
    {"view", "background", [](const EditorSettings& s) { return json::Value(kBackgroundNames[static_cast<std::size_t>(s.view.background.kind)]); },
     [](EditorSettings& s, const json::Value& v) { read_name(v, kBackgroundNames, s.view.background.kind); }},
    background_color<&PreviewBackground::color>("background_color"),
    background_color<&PreviewBackground::gradient_top>("background_top"),
    background_color<&PreviewBackground::gradient_bottom>("background_bottom"),
    {"view", "background_recent",
     [](const EditorSettings& s) {
         json::Array list;
         for (const std::uint32_t c : s.view.background.recent_colors) list.push_back(write_color(c));
         return json::Value(std::move(list));
     },
     [](EditorSettings& s, const json::Value& v) {
         std::vector<std::uint32_t>& recent = s.view.background.recent_colors;
         recent.clear();
         const json::Array& list = v.as_array();
         for (auto it = list.rbegin(); it != list.rend(); ++it) {  // 古い順に入れる (重なりと多すぎる分は、入れる側が見る)
             if (std::uint32_t c = 0; read_color(*it, c)) remember_color(recent, c);
         }
     }},
    {"view", "background_image", [](const EditorSettings& s) { return json::Value(s.view.background.image); },
     [](EditorSettings& s, const json::Value& v) { s.view.background.image = v.as_string(); }},
    {"view", "background_fit", [](const EditorSettings& s) { return json::Value(kFitNames[static_cast<std::size_t>(s.view.background.fit)]); },
     [](EditorSettings& s, const json::Value& v) { read_name(v, kFitNames, s.view.background.fit); }},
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
        if (v) item.read(out.values, *v);
    }
    return out;
}

std::string merge_editor_settings(std::string_view current, const EditorSettings& before, const EditorSettings& now) {
    static const EditorSettings kInitial;
    bool broken = false;
    json::Value root = parse_file(current, broken);
    const EditorSettings& from = broken ? kInitial : before;
    for (const Item& item : kItems) {
        json::Value value = item.write(now);
        if (value == item.write(from)) continue;
        const json::Value* found = root.find(item.group);
        json::Value group = found && found->is_object() ? *found : json::Value{json::Object{}};
        if (value == item.write(kInitial)) {
            erase_key(group, item.key);
        } else {
            group.set(item.key, std::move(value));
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
