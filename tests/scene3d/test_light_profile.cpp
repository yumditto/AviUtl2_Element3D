// 配光 (IES ファイル。M2-23)
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/light.hpp"
#include "scene3d/light_profile.hpp"
#include "scene3d/scene_io.hpp"
#include "temp_dir.hpp"

using namespace scene3d;
using text3d::Vec3;

namespace {

constexpr float kRad = 3.14159265f / 180.0f;

// candela(縦, 横) の IES ファイル
std::string make_ies(int type, const std::vector<double>& v, const std::vector<double>& h, const std::function<double(double, double)>& candela,
                     const std::string& tilt = "TILT=NONE", const std::string& scale = "1", const std::string& ballast = "1.0 1.0 50") {
    std::ostringstream s;
    s << "IESNA:LM-63-2002\r\n[TEST] 1 2 3\r\n[MANUFAC] test\r\n" << tilt << "\r\n1 1000 " << scale << " " << v.size() << " " << h.size() << " " << type
      << " 2 0.1 0.1 0\r\n" << ballast << "\r\n";
    const auto list = [&s](const std::vector<double>& a) {
        for (std::size_t i = 0; i < a.size(); ++i) s << a[i] << (i % 10 == 9 ? "\r\n" : " ");
        s << "\r\n";
    };
    list(v);
    list(h);
    for (const double hh : h) {
        std::vector<double> row;
        for (const double vv : v) row.push_back(candela(vv, hh));
        list(row);
    }
    return s.str();
}
std::vector<double> steps(double from, double to, double step) {
    std::vector<double> out;
    for (double a = from; a <= to + 1e-9; a += step) out.push_back(a);
    return out;
}

}  // namespace

TEST_CASE("配光: 向きによらない光・余弦の光の光束と開き") {
    const LightProfile even = parse_ies(make_ies(1, {0, 90, 180}, {0}, [](double, double) { return 100.0; }));
    REQUIRE(even.error == "");
    CHECK(even.max_candela == doctest::Approx(100.0f));
    CHECK(even.lumens == doctest::Approx(4.0f * 3.14159265f * 100.0f).epsilon(1e-3));
    CHECK(even.beam_angle == doctest::Approx(360.0f));
    CHECK(even.at(1.0f, 2.0f) == doctest::Approx(1.0f));

    // 下だけを照らす、余弦の光 (平らな面の光): 光束 = π × 真下の光度、半分になる角度は 60 度ずつ
    const LightProfile lambert = parse_ies(make_ies(1, steps(0, 90, 2.5), {0}, [](double v, double) { return 200.0 * std::cos(v * 3.14159265 / 180.0); }));
    REQUIRE(lambert.ok());
    CHECK(lambert.lumens == doctest::Approx(3.14159265f * 200.0f).epsilon(3e-3));
    CHECK(lambert.beam_angle == doctest::Approx(120.0f).epsilon(0.01));
    CHECK(lambert.sample(0.0f, 0.0f, 1.0f) == doctest::Approx(1.0f).epsilon(0.001));
    CHECK(lambert.sample(std::sin(60 * kRad), 0.0f, std::cos(60 * kRad)) == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(lambert.sample(0.0f, std::sin(60 * kRad), std::cos(60 * kRad)) == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(lambert.sample(0.0f, 0.0f, -1.0f) == 0.0f);  // 測っていない上側は光らない

    // 上にも光る器具: 上向きの光は開きに入れない
    const LightProfile both = parse_ies(make_ies(1, steps(0, 180, 2.5), {0}, [](double v, double) {
        return (v <= 90 ? 200.0 : 150.0) * std::abs(std::cos(v * 3.14159265 / 180.0));
    }));
    REQUIRE(both.ok());
    CHECK(both.beam_angle == doctest::Approx(120.0f).epsilon(0.01));
}

TEST_CASE("配光: 倍率・安定器の係数・TILT の表・区切りのカンマ") {
    const auto one = [](double, double) { return 10.0; };
    CHECK(parse_ies(make_ies(1, {0, 90}, {0}, one, "TILT=NONE", "2.5", "0.8 0.5 100")).max_candela == doctest::Approx(10.0f));
    // 2019 年の版の 2 つめはファイルの作り方の番号なので掛けない。0 と書かれた係数は使わない
    std::string y2019 = make_ies(1, {0, 90}, {0}, one, "TILT=NONE", "1", "0.5 1.1 100");
    CHECK(parse_ies(y2019).max_candela == doctest::Approx(5.5f));
    y2019.replace(0, y2019.find('\r'), "IES:LM-63-2019");
    CHECK(parse_ies(y2019).max_candela == doctest::Approx(5.0f));
    CHECK(parse_ies(make_ies(1, {0, 90}, {0}, one, "TILT=NONE", "1", "0 0 100")).max_candela == doctest::Approx(10.0f));
    const LightProfile tilted = parse_ies(make_ies(1, {0, 90}, {0}, one, "TILT=INCLUDE\r\n1\r\n3\r\n0 45 90\r\n1.0 0.9 0.8"));
    REQUIRE(tilted.error == "");
    CHECK(tilted.max_candela == doctest::Approx(10.0f));
    CHECK(parse_ies("IESNA91\nTILT=NONE\n1,-1,1.,2,1,1,1,0,0,0\n+1,1,0\n0,90\n0\n1e2,.5E2\n").max_candela == doctest::Approx(100.0f));
}

TEST_CASE("配光: 横の角度の折り返し (0-90・0-180・90-270・0-360 度)") {
    // 横 h の向きの明るさを 1 + cos などで変え、どの向きを読んでも同じ対称になるか
    const auto at = [](const LightProfile& p, float phi_deg) { return p.at(60.0f * kRad, phi_deg * kRad); };
    const auto v = steps(0, 180, 10);
    const LightProfile quarter = parse_ies(make_ies(1, v, steps(0, 90, 15), [](double, double h) { return 100.0 + h; }));
    REQUIRE(quarter.ok());
    for (const float a : {20.0f, 70.0f}) {
        const float want = (100.0f + a) / 190.0f;
        for (const float phi : {a, 180.0f - a, 180.0f + a, 360.0f - a}) CHECK(at(quarter, phi) == doctest::Approx(want).epsilon(0.005));
    }
    const LightProfile half = parse_ies(make_ies(1, v, steps(0, 180, 15), [](double, double h) { return 100.0 + h; }));
    REQUIRE(half.ok());
    CHECK(at(half, 130.0f) == doctest::Approx(230.0f / 280.0f).epsilon(0.005));
    CHECK(at(half, 230.0f) == doctest::Approx(230.0f / 280.0f).epsilon(0.005));
    const LightProfile side = parse_ies(make_ies(1, v, steps(90, 270, 15), [](double, double h) { return h; }));
    REQUIRE(side.ok());
    CHECK(at(side, 200.0f) == doctest::Approx(200.0f / 270.0f).epsilon(0.005));
    CHECK(at(side, 40.0f) == doctest::Approx(140.0f / 270.0f).epsilon(0.005));   // 90 度の面で折り返し
    CHECK(at(side, 320.0f) == doctest::Approx(220.0f / 270.0f).epsilon(0.005));  // 270 度の面で折り返し
    // ひと回り: 360 度が無いファイルは、最後 (345 度) から 0 度へつなぐ
    const auto wave = [](double, double h) { return 100.0 + 50.0 * std::sin(h * 3.14159265 / 180.0); };
    for (const double last : {345.0, 360.0}) {
        const LightProfile full = parse_ies(make_ies(1, v, steps(0, last, 15), wave));
        REQUIRE(full.ok());
        for (const float a : {90.0f, 270.0f, 352.0f}) CHECK(at(full, a) * full.max_candela == doctest::Approx(wave(0, a)).epsilon(0.01));
    }
}

TEST_CASE("配光: タイプ A・B は正面が照らす向き") {
    // 右 30 度・上 0 度の向きだけを変える: 横が 0 度から始まれば左右対称
    const auto beam = [](double v, double h) { return std::max(0.0, 100.0 - std::abs(v) - 2.0 * std::abs(h)); };
    for (const int type : {2, 3}) {
        CAPTURE(type);
        const LightProfile p = parse_ies(make_ies(type, steps(-90, 90, 5), steps(0, 90, 5), beam));
        REQUIRE(p.ok());
        CHECK(p.sample(0.0f, 0.0f, 1.0f) == doctest::Approx(1.0f).epsilon(0.02));
        for (const float s : {1.0f, -1.0f}) {
            CHECK(p.sample(s * std::sin(30 * kRad), 0.0f, std::cos(30 * kRad)) == doctest::Approx(0.4f).epsilon(0.02));
            CHECK(p.sample(0.0f, s * std::sin(30 * kRad), std::cos(30 * kRad)) == doctest::Approx(0.7f).epsilon(0.02));
        }
        CHECK(p.sample(0.0f, 0.0f, -1.0f) == doctest::Approx(0.0f));
    }
    // 上だけを照らす (縦が負の側に無ければ上下対称なので、-90 度から書く)
    const LightProfile up = parse_ies(make_ies(3, steps(-90, 90, 5), steps(-90, 90, 5), [](double v, double) { return v > 0 ? 50.0 : 0.0; }));
    CHECK(up.sample(0.0f, 0.5f, 0.866f) == doctest::Approx(1.0f));
    CHECK(up.sample(0.0f, -0.5f, 0.866f) == doctest::Approx(0.0f));
}

TEST_CASE("配光: 壊れたファイルは理由を返す") {
    const auto one = [](double, double) { return 10.0; };
    CHECK(parse_ies("").error != "");
    CHECK(parse_ies("hello\nworld\n").error.find("TILT") != std::string::npos);
    CHECK(parse_ies("TILT=NONE").error != "");
    const std::string good = make_ies(1, steps(0, 90, 10), {0}, one);
    REQUIRE(parse_ies(good).ok());
    CHECK(parse_ies(good.substr(0, good.size() - 12)).error.find("途中") != std::string::npos);
    CHECK_FALSE(parse_ies(make_ies(1, {0, 90, 45}, {0}, one)).ok());
    CHECK_FALSE(parse_ies(make_ies(4, {0, 90}, {0}, one)).ok());
    CHECK_FALSE(parse_ies(make_ies(1, {0, 90}, {0}, [](double, double) { return 0.0; })).ok());
    CHECK_FALSE(parse_ies("TILT=NONE\n1 1000 1 99999999 99999999 1 2 0 0 0\n1 1 1\n0 90\n0\n1 1\n").ok());
    CHECK_FALSE(parse_ies("TILT=NONE\n1 1000 1 2 1 1 2 0 0 0\n1 1 1\n0 90\n0\n1 nan\n").ok());
}

TEST_CASE("配光: ポイント・スポットの光に、ライトの向きで掛かる") {
    // 右 (phi 0 度) の半分だけが明るい、下向きの配光
    const auto profile = std::make_shared<const LightProfile>(
        parse_ies(make_ies(1, steps(0, 90, 5), steps(0, 360, 5), [](double, double h) { return h < 90 || h > 270 ? 100.0 : 25.0; })));
    REQUIRE(profile->ok());
    Scene s;
    const std::string id = add_light(s, LightType::Point);
    Object& o = s.objects[0];
    o.transform.position = {10.0f, -300.0f, 20.0f};
    o.light.falloff = LightFalloff::None;
    CHECK_FALSE(light_has_direction(o.light));
    o.light.ies.path = "a.ies";
    CHECK(light_has_direction(o.light));  // 配光を使うポイントライトは向きが関係する
    o.transform.rotation = rotation_toward({0.0f, 1.0f, 0.0f});  // 真下へ
    const auto lit = [&](Vec3 to) {
        LightRig rig = resolve_lights(s);
        REQUIRE(rig.lights.size() == 1);
        CHECK(rig.lights[0].ies.path == "a.ies");
        rig.lights[0].profile = profile;
        return sample_light(rig.lights[0], o.transform.position + to, {0.0f, -1.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, 0.5f).radiance.x;
    };
    CHECK(lit({200.0f, 200.0f, 0.0f}) == doctest::Approx(1.0f));    // 右下
    CHECK(lit({-200.0f, 200.0f, 0.0f}) == doctest::Approx(0.25f));  // 左下
    CHECK(lit({200.0f, -200.0f, 0.0f}) == doctest::Approx(0.0f));   // 上は光らない
    // 注視点を向けられる
    o.light.aim = true;
    o.light.target = o.transform.position + Vec3{0.0f, 0.0f, 100.0f};
    const Scene shown = evaluate(s, 0.0);
    CHECK(light_forward(shown.objects[0].transform.rotation).z == doctest::Approx(1.0f));
    // エリア・ディレクショナルでは使わない
    o.light.type = LightType::Area;
    CHECK(resolve_lights(s).lights[0].ies.empty());
}

TEST_CASE("配光: シーンデータに書いて読み戻せる。選んでいなければ書かない") {
    Scene s;
    add_light(s, LightType::Spot);
    CHECK(write_scene(s).find("\"ies\"") == std::string::npos);
    s.objects[0].light.ies = AssetPath{"lights\\a.ies", "C:\\p\\lights\\a.ies"};
    Scene back;
    REQUIRE(parse_scene(write_scene(s), back).ok);
    CHECK(back.objects[0].light.ies == s.objects[0].light.ies);
}

TEST_CASE("配光: ファイルは変わるまで読み直さない") {
    const test::TempDir dir;
    const auto write = [&](double candela) { return dir.write("配光.ies", make_ies(1, {0, 90}, {0}, [&](double, double) { return candela; })); };
    CHECK(load_light_profile({}, "") == nullptr);
    AssetPath asset;
    asset.path = asset.absolute = dir.write("消す.ies", "");
    CHECK(load_light_profile(asset, "")->error.find("TILT") != std::string::npos);
    asset.path = asset.absolute += "x";
    CHECK(load_light_profile(asset, "")->error == "ファイルが見つかりません");
    asset.path = asset.absolute = write(10);
    const auto a = load_light_profile(asset, "");
    REQUIRE(a->ok());
    CHECK(load_light_profile(asset, "") == a);
    write(12345);  // 大きさも変わる
    const auto b = load_light_profile(asset, "");
    CHECK(b != a);
    CHECK(b->max_candela == doctest::Approx(12345.0f));
    CHECK(b->id != a->id);
}
