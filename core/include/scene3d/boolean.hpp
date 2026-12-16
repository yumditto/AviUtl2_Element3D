#pragma once
// 3Dシーン core: くり抜き・合体 (S6-6。立体どうしの引く・足す・重なり)
//
// 形 (TextMesh) を閉じた立体として Manifold (third_party/manifold) で組み合わせる。結果は 1 つの形にまとめず、
// 「入れた形ごとに、残った面」に分けて返す (BooleanPart)。それぞれ元の形の座標のままなので、描くときは元のオブジェクトの
// 位置・質感・効果でそのまま描ける (くり抜いた穴の壁は、くり抜いた形の面 = その形の質感で出る)。
//
// 残った面の頂点の値 (法線・rest・色・面の種類・文字の番号など) は、元の三角形の中で補間する (面の種類などは元の三角形のもの)。
// 元の形の三角形を 1 つずつ別の面として渡すので、元の分け方 (なめらかな面・角) はそのまま残る。
// 閉じていない形 (厚みの無い面・穴の開いたモデル) は組み合わせられない (closed = false。その形は使わずに、元の形のまま返す)。
#include <cstddef>
#include <memory>
#include <string_view>
#include <span>
#include <vector>

#include "text3d/camera.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

// 組み合わせ方 (前までの結果に対して)。引く = くり抜く、足す = 合体、重なり = 両方に入っている所だけ残す
enum class BooleanOp { Subtract, Union, Intersect };
inline constexpr int kBooleanOpCount = 3;
const char* boolean_op_label(BooleanOp op);  // 引く・足す・重なり
const char* boolean_op_name(BooleanOp op);   // シーンファイルの名前 subtract / union / intersect
bool boolean_op_from_name(std::string_view name, BooleanOp& out);

// 形を閉じた立体にしたもの (作り置き用。形が同じなら作り直さない)。文字と縁取りは重なっているので 1 つの立体に合わせてある。
// 中身は Manifold。1 つのスレッドから使う
struct BooleanSolid;
std::shared_ptr<const BooleanSolid> make_boolean_solid(const text3d::TextMesh& mesh);
// 閉じた立体にできた (くり抜き・合体に使える)
bool is_closed(const BooleanSolid& solid);

struct BooleanInput {
    const text3d::TextMesh* mesh = nullptr;  // null・空なら使わない
    // mesh を make_boolean_solid したもの (作り置き)。null ならここで作る。
    // 同じ solid を 2 つの入力に使うと結果の面の持ち主を分けられないので、2 つめ以降はここで作り直す
    std::shared_ptr<const BooleanSolid> solid;
    text3d::Mat4 matrix;  // 形の座標 → 組み合わせる座標 (拡大率の負 = 裏返しも可)
    BooleanOp op = BooleanOp::Subtract;  // 1 つめ (元) では使わない
};

struct BooleanPart {
    text3d::TextMesh mesh;  // 残った面 (入れた形の座標)。閉じていない形なら元の形のまま
    bool closed = true;     // 閉じた立体として使えた
    bool used = false;      // 組み合わせに使った (閉じていて、空でない)
};

struct BooleanResult {
    std::vector<BooleanPart> parts;  // inputs と同じ順
    bool ok = false;                 // 組み合わせた (元が閉じた立体だった)
    std::size_t triangles = 0;       // 残った面の三角形の数 (全部の parts)
};

// inputs[0] を元に、inputs[1..] を順に op で組み合わせる。元が閉じていなければ ok = false で、parts は元の形のまま
BooleanResult boolean_meshes(std::span<const BooleanInput> inputs);

// 形が閉じた立体か (くり抜き・合体に使えるか)。テスト・エディタの表示用
bool is_closed_solid(const text3d::TextMesh& mesh);

}  // namespace scene3d
