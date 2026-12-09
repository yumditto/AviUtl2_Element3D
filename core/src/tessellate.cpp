#include "text3d/tessellate.hpp"

#include <tesselator.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace text3d {

namespace {

struct TessDeleter {
    void operator()(TESStesselator* t) const { tessDeleteTess(t); }
};
using TessPtr = std::unique_ptr<TESStesselator, TessDeleter>;

// libtess2 の入力範囲 (TESS_MAX_VALID_INPUT_VALUE) より十分小さい値に制限する
constexpr float kMaxCoordinate = 1.0e6f;
// これより小さい面積の三角形・輪郭は捨てる (px^2)
constexpr float kMinArea = 1.0e-6f;
// 一直線とみなす前後の辺の角度 (sin)。約 0.0006 度
constexpr float kCollinearSin = 1.0e-5f;

bool valid_point(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::abs(p.x) < kMaxCoordinate && std::abs(p.y) < kMaxCoordinate;
}

bool add_contours(TESStesselator* tess, const std::vector<Contour>& contours) {
    bool any = false;
    for (const auto& c : contours) {
        if (c.size() < 3) continue;
        bool ok = true;
        for (const auto& p : c) ok = ok && valid_point(p);
        if (!ok) continue;
        static_assert(sizeof(Vec2) == sizeof(TESSreal) * 2, "Vec2 must be two packed floats");
        tessAddContour(tess, 2, c.data(), static_cast<int>(sizeof(Vec2)), static_cast<int>(c.size()));
        any = true;
    }
    return any && tessGetStatus(tess) == TESS_STATUS_OK;
}

int to_tess_rule(FillRule rule) {
    return rule == FillRule::EvenOdd ? TESS_WINDING_ODD : TESS_WINDING_NONZERO;
}

}  // namespace

FlatShape tessellate(const Outline& outline) {
    FlatShape shape;
    if (outline.empty()) return shape;

    // 法線を固定して、自動計算による向きの揺れを無くす
    const TESSreal normal[3] = {0.0f, 0.0f, 1.0f};

    // 1. 塗りつぶし規則で重なりを解消した境界輪郭を得る
    TessPtr boundary_tess(tessNewTess(nullptr));
    if (!boundary_tess || !add_contours(boundary_tess.get(), outline.contours)) return shape;
    if (!tessTesselate(boundary_tess.get(), to_tess_rule(outline.fill_rule), TESS_BOUNDARY_CONTOURS, 0, 2, normal)) {
        return {};
    }
    {
        const TESSreal* verts = tessGetVertices(boundary_tess.get());
        const TESSindex* elems = tessGetElements(boundary_tess.get());
        const int nelems = tessGetElementCount(boundary_tess.get());
        double total_area = 0.0;
        for (int i = 0; i < nelems; ++i) {
            const TESSindex base = elems[i * 2];
            const TESSindex count = elems[i * 2 + 1];
            if (count < 3) continue;
            Contour c;
            c.reserve(static_cast<size_t>(count));
            for (TESSindex j = 0; j < count; ++j) {
                const size_t k = static_cast<size_t>(base + j) * 2;
                c.push_back({verts[k], verts[k + 1]});
            }
            // 直線の途中の点は、キャップに面積ゼロの三角形と T字接合を作るので取り除く
            c = remove_collinear_points(c, kCollinearSin);
            if (c.size() < 3) continue;
            const float area = signed_area(c);
            if (std::abs(area) < kMinArea) continue;
            total_area += area;
            shape.boundaries.push_back(std::move(c));
        }
        // libtess2 の境界輪郭は外側と穴で向きが逆にそろう。全体の符号 (= 外側の符号) が
        // 規約 (外側が正) と逆なら全輪郭を反転する
        if (total_area < 0.0) {
            for (auto& c : shape.boundaries) std::reverse(c.begin(), c.end());
        }
    }
    if (shape.boundaries.empty()) return {};

    // 2. 整理済みの輪郭を三角形に分割する (重なりが無いので非ゼロ規則でよい)
    TessPtr tri_tess(tessNewTess(nullptr));
    if (!tri_tess || !add_contours(tri_tess.get(), shape.boundaries)) return {};
    if (!tessTesselate(tri_tess.get(), TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 2, normal)) return {};

    const TESSreal* verts = tessGetVertices(tri_tess.get());
    const int nverts = tessGetVertexCount(tri_tess.get());
    shape.cap_vertices.reserve(static_cast<size_t>(nverts));
    for (int i = 0; i < nverts; ++i) {
        shape.cap_vertices.push_back({verts[i * 2], verts[i * 2 + 1]});
    }
    const TESSindex* elems = tessGetElements(tri_tess.get());
    const int nelems = tessGetElementCount(tri_tess.get());
    shape.cap_indices.reserve(static_cast<size_t>(nelems) * 3);
    for (int i = 0; i < nelems; ++i) {
        const TESSindex* tri = &elems[i * 3];
        if (tri[0] == TESS_UNDEF || tri[1] == TESS_UNDEF || tri[2] == TESS_UNDEF) continue;
        auto a = static_cast<std::uint32_t>(tri[0]);
        auto b = static_cast<std::uint32_t>(tri[1]);
        auto c = static_cast<std::uint32_t>(tri[2]);
        const float area2 = cross(shape.cap_vertices[b] - shape.cap_vertices[a], shape.cap_vertices[c] - shape.cap_vertices[a]);
        // 面積ゼロの三角形も捨てない。3点が一直線に並ぶ三角形 (穴の辺と対角線が重なる場合など) を捨てると、
        // 隣の三角形の辺の途中に頂点が残り (T字接合)、ラスタライズで点状の隙間が出ることがある
        // 規約: y 下向き画面で時計回り (2D 外積が正)
        if (area2 < 0.0f) std::swap(b, c);
        shape.cap_indices.insert(shape.cap_indices.end(), {a, b, c});
    }
    if (shape.cap_indices.empty()) return {};
    return shape;
}

}  // namespace text3d
