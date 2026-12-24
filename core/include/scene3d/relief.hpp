#pragma once
// 3Dシーン core: 高さの画像で形そのものを彫る (M2-29。質感の「形も凹凸」)
//
// 高さの画像 (M1-11) はふつう、形を変えずに見え方だけをへこませる (視差)。「形も凹凸」がオンの質感では、その質感の面を
// 細かい三角形に割り、画像の高さの分だけ頂点を面の奥へ動かす。輪郭・影・ほかの物との重なり・当たり判定・変形・
// くり抜き合体にも凹凸が出る。画像の読み方 (一番明るい所 = 元の面、暗いほど奥・深さは画像 1 枚の大きさに対する割合) は視差と同じ。
//
// 動かし方: 点を「まわりの面を、それぞれの高さの分だけ奥へ平行に動かした面」の全部より奥へ、一番短く動かす (carve_offset)。
//   - 平らな所の点は面に垂直に、角の点は両方の面の分だけ動くので、同じ位置の点は 1 つのまま = 角にすき間ができない
//   - 角の近くの点は、角の向こうの面 (ReliefMesh::Side) が沈んだ分だけ内側へ滑る (滑らないと、沈んだ角の外に壁の端が残って立つ)。
//     なめらかに続く面 (球・円柱の側面など) は、向きが違っても 1 つの面として扱う
//   - 小さな丸み (角の丸め・ベベル) は、丸みの半径より深く彫ると裏返るので、そこから先は両側の面が出会う角にする
// 滑った点の画像の座標 (uv・rest) は、画像が元の場所にとどまるように直す。
// それでも裏返る三角形 (急な段を深く彫った所) は、まわりの動きにならして減らし (untangle)、残りは両面を描いて穴に見えないようにする。
// 法線は元の面のまま (陰影は、画素ごとに高さの画像から作る。parallax.hpp の height_normal)。
//
// 彫る深さは、反対側の面までの厚みで抑える (文字の線の太さなどを超えて裏返らないように)。
//
// 重さ: 割る・厚みを測る (prepare_relief) のは形・貼り方・深さの桁が変わったときだけ。画像のずらし・高さの強さを動かしたときは
// 頂点を動かす所 (apply_relief) だけをやり直す。ShapeBuilder が作り置く。
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/parallax.hpp"
#include "text3d/pbr.hpp"
#include "text3d/text_mesh.hpp"
#include "text3d/texture_map.hpp"
#include "text3d/uv_projection.hpp"

namespace scene3d {

// 頂点を動かすのに使う高さの画像 (使うチャンネルだけ。割る細かさに合わせて縮めたもの)
struct HeightImage {
    int width = 0, height = 0;
    std::shared_ptr<const std::vector<float>> values;  // 裏返した後の値 (0〜1)。行優先。width × height 個
    text3d::HeightRange range;   // 縮める前の画像の値の範囲 (hi = 元の面)
    std::string key;             // 画像の中身・チャンネル・大きさごとに違う (形の鍵に入れる)
    // uv の高さ (まわりの 4 画素を補う)
    float sample(text3d::Vec2 uv, text3d::TextureWrap wrap) const;
};

// 高さの画像の供給元 (プラグイン層で実装する)
class HeightImageSource {
public:
    virtual ~HeightImageSource() = default;
    // file の画像を、縦横が max_size 以下になる段まで縮めて返す。読めなければ null (形は動かさない)
    virtual std::shared_ptr<const HeightImage> open(const AssetPath& file, const std::string& project_file, int channel,
                                                    bool invert, int max_size) = 0;
};

// この質感が形を動かすか (オンで、高さの画像があり、強さが 0 でない)
bool has_relief(const Material& m);
// どれかの質感が形を動かすか (形を作るとき、質感を見るか決める)
bool has_relief(const Scene& scene);

// 形のどの面を、どの質感の高さで動かすか
struct ReliefFaces {
    // 高さで動かす質感 (Scene::materials の番号)
    std::vector<std::size_t> materials;
    // 面の枠 (mesh_material_slot) → materials の番号。-1 = 動かさない
    std::array<std::int16_t, text3d::kMeshMaterialSlots> of_slot{};
    // 読み込んだモデル: 塊の質感の番号 (ExtrudedGlyph::material) → materials の番号
    std::vector<std::int16_t> of_material;
    bool layered = false;    // 縁取りのある文字・押し出し (縁取りに隠れる側面は動かさない)
    bool outward = false;    // 引く形 (くり抜きの 2 つめから): 残る形の側 = 外へ動かす
    bool keep_open_edges = false;  // 開いた縁を動かさない (くり抜き・合体で縁取りの穴をふさげるように)
    bool empty() const { return materials.empty(); }
};
ReliefFaces relief_faces(const Scene& scene, const Object& object);

// 割る細かさの目安 (動かす塊の三角形の数の上限)
inline constexpr int kReliefTriangles = 150000;
inline constexpr int kBooleanReliefTriangles = 50000;  // くり抜き・合体の中の形 (組み合わせる計算が重いため)
inline constexpr int kDraftReliefTriangles = 20000;    // 粗い形 (ドラッグ中)
inline constexpr float kReliefSamples = 128.0f;        // 画像 1 枚を、これより細かくは割らない
// 彫る深さの上限: 反対側の面までの厚みに対する割合。反対側も動くとき / 動かないとき
inline constexpr float kReliefThickness = 0.32f;
inline constexpr float kReliefThicknessOneSide = 0.64f;

// 動かす値 (prepare_relief の後に変えてよいもの)
struct ReliefMap {
    std::shared_ptr<const HeightImage> image;  // null なら動かさない
    text3d::UvMatrix uv;
    text3d::TextureWrap wrap = text3d::TextureWrap::Repeat;
    float scale = 0.0f;  // 高さの強さ
};

// 動かす塊の大きさ (measure_relief。形と面の割り当てだけで決まる)
struct ReliefMeasure {
    double area = 0.0;               // 動かす塊の表面積 (px²)
    float size = 0.0f;               // 形の外接直方体の対角線
    std::vector<float> image_size;   // 画像 1 枚の、面の上での大きさ (px。拡大率 1 のとき)。ReliefFaces::materials の順
};
ReliefMeasure measure_relief(const text3d::TextMesh& mesh, const ReliefFaces& faces, const Scene& scene);

// 割る細かさ・深さの桁
struct ReliefPlan {
    float max_edge = 0.0f;       // 辺の上限 (px。√2 の累乗)。0 なら動かす面が無い
    float max_depth = 0.0f;      // 一番深い所の深さの桁 (px。2 の累乗へ切り上げ)
    std::vector<text3d::UvProjection> projections;  // ReliefFaces::materials の順
    std::vector<int> image_sizes;                   // 使う画像の縦横の上限 (同じ順。2 の累乗)
    bool empty() const { return !(max_edge > 0.0f); }
};
// triangles: 三角形の数の上限の目安
ReliefPlan relief_plan(const ReliefMeasure& measure, const ReliefFaces& faces, const Scene& scene, int triangles);
// 形の鍵に足す (prepare_relief の結果が同じなら同じ)
void append_relief_key(std::string& key, const ReliefFaces& faces, const ReliefPlan& plan);
// 形の鍵に足す (apply_relief の値)
void append_relief_key(std::string& key, const ReliefMap& map);

// 割って、点のつながり・厚みを調べた形
class ReliefMesh;
std::shared_ptr<const ReliefMesh> prepare_relief(const text3d::TextMesh& mesh, const ReliefFaces& faces, const ReliefPlan& plan);
// 高さの分だけ動かした形。maps: ReliefFaces::materials の順。外接直方体などは動かす前のまま (彫る向きは奥だけなので収まる)
text3d::TextMesh apply_relief(const ReliefMesh& mesh, const std::vector<ReliefMap>& maps);

// 点を動かす量: dot(normal, 動かす量) <= -depth を全部満たす、一番短いもの
struct CarvePlane {
    text3d::Vec3 normal;  // 長さ 1
    float depth = 0.0f;
};
text3d::Vec3 carve_offset(const CarvePlane* planes, std::size_t count);

}  // namespace scene3d
