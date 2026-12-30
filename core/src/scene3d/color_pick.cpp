#include "scene3d/color_pick.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace scene3d {

namespace {

float unit(float v) { return std::clamp(v, 0.0f, 1.0f); }

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

Hsv rgb_to_hsv(text3d::Vec3 rgb, const Hsv& keep) {
    const float r = unit(rgb.x), g = unit(rgb.y), b = unit(rgb.z);
    const float hi = std::max({r, g, b}), lo = std::min({r, g, b}), range = hi - lo;
    Hsv c = keep;
    c.v = hi;
    if (hi <= 0.0f) return c;
    c.s = range / hi;
    if (range <= 0.0f) return c;
    const float sector = hi == r ? (g - b) / range : hi == g ? 2.0f + (b - r) / range : 4.0f + (r - g) / range;
    c.h = (sector < 0.0f ? sector + 6.0f : sector) / 6.0f;
    return c;
}

text3d::Vec3 hsv_to_rgb(const Hsv& c) {
    const float s = unit(c.s), v = unit(c.v);
    // 成分ごとに、色相が自分の色から離れるほど暗くする
    const auto part = [&](float from) {
        const float k = std::fmod(from + unit(c.h) * 6.0f, 6.0f);
        return v - v * s * std::clamp(std::min(k, 4.0f - k), 0.0f, 1.0f);
    };
    return {part(5.0f), part(3.0f), part(1.0f)};
}

bool same_color(text3d::Vec3 a, text3d::Vec3 b) {
    constexpr float kStep = 0.6f / 255.0f;  // 丸めの差 (半段) と、計算の誤差
    return std::fabs(a.x - b.x) <= kStep && std::fabs(a.y - b.y) <= kStep && std::fabs(a.z - b.z) <= kStep;
}

std::string color_code(text3d::Vec3 rgb) {
    const auto byte = [](float v) { return static_cast<int>(std::lround(unit(v) * 255.0f)); };
    char text[8];
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", byte(rgb.x) & 0xFF, byte(rgb.y) & 0xFF, byte(rgb.z) & 0xFF);
    return text;
}

std::optional<text3d::Vec3> parse_color_code(std::string_view text, bool short_ok) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && blank(text.front())) text.remove_prefix(1);
    while (!text.empty() && blank(text.back())) text.remove_suffix(1);
    if (!text.empty() && text.front() == '#') text.remove_prefix(1);
    const bool brief = short_ok && text.size() == 3;
    if (!brief && text.size() != 6) return std::nullopt;
    float out[3];
    for (std::size_t i = 0; i < 3; ++i) {
        const int a = hex_digit(text[brief ? i : i * 2]), b = hex_digit(text[brief ? i : i * 2 + 1]);
        if (a < 0 || b < 0) return std::nullopt;
        out[i] = static_cast<float>(a * 16 + b) / 255.0f;
    }
    return text3d::Vec3{out[0], out[1], out[2]};
}

}  // namespace scene3d
