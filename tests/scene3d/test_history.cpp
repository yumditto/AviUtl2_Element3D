#include <doctest.h>

#include "scene3d/history.hpp"

using namespace scene3d;

namespace {
Scene with_text(const char* s) {
    Scene sc;
    Object o;
    o.id = "o1";
    o.type = ObjectType::Text;
    o.text.string = s;
    sc.objects.push_back(o);
    return sc;
}
}  // namespace

TEST_CASE("元に戻す: 戻す・やり直す") {
    History h;
    Scene cur = with_text("A");
    CHECK_FALSE(h.undo(cur));
    h.commit(cur);
    cur = with_text("B");
    h.commit(cur);
    cur = with_text("C");
    REQUIRE(h.undo(cur));
    CHECK(cur.objects[0].text.string == "B");
    REQUIRE(h.undo(cur));
    CHECK(cur.objects[0].text.string == "A");
    CHECK_FALSE(h.can_undo());
    REQUIRE(h.redo(cur));
    REQUIRE(h.redo(cur));
    CHECK(cur.objects[0].text.string == "C");
    CHECK_FALSE(h.redo(cur));
}

TEST_CASE("元に戻す: 新しい操作でやり直しは消える・上限を超えたら古いものから") {
    History h(2);
    Scene cur = with_text("A");
    h.commit(cur);
    cur = with_text("B");
    REQUIRE(h.undo(cur));
    CHECK(h.can_redo());
    h.commit(cur);
    cur = with_text("X");
    CHECK_FALSE(h.can_redo());
    for (const char* s : {"1", "2", "3"}) {
        h.commit(cur);
        cur = with_text(s);
    }
    CHECK(h.undo_count() == 2);
}

TEST_CASE("元に戻す: ダイアログの文字の配置も一緒に戻す・やり直す") {
    History h;
    Scene cur = with_text("A");
    Transform p0;
    p0.position = {10.0f, 0.0f, 0.0f};
    h.commit(cur, p0);  // 操作の前 (配置 p0)
    TextPlace now = Transform{};
    now->position = {50.0f, 0.0f, 0.0f};  // 操作の後 (配置を動かした)
    REQUIRE(h.undo(cur, &now));
    REQUIRE(now);
    CHECK(now->position.x == 10.0f);
    REQUIRE(h.redo(cur, &now));
    REQUIRE(now);
    CHECK(now->position.x == 50.0f);
    // 配置の分からない操作 (本体がまだ文字を描いていない)
    h.commit(cur);
    REQUIRE(h.undo(cur, &now));
    CHECK_FALSE(now);
    // 配置を渡さなければ今まで通り
    REQUIRE(h.redo(cur));
}
