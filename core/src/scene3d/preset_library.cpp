#include "scene3d/preset_library.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

#include "model_internal.hpp"
#include "scene3d/json.hpp"
#include "scene3d/material_edit.hpp"
#include "scene3d/model.hpp"
#include "scene3d/model_image.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/user_preset.hpp"
#include "text3d/builtin_image.hpp"

namespace scene3d {

namespace fs = std::filesystem;

namespace {

constexpr std::string_view kFormat = "scene3d-preset";
constexpr int kVersion = 1;
constexpr std::size_t kMaxPresets = 1000;      // 間違えて大量のフォルダを置いたとき用
constexpr std::size_t kMaxFolderBytes = 60;    // フォルダの名前の長さ (日本語で 20 文字)。中のファイルと合わせて MAX_PATH に収まるように

// 種類の順は PresetKind と同じ
constexpr std::string_view kKindFolders[] = {"Environment", "Model", "Material"};
constexpr std::string_view kKindNames[] = {"environment", "model", "material"};

std::string utf8_of(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

// シーンが使う外部ファイルを全部見る (内蔵の画像・空は除く)。モデルは質感の画像より先
template <class SceneT, class F>
void each_asset(SceneT& scene, F&& f) {
    const auto visit = [&](auto& a) {
        if (!a.empty() && !text3d::is_builtin_image_path(a.path)) f(a);
    };
    visit(scene.environment.file);
    for (auto& o : scene.objects) {
        visit(o.model.file);
        visit(o.light.ies);
    }
    for (auto& m : scene.materials) {
        for (auto& t : m.textures) visit(t.file);
    }
}

std::string lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

// 画像の中身の先頭から拡張子を決める (分からなければ空)
std::string_view image_extension(const std::vector<std::uint8_t>& b) {
    if (b.size() >= 4 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') return ".png";
    if (b.size() >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF) return ".jpg";
    return {};
}

// 写すファイル。bytes があればその中身を書く (モデルから取り出した画像)
struct Copy {
    std::string from;  // 絶対パス
    std::string to;    // プリセットのフォルダからの相対
    std::vector<std::uint8_t> bytes;
};

class CopyPlan {
public:
    // 絶対パス from を写す先 (同じファイルは 1 回だけ)
    std::string add(const std::string& from) {
        const std::string key = lower_ascii(normalize_path(from));
        if (const auto it = placed_.find(key); it != placed_.end()) return it->second;
        const std::string to = unique(asset_file_name({from, {}, -1}));
        placed_[key] = to;
        copies_.push_back({from, to, {}});
        return to;
    }
    // モデル from に埋め込まれた index 番目の画像を写す先 (取り出せなければ空)
    std::string add_embedded(const std::string& from, int index) {
        const std::string key = lower_ascii(normalize_path(from)) + "#" + std::to_string(index);
        if (const auto it = placed_.find(key); it != placed_.end()) return it->second;
        Copy c;
        std::string why;
        if (!read_gltf_image(from, index, c.bytes, why)) return {};
        const std::string_view ext = image_extension(c.bytes);
        if (ext.empty()) return {};
        std::string stem = asset_file_name({from, {}, -1});
        stem.resize(std::min(stem.size(), stem.find_last_of('.')));
        c.from = from;
        c.to = unique(stem + "_" + std::to_string(index + 1) + std::string(ext));
        placed_[key] = c.to;
        copies_.push_back(std::move(c));
        return copies_.back().to;
    }
    // モデル from を、使う別のファイル (.bin・.mtl・画像) ごと写す先。モデルから見た場所の関係はそのまま保つ
    // (モデルのファイルは書き換えない)。見つからないものの名前は missing に足す
    std::string add_model(const std::string& from, std::vector<std::string>& missing) {
        if (const std::string to = placed(from); !to.empty()) return to;
        struct Item {
            std::string from, to;  // to = モデルのフォルダから
        };
        const std::string model = normalize_path(from);
        std::vector<Item> items{{from, asset_file_name({model, {}, -1})}};
        std::size_t up = 0;  // 一番上までさかのぼる段数 (../textures/a.png なら 1)
        for (const std::string& name : model_file_names(from)) {
            const std::string file = normalize_path(detail::join_path(from, name));
            // 絶対パスの画像はモデルの隣へ (OBJ の画像は、名前だけでも隣から探す)
            Item item{file, is_absolute_path(name) ? asset_file_name({file, {}, -1}) : normalize_path(name)};
            if (!stat_file(file)) {
                missing.push_back(asset_file_name({file, {}, -1}));
                continue;
            }
            std::size_t n = 0;
            while (std::string_view(item.to).substr(n * 3, 3) == "..\\") ++n;
            up = std::max(up, n);
            items.push_back(std::move(item));
        }
        // さかのぼる分だけ、モデルを元と同じ名前のフォルダの中に入れる
        std::string inside;
        std::string dir = parent_directory(model);
        for (std::size_t i = 0; i < up; ++i) {
            const std::string name = asset_file_name({dir, {}, -1});
            inside = (name.empty() || name.find(':') != std::string::npos ? std::string("model") : name) + "\\" + inside;
            dir = parent_directory(dir);
        }
        for (Item& item : items) item.to = normalize_path(inside + item.to);
        // もうあるものと重なるなら、まとめて別のフォルダへ
        std::string prefix;
        const auto taken = [&](const Item& item) { return used_.count(lower_ascii(prefix + item.to)) > 0; };
        for (int n = 2; std::any_of(items.begin(), items.end(), taken); ++n) prefix = std::to_string(n) + "\\";
        for (const Item& item : items) {
            if (!used_.insert(lower_ascii(prefix + item.to)).second) continue;  // 別の書き方の同じ場所
            const std::string to = std::string(kPresetFilesFolder) + "\\" + prefix + item.to;
            placed_.try_emplace(lower_ascii(normalize_path(item.from)), to);
            copies_.push_back({item.from, to, {}});
        }
        return placed(from);
    }
    // もう写すことにしたファイルの写す先 (無ければ空)
    std::string placed(const std::string& from) const {
        const auto it = placed_.find(lower_ascii(normalize_path(from)));
        return it == placed_.end() ? std::string() : it->second;
    }
    const std::vector<Copy>& copies() const { return copies_; }

private:
    // 別のフォルダの同じ名前の画像は「名前 (2).png」にする
    std::string unique(const std::string& name) {
        const std::size_t dot = std::min(name.size(), name.find_last_of('.'));
        std::string out = name;
        for (int n = 2; !used_.insert(lower_ascii(out)).second; ++n) {
            out = name.substr(0, dot) + " (" + std::to_string(n) + ")" + name.substr(dot);
        }
        return std::string(kPresetFilesFolder) + "\\" + out;
    }

    std::vector<Copy> copies_;
    std::map<std::string, std::string> placed_;
    std::set<std::string> used_;
};

// 一時ファイルに書いてから置き換える (書いている途中で落ちても元のファイルを壊さない)
bool write_text(const fs::path& path, std::string_view text) {
    fs::path tmp = path;
    tmp += ".tmp";
    std::error_code ec;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return false;
}

bool write_copy(const Copy& c, const fs::path& to) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    if (ec) return false;
    if (c.bytes.empty()) return fs::copy_file(detail::fs_path(c.from), to, ec) && !ec;
    std::ofstream out(to, std::ios::binary);
    out.write(reinterpret_cast<const char*>(c.bytes.data()), static_cast<std::streamsize>(c.bytes.size()));
    out.close();
    return static_cast<bool>(out);
}

// 名前からフォルダの名前の元 (Windows で使えない文字・名前を避ける)
std::string folder_stem(std::string_view name) {
    std::size_t n = std::min(name.size(), kMaxFolderBytes);
    while (n < name.size() && n > 0 && (static_cast<unsigned char>(name[n]) & 0xC0) == 0x80) --n;  // 文字の途中で切らない
    std::string s = preset_file_name(name.substr(0, n));
    s.resize(s.size() - std::string_view(".json").size());
    return s;
}

}  // namespace

static_assert(std::size(kKindFolders) == kPresetKinds && std::size(kKindNames) == kPresetKinds);
std::string_view preset_kind_folder(PresetKind kind) { return kKindFolders[static_cast<std::size_t>(kind)]; }

std::string preset_root_from(std::string_view app_data, std::string_view plugin_file) {
    if (!app_data.empty()) return normalize_path(std::string(app_data) + "\\Plugin\\scene3d");
    const std::string dir = parent_directory(plugin_file);
    if (dir.empty()) return {};
    return lower_ascii(asset_file_name({dir, {}, -1})) == "scene3d" ? dir : normalize_path(dir + "\\scene3d");
}

std::string write_preset_text(PresetKind kind, std::string_view name, const Scene& scene) {
    json::Value v;
    v.set("format", kFormat);
    v.set("version", kVersion);
    v.set("kind", kKindNames[static_cast<std::size_t>(kind)]);
    v.set("name", name);
    v.set("scene", scene_to_json(scene));
    return json::write(v) + "\n";
}

bool read_preset_text(std::string_view text, PresetKind kind, const std::string& directory, StoredPreset& out, std::string& error) {
    json::ParseError parse_error;
    const json::Value v = json::parse(text, &parse_error);
    const json::Value* format = v.find("format");
    const json::Value* scene = v.find("scene");
    if (!format || format->as_string() != kFormat || !scene) {
        error = parse_error.message.empty() ? "プリセットのファイルではありません" : parse_error.message;
        return false;
    }
    if (const json::Value* version = v.find("version"); version && version->as_number() > kVersion) {
        error = "新しい版のプリセットです (プラグインを更新してください)";
        return false;
    }
    if (const json::Value* k = v.find("kind"); !k || k->as_string() != kKindNames[static_cast<std::size_t>(kind)]) {
        error = "種類の違うプリセットです (" + std::string(preset_kind_folder(kind)) + " ではないフォルダへ移してください)";
        return false;
    }
    const LoadResult r = scene_from_json(*scene, out.scene);
    if (!r.ok) {
        error = r.error;
        return false;
    }
    if (const json::Value* name = v.find("name")) out.name = name->as_string();
    if (json::has_unicode_escape(out.name)) out.name = json::unescape(out.name);  // 質感の名前と同じ (read_material)
    if (out.name.empty()) out.name = asset_file_name({directory, {}, -1});
    each_asset(out.scene, [&](AssetPath& a) {
        if (is_absolute_path(a.path)) return;
        a.path = a.absolute = normalize_path(directory + "\\" + a.path);
    });
    return true;
}

std::vector<StoredPreset> list_stored_presets(const std::string& folder, PresetKind kind, std::vector<std::string>& unreadable) {
    std::vector<StoredPreset> out;
    if (folder.empty()) return out;
    std::error_code ec;
    fs::directory_iterator it(detail::fs_path(folder), ec);
    for (const fs::directory_iterator end; !ec && it != end && out.size() < kMaxPresets; it.increment(ec)) {
        std::error_code not_folder;
        if (!it->is_directory(not_folder)) continue;
        const std::string path = utf8_of(it->path() / fs::path(kPresetFileName));
        const std::optional<std::string> text = detail::read_file(path);
        if (!text) continue;  // preset.json の無いフォルダ (ファイルだけを置いたもの)
        StoredPreset p;
        std::string error;
        if (!read_preset_text(*text, kind, utf8_of(it->path()), p, error)) {
            unreadable.push_back(path + ": " + error);
            continue;
        }
        p.path = path;
        out.push_back(std::move(p));
    }
    std::sort(out.begin(), out.end(), [](const StoredPreset& a, const StoredPreset& b) {
        return a.name != b.name ? a.name < b.name : a.path < b.path;
    });
    return out;
}

std::vector<std::string> list_plain_files(const std::string& folder, bool (*wanted)(std::string_view name), int depth) {
    std::vector<std::string> out;
    if (folder.empty()) return out;
    std::vector<fs::path> folders{detail::fs_path(folder)};
    for (; !folders.empty() && depth >= 0; --depth) {
        std::vector<fs::path> next;
        for (const fs::path& dir : folders) {
            std::error_code ec;
            fs::directory_iterator it(dir, ec);
            for (const fs::directory_iterator end; !ec && it != end && out.size() < kMaxPresets; it.increment(ec)) {
                std::error_code ignored;
                if (it->is_directory(ignored)) {
                    if (!fs::exists(it->path() / fs::path(kPresetFileName), ignored)) next.push_back(it->path());
                } else if (wanted(utf8_of(it->path().filename()))) {
                    out.push_back(utf8_of(it->path()));
                }
            }
        }
        folders = std::move(next);
    }
    std::sort(out.begin(), out.end());
    return out;
}

PresetSaveResult save_stored_preset(const std::string& folder, PresetKind kind, std::string_view name, Scene scene,
                                    std::string_view project_file) {
    PresetSaveResult result;
    if (folder.empty()) {
        result.error = "保存先のフォルダが分かりません";
        return result;
    }
    CopyPlan plan;
    std::vector<std::string> missing;
    each_asset(scene, [&](AssetPath& a) {
        const std::optional<FileStamp> found = find_asset(a, project_file);
        if (!found) {
            missing.push_back(asset_file_name(a));
            // 前の場所 (絶対パス) を指したままにする。ファイルを戻せば使える
            for (const std::string& c : asset_candidates(a, project_file)) {
                if (!is_absolute_path(c)) continue;
                a.path = a.absolute = c;
                break;
            }
            return;
        }
        std::string to;
        if (a.image >= 0) {
            to = plan.placed(found->path);  // モデルも一緒に写すなら、その中の画像のまま
            if (to.empty()) {
                to = plan.add_embedded(found->path, a.image);
                if (!to.empty()) a.image = -1;  // 取り出したので、ふつうの画像のファイル
            }
        }
        if (to.empty()) {
            to = model_format_of(found->path) != ModelFormat::Unknown ? plan.add_model(found->path, missing) : plan.add(found->path);
        }
        a.path = std::move(to);
        a.absolute.clear();
    });
    for (std::string& f : missing) {  // モデルと質感の両方が使う画像は 1 回だけ知らせる
        if (std::find(result.missing.begin(), result.missing.end(), f) == result.missing.end()) result.missing.push_back(std::move(f));
    }

    std::error_code ec;
    const fs::path root = detail::fs_path(folder);
    fs::create_directories(root, ec);
    if (!fs::is_directory(root, ec)) {
        result.error = "フォルダを作れません: " + folder;
        return result;
    }
    // 今あるものと重ならない新しいフォルダ (create_directory は、もうあれば false でエラーなし)
    const std::string stem = folder_stem(name);
    fs::path dir;
    for (int n = 1;; ++n) {
        dir = root / detail::fs_path(n == 1 ? stem : stem + " " + std::to_string(n));
        const bool made = fs::create_directory(dir, ec);
        if (made) break;
        std::error_code ignored;
        if (!fs::exists(dir, ignored)) {
            result.error = "フォルダを作れません: " + utf8_of(dir);
            return result;
        }
    }
    const auto give_up = [&](const std::string& why) {
        std::error_code ignored;
        fs::remove_all(dir, ignored);  // 上で新しく作ったフォルダ
        result.files = 0;
        result.error = why;
    };
    for (const Copy& c : plan.copies()) {
        if (!write_copy(c, dir / detail::fs_path(c.to))) {
            give_up("ファイルを写せません: " + c.from);
            return result;
        }
        ++result.files;
    }
    // preset.json は最後 (途中で落ちたら、プリセットとしては出ない)
    const fs::path file = dir / fs::path(kPresetFileName);
    if (!write_text(file, write_preset_text(kind, name, scene))) {
        give_up("ファイルを書けません: " + utf8_of(file));
        return result;
    }
    result.path = utf8_of(file);
    return result;
}

bool rename_stored_preset(const std::string& path, PresetKind kind, std::string_view name) {
    const std::optional<std::string> text = detail::read_file(path);
    if (!text) return false;
    json::Value v = json::parse(*text);
    const json::Value* k = v.find("kind");
    if (!k || k->as_string() != kKindNames[static_cast<std::size_t>(kind)]) return false;
    v.set("name", name);  // ほかの値は書いてあるまま (知らない項目も残す)
    return write_text(detail::fs_path(path), json::write(v) + "\n");
}

Scene model_preset_scene(const Scene& scene, std::string_view id) {
    Scene out;
    const Object* found = find_object(scene, id);
    if (!found || found->type != ObjectType::Model) return out;
    Object o = *found;
    o.parent.clear();
    o.visible = o.in_range = true;
    o.locked = false;
    o.transform.position = {};
    o.boolean_op = BooleanOp::Subtract;
    std::erase_if(o.deforms, [](const Deformer& d) { return d.combines(); });  // くり抜く形は一緒に写さない (M2-46)
    for (Deformer& d : o.deforms) {  // 散布で置くオブジェクトも (M2-50)
        d.scatter.surface.clear();
        d.scatter.weights.clear();
    }
    o.time_in = 0.0f;
    o.time_out = -1.0f;
    for (const std::string& ref : object_material_refs(o)) {
        if (find_material(out, ref)) continue;
        if (const Material* m = find_material(scene, ref)) out.materials.push_back(*m);
    }
    out.objects.push_back(std::move(o));
    return out;
}

std::vector<std::string> add_preset_objects(Scene& scene, const StoredPreset& preset, std::string_view project_file, Vec3 position) {
    Scene s = preset.scene;
    place_preset_assets(s, project_file);
    if (!s.objects.empty()) s.objects.front().name = preset.name;
    const std::vector<std::string> added = paste_objects(scene, write_scene_compact(s));
    for (Object& o : scene.objects) {
        if (!o.parent.empty() || std::find(added.begin(), added.end(), o.id) == added.end()) continue;
        Vec3& p = o.transform.position;
        p = {p.x + position.x, p.y + position.y, p.z + position.z};
    }
    return added;
}

std::vector<AssetPath> scene_assets(const Scene& scene) {
    std::vector<AssetPath> out;
    each_asset(scene, [&](const AssetPath& a) {
        AssetPath file{a.path, a.absolute, -1};
        if (std::find(out.begin(), out.end(), file) == out.end()) out.push_back(std::move(file));
    });
    return out;
}

void place_preset_assets(Scene& scene, std::string_view project_file) {
    each_asset(scene, [&](AssetPath& a) {
        if (!is_absolute_path(a.path)) return;
        const int image = a.image;
        a = make_asset_path(a.path, project_file);
        a.image = image;
    });
}

bool scene_uses_directory(const Scene& scene, std::string_view directory, std::string_view project_file) {
    const std::string head = lower_ascii(normalize_path(directory)) + "\\";
    bool used = false;
    each_asset(scene, [&](const AssetPath& a) {
        if (used) return;
        for (const std::string& c : asset_candidates(a, project_file)) used = used || lower_ascii(c).starts_with(head);
    });
    return used;
}

}  // namespace scene3d
