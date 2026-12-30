// 右の設定のタブ (M2-67)
#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "doctest.h"
#include "scene3d/inspector_tabs.hpp"

using namespace scene3d;

namespace {
constexpr ObjectType kTypes[] = {ObjectType::Empty, ObjectType::Text, ObjectType::Shape, ObjectType::Light, ObjectType::Model, ObjectType::Extrude,
                                 ObjectType::Revolve, ObjectType::Sweep, ObjectType::Camera, ObjectType::Volume, ObjectType::Motes};

std::vector<std::string> labels(ObjectType type) {
    std::vector<std::string> out;
    for (const ObjectTab t : object_tabs(type)) out.push_back(object_tab_label(type, t));
    return out;
}
}  // namespace

TEST_CASE("右の設定のタブ: UI_GUIDE の表のとおり") {
    using L = std::vector<std::string>;
    CHECK(labels(ObjectType::Text) == L{"配置と形", "質感", "モディファイア", "文字アニメ", "効果"});
    for (const ObjectType t : {ObjectType::Shape, ObjectType::Extrude, ObjectType::Revolve, ObjectType::Sweep, ObjectType::Model}) {
        CHECK(labels(t) == L{"配置と形", "質感", "モディファイア"});
    }
    CHECK(labels(ObjectType::Empty) == L{"配置と形", "モディファイア"});
    CHECK(labels(ObjectType::Light) == L{"配置", "光", "影"});
    CHECK(labels(ObjectType::Camera) == L{"配置", "レンズ", "ぼけ"});
    CHECK(labels(ObjectType::Volume) == L{"配置と形", "見た目"});
    CHECK(labels(ObjectType::Motes) == L{"配置と形", "見た目"});
}

TEST_CASE("右の設定のタブ: 同じ物の中で名前が重ならない・空のタブが無い") {
    for (const ObjectType type : kTypes) {
        const std::vector<std::string> l = labels(type);
        CHECK_FALSE(l.empty());
        CHECK(std::set<std::string>(l.begin(), l.end()).size() == l.size());
        CHECK(std::find(l.begin(), l.end(), "") == l.end());
    }
}

TEST_CASE("右の設定のタブ: 選んだタブがあればそのまま、無ければ一番上") {
    CHECK(shown_tab(ObjectType::Shape, ObjectTab::Material) == ObjectTab::Material);
    CHECK(shown_tab(ObjectType::Text, ObjectTab::Modifier) == ObjectTab::Modifier);
    CHECK(shown_tab(ObjectType::Light, ObjectTab::Material) == ObjectTab::Place);
    CHECK(shown_tab(ObjectType::Empty, ObjectTab::TextAnim) == ObjectTab::Place);
    for (const ObjectType type : kTypes) {
        for (int i = 0; i < kObjectTabCount; ++i) {
            const auto tabs = object_tabs(type);
            const ObjectTab t = shown_tab(type, static_cast<ObjectTab>(i));
            CHECK(std::find(tabs.begin(), tabs.end(), t) != tabs.end());
        }
    }
}

TEST_CASE("右の設定のタブ: 3Dテキストのダイアログの項目のグループ") {
    for (const char* s : {"文字", "形", "縁取り", "縁取り1", "縁取り8", "文字の配置", "後で足した物"}) CHECK(text_group_tab(s) == ObjectTab::Place);
    for (const char* s : {"質感", "模様", "模様1", "模様4"}) CHECK(text_group_tab(s) == ObjectTab::Material);
    for (const char* s : {"文字のグラデーション", "文字の発光", "シャイン"}) CHECK(text_group_tab(s) == ObjectTab::Effect);
}
