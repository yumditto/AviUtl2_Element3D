#pragma once
// シーンが使う外部ファイル (環境の画像・読み込むモデルなど) のパス。
// プロジェクトファイルの場所からの相対で持ち、プロジェクトのフォルダごと別の PC に移しても見つかるようにする。
// 予備に、最後に選んだときの絶対パスも持つ (相対で見つからなければこちらを探す)。
// パスは UTF-8。区切りは \ と / のどちらも受け付け、書くときは \ にそろえる (Windows のパス)
#include <string>
#include <string_view>
#include <vector>

namespace scene3d {

struct AssetPath {
    std::string path;      // プロジェクトファイルのフォルダからの相対 (相対にできなければ絶対)
    std::string absolute;  // 最後に選んだときの絶対パス (予備)
    int image = -1;        // 0 以上なら、ファイル (glTF・GLB) に埋め込まれた画像の番号 (glTF の images の順。M1-9)
    bool empty() const { return path.empty() && absolute.empty(); }
    bool operator==(const AssetPath&) const = default;
};

// "C:\..." "C:/..." "\\server\..." "\..." "/..." を絶対とみなす
bool is_absolute_path(std::string_view path);

// "." と ".." をたどり、区切りを \ にそろえる (".." が頭を越える分は残す)
std::string normalize_path(std::string_view path);

// 同じファイルかを比べる鍵 (normalize_path してから、ASCII の大文字を小文字に。Windows と同じ)
std::string path_key(std::string_view path);

// path のあるフォルダ (最後の区切りより前)。区切りが無ければ空
std::string parent_directory(std::string_view path);

// from_dir から target (どちらも絶対) への相対パス。ドライブ (やサーバー) が違うなど相対にできなければ空。
// 大文字・小文字は ASCII だけ区別しない (Windows と同じ)
std::string relative_path(std::string_view from_dir, std::string_view target);

// 選んだファイル (絶対パス) を、プロジェクトファイル (空ならまだ保存していない) から見たパスにする
AssetPath make_asset_path(std::string_view absolute, std::string_view project_file);

// file と同じフォルダから見た名前 name のファイル (モデルが使う画像など。M1-9)。name が絶対パスならそのまま
AssetPath sibling_asset(const AssetPath& file, std::string_view name);

// ファイルを探す順 (内蔵の画像 "builtin:..." ならそれだけ。text3d/builtin_image.hpp): プロジェクトからの相対 → path が絶対ならそれ → 予備の絶対パス
// → プリセットの保存先の中のファイルなら、今の保存先の同じ場所 (重なりは除く) → 参照先の中から探したもの (下の AssetFinder)
std::vector<std::string> asset_candidates(const AssetPath& asset, std::string_view project_file);

// プリセットの保存先 (本体の Plugin\scene3d の絶対パス。M2-31。preset_library.hpp)。プリセットの画像を使うシーンを、保存先の場所が
// 違うほかの PC で開いても、同じプリセットを入れてあれば見つかるようにする。起動のとき (ほかのスレッドを作る前) に 1 回だけ決める
void set_preset_root(std::string root);
const std::string& preset_root();

// 上の場所のどこにも無いファイルを、使う人が足したプリセットの参照先 (M2-71。preset_reader.hpp) の中から探す。
// candidates: 上の場所 (探す順)。見つからない・決められなければ空。どのスレッドからも呼ばれる。起動のときに 1 回だけ決める
using AssetFinder = std::string (*)(const std::vector<std::string>& candidates);
void set_asset_finder(AssetFinder finder);

// 画面に出す名前 (ファイル名だけ。内蔵の画像なら「木目 (内蔵)」、埋め込みの画像なら「a.glb (画像 1)」など)
std::string asset_file_name(const AssetPath& asset);
// 画面に出すパス (プロジェクトからの相対。内蔵の画像なら名前、埋め込みの画像なら後ろに「(画像 1)」)
std::string asset_shown_path(const AssetPath& asset);

}  // namespace scene3d
