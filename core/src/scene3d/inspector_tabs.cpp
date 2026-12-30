#include "scene3d/inspector_tabs.hpp"

#include <algorithm>

namespace scene3d {

std::span<const ObjectTab> object_tabs(ObjectType type) {
    using enum ObjectTab;
    static constexpr ObjectTab kText[] = {Place, Material, Modifier, TextAnim, Effect};
    static constexpr ObjectTab kSolid[] = {Place, Material, Modifier};
    static constexpr ObjectTab kGroup[] = {Place, Modifier};
    static constexpr ObjectTab kLight[] = {Place, Light, Shadow};
    static constexpr ObjectTab kCamera[] = {Place, Lens, Blur};
    static constexpr ObjectTab kAir[] = {Place, Look};
    switch (type) {
        case ObjectType::Text: return kText;
        case ObjectType::Light: return kLight;
        case ObjectType::Camera: return kCamera;
        case ObjectType::Empty: return kGroup;
        case ObjectType::Volume:
        case ObjectType::Motes: return kAir;
        case ObjectType::Shape:
        case ObjectType::Model:
        case ObjectType::Extrude:
        case ObjectType::Revolve:
        case ObjectType::Sweep: break;
    }
    return kSolid;
}

ObjectTab shown_tab(ObjectType type, ObjectTab wanted) {
    const std::span<const ObjectTab> tabs = object_tabs(type);
    return std::find(tabs.begin(), tabs.end(), wanted) != tabs.end() ? wanted : tabs.front();
}

const char* object_tab_label(ObjectType type, ObjectTab tab) {
    switch (tab) {
        case ObjectTab::Place: return type == ObjectType::Light || type == ObjectType::Camera ? "配置" : "配置と形";
        case ObjectTab::Material: return "質感";
        case ObjectTab::Modifier: return "モディファイア";
        case ObjectTab::TextAnim: return "文字アニメ";
        case ObjectTab::Effect: return "効果";
        case ObjectTab::Light: return "光";
        case ObjectTab::Shadow: return "影";
        case ObjectTab::Lens: return "レンズ";
        case ObjectTab::Blur: return "ぼけ";
        case ObjectTab::Look: return "見た目";
    }
    return "";
}

ObjectTab text_group_tab(std::string_view label) {
    // 「模様1」〜 も質感。「縁取り1」〜 と、文字・形・文字の配置は「配置と形」
    if (label == "質感" || label.starts_with("模様")) return ObjectTab::Material;
    if (label == "文字のグラデーション" || label == "文字の発光" || label == "シャイン") return ObjectTab::Effect;
    return ObjectTab::Place;
}

}  // namespace scene3d
