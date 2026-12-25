#pragma once
// 3Dシーン core: 平面で切り落として作る、へこみの無い立体 (宝石・水晶の形の元。M2-43)
//
// 大きな箱から始めて、cut() で平面の外側を捨てていく。頂点は面どうしで番号を共有するので、何回切っても必ず閉じている。
// 平面のすぐ近く (eps 以内) の頂点は「平面の上」とみなすので、3 枚より多くの面が 1 点に集まる所 (宝石のとがった先など) でも、
// 目に見えない細かい面ができない。計算は倍精度。座標の向きは問わない (面の頂点は、外から見て右手系の反時計回り)。
#include <vector>

namespace scene3d {

struct DVec3 {
    double x = 0.0, y = 0.0, z = 0.0;
};
constexpr DVec3 operator+(DVec3 a, DVec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr DVec3 operator-(DVec3 a, DVec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr DVec3 operator*(DVec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr double dot(DVec3 a, DVec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr DVec3 cross(DVec3 a, DVec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double length(DVec3 a);
DVec3 normalize(DVec3 a);  // 長さ 0 はそのまま返す

class ConvexSolid {
public:
    struct Face {
        int id = -1;            // cut() に渡した番号 (初めの箱の面は -1)
        DVec3 normal;           // 外向き
        std::vector<int> loop;  // 頂点の番号
    };

    // lo〜hi の箱。eps: 平面の上とみなす距離
    ConvexSolid(DVec3 lo, DVec3 hi, double eps);

    // 平面 dot(n, p) = d の外側 (n の向く側) を捨て、切り口を番号 id の面にする。n は単位ベクトル。
    // 平面が立体に掛からなければ何もしない。全部が外側なら空になる
    void cut(DVec3 n, double d, int id);
    // 3 点を通る平面で切る。inside (立体の中の点) のある側を残す。3 点が 1 直線・平面が inside を通るときは何もしない
    void cut(DVec3 a, DVec3 b, DVec3 c, DVec3 inside, int id);

    // 頂点を動かす (拡大・回転・移動)。面の向きは動かした後の頂点から決め直す。f は裏返さない写し方に限る
    template <class F>
    void transform(F f) {
        for (DVec3& v : verts) v = f(v);
        update_normals();
    }

    bool empty() const { return faces.empty(); }

    std::vector<DVec3> verts;  // 切り落とした後の使わない頂点も残る (faces の loop が指すものだけを使う)
    std::vector<Face> faces;

private:
    void update_normals();
    double eps_;
    // cut() の作業場所 (呼ぶたびに確保しないように持っておく)
    struct Split {
        int a, b, at;
    };
    std::vector<double> dist_;
    std::vector<Split> split_;
    std::vector<int> next_, loop_;
};

// へこみの無い輪 (points の番号) を三角形に分ける。一直線に並んだ頂点があっても、つぶれた三角形を作らない。
// 3 つずつ、輪と同じ回り方の番号を out に足す
void triangulate_convex(const std::vector<DVec3>& points, const std::vector<int>& loop, std::vector<int>& out);

}  // namespace scene3d
