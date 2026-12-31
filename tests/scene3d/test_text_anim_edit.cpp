// 文字アニメの持ち主 (M2-81、docs/m3-text.md の「PR 3」): 1 つずつが相手の文字を持つこと。保存・上限・複製・分割・ずらす・削除
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "scene3d/animation.hpp"
#include "scene3d/frame.hpp"
#include "scene3d/hierarchy.hpp"
#include "scene3d/keyframe_edit.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/scene_io.hpp"
#include "scene3d/scene_text.hpp"
#include "scene3d/text_anim_edit.hpp"
#include "scene3d/text_look.hpp"

using namespace scene3d;

namespace {

Object& add_text(Scene& s, const std::string& id, const char* string = "ABCD") {
    Object o;
    o.id = o.name = id;
    o.type = ObjectType::Text;
    o.text.string = string;
    s.objects.push_back(std::move(o));
    return s.objects.back();
}

TextAnimator& add_anim(Scene& s, const std::string& text, TextAnimKind kind, const std::string& id) {
    TextAnimator a = make_text_animator(kind, id);
    a.object = text;
    s.text_animators.push_back(std::move(a));
    return s.text_animators.back();
}

void key(Scene& s, const std::string& target, double time, std::vector<float> v) {
    REQUIRE(set_key(s, target, time, v, 0.001) >= 0);
}

const Object& at(const Scene& s, std::string_view id) {
    const Object* o = find_object(s, id);
    REQUIRE(o);
    return *o;
}

// その時間の、文字 id に掛かる文字アニメ (本体・エディタと同じ順で作る)
std::vector<TextAnimLayer> layers(const Scene& s, double time, std::string_view id) {
    Scene shown = evaluate(s, time);
    compose_scene_texts(shown, time);
    apply_text_animators(s, time, shown);
    return at(shown, id).effects.anim.layers;
}

void same_transform(const text3d::AnimTransform& a, const text3d::AnimTransform& b) {
    const auto near = [](float x, float y) { return std::abs(x - y) <= 0.01f + std::abs(x) * 1e-4f; };
    CHECK(near(a.position.x, b.position.x));
    CHECK(near(a.position.y, b.position.y));
    CHECK(near(a.position.z, b.position.z));
    CHECK(near(a.rotation_deg.y, b.rotation_deg.y));
    CHECK(near(a.rotation_deg.z, b.rotation_deg.z));
    CHECK(near(a.scale.x, b.scale.x));
    CHECK(near(a.opacity, b.opacity));
}

// 絵になる値が同じか (分割・ずらすでは、時間の丸めの分だけ違ってよい)
void same_layers(const std::vector<TextAnimLayer>& a, const std::vector<TextAnimLayer>& b) {
    REQUIRE(a.size() == b.size());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CAPTURE(i);
        CHECK(a[i].delay == b[i].delay);
        CHECK(a[i].arc == b[i].arc);
        CHECK(a[i].range == b[i].range);
        CHECK(a[i].arc_params.bend_deg == doctest::Approx(b[i].arc_params.bend_deg).epsilon(0.001));
        CHECK(a[i].range_params.offset == doctest::Approx(b[i].range_params.offset).epsilon(0.001));
        same_transform(a[i].range_params.transform, b[i].range_params.transform);
        CHECK(a[i].progress == doctest::Approx(b[i].progress).epsilon(0.001));
        same_transform(a[i].params.transform, b[i].params.transform);
        REQUIRE(a[i].by_rank.size() == b[i].by_rank.size());
        for (std::size_t r = 0; r < a[i].by_rank.size(); ++r) same_transform(a[i].by_rank[r], b[i].by_rank[r]);
    }
}

// 1 つの文字に、キーのある文字アニメを 4 つ (kinds の分)。1 秒から 4 秒までの間で動く
Scene keyed_scene(std::initializer_list<TextAnimKind> kinds) {
    Scene s;
    s.settings.duration = 6.0;
    add_text(s, "t1").time_in = 0.5f;
    s.objects.back().time_out = 5.0f;
    int n = 0;
    for (const TextAnimKind kind : kinds) {
        const std::string id = "textanim" + std::to_string(++n);
        TextAnimator& a = add_anim(s, "t1", kind, id);
        a.start = 1.0f;
        a.duration = 3.0f;
        a.delay = 0.3f;
        a.type_speed = 2.0f;
        a.type_fade = 0.4f;
        if (kind == TextAnimKind::Arc) {
            key(s, id + ".bend", 1.0, {0.0f});
            key(s, id + ".bend", 4.0, {180.0f});
            continue;
        }
        if (kind == TextAnimKind::Typewriter) continue;
        key(s, id + ".position", 1.0, {0.0f, -100.0f, 0.0f});
        key(s, id + ".position", 4.0, {90.0f, 50.0f, 30.0f});
        if (kind == TextAnimKind::Range) {
            key(s, id + ".range_offset", 1.0, {0.0f});
            key(s, id + ".range_offset", 4.0, {100.0f});
        }
    }
    return s;
}

const std::initializer_list<TextAnimKind> kFirst = {TextAnimKind::Entrance, TextAnimKind::Delay, TextAnimKind::Arc, TextAnimKind::Wiggle};
const std::initializer_list<TextAnimKind> kSecond = {TextAnimKind::Wave, TextAnimKind::Scatter, TextAnimKind::Range, TextAnimKind::Typewriter};

int tracks_of(const Scene& s, const std::string& id) {
    return static_cast<int>(std::count_if(s.animation.begin(), s.animation.end(), [&](const Track& t) { return t.target.starts_with(id + "."); }));
}

}  // namespace

TEST_CASE("文字アニメの持ち主: 相手の文字を保存し、前のデータ (相手なし) はダイアログの文字に掛かる") {
    Scene s;
    add_dialog_text(s);
    add_text(s, "t1");
    add_anim(s, kTextObjectId, TextAnimKind::Wave, "textanim1");
    // ダイアログの文字のものは、前の版と同じ中身のまま
    CHECK(write_scene(s).find("\"object\"") == std::string::npos);
    add_anim(s, "t1", TextAnimKind::Arc, "textanim2");
    s.next_id = 3;
    Scene back;
    const LoadResult r = parse_scene(write_scene(s), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.empty());
    REQUIRE(back.text_animators.size() == 2);
    CHECK(back.text_animators[0].object == kTextObjectId);
    CHECK(back.text_animators[1].object == "t1");
    CHECK(write_scene(back) == write_scene(s));
    CHECK(layers(back, 0.0, kTextObjectId).size() == 1);
    CHECK_FALSE(layers(back, 0.0, kTextObjectId)[0].arc);
    REQUIRE(layers(back, 0.0, "t1").size() == 1);
    CHECK(layers(back, 0.0, "t1")[0].arc);
}

TEST_CASE("文字アニメの持ち主: 上限は 1 つの文字に 4 つ") {
    Scene s;
    add_dialog_text(s);
    add_text(s, "t1");
    // 2 つの文字の分を交互に並べる。t1 だけ 1 つ多い
    for (int i = 0; i < 9; ++i) add_anim(s, i % 2 ? kTextObjectId : "t1", TextAnimKind::Scatter, "textanim" + std::to_string(i + 1));
    CHECK(layers(s, 0.0, "t1").size() == 4);
    Scene back;
    const LoadResult r = parse_scene(write_scene(s), back);
    REQUIRE(r.ok);
    CHECK(r.warnings.size() == 1);
    CHECK(back.text_animators.size() == 8);
    CHECK(text_animators_of(back, "t1") == std::vector<std::size_t>{0, 2, 4, 6});
    CHECK(text_animators_of(back, kTextObjectId) == std::vector<std::size_t>{1, 3, 5, 7});
    CHECK(back.text_animators.back().id == "textanim8");
}

TEST_CASE("文字アニメの持ち主: 相手の文字が無いものは、読むときにキーごと消す") {
    for (const char* owner : {"", "gone", "box"}) {
        CAPTURE(owner);
        Scene s;
        add_text(s, "t1");
        Object box;
        box.id = "box";
        box.type = ObjectType::Shape;
        s.objects.push_back(box);
        add_anim(s, "t1", TextAnimKind::Wave, "textanim1");
        add_anim(s, owner, TextAnimKind::Wave, "textanim2");
        key(s, "textanim1.position", 1.0, {1.0f, 2.0f, 3.0f});
        key(s, "textanim2.position", 1.0, {1.0f, 2.0f, 3.0f});
        s.controls.push_back({"c1", "動き", 0.0f, 0.0f, 1.0f, {{"textanim2.wave_length", 0, 1.0f, 0.0f}, {"textanim1.wave_length", 0, 1.0f, 0.0f}}});
        CHECK_FALSE(validate(s).empty());
        Scene back;
        const LoadResult r = parse_scene(write_scene(s), back);
        REQUIRE(r.ok);
        CHECK(r.warnings.size() == 1);
        REQUIRE(back.text_animators.size() == 1);
        CHECK(back.text_animators[0].id == "textanim1");
        CHECK(back.animation.size() == 1);
        REQUIRE(back.controls.size() == 1);
        CHECK(back.controls[0].bindings.size() == 1);
        CHECK(validate(back).empty());
    }
}

TEST_CASE("文字アニメの持ち主: 20 個の文字が、それぞれ自分のものだけで動く。時間の順によらない") {
    // 文字ごとに種類・数・値・キーを変え、一覧の並びは文字どうしで混ぜる
    Scene s;
    const int texts = 20;
    for (int i = 0; i < texts; ++i) add_text(s, "t" + std::to_string(i), i % 3 ? "ABCD" : "大当り 777");
    int n = 0;
    for (int round = 0; round < kMaxTextAnimators; ++round) {
        for (int i = 0; i < texts; ++i) {
            if (round >= i % 5) continue;  // 0〜4 個
            const std::string id = "textanim" + std::to_string(++n);
            TextAnimator& a = add_anim(s, "t" + std::to_string(i), static_cast<TextAnimKind>((i + round) % kTextAnimKindCount), id);
            a.start = 0.1f * static_cast<float>(i);
            a.delay = 0.05f + 0.01f * static_cast<float>(i);
            a.enabled = (i + round) % 7 != 6;
            key(s, id + ".position", 0.0, {static_cast<float>(i), 0.0f, 0.0f});
            key(s, id + ".position", 2.0, {0.0f, static_cast<float>(10 * i + round), 5.0f});
        }
    }
    // 文字が 1 つずつのシーン
    std::vector<Scene> alone(static_cast<std::size_t>(texts));
    for (int i = 0; i < texts; ++i) {
        Scene& one = alone[static_cast<std::size_t>(i)];
        const std::string id = "t" + std::to_string(i);
        one.objects.push_back(at(s, id));
        for (const TextAnimator& a : s.text_animators) {
            if (a.object != id) continue;
            one.text_animators.push_back(a);
            for (const Track& t : s.animation) {
                if (t.target.starts_with(a.id + ".")) one.animation.push_back(t);
            }
        }
    }
    const auto keys = [&](const Scene& scene, double time) {
        Scene shown = evaluate(scene, time);
        apply_text_animators(scene, time, shown);
        std::vector<std::string> out;
        for (const Object& o : shown.objects) out.push_back(text_anim_key(o.effects.anim));
        return out;
    };
    std::vector<std::vector<std::string>> seen;
    const std::vector<double> times = {0.0, 0.35, 1.0, 1.9, 7.5};
    for (const double t : times) {
        CAPTURE(t);
        seen.push_back(keys(s, t));
        for (int i = 0; i < texts; ++i) {
            CAPTURE(i);
            CHECK(seen.back()[static_cast<std::size_t>(i)] == keys(alone[static_cast<std::size_t>(i)], t).front());
        }
    }
    for (const std::size_t i : {std::size_t{4}, std::size_t{1}, std::size_t{3}, std::size_t{0}, std::size_t{2}}) CHECK(keys(s, times[i]) == seen[i]);
    CHECK(std::set<std::string>(seen[1].begin(), seen[1].end()).size() == 16);  // 掛けていない 4 つと、オフのものだけの 1 つが同じ (空)
}

TEST_CASE("文字アニメの持ち主: 複製・コピーと貼り付けで写し、相手を付け替える") {
    Scene s = keyed_scene(kFirst);
    add_dialog_text(s);
    add_text(s, "t2");
    add_anim(s, "t2", TextAnimKind::Wave, "textanim5");
    add_anim(s, kTextObjectId, TextAnimKind::Wave, "textanim6");
    s.next_id = 7;
    const std::string before = write_scene(s);
    const auto check_copy = [&](const Scene& d, const std::string& copy, std::size_t others) {
        const std::vector<std::size_t> own = text_animators_of(d, copy);
        REQUIRE(own.size() == 4);
        CHECK(d.text_animators.size() == others + 4);
        CHECK(validate(d).empty());  // id が重ならない
        for (std::size_t i = 0; i < own.size(); ++i) {
            const std::string from = "textanim" + std::to_string(i + 1);
            CHECK(tracks_of(d, d.text_animators[own[i]].id) == tracks_of(s, from));
            if (find_object(d, "t1")) CHECK(d.text_animators[own[i]].id != from);
        }
        for (const double t : {0.6, 1.5, 2.7, 4.5}) same_layers(layers(d, t, copy), layers(s, t, "t1"));
    };
    Scene d = s;
    const std::string copy = duplicate_object(d, "t1");
    REQUIRE_FALSE(copy.empty());
    check_copy(d, copy, 6);
    // 写しを変えても、元は変わらない
    d.text_animators[text_animators_of(d, copy)[1]].delay = 9.0f;
    same_layers(layers(d, 2.0, "t1"), layers(s, 2.0, "t1"));
    // 同じシーン・別のシーンへの貼り付け
    const std::vector<std::string> ids{"t1", kTextObjectId};
    const std::string clip = copy_objects(s, ids);
    CHECK(write_scene(s) == before);
    d = s;
    std::vector<std::string> pasted = paste_objects(d, clip);
    REQUIRE(pasted.size() == 1);  // ダイアログの文字は写さない
    check_copy(d, pasted[0], 6);
    Scene other;
    add_text(other, "o1");
    add_anim(other, "o1", TextAnimKind::Arc, "textanim1");
    other.next_id = 2;
    pasted = paste_objects(other, clip);
    REQUIRE(pasted.size() == 1);
    check_copy(other, pasted[0], 1);
    CHECK(text_animators_of(other, "o1").size() == 1);
    // グループごとの複製: 中の文字の分も
    d = s;
    Object group;
    group.id = "g1";
    group.type = ObjectType::Empty;
    d.objects.push_back(group);
    for (Object& o : d.objects) {
        if (o.type == ObjectType::Text) o.parent = "g1";
    }
    REQUIRE_FALSE(duplicate_object(d, "g1").empty());
    CHECK(d.text_animators.size() == 11);  // t1 の 4 つと t2 の 1 つ。ダイアログの文字の分は増えない
    CHECK(text_animators_of(d, kTextObjectId).size() == 1);
    CHECK(validate(d).empty());
}

TEST_CASE("文字アニメの持ち主: 文字を消すと、その文字のものだけがキーごと消える") {
    Scene s = keyed_scene(kFirst);
    add_dialog_text(s);
    add_text(s, "t2").parent = "t1";
    add_anim(s, "t2", TextAnimKind::Range, "textanim5");
    add_anim(s, kTextObjectId, TextAnimKind::Range, "textanim6");
    key(s, "textanim5.range_offset", 1.0, {5.0f});
    s.controls.push_back({"c1", "動き", 0.0f, 0.0f, 1.0f, {{"textanim1.overlap", 0, 1.0f, 0.0f}, {"textanim5.range_start", 0, 1.0f, 0.0f}}});
    Scene a = s;
    REQUIRE(delete_object(a, "t1"));
    REQUIRE(a.text_animators.size() == 2);
    CHECK(a.text_animators[0].id == "textanim5");
    CHECK(a.animation.size() == 1);
    CHECK(a.controls[0].bindings.size() == 1);
    CHECK(validate(a).empty());
    // エディタの削除 (子は残す)・ダイアログの文字
    Scene b = s;
    const std::vector<std::string> ids{"t1", kTextObjectId};
    CHECK(delete_keep_children(b, ids, 1.0) == 2);
    REQUIRE(b.text_animators.size() == 1);
    CHECK(b.text_animators[0].object == "t2");
    // 形を消しても、文字のものは残る
    Scene c = s;
    const std::string box = add_shape(c, BasicShapeKind::Box);
    REQUIRE(delete_object(c, box));
    CHECK(c.text_animators.size() == 6);
}

TEST_CASE("文字アニメの持ち主: 順番を変えるのは同じ文字の中だけ") {
    Scene s;
    add_text(s, "t1");
    add_text(s, "t2");
    for (const auto& [id, text] : {std::pair{"a1", "t1"}, {"b1", "t2"}, {"a2", "t1"}, {"a3", "t1"}, {"b2", "t2"}}) add_anim(s, text, TextAnimKind::Wave, id);
    const auto order = [&] {
        std::string out;
        for (const TextAnimator& a : s.text_animators) out += a.id + " ";
        return out;
    };
    CHECK(move_text_animator(s, "t1", 0, 2));
    CHECK(order() == "a2 b1 a3 a1 b2 ");
    CHECK(move_text_animator(s, "t1", 2, 1));
    CHECK(order() == "a2 b1 a1 a3 b2 ");
    CHECK(move_text_animator(s, "t2", 1, 0));
    CHECK(order() == "a2 b2 a1 a3 b1 ");
    CHECK(move_text_animator(s, "t2", 1, 1));
    CHECK_FALSE(move_text_animator(s, "t2", 0, 2));
    CHECK_FALSE(move_text_animator(s, "無い", 0, 0));
    CHECK(order() == "a2 b2 a1 a3 b1 ");
    const TextAnimatorTable table = text_animator_table(s);
    CHECK(table.size() == 2);
    CHECK(table.at("t1") == std::vector<std::size_t>{0, 2, 3});
}

TEST_CASE("文字アニメの持ち主: 文字を分けても、分ける前と同じ動きが続く") {
    for (const auto& kinds : {kFirst, kSecond}) {
        const Scene whole = keyed_scene(kinds);
        Scene cut = whole;
        const std::string back = split_object(cut, "t1", 2.5);
        REQUIRE_FALSE(back.empty());
        CHECK(text_animators_of(cut, "t1").size() == 4);
        CHECK(text_animators_of(cut, back).size() == 4);
        CHECK(validate(cut).empty());
        for (const double t : {0.6, 1.0, 1.7, 2.4, 2.5, 2.6, 2.9, 3.4, 4.2, 4.9}) {
            CAPTURE(t);
            same_layers(layers(cut, t, t < 2.5 ? std::string_view("t1") : std::string_view(back)), layers(whole, t, "t1"));
        }
    }
    // 文字のキーと同じく、分けた所にキーを置いて切り分ける。遅れて前の時間を読むディレイだけは、両方に全部残す
    Scene cut = keyed_scene({TextAnimKind::Range, TextAnimKind::Delay});
    const std::string back = split_object(cut, "t1", 2.5);
    const auto times = [&](const std::string& target) {
        std::vector<double> out;
        const Track* t = find_track(cut, target);
        REQUIRE(t);
        for (const Key& k : t->keys) out.push_back(k.t);
        return out;
    };
    const std::vector<std::size_t> own = text_animators_of(cut, back);
    CHECK(times("textanim1.range_offset") == std::vector<double>{1.0, 2.5});
    CHECK(times(cut.text_animators[own[0]].id + ".range_offset") == std::vector<double>{2.5, 4.0});
    CHECK(times("textanim2.position") == std::vector<double>{1.0, 4.0});
    CHECK(times(cut.text_animators[own[1]].id + ".position") == std::vector<double>{1.0, 4.0});
}

TEST_CASE("文字アニメの持ち主: 文字を時間でずらすと、始まりとキーも一緒にずれる") {
    const std::vector<std::string> one{"t1"};
    for (const auto& kinds : {std::initializer_list<TextAnimKind>{TextAnimKind::Entrance, TextAnimKind::Delay, TextAnimKind::Arc, TextAnimKind::Typewriter},
                              {TextAnimKind::Range, TextAnimKind::Scatter}}) {
        Scene whole = keyed_scene(kinds);
        add_dialog_text(whole);
        add_text(whole, "t2");
        for (const char* other : {"t2", kTextObjectId}) {
            const std::string id = std::string("other_") + other;
            add_anim(whole, other, TextAnimKind::Entrance, id).start = 1.0f;
            key(whole, id + ".overlap", 1.0, {10.0f});
        }
        if (whole.text_animators[0].kind == TextAnimKind::Entrance) {  // 「始まり」のキーは、値もシーンの時間
            key(whole, "textanim1.start", 1.0, {1.0f});
            key(whole, "textanim1.start", 2.0, {1.5f});
        }
        Scene slid = whole;
        CHECK(slide_objects(slid, one, 1.25) == doctest::Approx(1.25));
        CHECK(slide_objects(slid, one, -0.5) == doctest::Approx(-0.5));
        for (const double t : {0.6, 1.0, 1.7, 2.6, 3.4, 4.2, 4.9}) {
            CAPTURE(t);
            same_layers(layers(slid, t + 0.75, "t1"), layers(whole, t, "t1"));
            same_layers(layers(slid, t, "t2"), layers(whole, t, "t2"));
            same_layers(layers(slid, t, kTextObjectId), layers(whole, t, kTextObjectId));
        }
    }
    // 絶対の時間を持たない種類の「始まり」(使わない値) は変えない
    Scene s = keyed_scene({TextAnimKind::Wave});
    s.text_animators[0].start = 0.0f;
    slide_objects(s, one, 1.0);
    CHECK(s.text_animators[0].start == 0.0f);
}

TEST_CASE("文字アニメの持ち主: 出す範囲の端にある文字アニメのキーも、端についていく") {
    Scene s = keyed_scene({TextAnimKind::Range, TextAnimKind::Delay});
    add_dialog_text(s);
    add_anim(s, kTextObjectId, TextAnimKind::Range, "textanim3");
    key(s, "textanim3.range_offset", 4.0, {5.0f});
    const std::vector<std::string> ids{"t1", kTextObjectId};
    CHECK(move_edge_keys(s, ids, 4.0, 4.5, 0.001) == 3);
    CHECK(find_track(s, "textanim1.range_offset")->keys.back().t == 4.5);
    CHECK(find_track(s, "textanim2.position")->keys.back().t == 4.5);
    CHECK(find_track(s, "textanim3.range_offset")->keys.back().t == 4.0);  // ダイアログの文字には、出す範囲が無い
}
