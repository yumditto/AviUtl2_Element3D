#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "text3d/ray_sampling.hpp"
#include "text3d/reflection.hpp"

using namespace text3d;

TEST_CASE("映り込みの品質: 高品質ほど多く調べ、動かしている間と何十回も描くときは減らす") {
    const ReflectionQuality standard = reflection_quality(kReflectionStandard, false, false), high = reflection_quality(kReflectionHigh, false, false);
    CHECK(high.samples > standard.samples);
    CHECK(high.rough > standard.rough);
    CHECK(high.rays > standard.rays);
    CHECK(high.least < standard.least);  // 弱い映り込みの先までたどる
    for (const int level : {kReflectionStandard, kReflectionHigh}) {
        for (const bool moving : {false, true}) {
            for (const bool single : {false, true}) {
                const ReflectionQuality q = reflection_quality(level, moving, single), still = reflection_quality(level, false, false);
                CHECK(q.enough >= 1);
                CHECK(q.enough <= q.samples);
                CHECK(q.samples <= still.samples);
                CHECK(q.rough <= still.rough);
                CHECK(q.rays <= still.rays);
                CHECK(q.rays >= 1);
                if (single) CHECK(q.samples == 1);
            }
        }
    }
}

TEST_CASE("映り込み: 金属とつやのある面に映し、つやの無い面では光線を使わない") {
    CHECK(reflection_share(0.9f, 0.0f, 0.0f) == doctest::Approx(1.0f));    // 鏡
    CHECK(reflection_share(0.8f, 0.0f, 0.25f) == doctest::Approx(1.0f));   // 金
    CHECK(reflection_share(0.7f, 0.0f, 0.4f) == doctest::Approx(1.0f));    // 粗い銅
    CHECK(reflection_share(0.04f, 0.01f, 0.08f) == doctest::Approx(1.0f));  // 黒いつやのある床 (正面から)
    CHECK(reflection_share(0.04f, 0.8f, 0.5f) == 0.0f);                    // つやの無い白
    CHECK(reflection_share(0.9f, 0.0f, kReflectionRough) == 0.0f);
    float last = 1.0f;
    for (int i = 0; i <= 100; ++i) {
        const float s = reflection_share(0.9f, 0.0f, static_cast<float>(i) * 0.01f);
        CHECK(s <= last + 1e-6f);
        CHECK(s >= last - 0.1f);  // 粗さのキーを動かしても、急に消えない
        last = s;
    }
    PbrMaterial m;
    m.roughness = 0.2f;
    CHECK(reflects_objects(m));
    m.roughness = 0.9f;
    CHECK_FALSE(reflects_objects(m));
    m.textures = 1;  // 画像が粗さを変える
    CHECK(reflects_objects(m));
    for (const ShaderType type : {ShaderType::Toon, ShaderType::Halftone, ShaderType::Flat, ShaderType::Velvet}) {
        PbrMaterial flat;
        flat.roughness = 0.1f;
        flat.shader = type;
        CHECK_FALSE(reflects_objects(flat));
    }
    PbrMaterial coat;
    coat.roughness = 1.0f;
    coat.shader = ShaderType::Clearcoat;
    CHECK(reflects_objects(coat));  // 下の面が粗くても、膜に映る
}

TEST_CASE("映り込みの向き: 4×4 画素で広がりを分け合い、合わせるとまんべんなく並ぶ") {
    // 1 本目の向き: 16 画素が 4×4 のますに 1 つずつ
    std::vector<int> cells(16, 0);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const Vec2 u = reflection_sample(0, 1, x, y, 1.0f).lobe;
            ++cells[static_cast<std::size_t>(u.y * 4.0f) * 4 + static_cast<std::size_t>(u.x * 4.0f)];
            // 同じ並びが 4 px ごとに続く (どこから 4×4 を取っても 16 個そろう)
            const Vec2 next = reflection_sample(0, 1, x + 4, y + 8, 1.0f).lobe;
            CHECK(next.x == u.x);
            CHECK(next.y == u.y);
        }
    }
    CHECK(std::all_of(cells.begin(), cells.end(), [](int n) { return n == 1; }));
    // 分け合わない画素は、どこでも同じ向き
    for (int i = 0; i < 8; ++i) {
        const ReflectionSample a = reflection_sample(i, 8, 0, 0, 0.0f), b = reflection_sample(i, 8, 3, 1, 0.0f);
        CHECK(a.lobe.x == doctest::Approx(b.lobe.x));
        CHECK(a.lobe.y == doctest::Approx(b.lobe.y));
        CHECK(a.shift.x == b.shift.x);
        CHECK(std::abs(a.shift.x) <= 0.5f);
        CHECK(std::abs(a.shift.y) <= 0.5f);
        CHECK(a.lobe.x >= 0.0f);
        CHECK(a.lobe.x < 1.0f);
    }
    CHECK(reflection_sample(0, 1, 2, 3, 1.0f).shift.x == 0.0f);  // 1 回だけなら画素の真ん中
}

TEST_CASE("映り込みの向き: 分け合った向きの平均は、広がり全体の平均に近い") {
    // 粗い面で、環境の代わりのなめらかな明るさを集める。4×4 画素 × 3 本 と、細かく数えた値を比べる
    const Vec3 n{0.0f, 0.0f, 1.0f}, v = normalize(Vec3{0.5f, 0.1f, 0.8f});
    const auto light = [](Vec3 d) { return 0.5f + 0.5f * d.x + 0.3f * d.y * d.z; };
    const auto seen = [&](Vec2 u, float alpha) {
        const Vec3 h = sample_ggx_normal(n, v, alpha, {u.x, u.y * kReflectionTail});
        return light(h * (2.0f * dot(v, h)) - v);
    };
    for (const float rough : {0.2f, 0.4f, 0.6f}) {
        const float alpha = rough * rough;
        double truth = 0.0, shared = 0.0;
        for (int y = 0; y < 64; ++y) {
            for (int x = 0; x < 64; ++x) truth += seen({(static_cast<float>(x) + 0.5f) / 64.0f, (static_cast<float>(y) + 0.5f) / 64.0f}, alpha) / 4096.0;
        }
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                for (int i = 0; i < 3; ++i) shared += seen(reflection_sample(i, 3, x, y, 1.0f).lobe, alpha) / 48.0;
            }
        }
        CHECK(shared == doctest::Approx(truth).epsilon(0.02));
    }
}

TEST_CASE("映り込みをならす: 平らな粗い面だけ、離れた物ほど広く") {
    const float pixel = 0.001f;
    // 触れている物はくっきり、離れるほどぼける。粗いほどぼける
    CHECK(reflection_blur(0.0f, 1000.0f, 0.4f, pixel, 0.0f) == 0.0f);
    CHECK(reflection_blur(100.0f, 1000.0f, 0.4f, pixel, 0.0f) < reflection_blur(400.0f, 1000.0f, 0.4f, pixel, 0.0f));
    CHECK(reflection_blur(100.0f, 1000.0f, 0.2f, pixel, 0.0f) < reflection_blur(100.0f, 1000.0f, 0.4f, pixel, 0.0f));
    // 丸い面は、隣の画素がもう別の所を映すので狭い
    CHECK(reflection_blur(400.0f, 1000.0f, 0.4f, pixel, 0.1f) < 1.0f);
    // 分け合うのは、後でならせる所だけ (鏡と、細いベベルでは分け合わない)
    CHECK(reflection_apart(0.0f, pixel, 0.0f) == 0.0f);
    CHECK(reflection_apart(0.4f, pixel, 0.0f) == 1.0f);
    CHECK(reflection_apart(0.4f, pixel, 0.5f) == 0.0f);
    for (const bool second : {false, true}) {
        CHECK(reflection_weight(0.0f, 0.0f, 2.0f, 0.4f, 0.1f, second) == 0.0f);
        CHECK(reflection_weight(0.0f, 0.0f, 2.0f, 0.4f, 20.0f, second) > 0.9f);
        CHECK(reflection_weight(1.0f, 0.0f, 2.0f, 0.4f, 20.0f, second) < 0.01f);  // 向きの違う面
        CHECK(reflection_weight(0.0f, 3.0f, 2.0f, 0.4f, 20.0f, second) < 0.01f);  // 段の違う面
    }
    CHECK(reflection_weight(0.0f, 0.0f, 8.0f, 0.4f, 3.0f, true) == 0.0f);  // ぼけが小さければ、2 回目は使わない
}
