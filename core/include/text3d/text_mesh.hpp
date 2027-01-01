#pragma once
// 3Dテキスト コア: 文字列から押し出し済みの 3D メッシュを作る
//
// 字形の取得 (DirectWrite など) は GlyphSource として外から渡す。コアは Windows に依存しない
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "text3d/border.hpp"
#include "text3d/extrude.hpp"
#include "text3d/layout.hpp"
#include "text3d/outline.hpp"
#include "text3d/pieces.hpp"
#include "text3d/rich_text.hpp"
#include "text3d/text_part.hpp"

namespace text3d {

struct GlyphData {
    float advance = 0.0f;  // 文字送り (px)
    Outline outline;       // ベースライン左端が原点のアウトライン (px)。空白なら空
};

// 字形の供給元。プラグイン層で DirectWrite を使って実装する
class GlyphSource {
public:
    virtual ~GlyphSource() = default;
    virtual FontMetrics metrics() = 0;
    // 戻り値は次に glyph() を呼ぶまで有効であればよい。
    // 未対応の文字でも nullptr は返さず、代わりの字形 (フォールバック先や .notdef) を返すこと
    virtual const GlyphData& glyph(char32_t code_point) = 0;
    // 同じ字形の輪郭を、曲線のまま (M2-83。文字の輪郭をパスにするとき)。塗りは glyph() の outline と同じ。
    // 曲線を知らない字形の元は、折れ線のまま返す
    virtual std::vector<BezierContour> curves(char32_t code_point) {
        std::vector<BezierContour> out;
        for (const Contour& c : glyph(code_point).outline.contours) {
            BezierContour& b = out.emplace_back();
            for (const Vec2& p : c) b.push_back({p, {}, {}});
        }
        return out;
    }
};

// 文字分解 (3Dシーンの M2-84): 文字をパーツごとの ExtrudedGlyph に分ける。table に無い文字は分けない
struct PieceMeshParams {
    std::shared_ptr<const PieceTable> table;  // null なら分けない
    bool letter_borders = false;              // 縁取りは、パーツごとではなく文字ごとに 1 つ
};

struct TextMeshParams {
    LayoutParams layout;
    ExtrudeParams extrude;
    BorderParams borders;  // 縁取り。layers が空なら作らない
    // 縁取りを文字ごとに作り、各文字 (glyphs[i]) に含める (文字アニメで文字と一緒に動かすため)。
    // false なら全文字でつながった 1 つの形 (borders)。
    // 文字ごとのときは隣の文字の縁と面が重なってちらつかないよう、奇数番目の文字の縁を kGlyphBorderParityGap だけ奥へずらす
    bool borders_per_glyph = false;
    bool odd_borders = false;  // 奇数番目から始める (文字列から分けた文字。M2-83)。全文字でつながった縁取りも同じだけずらす
    float border_shift = 0.0f;  // つながった縁取りを、さらに奥へずらす量 (px)。パーツずつに分けた物 (M2-84)
    PieceMeshParams pieces;        // 文字分解 (縁取りは borders_per_glyph でなくても文字・パーツごと)
    std::optional<TextPart> part;  // 文字列から分けた 1 文字 (M2-83): 効果・画像・文字アニメの範囲を、元の文字列のものにする
};

inline constexpr float kGlyphBorderParityGap = 0.25f;

struct TextMesh {
    // 形のある文字だけ (空白などは含まない)。center は文字そのもの (縁取りを除く) の中心
    std::vector<ExtrudedGlyph> glyphs;
    // 縁取り (内側から順、全文字でつながった 1 つの形)。頂点の face.layer に縁の番号 (1〜) が入る。
    // painter_order() (カメラなしの A方式) は縁取りを扱わない
    std::vector<ExtrudedGlyph> borders;
    Bounds bounds;                      // 全頂点の外接直方体。空なら 0
    // letters_bounds・side_z・layer_bounds は、文字列全体にかける効果・画像の範囲。文字列から分けた 1 文字 (part) では、元の文字列の範囲
    Bounds letters_bounds;              // 文字だけ (縁取りを除く) の外接直方体。グラデーションの「文字列全体」に使う
    // 側面 (FaceGroup::Side) の奥行きの範囲 (z の最小, 最大)。[0] = 文字、[1〜] = 縁取り。側面が無ければ (0, 0)。
    // 側面の溝 (side_groove.hpp) の位置を決めるのに使う
    std::array<Vec2, kMaxBorderLayers + 1> side_z{};
    // 縁ごと ([0] = 文字、[1〜] = 縁取り) の全頂点の外接直方体。頂点が無ければ 0。
    // 縁取りのグラデーション (gradient.hpp の GradientSet) の範囲に使う
    std::array<Bounds, kMaxBorderLayers + 1> layer_bounds{};
    Bounds whole_bounds;  // part があるとき: 元の文字列の bounds (縁取りも含む)。シャインの範囲に使う
    // くり抜き・合体 (scene3d の S6-6) で残った面のとき、組み合わせた形全体の外接直方体 (グループの座標)。
    // グループの変形 (M2-17) の範囲に使う。形のモディファイアで組み合わせたとき (M2-46) は、その形の変形の範囲 (形の座標)
    std::optional<Bounds> group_bounds;
    // もう頂点に掛けてある変形の id (M2-46。くり抜き・合体より前の変形)。描くときに掛けない
    std::vector<std::string> baked_deforms;
    std::optional<TextPart> part;       // TextMeshParams::part (文字アニメの順番と、シャインの中心に使う)
    std::shared_ptr<const PieceTable> pieces;  // 文字をパーツに分けたとき、その表 (文字アニメの順番に使う)
    TextLayout layout;
    std::size_t triangle_count = 0;
    std::size_t failed_glyphs = 0;      // アウトラインはあるのに三角形分割できなかった文字の数

    bool empty() const { return glyphs.empty() && borders.empty(); }
};

// 平面・三面投影の範囲 (M1-4): 文字は縁取りを除いた範囲 (縁取りを足しても画像が動かない)、文字でない形は全体
inline const Bounds& projection_bounds(const TextMesh& mesh) {
    const Bounds& b = mesh.letters_bounds;
    return b.max.x > b.min.x || b.max.y > b.min.y || b.max.z > b.min.z ? b : mesh.bounds;
}

// build_text_mesh() の作り置き。プラグインで項目を動かすたびに作り直すとき、変わっていない部分を使い回す:
//   - 文字ごとの三角形分割・ベベルの 2D: アウトライン (全点) とベベルの形/幅/段数/角の角度が同じなら前回のもの
//     (ベベルの深さ・奥行きは押し出しだけなので、2D は作り直さない)
//   - 縁取り: BorderBuildCache (変わった縁とその外側だけ作り直す)
// 比べるのは値そのものなので、結果は作り置きなしと同じ。直近の文字列で使った文字だけ残す
struct TextMeshCache {
    struct Glyph {
        Outline outline;
        bool has_shape = false;
        FlatShape shape;
        bool has_bevel = false;
        BevelParams bevel_params;  // bevel を作ったときの値 (深さは見ない)
        float smooth_angle_deg = 0.0f;
        BevelShape bevel;
        BorderBuildCache borders;  // 文字ごとの縁取り (borders_per_glyph のとき)
        // 文字分解 (M2-84)
        std::shared_ptr<const GlyphPieces> piece_source;  // split を作ったときの表の字形 (同じものなら使い回す)
        std::vector<Piece> split;                         // shape を分けたもの (px)
        std::vector<int> split_of;                        // split の番号 → 表の、元のパーツの番号
        std::vector<std::uint16_t> wall_piece, cap_piece; // 押し出しの三角形 → split の番号 (形・ベベルを作り直したら空にする)
        PieceBorderCache piece_borders;
    };
    // 鍵 = (スタイルの鍵 << 32) | コードポイント。スタイルなし (主のフォント) ならコードポイントそのもの
    std::unordered_map<std::uint64_t, Glyph> glyphs;
    BorderBuildCache borders;  // 全文字でつながった縁取り
    // 直近の build_text_mesh() で作り直した文字の数 (三角形分割・ベベルの 2D。テスト・ログ用)
    int rebuilt_shapes = 0;
    int rebuilt_bevels = 0;
};

// 頂点に「動かす前の位置」(rest) と文字の外接矩形を付け、letters_bounds を求める (build_text_mesh() が最後に呼ぶ)
void stamp_rest_positions(TextMesh& mesh);
// 押し出しの部品が入れた途中の uv (extrude.hpp) を最後の値に直す (3Dシーンの M1-4。形ごとに 1 回だけ呼ぶ)。
//   前面・背面・ベベル: 範囲 box の xy を 0〜1 にする平面投影。ベベルは斜面を平らに開くので、外の縁は 0〜1 を少し越える
//   側面: u = 輪郭に沿った長さ、v = 手前 (box の z の最小) からの奥行き。画像 1 枚の大きさは、前面と細かさがそろうように
//   box の面積の平方根。u は輪郭の一周がちょうど画像の枚数になるように丸める (継ぎ目を出さない。小さい輪郭は丸めない)
void finish_extrude_uvs(TriangleList& tris, const Bounds& box);
// 形全体: 縁 (文字・縁取り) ごとの外接直方体 (layer_bounds) を範囲にする。文字の画像は縁取りを足しても動かない
// (build_text_mesh() が最後に呼ぶ)
void finish_extrude_uvs(TextMesh& mesh);
// 制御文字 (<s> <p>) で文字ごとに字形の元・ずれが違うとき
struct TextMeshStyles {
    std::vector<GlyphSource*> sources;   // スタイルの番号 → 字形の元 (nullptr なら主の source)
    std::vector<std::uint32_t> keys;     // スタイルの番号 → 作り置きの鍵 (0 = 主。同じフォント・大きさなら同じ値)
    std::vector<std::uint16_t> style_of;  // 文字列の位置 → スタイルの番号 (足りなければ 0)
    std::vector<Offset3> offsets;         // 文字列の位置 → ずれ (足りなければ 0)。z があれば縁取りは文字ごとに作る
};

// cache を渡すと前回から変わっていない部分を使い回す (結果は渡さないときと同じ)
TextMesh build_text_mesh(std::u32string_view text, GlyphSource& source, const TextMeshParams& params,
                         TextMeshCache* cache = nullptr, const TextMeshStyles* styles = nullptr);

// すべての三角形を文字順 (各文字は側面 → キャップ、最後に縁取り) に連結する (深度テストで描く場合用)
TriangleList concat_triangles(const TextMesh& mesh);

}  // namespace text3d
