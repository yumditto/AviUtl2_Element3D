#pragma once
// 文字の項目の読み書きの確認 (M2-82)
//
// 項目 (ダイアログの表) と文字の見た目・キーの行き先のつながりは、text_items.cpp の link_look に 1 行ずつ書いてある。
// 項目を足したときの書き忘れ・別の値とのつなぎ間違いを、描かずに見つける。text_items は本体の SDK の項目を使うので、
// Linux の単体テストではなく、見た目のテストの始めに確かめる
#include <string>
#include <vector>

namespace scene3d::render_test {

// 文字の項目の表を用意する (プラグインではメディアオブジェクトを登録するときに用意される)
void prepare_text_items();
// 合わない所 (無ければ空)
std::vector<std::string> check_text_items();

}  // namespace scene3d::render_test
