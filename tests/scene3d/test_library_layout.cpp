// 質感・モデルの一覧の上の行の置き場所の計算 (M2-72)
#include <doctest.h>

#include "scene3d/library_layout.hpp"

using namespace scene3d;

namespace {
constexpr float kLeft = 226.0f, kGap = 12.0f;
constexpr LibraryBarSizes kSizes{190.0f, 270.0f, 70.0f, 300.0f, 220.0f, 150.0f, 100.0f};

// どの幅でも守ること: まとまりが重ならず、右の端を超えない
void check_apart(float width, const LibraryBarSizes& s, const LibraryBar& b) {
    CAPTURE(width);
    const float edit = b.edit_as_button ? s.edit_button : s.edit, size = b.size_short ? s.size_min : s.size;
    CHECK(b.make == kLeft + kGap);
    CHECK(b.edit == b.make + s.make + kGap);
    if (s.find <= 0.0f) {
        CHECK(b.edit + edit + kGap <= b.size);
    } else if (b.find_below) {
        CHECK(b.find == 0.0f);
        CHECK(b.find_width <= width);
    } else {
        CHECK(b.edit + edit + kGap <= b.find + 0.01f);
        CHECK(b.find + b.find_width + kGap <= b.size + 0.01f);
        CHECK(b.find_width >= s.find_min);
        CHECK(b.find_width <= s.find);
    }
    CHECK(b.size + size <= width + 0.01f);
}
}  // namespace

TEST_CASE("一覧の上の行: 広ければ全部を並べ、探す欄と大きさは右の端に置く") {
    const LibraryBar b = layout_library_bar(1600.0f, kLeft, kGap, kSizes);
    CHECK_FALSE(b.edit_as_button);
    CHECK_FALSE(b.size_short);
    CHECK_FALSE(b.find_below);
    CHECK(b.size == 1450.0f);
    CHECK(b.find == 1138.0f);
    CHECK(b.find_width == 300.0f);
}

TEST_CASE("一覧の上の行: 狭くなるほど、操作 → 探す欄 → 大きさの名前 → 次の行 の順に詰める") {
    const float all = kLeft + 190.0f + 270.0f + 300.0f + 150.0f + kGap * 4.0f;
    CHECK_FALSE(layout_library_bar(all, kLeft, kGap, kSizes).edit_as_button);
    const LibraryBar folded = layout_library_bar(all - 1.0f, kLeft, kGap, kSizes);
    CHECK(folded.edit_as_button);
    CHECK(folded.find_width == 300.0f);
    // 操作をまとめても足りない: 探す欄を縮める
    const LibraryBar narrow = layout_library_bar(all - 200.0f - 50.0f, kLeft, kGap, kSizes);
    CHECK(narrow.edit_as_button);
    CHECK(narrow.find_width == 250.0f);
    CHECK_FALSE(narrow.size_short);
    // さらに足りない: 大きさの名前を省き、空いた分は探す欄に使う
    const LibraryBar tight = layout_library_bar(all - 200.0f - 100.0f, kLeft, kGap, kSizes);
    CHECK(tight.size_short);
    CHECK_FALSE(tight.find_below);
    CHECK(tight.find_width == 250.0f);
    // 入らない: 探す欄を次の行へ送り、大きさの名前は戻す
    const LibraryBar below = layout_library_bar(all - 200.0f - 131.0f, kLeft, kGap, kSizes);
    CHECK(below.find_below);
    CHECK_FALSE(below.size_short);
    CHECK(below.find_width == 300.0f);
}

TEST_CASE("一覧の上の行: どの幅でも重ならず、はみ出さない") {
    LibraryBarSizes plain = kSizes;  // 探す欄の無い一覧
    plain.find = plain.find_min = 0.0f;
    for (float w = 624.0f; w <= 2600.0f; w += 7.0f) {
        check_apart(w, kSizes, layout_library_bar(w, kLeft, kGap, kSizes));
        check_apart(w, plain, layout_library_bar(w, kLeft, kGap, plain));
    }
}
