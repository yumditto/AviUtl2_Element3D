#pragma once
// 3Dシーン core: シーンのデータ (設計たたき台「シーンの形式」)
//
// エディタで編集し、シーンファイル (JSON) に保存し、メディアオブジェクトが描く 1 つのシーン。
// 形・質感・効果の計算は text3d:: の部品をそのまま使うので、種類 (ベベルの形・環境・質感のプリセットなど) は
// text3d:: の enum を使う。座標は x 右・y 下・z 奥、1 単位 = 視点距離の面で 1px (3Dtext と同じ)。
//
// 中身 (質感・オブジェクト・カメラ・ライト・コントロール) にはすべて変わらない id を振る。
// アニメーションやコントロールは "<id>.<プロパティ>" で指すので、名前を変えても切れない。
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "text3d/atmosphere.hpp"
#include "text3d/bevel.hpp"
#include "text3d/border.hpp"
#include "text3d/environment.hpp"
#include "text3d/fog.hpp"
#include "text3d/gradient.hpp"
#include "text3d/layout.hpp"
#include "text3d/math.hpp"
#include "text3d/shine.hpp"
#include "text3d/side_groove.hpp"
#include "text3d/surface_pattern.hpp"
#include "text3d/text_animator.hpp"
#include "text3d/text_glow.hpp"
#include "text3d/pbr.hpp"
#include "text3d/texture_map.hpp"
#include "text3d/volume.hpp"
#include "scene3d/basic_shape.hpp"
#include "scene3d/asset_path.hpp"
#include "scene3d/profile.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/boolean.hpp"
#include "scene3d/text_style.hpp"

namespace scene3d {

using text3d::Vec3;

// シーンファイルの版。古い版は読み込み時に新しい版へ直す (scene_io.cpp)。
// 2 (S4-0): id は作り直しても使い回さない (next_id)・外部ファイルはプロジェクトからの相対 (AssetPath)・
//           ダイアログの文字 (_text) の並び・親子をシーンデータに持つ・エディタで足した文字を残す
// 3 (S4-2): ダイアログの文字は _text の項目があるときだけ描く
// 4 (S4-5): ライトはオブジェクト (type "light") にする。版 3 以前の lights[] は読み込み時にオブジェクトへ直す
// 5 (M1-1): 質感は全部の値を書く (preset は作ったときのプリセットの表示用で、値はプリセットから取らない)。
//           版 4 以前は preset の全部の値 (透過・屈折率など) から始めて書かれた値で上書きし、版 5 の値に直す
// 6 (M2-1): カメラはオブジェクト (type "camera") にする。版 5 以前の cameras[] は読み込み時にオブジェクトへ直す
//           (id・キー・コントロールの行き先はそのまま)
// 7 (M2-12): 質感を割り当てていない前面 (表) は白 (非金属)。版 6 以前は金だったので、読み込み時に金の質感を割り当てる
inline constexpr int kSceneFormat = 7;

// 質感を割り当てていない前面 (表) = 「なし」の見た目 (12/23 ゆむさん)。新しいオブジェクトはこの状態で追加する。
// ダイアログの文字の質感「なし」と、シーンの文字の初めの値 (TextStyle) も同じ
inline constexpr text3d::MaterialPreset kUnassignedLook = text3d::MaterialPreset::WhitePlastic;

// ダイアログの文字の id (いつも同じ)。シーンデータにはこの id の項目に並び・親子・表示だけを持ち、
// 文字そのもの (文字列・形・質感) はダイアログから毎回作る (compose_text_scene)
inline constexpr char kTextObjectId[] = "_text";

// 基準の解像度・フレームレート・長さ (本体のシーンに合わせて初期化する)
struct Settings {
    int width = 1920;
    int height = 1080;
    double fps = 60.0;
    double duration = 5.0;  // 秒
};

struct Transform {
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 rotation{0.0f, 0.0f, 0.0f};  // 度。X → Y → Z の順に回す
    Vec3 scale{1.0f, 1.0f, 1.0f};
    // ピボット (オブジェクトの座標)。回転・拡大縮小の中心で、position はピボットの置き場所 (S4-3)。
    // 行列 = 移動(position) × 回転 × 拡大 × 移動(-pivot)
    Vec3 pivot{0.0f, 0.0f, 0.0f};
};

// 透明の扱い (M1-1。M1-2 から描く)。不透明 / 切り抜き (opacity が alpha_cutoff 未満の所を描かない) / 半透明。
// 描く値 (text3d::PbrMaterial) と同じ型
using AlphaMode = text3d::AlphaMode;
inline constexpr int kAlphaModeCount = 3;
// 画像の貼り方 (M1-4)。UV / 平面 / 三面投影
using UvProjection = text3d::UvProjection;

// テクスチャ (M1-5)。種類 (スロット)・貼り方・式は text3d/texture_map.hpp
using TextureKind = text3d::TextureKind;
using TextureWrap = text3d::TextureWrap;
inline constexpr int kTextureKindCount = text3d::kTextureKindCount;

// スロットの名前 (シーンデータの materials[].textures のキー、キーフレームの "<質感 id>.tex.<名前>.offset")
std::string_view texture_key(TextureKind kind);
// 画面・ログに出す名前 (基本色・法線 など)
std::string_view texture_label(TextureKind kind);

// 質感の画像 1 枚。画像の値は質感の値に掛ける (法線は面の向きを傾ける)
struct TextureSlot {
    AssetPath file;       // 画像 (プロジェクトファイルからの相対)。空ならなし
    bool enabled = true;  // 有効 (false なら画像を外さずに止める)
    // 強さ (0 = 効かない、1 = 画像どおり)。法線は Material::normal_scale、AO は Material::occlusion、
    // 高さは Material::height_scale を使うので見ない
    float strength = 1.0f;
    // UV の拡大率 (2 なら 2 枚ずつ並ぶ)・ずらし (画像 1 枚 = 1、正で右・下へ)・回転 (度、正で時計回り)。TextureTransform と同じ
    float scale_x = 1.0f, scale_y = 1.0f;
    float offset_x = 0.0f, offset_y = 0.0f;
    float rotation = 0.0f;
    TextureWrap wrap = TextureWrap::Repeat;
    int channel = 0;      // 読むチャンネル (0 R, 1 G, 2 B, 3 A)。金属感・粗さ・AO・不透明度・高さ
    bool invert = false;  // 裏返す。法線 = 緑の向きが DirectX 式、粗さ = 光沢の画像、高さ = 深さの画像
    bool active() const { return enabled && !file.empty(); }
    bool operator==(const TextureSlot&) const = default;
};

// シェーダーの種類ごとの値 (M2-26。式は text3d/surface_shader.hpp)。使っていない種類の値も残す (切り替えて戻しても同じ)
using text3d::ShaderType;
struct ToonShader {
    int steps = 3;                              // 段数 (2〜8)
    float border = 0.5f;                        // 境目: 一番明るい段になる明るさ (1 = 強さ 1 の光が正面から当たった白い面)
    float softness = 0.05f;                     // 境目のぼかし (0 = くっきり、1 = なめらか)
    float highlight = 1.0f;                     // ハイライトの強さ
    Vec3 shadow_color{0.30f, 0.30f, 0.40f};     // 影の色 (リニア。基本色に掛ける)
};
struct FresnelShader {
    Vec3 color{0.25f, 0.60f, 1.0f};  // 輪郭の色 (リニア)
    float brightness = 1.0f;         // 輪郭の明るさ (色に掛ける。1 を超えるとブルームでにじむ)
    float strength = 1.0f;           // 強さ (0〜1): 輪郭の色を重ねる割合
    float power = 3.0f;              // 鋭さ: 大きいほど輪郭だけに細く出る
};
struct VelvetShader {
    Vec3 color{1.0f, 1.0f, 1.0f};  // 毛足の色 (リニア)
    float strength = 1.0f;         // 毛足の光の強さ
    float roughness = 0.4f;        // 毛足の粗さ (0 = 輪郭だけ、1 = 正面まで広がる)
};
// ここから M2-27
struct ClearcoatShader {
    Vec3 color{1.0f, 1.0f, 1.0f};  // 膜の色 (リニア。下の絵に掛かる。白 = 透明)
    float strength = 1.0f;         // 膜の強さ (0〜1)
    float roughness = 0.05f;       // 膜の粗さ (下の粗さとは別)
};
struct HairlineShader {
    float anisotropy = 0.8f;  // 映り込みを筋に直角な向きへ伸ばす強さ (0〜1)
    float angle = 0.0f;       // 筋の向き (度。0 = 横、正で時計回り。直線のときだけ)
    float streak = 0.5f;      // 筋の濃さ (0〜1)
    float size = 2.0f;        // 筋の太さ (px)
    text3d::HairlineShape shape = text3d::HairlineShape::Straight;  // 筋の形
};
struct GlitterShader {
    Vec3 color{1.0f, 1.0f, 1.0f};  // 粒の色 (リニア)
    float density = 0.3f;          // 粒の量 (0〜1)
    float size = 6.0f;             // 粒の間隔 (px)
    float strength = 1.0f;         // 粒の明るさ
    float spread = 0.5f;           // 粒の向きのばらつき (0 = 面と同じ向き、1 = ばらばら)
};
struct SubsurfaceShader {
    Vec3 color{1.0f, 0.25f, 0.12f};  // 中で散った光の色 (リニア。明るい色ほど広くにじむ)
    float strength = 1.0f;           // にじみの強さ (0〜1。0 = 標準の拡散)
    float spread = 0.5f;             // にじみの広さ (0〜1)
    float through = 0.5f;            // 裏からの光が透ける強さ
};
struct HalftoneShader {
    Vec3 color{0.05f, 0.05f, 0.10f};  // 点の色 (リニア。基本色に掛ける)
    float size = 12.0f;               // 点の間隔 (px。画面の高さを 1080 としたとき)
    float angle = 45.0f;              // 点の並ぶ向き (度)
    float border = 1.0f;              // しきい値: 点が無くなる明るさ (トゥーンの border と同じ単位)
    float highlight = 1.0f;           // ハイライトの強さ
};

// 素材としての質感 (版 5。docs/m1-material-design.md 4.1)。値はすべてここに持つ (preset は作ったときのプリセットの表示用)。
struct Material {
    std::string id;
    std::string name;
    std::optional<text3d::MaterialPreset> preset;  // どのプリセットから作ったか (表示用。値は下にすべて書く)
    // 基本
    Vec3 base_color{1.0f, 1.0f, 1.0f};  // リニア
    float opacity = 1.0f;               // 不透明度 (Opacity = Alpha。0〜1)
    float metallic = 1.0f;
    float roughness = 0.25f;
    // PBR
    float specular = 1.0f;      // スペキュラー: 非金属の F0 の倍率 (KHR_materials_specular。1 = 屈折率どおり)
    float ior = 1.5f;           // 屈折率
    float occlusion = 1.0f;     // AO の強さ (AO の画像があるとき)
    float normal_scale = 1.0f;  // 法線の強さ (法線マップがあるとき)
    float height_scale = 0.05f;  // 高さの強さ (高さの画像があるとき): 白と黒の差の深さ。画像 1 枚の大きさに対する割合 (M1-11)
    bool relief = false;         // 形も凹凸: 高さの画像の分だけ、形そのものを彫る (M2-29。relief.hpp)。false なら見え方だけ (視差)
    // 透過・屈折 (今のクリスタルの項目を残す)
    float transmission = 0.0f;  // 透過
    float refraction = 1.0f;    // 屈折の強さ (0 = 曲がらずまっすぐ透ける、1 = 屈折率どおり)
    float dispersion = 0.0f;    // 分散
    float thickness = 0.0f;     // 厚み (px。KHR_materials_volume。厚いほど中を通る光が基本色に染まる)
    float see_through = 0.0f;   // 透けて見える割合
    float iridescence = 0.0f;   // 虹色 (薄膜干渉)
    float film_thickness = 400.0f;  // 膜の厚さ (nm)
    // 発光
    Vec3 emission{0.0f, 0.0f, 0.0f};  // 発光色 (リニア。版 4 の emission と同じ意味・同じキー)
    float emission_strength = 1.0f;   // 発光の強さ (発光色に掛ける)
    float emission_edge = 0.0f;       // フレネル: 発光が輪郭ほど強くなる割合 (0 = どこも同じ、1 = 輪郭だけ。M1-8)
    // その他
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float alpha_cutoff = 0.5f;  // 切り抜きのしきい値
    bool double_sided = false;  // 両面 (true = 裏面カリングなし)
    UvProjection projection = UvProjection::Uv;  // 投影 (画像の貼り方)
    std::array<TextureSlot, kTextureKindCount> textures{};  // 画像 (TextureKind の順。M1-5)
    // シェーダーの種類 (M2-26)
    ShaderType shader = ShaderType::Standard;
    ToonShader toon;
    FresnelShader fresnel;
    VelvetShader velvet;
    ClearcoatShader clearcoat;
    HairlineShader hairline;
    GlitterShader glitter;
    SubsurfaceShader subsurface;
    HalftoneShader halftone;
    TextureSlot& texture(TextureKind k) { return textures[static_cast<std::size_t>(k)]; }
    const TextureSlot& texture(TextureKind k) const { return textures[static_cast<std::size_t>(k)]; }
};

// Shape = 基本図形 (S4-2、basic_shape.hpp)、Light = ライト (S4-5、light.hpp)、Model = 読み込んだモデル (S4-7、model.hpp)、
// Extrude = 2D の形の押し出し (S6-1、profile.hpp)、Revolve = 回転体 (S6-3、revolve.hpp)、Sweep = スイープ (S6-4、sweep.hpp)
enum class ObjectType { Empty, Text, Shape, Light, Model, Extrude, Revolve, Sweep, Camera, Volume, Motes };

// ライトの種類 (S4-5)。ポイント = 1 点から全方向、ディレクショナル = 平行な光 (向きだけ)、スポット = 円錐、
// エリア = 面 (長方形・円) から前へ、環境光 = どこにも同じだけ当たる光 (影の部分の底上げ)
enum class LightType { Directional, Point, Spot, Area, Ambient };
inline constexpr int kLightTypeCount = 5;
// 距離による減衰 (ポイント・スポット・エリア)。なし / なめらか (半径の外で減衰の距離をかけて 0 へ) /
// 逆 2 乗 (半径の外で (半径 / 距離)^2)
enum class LightFalloff { None, Smooth, InverseSquare };
inline constexpr int kLightFalloffCount = 3;
enum class AreaShape { Rectangle, Disc };

// ライトの値 (type == Light のオブジェクト)。場所はオブジェクトの位置、向きは回転 (回転 0 で +Z = 奥へ照らす)。
// 拡大率は使わない
struct LightProps {
    LightType type = LightType::Point;
    Vec3 color{1.0f, 1.0f, 1.0f};  // sRGB (人が選ぶ色。使う前にリニアへ)
    float intensity = 1.0f;        // 1 でディレクショナルの既定のキーライトと同じ明るさ
    // スポット
    float cone = 60.0f;     // コーン角 (度。円錐の開きの全体)
    float feather = 30.0f;  // フェザー (%): 縁をぼかす幅 (コーン角に対する割合)
    // エリア
    AreaShape area_shape = AreaShape::Rectangle;
    float width = 300.0f;   // 面の幅 (円なら直径)
    float height = 200.0f;  // 面の高さ (円では使わない)
    // 減衰 (ポイント・スポット・エリア)
    LightFalloff falloff = LightFalloff::InverseSquare;
    float radius = 500.0f;             // この距離までは減衰しない
    float falloff_distance = 1500.0f;  // なめらか: 半径からこの距離で 0 になる
    // 影 (S4-6。After Effects のライトの「シャドウを落とす」「シャドウの暗さ」「シャドウの拡散」と同じ項目)。環境光は影なし。
    // 読み込みで書かれていなければ影なし (前の見た目のまま)。新しく足したライトは影あり (add_light)
    bool casts_shadows = false;
    float shadow_darkness = 100.0f;  // % (0 = 影なし、100 = その光が全く届かない)
    // 光る所の半径 (px)。0 ならくっきりした影。大きいほど、物から離れた所の影がぼける (接している所はくっきり)。
    // ディレクショナルは「物から 1000 離れた所のぼけの半径」。エリアは面の大きさにこの値を足す。
    // 新しく足したライトは 0 でなく new_light_shadow_diffusion (light.hpp)
    float shadow_diffusion = 0.0f;
    // クリスタルを通った光の強さ (%)。集光模様と、影に付く色 (M2-37。docs/m2-crystal.md)。0 ならクリスタルの影もふつうの物と同じ濃さ
    float caustics = 100.0f;
    // 霧を照らす強さ (%)。光の筋の明るさ (M2-54。docs/m2-volume.md)。0 ならこのライトは霧を照らさない。物の明るさは変えない
    float fog = 100.0f;
    // 注視点を向ける (M2-3。ディレクショナル・スポット・エリア)。オンなら回転は使わず、いつも位置から target へ照らす
    // (After Effects のライトの「目標点」と同じ)。target は位置と同じ座標 (親があれば親の座標)。キーを打てる
    // ポイントライトは配光を使っているときだけ
    bool aim = false;
    Vec3 target{0.0f, 0.0f, 0.0f};
    // 配光 (IES ファイル。M2-23。light_profile.hpp)。空なら使わない。ポイント・スポットだけ
    AssetPath ies;
};

// オブジェクトの影 (S4-6。Element 3D の物ごとの「影を落とす・受ける」と Matte Shadow)。ライトでないオブジェクトだけが使う
struct ShadowFlags {
    bool cast = true;      // ライトの影を落とす
    bool receive = true;   // ほかのオブジェクトの影を受ける
    bool only = false;     // 影だけ: 自分は見えず、受けた影だけを出す (影だけの床。背景に影を落とす)
};

// 読み込んだモデルの値 (type == Model。S4-7)。形はファイル (glTF / OBJ / SVG) から作る
// 追加した質感スロット (M1-7)。ファイルの質感のほかに、メッシュへ割り当てるための枠
struct ModelSlot {
    std::string id;        // オブジェクトの中で一意 ("s1" など)
    std::string material;  // シーンの質感の id。空なら質感 1 と同じ
    bool operator==(const ModelSlot&) const = default;
};
// メッシュの割り当て (M1-7): メッシュ mesh (ModelFile::meshes の名前) を、追加した質感スロット slot で描く。
// 書いていないメッシュは、ファイルの質感の順のまま (ModelProps::materials)
struct ModelMeshSlot {
    std::string mesh;
    std::string slot;
    bool operator==(const ModelMeshSlot&) const = default;
};
struct ModelProps {
    AssetPath file;  // プロジェクトファイルからの相対 (S4-0 の外部パス)
    // 大きさを合わせる: 一番長い辺を size にし、形の中心を原点に置く (ファイルの単位に関係なく同じ大きさで出る)。
    // 合わせないときは、ファイルの 1 単位 = units (シーンの単位) で、ファイルの原点をそのまま使う (別々に書き出した部品の位置関係を保つ)
    bool fit = true;
    float size = 400.0f;
    float units = 100.0f;
    bool double_sided = false;  // 全部の面を裏からも見えるようにする (glTF の doubleSided の質感は、これに関係なく両面)
    float depth = 40.0f;        // SVG の奥行き (ベベルは Object::bevel)
    // 質感: ファイルの質感の順 (SVG は色の順) → シーンの質感の id。空・無い id は既定の質感
    std::vector<std::string> materials;
    // 追加した質感スロットと、それを使うメッシュ (M1-7)。質感の番号は materials の後ろに続ける (model_slot_material)
    std::vector<ModelSlot> slots;
    std::vector<ModelMeshSlot> meshes;
    std::size_t slot_count() const { return materials.size() + slots.size(); }
};

// 押し出しの値 (type == Extrude。S6-1)。2D の形 (profile.hpp) を奥行きだけ押し出す。
// ベベル・縁取り・面ごとの質感は文字と同じ項目 (Object::bevel・borders・border_join・materials) を使う
struct ExtrudeProps {
    ProfileKind kind = ProfileKind::Star;
    Vec3 size{240.0f, 240.0f, 40.0f};  // 幅・高さ・奥行き (多角形・星の幅・高さは外接円)
    int sides = 5;          // 多角形の辺の数・星の角の数
    float inner = 45.0f;    // 星の内側の半径 (%)
    float corner = 0.0f;    // 角の丸め (半径)
    float frame = 0.0f;     // 枠の太さ。0 なら中まで塗る
    // パス (kind == Path。S6-2)。エディタで描いた輪郭 (px、原点もそのまま)。幅・高さ (size.x・size.y) は使わない
    ProfilePath path;
};
// 2D の形の値 (幅・高さは size.x・size.y)
ProfileParams profile_params(const ExtrudeProps& e);

// 回転体の値 (type == Revolve。S6-3)。パスを断面にして Y 軸 (パスの x = 0) のまわりに回す (revolve.hpp)。
// パスは描いた px のまま (大きさは拡大率で変える)。開いた輪郭も使える (厚みの無い両面の面)。
// 質感: 表 = materials.front、裏 (開いた輪郭の裏側) = materials.back、切り口 = materials.side (空なら表と同じ)
struct RevolveProps {
    ProfilePath path;
    float angle = 360.0f;  // 回す角度 (度、0〜360)
    int segments = 64;     // 一周の分割
};

// スイープの値 (type == Sweep。S6-4)。断面のパスをレールのパス (正面の平面 = XY に描いた線) に沿わせた形 (sweep.hpp)。
// パスはどちらも描いた px のまま。断面の原点がレールの上の点、断面の x = レールの進む向きの右、断面の y (下) = 奥。
// 質感: 表 = materials.front、裏 (開いた断面の裏側) = materials.back、切り口 (両端のふた) = materials.side (空なら表と同じ)
struct SweepProps {
    ProfilePath section;
    ProfilePath rail;
    float start = 0.0f;    // 作る範囲の始め (レールの長さの %)
    float end = 100.0f;    // 作る範囲の終わり (%)
    float twist = 0.0f;    // レールの始めから終わりまでに断面を回す角度 (度)
    float scale = 100.0f;  // レールの終わりの断面の大きさ (%。始めは 100 で、その間は長さに比例)
    // 断面の種類 (M2-7)。円なら section は使わず、半径 radius の円 (原点が中心)
    SweepSectionKind section_kind = SweepSectionKind::Path;
    float radius = 24.0f;
    bool round_ends = false;  // 端を丸める (レールの端の切り口を、断面を縮めながら閉じた丸い頭にする。円なら半球)
    // 奥行き (Z) と巻き数 (12/22 螺旋)。depth: レールを 1 周 (開いた線は端から端まで) 進む間に奥 (+z) へ進む量 (px)。
    // turns: 閉じたレールを何周するか (1〜。開いた線では使わない)。円のレール + 巻き数 + 奥行き = 螺旋 (バネ)
    float depth = 0.0f;
    float turns = 1.0f;
    // 巻く半径 (M2-16。閉じたレールだけ)。coil_start・coil_end: 巻き始め・巻き終わりのレールの大きさ (%。レールの中心から。
    // 100 = 描いたまま、0 = 中心まで)。*_range: 描いた大きさとの間で変わる長さ (巻いた全体の %)。
    // scale (終わりの大きさ) は断面の大きさなので別の値
    float coil_start = 100.0f;
    float coil_end = 100.0f;
    float coil_start_range = 50.0f;
    float coil_end_range = 50.0f;
};

struct TextShape {
    std::string string;  // UTF-8。制御文字を含む
    std::string font;    // フォント名 (UTF-8)
    float size = 200.0f;
    float depth = 40.0f;
    float letter_spacing = 0.0f;
    float line_spacing = 0.0f;
    text3d::Align align = text3d::Align::Center;
    // シーンの文字だけ (M2-80): 時間で切り替える文字列。string が 0 番、strings[i] が i + 1 番で、出すのは string_index 番。
    // 番号のキー (<id>.text.string) は「止める」だけ。選んだ文字列を string に入れるのは compose_scene_texts (描く写しだけ)
    std::vector<std::string> strings;
    float string_index = 0.0f;
    // 並べた場所からずらす量 (px。M2-83)。1文字ずつに分けた文字が、元の文字列の中にあった所に出るように
    text3d::Vec3 offset;
};

// 文字ごとのカーニング (M2-10。kerning.hpp)。x はこの文字から行の終わりまでをずらし (AE のカーニング)、
// y はこの文字だけを上下にずらす (ベースラインシフト)。単位 px、y は下が +
struct LetterKern {
    std::string id;  // オブジェクトの中で一意 ("k1"〜。使い回さない)。キーの target は <オブジェクト>.kern.<id>
    int index = 0;   // 制御文字を除いた文字列での位置
    float x = 0.0f;
    float y = 0.0f;
};
struct Kerning {
    // 番号を付けたときの文字列 (制御文字を除く、UTF-8)。今の文字列と違えば、変わった所より後ろの番号をずらして合わせる
    std::string text;
    std::vector<LetterKern> letters;
    bool empty() const { return letters.empty(); }
};

// 文字分解 (M2-84。text_pieces.hpp)。つながっていない部分 (パーツ) ごとに、文字アニメで動かす。文字のオブジェクトは 1 つのまま。
// カーニングと同じく、ダイアログの文字もシーンデータに持つ
struct LetterGroups {
    int index = 0;            // 制御文字を除いた文字列での位置
    std::vector<int> groups;  // 手で直したまとめ方: 元のパーツ (上から) → 組の番号。数が今の字形と違えば使わない (自動に戻る)
};
struct TextPieces {
    bool enabled = false;
    text3d::PieceOrder order = text3d::PieceOrder::Left;  // 文字の中の順番
    bool restart = false;         // 数え方: 1文字ごとに始めから (オフなら文字列を通して)
    bool letter_pivot = false;    // 回転と拡大の中心: 文字の中心 (オフならパーツの中心)
    bool letter_borders = false;  // 縁取り: 文字ごとに 1 つ (オフならパーツごと)
    float merge = 0.0f;           // 近いパーツをまとめる: 文字の大きさに対するすき間 (%、0〜kMaxPieceMerge)
    std::string text;             // letters の番号を付けたときの文字列 (Kerning::text と同じ)
    std::vector<LetterGroups> letters;
};
inline constexpr float kMaxPieceMerge = 50.0f;

struct Bevel {
    text3d::BevelProfile profile = text3d::BevelProfile::Round;
    text3d::BevelSides sides = text3d::BevelSides::Front;
    float width = 0.0f;
    float depth = 0.0f;
    int segments = 0;  // 0 = 自動
    // 本番の形の精度 (自動の段数と、文字の曲線を折れ線にする細かさ)。粗い形では使わない
    text3d::BevelQuality quality = text3d::BevelQuality::High;
    text3d::BevelNotch notch = text3d::BevelNotch::Round;  // くびれ (深く凹んだ角): 円弧 / 角。縁取りのベベルも同じ
};

struct Border {
    float width = 0.0f;
    float step_back = 2.0f;  // 奥ずらし: 内側の前面からこの縁の前面までの距離
    float thickness = 0.0f;  // 厚み。0 なら文字の奥行きと同じ
    float bevel = 0.0f;      // 縁のベベルの幅と深さ。0 ならなし
    text3d::BevelProfile bevel_profile = text3d::BevelProfile::Round;
    std::string material;  // 質感の id。空なら文字と同じ
    // 側面の段 (厚みの分割を底まで切った帯を外へ出す・内へ下げる)。文字だけが使う。描くときに見た目から決める (JSON には書かない)
    text3d::SideStepParams steps;
    BorderStyle style;  // 形以外の見た目 (M2-80)。シーンの文字だけが使う
};

// 面ごとの質感の id。空なら front と同じ (front も空なら既定の質感)
struct FaceMaterialIds {
    std::string front;
    std::string bevel;
    std::string side;
    std::string back;
};

// エディタの文字アニメ 1 つ分を、その時間で決めたもの (重ね掛けの 1 段)
struct TextAnimLayer {
    bool delay = false;  // false: 登場・退場 (params と progress)、true: ディレイ (by_rank)
    bool arc = false;    // 弧に並べる (arc_params。delay より優先)
    text3d::ArcParams arc_params;
    bool range = false;  // 範囲 (range_params。delay より優先)
    text3d::RangeSelector range_params;
    text3d::TextAnimParams params;
    float progress = 1.0f;
    text3d::DelayAnimParams delay_params;
    // ディレイ: 順番 rank の単位の変形 (その単位の時刻の値)。足りない順番は変形なし
    std::vector<text3d::AnimTransform> by_rank;
    // 空でなければ、by_rank は全部の順番ではなく、この順番 (小さい順) のものだけ (文字列から分けた文字。M2-83)
    std::vector<int> only_ranks;
};

// 文字アニメ (text3d の text_animator)。毎フレーム決める (シーンの JSON には書かない)
struct TextAnimation {
    bool enabled = false;  // ダイアログの文字アニメを使う (形: 単位が「全体」以外なら縁取りを文字ごとに作る)
    bool active = false;   // この時間に動かす (enabled で、時間が 0 でない)
    text3d::TextAnimParams params;
    float progress = 1.0f;  // 全体の進み具合 0〜1 (params.direction の向き)
    // エディタの文字アニメ (シーンの text_animators を、その時間で決めたもの)。ダイアログのものの後に上から順にかける
    std::vector<TextAnimLayer> layers;
    std::shared_ptr<const text3d::PieceTable> pieces;  // 文字分解を使う段があるとき、文字の分け方 (apply_text_animators が入れる)
};

// 縁取りを文字ごとに作るか (どれかの文字アニメの単位が「全体」以外)
bool text_anim_per_glyph(const TextAnimation& a);

// 動き終わり (登場の最後・退場の前) や動かさないときは元の形のまま描ける
bool text_anim_at_rest(const TextAnimation& a);

// 文字の質感の効果 (text3d の部品の値をそのまま持つ)。描くときに、ダイアログの文字の項目か TextStyle から作る (make_text_effects)。
// シーンの JSON には書かない
struct TextEffects {
    text3d::ColorGradient gradient;  // 文字のグラデーション
    std::array<text3d::ColorGradient, text3d::kEffectBorderLayers> border_gradients{};  // 縁取り 1〜4 のグラデーション
    std::array<float, text3d::kEffectBorderLayers> border_glow{};  // 縁取りの発光 (グラデーションの色で光らせる)
    text3d::TextGlowParams glow;     // 文字本体の発光
    // 側面の溝 (縁取りの厚みの分割)。[縁の番号 (0 = 文字, 1〜4 = 縁取り)]。底まで切った溝の底は inlays の質感
    std::array<text3d::SideGrooveParams, text3d::kEffectBorderLayers + 1> grooves{};
    std::array<text3d::SideGrooveInlay, text3d::kEffectBorderLayers + 1> inlays{};
    text3d::ShineParams shine;           // シャイン (strength 0 ならなし)。position はその時間の位置
    text3d::SurfacePatterns patterns{};  // 傷や模様 (type None ならなし)
    TextAnimation anim;                  // 文字アニメ (文字ごとに動かす)
};

// ピントを合わせる相手 (M2-25b)
enum class FocusTarget {
    None,      // なし (ピント送りの送り先だけ)
    LookAt,    // 注視点
    Distance,  // 視点からの距離
    Object,    // オブジェクト (ピボットの場所。動けば追いかける)
};
inline constexpr int kFocusTargetCount = 4;

// ぼけの大きさの決め方 (M2-25b)
enum class BlurMode {
    Amount,  // 一番ぼけた所の半径 (px) と、そこまでの奥行き (M2-25b より前からの決め方)
    Lens,    // 絞り (F 値) と焦点距離から、レンズと同じ式で決める
};
inline constexpr int kBlurModeCount = 2;

// 絞りの穴の形 = ぼけた光の形 (M2-25c)
enum class ApertureShape { Circle, Polygon };
inline constexpr int kApertureShapeCount = 2;
inline constexpr int kMinBlades = 3, kMaxBlades = 12;

// 被写界深度 (docs/m2-dof.md)。ピント (どこが合うか)・ぼけの大きさ (外れた所がどれだけ広がるか)・ぼけの形を別々に持つ。
// 初めの値は、項目の無い古いシーンデータと同じ意味 (新しく足すカメラの初めの値は new_camera_dof)
struct DofProps {
    bool dof = true;  // 被写界深度を使う
    // ピント
    FocusTarget focus_target = FocusTarget::Distance;
    float focus = 0.0f;          // Distance: ピントの距離 (視点から)。0 以下なら注視点までの距離
    std::string focus_object;    // Object: オブジェクトの id。無ければ注視点
    float focus_offset = 0.0f;   // ピントを合わせた所からの奥行きのずれ (正 = 奥)
    float focus_range = 20.0f;   // ピントが合っている奥行きの幅。この中はぼけない
    // ピント送り: 送り先と、送った割合 (%)。0 なら上の相手、100 なら送り先に合う
    FocusTarget pull_target = FocusTarget::None;
    float pull_focus = 1000.0f;  // 送り先が Distance のときの距離
    std::string pull_object;     // 送り先が Object のときの id
    float pull = 0.0f;
    // ぼけの大きさ
    BlurMode blur_mode = BlurMode::Amount;
    float aperture = 0.0f;         // Amount: ぼけの強さ = 一番ぼけた所の半径 (出力の px、〜200)。0 ならぼけない
    float focus_falloff = 200.0f;  // Amount: ピントの幅の端から、ぼけきるまでの奥行き。0 なら幅の外はすぐぼける
    float f_stop = 2.8f;           // Lens: 絞り (F 値)。小さいほどぼける
    float blur_max = 100.0f;       // Lens: ぼけの半径の上限 (出力の px、〜200)
    float blur_near = 100.0f;      // ピントより手前のぼけの大きさ (%)。100 = そのまま
    // ぼけの形 (M2-25c)。text3d の DofShape の値
    ApertureShape aperture_shape = ApertureShape::Circle;
    int blades = 6;                // Polygon: 羽根の枚数 (3〜12)
    float blade_rotation = 0.0f;   // Polygon: 羽根の回転 (度、時計回り)
    float blade_round = 0.0f;      // Polygon: 羽根の丸み (%)。0 = まっすぐな辺、100 = 円
    float bokeh_aspect = 1.0f;     // 縦横比 (幅 ÷ 高さ)。1 より大きければ横長
    float bokeh_rim = 0.0f;        // 縁の明るさ (%、-100〜100)
};
// 新しく足すカメラの初めの値: オフ・注視点・レンズ
DofProps new_camera_dof();

// 煙・雲 (type == Volume のオブジェクト。M2-55。docs/m2-volume.md)。場所・向き・大きさはオブジェクトの位置・回転・拡大率。割合は %
struct VolumeProps {
    text3d::VolumeShape shape = text3d::VolumeShape::Sphere;  // 範囲の形
    Vec3 size{800.0f, 400.0f, 500.0f};                        // 範囲の大きさ (px)
    Vec3 color{1.0f, 1.0f, 1.0f};                             // sRGB
    float density = 90.0f;                                    // 一番濃い所を 100 px 進む間に隠れる割合
    float edge = 80.0f;                                       // 縁のぼかし
    // ムラ
    float noise = 80.0f;
    float noise_size = 170.0f;  // 一番大きいムラの大きさ (px)
    int detail = 5;             // 重ねる段の数 (1〜text3d::kVolumeMaxDetail)
    float puff = 100.0f;        // もこもこ (0 = 筋のような煙、100 = 丸い塊の集まり)
    Vec3 noise_speed;           // 流れる速さ (px/秒。物の向き)
    float noise_change = 10.0f;  // 形が変わる速さ (度/秒。360 度で元の形に戻る)
    // 光
    float light = 100.0f;      // ライトの光を散らす強さ
    float anisotropy = 30.0f;  // 散らす向きの偏り (-95〜95)
    float ambient = 100.0f;    // 周りの光 (環境と環境光) を散らす強さ
    float shadow = 100.0f;     // 自分の影の濃さ
    Vec3 glow_color{1.0f, 0.45f, 0.12f};  // sRGB
    float glow = 0.0f;                    // 光らせる強さ
    // 模様が流れた量 (px) と、変わった量 (度)。evaluate が入れる (保存しない)
    Vec3 noise_moved;
    float noise_turned = 0.0f;
};

// 空気中の浮遊物 (type == Motes のオブジェクト。M2-56。docs/m2-volume.md)。場所・向き・大きさはオブジェクトの位置・回転・拡大率。割合は %
struct MotesProps {
    text3d::VolumeShape shape = text3d::VolumeShape::Box;  // 範囲の形
    Vec3 size{1600.0f, 900.0f, 1200.0f};                   // 範囲の大きさ (px)
    float edge = 20.0f;                                    // 縁のぼかし
    // 粒
    float count = 2000.0f;      // 数 (四捨五入)
    int seed = 1;
    float mote_size = 3.0f;     // 直径 (px)
    float size_random = 70.0f;  // 大きさのばらつき (100 = 0〜2 倍)
    Vec3 color{1.0f, 0.96f, 0.9f};  // sRGB
    float opacity = 20.0f;
    float soft = 60.0f;         // 粒のぼかし
    // 動き
    Vec3 flow{8.0f, -5.0f, 0.0f};  // 流れる速さ (px/秒。物の向き)
    float flow_random = 100.0f;    // 流れのばらつき (100 = 0〜2 倍)
    float sway = 30.0f;            // ゆらぎの幅 (px)
    float sway_speed = 40.0f;      // ゆらぎの速さ (度/秒。およそ 360 度で 1 往復)
    float twinkle = 40.0f;         // またたき
    float twinkle_speed = 90.0f;   // またたきの速さ (度/秒)
    // 光
    float light = 1000.0f;     // ライトの光を散らす強さ
    float anisotropy = 40.0f;  // 散らす向きの偏り (-95〜95)
    float ambient = 100.0f;    // 周りの光 (環境と環境光) を散らす強さ
    Vec3 glow_color{1.0f, 0.75f, 0.4f};  // sRGB
    float glow = 0.0f;                   // 光らせる強さ
    // 流れた量 (px) と、ゆらぎ・またたきが進んだ量 (度)。evaluate が入れる (保存しない)
    Vec3 flow_moved;
    float sway_turned = 0.0f;
    float twinkle_turned = 0.0f;
};

// カメラの値 (type == Camera のオブジェクト。M2-1)。位置はオブジェクトの位置
struct CameraProps : DofProps {
    Vec3 target{0.0f, 0.0f, 0.0f};  // 注視点 (位置と同じ座標)
    // 注視点を向く (M2-1c)。オフなら向きはオブジェクトの回転 (ライトと同じ: 回転 0 で奥 +Z を見る)。
    // オフのときも注視点までの距離は使う (ピントの距離が 0 のときの距離)
    bool aim = true;
    float fov = 40.0f;              // 縦の画角 (度)
    float roll = 0.0f;              // 傾き (度)。視線まわりに回す。正で画面の絵が時計回りに回る
};

struct Object {
    std::string id;
    std::string name;
    ObjectType type = ObjectType::Empty;
    std::string parent;  // 親のオブジェクトの id。空なら親なし
    bool visible = true;
    bool locked = false;  // エディタで変えられないようにする (一覧のロック。描き方は変わらない)
    Transform transform;
    // type == Text のときだけ使う
    TextShape text;
    Kerning kerning;  // 文字ごとのカーニング (M2-10)。ダイアログの文字もシーンデータに持つ
    TextPieces pieces;  // 文字分解 (M2-84)。ダイアログの文字もシーンデータに持つ
    Bevel bevel;
    std::vector<Border> borders;  // 内側から順
    text3d::BorderJoin border_join = text3d::BorderJoin::Round;
    FaceMaterialIds materials;  // 図形は front だけを使う (全部の面が同じ質感)
    TextEffects effects;
    TextStyle style;  // 形以外の見た目 (M2-80)。シーンの文字だけが使う (ダイアログの文字 _text の値はダイアログにある)
    // 文字列から分けた文字・押し出し (M2-83、text_split.hpp) が覚えておく、元の文字列での場所。効果・画像・文字アニメの範囲に使う。
    // part_own なら使わない (自分の範囲にする。値は残す)
    std::optional<text3d::TextPart> part;
    bool part_own = false;
    // type == Shape のときだけ使う
    BasicShape shape;
    // type == Light のときだけ使う
    LightProps light;
    // type == Model のときだけ使う (SVG のベベルは上の bevel)
    ModelProps model;
    // type == Extrude のときだけ使う (ベベル・縁取り・面ごとの質感は文字と同じ項目)
    ExtrudeProps extrude;
    // type == Revolve のときだけ使う (S6-3)
    RevolveProps revolve;
    // type == Sweep のときだけ使う (S6-4)
    SweepProps sweep;
    // type == Camera のときだけ使う (M2-1)。場所はオブジェクトの位置 (transform.position)、注視点は位置と同じ座標
    // (親があれば親の座標)。回転・拡大率は使わない (いつも注視点を向く)
    CameraProps camera;
    // type == Volume のときだけ使う (煙・雲。M2-55)
    VolumeProps volume;
    // type == Motes のときだけ使う (空気中の浮遊物。M2-56)
    MotesProps motes;
    // ライトの影 (ライトでないもの。S4-6)
    ShadowFlags shadow;
    // 変形 (形のあるもの。S6-5、deform.hpp)。上から順に掛ける (kMaxDeformers まで)。ダイアログの文字もシーンデータに持つ
    std::vector<Deformer> deforms;
    // くり抜き・合体 (S6-6、boolean.hpp)。グループ (Empty) のとき: 中の形 (直接の子) を組み合わせる。
    // 一覧の順で 1 つめが元、2 つめからは boolean_op で前までの形と組み合わせる
    bool boolean = false;
    // くり抜き・合体のグループの中の形: 前までの形との組み合わせ方 (1 つめ = 元では使わない)
    BooleanOp boolean_op = BooleanOp::Subtract;
    // 出す範囲 (M2-5。AE のレイヤーのイン・アウト。シーン時間の秒)。time_in 以上 time_out より前だけ出す。
    // time_out が負なら終わりなし。範囲の外は「表示」がオフと同じ (子も出ない・ライトは照らさない・カメラは使わない)
    float time_in = 0.0f;
    float time_out = -1.0f;
    // evaluate がその時間で決める (範囲の中か)。保存しない
    bool in_range = true;
    // ソロ表示で隠す形・ライト (M2-73、solo.hpp)。エディタの視点で描くための写しにだけ付け、保存しない。
    // 「描く・当たる」(is_shown) だけが見る。子には伝わらず、くり抜きの相手・散布の表面・注視点などの計算ではそのまま使う
    bool solo_hidden = false;
};

// 範囲に使う、元の文字列での場所。分けた文字でないか、自分の範囲にしてあれば null
inline const text3d::TextPart* whole_part(const Object& o) { return o.part && !o.part_own ? &*o.part : nullptr; }

// 同じ時間とみなす幅 (秒)。フレーム番号から計算した時間の、丸めの誤差の分。値が一瞬で切り替わる所 (出す範囲の端・
// 「止める」のキー) で使い、切り替わりが 1 フレーム遅れないようにする
inline constexpr double kSameTime = 1e-6;
// edge のまわりで同じ時間とみなす幅。edge が float で持つ時間 (出す範囲・文字アニメの始まり) のとき、値が大きいほど
// 丸めの誤差も大きい (32 秒を超えると kSameTime より大きくなる) ので、その分 (値の 2^-24) を足す
inline double same_time_width(double edge) { return kSameTime + (edge < 0.0 ? -edge : edge) * 6.0e-8; }
// time が edge に着いたか (edge ちょうどのフレームから true)
inline bool time_reached(double time, double edge) { return time >= edge - same_time_width(edge); }

// 出す範囲の中か (time_in <= time < time_out)
bool object_in_range(const Object& object, double time);

// ワールドの値にしたカメラ (描く・視点に使う)。シーンのカメラはオブジェクト (type == Camera。M2-1) で、
// active_camera() がそれをワールドの値にして返す。エディットカメラ (エディタの作業用の視点) もこの形
struct Camera : DofProps {
    std::string id;
    std::string name;
    Vec3 position{0.0f, 0.0f, -1000.0f};
    Vec3 target{0.0f, 0.0f, 0.0f};
    float fov = 40.0f;        // 縦の画角 (度)
    float roll = 0.0f;        // 傾き (度)。視線まわりに回す。正で画面の絵が時計回りに回る
    // 視点からピントが合う所までの奥行き。world_camera がピントの相手・ピント送りから決める。0 なら決めていない (注視点か focus)
    float focus_depth = 0.0f;
};

// 環境を背景に描く (M2-20)。値は割合 (1 = 100%)
struct EnvironmentBackground {
    bool show = false;
    float blur = 0.0f;        // 0 = くっきり、1 = 一番ぼかす (粗さ 1 の映り込みと同じぼけ)
    float brightness = 1.0f;  // 環境の明るさに掛ける (映り込み・光は変えない)
    float opacity = 1.0f;
    friend bool operator==(const EnvironmentBackground&, const EnvironmentBackground&) = default;
};

// 大気 (M2-22)。環境が「大気」のときだけ使う。太陽の方位は環境の「回転」
struct EnvironmentAtmosphere {
    text3d::Atmosphere sky;      // 太陽の高さ・大きさ、空気の濃さなど。ground だけは sRGB の値で持つ (ライトの色と同じ)
    bool sun_light = true;       // 太陽で物を照らす (ディレクショナルライトと同じ光を足す)
    float sun_intensity = 1.0f;  // その強さ (倍率。1 = 空の明るさと釣り合う強さ)
    bool sun_shadows = true;     // その影
    EnvironmentAtmosphere() { sky.ground = {0.44f, 0.40f, 0.35f}; }
    friend bool operator==(const EnvironmentAtmosphere&, const EnvironmentAtmosphere&) = default;
};

// 環境光 (環境マップ)。file が空でなければ画像 (プロジェクトファイルからの相対パス)、空なら preset
struct Environment {
    text3d::EnvPreset preset = text3d::EnvPreset::Studio;
    AssetPath file;
    int resolution = 1024;  // 画像の横の細かさ (1024 / 2048 / 4096。M1-5b)。用意された景色は 1024
    float intensity = 1.0f;
    float rotation = 0.0f;  // 度
    text3d::EnvAdjust adjust;  // 詳しい調節 (M2-21)。tint だけは sRGB の値で持つ (ライトの色と同じ)
    EnvironmentBackground background;
    EnvironmentAtmosphere atmosphere;
    // 景色が大気か (画像を選んでいれば画像が先)
    bool uses_atmosphere() const { return file.empty() && preset == text3d::EnvPreset::Atmosphere; }
    // 空を作る値 (地面の色をリニアにしたもの)
    text3d::Atmosphere sky() const;
    friend bool operator==(const Environment&, const Environment&) = default;
};

// 霧と光の筋 (M2-54。docs/m2-volume.md)。シーン全体に 1 つ。割合は %
struct Fog {
    bool enabled = false;
    Vec3 color{1.0f, 1.0f, 1.0f};  // sRGB
    float density = 30.0f;         // 1000 px 先の物が霧に隠れる割合
    float start = 0.0f;            // 視点からこの距離までは霧なし (px)
    float range = 5000.0f;         // 霧のある一番遠い距離 (px)
    float height_base = 0.0f;      // この高さ (Y) より上ほど薄くする
    float height_fade = 0.0f;      // ほとんど無くなるまでの高さ (px)。0 ならどの高さも同じ
    // ムラ
    float noise = 0.0f;
    float noise_size = 400.0f;              // 模様の大きさ (px)
    Vec3 noise_speed{40.0f, 0.0f, 0.0f};    // 流れる速さ (px/秒)
    float noise_change = 20.0f;             // 形が変わる速さ (度/秒。360 度で元の形に戻る)
    // 光
    float light = 100.0f;       // ライトの光を散らす強さ (光の筋の明るさ)
    float anisotropy = 30.0f;   // 散らす向きの偏り。大きいほど、光源の方を見たときに明るい (-95〜95)
    float ambient = 100.0f;     // 周りの光 (環境と環境光) を散らす強さ
    float glow = 0.0f;          // 光らせる強さ (ライトがなくても「色」で見える)
    // 模様が流れた量 (px) と、変わった量 (度)。速さを時間で足した値で、evaluate が入れる (保存しない)
    Vec3 noise_moved;
    float noise_turned = 0.0f;
    friend bool operator==(const Fog& a, const Fog& b) {
        const auto same = [](const Vec3& x, const Vec3& y) { return x.x == y.x && x.y == y.y && x.z == y.z; };
        return a.enabled == b.enabled && same(a.color, b.color) && a.density == b.density && a.start == b.start && a.range == b.range &&
               a.height_base == b.height_base && a.height_fade == b.height_fade && a.noise == b.noise && a.noise_size == b.noise_size &&
               same(a.noise_speed, b.noise_speed) && a.noise_change == b.noise_change && a.light == b.light &&
               a.anisotropy == b.anisotropy && a.ambient == b.ambient && a.glow == b.glow && same(a.noise_moved, b.noise_moved) &&
               a.noise_turned == b.noise_turned;
    }
};

// 画面全体の効果。ブルーム・グリントは text3d の部品 (core/include/text3d/bloom.hpp) の値をそのまま持つ
// enabled: オンとオフ (M2-67)。オフなら強さに関わらず掛けない (値は残る)。描く側は active_effects (effect_switch.hpp) を通す
struct Bloom {
    bool enabled = true;
    float intensity = 0.0f;  // 0 ならなし
    float threshold = 1.0f;
    float scatter = 0.7f;    // 0〜1
};
struct Glint {
    bool enabled = true;
    float intensity = 0.0f;  // 0 ならなし
    float threshold = 2.0f;
    int rays = 4;            // 2〜16
    float angle = 45.0f;     // 度
    float length = 0.1f;     // 画像の高さに対する割合
    float spacing = 0.05f;   // 画像の高さに対する割合。0 なら間引かない
};
// すき間の陰り (text3d の AoParams)。文字の付け根・縁取りのすき間を暗くする
struct AmbientOcclusion {
    bool enabled = true;
    float strength = 0.0f;  // 0〜1。0 ならなし
    float radius = 24.0f;   // 調べる範囲 (シーンの単位)
};
struct Effects {
    float exposure = 1.0f;
    Bloom bloom;
    Glint glint;
    AmbientOcclusion ao;
    // 効果の「影」(描いた絵をずらして重ねる) は 12/13 に削除 (ゆむさん: 使う場面がない)。古いシーンデータの
    // effects.shadow とそのキーは読み込み時に黙って捨てる。ライトの影は S4-6 で別に作る
};

// 被写界深度のぼかし方の細かさ (M2-25c)
enum class DofQuality {
    Light,     // 円盤の点を約 半分にする。大きくぼけた光に輪の模様が少し出る
    Standard,
    High,      // レンズの位置をずらして何十回も描き、平均する (M2-25d)
};
inline constexpr int kDofQualityCount = 3;

// クリスタルなど、光が通る質感の描き方 (M2-35。docs/m2-crystal.md)
enum class CrystalQuality {
    Light,     // 表面だけから計算する (M2-35 より前の描き方。無い古いシーンデータはこれ)
    Standard,  // 中の屈折・反射をたどる
    High,      // 細かくたどり、分散の虹も出す
};
inline constexpr int kCrystalQualityCount = 3;

// 金属・つやのある面に、ほかの物を映すか (M2-39。docs/m2-reflection.md)
enum class ReflectionQuality {
    Off,       // 環境だけが映る (M2-39 より前の描き方。無い古いシーンデータはこれ)
    Standard,  // ほかの物も映る
    High,      // 映った金属の中に映る物・細かい縁まで
};
inline constexpr int kReflectionQualityCount = 3;

// 霧の細かさ (M2-54。text3d::fog_grid)
using FogQuality = text3d::FogQuality;
inline constexpr int kFogQualityCount = 3;

// 描画の品質。プレビュー用と出力用の 2 組を持つ (効果の細かい設定は S3 で足す)
struct RenderQuality {
    int msaa = 4;
    int ssaa = 1;
    // 影の解像度 (シャドウマップ 1 枚の縦横の px。1024 / 2048 / 4096)。S4-6
    int shadow_map = 2048;
    DofQuality dof = DofQuality::Standard;
    int dof_views = 37;  // High のときの描く回数 (text3d::kDofLensViewCounts のどれか)
    // レイトレーシング (M2-34。試作): 光線で描いて平均する回数 (text3d::kRayPassCounts のどれか)。0 なら使わない。
    // エディタでは出力用だけに出す
    int ray_passes = 0;
    CrystalQuality crystal = CrystalQuality::Light;
    ReflectionQuality reflection = ReflectionQuality::Off;
    FogQuality fog = FogQuality::Standard;
    bool operator==(const RenderQuality&) const = default;
};
struct RenderSettings {
    RenderQuality preview{4, 1, 2048};
    RenderQuality final{4, 2, 2048};
};

// イージング。キーに付け、そのキーから次のキーまでの動き方を決める
enum class Ease {
    Linear,
    Hold,  // 次のキーまで値を変えない
    InQuad,
    OutQuad,
    InOutQuad,
    InCubic,
    OutCubic,
    InOutCubic,
    InSine,
    OutSine,
    InOutSine,
    InBack,
    OutBack,
    InOutBack,
    Bezier,   // ベジェ曲線 (CSS の cubic-bezier と同じ。bezier = {x1, y1, x2, y2})
    Elastic,  // ばねのように行き過ぎて揺れながら止まる (形は EaseCurve::elastic)
    Bounce,   // 跳ねて止まる (形は EaseCurve::bounce)
    Count,
};

// Elastic の形。進み具合のグラフ (横 = 時間 0〜1、縦 = 進み具合) で:
//   peak = 最初の山の時刻 (小さいほど速く細かく揺れる)、decay = 揺れの減り方 (0 = ゆっくり〜1 = すぐ止まる)、
//   amplitude = 最初の山が 1 を超える分 (山の高さは 1 + amplitude)
struct ElasticShape {
    float peak = 0.15f;
    float decay = 0.4f;
    float amplitude = 0.5f;
};
inline constexpr float kElasticPeakMin = 0.03f, kElasticPeakMax = 0.9f;
inline constexpr float kElasticAmplitudeMax = 1.5f;

// Bounce の形: 1 回目に跳ねたときの谷 (x = 時刻、y = 高さ)。谷を左へ寄せるほど跳ねる回数が増え、
// 下げるほど高く跳ねる
struct BounceShape {
    float x = 0.55f;
    float y = 0.75f;
};

// ベジェ曲線の中継点。進み具合のグラフ (横 = 時間 0〜1、縦 = 進み具合) の上の点と、その前後のハンドル (絶対位置)。
// split = false ならハンドルは一直線に連動する (エディタの操作の決まり。計算では区別しない)
struct CurvePoint {
    float x = 0.5f, y = 0.5f;
    float in_x = 0.4f, in_y = 0.5f;
    float out_x = 0.6f, out_y = 0.5f;
    bool split = false;
};

// 動き方 (イージング)。キーフレーム (そのキーから次のキーまで) と文字アニメの登場・退場で共通
struct EaseCurve {
    Ease ease = Ease::Linear;
    // ベジェ曲線: (0,0) から出るハンドル (x1, y1) と (1,1) に入るハンドル (x2, y2)。CSS の cubic-bezier と同じ
    std::array<float, 4> bezier{0.25f, 0.1f, 0.25f, 1.0f};
    std::vector<CurvePoint> curve;  // ベジェ曲線の中継点 (x の小さい順)。空なら 1 本の曲線
    // 反転: グラフを 180 度回した形にする (進み具合 = 1 - f(1 - t))。減速の形 ⇄ 加速の形
    bool reverse = false;
    ElasticShape elastic;
    BounceShape bounce;
};

struct Key : EaseCurve {
    double t = 0.0;          // シーン時間 (秒)
    std::vector<float> v;    // 値 (プロパティの次元数)

    Key() = default;
    Key(double time, std::vector<float> value, Ease e = Ease::Linear, std::array<float, 4> bz = {0.25f, 0.1f, 0.25f, 1.0f},
        std::vector<CurvePoint> mids = {})
        : t(time), v(std::move(value)) {
        ease = e;
        bezier = bz;
        curve = std::move(mids);
    }
    // 動き方を「止める」にする
    void hold() {
        static_cast<EaseCurve&>(*this) = {};
        ease = Ease::Hold;
    }
};

// 1 つのプロパティのキーフレーム。target = "<id>.<プロパティ>" (animation.hpp の find_property)
struct Track {
    std::string target;
    std::vector<Key> keys;  // t の小さい順 (読み込み時に並べ直す)
};

// コントロールの結び付け: プロパティの index 番目の成分 = offset + scale × コントロールの値
struct ControlBinding {
    std::string target;
    int index = 0;
    float scale = 1.0f;
    float offset = 0.0f;
};

// 本体から動かせる名前付きの値 (本体の「コントロール1〜4」に順に対応する)
struct Control {
    std::string id;
    std::string name;
    float default_value = 0.0f;
    float min = 0.0f;
    float max = 100.0f;
    std::vector<ControlBinding> bindings;
};

// エディタの文字アニメ (シーンに置く。値に ◇ でキーを打てる)。上から順に重ねてかける
enum class TextAnimKind : std::uint8_t {
    Entrance = 0,  // 登場・退場: 始まり〜長さの間に「変形した状態 ↔ 元の位置」へ 1 単位ずつ
    Delay = 1,     // ディレイ: キーで作った変形を、1 単位ごとに delay 秒遅らせてかける
    Arc = 2,       // 弧に並べる: 文字を 3 次元の弧 (円) に沿って並べる
    Wiggle = 3,    // ゆらぎ: 文字ごとにばらばらに、なめらかに揺らす (位置・回転・拡大率の揺れ幅にキー)
    Wave = 4,      // 波: 揺れが単位の順に伝わる (位置・回転・拡大率の揺れ幅、揺れ / 秒、波長)
    Scatter = 5,   // ばらつき: 単位ごとに決まったランダムなずれ (位置・回転・拡大率・不透明度の幅にキー)
    Range = 6,     // 範囲: 始まり〜終わりの単位だけに変形をかける (始まり・終わり・オフセットにキー)
    Typewriter = 7,  // タイプライター: 始まりから 1 秒に type_speed 単位ずつ出す (退場なら消す)
};
inline constexpr int kTextAnimKindCount = 8;
inline constexpr int kMaxTextAnimators = 4;  // 1 つの文字に掛けられる数

// 文字アニメ (登場・退場) の動き方の既定 (減速)
inline EaseCurve default_text_anim_curve() {
    EaseCurve c;
    c.ease = Ease::OutQuad;
    return c;
}

struct TextAnimator {
    std::string id;    // "textanim1" など (キーの target の前半)
    std::string object = kTextObjectId;  // 掛ける文字のオブジェクトの id (M2-81。前のデータには無い = ダイアログの文字)
    std::string name;
    bool enabled = true;
    TextAnimKind kind = TextAnimKind::Delay;
    text3d::AnimUnit unit = text3d::AnimUnit::CharactersExcludingSpaces;
    text3d::AnimOrder order = text3d::AnimOrder::Forward;
    bool by_letter = false;  // 文字分解がオンでも、文字のまとまりで動かす (M2-84)
    int seed = 1;
    // 登場・退場
    text3d::AnimDirection direction = text3d::AnimDirection::In;
    float start = 0.0f;     // 動き始め (シーン時間、秒)
    float duration = 1.0f;  // 長さ (秒)
    float overlap = 60.0f;  // 重なり (%)
    EaseCurve curve = default_text_anim_curve();  // 動き方 (キーのイージングと同じ選び方)
    // ディレイ
    float delay = 0.05f;  // 1 単位ごとの遅れ (秒)
    // 弧に並べる (text3d::ArcParams)。曲げ・向き・送りはキーを打てる。中心は pivot
    float bend = 120.0f;          // 文字列の幅で曲げる角度 (度)
    float bend_direction = 0.0f;  // 曲げる向き (度): 0 = 奥へ、90 = 下へ (虹の形)、-90 = 上へ、180 = 手前へ
    float arc_rotate = 0.0f;      // 弧に沿って送る角度 (度)
    bool arc_align = true;        // 文字の向きを弧に合わせる
    // ゆらぎ。揺れ幅は position (位置)・rotation (回転) と wiggle_scale。中心は pivot
    float wiggle_speed = 2.0f;        // 1 秒に揺れる回数
    float wiggle_correlation = 0.0f;  // 文字どうしのそろい具合 (%): 0 = ばらばら、100 = 全部同じ揺れ
    float wiggle_scale = 0.0f;        // 拡大率の揺れ幅 (%)。波・ばらつきも使う (波は揺れ / 秒も wiggle_speed)
    // 波
    float wave_length = 8.0f;  // 1 つの波の長さ (単位の数)。0 なら全部の単位が同じ揺れ
    // ばらつき
    float scatter_opacity = 0.0f;  // 不透明度のばらつき (%): 単位ごとに 100% 〜 (100 - この値)% のどれか
    // 範囲。変形は position・rotation・scale・opacity・pivot (範囲の中の値)
    float range_start = 0.0f;     // %
    float range_end = 100.0f;     // %
    float range_offset = 0.0f;    // % (始まりと終わりを一緒にずらす)
    text3d::RangeShape range_shape = text3d::RangeShape::Smooth;
    // タイプライター。始まりは start、向きは direction
    float type_speed = 12.0f;  // 1 秒に出す単位の数
    float type_fade = 0.0f;    // 1 単位が出きるまでの時間 (秒)。0 でぱっと出る
    // 変形 (登場・退場: 動き始め/終わりの状態、ディレイ: そのままかける値、ゆらぎ: 位置・回転の揺れ幅)。キーを打てる
    Vec3 position{0.0f, 0.0f, 0.0f};
    Vec3 rotation{0.0f, 0.0f, 0.0f};  // 度
    float scale = 100.0f;    // %
    float opacity = 100.0f;  // %
    Vec3 pivot{0.0f, 0.0f, 0.0f};
};

// 種類ごとの既定値 (登場・退場はダイアログの文字アニメと同じ: 奥から Y 軸に回りながら大きくなって出る)
TextAnimator make_text_animator(TextAnimKind kind, std::string id);

struct Scene {
    Settings settings;
    std::vector<Material> materials;
    std::vector<Object> objects;
    // カメラは objects の中 (type == Camera。M2-1。版 5 までは cameras[] だった)。
    std::string active_camera;  // 描画カメラ (本体に出すカメラ) のオブジェクトの id。空・無ければ先頭のカメラ
    // ライトは objects の中 (type == Light。S4-5)。1 つも無ければ既定のキーライトで照らす (light.hpp)
    Environment environment;
    Fog fog;
    Effects effects;
    RenderSettings render;
    std::vector<Track> animation;
    std::vector<Control> controls;
    std::vector<TextAnimator> text_animators;  // 文字アニメ。全部の文字の分を 1 本に並べる (文字ごとに kMaxTextAnimators まで。text_anim_edit.hpp)
    // 次に作る id の番号。id は消したあとも使い回さない (キーや親子の参照が別のものに付かないように)
    std::uint32_t next_id = 1;
};

// animation (キー) だけを写さない写し (S4-8)。描くためのその瞬間のシーンはキーを使わないので、写す手間を省く。
// Scene に項目を足したら、ここ (scene.cpp) にも足すこと (test_scene の「キーを除いた写し」で確かめる)
Scene copy_without_animation(const Scene& scene);

// 名前と enum の対応 (シーンファイルに書く名前)
std::string_view ease_name(Ease e);
std::optional<Ease> ease_from_name(std::string_view name);

// id で探す。無ければ null
const Material* find_material(const Scene& scene, std::string_view id);
const Object* find_object(const Scene& scene, std::string_view id);

// id → 並びの番号の表 (S4-8)。1 フレームの処理で何度も id から探すとき、毎回全部を調べる (オブジェクトの数の 2 乗) のを避ける。
// 作った scene の id を指すので、scene の要素を足す・消す・id を変えたら作り直すこと。
// 写した scene (evaluate の写しなど) も並びが同じなら番号はそのまま使える。同じ id が複数あれば先のもの (find_* と同じ)
class SceneIds {
public:
    explicit SceneIds(const Scene& scene);
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    std::size_t object(std::string_view id) const { return at(objects_, id); }
    std::size_t material(std::string_view id) const { return at(materials_, id); }
    std::size_t text_animator(std::string_view id) const { return at(animators_, id); }

private:
    using Map = std::unordered_map<std::string_view, std::size_t>;
    static std::size_t at(const Map& m, std::string_view id) {
        const auto it = m.find(id);
        return it == m.end() ? npos : it->second;
    }
    Map objects_, materials_, animators_;
};
// 表で探す (ids が null なら find_* と同じく順に調べる)
const Object* find_object(const Scene& scene, std::string_view id, const SceneIds* ids);
const Material* find_material(const Scene& scene, std::string_view id, const SceneIds* ids);
// 描画カメラのオブジェクト (active_camera、無ければ一覧の先頭のカメラ)。カメラが 1 台も無ければ null。
// ワールドの値 (親をたどった場所) は frame.hpp の active_camera
const Object* active_camera_object(const Scene& scene);
Object* active_camera_object(Scene& scene);

// 質感の描く値 (版 5: preset は見ず、持っている値を写す。今の描画が使う項目だけ。発光は発光の強さを掛ける)。
// M1-2 から 不透明度・スペキュラー・屈折の強さ・透明の扱い・両面も写す (厚みは M1-6)。画像の組の番号 (textures) は frame.cpp が付ける
text3d::PbrMaterial resolve_material(const Material& m);
// 質感が使っている画像 (有効でファイルがあるもの) が 1 枚でもあるか
bool has_textures(const Material& m);
// 画像ごとの描く値 (M1-5。on = 使っている)。法線の強さは normal_scale、AO の強さは occlusion、高さの強さは height_scale を写す
text3d::TextureMaps resolve_texture_maps(const Material& m);
// プリセットの全部の値を質感へ写す (id・名前はそのまま、preset = p)。版 4 以前の読み替えとプリセットの適用で使う (material_preset.cpp)。
// 画像と投影は、ユーザーが選んだものを残す。ただし画像のあるプリセット (木目・コンクリート。M1-8) は使うスロットを内蔵の画像に
// 入れ替えて三面投影にし、ほかのプリセットへ変えたときにその画像を外す
void apply_preset_values(Material& m, text3d::MaterialPreset p);

// 初めのカメラのオブジェクト (名前「カメラ」、z = -1000 から原点を見る。画角 40。被写界深度は new_camera_dof)
Object default_camera_object(std::string id);

// 最小構成のシーン: 文字 1 つ (「3D」、金)・カメラ 1 台・スタジオの環境。大きさ等は settings に合わせる
Scene make_default_scene(const Settings& settings);

// 文字を置かないシーン (カメラ 1 台・スタジオの環境)。文字はメディアオブジェクトのダイアログで作るので、
// 本体から新しく作るシーンファイルはこれから始める
Scene make_default_stage(const Settings& settings);

// 本体で新しく作ったシーン: 上に、初めから使う描画の品質を入れる (上のままの値は、項目が無い古いシーンデータの読み替えと同じ)
Scene make_new_scene(const Settings& settings);

// 新しい id を作る (prefix + 番号)。番号は scene.next_id から取り、使ったら進める (消した id は使い回さない)
std::string make_unique_id(Scene& scene, std::string_view prefix);

// オブジェクトを消す。子は親なしにし (子は消さない)、そのオブジェクトのキーとコントロールの結び付け・文字アニメも消す。
// 消した id は make_unique_id で二度と使わない。見つからなければ false
bool remove_object(Scene& scene, std::string_view id);

// 中身の矛盾を調べる。問題があれば理由を返す (空なら問題なし)。
// id の重複・空、親が無い・親子の輪、アニメやコントロールの target が無いプロパティを指す、など
std::vector<std::string> validate(const Scene& scene);

}  // namespace scene3d
