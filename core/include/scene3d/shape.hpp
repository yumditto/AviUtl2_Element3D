#pragma once
// 3Dシーン core: オブジェクトの形を作る (作り置き付き)
//
// S0 の計測で、重さの主因は「形の作り直し」(1 回 94〜145ms) と分かった。そのため:
//   - 形を決める値 (文字列・フォント・大きさ・奥行き・ベベル・縁の太さ) から「形の鍵」を作り、
//     鍵が前回と同じオブジェクトは作り直さない (変わったオブジェクトだけ作り直す)
//   - 作り直すときも text3d::TextMeshCache で、変わっていない文字・縁取りは使い回す
//   - エディタでドラッグしている間は「粗い形」(Draft) で作り、離したら「本番の形」(Final) で作り直す
//   - エディタが作った本番の形は SharedShapeCache に置き、メディアオブジェクトが同じ鍵で引けば作り直さない
//
// 字形 (フォント) の読み込みは Windows (DirectWrite) なので、GlyphSourceFactory として外から渡す。
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include "scene3d/boolean.hpp"
#include "scene3d/model.hpp"
#include "scene3d/modifiers.hpp"
#include "scene3d/profile.hpp"
#include "scene3d/relief.hpp"
#include "scene3d/revolve.hpp"
#include "scene3d/sweep.hpp"
#include "scene3d/scene.hpp"
#include "text3d/text_mesh.hpp"

namespace scene3d {

enum class ShapeQuality {
    Final,  // 本番: 曲線 0.1px・ベベルの段数は「高」で自動
    Draft,  // 粗い形: ドラッグ中だけ。曲線 1px・ベベルは 2 段まで
};

// 文字オブジェクトの形を作るのに要る値。これ (key) が同じなら形も同じ
struct TextShapeRequest {
    std::u32string text;  // 制御文字を除いた文字列
    std::string font;
    float size = 0.0f;
    // 制御文字 (<s> <p>)。styles[0] は主 (font・size)、ほかは大きさ・フォントを決めたもの
    std::vector<text3d::RichStyle> styles;
    std::vector<std::uint16_t> style_of;  // text の位置 → styles の番号
    std::vector<text3d::Offset3> offsets;  // text の位置 → ずれ (<p>)。無ければ空
    float curve_tolerance = 0.1f;  // 文字の曲線を折れ線にするときの最大のずれ (px)
    text3d::TextMeshParams params;
    std::string key;  // 上の値をすべて並べた文字列 (比べる・引くのに使う)
};

inline constexpr float kDraftCurveTolerance = 1.0f;
inline constexpr int kDraftMaxBevelSegments = 2;

TextShapeRequest make_text_shape_request(const Object& object, ShapeQuality quality);

// 押し出しのオブジェクト (S6-1) の形を作るのに要る値。これ (key) が同じなら形も同じ
struct ExtrudeShapeRequest {
    ProfileParams profile;
    float curve_tolerance = 0.1f;  // 曲線・角の丸めを折れ線にするときの最大のずれ (px)
    text3d::TextMeshParams params;  // 押し出し・ベベル・縁取り (文字と同じ部品で作る)
    std::string key;
};
ExtrudeShapeRequest make_extrude_shape_request(const Object& object, ShapeQuality quality);
// 押し出しの形を作る。2D の形を 1 文字として文字と同じ部品 (build_text_mesh) で押し出すので、ベベル・縁取り・
// 作り置き (cache: 奥行きだけ変えたときは 2D を作り直さない) も文字と同じ。形の中心 (外接円・外接矩形の中心) が原点
text3d::TextMesh build_extrude_mesh(const ExtrudeShapeRequest& req, text3d::TextMeshCache* cache = nullptr);
// 回転体のオブジェクト (S6-3) の形を作るのに要る値。これ (key) が同じなら形も同じ
struct RevolveShapeRequest {
    RevolveParams params;
    float curve_tolerance = 0.1f;  // 断面の曲線を折れ線にするときの最大のずれ (px)
    std::string key;
};
// 粗い形 (ドラッグ中) のまわりの分割の上限
inline constexpr int kDraftRevolveSegments = 32;
RevolveShapeRequest make_revolve_shape_request(const Object& object, ShapeQuality quality);

// スイープのオブジェクト (S6-4) の形を作るのに要る値。これ (key) が同じなら形も同じ
struct SweepShapeRequest {
    SweepParams params;
    float curve_tolerance = 0.1f;  // 断面・レールの曲線を折れ線にするときの最大のずれ (px)
    std::string key;
};
SweepShapeRequest make_sweep_shape_request(const Object& object, ShapeQuality quality);

// 形の本番の鍵 (文字・押し出し・回転体・スイープ。粗い形を作るか決めるのに使う)。それ以外は空
std::string final_shape_key(const Object& object);

// UTF-8 → コードポイント列 (壊れたバイトは U+FFFD)
std::u32string utf8_to_utf32(std::string_view s);
// 文字の文字列から制御文字 (<s> <p> など) を除いたもの (形の文字・文字アニメの単位はこれで数える)
std::u32string display_text(std::string_view utf8);

// 字形の供給元を作る (プラグイン層で DirectWrite を使って実装する)。null なら作れない (フォントが無いなど)
class GlyphSourceFactory {
public:
    virtual ~GlyphSourceFactory() = default;
    virtual std::unique_ptr<text3d::GlyphSource> open(std::string_view font, float size, float curve_tolerance) = 0;
    // 太字・斜体 (制御文字 <s…,B> <s…,I>)。既定は太字・斜体なしで開く
    virtual std::unique_ptr<text3d::GlyphSource> open_styled(std::string_view font, float size, float curve_tolerance,
                                                             bool bold, bool italic) {
        (void)bold;
        (void)italic;
        return open(font, size, curve_tolerance);
    }
};

struct BuiltShape {
    std::shared_ptr<const text3d::TextMesh> mesh;  // 作れなければ空のメッシュ
    std::u32string text;
    std::string key;
    // 変形のために切った形 (S6-5) なら、切る前の形の鍵 (粗い形を作るか決めるのに使う)。切っていなければ空
    std::string uncut_key;
    const std::string& base_key() const { return uncut_key.empty() ? key : uncut_key; }
    ShapeQuality quality = ShapeQuality::Final;
    // 高さの画像で彫った形 (M2-29)。描くとき、彫った質感 (has_relief) の視差は切る (二重にへこまないように)
    bool relief = false;
    std::uint64_t version = 0;  // 形ごとに一意 (GPU の頂点バッファを作り直すかの判断に使う)
    double build_ms = 0.0;
    bool ok = false;  // フォントが見つからない場合など false
    // 読み込んだモデル (S4-7): 読んだファイル (三角形の数・読まなかったものをエディタに出す)。
    // ファイルが無い・読めないときは model が空か error 付きで、形は代わりの箱
    std::shared_ptr<const ModelFile> model;
    std::string error;  // 形を作れなかった理由 (モデルのファイルが無いなど)。空なら無し
};

// くり抜き・合体のグループ (S6-6)・くり抜き・合体の段のある形 (M2-46) の結果。面の持ち主ごとに、残った面の形
// (それぞれの持ち主の形の座標。子の変形と、くり抜き・合体の段より前の変形は焼き込んである)。
// 各部分の mesh->group_bounds は、残りの変形の範囲 (組み合わせる座標)、mesh->baked_deforms はもう掛けた変形の id
struct BooleanShapes {
    std::string key;
    std::vector<std::string> ids;                           // 持ち主の id (形のモディファイアでは 1 つめが元の形)
    std::vector<text3d::Mat4> matrices;                    // 持ち主の形の座標 → 組み合わせる座標
    std::vector<std::shared_ptr<const BuiltShape>> parts;  // 形が無ければ null
    std::vector<bool> closed;  // 閉じた立体として使えた (使えなければ、その形は組み合わせずにそのまま描く)
    bool ok = false;           // 元 (1 つめ) が閉じた立体で、組み合わせた
    std::size_t triangles = 0;
    double build_ms = 0.0;     // 組み合わせにかかった時間 (形を立体にする時間を含む)
    const std::shared_ptr<const BuiltShape>* find(std::string_view id) const;
    bool is_closed(std::string_view id) const;  // 無ければ true (まだ計算していない)
};
// 段ごとの作り置き (modifiers.cpp)
struct StackState;

// 作った本番の形を、エディタとメディアオブジェクトで共有する (スレッド安全)。最近使った capacity 個まで持つ。
// 高さの画像で彫った形 (relief) は大きく、画像をずらすアニメでは毎フレーム変わるので、そのうち kMaxSharedReliefs 個まで
class SharedShapeCache {
public:
    explicit SharedShapeCache(std::size_t capacity = 32) : capacity_(capacity) {}
    std::shared_ptr<const BuiltShape> find(const std::string& key);
    void put(std::shared_ptr<const BuiltShape> shape);
    // くり抜き・合体の結果 (S6-6・M2-46)。部分ごとに分けず 1 つで持つ (部分の数で溢れないように)
    std::shared_ptr<const BooleanShapes> find_boolean(const std::string& key);
    void put_boolean(const std::string& key, std::shared_ptr<const BooleanShapes> shapes);
    std::size_t size() const;
    // 読んだモデルのファイル (エディタとメディアオブジェクトで 1 回だけ読む。S4-7)
    ModelFileCache models;
    static constexpr std::size_t kMaxSharedReliefs = 8;
    static constexpr std::size_t kMaxSharedBooleans = 16;

private:
    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::list<std::shared_ptr<const BuiltShape>> lru_;  // 先頭が最近
    std::unordered_map<std::string, std::list<std::shared_ptr<const BuiltShape>>::iterator> index_;
    std::list<std::pair<std::string, std::shared_ptr<const BooleanShapes>>> booleans_;  // 先頭が最近
};

// オブジェクトの、組み合わせる前の形 (ShapeBuilder::get で作ったもの)。無ければ null
using BaseShapes = std::function<std::shared_ptr<const BuiltShape>(const Object&)>;

// オブジェクトごとの形の作り置き。1 つのスレッドから使う (エディタ・メディアオブジェクトのインスタンスごとに持つ)
class ShapeBuilder {
public:
    explicit ShapeBuilder(SharedShapeCache* shared = nullptr) : shared_(shared) {}

    // object の形。鍵が前回と同じなら前回のもの、共有の作り置きにあればそれ、無ければ作る。
    // 文字・図形・モデルのオブジェクトでなければ null。
    // 変形 (S6-5) があれば、変形の軸に垂直な面で切った形 (slice_mesh。鍵は元の鍵 + 切り方) を返す
    // (変形そのものは描くときに掛ける。外接直方体 mesh->bounds は変形する前のもの)。
    // scene: 質感とほかのオブジェクトを見るシーン。渡すと、「形も凹凸」の質感 (M2-29) の面を高さの画像の分だけ彫る (切る前)。
    // くり抜き・合体の段 (M2-46) があれば、組み合わせる前の形 (一番上の変形の続きの分だけ切る)
    std::shared_ptr<const BuiltShape> get(const Object& object, ShapeQuality quality, GlyphSourceFactory& factory,
                                          const Scene* scene = nullptr, const SceneIds* ids = nullptr);
    // くり抜き・合体: root (くり抜き・合体のグループか、くり抜き・合体の段のある形) を組み合わせる。base_of: 中の形の、組み合わせる前の形。
    // 値 (形・変形・位置・組み合わせ方) が前回と同じなら前回のもの、共有の作り置きにあればそれ。
    // 段の途中の形も作り置き、変わった段から後だけを計算し直す (modifiers.cpp)。
    // 組み合わせた後の変形は、残った面を変形の軸に垂直な面で切るだけ (変形そのものは描くときに掛ける。draw_deform)
    std::shared_ptr<const BooleanShapes> combine(const Scene& scene, const Object& root, const BaseShapes& base_of,
                                                 const SceneIds* ids = nullptr);
    // object の描く形。くり抜き・合体に入っている形なら、組み合わせた後の残った面。ほかは get と同じ
    // ids: scene の id の表 (null なら順に探す。毎フレーム全部のオブジェクトで呼ぶときは渡す)
    std::shared_ptr<const BuiltShape> get_in_scene(const Scene& scene, const Object& object, ShapeQuality quality,
                                                   GlyphSourceFactory& factory, const SceneIds* ids = nullptr);
    // 作らずに、今ある形だけを返す (無ければ null)。ドラッグ中に前の形を表示し続けるのに使う
    std::shared_ptr<const BuiltShape> last(const std::string& object_id, ShapeQuality quality) const;
    // シーンに無くなったオブジェクトの作り置きを捨てる
    void prune(const Scene& scene);
    // モデルの形の鍵 (ファイルを探して更新時刻・大きさを見る)。粗い形を作るか決めるのに使う
    std::string model_key(const Object& object, ShapeQuality quality) const;

    // モデルのファイルを探す基準のプロジェクトファイル (UTF-8。空なら絶対パスだけ)
    std::string project_file;
    // 高さの画像 (M2-29)。null なら形は彫らない
    HeightImageSource* heights = nullptr;
    // ドラッグ中 (エディタ): 彫るのに時間が掛かる形は、粗く割ったもので彫る
    bool coarse_relief = false;

    // これまでに作った回数と、共有の作り置きを使えた回数。テスト・ログ用
    int built = 0;
    int shared_hits = 0;
    int stages = 0;  // くり抜き・合体の段を計算した回数 (M2-46)

private:
    struct Slot {
        std::string key;
        std::shared_ptr<const BuiltShape> shape;
        text3d::TextMeshCache cache;  // 文字ごとの三角形分割・ベベル・縁取りの使い回し
        // 基本図形: 前回の値 (同じなら鍵の文字列を作らずに前回の形を返す。毎フレーム全部の図形で鍵を作らない)
        BasicShape basic;
    };
    // 変形のために切った形 (S6-5)。元の形の版と切り方が同じなら使い回す
    struct CutSlot {
        std::string key;
        std::shared_ptr<const BuiltShape> shape;
    };
    // 高さの画像で彫った形 (M2-29)
    struct ReliefSlot {
        std::uint64_t base_version = 0;
        std::string faces_key;  // 面の割り当て (measure の鍵)
        ReliefMeasure measure;
        std::string mesh_key;   // 割り方
        std::shared_ptr<const ReliefMesh> mesh;
        std::string key;        // 動かし方まで
        std::shared_ptr<const BuiltShape> shape;
        double carve_ms = 0.0;  // 最後に彫るのに掛かった時間 (割る時間は含めない)
    };
    struct Entry {
        Slot slots[2];  // [0] Final, [1] Draft (粗い形と本番の形で作り置きを分ける: 交互に作っても無駄にならない)
        ReliefSlot reliefs[2];
        CutSlot cuts[2];
        std::shared_ptr<const BuiltShape> last[2];  // 最後に get で返した形 (切った形のことも)
    };
    // 変形の無い形 (今までの get)
    std::shared_ptr<const BuiltShape> get_base(const Object& object, ShapeQuality quality, GlyphSourceFactory& factory);
    // base を高さの画像で彫った形。彫る質感が無い・画像が読めないなら base のまま
    std::shared_ptr<const BuiltShape> get_relief(const Object& object, const Scene& scene, std::shared_ptr<const BuiltShape> base,
                                                 bool draft);
    std::shared_ptr<const BuiltShape> get_model(const Object& object, ShapeQuality quality);
    std::shared_ptr<const BuiltShape> get_extrude(const Object& object, ShapeQuality quality);
    std::shared_ptr<const BuiltShape> get_revolve(const Object& object, ShapeQuality quality);
    std::shared_ptr<const BuiltShape> get_sweep(const Object& object, ShapeQuality quality);
    ModelFileCache& models() { return shared_ ? shared_->models : local_models_; }
    // くり抜き・合体に入っている形・グループごとの作り置き
    struct StackEntry {
        std::shared_ptr<const BooleanShapes> result;  // 組み合わせた形 (一番外のものだけ)
        std::shared_ptr<const BooleanShapes> cut;     // 残りの変形のために切ったもの。鍵 = result の鍵 + 切り方
        std::vector<std::shared_ptr<const StackState>> stages[2];  // 段の途中の形 ([0] 本番 [1] 粗い形)
    };
    friend class StackEval;  // 段の計算 (modifiers.cpp)

    SharedShapeCache* shared_ = nullptr;
    std::unordered_map<std::string, Entry> entries_;
    std::unordered_map<std::string, StackEntry> stacks_;
    ModelFileCache local_models_{2};
};

// 形を持つオブジェクトか (文字・図形・モデル・押し出し・回転体・スイープ)
inline bool has_shape(const Object& o) {
    return o.type == ObjectType::Text || o.type == ObjectType::Shape || o.type == ObjectType::Model ||
           o.type == ObjectType::Extrude || o.type == ObjectType::Revolve || o.type == ObjectType::Sweep;
}
// くり抜き・合体のグループ (S6-6): 形の無いグループで boolean がオン
inline bool is_boolean_group(const Object& o) { return o.type == ObjectType::Empty && o.boolean; }
// group の中で組み合わせる形: 直接の子で、形があり、表示していて出す範囲の中のもの (objects の順 = 一覧の順。1 つめが元)
std::vector<const Object*> boolean_operands(std::span<const Object> objects, const Object& group);
// くり抜き・合体のグループの中で組み合わせる形か (描くのは残った面。変形は形に焼き込んである)
bool is_boolean_operand(const Scene& scene, const Object& object, const SceneIds* ids = nullptr);
// 描くときに頂点シェーダで掛ける変形。mesh: object の描く形 (get_in_scene。範囲をその外接直方体で決める)。
// くり抜き・合体に入っている形は、自分の変形は形に焼き込んであるので掛けず、一番外のグループ (M2-17)・形 (M2-46) の
// 変形のうち、まだ形に掛けていないものを、組み合わせる座標で掛ける
DrawDeform draw_deform(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, const SceneIds* ids = nullptr);
// 散布 (M2-49) の写しの行列 (object の形の座標で、変形した後・ワールド行列の前に掛ける)。散布が無ければ null (そのまま 1 つ描く)。
// くり抜き・合体に入っている形は、一番外のグループ・形の散布で並べる。
// shape_of: オブジェクトの表面に置く散布 (M2-50) が、置く面を引くのに使う (空なら、表面に置く散布は無いものとする)
std::shared_ptr<const CopyList> draw_copies(const Scene& scene, const Object& object, const text3d::TextMesh& mesh,
                                            const ShapeLookup& shape_of, const SceneIds* ids = nullptr);
// 描いたときの外接直方体 (形の座標。変形・散布の写しを含む)
text3d::Bounds drawn_bounds(const Scene& scene, const Object& object, const text3d::TextMesh& mesh, const ShapeLookup& shape_of,
                            const SceneIds* ids = nullptr);
// 組み合わせた形 (root = グループか、くり抜き・合体の段のある形) の、残りの変形と散布をした外接直方体 (組み合わせる座標)。
// どちらも無い・まだ形が無いなら nullopt。scattered = false なら散布の写しを入れない (元の 1 つだけ)
std::optional<text3d::Bounds> deformed_stack_bounds(const Scene& scene, const Object& root, const BooleanShapes* shapes,
                                                    const ShapeLookup& shape_of, bool scattered = true);

// 1 フレームの間、シーンの描く形を引く (ShapeBuilder::get_in_scene と同じ。組み合わせは 1 フレームに 1 回だけ調べる)。
// scene・ids が変わらない間だけ使う
class SceneShapes {
public:
    SceneShapes(ShapeBuilder& builder, const Scene& scene, ShapeQuality quality, GlyphSourceFactory& factory, const SceneIds* ids)
        : builder_(builder), scene_(scene), quality_(quality), factory_(factory), ids_(ids) {}
    std::shared_ptr<const BuiltShape> get(const Object& object);

private:
    ShapeBuilder& builder_;
    const Scene& scene_;
    ShapeQuality quality_;
    GlyphSourceFactory& factory_;
    const SceneIds* ids_;
    std::unordered_map<std::string, std::shared_ptr<const BooleanShapes>> stacks_;  // 一番外のものの id →
};

// 粗い形 (ドラッグ中) を作る種類か (文字・押し出し・回転体・スイープ・SVG のモデル)
bool has_draft_shape(const Object& o);

// 新しい形の版 (全体で一意)
std::uint64_t next_shape_version();

}  // namespace scene3d
