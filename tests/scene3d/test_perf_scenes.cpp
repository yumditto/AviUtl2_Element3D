// M2-59 重さの計測: 代表の場面と、結果の表のテスト
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/camera_object.hpp"
#include "scene3d/perf_report.hpp"
#include "scene3d/perf_scenes.hpp"
#include "scene3d/scatter.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/shape.hpp"
#include "text3d/builtin_image.hpp"

using namespace scene3d;

namespace {

constexpr PerfScene kAll[] = {PerfScene::Text, PerfScene::Models, PerfScene::Crystal, PerfScene::Fog, PerfScene::Scatter};

int count(const Scene& s, ObjectType type) {
    return static_cast<int>(std::count_if(s.objects.begin(), s.objects.end(), [&](const Object& o) { return o.type == type; }));
}

// 文字は数えない (Linux にはフォントが無い)
class NoGlyphs : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float, float) override { return nullptr; }
};

}  // namespace

TEST_CASE("計測の場面: JSON を注意なしで読めて、書いて読み直しても同じ") {
    for (const PerfScene p : kAll) {
        CAPTURE(perf_scene_label(p));
        Scene s, again;
        const LoadResult r = parse_scene(perf_scene_json(p), s);
        CHECK(r.ok);
        CHECK(r.error == "");
        CHECK(r.warnings.empty());
        REQUIRE(parse_scene(write_scene(s), again).ok);
        CHECK(write_scene(again) == write_scene(s));
    }
}

TEST_CASE("計測の場面: 決まった大きさと品質で、ファイルを使わず、動き続ける") {
    for (const PerfScene p : kAll) {
        CAPTURE(perf_scene_label(p));
        const Scene s = load_perf_scene(p);
        CHECK(s.settings.width == kPerfWidth);
        CHECK(s.settings.height == kPerfHeight);
        CHECK(s.settings.duration == doctest::Approx(kPerfFrames / kPerfFps));
        const RenderQuality& q = s.render.final;
        CHECK(q.msaa == 4);
        CHECK(q.ssaa == 1);
        CHECK(q.shadow_map == 2048);
        CHECK(q.ray_passes == 0);
        const bool crystal = p == PerfScene::Crystal;
        CHECK((q.crystal == CrystalQuality::Standard) == crystal);
        CHECK((q.reflection == ReflectionQuality::Standard) == crystal);
        CHECK(s.environment.file.empty());
        CHECK(count(s, ObjectType::Model) == 0);
        for (const Material& m : s.materials) {
            for (const TextureSlot& t : m.textures) CHECK((t.file.empty() || text3d::is_builtin_image_path(t.file.path)));
        }
        // カメラが動き、どの 2 回も同じ絵の使い回しにならない
        for (int i = 1; i < kPerfFrames; ++i) {
            const auto a = active_camera(perf_scene_frame(p, s, i - 1)), b = active_camera(perf_scene_frame(p, s, i));
            REQUIRE(a);
            REQUIRE(b);
            REQUIRE(a->position.x != b->position.x);
        }
    }
}

TEST_CASE("計測の場面: 同じ回は、どの順で作っても同じ") {
    for (const PerfScene p : kAll) {
        CAPTURE(perf_scene_label(p));
        const Scene s = load_perf_scene(p);
        std::vector<std::string> forward;
        for (int i = 0; i < kPerfFrames; i += 7) forward.push_back(write_scene_compact(perf_scene_frame(p, s, i)));
        for (int k = static_cast<int>(forward.size()) - 1; k >= 0; --k) {
            CHECK(write_scene_compact(perf_scene_frame(p, load_perf_scene(p), k * 7)) == forward[static_cast<std::size_t>(k)]);
        }
        CHECK(forward.front() != forward.back());
    }
}

TEST_CASE("計測の場面: 測りたい物が入っている") {
    const Scene text = perf_scene_frame(PerfScene::Text, load_perf_scene(PerfScene::Text), 30);
    CHECK(count(text, ObjectType::Text) == 1);
    CHECK(count(text, ObjectType::Shape) == 0);
    const Object* word = find_object(text, kTextObjectId);
    REQUIRE(word != nullptr);
    CHECK(word->borders.size() == 4);
    CHECK(word->effects.shine.position == doctest::Approx(0.5).epsilon(0.02));  // 2 秒で 1 回流れる

    const Scene models = load_perf_scene(PerfScene::Models);
    int lights = 0;
    for (const Object& o : models.objects) lights += o.type == ObjectType::Light && o.light.casts_shadows;
    CHECK(lights == 3);
    NoGlyphs glyphs;
    ShapeBuilder shapes;
    const auto triangles = [&](const Scene& s) {
        std::size_t n = 0;
        for (const Object& o : s.objects) {
            if (!has_shape(o) || o.type == ObjectType::Text) continue;
            const auto shape = shapes.get_in_scene(s, o, ShapeQuality::Final, glyphs);
            REQUIRE(shape);
            REQUIRE(shape->error.empty());
            for (const auto& g : shape->mesh->glyphs) n += text3d::triangle_count(g);
        }
        return n;
    };
    const std::size_t model_triangles = triangles(models);
    MESSAGE("モデルと影の三角形: " << model_triangles);
    CHECK(model_triangles > 200000);

    const Scene crystal = load_perf_scene(PerfScene::Crystal);
    CHECK(std::count_if(crystal.materials.begin(), crystal.materials.end(), [](const Material& m) { return m.transmission > 0.0f; }) == 3);

    const Scene fog = load_perf_scene(PerfScene::Fog);
    CHECK(fog.fog.enabled);
    CHECK(count(fog, ObjectType::Volume) == 2);

    const Scene scatter = perf_scene_frame(PerfScene::Scatter, load_perf_scene(PerfScene::Scatter), 0);
    int copies = 0;
    for (const Object& o : scatter.objects) {
        for (const Deformer& d : o.deforms) {
            if (d.type == DeformType::Scatter) copies += scatter_target(d.scatter);
        }
    }
    CHECK(copies == 10000);
}

TEST_CASE("計測の集計: 中央値と最大") {
    CHECK(perf_stat({}).count == 0);
    CHECK(perf_stat({-1.0, -1.0}).count == 0);
    const PerfStat odd = perf_stat({3.0, 1.0, 9.0});
    CHECK(odd.count == 3);
    CHECK(odd.median == 3.0);
    CHECK(odd.max == 9.0);
    const PerfStat even = perf_stat({4.0, -1.0, 1.0, 2.0, 10.0, std::nan("")});  // 測れなかった回は除く
    CHECK(even.count == 4);
    CHECK(even.median == 3.0);
    CHECK(even.max == 10.0);
}

TEST_CASE("計測の表: 条件・数値・測れなかった所") {
    PerfMachine m{"GPU | A", "32.0.15.6094", "scene3d v0.1.0 (S1) PR131-abc1234", "2026-12-28 03:10", 1920, 1080};
    std::vector<PerfSceneResult> r(2);
    r[0].label = "文字だけ";
    r[0].gpu_ms = perf_stat({3.214, 4.0, 12.34});
    r[0].total_ms = perf_stat({5.0, 6.0, 99.96});
    r[0].memory_mb = perf_stat({210.4, 211.0, 212.0});
    r[0].first_ms = 312.4;
    r[0].triangles = 48000;
    r[0].frames = 3;
    r[1].label = "霧と煙";
    r[1].note = "描けません: 理由\n2 行目";
    CHECK(perf_table(m, r) ==
          "- GPU: GPU / A (ドライバ 32.0.15.6094)\n"
          "- 解像度: 1920×1080\n"
          "- プラグイン: scene3d v0.1.0 (S1) PR131-abc1234\n"
          "- 日時: 2026-12-28 03:10\n"
          "\n"
          "| 場面 | GPU 中央値 (ms) | GPU 最大 (ms) | 合計 中央値 (ms) | 合計 最大 (ms) | GPUメモリ 中央値 (MB) | GPUメモリ 最大 (MB) | 初回 (ms) | 三角形 | 回数 |\n"
          "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|\n"
          "| 文字だけ | 4.00 | 12.3 | 6.00 | 100.0 | 211 | 212 | 312 | 48000 | 3 |\n"
          "| 霧と煙 | — | — | — | — | — | — | — | 0 | 0 |\n"
          "\n"
          "- 霧と煙: 描けません: 理由 2 行目\n");
    // GPU メモリの量を取れない環境では、理由を 1 行だけ出す
    CHECK_FALSE(perf_memory_missing(r));
    r[0].memory_mb = {};
    CHECK(perf_memory_missing(r));
    const std::string table = perf_table(m, r);
    CHECK(table.find("| 100.0 | — | — | 312 |") != std::string::npos);
    CHECK(table.ends_with("- GPUメモリ: この環境では量を取れません\n"));
}
