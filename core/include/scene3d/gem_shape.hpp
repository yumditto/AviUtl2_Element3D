#pragma once
// 3Dシーン core: 宝石のカットと水晶の形 (M2-43)
//
// 宝石の職人が石を削るのと同じく、箱を面 (平面) で順に切り落として作る。どの値でも必ず閉じた立体になり、面は全部平らになる
// (クリスタルの中を通る光は、面が少しでも曲がっていると濁って見える)。決まりは docs/m2-gems.md。
//
// 座標は基本図形 (basic_shape.hpp) と同じ x 右・y 下・z 奥。
//   宝石: 上の面 (テーブル) がカメラ (-z) を向き、とがった先 (キューレット) が奥 (+z)。大きさ = 幅・高さ・奥行きの外接の箱。
//         ブリオレットだけは y が軸で、とがった先が上 (-y)
//   水晶: y が軸で先が上 (-y)。大きさ = 1 本目の太さ (X・Z) と高さ (Y)。2 本目からは 1 本目の根元のまわりに生え、箱の外へ広がる
#include "text3d/math.hpp"
#include "text3d/mesh.hpp"

namespace scene3d {

// 宝石のカット。番号ではなく名前で保存する
enum class GemCut {
    Round,      // ラウンドブリリアント (大きさを変えるとオーバル)
    Princess,   // プリンセス
    Emerald,    // エメラルド (正方形ならアッシャー)
    Cushion,    // クッション
    Marquise,   // マーキス
    Pear,       // ペアシェイプ
    Heart,      // ハート
    Trilliant,  // トリリアント
    Rose,       // ローズカット
    Briolette,  // ブリオレット
};
inline constexpr int kGemCutCount = 10;

struct GemShape {
    GemCut cut = GemCut::Round;
    float table = 57.0f;   // テーブル (上の平らな面) の大きさ (輪郭に対する %)
    float crown = 25.0f;   // クラウン (輪郭より上の部分) の高さ (全体の奥行きに対する %)
    float girdle = 5.0f;   // ガードル (輪郭の帯) の厚み (全体の奥行きに対する %)。残りがパビリオン (下の部分)
    bool operator==(const GemShape&) const = default;
};

struct QuartzShape {
    int sides = 6;             // 角の数
    float tip = 22.0f;         // とがった先の長さ (高さに対する %)
    bool double_ended = false; // 両端をとがらせる
    float irregular = 40.0f;   // 面の不揃い (%)。0 = 正確な角柱
    int count = 1;             // 本数。2 以上で群晶 (クラスター)
    float spread = 45.0f;      // 群晶の広がり (一番外の結晶の傾き、度)
    int seed = 1;              // 乱数の種 (不揃い・群晶の並び)
    bool operator==(const QuartzShape&) const = default;
};
inline constexpr int kMinQuartzSides = 3;
inline constexpr int kMaxQuartzSides = 12;
inline constexpr int kMaxQuartzCount = 40;

// カットごとの初めの大きさと割合 (実際の宝石の標準的な割合)
struct GemDefaults {
    text3d::Vec3 size;
    GemShape shape;
};
GemDefaults gem_defaults(GemCut cut);

const char* gem_cut_label(GemCut cut);  // エディタに出す名前

// そのカットで使う値か (使わない項目は薄くする)
bool gem_uses_table(GemCut cut);     // テーブル・クラウン
bool gem_uses_girdle(GemCut cut);
bool gem_uses_segments(GemCut cut);  // 輪郭に丸い所がある

// 形を作る。頂点の順・法線・uv は基本図形と同じ規約。uv は面ごとに平らに貼り、画像 1 枚 = 大きさの一番長い辺
text3d::TriangleList build_gem(const GemShape& gem, text3d::Vec3 size, int segments);
text3d::TriangleList build_quartz(const QuartzShape& quartz, text3d::Vec3 size);

}  // namespace scene3d
