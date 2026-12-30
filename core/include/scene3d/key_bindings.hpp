#pragma once
// 3Dシーン core: ショートカットキーの割り当て (M2-70。docs/m3-ui.md の「PR 9」)
//
// 命令 (表はプラグインの editor_keymap.cpp) に付くキーの組み合わせ・重なりの判定・変え方・ファイルでの書き方。
// 画面にもキーボードにも頼らない。覚えるのは「初めから変えた命令」だけ (後の版で初めのキーを良くしたときに、変えていない人へ届くように)
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace scene3d {

namespace json {
class Value;
}

// キー。記号はキーの場所で表し、名前は英語配列の刻印 (日本語配列の「@」のキーは LeftBracket)。
// 文字と数字は、日本語配列でも英語配列でも同じ場所にある。Num… はテンキー。Oem102 は、左の Shift の隣の余分なキー (欧州の配列)
enum class KeyCode : std::uint8_t {
    None,
    Space, Tab, Backspace, Insert, Delete, Home, End, PageUp, PageDown, Left, Right, Up, Down,
    A, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    D0, D1, D2, D3, D4, D5, D6, D7, D8, D9,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12, F13, F14, F15, F16, F17, F18, F19, F20, F21, F22, F23, F24,
    Minus, Equal, LeftBracket, RightBracket, Backslash, Semicolon, Quote, Comma, Period, Slash, Backquote, Oem102,
    Num0, Num1, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9, NumDecimal, NumDivide, NumMultiply, NumSubtract, NumAdd,
};
inline constexpr int kKeyCodes = static_cast<int>(KeyCode::NumAdd) + 1;

// キーの組み合わせ (key が None なら無し)
struct KeyChord {
    KeyCode key = KeyCode::None;
    bool ctrl = false, shift = false, alt = false;
    constexpr explicit operator bool() const { return key != KeyCode::None; }
    constexpr bool operator==(const KeyChord&) const = default;
};
// ファイルでの書き方 (「Ctrl+Shift+Z」)。読めなければ nullopt
std::string chord_code(const KeyChord& chord);
std::optional<KeyChord> read_chord(std::string_view text);

// 1 つの命令に付けられるキー。空きは後ろに詰める
inline constexpr std::size_t kChordsPerCommand = 2;
using ChordPair = std::array<KeyChord, kChordsPerCommand>;
// 空きを後ろに詰め、同じ物を 1 つにする
ChordPair tidy_chords(ChordPair chords);
constexpr bool has_chord(const ChordPair& chords, const KeyChord& chord) {
    for (const KeyChord& c : chords) {
        if (c && c == chord) return true;
    }
    return false;
}

struct KeyCommand {
    std::string_view id;  // 設定のファイルで使う名前
    unsigned places = 0;  // 効く場所の印 (組み合わせ)。1 つでも同じなら、同じキーを付けられない
    ChordPair initial;
};
// 初めから変えた命令と、そのキー (全部空 = キー無し)。知らない id も入る (新しい版で足した命令。消さずに残す)
using KeyChanges = std::map<std::string, ChordPair, std::less<>>;

// 今のキー (table の順)。重なっていたら片方だけにする: 変えた命令が初めのままの命令より強く、変えた命令どうしは表の前の方が強い
// (手で書いたファイルや、新しい版で初めのキーが増えたとき。画面で変えるときは、重なりを作らない)
std::vector<ChordPair> effective_keys(std::span<const KeyCommand> table, const KeyChanges& changes);

// 命令 index のキーを wanted にしたい。table の順の今のキーが now のときに起きること
struct KeyRequest {
    std::size_t index = 0;
    ChordPair wanted;
};
// 重なる相手 (同じ場所で、wanted のどれかを使っている命令。table の順)
std::vector<std::size_t> key_conflicts(std::span<const KeyCommand> table, std::span<const ChordPair> now, const KeyRequest& request);
// 重なりの直し方: 相手から外す・相手と入れ替える (相手には、こちらが手放すキーを渡す)
enum class KeyConflictFix { Take, Swap };
// 入れ替えられるか。手放すキーが 1 つで、渡した先でほかの命令と重ならないときだけ。だめなら、重なる命令 (手放すキーが無ければ request.index)
std::optional<std::size_t> key_swap_blocker(std::span<const KeyCommand> table, std::span<const ChordPair> now, const KeyRequest& request);
// 変える。重なる相手も fix のとおりに変える (Swap は key_swap_blocker が無いときだけ)。戻り値は新しい「変えた命令」
KeyChanges apply_key_request(std::span<const KeyCommand> table, const KeyChanges& changes, const KeyRequest& request, KeyConflictFix fix);
// table にある命令を全部、初めのキーに戻す (知らない id は残す)
KeyChanges reset_key_changes(std::span<const KeyCommand> table, KeyChanges changes);

// 設定のファイルでの書き方: {"命令の id": ["Ctrl+Z", …], …}。空の並びはキー無し。読めないキーは飛ばす
json::Value write_chords(const ChordPair& chords);
KeyChanges read_key_changes(const json::Value& group);
// 書き出したファイル。読む方は、エディタの設定のファイル (settings.json) もそのまま読める。キーのファイルでなければ nullopt
std::string write_key_file(const KeyChanges& changes);
std::optional<KeyChanges> read_key_file(std::string_view text);

// 文の中の {命令の id} を、キーに置き換える。キーが無ければ「命令の名前」にする。
// <…> で囲んだ所は、中の命令のどれかにキーが無ければ、囲んだ所ごと消す (「複製します< ({item_duplicate})>」)
struct CommandText {
    std::string_view name;
    std::string_view keys;  // 無ければ空
};
std::string expand_key_text(std::string_view pattern, const std::function<CommandText(std::string_view id)>& find);

}  // namespace scene3d
