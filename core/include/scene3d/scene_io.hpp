#pragma once
// 3Dシーン core: シーンファイル (JSON) の読み書き
//
// ファイルの入出力 (パスの扱い) はプラグイン層で行い、ここは文字列 (UTF-8) との変換だけを持つ。
// 形式は docs/scene-format.md。
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/json.hpp"
#include "scene3d/scene.hpp"

namespace scene3d {

struct LoadResult {
    bool ok = false;
    std::string error;                  // ok == false のときの理由
    std::vector<std::string> warnings;  // 読めたが気になること (知らない項目・型の違い・中身の矛盾)
};

// JSON の値からシーンを作る。古い版は新しい版へ直す。新しすぎる版・format が無いものは読まない
LoadResult scene_from_json(const json::Value& root, Scene& out);
json::Value scene_to_json(const Scene& scene);

// 文字列 (UTF-8) との変換
LoadResult parse_scene(std::string_view text, Scene& out);
std::string write_scene(const Scene& scene);  // 末尾に改行を付ける
// 1 行に詰めて書く (改行なし)。メディアオブジェクトの項目にシーンを入れるときに使う
std::string write_scene_compact(const Scene& scene);

}  // namespace scene3d
