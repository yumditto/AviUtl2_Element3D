#pragma once
// 3Dシーン core: 名前と別名で探す (M2-65)
//
// 一覧の「検索」と追加メニューで使う。ひらがなとカタカナ、全角と半角、英字の大文字と小文字は同じとみなす。
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scene3d {

// 比べる形にそろえる: カタカナ (半角も) → ひらがな、全角の英数字・記号 → 半角、大文字 → 小文字。空白・「・」・「-」・「_」は除く
std::string fold_text(std::string_view utf8);

// 探される側の名前と別名 (そろえた形で持つので、変わったときだけ作る)
struct SearchText {
    SearchText() = default;
    // words: 別名を空白で区切ったもの
    explicit SearchText(std::string_view name, std::string_view words = {});
    std::string name;
    std::vector<std::string> words;
};

// 打った文字。空白で区切ると、全部に合うものだけを探す (「エリア ライト」)
class SearchQuery {
public:
    explicit SearchQuery(std::string_view typed);
    bool empty() const { return terms_.empty(); }
    // 合い方。小さいほどよく合う (名前と同じ → 名前の始まり → 別名 → 途中)。合わなければ nullopt。
    // texts: 自分の名前、種類、分類 … の順。後のものほど弱い。null は飛ばす
    std::optional<int> match(std::initializer_list<const SearchText*> texts) const;

private:
    std::vector<std::string> terms_;
};

}  // namespace scene3d
