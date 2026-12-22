#include "scene3d/recent_files.hpp"

#include <algorithm>
#include <utility>

#include "scene3d/asset_path.hpp"

namespace scene3d {

namespace {
std::string path_key(std::string_view path) {
    std::string key = normalize_path(path);
    for (char& c : key) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return key;
}
}  // namespace

bool same_file_path(std::string_view a, std::string_view b) { return path_key(a) == path_key(b); }

void add_recent_file(std::vector<std::string>& list, std::string_view path, std::size_t limit) {
    if (path.empty()) return;
    std::string added(path);  // path が list の中を指していてもよいように先に写す
    remove_recent_file(list, added);
    list.insert(list.begin(), std::move(added));
    if (list.size() > limit) list.resize(limit);
}

bool remove_recent_file(std::vector<std::string>& list, std::string_view path) {
    const std::string key = path_key(path);
    return std::erase_if(list, [&](const std::string& p) { return path_key(p) == key; }) > 0;
}

std::string write_recent_files(const std::vector<std::string>& list) {
    std::string out;
    for (const std::string& p : list) out += p + "\n";
    return out;
}

std::vector<std::string> read_recent_files(std::string_view text, std::size_t limit) {
    std::vector<std::string> out;
    while (!text.empty() && out.size() < limit) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (std::none_of(out.begin(), out.end(), [&](const std::string& p) { return same_file_path(p, line); })) out.emplace_back(line);
    }
    return out;
}

}  // namespace scene3d
