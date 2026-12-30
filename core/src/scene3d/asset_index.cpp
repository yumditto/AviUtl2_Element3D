#include "scene3d/asset_index.hpp"

#include <algorithm>
#include <utility>

#include "scene3d/asset_path.hpp"
#include "scene3d/model.hpp"
#include "scene3d/pbr_set.hpp"

namespace scene3d {

namespace {

// path_key の形の後ろから順に、区切りの間を取り出す (無ければ空。ドライブの名前は含めない)
std::string_view take_last(std::string_view& key) {
    const std::size_t at = key.find_last_of('\\');
    const std::string_view name = at == std::string_view::npos ? key : key.substr(at + 1);
    key = at == std::string_view::npos ? std::string_view{} : key.substr(0, at);
    return name.find(':') == std::string_view::npos ? name : std::string_view{};
}

bool same_place(std::string_view a, std::string_view b) {
    if (take_last(a) != take_last(b)) return false;
    int same = 0;
    for (; same < 2; ++same) {
        const std::string_view x = take_last(a), y = take_last(b);
        if (x.empty() || y.empty()) break;
        if (x != y) return false;
    }
    return same > 0;
}

}  // namespace

void AssetIndex::add(std::string path) {
    std::string_view key = path;
    std::string name(take_last(key));
    for (char& c : name) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (name.empty()) return;
    by_name_.emplace(std::move(name), static_cast<std::uint32_t>(paths_.size()));
    paths_.push_back(std::move(path));
}

void AssetIndex::find(std::string_view wanted, std::vector<std::string>& out) const {
    const std::string key = path_key(wanted);
    std::string_view rest = key;
    const auto [first, last] = by_name_.equal_range(std::string(take_last(rest)));
    for (auto it = first; it != last; ++it) {
        const std::string& path = paths_[it->second];
        const std::string found = path_key(path);
        if (!same_place(key, found)) continue;
        if (std::none_of(out.begin(), out.end(), [&](const std::string& p) { return path_key(p) == found; })) out.push_back(path);
    }
}

bool is_asset_file_name(std::string_view name) {
    if (is_image_file_name(name) || model_format_of(name) != ModelFormat::Unknown) return true;
    return name.size() > 4 && path_key(name.substr(name.size() - 4)) == ".ies";
}

}  // namespace scene3d
