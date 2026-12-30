#include "ui_icons.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include "ui_theme.hpp"

namespace scene3d::plugin::ui {

namespace {

constexpr float kPi = 3.14159265f;

// 24×24 のマスの座標で線を引く
struct Pen {
    ImDrawList* dl;
    ImVec2 org;   // マスの左上
    float scale;  // マス 1 つの px
    ImU32 col;
    float line;

    ImVec2 at(ImVec2 p) const { return ImVec2(org.x + p.x * scale, org.y + p.y * scale); }
    // 折れ線 (角は途中の点の続きとしてつなぐ)
    void path(std::initializer_list<ImVec2> points, bool closed = false) const {
        for (const ImVec2& p : points) dl->PathLineTo(at(p));
        dl->PathStroke(col, closed ? ImDrawFlags_Closed : ImDrawFlags_None, line);
    }
    void circle(ImVec2 c, float r) const { dl->AddCircle(at(c), r * scale, col, 0, line); }
    // 角度は度 (0 = 右、90 = 下)
    void arc(ImVec2 c, float r, float from, float to) const {
        dl->PathArcTo(at(c), r * scale, from * kPi / 180.0f, to * kPi / 180.0f);
        dl->PathStroke(col, ImDrawFlags_None, line);
    }
    // 楕円 (from〜to は度。円と同じ向き)
    void ellipse(ImVec2 c, float rx, float ry) const { dl->AddEllipse(at(c), ImVec2(rx * scale, ry * scale), col, 0.0f, 0, line); }
    void ellipse_arc(ImVec2 c, float rx, float ry, float from, float to) const {
        dl->PathEllipticalArcTo(at(c), ImVec2(rx * scale, ry * scale), 0.0f, from * kPi / 180.0f, to * kPi / 180.0f);
        dl->PathStroke(col, ImDrawFlags_None, line);
    }
    // 外接円に頂点を並べた形 (最初の頂点の向き from、度)。inner: 間に挟む内側の頂点の半径 (0 なら挟まない)
    void star(ImVec2 c, float r, int points, float from, float inner = 0.0f) const {
        const int n = inner > 0.0f ? points * 2 : points;
        for (int i = 0; i < n; ++i) {
            const float a = (from + 360.0f * static_cast<float>(i) / static_cast<float>(n)) * kPi / 180.0f, k = inner > 0.0f && i % 2 ? inner : r;
            dl->PathLineTo(at({c.x + std::cos(a) * k, c.y + std::sin(a) * k}));
        }
        dl->PathStroke(col, ImDrawFlags_Closed, line);
    }
    // 真ん中 c から外へ向く線を count 本 (半径 r0〜r1)
    void rays(ImVec2 c, float r0, float r1, int count, float from = 0.0f) const {
        for (int i = 0; i < count; ++i) {
            const float a = (from + 360.0f * static_cast<float>(i) / static_cast<float>(count)) * kPi / 180.0f, x = std::cos(a), y = std::sin(a);
            path({{c.x + x * r0, c.y + y * r0}, {c.x + x * r1, c.y + y * r1}});
        }
    }
    void curve(ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d) const { dl->AddBezierCubic(at(a), at(b), at(c), at(d), col, line); }
    void rect(ImVec2 a, ImVec2 b, float round) const { dl->AddRect(at(a), at(b), col, round * scale, ImDrawFlags_None, line); }
};

void eye(const Pen& p) {
    // まぶた (上下の弧) と瞳
    p.curve({2.5f, 12.0f}, {6.5f, 4.6f}, {17.5f, 4.6f}, {21.5f, 12.0f});
    p.curve({2.5f, 12.0f}, {6.5f, 19.4f}, {17.5f, 19.4f}, {21.5f, 12.0f});
    p.circle({12.0f, 12.0f}, 2.8f);
}

// 枠の四隅
void corners(const Pen& p) {
    for (const float x : {-1.0f, 1.0f}) {
        for (const float y : {-1.0f, 1.0f}) {
            p.path({{12.0f + x * 3.6f, 12.0f + y * 8.0f}, {12.0f + x * 8.0f, 12.0f + y * 8.0f}, {12.0f + x * 8.0f, 12.0f + y * 3.6f}});
        }
    }
}

void lock(const Pen& p, bool closed) {
    p.rect({5.0f, 11.0f}, {19.0f, 20.5f}, 2.0f);
    // つる (外しているときは、右の足が本体から離れて上がる)
    const float lift = closed ? 0.0f : 2.0f;
    p.arc({12.0f, 8.0f - lift}, 4.0f, 180.0f, 360.0f);
    p.path({{8.0f, 8.0f - lift}, {8.0f, 11.0f}});
    if (closed) p.path({{16.0f, 8.0f}, {16.0f, 11.0f}});
}

// 左へ戻る矢印 (mirror なら右へ)
void turn_back(const Pen& p, bool mirror) {
    const auto x = [mirror](float v) { return mirror ? 24.0f - v : v; };
    p.path({{x(9.0f), 14.0f}, {x(4.0f), 9.0f}, {x(9.0f), 4.0f}});
    p.path({{x(4.0f), 9.0f}, {x(14.5f), 9.0f}});
    p.arc({x(14.5f), 14.5f}, 5.5f, mirror ? 90.0f : -90.0f, mirror ? 270.0f : 90.0f);
    p.path({{x(14.5f), 20.0f}, {x(11.0f), 20.0f}});
}

// 4 つの先の星 (辺は内側へへこむ)
void sparkle(const Pen& p, ImVec2 c, float r) {
    const float a = r * 0.067f, b = r * 0.333f;
    const ImVec2 tip[5] = {{c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}, {c.x, c.y - r}};
    constexpr float kSide[4][2] = {{1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}, {-1.0f, -1.0f}};
    for (int i = 0; i < 4; ++i) {
        const float x = kSide[i][0], y = kSide[i][1];
        const ImVec2 near_x(c.x + x * b, c.y + y * a), near_y(c.x + x * a, c.y + y * b);
        const bool from_y = i % 2 == 0;  // 上下の先から始まる辺
        p.curve(tip[i], from_y ? near_y : near_x, from_y ? near_x : near_y, tip[i + 1]);
    }
}

// 六角の箱 (斜めから見た立方体の輪郭)
void hexagon(const Pen& p) { p.path({{12.0f, 2.8f}, {20.0f, 7.4f}, {20.0f, 16.6f}, {12.0f, 21.2f}, {4.0f, 16.6f}, {4.0f, 7.4f}}, true); }

// オブジェクトの種類の絵。違う絵なら false
bool draw_kind(const Pen& p, Icon icon) {
    switch (icon) {
        case Icon::Box:
            hexagon(p);
            p.path({{4.0f, 7.4f}, {12.0f, 12.0f}, {20.0f, 7.4f}});
            p.path({{12.0f, 12.0f}, {12.0f, 21.2f}});
            return true;
        case Icon::Sphere:
            p.circle({12.0f, 12.0f}, 8.8f);
            p.ellipse_arc({12.0f, 12.0f}, 8.2f, 3.2f, 0.0f, 180.0f);
            return true;
        case Icon::Cylinder:
            p.ellipse({12.0f, 5.8f}, 7.0f, 2.8f);
            p.path({{5.0f, 5.8f}, {5.0f, 18.2f}});
            p.path({{19.0f, 5.8f}, {19.0f, 18.2f}});
            p.ellipse_arc({12.0f, 18.2f}, 7.0f, 2.8f, 0.0f, 180.0f);
            return true;
        case Icon::Cone:
            p.path({{4.9f, 17.6f}, {12.0f, 2.8f}, {19.1f, 17.6f}});
            p.ellipse({12.0f, 18.2f}, 7.3f, 2.8f);
            return true;
        case Icon::Plane: p.path({{7.5f, 6.8f}, {21.5f, 6.8f}, {16.5f, 17.2f}, {2.5f, 17.2f}}, true); return true;
        case Icon::Torus:
            p.ellipse({12.0f, 12.0f}, 9.2f, 6.6f);
            p.ellipse({12.0f, 11.6f}, 3.8f, 1.9f);
            return true;
        case Icon::Gem:
            p.path({{7.2f, 4.8f}, {16.8f, 4.8f}, {21.2f, 10.0f}, {12.0f, 20.6f}, {2.8f, 10.0f}}, true);
            p.path({{2.8f, 10.0f}, {21.2f, 10.0f}});
            p.path({{8.6f, 10.0f}, {12.0f, 20.6f}, {15.4f, 10.0f}});
            return true;
        case Icon::Quartz:
            // 高さの違う 3 本の結晶 (群晶)
            p.path({{8.8f, 20.8f}, {8.8f, 7.0f}, {12.0f, 3.0f}, {15.2f, 7.0f}, {15.2f, 20.8f}});
            p.path({{8.8f, 14.6f}, {6.0f, 11.6f}, {3.2f, 14.6f}, {3.2f, 20.8f}, {20.8f, 20.8f}, {20.8f, 12.2f}, {18.0f, 9.2f}, {15.2f, 12.2f}});
            return true;
        case Icon::Rectangle: p.rect({2.8f, 6.0f}, {21.2f, 18.0f}, 0.0f); return true;
        case Icon::Ellipse: p.ellipse({12.0f, 12.0f}, 9.4f, 6.6f); return true;
        case Icon::Polygon: p.star({12.0f, 12.0f}, 9.4f, 6, 0.0f); return true;
        case Icon::Star: p.star({12.0f, 12.9f}, 10.0f, 5, -90.0f, 4.4f); return true;
        case Icon::Heart: {
            constexpr ImVec2 dip(12.0f, 7.6f), tip(12.0f, 20.6f);
            p.curve(dip, {14.0f, 2.8f}, {21.2f, 3.4f}, {21.2f, 9.2f});
            p.curve({21.2f, 9.2f}, {21.2f, 13.8f}, {15.0f, 17.4f}, tip);
            p.curve(dip, {10.0f, 2.8f}, {2.8f, 3.4f}, {2.8f, 9.2f});
            p.curve({2.8f, 9.2f}, {2.8f, 13.8f}, {9.0f, 17.4f}, tip);
            return true;
        }
        case Icon::Path:
            // 点と両側のハンドル、そこから下りる曲線
            p.rect({9.8f, 3.8f}, {14.2f, 8.2f}, 0.0f);
            p.path({{4.8f, 6.0f}, {9.8f, 6.0f}});
            p.path({{14.2f, 6.0f}, {19.2f, 6.0f}});
            p.circle({3.4f, 6.0f}, 1.5f);
            p.circle({20.6f, 6.0f}, 1.5f);
            p.curve({9.8f, 7.2f}, {5.6f, 9.4f}, {4.0f, 13.6f}, {4.0f, 19.6f});
            p.curve({14.2f, 7.2f}, {18.4f, 9.4f}, {20.0f, 13.6f}, {20.0f, 19.6f});
            return true;
        case Icon::Revolve:
            // つぼ (左右対称)
            for (const float side : {-1.0f, 1.0f}) {
                p.curve({12.0f + side * 4.4f, 3.4f}, {12.0f + side * 4.0f, 7.6f}, {12.0f + side * 1.6f, 8.0f}, {12.0f + side * 1.6f, 11.0f});
                p.curve({12.0f + side * 1.6f, 11.0f}, {12.0f + side * 1.6f, 14.0f}, {12.0f + side * 5.6f, 14.6f}, {12.0f + side * 5.6f, 20.6f});
            }
            p.path({{6.6f, 3.4f}, {17.4f, 3.4f}});
            p.path({{5.4f, 20.6f}, {18.6f, 20.6f}});
            return true;
        case Icon::Sweep:
            // レールの線と、両端の断面
            p.rect({2.8f, 16.4f}, {7.6f, 21.2f}, 0.0f);
            p.rect({16.4f, 2.8f}, {21.2f, 7.6f}, 0.0f);
            p.curve({7.6f, 18.4f}, {15.4f, 18.4f}, {8.6f, 5.6f}, {16.4f, 5.6f});
            return true;
        case Icon::Helix:
            // 横から見たばね (左右へ折り返しながら下りる)
            p.curve({18.4f, 3.0f}, {2.4f, 3.4f}, {2.4f, 7.0f}, {12.0f, 7.6f});
            p.curve({12.0f, 7.6f}, {21.6f, 8.2f}, {21.6f, 11.4f}, {12.0f, 12.0f});
            p.curve({12.0f, 12.0f}, {2.4f, 12.6f}, {2.4f, 15.8f}, {12.0f, 16.4f});
            p.curve({12.0f, 16.4f}, {21.6f, 17.0f}, {21.6f, 20.6f}, {5.6f, 21.0f});
            return true;
        case Icon::Text:
            p.path({{4.6f, 7.8f}, {4.6f, 4.4f}, {19.4f, 4.4f}, {19.4f, 7.8f}});
            p.path({{12.0f, 4.4f}, {12.0f, 19.8f}});
            p.path({{8.8f, 19.8f}, {15.2f, 19.8f}});
            return true;
        case Icon::Model:
            hexagon(p);
            p.path({{12.0f, 7.4f}, {16.4f, 15.0f}, {7.6f, 15.0f}}, true);
            p.path({{12.0f, 2.8f}, {12.0f, 7.4f}});
            p.path({{20.0f, 16.6f}, {16.4f, 15.0f}});
            p.path({{4.0f, 16.6f}, {7.6f, 15.0f}});
            return true;
        case Icon::LightSun:
            p.circle({12.0f, 12.0f}, 3.8f);
            p.rays({12.0f, 12.0f}, 6.8f, 9.6f, 8);
            return true;
        case Icon::LightPoint:
            // 電球
            p.arc({12.0f, 9.4f}, 6.4f, 130.0f, 410.0f);
            p.path({{7.9f, 14.3f}, {9.2f, 17.4f}, {14.8f, 17.4f}, {16.1f, 14.3f}});
            p.path({{9.8f, 21.0f}, {14.2f, 21.0f}});
            return true;
        case Icon::LightSpot:
            // 灯体と、下へ広がる光
            p.path({{9.6f, 3.0f}, {14.4f, 3.0f}, {17.2f, 9.4f}, {6.8f, 9.4f}}, true);
            p.path({{6.0f, 13.2f}, {3.4f, 20.6f}});
            p.path({{12.0f, 13.2f}, {12.0f, 20.6f}});
            p.path({{18.0f, 13.2f}, {20.6f, 20.6f}});
            return true;
        case Icon::LightArea:
            // 面と、まっすぐ下りる光
            p.rect({2.8f, 3.6f}, {21.2f, 9.4f}, 1.0f);
            for (const float x : {5.2f, 9.7f, 14.3f, 18.8f}) p.path({{x, 13.2f}, {x, 19.6f}});
            return true;
        case Icon::LightAmbient:
            // どの向きからも
            p.circle({12.0f, 12.0f}, 3.8f);
            for (int i = 0; i < 4; ++i) {
                const float a = 45.0f + 90.0f * static_cast<float>(i);
                p.arc({12.0f, 12.0f}, 9.0f, a - 28.0f, a + 28.0f);
            }
            return true;
        case Icon::Camera:
            p.rect({2.6f, 6.4f}, {15.4f, 17.6f}, 2.0f);
            p.path({{15.4f, 11.0f}, {21.4f, 7.4f}, {21.4f, 16.6f}, {15.4f, 13.0f}});
            return true;
        case Icon::Smoke:
            for (int i = 0; i < 3; ++i) {
                const float x = 5.6f + 6.4f * static_cast<float>(i), top = i == 1 ? 3.0f : 6.4f;
                p.curve({x, 21.0f}, {x - 4.4f, 15.6f}, {x + 4.4f, 11.4f}, {x, top});
            }
            return true;
        case Icon::Cloud:
            p.path({{6.8f, 18.4f}, {17.6f, 18.4f}});
            p.arc({6.8f, 14.4f}, 4.0f, 90.0f, 262.0f);
            p.arc({11.4f, 10.0f}, 5.2f, 176.0f, 338.0f);
            p.arc({17.6f, 13.4f}, 5.0f, -106.0f, 90.0f);
            return true;
        case Icon::Dust:
            p.circle({6.4f, 6.4f}, 2.4f);
            p.circle({17.0f, 8.6f}, 3.2f);
            p.circle({7.8f, 16.8f}, 3.0f);
            p.circle({17.4f, 18.4f}, 1.8f);
            p.circle({11.6f, 11.2f}, 1.1f);
            return true;
        case Icon::Glow:
            sparkle(p, {9.6f, 13.6f}, 7.6f);
            p.path({{18.4f, 3.0f}, {18.4f, 9.0f}});
            p.path({{15.4f, 6.0f}, {21.4f, 6.0f}});
            return true;
        case Icon::Snow:
            for (int i = 0; i < 3; ++i) {
                const float a = (90.0f + 60.0f * static_cast<float>(i)) * kPi / 180.0f, x = std::cos(a), y = std::sin(a);
                p.path({{12.0f - x * 9.4f, 12.0f - y * 9.4f}, {12.0f + x * 9.4f, 12.0f + y * 9.4f}});
                // 両端の枝
                for (const float s : {-1.0f, 1.0f}) {
                    const auto at = [&](float along, float side) { return ImVec2(12.0f + s * (x * along - y * side), 12.0f + s * (y * along + x * side)); };
                    p.path({at(9.0f, 2.6f), at(6.2f, 0.0f), at(9.0f, -2.6f)});
                }
            }
            return true;
        case Icon::Folder: p.path({{2.8f, 19.0f}, {2.8f, 5.0f}, {9.4f, 5.0f}, {11.8f, 8.0f}, {21.2f, 8.0f}, {21.2f, 19.0f}}, true); return true;
        case Icon::File:
            p.path({{5.5f, 3.0f}, {14.0f, 3.0f}, {18.5f, 7.6f}, {18.5f, 21.0f}, {5.5f, 21.0f}}, true);
            p.path({{13.8f, 3.4f}, {13.8f, 7.8f}, {18.2f, 7.8f}});
            return true;
        case Icon::OpenOutside:
            p.path({{10.5f, 5.0f}, {4.5f, 5.0f}, {4.5f, 19.5f}, {19.0f, 19.5f}, {19.0f, 13.5f}});
            p.path({{14.0f, 3.5f}, {20.5f, 3.5f}, {20.5f, 10.0f}});
            p.path({{20.2f, 3.8f}, {11.5f, 12.5f}});
            return true;
        case Icon::Boolean:
            p.circle({9.0f, 9.0f}, 6.2f);
            p.circle({15.0f, 15.0f}, 6.2f);
            return true;
        case Icon::Bend:
            // 4 分の 1 周の帯
            p.arc({20.6f, 20.6f}, 17.2f, 180.0f, 270.0f);
            p.arc({20.6f, 20.6f}, 9.0f, 180.0f, 270.0f);
            p.path({{3.4f, 20.6f}, {11.6f, 20.6f}});
            p.path({{20.6f, 3.4f}, {20.6f, 11.6f}});
            return true;
        case Icon::Twist:
            // ねじった柱 (面の境目が斜めに回る)
            p.path({{5.0f, 3.4f}, {19.0f, 3.4f}, {19.0f, 20.6f}, {5.0f, 20.6f}}, true);
            p.curve({5.0f, 11.4f}, {10.0f, 11.4f}, {13.4f, 8.6f}, {14.6f, 3.4f});
            p.curve({5.0f, 19.0f}, {12.0f, 18.4f}, {17.6f, 14.4f}, {19.0f, 7.6f});
            p.curve({12.6f, 20.6f}, {15.6f, 19.6f}, {18.0f, 17.4f}, {19.0f, 15.0f});
            return true;
        case Icon::Taper:
            // 上が細い柱と、真ん中の断面
            p.path({{9.2f, 3.4f}, {14.8f, 3.4f}, {20.6f, 20.6f}, {3.4f, 20.6f}}, true);
            p.path({{6.3f, 12.0f}, {17.7f, 12.0f}});
            return true;
        case Icon::Wave:
            for (int i = 0; i < 3; ++i) {
                const float x = 3.0f + 6.0f * static_cast<float>(i), y = i % 2 == 0 ? 3.6f : 20.4f;
                p.curve({x, 12.0f}, {x + 2.2f, y}, {x + 3.8f, y}, {x + 6.0f, 12.0f});
            }
            return true;
        case Icon::Noise:
            p.path({{2.8f, 13.0f}, {5.4f, 13.0f}, {7.6f, 6.0f}, {10.2f, 19.4f}, {13.0f, 8.4f}, {15.2f, 16.0f}, {17.2f, 10.6f}, {18.8f, 13.0f}, {21.2f, 13.0f}});
            return true;
        case Icon::Scatter:
            for (const ImVec2 c : {ImVec2(5.4f, 5.6f), ImVec2(14.6f, 4.6f), ImVec2(10.0f, 11.8f), ImVec2(18.8f, 12.2f), ImVec2(5.0f, 18.6f), ImVec2(14.4f, 19.0f)}) {
                p.rect({c.x - 1.9f, c.y - 1.9f}, {c.x + 1.9f, c.y + 1.9f}, 0.0f);
            }
            return true;
        case Icon::Entrance:
            p.path({{3.0f, 12.0f}, {15.6f, 12.0f}});
            p.path({{10.8f, 7.2f}, {15.6f, 12.0f}, {10.8f, 16.8f}});
            p.path({{20.4f, 4.0f}, {20.4f, 20.0f}});
            return true;
        case Icon::Typewriter:
            // 打った文字と、縦棒のカーソル
            p.path({{3.0f, 17.6f}, {7.0f, 6.4f}, {11.0f, 17.6f}});
            p.path({{4.4f, 13.6f}, {9.6f, 13.6f}});
            p.path({{17.4f, 4.4f}, {17.4f, 19.6f}});
            p.path({{14.8f, 4.4f}, {20.0f, 4.4f}});
            p.path({{14.8f, 19.6f}, {20.0f, 19.6f}});
            return true;
        case Icon::Delay:
            for (int i = 0; i < 3; ++i) {
                const float x = 3.0f + 4.6f * static_cast<float>(i), y = 6.0f + 6.0f * static_cast<float>(i);
                p.path({{x, y}, {x + 8.8f, y}});
            }
            return true;
        case Icon::Range:
            p.path({{7.4f, 4.4f}, {3.4f, 4.4f}, {3.4f, 19.6f}, {7.4f, 19.6f}});
            p.path({{16.6f, 4.4f}, {20.6f, 4.4f}, {20.6f, 19.6f}, {16.6f, 19.6f}});
            p.path({{8.6f, 12.0f}, {15.4f, 12.0f}});
            return true;
        case Icon::Wiggle:
            p.rect({9.0f, 5.0f}, {15.0f, 19.0f}, 0.0f);
            for (const float side : {-1.0f, 1.0f}) {
                p.path({{12.0f + side * 6.2f, 7.4f}, {12.0f + side * 8.4f, 10.4f}, {12.0f + side * 6.2f, 13.6f}, {12.0f + side * 8.4f, 16.6f}});
            }
            return true;
        case Icon::ArcText:
            p.arc({12.0f, 18.6f}, 5.8f, 180.0f, 360.0f);
            for (int i = 0; i < 5; ++i) {
                const float a = (190.0f + 40.0f * static_cast<float>(i)) * kPi / 180.0f, x = std::cos(a), y = std::sin(a);
                p.path({{12.0f + x * 8.2f, 18.6f + y * 8.2f}, {12.0f + x * 11.0f, 18.6f + y * 11.0f}});
            }
            return true;
        default: return false;
    }
}

}  // namespace

float icon_line(float size) { return std::max(size * kIconStroke / kIconGrid, px(kLine)); }

void draw_icon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 col) {
    const Pen p{dl, ImVec2(c.x - size * 0.5f, c.y - size * 0.5f), size / kIconGrid, col, icon_line(size)};
    if (draw_kind(p, icon)) return;
    switch (icon) {
        case Icon::Visible: eye(p); break;
        case Icon::Hidden:
            eye(p);
            p.path({{4.5f, 19.5f}, {19.5f, 4.5f}});
            break;
        case Icon::Lock: lock(p, true); break;
        case Icon::Unlock: lock(p, false); break;
        case Icon::Grip:
            // 2 列 3 段の小さな輪
            for (const float x : {9.0f, 15.0f}) {
                for (const float y : {6.0f, 12.0f, 18.0f}) p.circle({x, y}, 0.9f);
            }
            break;
        case Icon::Down: p.path({{6.5f, 9.5f}, {12.0f, 15.0f}, {17.5f, 9.5f}}); break;
        case Icon::Right: p.path({{9.5f, 6.5f}, {15.0f, 12.0f}, {9.5f, 17.5f}}); break;
        case Icon::Plus:
            p.path({{12.0f, 5.0f}, {12.0f, 19.0f}});
            p.path({{5.0f, 12.0f}, {19.0f, 12.0f}});
            break;
        case Icon::Shape:
            // 台の上の形
            p.path({{12.0f, 4.0f}, {20.0f, 14.5f}, {4.0f, 14.5f}}, true);
            p.path({{4.0f, 19.5f}, {20.0f, 19.5f}});
            break;
        case Icon::Material:
            // 球と、左上の照り返し
            p.circle({12.0f, 12.0f}, 8.5f);
            p.arc({12.0f, 12.0f}, 4.8f, 190.0f, 260.0f);
            break;
        case Icon::Modifier: {
            // 3 段のつまみ (上から順に掛ける)
            constexpr float kKnob[3] = {15.5f, 8.5f, 13.5f};
            for (int i = 0; i < 3; ++i) {
                const float y = 6.0f + 6.0f * static_cast<float>(i), x = kKnob[i];
                p.path({{3.5f, y}, {x - 2.0f, y}});
                p.circle({x, y}, 2.0f);
                p.path({{x + 2.0f, y}, {20.5f, y}});
            }
            break;
        }
        case Icon::TextAnim:
            // 動きの山 (イージングの曲線)
            p.curve({3.0f, 18.5f}, {8.5f, 18.5f}, {8.0f, 5.5f}, {12.0f, 5.5f});
            p.curve({12.0f, 5.5f}, {16.0f, 5.5f}, {15.5f, 18.5f}, {21.0f, 18.5f});
            break;
        case Icon::Effect: sparkle(p, {12.0f, 12.0f}, 9.0f); break;
        case Icon::Shadow:
            p.circle({12.0f, 8.6f}, 5.4f);
            p.ellipse({12.0f, 19.0f}, 8.0f, 2.2f);
            break;
        case Icon::Blur: {
            // 6 枚の羽根: 真ん中の六角形の辺を、片方だけ外の丸まで延ばす
            constexpr float r = 9.0f, hole = 4.4f, step = kPi / 3.0f;
            p.circle({12.0f, 12.0f}, r);
            for (int i = 0; i < 6; ++i) {
                const float a = step * static_cast<float>(i), b = a + step;
                const ImVec2 from(std::cos(a) * hole, std::sin(a) * hole), to(std::cos(b) * hole, std::sin(b) * hole);
                // from から to の向きへ進んで、半径 r に着く所 (辺の長さは hole と同じ)
                const float dx = (to.x - from.x) / hole, dy = (to.y - from.y) / hole, along = from.x * dx + from.y * dy;
                const float t = -along + std::sqrt(along * along + r * r - hole * hole);
                p.path({{12.0f + from.x, 12.0f + from.y}, {12.0f + from.x + dx * t, 12.0f + from.y + dy * t}});
            }
            break;
        }
        case Icon::Overview:
            p.rect({3.5f, 4.0f}, {20.5f, 20.0f}, 2.5f);
            p.path({{3.5f, 9.2f}, {20.5f, 9.2f}});
            p.path({{7.0f, 13.0f}, {13.0f, 13.0f}});
            p.path({{7.0f, 16.6f}, {17.0f, 16.6f}});
            break;
        case Icon::Undo: turn_back(p, false); break;
        case Icon::Redo: turn_back(p, true); break;
        case Icon::Expand:
            p.path({{14.0f, 4.0f}, {20.0f, 4.0f}, {20.0f, 10.0f}});
            p.path({{20.0f, 4.0f}, {13.5f, 10.5f}});
            p.path({{10.0f, 20.0f}, {4.0f, 20.0f}, {4.0f, 14.0f}});
            p.path({{4.0f, 20.0f}, {10.5f, 13.5f}});
            break;
        case Icon::Shrink:
            p.path({{14.0f, 4.0f}, {14.0f, 10.0f}, {20.0f, 10.0f}});
            p.path({{14.0f, 10.0f}, {20.5f, 3.5f}});
            p.path({{4.0f, 14.0f}, {10.0f, 14.0f}, {10.0f, 20.0f}});
            p.path({{10.0f, 14.0f}, {3.5f, 20.5f}});
            break;
        case Icon::Sliders:
            // 2 段のつまみ
            p.path({{3.5f, 8.0f}, {13.0f, 8.0f}});
            p.circle({15.5f, 8.0f}, 2.5f);
            p.path({{18.0f, 8.0f}, {20.5f, 8.0f}});
            p.path({{3.5f, 16.0f}, {6.0f, 16.0f}});
            p.circle({8.5f, 16.0f}, 2.5f);
            p.path({{11.0f, 16.0f}, {20.5f, 16.0f}});
            break;
        case Icon::Play: p.path({{7.5f, 4.5f}, {19.0f, 12.0f}, {7.5f, 19.5f}}, true); break;
        case Icon::Stop: p.rect({6.0f, 6.0f}, {18.0f, 18.0f}, 1.5f); break;
        case Icon::PreviousKey:
            p.path({{18.0f, 6.0f}, {9.0f, 12.0f}, {18.0f, 18.0f}}, true);
            p.path({{5.5f, 6.0f}, {5.5f, 18.0f}});
            break;
        case Icon::NextKey:
            p.path({{6.0f, 6.0f}, {15.0f, 12.0f}, {6.0f, 18.0f}}, true);
            p.path({{18.5f, 6.0f}, {18.5f, 18.0f}});
            break;
        case Icon::Trash:
            // ふた・持ち手・箱
            p.path({{4.0f, 6.8f}, {20.0f, 6.8f}});
            p.path({{9.0f, 6.8f}, {9.0f, 3.8f}, {15.0f, 3.8f}, {15.0f, 6.8f}});
            p.path({{6.2f, 6.8f}, {7.2f, 20.2f}, {16.8f, 20.2f}, {17.8f, 6.8f}});
            break;
        case Icon::Duplicate:
            p.path({{15.5f, 6.0f}, {15.5f, 3.5f}, {3.5f, 3.5f}, {3.5f, 15.5f}, {6.0f, 15.5f}});
            p.rect({8.5f, 8.5f}, {20.5f, 20.5f}, 1.5f);
            p.path({{14.5f, 11.5f}, {14.5f, 17.5f}});
            p.path({{11.5f, 14.5f}, {17.5f, 14.5f}});
            break;
        case Icon::Copy:
            p.path({{15.0f, 6.5f}, {15.0f, 3.0f}, {4.5f, 3.0f}, {4.5f, 16.5f}, {8.0f, 16.5f}});
            p.rect({8.5f, 7.0f}, {19.5f, 21.0f}, 1.5f);
            break;
        case Icon::Paste:
            // 板・はさみ・紙の行
            p.path({{8.5f, 5.0f}, {5.0f, 5.0f}, {5.0f, 21.0f}, {19.0f, 21.0f}, {19.0f, 5.0f}, {15.5f, 5.0f}});
            p.rect({8.5f, 3.0f}, {15.5f, 7.0f}, 1.0f);
            p.path({{8.5f, 12.0f}, {15.5f, 12.0f}});
            p.path({{8.5f, 16.0f}, {15.5f, 16.0f}});
            break;
        case Icon::Save:
            p.path({{12.0f, 3.5f}, {12.0f, 14.5f}});
            p.path({{7.5f, 10.2f}, {12.0f, 14.7f}, {16.5f, 10.2f}});
            p.path({{4.0f, 14.5f}, {4.0f, 20.0f}, {20.0f, 20.0f}, {20.0f, 14.5f}});
            break;
        case Icon::Curve:
            p.curve({5.6f, 18.4f}, {13.0f, 18.4f}, {11.0f, 5.6f}, {18.4f, 5.6f});
            p.circle({3.9f, 18.4f}, 1.7f);
            p.circle({20.1f, 5.6f}, 1.7f);
            break;
        case Icon::Fit:
            corners(p);
            p.rect({8.8f, 8.8f}, {15.2f, 15.2f}, 1.0f);
            break;
        case Icon::Close:
            p.path({{6.0f, 6.0f}, {18.0f, 18.0f}});
            p.path({{18.0f, 6.0f}, {6.0f, 18.0f}});
            break;
        case Icon::Select: p.path({{5.0f, 4.0f}, {19.5f, 10.0f}, {12.8f, 12.3f}, {10.5f, 19.0f}}, true); break;
        case Icon::Move:
            p.path({{12.0f, 3.0f}, {12.0f, 21.0f}});
            p.path({{3.0f, 12.0f}, {21.0f, 12.0f}});
            p.path({{9.5f, 5.5f}, {12.0f, 3.0f}, {14.5f, 5.5f}});
            p.path({{9.5f, 18.5f}, {12.0f, 21.0f}, {14.5f, 18.5f}});
            p.path({{5.5f, 9.5f}, {3.0f, 12.0f}, {5.5f, 14.5f}});
            p.path({{18.5f, 9.5f}, {21.0f, 12.0f}, {18.5f, 14.5f}});
            break;
        case Icon::Rotate:
            // 回る線と、右上の矢じり
            p.arc({12.0f, 12.0f}, 8.5f, 0.0f, 315.0f);
            p.path({{18.0f, 6.0f}, {20.5f, 8.5f}});
            p.path({{20.5f, 3.5f}, {20.5f, 8.5f}, {15.5f, 8.5f}});
            break;
        case Icon::Scale:
            p.path({{5.0f, 19.0f}, {19.0f, 5.0f}});
            p.path({{13.0f, 5.0f}, {19.0f, 5.0f}, {19.0f, 11.0f}});
            p.path({{11.0f, 19.0f}, {5.0f, 19.0f}, {5.0f, 13.0f}});
            break;
        case Icon::Snap:
            p.rect({4.0f, 4.0f}, {20.0f, 20.0f}, 1.5f);
            for (const float at : {9.33f, 14.67f}) {
                p.path({{at, 4.0f}, {at, 20.0f}});
                p.path({{4.0f, at}, {20.0f, at}});
            }
            break;
        case Icon::Magnet:
            // U の字の磁石 (外と内の線、先の境目)
            p.path({{5.0f, 12.5f}, {5.0f, 4.0f}, {10.0f, 4.0f}, {10.0f, 12.5f}});
            p.path({{14.0f, 12.5f}, {14.0f, 4.0f}, {19.0f, 4.0f}, {19.0f, 12.5f}});
            p.arc({12.0f, 12.5f}, 7.0f, 0.0f, 180.0f);
            p.arc({12.0f, 12.5f}, 2.0f, 0.0f, 180.0f);
            p.path({{5.0f, 8.0f}, {10.0f, 8.0f}});
            p.path({{14.0f, 8.0f}, {19.0f, 8.0f}});
            break;
        case Icon::List:
            for (const float y : {6.0f, 12.0f, 18.0f}) {
                p.circle({4.8f, y}, 0.9f);
                p.path({{9.0f, y}, {20.5f, y}});
            }
            break;
        case Icon::General: {
            constexpr float kKnob[3] = {8.5f, 15.5f, 10.5f};
            for (int i = 0; i < 3; ++i) {
                const float x = 6.0f + 6.0f * static_cast<float>(i), y = kKnob[i];
                p.path({{x, 3.5f}, {x, y - 2.0f}});
                p.circle({x, y}, 2.0f);
                p.path({{x, y + 2.0f}, {x, 20.5f}});
            }
            break;
        }
        case Icon::Gauge:
            p.arc({12.0f, 15.0f}, 8.5f, 180.0f, 360.0f);
            p.path({{3.5f, 15.0f}, {3.5f, 18.0f}, {20.5f, 18.0f}, {20.5f, 15.0f}});
            p.path({{12.0f, 15.0f}, {15.5f, 10.5f}});
            break;
        case Icon::Keyboard:
            p.path({{2.5f, 6.5f}, {21.5f, 6.5f}, {21.5f, 17.5f}, {2.5f, 17.5f}}, true);
            for (const float x : {6.4f, 10.1f, 13.9f, 17.6f}) p.path({{x - 0.5f, 10.2f}, {x + 0.5f, 10.2f}});
            p.path({{7.5f, 14.0f}, {16.5f, 14.0f}});
            break;
        case Icon::Warn:
            p.path({{12.0f, 4.0f}, {21.0f, 19.5f}, {3.0f, 19.5f}}, true);
            p.path({{12.0f, 10.0f}, {12.0f, 14.0f}});
            p.path({{12.0f, 16.6f}, {12.0f, 17.0f}});
            break;
        case Icon::Search:
            p.circle({10.4f, 10.4f}, 6.4f);
            p.path({{15.2f, 15.2f}, {20.6f, 20.6f}});
            break;
        case Icon::ViewFrame: corners(p); break;
        case Icon::FloorGrid:
            p.path({{8.2f, 6.5f}, {15.8f, 6.5f}, {21.0f, 18.0f}, {3.0f, 18.0f}}, true);
            p.path({{12.0f, 6.5f}, {12.0f, 18.0f}});
            p.path({{6.3f, 10.8f}, {17.7f, 10.8f}});
            break;
        case Icon::Solo:
            p.circle({12.0f, 12.0f}, 6.4f);
            p.circle({2.4f, 12.0f}, 1.2f);
            p.circle({21.6f, 12.0f}, 1.2f);
            break;
        case Icon::Picture:
            p.rect({3.5f, 5.0f}, {20.5f, 19.0f}, 2.0f);
            p.circle({8.4f, 9.6f}, 1.5f);
            p.path({{4.0f, 17.6f}, {9.6f, 12.6f}, {12.6f, 15.4f}, {15.8f, 11.6f}, {20.0f, 16.0f}});
            break;
        case Icon::Globe:
            p.circle({12.0f, 12.0f}, 9.0f);
            p.ellipse({12.0f, 12.0f}, 3.8f, 9.0f);
            p.path({{3.0f, 12.0f}, {21.0f, 12.0f}});
            break;
        case Icon::Fog:
            p.path({{3.5f, 6.5f}, {15.5f, 6.5f}});
            p.path({{6.5f, 12.0f}, {20.5f, 12.0f}});
            p.path({{3.5f, 17.5f}, {13.5f, 17.5f}});
            break;
        default: break;  // オブジェクトの種類の絵 (draw_kind)
    }
}

}  // namespace scene3d::plugin::ui
