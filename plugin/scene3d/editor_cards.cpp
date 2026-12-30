// 右の設定に縦に積むカード (モディファイア・文字アニメ): 選ぶ・並べ替え・オンとオフ・削除 (M2-68。docs/code-map.md)
//
// カードの見た目は ui::begin_card。ここは、並び全体の操作だけを持つ。値は変えず、した操作 (CardEdit) を返す
#include "editor_internal.hpp"

#include <algorithm>

namespace scene3d::plugin::editor {

namespace {

std::string g_drag_reason;  // 運んでいるカードを、今の所に置けない理由。落とす先は並べ終わってから決まるので、吹き出しには次のフレームで出す

bool inside(const ui::CardBox& b, ImVec2 p) { return p.x >= b.mn.x && p.x < b.mx.x && p.y >= b.mn.y && p.y < b.mx.y; }

// 右クリックのメニュー (カードの中で呼ぶ)
void card_menu(const CardStack& stack, const StackCard& card, std::size_t i, std::size_t count, CardEdit& edit) {
    if (!ui::begin_menu("##menu")) return;
    const auto move = [&](const char* label, bool possible, std::size_t to, const char* help, const char* at_end) {
        const char* why = possible ? stack.blocked(i, to) : at_end;
        if (ui::command(label, nullptr, why ? why : help, !why)) edit = {CardEdit::What::Move, i, to};
    };
    move("上へ", i > 0, i - 1, "先に掛けます", "一番上にあります");
    move("下へ", i + 1 < count, i + 1, "後に掛けます", "一番下にあります");
    ui::menu_separator();
    if (menu_command(Command::CardDelete, card.remove_help)) edit = {CardEdit::What::Remove, i};
    ui::end_menu();
}

}  // namespace

CardEdit draw_cards(const CardStack& stack, const std::vector<StackCard>& cards) {
    CardEdit edit;
    const std::size_t count = cards.size();
    const auto index_of = [&](std::string_view id) {
        return static_cast<std::size_t>(std::find_if(cards.begin(), cards.end(), [&](const StackCard& c) { return c.id == id; }) - cards.begin());
    };
    // 運んでいるカード (無ければ count)
    const ImGuiPayload* payload = ImGui::GetDragDropPayload();
    const bool dragging = payload && payload->IsDataType(stack.drag_type);
    const std::size_t from = dragging ? index_of({static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize)}) : count;
    const std::string reason = std::exchange(g_drag_reason, {});

    // 押した所のカードを選ぶ (中の項目を押したときも)。カードの無い所なら外す
    const bool pressed = ImGui::IsWindowHovered() && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    std::string hit;
    std::vector<ui::CardBox> boxes;
    boxes.reserve(count);
    ImGui::PushID(stack.owner.c_str());
    for (std::size_t i = 0; i < count; ++i) {
        const StackCard& c = cards[i];
        ui::Card look;
        look.name = c.name.c_str();
        look.sub = c.sub.c_str();
        look.icon = c.icon;
        look.icon_color = c.icon_color;
        look.enabled = &c.enabled;
        look.eye_help = c.eye_help;
        look.selected = c.id == *stack.picked;
        look.drag_type = stack.drag_type;
        look.drag_payload = c.id;
        if (i == from && !reason.empty()) look.drag_label = c.name + "\n" + reason;
        look.reveal = stack.reveal && look.selected;
        if (look.reveal) request_frame();  // 流した後の絵は、次のフレームで出る
        // 運んでいるカードがそこまで動けないカードは薄くする
        ui::begin_disabled(from < count && i != from && stack.blocked(from, i));
        const ui::CardHead head = ui::begin_card(c.id.c_str(), look);
        if (head.menu) ui::open_menu("##menu");
        card_menu(stack, c, i, count, edit);
        if (head.open) stack.rows(i);
        boxes.push_back(ui::end_card());
        ui::end_disabled();
        if (head.toggled) edit = {CardEdit::What::Toggle, i};
        if (pressed && inside(boxes.back(), mouse)) hit = c.id;
    }
    if (pressed) *stack.picked = hit;

    // 落とす先: カードの上半分 = その前、下半分 = その後ろ。カードの間と、一番下のカードより下の空いた所にも落とせる
    if (from < count) {
        const float half = ui::px(ui::kCardGap) * 0.5f, bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
        std::optional<std::size_t> slot;  // この番号のカードの前 (count なら一番下)
        bool dropped = false;
        const auto area = [&](std::size_t i, ImVec2 mn, ImVec2 mx, bool below) {
            bool d = false;
            ImGui::PushID(static_cast<int>(i));
            const ui::DropSpot spot = ui::drop_spot("##drop", stack.drag_type, mn, mx, mx.y - mn.y, false, nullptr, &d);
            ImGui::PopID();
            if (spot == ui::DropSpot::None) return;
            slot = below ? i : i + (spot == ui::DropSpot::After ? 1u : 0u);
            dropped = d;
        };
        for (std::size_t i = 0; i < count; ++i) {
            area(i, ImVec2(boxes[i].mn.x, boxes[i].mn.y - half), ImVec2(boxes[i].mx.x, boxes[i].mx.y + half), false);
        }
        const ui::CardBox& last = boxes.back();
        if (bottom > last.mx.y + half) area(count, ImVec2(last.mn.x, last.mx.y + half), ImVec2(last.mx.x, bottom), true);
        // 自分の前と後ろは、動かないので何も出さない
        if (const std::size_t to = slot ? (*slot > from ? *slot - 1 : *slot) : from; to != from) {
            const char* why = stack.blocked(from, to);
            ui::drop_line(last.mn.x, last.mx.x, *slot == 0 ? boxes[0].mn.y - half : boxes[*slot - 1].mx.y + half, !why);
            if (why) {
                g_drag_reason = why;
                ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
            } else if (dropped) {
                edit = {CardEdit::What::Move, from, to};
            }
        }
        ui::drag_scroll(stack.drag_type);
    }
    ImGui::PopID();

    // 選んでいるカードがあり、キーボードがこの区画に向いている間だけ、カードの命令を効かせる
    const std::size_t picked = stack.locked ? count : index_of(*stack.picked);
    if (picked < count && g.place_now == place::kNone) g.place_now = place::kCards;
    if (std::exchange(g.card_delete, false) && picked < count) edit = {CardEdit::What::Remove, picked};
    if (edit.what == CardEdit::What::Remove && cards[edit.at].id == *stack.picked) stack.picked->clear();
    return edit;
}

}  // namespace scene3d::plugin::editor
