#include <doctest.h>

#include <vector>

#include "text3d/ambient_occlusion.hpp"

using namespace text3d;

namespace {

AoCamera camera(int w, int h) {
    AoCamera c;
    c.width = w;
    c.height = h;
    c.focal_px = 1024.0f;
    c.near_z = 1.0f;
    c.far_z = 100000.0f;
    return c;
}

float to_depth(float z, const AoCamera& c) { return c.far_z / (c.far_z - c.near_z) * (1.0f - c.near_z / z); }

}  // namespace

TEST_CASE("AO: 深度と奥行きの変換") {
    const AoCamera c = camera(64, 64);
    for (float z : {2.0f, 100.0f, 1024.0f, 5000.0f}) CHECK(ao_view_z(to_depth(z, c), c) == doctest::Approx(z).epsilon(1e-3));
    const Vec3 p = ao_view_position(32.0f + 10.0f, 32.0f - 5.0f, 2048.0f, c);
    CHECK(p.x == doctest::Approx(20.0f));
    CHECK(p.y == doctest::Approx(-10.0f));
    for (int i = 0; i < kAoSamples; ++i) {
        const Vec3 k = ao_kernel(i);
        CHECK(k.z > 0.0f);
        CHECK(length(k) <= 1.0001f);
        CHECK(length(k) >= 0.099f);
    }
    CHECK(length(ao_noise(5, 6)) == doctest::Approx(1.0f));
    CHECK(ao_noise(1, 2).x == ao_noise(5, 6).x);  // 4×4 で繰り返す
}

TEST_CASE("AO: 平らな面と何もない所は遮られない") {
    const AoCamera c = camera(48, 48);
    std::vector<float> depth(48 * 48, to_depth(1024.0f, c));
    for (int x = 0; x < 48; ++x) depth[static_cast<size_t>(x)] = 1.0f;  // 1 行目は何もない
    AoParams p;
    p.strength = 1.0f;
    p.radius = 16.0f;
    const std::vector<float> ao = blur_ao(compute_ao_raw(depth, c, p), depth, c, p);
    for (int y = 4; y < 44; ++y) {
        for (int x = 4; x < 44; ++x) CHECK(ao[static_cast<size_t>(y * 48 + x)] > 0.97f);
    }
    CHECK(ao[5] == 1.0f);
}

TEST_CASE("AO: 段差の奥側の角が暗くなる") {
    // 左半分は奥 (z 1024)、右半分は 16px 手前 (z 1008): 段差のすぐ左が囲まれる
    const AoCamera c = camera(64, 32);
    std::vector<float> depth(64 * 32);
    for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 64; ++x) depth[static_cast<size_t>(y * 64 + x)] = to_depth(x < 32 ? 1024.0f : 1008.0f, c);
    }
    AoParams p;
    p.strength = 1.0f;
    p.radius = 20.0f;
    const std::vector<float> ao = blur_ao(compute_ao_raw(depth, c, p), depth, c, p);
    auto at = [&](int x) { return ao[static_cast<size_t>(16 * 64 + x)]; };
    CHECK(at(30) < 0.85f);         // 段差のすぐ奥
    CHECK(at(30) < at(5) - 0.1f);  // 遠い奥より暗い
    CHECK(at(5) > 0.95f);
    CHECK(at(50) > 0.95f);         // 手前の段の上は暗くならない
    // ぼかしは段差をまたいで混ぜない
    CHECK(at(33) > 0.9f);
    // 色に掛ける倍率
    p.strength = 0.5f;
    CHECK(ao_factor(0.6f, p) == doctest::Approx(0.8f));
    p.strength = 0.0f;
    CHECK(ao_factor(0.2f, p) == doctest::Approx(1.0f));
}
