#pragma once
// 3Dシーン core (内部): モデルの読み込みの共通部品 (model.cpp / model_obj.cpp / model_gltf.cpp / model_svg.cpp)
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "scene3d/model.hpp"

namespace scene3d::detail {

// UTF-8 のパス → std::filesystem::path (Windows でも日本語のパスを開けるように u8string から作る)
std::filesystem::path fs_path(std::string_view utf8);
// ファイルの中身 (読めなければ空)
std::optional<std::string> read_file(const std::string& utf8_path);
// path のフォルダと name をつなぐ (name が絶対ならそのまま)。区切りは path に合わせる
std::string join_path(const std::string& path_of_file, std::string_view name);

// 知らせを足す (同じものは 1 回だけ)
void add_note(ModelFile& file, std::string note);
// 画像 1 枚 = uv × scale + offset (左上が原点) になるように、スロットの拡大率・回転 (度)・ずらしを決める
// (スロットは画像の中心のまわりに拡大・回転するので、ずらしを直す)。先に slot.wrap を決めておく
void set_slot_transform(TextureSlot& slot, text3d::Vec2 scale, float rotation, text3d::Vec2 offset);

// 質感の名前 → ModelFile::materials の番号
using MaterialNames = std::unordered_map<std::string, std::uint32_t>;
// OBJ の mtllib が指す MTL を探して names に足す (もうあるものは足さない)。whole = 行の残り全体 (名前は空白を含むことがある)、
// words = 語ごと (何個も並べて書ける)。無ければ同じ名前のファイルをモデルのフォルダから、それも無ければ OBJ と同じ名前の .mtl。
// 見つかったか。names に入れるのはモデルのフォルダからの名前 (絶対ならそのまま)
bool find_mtl(const std::string& model_path, const std::string& whole, const std::vector<std::string>& words,
              std::vector<std::string>& names);
// MTL を読み、質感を名前で materials に入れる (同じ名前があれば書き換え、無ければ足す)。
// notes: 使わないものを知らせる先 (null なら知らせない)
void read_mtl(const std::string& model_path, const std::string& mtl_name, std::vector<ModelMaterial>& materials,
              MaterialNames& by_name, ModelFile* notes);

// glTF の uri が指す別のファイルの名前 (JSON のエスケープと URI の %20 などを直したもの)。埋め込み (data:) なら空
std::string gltf_file_uri(const char* uri);
// glTF・GLB が使う別のファイル (.bin・画像) の名前 (モデルのフォルダから。書いてある順。読めなければ空)。JSON だけを読む
std::vector<std::string> gltf_file_names(const std::string& path);
// OBJ が使う別のファイル (.mtl と、その画像) の名前 (同じ)。面は読まない
std::vector<std::string> obj_file_names(const std::string& path);

// 法線が無い部品に法線を作る。smooth_deg > 0: 面の向きの差がこの角度以下の隣の面と平均する (同じ位置の頂点どうし)。
// 0: 面ごと (頂点を三角形ごとに分ける)
void make_normals(ModelPart& part, float smooth_deg);
// メッシュの名前を重なりなしで ModelFile::meshes に足す (同じ名前は「名前 (2)」。空なら「メッシュ」。M1-7)
class MeshNames {
public:
    std::uint32_t add(ModelFile& file, std::string_view name);

private:
    std::unordered_map<std::string, int> used_;  // 名前 → 最後に付けた番号
};
// 部品の終わりに足す三角形のメッシュを mesh にする (前と同じなら何もしない。三角形を足す前に呼ぶ)
void begin_mesh_run(ModelPart& part, std::uint32_t mesh);
// 部品の三角形を数え、範囲を足す
void finish_model(ModelFile& file);

// SVG の形 (平らな形を押し出したもの) を mesh に足す。scale・offset: SVG の px → シーンの単位
void build_svg_mesh(const ModelFile& file, const Object& object, bool draft, float scale, text3d::Vec2 offset,
                    text3d::TextMesh& mesh);

}  // namespace scene3d::detail
