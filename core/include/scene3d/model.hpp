#pragma once
// 3Dシーン core: モデルの読み込み (glTF 2.0 / OBJ / SVG) と、読み込んだモデルの形づくり (S4-7)
//
// - glTF (.gltf / .glb) は cgltf、SVG は NanoSVG で読み、OBJ (.obj + .mtl) は自前で読む。
// - 読んだ形は「シーンの向き」(x 右・y 下・z 奥) に直して持つ。glTF・OBJ は y 上・手前が +z なので (x, -y, -z) にする
//   (x 軸まわりの 180 度の回転。左右は反転しない)。頂点の順はシーンの規約 (表から見て時計回り) にそろえる。
// - glTF のノードの親子・変形は 1 つの形に焼き込む (読み込み後に一覧でばらばらにはしない)。
//   スキン・モーフ・アニメーション・Draco などの圧縮は読まない (静止した形だけ。読まなかったものは notes に書く)。
// - 質感はファイルの順に並べ、エディタがシーンの質感 (一覧) に読み替える (add_model)。数の上限は無い (M1-2)。
//   形の塊 (ExtrudedGlyph) に質感の番号を付け、描くときは質感ごとの範囲で描く。頂点の面の種類 (model_material_face) は
//   36 個目まで (それより後は 36 個目の面。くり抜き・合体に入れたときは塊が 1 つになるので、37 個目以降は 36 個目で描く)。
// - SVG は塗り・線を色ごとの平らな形にし、文字と同じ部品で押し出す (奥行き・ベベル)。後から描く図形が上に来るよう、
//   重なった所は前に描いた図形から切り取る (同じ奥行きの面が重なってちらつかないように)。
// - 画像 (テクスチャ) は質感のスロットに入れる (M1-9)。glTF に埋め込まれた画像は、モデルのファイル + 画像の番号で指す
//   (AssetPath::image。中身は描くときに model_image.hpp で取り出す)。
#include <array>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "scene3d/scene.hpp"
#include "text3d/outline.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

enum class ModelFormat : std::uint8_t { Unknown, Gltf, Obj, Svg };
// 拡張子 (.gltf .glb .obj .svg。大文字小文字は区別しない) から
ModelFormat model_format_of(std::string_view path);
const char* model_format_label(ModelFormat format);

// 頂点の面の種類で表せる質感の数 (text3d::MeshMaterials の文字 + 縁取り 8 本 × 前面・ベベル・側面・背面)。
// M1-2 からは質感の数の上限ではない (それより後の質感は塊の番号 ExtrudedGlyph::material で描く)
inline constexpr int kMaxModelMaterials = (text3d::kMaxBorderLayers + 1) * 4;
// モデルの質感の番号 (0〜35。それより後は 35) → 頂点の面の番号 (layer = 番号 / 4、面 = 番号 % 4 の前面・ベベル・側面・背面)
text3d::FaceId model_material_face(int index);
// 面の番号 → 質感の番号 (model_material_face の逆)
int model_material_index(text3d::FaceId face);

struct ModelMaterial {
    std::string name;
    Vec3 base_color{0.8f, 0.8f, 0.8f};  // リニア
    float metallic = 0.0f;
    float roughness = 0.5f;
    Vec3 emission{0.0f, 0.0f, 0.0f};  // リニア
    float opacity = 1.0f;             // alpha_mode が不透明なら使わない
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float alpha_cutoff = 0.5f;
    float normal_scale = 1.0f;
    float height_scale = 0.05f;       // 高さの画像の深さ (Material::height_scale と同じ。M1-11)
    float occlusion = 1.0f;
    float emission_strength = 1.0f;   // 発光色に掛ける (KHR_materials_emissive_strength)
    // 映り込み・透過 (glTF の KHR 拡張。M1-9)
    float specular = 1.0f;            // 非金属の F0 の倍率
    float ior = 1.5f;
    float transmission = 0.0f;
    float dispersion = 0.0f;          // 赤と青でずらす屈折率 (Material::dispersion と同じ)
    float thickness = 0.0f;           // 厚み (ファイルの単位。0 = 薄い板)
    Vec3 attenuation_color{1.0f, 1.0f, 1.0f};  // attenuation_distance (ファイルの単位) 進んだ光の色。距離が 0 なら染まらない
    float attenuation_distance = 0.0f;
    float iridescence = 0.0f;
    float film_thickness = 400.0f;    // nm
    bool double_sided = false;        // 裏からも見える (glTF の doubleSided)
    // 画像 (M1-9)。file.path はモデルのフォルダからの相対 (ファイルに書いてあるとおり)。
    // 埋め込みなら file.path は空で、file.image が画像の番号
    std::array<TextureSlot, kTextureKindCount> textures{};
    TextureSlot& texture(TextureKind k) { return textures[static_cast<std::size_t>(k)]; }
    const TextureSlot& texture(TextureKind k) const { return textures[static_cast<std::size_t>(k)]; }
};

// 部品の中で、同じメッシュの三角形が続く範囲の始まり (次の範囲の始まりか部品の終わりまで。M1-7)
struct MeshRun {
    std::uint32_t first = 0;  // 三角形の番号
    std::uint32_t mesh = 0;   // ModelFile::meshes の番号
    bool operator==(const MeshRun&) const = default;
};

// 1 つの質感の三角形の集まり。座標はシーンの向きに直したファイルの単位
struct ModelPart {
    std::uint32_t material = 0;
    std::vector<Vec3> positions;
    std::vector<Vec3> normals;           // positions と同じ数 (ファイルに無ければ読み込み時に作る)
    std::vector<text3d::Vec2> uvs;       // positions と同じ数か空
    std::vector<std::uint32_t> indices;  // 3 つで 1 枚。頂点の順はシーンの規約
    std::vector<MeshRun> runs;           // 三角形の順。空ならメッシュの区別なし
};

// SVG の図形 1 つ (塗りか線のどちらか)。座標は SVG の px (y 下)。点は 3 次ベジェ (始点 + 3 点ずつ)
struct SvgPath {
    std::vector<text3d::Vec2> points;
    bool closed = false;
};
enum class SvgLineJoin : std::uint8_t { Miter, Round, Bevel };
enum class SvgLineCap : std::uint8_t { Butt, Round, Square };
struct SvgShape {
    std::uint32_t material = 0;
    std::vector<SvgPath> paths;
    text3d::FillRule fill_rule = text3d::FillRule::NonZero;
    // 線: stroke_width > 0 なら線の形 (輪郭を左右に幅の半分ずつ太らせた形) を塗る。0 なら塗り
    float stroke_width = 0.0f;
    SvgLineJoin join = SvgLineJoin::Miter;
    SvgLineCap cap = SvgLineCap::Butt;
    float miter_limit = 4.0f;
};

struct ModelFile {
    ModelFormat format = ModelFormat::Unknown;
    std::string error;               // 空なら読めた
    std::vector<std::string> notes;  // 読まなかったもの・気を付けること (エディタに出す)
    std::string path;                // 読んだ場所 (OBJ。MTL・画像の名前はこのフォルダから)
    std::vector<std::string> mtl;    // 読んだ MTL の名前 (OBJ。M1-9)
    std::vector<ModelMaterial> materials;
    std::vector<ModelPart> parts;    // glTF・OBJ
    // メッシュの名前 (重なりなし。M1-7): glTF はメッシュを持つノード、OBJ は o (無ければ g)。SVG は空
    std::vector<std::string> meshes;
    std::vector<SvgShape> svg;       // SVG (描く順)
    text3d::Bounds bounds;           // 形の範囲 (SVG は xy の範囲で z = 0。線の太さを含む)
    std::size_t triangle_count = 0;  // parts の三角形の数
    bool ok() const { return error.empty(); }
};

// ファイルを読む (パスは UTF-8)。種類は拡張子で決める。失敗しても例外は投げず、error に理由を入れる
ModelFile load_model_file(const std::string& path);
// 中身から読む (テスト用)。path は .bin・.mtl などを探すときの元のファイルの場所 (相対の名前の基準)
ModelFile parse_obj(std::string_view text, const std::string& path);
ModelFile parse_gltf(const void* data, std::size_t size, const std::string& path);
ModelFile parse_svg(std::string_view text);

// ファイルの場所と、変わったかを見分ける値 (更新時刻・大きさ)
struct FileStamp {
    std::string path;  // UTF-8
    std::int64_t time = 0;
    std::uint64_t size = 0;
    bool operator==(const FileStamp&) const = default;
};
// ファイルがあればその値 (無い・フォルダなら空)
std::optional<FileStamp> stat_file(const std::string& path);
// 外部ファイルを探す (asset_candidates の順で最初に見つかったもの)
std::optional<FileStamp> find_asset(const AssetPath& asset, std::string_view project_file);

// モデルのファイルが使う別のファイル (glTF の .bin・画像、OBJ の .mtl とその画像) の名前 (モデルのフォルダから見た名前か絶対パス。
// 重なりなし)。モデルごと別の場所へ写すのに使う (M2-33)。無いファイルの名前も入る
std::vector<std::string> model_file_names(const std::string& path);

// 読んだファイルの作り置き (スレッド安全)。同じ場所・時刻・大きさなら前に読んだものを返す。最近使った capacity 個まで
class ModelFileCache {
public:
    explicit ModelFileCache(std::size_t capacity = 8) : capacity_(capacity) {}
    std::shared_ptr<const ModelFile> get(const FileStamp& stamp);
    // これまでに読んだ回数 (テスト・ログ用)
    int loads() const;

private:
    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::list<std::pair<FileStamp, std::shared_ptr<const ModelFile>>> lru_;  // 先頭が最近
    int loads_ = 0;
};

// glTF・OBJ の形は「大きさ」「1 単位」を焼き込まない基準の大きさで作り、描くときに model_draw_scale を掛ける
// (大きな形でも、大きさを変えたときに作り直さない)。基準 = 大きさを合わせるなら一番長い辺が kModelBaseSize、
// 合わせないならファイルの 1 単位が kModelBaseUnits px。SVG は奥行き・ベベルが px なので、今まで通り形に焼き込む (1 倍)
inline constexpr float kModelBaseSize = 400.0f;
inline constexpr float kModelBaseUnits = 100.0f;
// 形に掛ける倍率 (モデル以外・SVG は 1)。形の頂点・外接直方体はこれを掛けたものが見た目の大きさ
float model_draw_scale(const Object& object);
// 形の外接直方体 (形の座標) → オブジェクトの座標 (model_draw_scale を掛ける)
text3d::Bounds model_draw_bounds(const Object& object, const text3d::Bounds& mesh_bounds);

// モデルの形を作る (オブジェクトの model の値で両面・SVG の大きさ・奥行き・ベベルを決める)。
// 質感の番号は塊 (ExtrudedGlyph::material) と頂点の面 (model_material_face。36 個目まで) に入れる。draft: SVG を粗い形で作る (ドラッグ中)
text3d::TextMesh build_model_mesh(const ModelFile& file, const Object& object, bool draft = false);
// ---- メッシュと質感スロット (M1-7) ----
// 追加したスロットの番号 (ModelProps::slots の何番目か)。無ければ -1
int model_slot_index(const ModelProps& model, std::string_view slot);
// 追加したスロットを使うメッシュの割り当てがあるか (あるときだけ、描く質感の後ろに追加したスロットの質感を並べる)
bool uses_model_slots(const ModelProps& model);
// ファイルのメッシュごとの、追加したスロットの番号 (-1 = ファイルの質感のまま)。割り当てが無ければ空
std::vector<int> model_mesh_slots(const ModelFile& file, const ModelProps& model);
// 形の三角形 (頂点の座標。pick_surface の triangle) がどのメッシュのものか。無ければ -1 (くり抜き・合体で切れた面など)。
// 全部の三角形を 1 回見る
int model_mesh_at(const ModelFile& file, const Object& object, const std::array<Vec3, 3>& triangle);
// メッシュ (番号。重なりなし) ごとの外接直方体 (形の座標。build_model_mesh の頂点と同じ)。無いメッシュは空。形全体を 1 回だけ見る
std::vector<std::optional<text3d::Bounds>> model_mesh_bounds(const ModelFile& file, const Object& object,
                                                             std::span<const std::uint32_t> meshes);
// ファイルが無い・読めないときの代わりの箱 (大きさを合わせるなら「大きさ」、でなければ 200 の立方体。
// model_draw_scale を掛けたときにこの大きさになる)
text3d::TextMesh build_missing_model_mesh(const Object& object);
// 形の鍵 (ファイルの値と、形に効くオブジェクトの値)。stamp が空なら「無い」ときの鍵
std::string model_shape_key(const Object& object, const std::optional<FileStamp>& stamp, bool draft = false);

// 読み込んだモデルを足す (ファイルの質感をシーンの質感にして指す)。足したオブジェクトの id
std::string add_model(Scene& scene, const AssetPath& file, const ModelFile& model);
// ファイルの質感を読み直す: 番号ごとに今の質感の値をファイルの値に戻し、足りなければ作り、余った質感は外す
// (外した質感は消さず一覧の「未使用」に残す。M1-1)。ファイルを選び直したときにも使う
void reload_model_materials(Scene& scene, Object& object, const ModelFile& model);
// ファイルの質感の今の値。OBJ は MTL だけを読み直す (書き直した MTL を、形を読み直さずに使えるように。M1-9)。
// 数と順は ModelFile::materials と同じ (名前で合わせる。MTL から消えた質感は前の値のまま、増えた質感は入れない)
std::vector<ModelMaterial> current_model_materials(const ModelFile& model);
// ファイルの i 番目の質感をシーンの質感にした値 (id・名前は呼ぶ側)。props はモデルの値 (ファイル = 画像の場所の元、
// 大きさ = ガラスの厚みを px に直す倍率。M1-9)。UV の無い部品だけが使う質感は三面投影 (M1-4)。i が範囲外なら既定の質感
Material model_file_material(const ModelFile& model, std::size_t i, const ModelProps& props);

}  // namespace scene3d
