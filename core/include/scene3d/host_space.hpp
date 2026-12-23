#pragma once
// 3Dシーン core: 本体 (AviUtl2) の 3D 空間へ置くための計算 (M2-18)
//
// 本体と同じカメラで自前の描画をし、その絵を物の形に「画面の位置 = 画像の座標」で貼って、本体のポリゴン描画 (draw_poly) で描く。
// 絵は自前の質感のまま、奥行きは本体の深度で決まるので、本体のオブジェクトと正しく重なり、交わる。
//   1. host_view: 本体の頂点シェーダの行列から、視点・向き・焦点距離を取り出す
//   2. HostGeometry: 描いた物の三角形を、貼る絵がずれない細かさに分けて、手前から並べる
//   3. HostGeometry::halo: 形の外に出る絵 (縁のなめらかな画素・発光) を載せる板。奥行きは近くの形に合わせる
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/camera.hpp"

namespace scene3d {

struct HostView {
    text3d::Mat4 matrix;  // シーンの座標 → クリップ座標 (行 × (x, y, z, 1))。本体の値のまま
    text3d::Vec3 eye;
    text3d::Vec3 right{1.0f, 0.0f, 0.0f};  // 画面右・画面下・視線の向き (長さ 1)
    text3d::Vec3 down{0.0f, 1.0f, 0.0f};
    text3d::Vec3 forward{0.0f, 0.0f, 1.0f};
    float focal_px = 1024.0f;   // 高さ height の絵での焦点距離
    float near_w = 1.0f;        // これより手前 (w が小さい所) は本体が描かない
    float w_per_depth = 1.0f;   // クリップ座標の w ÷ 視点からの奥行き (オブジェクトの拡大率が入っていると 1 でない)
};
// 本体の行列を読む。遠近のある正しいカメラの行列でなければ nullopt (向きが直交しない・縦横の倍率が合わない・壊れた値)
std::optional<HostView> host_view(const text3d::Mat4& matrix, float width, float height);
// 同じ写り方になるシーンのカメラ。scene_height: シーンの設定の高さ (画角は高さによらない)。
// base の id・名前・ピント・絞りは残す
Camera camera_from_host_view(const HostView& view, float height, const Camera& base);

// 本体のポリゴンの頂点 (SDK の VERTEX_TEXTURE と同じ並び)
struct HostVertex {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float u = 0.0f, v = 0.0f;
    float a = 1.0f;
};

class HostGeometry {
public:
    // width・height: 絵の大きさ (本体の描画先と同じにする)
    HostGeometry(const HostView& view, float width, float height);
    // 空にして、別の視点・大きさで使い直す。毎フレーム作ると、大きなメモリの確保のほうが計算より重い (Windows)
    void reset(const HostView& view, float width, float height);

    struct Point {
        text3d::Vec3 pos;                    // シーンの座標
        float cx = 0.0f, cy = 0.0f, w = 1.0f;  // クリップ座標
    };
    Point point(text3d::Vec3 pos) const;
    // 画面で時計回りの三角形が表 (描画の裏面カリングと同じ)。two_sided でなければ裏は捨てる
    void add(const Point& a, const Point& b, const Point& c, bool two_sided = false);
    // 同じ視点・大きさで別に集めた形を足す (形をスレッドに分けて集めるため。足す順が同じなら結果も同じ)
    void append(const HostGeometry& other);
    // 表の面・裏の面の順に、それぞれ手前から並べる (半透明の所や縁の画素を 2 回重ねないように、奥のものを本体の深度で落とす)
    std::vector<HostVertex> triangles() const;
    void triangles(std::vector<HostVertex>& out) const;  // out のメモリを使い回す
    // 形の外の絵を載せる板 (3 頂点ずつ)。reach_px: 形から何 px まで広げるか。形が無ければ空
    std::vector<HostVertex> halo(float reach_px) const;
    void halo(float reach_px, std::vector<HostVertex>& out) const;

    std::size_t triangle_count() const { return tris_.size(); }
    std::size_t input_count() const { return input_; }

private:
    struct Tri {
        Point p[3];
        std::int16_t row0 = 0, row1 = 0;  // 掛かる升目の行の範囲
        bool back = false;
    };
    void split(const Point& a, const Point& b, const Point& c, int depth);
    HostVertex vertex(const Point& p) const;
    void cover(const Tri& t, int row_begin, int row_end, std::vector<float>& front, std::vector<float>& back) const;

    HostView view_;
    float width_ = 1.0f, height_ = 1.0f;
    int cells_x_ = 1, cells_y_ = 1;  // 板の升目の数
    bool back_ = false;      // 分けている三角形は裏
    std::vector<Tri> tris_;
    std::size_t input_ = 0;
};

}  // namespace scene3d
