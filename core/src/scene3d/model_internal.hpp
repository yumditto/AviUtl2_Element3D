#pragma once
// 3Dシーン core (内部): モデルの読み込みの共通部品 (model.cpp / model_obj.cpp / model_gltf.cpp / model_svg.cpp)
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "scene3d/model.hpp"

namespace scene3d::detail {

// UTF-8 のパス → std::filesystem::path (Windows でも日本語のパスを開けるように u8string から作る)
std::filesystem::path fs_path(std::string_view utf8);
// ファイルの中身 (読めなければ空)
std::optional<std::string> read_file(const std::string& utf8_path);
// path のフォルダと name をつなぐ (name が絶対ならそのまま)。区切りは path に合わせる
std::string join_path(const std::string& path_of_file, std::string_view name);

// 法線が無い部品に法線を作る。smooth_deg > 0: 面の向きの差がこの角度以下の隣の面と平均する (同じ位置の頂点どうし)。
// 0: 面ごと (頂点を三角形ごとに分ける)
void make_normals(ModelPart& part, float smooth_deg);
// 部品の三角形を数え、範囲を足す
void finish_model(ModelFile& file);

// SVG の形 (平らな形を押し出したもの) を mesh に足す。scale・offset: SVG の px → シーンの単位
void build_svg_mesh(const ModelFile& file, const Object& object, bool draft, float scale, text3d::Vec2 offset,
                    text3d::TextMesh& mesh);

}  // namespace scene3d::detail
