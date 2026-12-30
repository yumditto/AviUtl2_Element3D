// ショートカットキーの割り当て (M2-70)
#include <doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "scene3d/json.hpp"
#include "scene3d/key_bindings.hpp"

using namespace scene3d;

namespace {

constexpr KeyChord key(KeyCode k) { return {k}; }
constexpr KeyChord ctrl(KeyCode k) { return {k, true}; }
constexpr KeyChord ctrl_shift(KeyCode k) { return {k, true, true}; }

// 場所: 1 = 一覧・視点、2 = タイムライン、3 = どこでも (両方)
const std::vector<KeyCommand> kTable = {
    {"play", 3, {key(KeyCode::Space)}},
    {"redo", 3, {ctrl(KeyCode::Y), ctrl_shift(KeyCode::Z)}},
    {"move", 1, {key(KeyCode::W)}},
    {"delete", 1, {key(KeyCode::Delete)}},
    {"delete_key", 2, {key(KeyCode::Delete)}},
    {"grid", 3, {}},
};
enum : std::size_t { kPlay, kRedo, kMove, kDelete, kDeleteKey, kGrid };

using Hits = std::vector<std::size_t>;

// 同じ場所に同じキーが無い
void check_no_overlap(const std::vector<ChordPair>& keys) {
    for (std::size_t i = 0; i < keys.size(); ++i) CHECK(key_conflicts(kTable, keys, {i, keys[i]}).empty());
}

}  // namespace

TEST_CASE("キーの組み合わせ: 全部のキーが、書いて読むと同じ") {
    std::vector<std::string> seen;
    for (int k = 1; k < kKeyCodes; ++k) {
        for (int mods = 0; mods < 8; ++mods) {
            const KeyChord c{static_cast<KeyCode>(k), (mods & 1) != 0, (mods & 2) != 0, (mods & 4) != 0};
            CHECK(read_chord(chord_code(c)) == c);
        }
        seen.push_back(chord_code({static_cast<KeyCode>(k)}));
        CHECK(std::count(seen.begin(), seen.end(), seen.back()) == 1);
    }
    CHECK(chord_code({KeyCode::Z, true, true, true}) == "Ctrl+Shift+Alt+Z");
    CHECK(chord_code({}).empty());
    // 手で書いたもの: 大文字と小文字・順番・空白
    CHECK(read_chord("shift + ctrl+z") == ctrl_shift(KeyCode::Z));
    for (const char* bad : {"", "+", "Ctrl+", "Ctrl", "Win+A", "Ctrl+Escape", "A+B"}) {
        CAPTURE(bad);
        CHECK_FALSE(read_chord(bad));
    }
}

TEST_CASE("今のキー: 変えていなければ初めのキー、空ならキー無し") {
    std::vector<ChordPair> now = effective_keys(kTable, {});
    for (std::size_t i = 0; i < kTable.size(); ++i) CHECK(now[i] == kTable[i].initial);
    check_no_overlap(now);
    now = effective_keys(kTable, {{"play", {}}, {"grid", {key(KeyCode::G), key(KeyCode::G)}}, {"unknown", {key(KeyCode::W)}}});
    CHECK(now[kPlay] == ChordPair{});
    CHECK(now[kGrid] == ChordPair{key(KeyCode::G)});
    CHECK(now[kMove] == kTable[kMove].initial);  // 知らない命令とは重ならない
}

TEST_CASE("今のキー: ファイルの中で重なっていたら片方だけ") {
    // 変えた命令が、初めのままの命令より強い (表の前にあっても)
    std::vector<ChordPair> now = effective_keys(kTable, {{"grid", {key(KeyCode::Space), key(KeyCode::W)}}});
    CHECK(now[kGrid] == ChordPair{key(KeyCode::Space), key(KeyCode::W)});
    CHECK(now[kPlay] == ChordPair{});
    CHECK(now[kMove] == ChordPair{});
    check_no_overlap(now);
    // 2 つのうち 1 つだけ重なる: 残りは前に詰める
    now = effective_keys(kTable, {{"move", {ctrl(KeyCode::Y)}}});
    CHECK(now[kRedo] == ChordPair{ctrl_shift(KeyCode::Z)});
    // 変えた命令どうしは、表の前の方
    now = effective_keys(kTable, {{"grid", {key(KeyCode::G)}}, {"delete", {key(KeyCode::G)}}});
    CHECK(now[kDelete] == ChordPair{key(KeyCode::G)});
    CHECK(now[kGrid] == ChordPair{});
    check_no_overlap(now);
}

TEST_CASE("重なる相手: 場所が違えば重なってよい") {
    const std::vector<ChordPair> now = effective_keys(kTable, {});
    CHECK(key_conflicts(kTable, now, {kMove, {key(KeyCode::Space)}}) == Hits{kPlay});
    CHECK(key_conflicts(kTable, now, {kDeleteKey, {key(KeyCode::W)}}).empty());
    CHECK(key_conflicts(kTable, now, {kGrid, {key(KeyCode::Delete)}}) == Hits{kDelete, kDeleteKey});
    CHECK(key_conflicts(kTable, now, {kMove, {key(KeyCode::W)}}).empty());  // 自分とは重ならない
    CHECK(key_conflicts(kTable, now, {kMove, {}}).empty());
    CHECK(key_conflicts(kTable, now, {kMove, {ctrl(KeyCode::Space)}}).empty());  // Ctrl が違えば別のキー
}

TEST_CASE("変える: 初めの値に戻したら、変えた命令から消える") {
    KeyChanges changes = apply_key_request(kTable, {}, {kGrid, {key(KeyCode::G)}}, KeyConflictFix::Take);
    CHECK(changes == KeyChanges{{"grid", {key(KeyCode::G)}}});
    changes = apply_key_request(kTable, changes, {kRedo, {KeyChord{}, ctrl(KeyCode::Y)}}, KeyConflictFix::Take);
    CHECK(changes.at("redo") == ChordPair{ctrl(KeyCode::Y)});
    changes = apply_key_request(kTable, changes, {kRedo, kTable[kRedo].initial}, KeyConflictFix::Take);
    changes = apply_key_request(kTable, changes, {kGrid, {}}, KeyConflictFix::Take);
    CHECK(changes.empty());
}

TEST_CASE("相手から外す: 重なったキーだけを外し、黙って戻らない") {
    KeyChanges changes = apply_key_request(kTable, {}, {kMove, {ctrl(KeyCode::Y)}}, KeyConflictFix::Take);
    CHECK(changes == KeyChanges{{"move", {ctrl(KeyCode::Y)}}, {"redo", {ctrl_shift(KeyCode::Z)}}});
    // どこでも効く命令に付けると、場所ごとの相手の全部から外れる
    changes = apply_key_request(kTable, {}, {kGrid, {key(KeyCode::Delete)}}, KeyConflictFix::Take);
    CHECK(changes == KeyChanges{{"grid", {key(KeyCode::Delete)}}, {"delete", {}}, {"delete_key", {}}});
    // 外した後で別のキーに替えても、相手は外れたまま。相手を初めに戻すのは、相手の行で行う
    changes = apply_key_request(kTable, changes, {kGrid, {key(KeyCode::G)}}, KeyConflictFix::Take);
    CHECK(changes == KeyChanges{{"grid", {key(KeyCode::G)}}, {"delete", {}}, {"delete_key", {}}});
}

TEST_CASE("入れ替える: 手放すキーを相手に渡す") {
    const std::vector<ChordPair> now = effective_keys(kTable, {});
    const KeyRequest move_to_space{kMove, {key(KeyCode::Space)}};
    CHECK_FALSE(key_swap_blocker(kTable, now, move_to_space));
    const KeyChanges swapped = apply_key_request(kTable, {}, move_to_space, KeyConflictFix::Swap);
    CHECK(swapped == KeyChanges{{"move", {key(KeyCode::Space)}}, {"play", {key(KeyCode::W)}}});
    check_no_overlap(effective_keys(kTable, swapped));
    // もう一度入れ替えると、初めに戻る
    CHECK(apply_key_request(kTable, swapped, {kMove, {key(KeyCode::W)}}, KeyConflictFix::Swap).empty());

    // 相手が 2 つでも、場所が分かれていれば両方に渡せる
    const KeyRequest play_to_delete{kPlay, {key(KeyCode::Delete)}};
    CHECK_FALSE(key_swap_blocker(kTable, now, play_to_delete));
    const KeyChanges both = apply_key_request(kTable, {}, play_to_delete, KeyConflictFix::Swap);
    CHECK(both == KeyChanges{{"play", {key(KeyCode::Delete)}}, {"delete", {key(KeyCode::Space)}}, {"delete_key", {key(KeyCode::Space)}}});
    check_no_overlap(effective_keys(kTable, both));

    // 2 つ目を足すときは手放すキーが無い
    CHECK(key_swap_blocker(kTable, now, {kMove, {key(KeyCode::W), key(KeyCode::Space)}}) == kMove);
    CHECK(key_swap_blocker(kTable, now, {kGrid, {key(KeyCode::Space)}}) == kGrid);
    // 2 つのうち 1 つを替えるときは、替えた方だけを渡す
    const KeyChanges one = apply_key_request(kTable, {}, {kRedo, {ctrl(KeyCode::Y), key(KeyCode::W)}}, KeyConflictFix::Swap);
    CHECK(one == KeyChanges{{"redo", {ctrl(KeyCode::Y), key(KeyCode::W)}}, {"move", {ctrl_shift(KeyCode::Z)}}});
}

TEST_CASE("入れ替えられない: 渡した先で、別の命令と重なる") {
    // 一覧・視点の X と、どこでも効く Space を入れ替えると、タイムラインの X とぶつかる
    const KeyChanges changes = {{"move", {key(KeyCode::X)}}, {"delete_key", {key(KeyCode::X)}}};
    const std::vector<ChordPair> now = effective_keys(kTable, changes);
    CHECK(key_swap_blocker(kTable, now, {kMove, {key(KeyCode::Space)}}) == kDeleteKey);
}

TEST_CASE("全部を初めに戻す: 知らない命令は残す") {
    const KeyChanges changes = {{"move", {}}, {"later", {key(KeyCode::L)}}};
    CHECK(reset_key_changes(kTable, changes) == KeyChanges{{"later", {key(KeyCode::L)}}});
}

TEST_CASE("書き出しと読み込み") {
    const KeyChanges changes = {{"grid", {key(KeyCode::G)}}, {"undo", {}}, {"redo", {ctrl(KeyCode::R), ctrl_shift(KeyCode::Z)}}};
    CHECK(read_key_file(write_key_file(changes)) == changes);
    CHECK(read_key_file(write_key_file({})) == KeyChanges{});
    // エディタの設定のファイルも読める
    CHECK(read_key_file(R"({"general": {"live_update": true}, "keys": {"grid": ["G"]}})") == KeyChanges{{"grid", {key(KeyCode::G)}}});
    for (const char* bad : {"", "{", "[]", "{}", R"({"keys": 3})", R"({"general": {}})"}) {
        CAPTURE(bad);
        CHECK_FALSE(read_key_file(bad));
    }
    // 読めないキーは飛ばす。1 つも読めない命令は、変えていないことにする。3 つ目からは捨てる
    CHECK(read_key_file(R"({"keys": {"a": ["Media", "G"], "b": ["Media"], "c": "G", "d": [3, null], "e": ["A", "B", "C"]}})") ==
          KeyChanges{{"a", {key(KeyCode::G)}}, {"e", {key(KeyCode::A), key(KeyCode::B)}}});
}

TEST_CASE("文の中のキー") {
    const auto find = [](std::string_view id) -> CommandText {
        if (id == "undo") return {"元に戻す", "Ctrl+Z"};
        return {"複製", ""};
    };
    CHECK(expand_key_text("{undo} でも戻せます", find) == "Ctrl+Z でも戻せます");
    CHECK(expand_key_text("{copy} で足します", find) == "「複製」 で足します");
    CHECK(expand_key_text("複製します< ({copy})>。", find) == "複製します。");
    CHECK(expand_key_text("戻します< ({undo})>。", find) == "戻します (Ctrl+Z)。");
    CHECK(expand_key_text("a<{undo}・{copy}>b<{undo}>c", find) == "abCtrl+Zc");
    CHECK(expand_key_text("閉じない { と >", find) == "閉じない { と >");
    CHECK(expand_key_text("", find).empty());
}
