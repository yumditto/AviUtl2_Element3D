// 先読み: 絵を劣化なしで詰める (M2-76)
#include <doctest.h>

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

#include "scene3d/picture_pack.hpp"

using namespace scene3d;

namespace {

struct Picture {
    int width, height, channels;
    std::size_t pitch;
    std::vector<std::uint8_t> bytes;
};
// value(x, y, c)
template <class F>
Picture make(int w, int h, int channels, std::size_t pad, F value) {
    Picture p{w, h, channels, static_cast<std::size_t>(w * channels) + pad, {}};
    p.bytes.assign(p.pitch * static_cast<std::size_t>(h), 0xEE);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w * channels; ++x) p.bytes[static_cast<std::size_t>(y) * p.pitch + static_cast<std::size_t>(x)] = value(x / channels, y, x % channels);
    }
    return p;
}
// 詰めて戻し、1 バイトも違わないか。行の余り (pitch) には書かない
bool round_trip(const Picture& p, std::size_t* packed_size = nullptr) {
    const PackedPicture k = pack_picture(p.bytes.data(), p.width, p.height, p.channels, p.pitch);
    if (k.empty()) return false;
    if (packed_size) *packed_size = k.memory();
    std::vector<std::uint8_t> back(p.bytes.size(), 0xEE);
    unpack_picture(k, back.data(), p.pitch);
    return back == p.bytes;
}

}  // namespace

TEST_CASE("絵を詰める: どんな大きさ・中身でも、戻すと 1 バイトも違わない") {
    std::mt19937 random(7);
    for (const int channels : {2, 4}) {
        for (const int w : {1, 2, 15, 16, 17, 31, 33, 200}) {
            for (const int h : {1, 2, 63, 64, 65, 130}) {
                CAPTURE(channels);
                CAPTURE(w);
                CAPTURE(h);
                // ばらばら (1 番縮まない)・0 だけ・なめらか・縞 (上と左の両方の差が出る)・端だけ
                CHECK(round_trip(make(w, h, channels, 0, [&](int, int, int) { return static_cast<std::uint8_t>(random()); })));
                CHECK(round_trip(make(w, h, channels, 12, [](int, int, int) { return std::uint8_t{0}; })));
                CHECK(round_trip(make(w, h, channels, 5, [](int x, int y, int c) { return static_cast<std::uint8_t>(x * 3 + y * (c + 1)); })));
                CHECK(round_trip(make(w, h, channels, 0, [](int x, int y, int c) { return static_cast<std::uint8_t>((x / 3 + y) % 2 ? 255 - c : 0); })));
                CHECK(round_trip(make(w, h, channels, 0, [&](int x, int y, int) { return static_cast<std::uint8_t>(x == w - 1 && y == h - 1 ? 200 : 0); })));
            }
        }
    }
    // 差のビット数 0〜8 のどれでも
    for (int bits = 0; bits <= 8; ++bits) {
        CAPTURE(bits);
        CHECK(round_trip(make(64, 70, 4, 0, [&](int, int, int) { return static_cast<std::uint8_t>(random() & ((1u << bits) - 1)); })));
    }
}

TEST_CASE("絵を詰める: 描いた絵のような中身は小さくなり、一番悪くても元の 1.1 倍に収まる") {
    // 真ん中に、少しざらついた球。まわりは透明
    std::mt19937 random(3);
    const auto ball = [&](int x, int y, int c) {
        const float dx = static_cast<float>(x) - 160.0f, dy = static_cast<float>(y) - 90.0f, r = std::sqrt(dx * dx + dy * dy) / 70.0f;
        if (r >= 1.0f) return std::uint8_t{0};
        return static_cast<std::uint8_t>(c == 3 ? 255 : 200.0f * std::sqrt(1.0f - r * r) + static_cast<float>(random() % 3));
    };
    std::size_t size = 0;
    REQUIRE(round_trip(make(320, 180, 4, 0, ball), &size));
    CHECK(size < 320 * 180 * 4 / 5);
    REQUIRE(round_trip(make(320, 180, 4, 0, [](int, int, int) { return std::uint8_t{0}; }), &size));
    CHECK(size < 1000);
    REQUIRE(round_trip(make(320, 180, 4, 0, [&](int, int, int) { return static_cast<std::uint8_t>(random()); }), &size));
    CHECK(size < 320 * 180 * 4 * 11 / 10);
}

TEST_CASE("絵を詰める: 使えない大きさは空") {
    const std::vector<std::uint8_t> some(64);
    CHECK(pack_picture(some.data(), 0, 4, 4, 16).empty());
    CHECK(pack_picture(some.data(), 4, -1, 4, 16).empty());
    CHECK(pack_picture(some.data(), 4, 4, 3, 16).empty());
    CHECK(pack_picture(some.data(), 4, 4, 4, 15).empty());  // 1 行が収まらない
    CHECK(pack_picture(nullptr, 4, 4, 4, 16).empty());
    std::uint8_t untouched = 7;
    unpack_picture({}, &untouched, 4);
    CHECK(untouched == 7);
}
