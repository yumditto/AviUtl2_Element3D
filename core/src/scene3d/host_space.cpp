#include "scene3d/host_space.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "text3d/parallel.hpp"

namespace scene3d {

namespace {

using text3d::Vec3;

constexpr float kRadToDeg = 57.2957795f;
constexpr int kCell = 4;                // 形の外の絵を載せる板の升目 (px)。輪郭の近くはこの細かさ
constexpr int kBlock = 4;               // 輪郭から離れた所は、縦横この数の升目を 1 枚に
constexpr int kSuper = 4;               // もっと離れた所と形の中は、縦横この数の塊を 1 枚に
constexpr float kMaxErrorPx = 0.35f;    // 貼った絵のずれの上限。0.5 px 未満なら、補間なしで同じ画素を読む
constexpr float kMaxEdgePx = 128.0f;    // 並べる順と升目の奥行きが粗くならないように、大きな三角形も分ける
constexpr int kMaxSplit = 40;           // 分ける深さの上限 (1 回で辺 1 本を半分に)
constexpr std::size_t kMaxTriangles = 1500000;

Vec3 row3(const text3d::Mat4& m, int r) { return {m.m[r][0], m.m[r][1], m.m[r][2]}; }

}  // namespace

std::optional<HostView> host_view(const text3d::Mat4& m, float width, float height) {
    for (const auto& r : m.m) {
        for (const float v : r) {
            if (!std::isfinite(v)) return std::nullopt;
        }
    }
    if (!(width > 0.0f) || !(height > 0.0f)) return std::nullopt;
    const Vec3 x = row3(m, 0), y = row3(m, 1), w = row3(m, 3);
    const float lx = text3d::length(x), ly = text3d::length(y), lw = text3d::length(w);
    if (lx < 1e-9f || ly < 1e-9f || lw < 1e-9f) return std::nullopt;
    HostView v;
    v.matrix = m;
    v.right = x * (1.0f / lx);
    v.down = y * (-1.0f / ly);
    v.forward = w * (1.0f / lw);
    constexpr float kSkew = 1e-3f;
    if (std::abs(text3d::dot(v.right, v.down)) > kSkew || std::abs(text3d::dot(v.right, v.forward)) > kSkew ||
        std::abs(text3d::dot(v.down, v.forward)) > kSkew) {
        return std::nullopt;
    }
    if (text3d::dot(text3d::cross(v.right, v.down), v.forward) < 0.0f) return std::nullopt;  // 裏返し
    const float fx = lx / lw * width * 0.5f, fy = ly / lw * height * 0.5f;
    if (std::abs(fx - fy) > fy * 0.01f) return std::nullopt;  // 縦横の倍率が違う
    v.focal_px = fy;
    v.w_per_depth = lw;
    // 視点: クリップ座標の x・y・w がどれも 0 になる点 (3 つの向きは直交するので、向きごとに解ける)
    v.eye = v.right * (-m.m[0][3] / lx) + v.down * (m.m[1][3] / ly) + v.forward * (-m.m[3][3] / lw);
    // 近くの面: z = near・w = 奥行き (逆向きの深度) なら、z / w = 1 になる w
    const bool reversed = text3d::length(row3(m, 2)) < 1e-6f && m.m[2][3] > 0.0f;
    v.near_w = reversed ? m.m[2][3] : lw;
    return v;
}

Camera camera_from_host_view(const HostView& view, float height, const Camera& base) {
    Camera c = base;
    c.position = view.eye;
    // 注視点までの距離は、ピントを決めていないときの焦点の距離になる。シーンの原点の奥行きにする (前に無ければ 1000)
    const float origin = text3d::dot(Vec3{} - view.eye, view.forward);
    c.target = view.eye + view.forward * (origin > 1.0f ? origin : 1000.0f);
    c.fov = std::clamp(2.0f * std::atan(height * 0.5f / view.focal_px) * kRadToDeg, 1.0f, 170.0f);
    // 傾き: look_at が決める画面下から、本体の画面下まで何度回すか (camera_from_host と同じ)
    Vec3 r = text3d::cross(Vec3{0.0f, 1.0f, 0.0f}, view.forward);
    if (text3d::length(r) < 1e-6f) r = text3d::cross(Vec3{0.0f, 0.0f, 1.0f}, view.forward);
    if (text3d::length(r) < 1e-6f) r = {1.0f, 0.0f, 0.0f};
    r = text3d::normalize(r);
    const Vec3 d = text3d::cross(view.forward, r);
    c.roll = std::atan2(text3d::dot(view.down, r), text3d::dot(view.down, d)) * kRadToDeg;
    return c;
}

HostGeometry::HostGeometry(const HostView& view, float width, float height) { reset(view, width, height); }

void HostGeometry::reset(const HostView& view, float width, float height) {
    view_ = view;
    width_ = std::max(width, 1.0f);
    height_ = std::max(height, 1.0f);
    cells_x_ = static_cast<int>(std::ceil(width_ / kCell));
    cells_y_ = static_cast<int>(std::ceil(height_ / kCell));
    tris_.clear();
    input_ = 0;
}

HostGeometry::Point HostGeometry::point(Vec3 p) const {
    const auto& m = view_.matrix.m;
    const auto row = [&](int r) { return m[r][0] * p.x + m[r][1] * p.y + m[r][2] * p.z + m[r][3]; };
    return {p, row(0), row(1), row(3)};
}

void HostGeometry::add(const Point& a, const Point& b, const Point& c, bool two_sided) {
    ++input_;
    // 向き: クリップ座標の行列式 (視点の後ろにまたがっていても正しい)。クリップ座標は上が正なので、画面で時計回りなら負
    const auto det2 = [](const Point& p, const Point& q) {
        return static_cast<double>(p.cx) * q.cy - static_cast<double>(q.cx) * p.cy;
    };
    const double det = det2(a, b) * c.w + det2(b, c) * a.w + det2(c, a) * b.w;
    if (det == 0.0) return;  // 真横から見た面
    back_ = det > 0.0;
    if (back_ && !two_sided) return;
    // 視点の近くの面で切る (またぐ三角形は、画面の位置が決まらない頂点があるため)
    const float near = view_.near_w * 1.001f;
    const Point* p[3] = {&a, &b, &c};
    int inside = 0;
    for (const Point* q : p) inside += q->w >= near ? 1 : 0;
    if (inside == 0) return;
    if (inside == 3) {
        split(a, b, c, 0);
        return;
    }
    std::array<Point, 4> poly;
    std::size_t n = 0;
    for (int i = 0; i < 3; ++i) {
        const Point& s = *p[i];
        const Point& e = *p[(i + 1) % 3];
        if (s.w >= near) poly[n++] = s;
        if ((s.w >= near) != (e.w >= near)) {
            const float t = (near - s.w) / (e.w - s.w);
            Point q = point(s.pos + (e.pos - s.pos) * t);
            q.w = std::max(q.w, near);
            poly[n++] = q;
        }
    }
    for (std::size_t i = 2; i < n; ++i) split(poly[0], poly[i - 1], poly[i], 0);
}

void HostGeometry::split(const Point& a, const Point& b, const Point& c, int depth) {
    // 画面の外
    if ((a.cx > a.w && b.cx > b.w && c.cx > c.w) || (a.cx < -a.w && b.cx < -b.w && c.cx < -c.w) ||
        (a.cy > a.w && b.cy > b.w && c.cy > c.w) || (a.cy < -a.w && b.cy < -b.w && c.cy < -c.w)) {
        return;
    }
    // 本体は画像の座標を奥行きに合わせて補間するので、辺の途中で「画面の位置」からずれる。ずれは、画面での長さ L と両端の w から
    // 辺の真ん中で L × |w1 - w2| / (2 (w1 + w2))。辺の両端だけで決めるので、隣の三角形とも同じ所で分かれる
    const auto cost = [&](const Point& p, const Point& q) {
        const float dx = (p.cx / p.w - q.cx / q.w) * width_ * 0.5f, dy = (p.cy / p.w - q.cy / q.w) * height_ * 0.5f;
        const float len = std::sqrt(dx * dx + dy * dy);
        const float error = len * std::abs(p.w - q.w) / (2.0f * (p.w + q.w));
        return std::max(error / kMaxErrorPx, len / kMaxEdgePx);
    };
    const float ab = cost(a, b), bc = cost(b, c), ca = cost(c, a);
    const float worst = std::max({ab, bc, ca});
    if (worst <= 1.0f || depth >= kMaxSplit || tris_.size() >= kMaxTriangles) {
        // 画面で面積の無い三角形 (真横から見た面) は描かれない
        const float ax = a.cx / a.w, ay = a.cy / a.w;
        const float area = (b.cx / b.w - ax) * (c.cy / c.w - ay) - (c.cx / c.w - ax) * (b.cy / b.w - ay);
        if (area == 0.0f) return;
        const auto row = [&](float v) {
            return static_cast<std::int16_t>(std::clamp(static_cast<int>(std::floor(v * height_ / kCell)), 0, cells_y_ - 1));
        };
        const float y[3] = {0.5f - ay * 0.5f, 0.5f - b.cy / b.w * 0.5f, 0.5f - c.cy / c.w * 0.5f};
        tris_.push_back({{a, b, c}, row(std::min({y[0], y[1], y[2]})), row(std::max({y[0], y[1], y[2]})), back_});
        return;
    }
    const auto mid = [&](const Point& p, const Point& q) { return point((p.pos + q.pos) * 0.5f); };
    if (ab == worst) {
        const Point m = mid(a, b);
        split(a, m, c, depth + 1);
        split(m, b, c, depth + 1);
    } else if (bc == worst) {
        const Point m = mid(b, c);
        split(a, b, m, depth + 1);
        split(a, m, c, depth + 1);
    } else {
        const Point m = mid(c, a);
        split(a, b, m, depth + 1);
        split(m, b, c, depth + 1);
    }
}

// 三角形の掛かる升目に奥行きを書く (row_begin〜row_end の行だけ)。輪郭の外の画素に使うので、front は表の面のうち奥のもの
// (丸い形の輪郭・側面の奥の端)、back は裏の面のうち一番手前 (表の無い升目 = 裏から見た板に使う)
void HostGeometry::cover(const Tri& t, int row_begin, int row_end, std::vector<float>& front, std::vector<float>& back) const {
    float px[3], py[3], inv[3];
    float w0 = std::numeric_limits<float>::infinity(), w1 = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const Point& p = t.p[i];
        px[i] = (p.cx / p.w * 0.5f + 0.5f) * width_ / kCell;
        py[i] = (0.5f - p.cy / p.w * 0.5f) * height_ / kCell;
        inv[i] = 1.0f / p.w;
        w0 = std::min(w0, p.w);
        w1 = std::max(w1, p.w);
    }
    const float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
    const auto range = [](const float* v, int n, int& lo, int& hi) {
        lo = std::clamp(static_cast<int>(std::floor(std::min({v[0], v[1], v[2]}))), 0, n - 1);
        hi = std::clamp(static_cast<int>(std::floor(std::max({v[0], v[1], v[2]}))), 0, n - 1);
    };
    int x0, x1, y0, y1;
    range(px, cells_x_, x0, x1);
    range(py, cells_y_, y0, y1);
    const bool one = x0 == x1 && y0 == y1;
    y0 = std::max(y0, row_begin);
    y1 = std::min(y1, row_end - 1);
    // 重心座標 (升目の座標の 1 次式)。升目の中で一番大きくなる角でも負なら、その升目に掛かっていない
    float gx[3], gy[3], g0[3];
    for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3, k = (i + 2) % 3;
        gx[i] = (py[j] - py[k]) / area;
        gy[i] = (px[k] - px[j]) / area;
        g0[i] = (px[j] * py[k] - px[k] * py[j]) / area;
    }
    // 1 / w も升目の座標の 1 次式
    const float ix = gx[0] * inv[0] + gx[1] * inv[1] + gx[2] * inv[2];
    const float iy = gy[0] * inv[0] + gy[1] * inv[1] + gy[2] * inv[2];
    const float i0 = g0[0] * inv[0] + g0[1] * inv[1] + g0[2] * inv[2];
    for (int y = y0; y <= y1; ++y) {
        // この行で掛かっている升目の範囲: gx x + r >= 0 を 3 つとも満たす所 (x は升目の真ん中)
        float from = static_cast<float>(x0) + 0.5f, to = static_cast<float>(x1) + 0.5f;
        const float cy = static_cast<float>(y) + 0.5f;
        for (int i = 0; i < 3 && !one; ++i) {
            const float r = gy[i] * cy + g0[i] + 0.5f * (std::abs(gx[i]) + std::abs(gy[i]));
            if (gx[i] > 0.0f) {
                from = std::max(from, -r / gx[i]);
            } else if (gx[i] < 0.0f) {
                to = std::min(to, -r / gx[i]);
            } else if (r < 0.0f) {
                to = from - 1.0f;
            }
        }
        const int xa = static_cast<int>(std::ceil(from - 0.5f)), xb = static_cast<int>(std::floor(to - 0.5f));
        for (int x = xa; x <= xb; ++x) {
            const float iw = ix * (static_cast<float>(x) + 0.5f) + iy * cy + i0;
            const float w = iw > 0.0f ? std::clamp(1.0f / iw, w0, w1) : w1;
            const std::size_t at = static_cast<std::size_t>(y) * static_cast<std::size_t>(cells_x_) + static_cast<std::size_t>(x);
            if (!t.back) {
                front[at] = std::max(front[at], w);
            } else if (back[at] == 0.0f || w < back[at]) {
                back[at] = w;
            }
        }
    }
}

void HostGeometry::append(const HostGeometry& other) {
    tris_.insert(tris_.end(), other.tris_.begin(), other.tris_.end());
    input_ += other.input_;
}

HostVertex HostGeometry::vertex(const Point& p) const {
    return {p.pos.x, p.pos.y, p.pos.z, p.cx / p.w * 0.5f + 0.5f, 0.5f - p.cy / p.w * 0.5f, 1.0f};
}

std::vector<HostVertex> HostGeometry::triangles() const {
    std::vector<HostVertex> out;
    triangles(out);
    return out;
}

void HostGeometry::triangles(std::vector<HostVertex>& out) const {
    // 真ん中の奥行きの順。半透明の所と縁だけのためなので、対数で 4096 段に分けて数えて並べる (三角形の数に比例する時間)
    constexpr int kBins = 4096;  // 裏の面はこの後ろに続ける
    float lo = std::numeric_limits<float>::infinity(), hi = 0.0f;
    const auto depth = [](const Tri& t) { return t.p[0].w + t.p[1].w + t.p[2].w; };
    for (const Tri& t : tris_) {
        lo = std::min(lo, depth(t));
        hi = std::max(hi, depth(t));
    }
    out.resize(tris_.size() * 3);
    if (tris_.empty()) return;
    const float scale = hi > lo ? static_cast<float>(kBins - 1) / std::log(hi / lo) : 0.0f;
    const auto bin = [&](const Tri& t) {
        const int b = std::clamp(static_cast<int>(std::log(depth(t) / lo) * scale), 0, kBins - 1);
        return static_cast<std::size_t>(t.back ? b + kBins : b);
    };
    std::vector<std::size_t> start(kBins * 2 + 1, 0);
    std::vector<std::uint16_t> bins(tris_.size());
    for (std::size_t i = 0; i < tris_.size(); ++i) {
        const std::size_t b = bin(tris_[i]);
        bins[i] = static_cast<std::uint16_t>(b);
        ++start[b + 1];
    }
    for (std::size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
    for (std::size_t i = 0; i < tris_.size(); ++i) {
        const std::size_t at = start[bins[i]]++ * 3;
        for (std::size_t k = 0; k < 3; ++k) out[at + k] = vertex(tris_[i].p[k]);
    }
}

std::vector<HostVertex> HostGeometry::halo(float reach_px) const {
    std::vector<HostVertex> out;
    halo(reach_px, out);
    return out;
}

void HostGeometry::halo(float reach_px, std::vector<HostVertex>& out) const {
    out.clear();
    if (tris_.empty()) return;
    const auto index = [](int x, int y, int w) { return static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x); };
    // 升目ごとの形の奥行き (w。無ければ 0)。行の帯ごとに並べて書く
    std::vector<float> cell(index(0, cells_y_, cells_x_), 0.0f), back(cell.size(), 0.0f);
    constexpr int kBands = 16;
    text3d::parallel_for(kBands, [&](std::size_t band) {
        const int b0 = cells_y_ * static_cast<int>(band) / kBands, b1 = cells_y_ * static_cast<int>(band + 1) / kBands;
        for (const Tri& t : tris_) {
            if (t.row1 >= b0 && t.row0 < b1) cover(t, b0, b1, cell, back);
        }
        for (std::size_t i = index(0, b0, cells_x_); i < index(0, b1, cells_x_); ++i) {
            if (cell[i] <= 0.0f) cell[i] = back[i];
        }
    });
    // 塊ごとの、形のある升目の数と、一番近い「形のある塊」の奥行き・そこまでの距離 (塊の数。行きと帰りの 2 回で近い所から順に伝える)
    struct Block {
        float w = 0.0f;
        int covered = 0;
        int dx = 0, dy = 0;
        int d2() const { return dx * dx + dy * dy; }
    };
    const int nx = (cells_x_ + kBlock - 1) / kBlock, ny = (cells_y_ + kBlock - 1) / kBlock;
    std::vector<Block> blocks(index(0, ny, nx));
    bool any = false;
    for (int y = 0; y < cells_y_; ++y) {
        for (int x = 0; x < cells_x_; ++x) {
            const float w = cell[index(x, y, cells_x_)];
            if (w <= 0.0f) continue;
            Block& b = blocks[index(x / kBlock, y / kBlock, nx)];
            ++b.covered;
            b.w = std::max(b.w, w);
            any = true;
        }
    }
    if (!any) return;
    const auto take = [&](int x, int y, int dx, int dy) {
        const int sx = x + dx, sy = y + dy;
        if (sx < 0 || sy < 0 || sx >= nx || sy >= ny) return;
        const Block& s = blocks[index(sx, sy, nx)];
        Block& b = blocks[index(x, y, nx)];
        if (s.w <= 0.0f || b.covered > 0) return;
        const int ex = s.dx + dx, ey = s.dy + dy;
        if (b.w > 0.0f && ex * ex + ey * ey >= b.d2()) return;
        b.w = s.w;
        b.dx = ex;
        b.dy = ey;
    };
    for (int y = 0; y < ny; ++y) {
        for (int x = 0; x < nx; ++x) {
            for (const auto& d : {std::array{-1, 0}, {0, -1}, {-1, -1}, {1, -1}}) take(x, y, d[0], d[1]);
        }
        for (int x = nx - 1; x >= 0; --x) take(x, y, 1, 0);
    }
    for (int y = ny - 1; y >= 0; --y) {
        for (int x = nx - 1; x >= 0; --x) {
            for (const auto& d : {std::array{1, 0}, {0, 1}, {1, 1}, {-1, 1}}) take(x, y, d[0], d[1]);
        }
        for (int x = 0; x < nx; ++x) take(x, y, -1, 0);
    }
    // 離れた所の奥行きをならし、塊の角ごとの値にする (奥行きの違う物の間で、発光が段にならないように)
    std::vector<float> smooth(blocks.size()), next(blocks.size());
    for (std::size_t i = 0; i < blocks.size(); ++i) smooth[i] = blocks[i].w;
    for (int pass = 0; pass < 4; ++pass) {
        for (int y = 0; y < ny; ++y) {
            for (int x = 0; x < nx; ++x) {
                const std::size_t at = index(x, y, nx);
                next[at] = smooth[at];
                if (blocks[at].covered > 0) continue;
                float sum = 0.0f;
                for (int sy = y - 1; sy <= y + 1; ++sy) {
                    for (int sx = x - 1; sx <= x + 1; ++sx) sum += smooth[index(std::clamp(sx, 0, nx - 1), std::clamp(sy, 0, ny - 1), nx)];
                }
                next[at] = sum / 9.0f;
            }
        }
        smooth.swap(next);
    }
    const auto corner_w = [&](int bx, int by) {
        const int x0 = std::clamp(bx - 1, 0, nx - 1), x1 = std::clamp(bx, 0, nx - 1);
        const int y0 = std::clamp(by - 1, 0, ny - 1), y1 = std::clamp(by, 0, ny - 1);
        return (smooth[index(x0, y0, nx)] + smooth[index(x1, y0, nx)] + smooth[index(x0, y1, nx)] + smooth[index(x1, y1, nx)]) * 0.25f;
    };
    // 升目の角 (x, y)、奥行き w の頂点
    const auto corner = [&](int x, int y, float w) {
        const float px = std::min(static_cast<float>(x * kCell), width_), py = std::min(static_cast<float>(y * kCell), height_);
        const float z = w / view_.w_per_depth;
        const Vec3 p = view_.eye + view_.forward * z + view_.right * ((px - width_ * 0.5f) / view_.focal_px * z) +
                       view_.down * ((py - height_ * 0.5f) / view_.focal_px * z);
        return HostVertex{p.x, p.y, p.z, px / width_, py / height_, 1.0f};
    };
    // w: 左上・右上・右下・左下
    const auto quad = [&](std::vector<HostVertex>& to, int x, int y, int xe, int ye, const std::array<float, 4>& w) {
        xe = std::min(xe, cells_x_);
        ye = std::min(ye, cells_y_);
        const HostVertex q[4] = {corner(x, y, w[0]), corner(xe, y, w[1]), corner(xe, ye, w[2]), corner(x, ye, w[3])};
        for (const int i : {0, 1, 2, 0, 2, 3}) to.push_back(q[i]);
    };
    const auto far_quad = [&](std::vector<HostVertex>& to, int bx, int by, int size) {
        const int xe = std::min(bx + size, nx), ye = std::min(by + size, ny);
        quad(to, bx * kBlock, by * kBlock, xe * kBlock, ye * kBlock,
             {corner_w(bx, by), corner_w(xe, by), corner_w(xe, ye), corner_w(bx, ye)});
    };
    // 輪郭の近くの升目: 一番近い形の奥行き (kNear 升目まで)
    constexpr int kNear = 3;
    static const std::vector<std::array<int, 3>> kAround = [] {
        std::vector<std::array<int, 3>> v;
        for (int y = -kNear; y <= kNear; ++y) {
            for (int x = -kNear; x <= kNear; ++x) {
                if (x * x + y * y <= kNear * kNear) v.push_back({x * x + y * y, x, y});
            }
        }
        std::sort(v.begin(), v.end());
        return v;
    }();
    const float reach = std::max(reach_px, 0.0f) / kCell + 1.0f;  // 1: 升目の中の形が端に接していることがある
    const float block_reach = reach / kBlock + 1.5f;              // 塊どうしの距離で (多めに)
    const auto near_block = [&](std::vector<HostVertex>& to, int bx, int by) {
        const int bw = std::min(kBlock, cells_x_ - bx * kBlock), bh = std::min(kBlock, cells_y_ - by * kBlock);
        std::array<float, kBlock * kBlock> w{};
        const float c00 = corner_w(bx, by), c10 = corner_w(bx + 1, by), c01 = corner_w(bx, by + 1), c11 = corner_w(bx + 1, by + 1);
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw; ++x) {
                float& v = w[index(x, y, kBlock)];
                for (const auto& [d2, dx, dy] : kAround) {
                    if (static_cast<float>(d2) > reach * reach) break;
                    const int sx = bx * kBlock + x + dx, sy = by * kBlock + y + dy;
                    if (sx < 0 || sy < 0 || sx >= cells_x_ || sy >= cells_y_) continue;
                    v = cell[index(sx, sy, cells_x_)];
                    if (v > 0.0f) break;
                }
                if (v > 0.0f || reach <= static_cast<float>(kNear)) continue;
                const float fx = (static_cast<float>(x) + 0.5f) / kBlock, fy = (static_cast<float>(y) + 0.5f) / kBlock;
                v = (c00 * (1.0f - fx) + c10 * fx) * (1.0f - fy) + (c01 * (1.0f - fx) + c11 * fx) * fy;
            }
        }
        // 横に並ぶ、奥行きのほぼ同じ升目は 1 枚に (奥のほうに合わせる)
        for (int y = 0; y < bh; ++y) {
            for (int x = 0; x < bw;) {
                float lo = w[index(x, y, kBlock)], hi = lo;
                int e = x + 1;
                if (lo > 0.0f) {
                    for (; e < bw; ++e) {
                        const float v = w[index(e, y, kBlock)], l = std::min(lo, v), h = std::max(hi, v);
                        if (!(v > 0.0f) || h - l > l * 0.004f) break;
                        lo = l;
                        hi = h;
                    }
                    quad(to, bx * kBlock + x, by * kBlock + y, bx * kBlock + e, by * kBlock + y + 1, {hi, hi, hi, hi});
                }
                x = e;
            }
        }
    };
    const auto cells_in = [&](int bx, int by) { return std::min(kBlock, cells_x_ - bx * kBlock) * std::min(kBlock, cells_y_ - by * kBlock); };
    std::vector<std::vector<HostVertex>> rows(static_cast<std::size_t>((ny + kSuper - 1) / kSuper));  // 行ごとに並べて作る
    text3d::parallel_for(rows.size(), [&](std::size_t row) {
        std::vector<HostVertex>& to = rows[row];
        const int sy = static_cast<int>(row) * kSuper;
        for (int sx = 0; sx < nx; sx += kSuper) {
            const int xe = std::min(sx + kSuper, nx), ye = std::min(sy + kSuper, ny);
            bool inside = true, away = true, out_of_reach = true;
            float w = 0.0f;
            for (int y = sy; y < ye; ++y) {
                for (int x = sx; x < xe; ++x) {
                    const Block& b = blocks[index(x, y, nx)];
                    inside = inside && b.covered == cells_in(x, y);
                    away = away && b.d2() > kSuper * kSuper;
                    out_of_reach = out_of_reach && static_cast<float>(b.d2()) > block_reach * block_reach;
                    w = std::max(w, b.w);
                }
            }
            if (out_of_reach) continue;
            if (inside) {
                quad(to, sx * kBlock, sy * kBlock, xe * kBlock, ye * kBlock, {w, w, w, w});  // 形の中 (小さな穴だけがあり得る)
                continue;
            }
            if (away) {
                far_quad(to, sx, sy, kSuper);
                continue;
            }
            for (int y = sy; y < ye; ++y) {
                for (int x = sx; x < xe; ++x) {
                    const Block& b = blocks[index(x, y, nx)];
                    if (b.covered == cells_in(x, y)) {
                        quad(to, x * kBlock, y * kBlock, (x + 1) * kBlock, (y + 1) * kBlock, {b.w, b.w, b.w, b.w});
                    } else if (b.d2() <= 2) {
                        near_block(to, x, y);  // 形のある塊と、その隣
                    } else if (static_cast<float>(b.d2()) <= block_reach * block_reach) {
                        far_quad(to, x, y, 1);
                    }
                }
            }
        }
    });
    std::size_t total = 0;
    for (const std::vector<HostVertex>& v : rows) total += v.size();
    out.reserve(total);
    for (const std::vector<HostVertex>& v : rows) out.insert(out.end(), v.begin(), v.end());
}

}  // namespace scene3d
