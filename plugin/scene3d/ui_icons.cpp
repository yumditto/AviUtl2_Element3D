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
    void curve(ImVec2 a, ImVec2 b, ImVec2 c, ImVec2 d) const { dl->AddBezierCubic(at(a), at(b), at(c), at(d), col, line); }
    void rect(ImVec2 a, ImVec2 b, float round) const { dl->AddRect(at(a), at(b), col, round * scale, ImDrawFlags_None, line); }
};

void eye(const Pen& p) {
    // まぶた (上下の弧) と瞳
    p.curve({2.5f, 12.0f}, {6.5f, 4.6f}, {17.5f, 4.6f}, {21.5f, 12.0f});
    p.curve({2.5f, 12.0f}, {6.5f, 19.4f}, {17.5f, 19.4f}, {21.5f, 12.0f});
    p.circle({12.0f, 12.0f}, 2.8f);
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

}  // namespace

float icon_line(float size) { return std::max(size * kIconStroke / kIconGrid, px(kLine)); }

void draw_icon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 col) {
    const Pen p{dl, ImVec2(c.x - size * 0.5f, c.y - size * 0.5f), size / kIconGrid, col, icon_line(size)};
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
        case Icon::Effect:
            // 4 つの先の星 (辺は内側へへこむ)
            p.curve({12.0f, 3.0f}, {12.6f, 9.0f}, {15.0f, 11.4f}, {21.0f, 12.0f});
            p.curve({21.0f, 12.0f}, {15.0f, 12.6f}, {12.6f, 15.0f}, {12.0f, 21.0f});
            p.curve({12.0f, 21.0f}, {11.4f, 15.0f}, {9.0f, 12.6f}, {3.0f, 12.0f});
            p.curve({3.0f, 12.0f}, {9.0f, 11.4f}, {11.4f, 9.0f}, {12.0f, 3.0f});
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
    }
}

}  // namespace scene3d::plugin::ui
