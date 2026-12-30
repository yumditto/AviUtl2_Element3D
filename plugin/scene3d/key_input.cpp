#include "key_input.hpp"

#include <algorithm>
#include <array>
#include <iterator>

#include "common.hpp"

// imgui_impl_win32.cpp にある (ヘッダには出ていない)
ImGuiKey ImGui_ImplWin32_KeyEventToImGuiKey(WPARAM wParam, LPARAM lParam);

namespace scene3d::plugin::key_input {

namespace {

constexpr int code(KeyCode k) { return static_cast<int>(k); }

// 並びが続いている所 (文字・数字・F・テンキー) は範囲で、ほかは 1 つずつ
struct Run {
    KeyCode first, last;
    ImGuiKey imgui;
};
constexpr Run kRuns[] = {
    {KeyCode::A, KeyCode::Z, ImGuiKey_A},
    {KeyCode::D0, KeyCode::D9, ImGuiKey_0},
    {KeyCode::F1, KeyCode::F24, ImGuiKey_F1},
    {KeyCode::Num0, KeyCode::Num9, ImGuiKey_Keypad0},
    {KeyCode::Space, KeyCode::Space, ImGuiKey_Space},
    {KeyCode::Tab, KeyCode::Tab, ImGuiKey_Tab},
    {KeyCode::Backspace, KeyCode::Backspace, ImGuiKey_Backspace},
    {KeyCode::Insert, KeyCode::Insert, ImGuiKey_Insert},
    {KeyCode::Delete, KeyCode::Delete, ImGuiKey_Delete},
    {KeyCode::Home, KeyCode::Home, ImGuiKey_Home},
    {KeyCode::End, KeyCode::End, ImGuiKey_End},
    {KeyCode::PageUp, KeyCode::PageUp, ImGuiKey_PageUp},
    {KeyCode::PageDown, KeyCode::PageDown, ImGuiKey_PageDown},
    {KeyCode::Left, KeyCode::Left, ImGuiKey_LeftArrow},
    {KeyCode::Right, KeyCode::Right, ImGuiKey_RightArrow},
    {KeyCode::Up, KeyCode::Up, ImGuiKey_UpArrow},
    {KeyCode::Down, KeyCode::Down, ImGuiKey_DownArrow},
    {KeyCode::Minus, KeyCode::Minus, ImGuiKey_Minus},
    {KeyCode::Equal, KeyCode::Equal, ImGuiKey_Equal},
    {KeyCode::LeftBracket, KeyCode::LeftBracket, ImGuiKey_LeftBracket},
    {KeyCode::RightBracket, KeyCode::RightBracket, ImGuiKey_RightBracket},
    {KeyCode::Backslash, KeyCode::Backslash, ImGuiKey_Backslash},
    {KeyCode::Semicolon, KeyCode::Semicolon, ImGuiKey_Semicolon},
    {KeyCode::Quote, KeyCode::Quote, ImGuiKey_Apostrophe},
    {KeyCode::Comma, KeyCode::Comma, ImGuiKey_Comma},
    {KeyCode::Period, KeyCode::Period, ImGuiKey_Period},
    {KeyCode::Slash, KeyCode::Slash, ImGuiKey_Slash},
    {KeyCode::Backquote, KeyCode::Backquote, ImGuiKey_GraveAccent},
    {KeyCode::Oem102, KeyCode::Oem102, ImGuiKey_Oem102},
    {KeyCode::NumDecimal, KeyCode::NumDecimal, ImGuiKey_KeypadDecimal},
    {KeyCode::NumDivide, KeyCode::NumDivide, ImGuiKey_KeypadDivide},
    {KeyCode::NumMultiply, KeyCode::NumMultiply, ImGuiKey_KeypadMultiply},
    {KeyCode::NumSubtract, KeyCode::NumSubtract, ImGuiKey_KeypadSubtract},
    {KeyCode::NumAdd, KeyCode::NumAdd, ImGuiKey_KeypadAdd},
};
constexpr int covered() {
    int n = 0;
    for (const Run& r : kRuns) n += code(r.last) - code(r.first) + 1;
    return n;
}
static_assert(covered() == kKeyCodes - 1, "KeyCode の全部を並べる");
static_assert(ImGuiKey_Z - ImGuiKey_A == 25 && ImGuiKey_9 - ImGuiKey_0 == 9 && ImGuiKey_F24 - ImGuiKey_F1 == 23 && ImGuiKey_Keypad9 - ImGuiKey_Keypad0 == 9);

// 記号のキー: 場所 (スキャンコード) と英語配列の刻印。ImGui は、「,」「.」だけを場所でなく文字で見分ける (vk)
struct Symbol {
    KeyCode key;
    UINT scan;
    UINT vk;
    wchar_t us;
};
constexpr Symbol kSymbols[] = {
    {KeyCode::Minus, 0x0C, 0, L'-'},        {KeyCode::Equal, 0x0D, 0, L'='},     {KeyCode::LeftBracket, 0x1A, 0, L'['},
    {KeyCode::RightBracket, 0x1B, 0, L']'}, {KeyCode::Backslash, 0x2B, 0, L'\\'}, {KeyCode::Semicolon, 0x27, 0, L';'},
    {KeyCode::Quote, 0x28, 0, L'\''},       {KeyCode::Comma, 0, VK_OEM_COMMA, L','}, {KeyCode::Period, 0, VK_OEM_PERIOD, L'.'},
    {KeyCode::Slash, 0x35, 0, L'/'},        {KeyCode::Backquote, 0x29, 0, L'`'}, {KeyCode::Oem102, 0x56, 0, L'\\'},
};

struct Layout {
    HKL id = nullptr;
    bool ready = false;
    std::array<std::string, static_cast<std::size_t>(kKeyCodes)> labels;
    std::array<wchar_t, std::size(kSymbols)> symbols{};  // kSymbols の順の、今の刻印 (分からなければ 0)
};
Layout g_layout;

void read_layout(HKL id) {
    g_layout.id = id;
    g_layout.ready = true;
    for (int k = 1; k < kKeyCodes; ++k) g_layout.labels[static_cast<std::size_t>(k)] = chord_code({static_cast<KeyCode>(k)});
    const auto label = [](KeyCode k) -> std::string& { return g_layout.labels[static_cast<std::size_t>(k)]; };
    label(KeyCode::Left) = "←";
    label(KeyCode::Right) = "→";
    label(KeyCode::Up) = "↑";
    label(KeyCode::Down) = "↓";
    for (int i = 0; i < 10; ++i) label(static_cast<KeyCode>(code(KeyCode::Num0) + i)) = "テンキー " + std::to_string(i);
    label(KeyCode::NumDecimal) = "テンキー .";
    label(KeyCode::NumDivide) = "テンキー /";
    label(KeyCode::NumMultiply) = "テンキー *";
    label(KeyCode::NumSubtract) = "テンキー -";
    label(KeyCode::NumAdd) = "テンキー +";
    for (std::size_t i = 0; i < std::size(kSymbols); ++i) {
        const Symbol& s = kSymbols[i];
        const UINT vk = s.vk ? s.vk : MapVirtualKeyExW(s.scan, MAPVK_VSC_TO_VK_EX, id);
        const auto c = static_cast<wchar_t>(MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, id) & 0x7FFFu);  // 一番上は、アクセント記号の印
        g_layout.symbols[i] = c > L' ' ? c : L'\0';
        label(s.key) = to_utf8(std::wstring(1, c > L' ' ? c : s.us));
    }
}

const Layout& layout() {
    if (!g_layout.ready) read_layout(GetKeyboardLayout(0));
    return g_layout;
}

bool held(int vk) { return (GetKeyState(vk) & 0x8000) != 0; }

}  // namespace

ImGuiKeyChord imgui_chord(const KeyChord& chord) {
    const auto run = std::find_if(std::begin(kRuns), std::end(kRuns), [&](const Run& r) { return chord.key >= r.first && chord.key <= r.last; });
    if (!chord || run == std::end(kRuns)) return ImGuiKey_None;
    ImGuiKeyChord out = run->imgui + (code(chord.key) - code(run->first));
    if (chord.ctrl) out |= ImGuiMod_Ctrl;
    if (chord.shift) out |= ImGuiMod_Shift;
    if (chord.alt) out |= ImGuiMod_Alt;
    return out;
}

KeyCode key_of_message(WPARAM wparam, LPARAM lparam) {
    if (is_ime_key(wparam)) return KeyCode::None;  // 日本語配列の「半角/全角」は、英語配列の「`」と同じ場所
    const ImGuiKey key = ImGui_ImplWin32_KeyEventToImGuiKey(wparam, lparam);
    for (const Run& r : kRuns) {
        const int at = key - r.imgui;
        if (at >= 0 && at <= code(r.last) - code(r.first)) return static_cast<KeyCode>(code(r.first) + at);
    }
    return KeyCode::None;
}

bool is_ime_key(WPARAM vk) {
    // 0xF0〜0xF5: 日本語配列の「英数」「カタカナ/ひらがな」「半角/全角」(VK_OEM_ATTN〜VK_OEM_BACKTAB)
    return (vk >= VK_KANA && vk <= VK_KANJI) || (vk >= VK_CONVERT && vk <= VK_MODECHANGE) || vk == VK_PROCESSKEY || (vk >= 0xF0 && vk <= 0xF5);
}

KeyChord held_modifiers() { return {KeyCode::None, held(VK_CONTROL), held(VK_SHIFT), held(VK_MENU)}; }

bool refresh_layout() {
    const HKL now = GetKeyboardLayout(0);
    if (g_layout.ready && g_layout.id == now) return false;
    read_layout(now);
    return true;
}

const std::string& key_label(KeyCode key) { return layout().labels[static_cast<std::size_t>(key)]; }

KeyCode engraved_key(KeyCode key) {
    const Layout& l = layout();
    const auto symbol = std::find_if(std::begin(kSymbols), std::end(kSymbols), [&](const Symbol& s) { return s.key == key; });
    if (symbol == std::end(kSymbols)) return key;
    const auto at = std::find(l.symbols.begin(), l.symbols.end(), symbol->us);
    return at == l.symbols.end() ? key : kSymbols[at - l.symbols.begin()].key;
}

}  // namespace scene3d::plugin::key_input
