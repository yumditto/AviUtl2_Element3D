#include <doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "scene3d/shape_worker.hpp"
#include "shape_string_maker.hpp"

using namespace scene3d;

namespace {

class SquareSource : public text3d::GlyphSource {
public:
    explicit SquareSource(float size) : size_(size) {}
    text3d::FontMetrics metrics() override { return {size_ * 0.8f, size_ * 0.2f, 0.0f}; }
    const text3d::GlyphData& glyph(char32_t c) override {
        auto it = cache_.find(c);
        if (it != cache_.end()) return it->second;
        text3d::GlyphData d;
        d.advance = size_;
        const float s = size_ * 0.6f;
        if (c != U' ') d.outline.contours = {{{0.0f, -s}, {s, -s}, {s, 0.0f}, {0.0f, 0.0f}}};
        return cache_.emplace(c, d).first->second;
    }

private:
    float size_;
    std::map<char32_t, text3d::GlyphData> cache_;
};

class Factory : public GlyphSourceFactory {
public:
    std::unique_ptr<text3d::GlyphSource> open(std::string_view, float size, float) override {
        ++opened;
        return std::make_unique<SquareSource>(size);
    }
    std::atomic<int> opened{0};
};

Scene scene_with(std::initializer_list<const char*> ids) {
    Scene s;
    for (const char* id : ids) {
        Object o;
        o.id = id;
        o.type = ObjectType::Text;
        o.text.string = "AB";
        o.text.size = 100.0f;
        o.text.depth = 10.0f;
        s.objects.push_back(o);
    }
    Object empty;
    empty.id = "e1";
    s.objects.push_back(empty);
    return s;
}

}  // namespace

TEST_CASE("裏で形を作る: 頼んだ形が出来て知らせが来る") {
    Factory f;
    std::atomic<int> ready{0};
    ShapeWorker w(f, nullptr, [&] { ++ready; });
    w.request(scene_with({"o1", "o2"}), false);
    w.wait_idle();
    CHECK(w.idle());
    REQUIRE(w.shape("o1"));
    REQUIRE(w.shape("o2"));
    CHECK(w.shape("e1") == nullptr);
    CHECK(w.shape("o1")->quality == ShapeQuality::Final);
    CHECK(ready.load() == 2);
    CHECK(w.built_count() == 2);

    // 同じ値でもう一度頼んでも作り直さない
    w.request(scene_with({"o1", "o2"}), false);
    w.wait_idle();
    CHECK(w.built_count() == 2);
}

TEST_CASE("裏で形を作る: 待つ長さを決めて待てる (M2-76)") {
    // 作るのを止めておける字形の部品
    class Gate : public Factory {
    public:
        std::unique_ptr<text3d::GlyphSource> open(std::string_view name, float size, float weight) override {
            std::unique_lock lock(mutex);
            changed.wait(lock, [this] { return released; });
            return Factory::open(name, size, weight);
        }
        void release() {
            {
                const std::lock_guard lock(mutex);
                released = true;
            }
            changed.notify_all();
        }
        std::mutex mutex;
        std::condition_variable changed;
        bool released = false;
    } gate;
    ShapeWorker w(gate, nullptr, [] {});
    CHECK(w.wait_idle(std::chrono::milliseconds(0)));  // 何も頼んでいない
    w.request(scene_with({"o1"}), false);
    CHECK_FALSE(w.wait_idle(std::chrono::milliseconds(5)));
    CHECK(w.shape("o1") == nullptr);
    gate.release();
    CHECK(w.wait_idle(std::chrono::seconds(30)));
    CHECK(w.shape("o1"));
}

TEST_CASE("裏で形を作る: ドラッグ中は形が変わったものだけ粗い形、離したら本番") {
    Factory f;
    ShapeWorker w(f, nullptr, nullptr);
    Scene s = scene_with({"o1", "o2"});
    w.request(s, false);
    w.wait_idle();
    const auto o2_final = w.shape("o2");

    s.objects[0].text.depth = 30.0f;          // o1 の形が変わる
    s.objects[1].transform.position.x = 5.0f;  // o2 は位置だけ
    w.request(s, true);
    w.wait_idle();
    CHECK(w.shape("o1")->quality == ShapeQuality::Draft);
    CHECK(w.shape("o2") == o2_final);

    w.request(s, false);
    w.wait_idle();
    CHECK(w.shape("o1")->quality == ShapeQuality::Final);
    CHECK(w.shape("o1")->key == make_text_shape_request(s.objects[0], ShapeQuality::Final).key);
}

TEST_CASE("裏で形を作る: 共有の作り置きに本番の形があれば、ドラッグ中でもそれを使う") {
    Factory f;
    SharedShapeCache shared;
    ShapeBuilder other(&shared);
    Scene s = scene_with({"o1"});
    other.get(s.objects[0], ShapeQuality::Final, f);
    ShapeWorker w(f, &shared, nullptr);
    w.request(s, true);
    w.wait_idle();
    CHECK(w.shape("o1")->quality == ShapeQuality::Final);
    CHECK(w.built_count() == 0);
}

TEST_CASE("裏で形を作る: 消えたオブジェクトの形は引けなくなる") {
    Factory f;
    ShapeWorker w(f, nullptr, nullptr);
    w.request(scene_with({"o1", "o2"}), false);
    w.wait_idle();
    w.request(scene_with({"o2"}), false);
    CHECK(w.shape("o1") == nullptr);
    w.wait_idle();
    CHECK(w.shape("o2") != nullptr);
}

TEST_CASE("裏で形を作る: 続けて頼むと最後の値の形になる") {
    Factory f;
    ShapeWorker w(f, nullptr, nullptr);
    Scene s = scene_with({"o1"});
    for (int i = 1; i <= 20; ++i) {
        s.objects[0].text.depth = static_cast<float>(i);
        w.request(s, false);
    }
    w.wait_idle();
    CHECK(w.shape("o1")->key == make_text_shape_request(s.objects[0], ShapeQuality::Final).key);
    CHECK(w.built_count() <= 20);
}
