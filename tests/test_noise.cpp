// 立体のノイズ (M2-28) のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#include "text3d/noise.hpp"

using namespace text3d;

namespace {
constexpr float kPi = 3.14159265358979f;

NoiseField field(NoiseKind kind, int detail) {
    NoiseField f;
    f.kind = kind;
    f.detail = detail;
    f.frequency = 0.01f;
    return f;
}

float distance(Vec3 a, Vec3 b) { return length(a - b); }

std::vector<Vec3> points(int n) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<float> u(-2000.0f, 2000.0f);
    std::vector<Vec3> out;
    for (int i = 0; i < n; ++i) out.push_back({u(rng), u(rng), u(rng)});
    return out;
}
}  // namespace

TEST_CASE("ノイズ: 値の範囲と平均") {
    const std::vector<Vec3> ps = points(20000);
    for (const NoiseKind kind : {NoiseKind::Smooth, NoiseKind::Ridged}) {
        for (const int detail : {1, 2, 4}) {
            const NoiseField f = field(kind, detail);
            const float limit = noise_limit(f);
            Vec3 mean{0.0f, 0.0f, 0.0f};
            int outside = 0;
            float top = 0.0f;
            for (const Vec3 p : ps) {
                const Vec3 n = vector_noise(f, p);
                mean = mean + n * (1.0f / static_cast<float>(ps.size()));
                const float m = std::max({std::abs(n.x), std::abs(n.y), std::abs(n.z)});
                top = std::max(top, m);
                if (m > limit) ++outside;
            }
            CHECK(length(mean) < 0.06f);  // 形全体はずれない
            CHECK(top > 0.8f);
            CHECK(outside < static_cast<int>(ps.size()) / 500);  // 上限を超えるのはまれ
        }
    }
}

TEST_CASE("ノイズ: 変化は 1 周で元に戻り、途中は違う模様。ずらし・大きさは模様を動かす") {
    NoiseField f = field(NoiseKind::Smooth, 3);
    const Vec3 p{123.0f, -45.0f, 67.0f};
    const Vec3 a = vector_noise(f, p);
    f.phase = 2.0f * kPi;
    CHECK(distance(vector_noise(f, p), a) < 1e-4f);
    double moved = 0.0, flipped = 0.0;
    const std::vector<Vec3> ps = points(500);
    for (const Vec3 q : ps) {
        f.phase = 0.0f;
        const Vec3 n0 = vector_noise(f, q);
        f.phase = kPi;
        const Vec3 n1 = vector_noise(f, q);
        moved += distance(n0, n1);
        flipped += distance(n0 * -1.0f, n1);
    }
    CHECK(moved / 500.0 > 0.2);
    CHECK(flipped / 500.0 > 0.2);  // 半周で裏返しになるだけではない
    f.phase = 0.0f;
    // 模様を 30px 右へずらす = 30px 右の点の値が元の値
    f.offset = {0.3f, 0.0f, 0.0f};
    CHECK(distance(vector_noise(f, p + Vec3{30.0f, 0.0f, 0.0f}), a) < 1e-3f);
    // 大きさを 2 倍 = 2 倍の所の点の値が元の値
    f.offset = {};
    f.frequency = 0.005f;
    CHECK(distance(vector_noise(f, p * 2.0f), a) < 1e-3f);
}

TEST_CASE("ノイズ: 格子の境目でもなめらか、段を足すと細かくなる") {
    for (const NoiseKind kind : {NoiseKind::Smooth, NoiseKind::Ridged}) {
        const NoiseField f = field(kind, 1);
        for (const float x : {0.0f, 100.0f, -300.0f}) {
            const Vec3 l = vector_noise(f, {x - 0.01f, 33.0f, 71.0f}), r = vector_noise(f, {x + 0.01f, 33.0f, 71.0f});
            CHECK(distance(l, r) < 2e-3f);
        }
    }
    const auto rough = [](int detail) {
        const NoiseField f = field(NoiseKind::Smooth, detail);
        double sum = 0.0;
        for (int i = 0; i < 2000; ++i) {
            const Vec3 p{static_cast<float>(i) * 3.7f, 11.0f, 5.0f};
            sum += distance(vector_noise(f, p), vector_noise(f, p + Vec3{2.0f, 0.0f, 0.0f}));
        }
        return sum;
    };
    CHECK(rough(2) > rough(1) * 1.2);
    CHECK(rough(4) > rough(2) * 1.2);
}
