#pragma once
// キーボード: 窓に届いたキー ⇔ core の KeyCode ⇔ ImGui のキーと、今のキーボードの刻印 (M2-70)
//
// 記号のキーは場所で見分けるので、画面に出す文字は、今のキーボードの配列から調べる (同じ場所が、英語配列は「[」、日本語配列は「@」)
#include <windows.h>

#include <string>

#include "imgui.h"
#include "scene3d/key_bindings.hpp"

namespace scene3d::plugin::key_input {

ImGuiKeyChord imgui_chord(const KeyChord& chord);
// WM_KEYDOWN・WM_SYSKEYDOWN のキー。割り当てに使えないキー (Esc・修飾キー・日本語入力のキーなど) は None
KeyCode key_of_message(WPARAM wparam, LPARAM lparam);
// 日本語入力のキー (半角/全角・変換・無変換など)
bool is_ime_key(WPARAM vk);
// 押している修飾キー (key は None)
KeyChord held_modifiers();

// キーボードの配列が前に調べたときと違えば、刻印を調べ直して true
bool refresh_layout();
// 今のキーボードの刻印 (「W」「[」「Delete」「テンキー 0」)
const std::string& key_label(KeyCode key);
// 英語配列で key の場所にある記号が、今のキーボードで刻まれているキー (日本語配列の「[」は RightBracket の場所)。無ければ key のまま
KeyCode engraved_key(KeyCode key);

}  // namespace scene3d::plugin::key_input
