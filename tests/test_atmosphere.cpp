// 大気 (M2-22): 計算で作る空・太陽の光
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <ostream>  // MSVC: shared_ptr の比較を doctest が書き出すのに要る

#include "text3d/atmosphere.hpp"

using namespace text3d;

namespace {

float luminance_of(Vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }
constexpr Vec3 kUp{0.0f, -1.0f, 0.0f};

Atmosphere at_elevation(float degrees) {
    Atmosphere a;
    a.sun_elevation = degrees;
    return a;
}
// 太陽の方位で、高さ elevation 度の向き
Vec3 toward_sun(float elevation) { return atmosphere_sun_direction(at_elevation(elevation)); }

}  // namespace

TEST_CASE("大気: 昼の空は青く、地平線に近いほど明るい。日の入りの地平線は赤い") {
    const AtmosphereSky noon(at_elevation(60.0f));
    const Vec3 zenith = noon.radiance(kUp), horizon = noon.radiance(toward_sun(2.0f));
    CHECK(zenith.z > zenith.y);
    CHECK(zenith.y > zenith.x);
    CHECK(zenith.z > 2.0f * zenith.x);
    CHECK(luminance_of(horizon) > 2.0f * luminance_of(zenith));
    // 昼の空の青 (映り込みに使える明るさ)
    CHECK(zenith.z > 0.2f);
    CHECK(zenith.z < 0.8f);

    const AtmosphereSky sunset(at_elevation(0.5f));
    const Vec3 glow = sunset.radiance(toward_sun(1.0f));
    CHECK(glow.x > 1.5f * glow.y);
    CHECK(glow.y > 2.0f * glow.z);
}

TEST_CASE("大気: 太陽が低いほど光は弱く赤い。沈めば 0") {
    float before = std::numeric_limits<float>::max(), redness = 0.0f;
    for (const float el : {90.0f, 45.0f, 20.0f, 10.0f}) {
        const Vec3 c = atmosphere_sun_light(at_elevation(el));
        CHECK(luminance_of(c) < before);
        CHECK(c.x / c.z > redness);
        before = luminance_of(c);
        redness = c.x / c.z;
    }
    CHECK(luminance_of(atmosphere_sun_light(at_elevation(90.0f))) == doctest::Approx(1.15f).epsilon(0.1));
    const Vec3 set = atmosphere_sun_light(at_elevation(-3.0f));
    CHECK(set.x == 0.0f);
    CHECK(set.z == 0.0f);
    // 空は日の入りの後も少し明るく、夜は暗い
    const float dusk = luminance_of(AtmosphereSky(at_elevation(-3.0f)).radiance(toward_sun(2.0f)));
    const float night = luminance_of(AtmosphereSky(at_elevation(-30.0f)).radiance(toward_sun(2.0f)));
    CHECK(dusk > 0.02f);
    CHECK(night < 0.01f);
}

TEST_CASE("大気: 太陽の高さを少しずつ変えても明るさが飛ばない") {
    float sky = -1.0f, light = -1.0f;
    for (float el = -12.0f; el <= 90.0f; el += 0.5f) {
        const float s = luminance_of(AtmosphereSky(at_elevation(el)).radiance(kUp)), l = luminance_of(atmosphere_sun_light(at_elevation(el)));
        CAPTURE(el);
        CHECK(std::isfinite(s));
        if (sky >= 0.0f) {
            CHECK(std::abs(s - sky) < 0.02f);
            CHECK(std::abs(l - light) < 0.13f);
        }
        sky = s;
        light = l;
    }
}

TEST_CASE("大気: もやは太陽のまわりを明るく、空気は空を明るくする。空気が無ければ空は黒い") {
    const Vec3 near = toward_sun(45.0f);  // 太陽から 10 度
    Atmosphere a = at_elevation(35.0f);
    const float clear = luminance_of(AtmosphereSky(a).radiance(near));
    a.dust = 4.0f;
    CHECK(luminance_of(AtmosphereSky(a).radiance(near)) > 1.5f * clear);
    a = at_elevation(35.0f);
    const float blue = AtmosphereSky(a).radiance(kUp).z;
    a.air = 2.0f;
    CHECK(AtmosphereSky(a).radiance(kUp).z > 1.3f * blue);
    a.air = a.dust = a.ozone = 0.0f;
    CHECK(luminance_of(AtmosphereSky(a).radiance(kUp)) == doctest::Approx(0.0f));
    const Vec3 sun = atmosphere_sun_light(a);  // 減らずに届く
    CHECK(sun.x == doctest::Approx(sun.z));
    // 地面の色は下を向いた明るさに出る
    a = at_elevation(60.0f);
    a.ground = {0.8f, 0.0f, 0.0f};
    const Vec3 down = AtmosphereSky(a).radiance({0.0f, 1.0f, 0.0f});
    CHECK(down.x > 0.4f);
    CHECK(down.y < 0.05f);
}

TEST_CASE("大気: 画像は向きごとの明るさと同じで、太陽の所に円盤がある") {
    const Atmosphere a = at_elevation(35.0f);
    const AtmosphereSky sky(a);
    const EnvImage img = sky.image(256);
    REQUIRE(img.width == 256);
    REQUIRE(img.height == 128);
    const Vec3 sun = atmosphere_sun_direction(a);
    for (int y = 0; y < img.height; y += 9) {
        for (int x = 0; x < img.width; x += 11) {
            const Vec3 d = equirect_to_direction((static_cast<float>(x) + 0.5f) / 256.0f, (static_cast<float>(y) + 0.5f) / 128.0f);
            if (dot(d, sun) > 0.99f) continue;
            const Vec3 want = sky.radiance(d), got = img.at(x, y);
            CHECK(got.x == doctest::Approx(want.x).epsilon(0.01));
            CHECK(got.z == doctest::Approx(want.z).epsilon(0.01));
        }
    }
    // 円盤は大きさを変えても、届ける光が太陽の光の 1/4 (明るさの上限より大きいとき) を超えない
    for (const float size : {0.0f, 1.0f, 10.0f, 30.0f}) {
        Atmosphere b = a;
        b.sun_size = size;
        const EnvImage with = make_atmosphere_environment(b, 512);
        b.sun_size = 0.0f;
        const EnvImage without = make_atmosphere_environment(b, 512);
        double flux = 0.0;
        float brightest = 0.0f;
        for (int y = 0; y < with.height; ++y) {
            const double w = std::sin((y + 0.5) / with.height * 3.14159265) * 2.0 * 3.14159265 * 3.14159265 / (with.width * with.height);
            for (int x = 0; x < with.width; ++x) {
                const float extra = with.at(x, y).y - without.at(x, y).y;
                flux += w * static_cast<double>(extra);
                brightest = std::max(brightest, extra);
            }
        }
        CAPTURE(size);
        CHECK(flux <= 0.3 * 3.14159265 * static_cast<double>(atmosphere_sun_light(a).y));
        CHECK((brightest > 1.0f) == (size > 0.0f));
    }
}

TEST_CASE("大気: 画面の細かさで描く空は、太陽の円盤の縁と地平線がくっきり切れる") {
    constexpr float kPixel = 0.00065f;  // 1080p・画角 40 度の 1 画素 (rad)
    Atmosphere a = at_elevation(20.0f);
    a.sun_size = 2.0f;
    const AtmosphereSky sky(a);
    const auto disc_at = [&](const AtmosphereSky& s, float elevation) {  // 太陽の方位で、円盤が足した明るさ / 円盤の明るさ
        const Vec3 d = toward_sun(elevation);
        return (s.pixel(d, kPixel).y - s.radiance(d).y) / s.drawing().disc.y;
    };
    CHECK(disc_at(sky, 20.0f) == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(disc_at(sky, 20.95f) == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(disc_at(sky, 21.0f) > 0.005f);  // 縁は、画面に出る明るさで半分ずつ
    CHECK(disc_at(sky, 21.0f) < 0.2f);
    CHECK(disc_at(sky, 21.05f) == doctest::Approx(0.0f));
    CHECK(disc_at(sky, 18.95f) == doctest::Approx(0.0f));
    CHECK(sky.pixel(kUp, kPixel).z == sky.radiance(kUp).z);
    // 1 画素より小さい円盤は、覆う広さの分だけ暗い
    a.sun_size = 0.01f;
    CHECK(disc_at(AtmosphereSky(a), 20.0f) == doctest::Approx(0.0721f).epsilon(0.05));
    // 半分沈んだ太陽は、地平線より上だけ見える
    a = at_elevation(0.0f);
    a.sun_size = 2.0f;
    const AtmosphereSky half(a);
    CHECK(disc_at(half, 0.5f) == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(disc_at(half, 0.0f) > 0.005f);
    CHECK(disc_at(half, 0.0f) < 0.2f);
    CHECK(disc_at(half, -0.05f) == doctest::Approx(0.0f));
}

TEST_CASE("大気: 大きな太陽は、沈みきるまで照らし、少しずつ弱くなる") {
    Atmosphere a;
    a.sun_size = 10.0f;
    float before = 0.0f;
    for (float el = -6.0f; el <= 6.0f; el += 0.5f) {
        a.sun_elevation = el;
        const float l = atmosphere_sun_light(a).x;
        CAPTURE(el);
        CHECK((l > 0.0f) == (el > -5.5f));
        CHECK(l >= before);
        CHECK(l - before < 0.2f);
        before = l;
    }
}

TEST_CASE("大気: 範囲の外・数でない値でも壊れない") {
    Atmosphere a;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    a.sun_elevation = nan;
    a.sun_size = 1e9f;
    a.air = -5.0f;
    a.dust = 1e9f;
    a.ozone = nan;
    a.ground = {nan, 5.0f, -1.0f};
    const Atmosphere s = sanitized(a);
    CHECK(s.sun_elevation == Atmosphere{}.sun_elevation);
    CHECK(s.air == 0.0f);
    CHECK(s.ground.y == 1.0f);
    for (const Atmosphere& p : {a, at_elevation(90.0f), at_elevation(-90.0f), at_elevation(0.0f)}) {
        const EnvImage img = make_atmosphere_environment(p, 64);
        CHECK(std::all_of(img.texels.begin(), img.texels.end(), [](Vec3 c) {
            return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) && c.x >= 0.0f && c.y >= 0.0f && c.z >= 0.0f;
        }));
    }
}

TEST_CASE("大気: 同じ値なら作り直さない") {
    const auto a = shared_atmosphere_environment(at_elevation(35.0f));
    REQUIRE(a);
    CHECK(a->mips.levels.size() == 6);
    CHECK(a->mips.levels.front().width == 1024);
    CHECK(shared_atmosphere_environment(at_elevation(20.0f)) != a);
    CHECK(shared_atmosphere_environment(at_elevation(35.0f)) == a);
}
