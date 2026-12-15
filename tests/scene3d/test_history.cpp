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

TEST_CASE("元に戻す: 操作のシーンの外の値 (ダイアログの項目) を、戻す・やり直すの両方で返す") {
    History h;
    Scene cur = with_text("A");
    h.commit(cur, 7);  // 操作 1 (外の値 7)
    cur = with_text("B");
    h.commit(cur);  // 操作 2 (外の値なし)
    cur = with_text("C");
    HostState op;
    REQUIRE(h.undo(cur, &op));
    CHECK_FALSE(op.has_value());
    REQUIRE(h.undo(cur, &op));
    REQUIRE(std::any_cast<int>(&op));
    CHECK(std::any_cast<int>(op) == 7);
    CHECK(cur.objects[0].text.string == "A");
    REQUIRE(h.redo(cur, &op));
    CHECK(std::any_cast<int>(op) == 7);  // やり直しでも同じ操作の値
    CHECK(cur.objects[0].text.string == "B");
    REQUIRE(h.redo(cur));
    CHECK(cur.objects[0].text.string == "C");
}
