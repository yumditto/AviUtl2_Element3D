#include "scene3d/add_catalog.hpp"

#include <algorithm>
#include <array>
#include <utility>

#include "scene3d/light.hpp"
#include "scene3d/motes.hpp"
#include "scene3d/object_edit.hpp"
#include "scene3d/volume.hpp"

namespace scene3d {

namespace {

struct Category {
    const char* label;
    const char* words;  // 別名 (空白で区切る。カタカナ・大文字は書かなくてよい)
};
constexpr Category kCategories[kAddCategoryCount] = {
    {"図形", "ずけい shape primitive"},
    {"3Dテキスト", "文字 もじ text"},
    {"モデル", "model"},
    {"ライト", "照明 しょうめい 光 ひかり 明かり あかり light lamp"},
    {"カメラ", "camera"},
    {"煙・雲", "けむり くも volume"},
    {"浮遊物", "ふゆうぶつ 粒 つぶ motes"},
    {"グループ", "group"},
};

template <typename Enum>
constexpr int num(Enum e) { return static_cast<int>(e); }

// 表。別名は、読み・言い換え・英語
std::vector<AddItem> make_items() {
    using C = AddCategory;
    using T = ObjectType;
    std::vector<AddItem> v;
    const auto add = [&v](const char* id, C category, const char* heading, const char* name, const char* words, const char* help, T type, int kind = 0) {
        v.push_back({id, category, heading, name, help, type, kind, SearchText(name, words)});
    };

    // 図形: 立体
    const auto solid = [&](const char* id, BasicShapeKind k, const char* words, const char* help) {
        add(id, C::Shape, "立体", shape_kind_label(k), words, help, T::Shape, num(k));
    };
    solid("box", BasicShapeKind::Box, "りっぽうたい 直方体 ちょくほうたい 箱 はこ キューブ ボックス cube box", "幅・高さ・奥行きのある箱");
    solid("sphere", BasicShapeKind::Sphere, "きゅう 玉 たま 球体 きゅうたい ボール スフィア sphere ball", "球 (大きさを変えると楕円体)");
    solid("cylinder", BasicShapeKind::Cylinder, "えんちゅう 筒 つつ 柱 はしら シリンダー cylinder", "Y 軸に立つ円柱");
    solid("cone", BasicShapeKind::Cone, "えんすい コーン cone", "先が上 (-Y) の円錐");
    solid("plane", BasicShapeKind::Plane, "へいめん 床 ゆか 板 いた 壁 かべ プレーン plane floor", "両面の板");
    solid("torus", BasicShapeKind::Torus, "えんかん 輪 わ トーラス ドーナツ リング torus ring donut", "穴のあいた輪 (トーラス)");
    solid("gem", BasicShapeKind::Gem, "ほうせき ダイヤモンド ジュエル ジェム gem jewel diamond", "カットした宝石 (ブリリアント・ハートなど 10 種)");
    solid("quartz", BasicShapeKind::Quartz, "すいしょう 結晶 けっしょう 群晶 ぐんしょう クリスタル クォーツ quartz crystal",
          "六角柱の先がとがった結晶。本数を増やすと群晶 (クラスター)");

    // 図形: 線から作る形 (押し出しは「押し出し」でも見つかる)
    constexpr const char* kLines = "線から作る形";
    const auto extrude = [&](const char* id, ProfileKind k, const char* words, const char* help) {
        add(id, C::Shape, kLines, profile_kind_label(k), (std::string(words) + " 押し出し おしだし extrude").c_str(), help, T::Extrude, num(k));
    };
    extrude("extrude_rectangle", ProfileKind::Rectangle, "ちょうほうけい 四角 しかく 四角形 しかくけい rectangle square", "長方形の板。角の丸めで角丸の板");
    extrude("extrude_ellipse", ProfileKind::Ellipse, "だえん 円 えん 丸 まる 円盤 えんばん ellipse circle disc", "楕円・円の板");
    extrude("extrude_polygon", ProfileKind::Polygon, "たかくけい 三角形 さんかくけい 六角形 ろっかくけい polygon triangle hexagon",
            "正多角形の板 (頂点の数を選べる)");
    extrude("extrude_star", ProfileKind::Star, "ほし 星形 ほしがた スター star", "星の板 (角の数・内側の半径を選べる)");
    extrude("extrude_heart", ProfileKind::Heart, "heart", "ハートの板");
    extrude("extrude_path", ProfileKind::Path, "ペン ベジェ ロゴ path pen bezier logo", "自分で描いた形の板 (パスの窓で点とハンドルを描く)");
    add("revolve", C::Shape, kLines, "回転体", "かいてんたい 旋盤 せんばん ろくろ つぼ revolve lathe",
        "描いた断面 (パス) を縦の軸のまわりに回した形 (つぼ・グラス・こま・リングなど)", T::Revolve);
    add("sweep", C::Shape, kLines, "スイープ", "管 くだ パイプ チューブ リボン sweep pipe tube",
        "描いた断面 (パス) を、描いたレール (正面の線) に沿わせた形 (管・リボン・線・枠など)", T::Sweep);
    add("helix", C::Shape, kLines, "螺旋", "らせん ばね スプリング コイル helix spiral spring coil",
        "円のレールを何周も回りながら奥へ進む管 (バネの形)。スイープの「巻き数」「奥行き」で作ります", T::Sweep, 1);

    // id が「text」なのは、前からあるダイアログの文字の方 (「最近」のファイルに残っているため、変えない)
    constexpr const char* kTextWords = "文字 もじ タイトル テロップ text title";
    add("scene_text", C::Text, "", "3Dテキスト", kTextWords, "立体の文字。いくつでも追加でき、設定はエディタで変えてキーも打てます", T::Text);
    add("text", C::Text, "", "3Dテキスト (ダイアログ)", kTextWords,
        "文字の設定を本体のダイアログに出す文字 (1 つだけ)。トラックバーのスクリプトで動かすときに使います", T::Text, 1);

    add("model_file", C::Model, "", "ファイルを選ぶ", "読み込み よみこみ gltf glb obj svg import file",
        "glTF (.gltf / .glb)・OBJ・SVG を読み込みます。SVG は押し出して立体にします", T::Model);

    const auto light = [&](const char* id, LightType k, const char* words, const char* help) {
        add(id, C::Light, "", light_type_label(k), words, help, T::Light, num(k));
    };
    light("light_directional", LightType::Directional, "平行光 へいこうこう 太陽 たいよう directional sun",
          "太陽のように、シーン全体を同じ向きの平行な光で照らします (位置は関係なく、向きだけ)");
    light("light_point", LightType::Point, "点光源 てんこうげん 電球 でんきゅう point bulb", "電球のように、1 点から全方向へ照らします。離れるほど暗くなります");
    light("light_spot", LightType::Spot, "舞台照明 ぶたいしょうめい spot", "懐中電灯や舞台照明のように、円錐の形に照らします");
    light("light_area", LightType::Area, "面光源 めんこうげん ソフトボックス area softbox", "窓やソフトボックスのように、長方形か円の面から前へ柔らかく照らします");
    light("light_ambient", LightType::Ambient, "かんきょうこう アンビエント ambient",
          "場所・向きに関係なく、影の部分も同じだけ明るくします (周りの景色の映り込みは「環境」)");

    add("camera", C::Camera, "", "カメラ", "camera", "今の視点の場所・向き・画角でカメラを置き、本体に出すカメラ (描画カメラ) にします", T::Camera);

    add("smoke", C::Volume, "", volume_preset_label(VolumePreset::Smoke), "けむり 湯気 ゆげ スモーク smoke steam",
        "立ちのぼる煙。物として置き、大きさ・濃さ・流れを変えられます", T::Volume, num(VolumePreset::Smoke));
    add("cloud", C::Volume, "", volume_preset_label(VolumePreset::Cloud), "くも クラウド cloud",
        "もこもこした雲。物として置き、大きさ・濃さ・流れを変えられます", T::Volume, num(VolumePreset::Cloud));

    add("dust", C::Motes, "", motes_preset_label(MotesPreset::Dust), "塵 ちり ダスト dust",
        "ライトの光に照らされて見えるほこり。光の筋の中に置くと、当たった粒だけが光ります", T::Motes, num(MotesPreset::Dust));
    add("glow", C::Motes, "", motes_preset_label(MotesPreset::Glow), "ひかりのつぶ 蛍 ほたる キラキラ glow sparkle firefly",
        "またたきながら漂う、光る粒。ブルームや被写界深度 (玉ぼけ) と組み合わせると映えます", T::Motes, num(MotesPreset::Glow));
    add("snow", C::Motes, "", motes_preset_label(MotesPreset::Snow), "ゆき スノー snow", "揺れながら降る雪", T::Motes, num(MotesPreset::Snow));

    add("group", C::Group, "", "グループ", "フォルダ まとめる group folder null", "空のグループ (形の無い親)。一覧で中へドラッグしたものが一緒に動きます", T::Empty);
    add("boolean", C::Group, "", "くり抜き・合体", "くりぬき がったい 穴 あな ブーリアン ブール boolean subtract union",
        "空のくり抜き・合体のグループ。一覧で中へドラッグした形を、一番上の形から順に引く・足す・重ねて 1 つの形にします", T::Empty, 1);
    return v;
}

const std::vector<AddItem>& items() {
    static const std::vector<AddItem> v = make_items();
    return v;
}

// 種類の名前で探せるもの。無ければ分類だけで探す (モデル・煙と雲・浮遊物は、足した後に元の項目を見分けない)
const AddItem* item_of(const Object& o) {
    switch (o.type) {
        case ObjectType::Shape: return &add_item(o.type, num(o.shape.kind));
        case ObjectType::Extrude: return &add_item(o.type, num(o.extrude.kind));
        case ObjectType::Light: return &add_item(o.type, num(o.light.type));
        case ObjectType::Empty: return &add_item(o.type, o.boolean ? 1 : 0);
        case ObjectType::Text: return &add_item(o.type, o.id == kTextObjectId ? 1 : 0);
        case ObjectType::Revolve:
        case ObjectType::Sweep:
        case ObjectType::Camera: return &add_item(o.type);
        case ObjectType::Model:
        case ObjectType::Volume:
        case ObjectType::Motes: break;
    }
    return nullptr;
}

}  // namespace

const char* add_category_label(AddCategory category) { return kCategories[static_cast<std::size_t>(category)].label; }

const SearchText& add_category_search(AddCategory category) {
    static const auto texts = [] {
        std::array<SearchText, kAddCategoryCount> a;
        for (std::size_t i = 0; i < a.size(); ++i) a[i] = SearchText(kCategories[i].label, kCategories[i].words);
        return a;
    }();
    return texts[static_cast<std::size_t>(category)];
}

std::span<const AddItem> add_items() { return items(); }

const AddItem* find_add_item(std::string_view id) {
    const auto it = std::find_if(items().begin(), items().end(), [&](const AddItem& i) { return id == i.id; });
    return it != items().end() ? &*it : nullptr;
}

const AddItem& add_item(ObjectType type, int kind) {
    const auto it = std::find_if(items().begin(), items().end(), [&](const AddItem& i) { return i.type == type && i.kind == kind; });
    return it != items().end() ? *it : items().front();
}

std::vector<const AddItem*> search_add_items(const SearchQuery& query) {
    std::vector<std::pair<int, const AddItem*>> found;
    for (const AddItem& i : items()) {
        if (const auto rank = query.match({&i.search, &add_category_search(i.category)})) found.emplace_back(*rank, &i);
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<const AddItem*> out;
    for (const auto& [rank, item] : found) out.push_back(item);
    return out;
}

AddCategory add_category_of(const Object& o) {
    switch (o.type) {
        case ObjectType::Text: return AddCategory::Text;
        case ObjectType::Model: return AddCategory::Model;
        case ObjectType::Light: return AddCategory::Light;
        case ObjectType::Camera: return AddCategory::Camera;
        case ObjectType::Volume: return AddCategory::Volume;
        case ObjectType::Motes: return AddCategory::Motes;
        case ObjectType::Empty: return AddCategory::Group;
        case ObjectType::Shape:
        case ObjectType::Extrude:
        case ObjectType::Revolve:
        case ObjectType::Sweep: break;
    }
    return AddCategory::Shape;
}

const char* object_kind_label(const Object& o) {
    const AddItem* item = item_of(o);
    return item ? item->name : add_category_label(add_category_of(o));
}

bool object_matches(const SearchQuery& query, const Object& object, std::string_view name) {
    const SearchText own(name);
    const AddItem* item = item_of(object);
    return query.match({&own, item ? &item->search : nullptr, &add_category_search(add_category_of(object))}).has_value();
}

void remember_added(std::vector<std::string>& recent, std::string id) {
    std::erase(recent, id);
    recent.insert(recent.begin(), std::move(id));
    if (recent.size() > kRecentAddCount) recent.resize(kRecentAddCount);
}

}  // namespace scene3d
