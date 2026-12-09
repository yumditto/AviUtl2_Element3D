#include "text3d/preset_file.hpp"

namespace text3d {

namespace {

std::string escape(std::string_view v) {
    std::string out;
    out.reserve(v.size());
    for (char c : v) {
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else {
            out += c;
        }
    }
    return out;
}

std::string unescape(std::string_view v) {
    std::string out;
    out.reserve(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        if (v[i] == '\\' && i + 1 < v.size()) {
            const char n = v[++i];
            out += n == 'n' ? '\n' : n == 'r' ? '\r' : n;  // \\ と、知らない文字はそのまま
        } else {
            out += v[i];
        }
    }
    return out;
}

bool usable_key(std::string_view k) {
    return !k.empty() && k.find_first_of("=\n\r") == std::string_view::npos && k.front() != '#';
}

}  // namespace

std::string write_preset_file(const PresetFile& preset) {
    std::string out(kPresetHeader);
    out += '\n';
    if (!preset.kind.empty() && usable_key(preset.kind)) {
        out += "kind=" + escape(preset.kind) + '\n';
    }
    for (const PresetEntry& e : preset.entries) {
        if (!usable_key(e.key) || e.key == "kind") continue;
        out += e.key;
        out += '=';
        out += escape(e.value);
        out += '\n';
    }
    return out;
}

bool parse_preset_file(std::string_view text, PresetFile& out, std::string* error) {
    out = PresetFile{};
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    bool header = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!header) {
            if (line != kPresetHeader) {
                if (error) *error = "3Dテキストのプリセットではない (1 行目が \"# text3d preset 1\" でない)";
                return false;
            }
            header = true;
            continue;
        }
        if (line.empty() || line.front() == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos || eq == 0) continue;  // 壊れた行は飛ばす
        const std::string key(line.substr(0, eq));
        std::string value = unescape(line.substr(eq + 1));
        if (key == "kind") {
            out.kind = std::move(value);
            continue;
        }
        bool replaced = false;
        for (PresetEntry& e : out.entries) {
            if (e.key == key) {
                e.value = value;
                replaced = true;
                break;
            }
        }
        if (!replaced) out.entries.push_back({key, std::move(value)});
    }
    if (!header) {
        if (error) *error = "ファイルが空";
        return false;
    }
    return true;
}

}  // namespace text3d
