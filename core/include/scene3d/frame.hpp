#pragma once
// 3Dシーン core: その瞬間のシーン (evaluate の結果) から、描くのに要る値を求める
//
// カメラの行列・オブジェクトの位置 (親をたどる)・面ごとの質感。D3D11 には依存しないので、
// メディアオブジェクトとエディタの両方がこれを使い、同じ写り方にする。
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <optional>

#include "scene3d/camera_object.hpp"
#include "scene3d/scene.hpp"
#include "text3d/camera.hpp"
#include "text3d/pbr.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

struct FrameCamera {
    text3d::Mat4 view_proj;
    text3d::Vec3 eye;
    text3d::Vec3 target;
    float focal_px = 1024.0f;  // 出力の大きさでの焦点距離 × focal_scale
    float near_z = 1.0f;
    float far_z = 100000.0f;
    float focus_distance = 1000.0f;  // ピントの距離 (被写界深度)
};

// width, height: 描く大きさ (px)。focal_scale: 描く大きさ / 出力の大きさ。
// 縦の画角 (fov) は出力の高さで決まるので、エディタのように出力と違う大きさで描くときも写り方は変わらない
// (焦点距離 = 出力の高さから求めた値 × focal_scale)。
// output_height: 出力 (シーンの設定) の高さ。カメラが null なら正面 1000 の既定のカメラ
FrameCamera make_frame_camera(const Camera* camera, float width, float height, float output_height,
                              float focal_scale = 1.0f);
// 描画カメラ (active_camera の結果) から。カメラが無ければ正面 1000 の既定のカメラ
inline FrameCamera make_frame_camera(const std::optional<Camera>& camera, float width, float height, float output_height,
                                     float focal_scale = 1.0f) {
    return make_frame_camera(camera ? &*camera : nullptr, width, height, output_height, focal_scale);
}

// 視点の向き (エディタのマウス操作用)。right: 画面右、down: 画面下、forward: 視線 (look_at と同じ)
struct CameraBasis {
    text3d::Vec3 right{1.0f, 0.0f, 0.0f};
    text3d::Vec3 down{0.0f, 1.0f, 0.0f};
    text3d::Vec3 forward{0.0f, 0.0f, 1.0f};
};
CameraBasis camera_basis(text3d::Vec3 eye, text3d::Vec3 target);

// 視点のグリッド (12/22): 床 (y = 0 の XZ 面) の線。エディタの視点に重ねて描く (描画には出ない)
struct GridLine {
    text3d::Vec3 a, b;
    int axis = -1;       // 0: X 軸 (z = 0 の線)・2: Z 軸 (x = 0 の線)・-1: ほかの線
    bool major = false;  // 10 本ごとの太い線
    float fade = 1.0f;   // 端ほど薄く (1: 真ん中 〜 0: 端)
};
// 視点から注視点までの距離 distance に合うセルの幅 (10 の累乗。1000 なら 100)
float grid_spacing(float distance);
// (center_x, center_z) のまわりに、幅 spacing のセルを片側 count 本ずつ。center は 10 セルの倍数に寄せる (動かしても線が揺れない)
std::vector<GridLine> grid_lines(float center_x, float center_z, float spacing, int count);
// 3D の線分 a-b を画面 (幅 width・高さ height) に写す。視点の近くの面 (near) より後ろは切る。全部後ろなら false
bool project_segment(const text3d::Mat4& view_proj, text3d::Vec3 a, text3d::Vec3 b, float width, float height, float near,
                     text3d::ScreenPoint& out_a, text3d::ScreenPoint& out_b);

// 注視点のまわりの角度 (text3d::orbit_eye の逆)。orbit_eye(target, yaw, pitch, distance) == eye
struct OrbitAngles {
    float yaw_deg = 0.0f;
    float pitch_deg = 0.0f;  // 正で上から見下ろす
    float distance = 0.0f;
};
OrbitAngles orbit_angles(text3d::Vec3 target, text3d::Vec3 eye);

// レンズ (ドリーズーム): 画角を fov_from から fov_to に変えたとき、注視点の面の大きさが変わらない視点。
// 注視点への向きはそのままで距離だけ変える (画角を広げると近づき、遠近が強くなる)
text3d::Vec3 dolly_zoom_eye(text3d::Vec3 eye, text3d::Vec3 target, float fov_from_deg, float fov_to_deg);

// 位置・回転 (X → Y → Z)・拡大の行列 (v' = T * R * S * v)
text3d::Mat4 transform_matrix(const Transform& t);
// 親をたどったワールド行列 (親子の輪は validate で弾く前提だが、念のため 64 段で止める)
// ids は scene の id の表 (S4-8。null なら順に調べる。何度も呼ぶときに渡す)
text3d::Mat4 world_matrix(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);
// 親をたどって見えるか (自分か親のどれかが visible == false なら見えない)
bool is_visible(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);
// 描くか・視点のクリックに当たるか・吸着の相手になるか・照らすか (M2-73)。is_visible で、ソロ表示で隠していないもの。
// ほかの物の場所や形を決める計算 (くり抜き・散布の表面・注視点など) では、これではなく is_visible を使う
bool is_shown(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

// オブジェクトの面ごと・縁ごとの質感 (FaceMaterialIds と Border::material から)。
// 空の id は「前面と同じ」、前面も空 / 見つからなければ既定の質感 (金)
// 画像のある質感は PbrMaterial::textures = Scene::materials の番号 + 1 (M1-5)
text3d::MeshMaterials object_materials(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

// モデルのファイルの質感の順の描く値 (M1-2。数の上限なし)。無い番号・空の id は 1 つ目、それも無ければ既定の質感 (金)。
// object_materials のモデルの枠 (36 個目まで) と同じ値
std::vector<text3d::PbrMaterial> model_materials(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);

struct FrameObject {
    const Object* object = nullptr;  // scene の中を指す
    text3d::Mat4 world;  // 形の座標 → ワールド (world_matrix に、モデルの見た目の大きさ model_draw_scale を掛けたもの)
    text3d::MeshMaterials materials;
    // モデルの質感 (ファイルの順。model_materials)。モデル以外は空。形の塊の質感の番号 (ExtrudedGlyph::material) で指す
    std::vector<text3d::PbrMaterial> model_materials;
};

// 描く文字オブジェクト (見えるものだけ、シーンの順)
std::vector<FrameObject> frame_objects(const Scene& scene);

// 後ろが透けて見える質感 (クリスタル・ダイヤなど、出力のαが 1 未満になる面) を使っているか
bool has_see_through(const text3d::MeshMaterials& materials);
// 後ろが透ける質感 (透けて見える割合か、半透明で不透明度 < 1。text3d::is_translucent) を使っているか。
// 不透明なものの後に奥から重ねて描く (draw_order)。モデルはファイルの全部の質感を見る
bool has_translucent(const text3d::MeshMaterials& materials);
bool has_translucent(const FrameObject& object);

// 描く順 (objects の番号)。不透明なものを先にシーンの順で、透けるもの (has_translucent) を後に奥から (視点からの奥行き = 形の中心の w が
// 大きい順) に並べる。透けるものは手前のものほど後に描き、後ろのものに重ねる (同じ奥行きならシーンの順)。
// centers: 各オブジェクトの形の中心 (オブジェクトの座標。形がまだ無ければ原点)。
// fading: 半透明の文字がある (文字アニメのフェード中) なら 1。透けるものと同じ組に入れる (M2-41。空なら全部 0)
std::vector<std::size_t> draw_order(const std::vector<FrameObject>& objects, const std::vector<text3d::Vec3>& centers,
                                    const FrameCamera& camera, std::span<const std::uint8_t> fading = {});

// 視点の点 (x, y: 描く大きさ width × height の px、左上が原点) に写っている一番手前のオブジェクトの id。
// camera は make_frame_camera を同じ width・height で作ったもの。見えるもの (frame_objects) だけを、形の三角形で調べる
// (裏向きの面も当てる)。mesh_of: オブジェクトの形 (まだ無ければ null)。文字アニメで動かした形ではなく動かす前の形で
// 当てる。当たらなければ空。
// shape_of: オブジェクトの表面に置く散布 (M2-50) の写しに当てるのに使う (SceneCopies。空なら、表面に置く散布は元の 1 つに当てる)
std::string pick_object(const Scene& scene, const FrameCamera& camera, float width, float height, float x, float y,
                        const std::function<const text3d::TextMesh*(const Object&)>& mesh_of, const ShapeLookup& shape_of = {});

// 視点の点に写っている一番手前の面 (M1-3。質感のドラッグ＆ドロップで、離した所の枠を決める)
struct SurfaceHit {
    std::string id;         // オブジェクトの id
    text3d::FaceId face;    // 当たった三角形の面の種類 (縁・面)
    // 当たった塊の質感の番号 (ExtrudedGlyph::material。読み込んだモデル)。kNoGlyphMaterial なら face で決まる
    std::uint32_t material = 0xffffffffu;
    float depth = 0.0f;     // 視点の奥行き (w)
    // 当たった三角形の頂点 (形の座標。変形の前)。モデルのどのメッシュかを探すため (model_mesh_at。M1-7)
    std::array<text3d::Vec3, 3> triangle{};
};
// pick_object と同じ当て方で、当たった面も返す。当たらなければ空
std::optional<SurfaceHit> pick_surface(const Scene& scene, const FrameCamera& camera, float width, float height, float x,
                                       float y, const std::function<const text3d::TextMesh*(const Object&)>& mesh_of,
                                       const ShapeLookup& shape_of = {});
// 文字のオブジェクトの形 mesh で、視点の点に写っている一番手前の文字 (縁取りは除く) の番号 (ExtrudedGlyph::text_index =
// 制御文字を除いた文字列の位置)。当たらなければ -1 (M2-10: 文字ごとに選ぶ)
int pick_letter(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, const FrameCamera& camera,
                float width, float height, float x, float y, const ShapeLookup& shape_of = {});
// 形 mesh の text_index の文字 (縁取りは除く) の外接直方体 (オブジェクトの座標、変形の前)。形の無い文字なら nullopt
std::optional<text3d::Bounds> letter_bounds(const text3d::TextMesh& mesh, std::size_t text_index);

}  // namespace scene3d
