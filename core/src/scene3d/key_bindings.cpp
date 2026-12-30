#include "scene3d/key_bindings.hpp"

#include <algorithm>
#include <iterator>
#include <utility>

#include "scene3d/json.hpp"

namespace scene3d {

namespace {

// KeyCode の順の、ファイルでの名前。変えない (書いたファイルが読めなくなる)
constexpr std::string_view kNames[] = {
    "",
    "Space", "Tab", "Backspace", "Insert", "Delete", "Home", "End", "PageUp", "PageDown", "Left", "Right", "Up", "Down",
    "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M", "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
    "0", "1", "2", "3", "4", "5", "6", "7", "8", "9",
    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12", "F13", "F14", "F15", "F16", "F17", "F18", "F19", "F20", "F21", "F22", "F23", "F24",
    "Minus", "Equal", "LeftBracket", "RightBracket", "Backslash", "Semicolon", "Quote", "Comma", "Period", "Slash", "Backquote", "Oem102",
    "Num0", "Num1", "Num2", "Num3", "Num4", "Num5", "Num6", "Num7", "Num8", "Num9", "NumDecimal", "NumDivide", "NumMultiply", "NumSubtract", "NumAdd",
};
static_assert(std::size(kNames) == static_cast<std::size_t>(kKeyCodes));

constexpr char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool same_name(std::string_view a, std::string_view b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return lower(x) == lower(y); });
}
std::string_view trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
    while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
    return s;
}

bool share_place(const KeyCommand& a, const KeyCommand& b) { return (a.places & b.places) != 0; }

ChordPair without(ChordPair chords, const ChordPair& removed) {
    for (KeyChord& c : chords) {
        if (has_chord(removed, c)) c = {};
    }
    return tidy_chords(chords);
}

// 変えた後の、全部の命令のキー
std::vector<ChordPair> keys_after(std::span<const KeyCommand> table, std::span<const ChordPair> now, const KeyRequest& request, KeyConflictFix fix) {
    std::vector<ChordPair> next(now.begin(), now.end());
    const ChordPair wanted = tidy_chords(request.wanted), dropped = without(now[request.index], wanted);
    for (const std::size_t i : key_conflicts(table, now, request)) {
        bool given = fix != KeyConflictFix::Swap;
        for (KeyChord& c : next[i]) {
            if (!has_chord(wanted, c)) continue;
            c = given ? KeyChord{} : dropped[0];
            given = true;
        }
        next[i] = tidy_chords(next[i]);
    }
    next[request.index] = wanted;
    return next;
}

}  // namespace

std::string chord_code(const KeyChord& chord) {
    if (!chord) return {};
    std::string s;
    if (chord.ctrl) s += "Ctrl+";
    if (chord.shift) s += "Shift+";
    if (chord.alt) s += "Alt+";
    s += kNames[static_cast<std::size_t>(chord.key)];
    return s;
}

std::optional<KeyChord> read_chord(std::string_view text) {
    KeyChord out;
    for (;;) {
        const std::size_t plus = text.find('+');
        const std::string_view part = trim(text.substr(0, plus));
        if (plus == std::string_view::npos) {
            const auto it = std::find_if(std::begin(kNames) + 1, std::end(kNames), [&](std::string_view n) { return same_name(n, part); });
            if (it == std::end(kNames)) return std::nullopt;
            out.key = static_cast<KeyCode>(it - std::begin(kNames));
            return out;
        }
        if (same_name(part, "Ctrl")) {
            out.ctrl = true;
        } else if (same_name(part, "Shift")) {
            out.shift = true;
        } else if (same_name(part, "Alt")) {
            out.alt = true;
        } else {
            return std::nullopt;
        }
        text.remove_prefix(plus + 1);
    }
}

ChordPair tidy_chords(ChordPair chords) {
    ChordPair out;
    std::size_t n = 0;
    for (const KeyChord& c : chords) {
        if (c && !has_chord(out, c)) out[n++] = c;
    }
    return out;
}

std::vector<ChordPair> effective_keys(std::span<const KeyCommand> table, const KeyChanges& changes) {
    std::vector<ChordPair> out(table.size());
    std::vector<bool> placed(table.size(), false);
    const auto place = [&](std::size_t i, ChordPair keys) {
        for (std::size_t j = 0; j < table.size(); ++j) {
            if (j != i && placed[j] && share_place(table[i], table[j])) keys = without(keys, out[j]);
        }
        out[i] = tidy_chords(keys);
        placed[i] = true;
    };
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (const auto it = changes.find(table[i].id); it != changes.end()) place(i, it->second);
    }
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (!placed[i]) place(i, table[i].initial);
    }
    return out;
}

std::vector<std::size_t> key_conflicts(std::span<const KeyCommand> table, std::span<const ChordPair> now, const KeyRequest& request) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (i == request.index || !share_place(table[i], table[request.index])) continue;
        if (std::any_of(request.wanted.begin(), request.wanted.end(), [&](const KeyChord& c) { return has_chord(now[i], c); })) out.push_back(i);
    }
    return out;
}

std::optional<std::size_t> key_swap_blocker(std::span<const KeyCommand> table, std::span<const ChordPair> now, const KeyRequest& request) {
    const ChordPair dropped = without(now[request.index], request.wanted);
    if (!dropped[0] || dropped[1]) return request.index;
    const std::vector<ChordPair> next = keys_after(table, now, request, KeyConflictFix::Swap);
    for (const std::size_t i : key_conflicts(table, now, request)) {
        const std::vector<std::size_t> hit = key_conflicts(table, next, {i, next[i]});
        if (!hit.empty()) return hit.front();
    }
    return std::nullopt;
}

KeyChanges apply_key_request(std::span<const KeyCommand> table, const KeyChanges& changes, const KeyRequest& request, KeyConflictFix fix) {
    const std::vector<ChordPair> now = effective_keys(table, changes), next = keys_after(table, now, request, fix);
    KeyChanges out = changes;
    for (std::size_t i = 0; i < table.size(); ++i) {
        if (i != request.index && next[i] == now[i]) continue;
        if (next[i] == tidy_chords(table[i].initial)) {
            if (const auto it = out.find(table[i].id); it != out.end()) out.erase(it);
        } else {
            out.insert_or_assign(std::string(table[i].id), next[i]);
        }
    }
    return out;
}

KeyChanges reset_key_changes(std::span<const KeyCommand> table, KeyChanges changes) {
    for (const KeyCommand& c : table) {
        if (const auto it = changes.find(c.id); it != changes.end()) changes.erase(it);
    }
    return changes;
}

//---------------------------------------------------------------------
//	ファイル
//---------------------------------------------------------------------
json::Value write_chords(const ChordPair& chords) {
    json::Array list;
    for (const KeyChord& c : chords) {
        if (c) list.push_back(chord_code(c));
    }
    return list;
}

KeyChanges read_key_changes(const json::Value& group) {
    KeyChanges out;
    for (const json::Member& m : group.as_object()) {
        if (!m.value.is_array()) continue;
        ChordPair chords;
        std::size_t n = 0;
        for (const json::Value& v : m.value.as_array()) {
            if (n >= chords.size()) break;
            if (const std::optional<KeyChord> c = read_chord(v.as_string())) chords[n++] = *c;
        }
        // 空の並び = キー無し。書いてあるのに 1 つも読めない (新しい版だけのキーなど) なら、変えていないことにする
        if (n == 0 && !m.value.as_array().empty()) continue;
        out.insert_or_assign(m.key, tidy_chords(chords));
    }
    return out;
}

namespace {
constexpr const char* kFileMark = "scene3d_keys";  // 書き出したファイルの印 (値は版)
constexpr const char* kFileGroup = "keys";         // エディタの設定のファイルと同じ名前
}  // namespace

std::string write_key_file(const KeyChanges& changes) {
    json::Value root = json::Object{};
    root.set(kFileMark, 1);
    json::Value group = json::Object{};
    for (const auto& [id, chords] : changes) group.set(id, write_chords(chords));
    root.set(kFileGroup, std::move(group));
    return json::write(root) + "\n";
}

std::optional<KeyChanges> read_key_file(std::string_view text) {
    json::ParseError error;
    const json::Value root = json::parse(text, &error);
    const json::Value* group = root.find(kFileGroup);
    if (!error.message.empty() || !group || !group->is_object()) return std::nullopt;
    return read_key_changes(*group);
}

//---------------------------------------------------------------------
//	文
//---------------------------------------------------------------------
std::string expand_key_text(std::string_view pattern, const std::function<CommandText(std::string_view id)>& find) {
    std::string out;
    std::size_t optional_from = std::string::npos;  // <…> の中なら、out での始まり
    bool missing = false;                           // その中に、キーの無い命令があった
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const char c = pattern[i];
        if (c == '<') {
            optional_from = out.size();
            missing = false;
        } else if (c == '>' && optional_from != std::string::npos) {
            if (missing) out.resize(optional_from);
            optional_from = std::string::npos;
        } else if (const std::size_t end = c == '{' ? pattern.find('}', i) : std::string_view::npos; end != std::string_view::npos) {
            const CommandText text = find(pattern.substr(i + 1, end - i - 1));
            missing |= text.keys.empty();
            if (text.keys.empty()) {
                out.append("「").append(text.name).append("」");
            } else {
                out += text.keys;
            }
            i = end;
        } else {
            out += c;
        }
    }
    return out;
}

}  // namespace scene3d
