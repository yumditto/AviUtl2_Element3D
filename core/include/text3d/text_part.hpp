#pragma once
// 3Dテキスト コア: 文字列から分けた 1 文字の、元の文字列での場所 (3Dシーンの M2-83)
//
// 1文字ずつに分けても、文字列全体にかかるもの (グラデーション・シャイン・画像の貼り方・文字アニメの順番) が変わらないように、
// 元の文字列の範囲と、その中での番号を覚えておく。描き方 (シェーダ) は変わらない。範囲を決める所だけが、これを見る
#include <cmath>

#include "text3d/mesh.hpp"
#include "text3d/pieces.hpp"

namespace text3d {

// 元の文字列での番号 (単位ごと)。count が 0 なら覚えていない
struct UnitPlace {
    int index = 0;
    int count = 0;
    bool operator==(const UnitPlace&) const = default;
};

struct TextPart {
    // 自分の範囲 (外接直方体) を、元の文字列の範囲まで広げる量 (px)。lo は 0 以下、hi は 0 以上。
    // 端からの差で持つので、後から縁取りの太さや奥行きを変えても (キーで動かしても) 合う
    Vec3 lo, hi;
    UnitPlace letter{}, word{}, line{};
    PiecePlace pieces{};  // 文字分解 (M2-84) のパーツの番号。分けたときに文字分解がオンだったときだけ
    // パーツずつに分けた物 (M2-84) の、縁取りを奥へずらす段 (1 段 = kPieceBorderGap の半分)。0 なら文字の番号の偶数・奇数で決める
    int border_step = 0;
    bool operator==(const TextPart& o) const {
        return lo.x == o.lo.x && lo.y == o.lo.y && lo.z == o.lo.z && hi.x == o.hi.x && hi.y == o.hi.y && hi.z == o.hi.z &&
               letter == o.letter && word == o.word && line == o.line && pieces == o.pieces && border_step == o.border_step;
    }
};

// 1/256 px に丸める。足し算の誤差 (1/10000 px くらい) で値が文字ごとに違うと、同じ文字列の効果が 1 組にまとまらず、文字の数だけ送ることになる
inline float snapped(float v) { return std::round(v * 256.0f) / 256.0f; }
inline Vec3 snapped(const Vec3& v) { return {snapped(v.x), snapped(v.y), snapped(v.z)}; }
// 外接直方体を lo・hi の分だけ広げたもの
inline Bounds grown(const Bounds& b, const Vec3& lo, const Vec3& hi) { return {snapped(b.min + lo), snapped(b.max + hi)}; }

}  // namespace text3d
