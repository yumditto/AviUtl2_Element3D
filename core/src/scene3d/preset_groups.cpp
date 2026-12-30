#include "scene3d/preset_groups.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "scene3d/asset_path.hpp"

namespace scene3d {

namespace {

// いつもの場所の見る深さ。順は PresetKind と同じ (環境マップ・モデル・質感)
constexpr int kUsualDepth[kPresetKinds] = {1, 2, 1};

}  // namespace

std::string place_name(std::string_view path) {
    std::string name = asset_file_name({std::string(path), {}, -1});
    return name.empty() ? std::string(path) : name;
}

std::vector<PresetSource> preset_sources(PresetKind kind, const PresetPlaces& places, const UsualPlace& usual) {
    std::vector<PresetSource> out;
    if (places.usual_on && !usual.path.empty()) {
        out.push_back({kind, usual.path, true, kUsualDepth[static_cast<std::size_t>(kind)], true, usual.single_folders});
    }
    for (const PresetPlace& p : places.added) {
        if (!p.on) continue;
        // 保存したプリセットは 1 段下のフォルダに入るので、保存先は 1 段は見る
        const int depth = !p.folder ? 0 : &p == places.save_place() ? std::max(p.depth, 1) : p.depth;
        out.push_back({kind, p.path, p.folder, depth, false, {}});
    }
    return out;
}

const PresetItem* PresetGroups::find(std::string_view key) const { return find_item(key).get(); }

PresetItemPtr PresetGroups::find_item(std::string_view key) const {
    if (key.empty()) return nullptr;
    const std::string id = path_key(key);
    for (const PresetGroup& g : list) {
        for (const PresetItemPtr& p : g.items) {
            if (p->id == id) return p;
        }
    }
    return nullptr;
}

const PresetGroup* PresetGroups::group_of(std::string_view key) const {
    const std::string id = path_key(key);
    for (const PresetGroup& g : list) {
        if (std::any_of(g.items.begin(), g.items.end(), [&](const PresetItemPtr& p) { return p->id == id; })) return &g;
    }
    return nullptr;
}

PresetGroups group_presets(PresetKind kind, const PresetPlaces& places, const UsualPlace& usual, const PresetReader& reader) {
    PresetGroups out;
    const PresetGroup* save = nullptr;
    std::vector<PresetSource> sources = preset_sources(kind, places, usual);
    out.list.reserve(sources.size());  // save が指すので、足しても動かないように
    for (PresetSource& s : sources) {
        PresetGroup g;
        g.save = s.usual ? !places.save_place() : places.save_place() && places.find(s.path) == places.save_place();
        g.name = s.usual ? std::string(kUsualPlaceName) : place_name(s.path);
        g.contents = reader.contents(kind, s.path);
        g.source = std::move(s);
        out.list.push_back(std::move(g));
        if (out.list.back().save) save = &out.list.back();
    }
    std::unordered_set<std::string_view> in_save, seen;
    if (save && save->contents) {
        for (const PresetItemPtr& p : save->contents->items) in_save.insert(p->id);
    }
    for (PresetGroup& g : out.list) {
        if (!g.contents) continue;
        out.found += g.contents->found - g.contents->items.size();
        for (const PresetItemPtr& p : g.contents->items) {
            if (&g != save && in_save.contains(p->id)) continue;
            if (!seen.insert(p->id).second) continue;
            ++out.found;
            if (out.shown >= kMaxPresetItems) continue;
            ++out.shown;
            g.items.push_back(p);
        }
    }
    return out;
}

PresetGroups filter_presets(const PresetGroups& groups, const SearchQuery& query, std::string_view place) {
    PresetGroups out;
    out.found = groups.found;
    const std::string only = path_key(place);
    for (const PresetGroup& g : groups.list) {
        if (!place.empty() && path_key(g.source.path) != only) continue;
        PresetGroup kept{g.source, g.name, g.save, g.contents, {}};
        for (const PresetItemPtr& p : g.items) {
            if (query.empty() || query.match({&p->search})) kept.items.push_back(p);
        }
        out.shown += kept.items.size();
        if (query.empty() || !kept.items.empty()) out.list.push_back(std::move(kept));
    }
    return out;
}

}  // namespace scene3d
