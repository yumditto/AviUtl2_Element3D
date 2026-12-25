#pragma once
// 3Dシーン core: ライト (S4-5)
//
// ライトはオブジェクト (ObjectType::Light) で、場所はオブジェクトの位置、向きは回転 (回転 0 で +Z = 奥へ照らす)。
// 親をたどったワールドの場所・向きで照らす (拡大率は使わない)。
// 描く前に resolve_lights でワールドの値 (ShadeLight) にし、画素ごとに sample_light でその点に届く光を求める。
// GPU のシェーダ (plugin/render/shaders/scene.hlsl の sample_light) はここの式を写したもの。式を変えるときは両方をそろえる。
//
// シーンにライトが 1 つも無いときは、既定のキーライト (左上手前からのディレクショナル、3Dtext と同じ) で照らす。
// ライトを置くと既定のキーライトは消える (ライトを全部非表示にすると環境だけで照らす)。
// 環境が「大気」で「太陽で照らす」がオンなら、太陽をディレクショナルライトとして足す (既定のキーライトは消える)。
#include <memory>
#include <string>
#include <vector>

#include "scene3d/light_profile.hpp"
#include "scene3d/scene.hpp"
#include "text3d/lighting.hpp"

namespace scene3d {

// GPU に渡せるライトの数 (環境光は数えずに足し合わせる)。多い分はシーンの順で後ろのものを使わない
inline constexpr int kMaxLights = 32;
// 影を落とせるライトの数 (After Effects と同じ 8 個)。多い分はシーンの順で後ろのものが影なしで照らす
inline constexpr int kMaxShadowLights = 8;

// 既定のキーライトの進む向き (左上手前から右下奥へ。3Dtext の key_dir の逆)
inline constexpr Vec3 kDefaultKeyDirection{0.45f, 0.8f, 0.55f};

// 種類の名前 (一覧・既定の名前)
const char* light_type_label(LightType type);

// 回転 (度、X → Y → Z) で照らす向き (+Z を回した向き)
Vec3 light_forward(Vec3 rotation_deg);
// 照らす向き dir になる回転 (Z = 0)。light_forward(rotation_toward(d)) == normalize(d)
Vec3 rotation_toward(Vec3 dir);

// 配光 (IES。M2-23) を使うライト: ポイント・スポットで、ファイルを選んでいる
bool light_uses_profile(const LightProps& light);
// 向きのあるライト: ディレクショナル・スポット・エリアと、配光を使うポイント
bool light_has_direction(const LightProps& light);
// 注視点を向けるライト (M2-3): 向きのあるライトで aim がオン
bool light_aims(const LightProps& light);
// 注視点を向けるライトの回転を、位置から注視点への向きにする (evaluate の最後に毎回呼ぶ。キーで動かしても常に向く)。
// 位置と注視点が同じ所なら回転はそのまま
void aim_lights(Scene& scene);

// ワールドの値にしたライト
struct ShadeLight {
    LightType type = LightType::Directional;
    Vec3 radiance{1.0f, 1.0f, 1.0f};  // 色 (リニア) × 強さ
    Vec3 position;                    // ワールド
    Vec3 forward{0.0f, 0.0f, 1.0f};   // 照らす向き (長さ 1)
    // エリア: 面の中心から右端・上端までのベクトル (ワールド。長さ = 幅・高さの半分)。
    // 配光を使うポイント・スポット: 右・上の向き (長さ 1)
    Vec3 half_right{150.0f, 0.0f, 0.0f};
    Vec3 half_up{0.0f, -100.0f, 0.0f};
    bool disc = false;
    LightFalloff falloff = LightFalloff::None;
    float radius = 500.0f;
    float falloff_distance = 1500.0f;
    // スポット: 光の軸からの角度の cos。outer の外は 0、inner の内は 1
    float cos_outer = 0.0f;
    float cos_inner = 1.0f;
    // 影 (S4-6、shadow.hpp)。shadows: 影を落とす (kMaxShadowLights まで)。darkness: 0〜1。
    // source_radius: 光る所の半径 (ワールド。エリアは面の大きさを足した値)。ディレクショナルは 1 離れた所のぼけ (tan)
    bool shadows = false;
    float shadow_darkness = 1.0f;
    float source_radius = 0.0f;
    float caustics = 1.0f;  // クリスタルを通った光の強さ (0 なら作らない。light_caustics.hpp)
    float fog = 1.0f;       // 霧を照らす強さ (M2-54)
    // 配光 (M2-23)。resolve_lights は使うファイルだけを入れる。描く側が読んで profile に入れる (読めなければ null = 配光なし)
    AssetPath ies;
    std::shared_ptr<const LightProfile> profile;
};

struct LightRig {
    std::vector<ShadeLight> lights;  // 環境光のほか (最大 kMaxLights)
    Vec3 ambient{0.0f, 0.0f, 0.0f};  // 環境光の合計 (リニア)
    int dropped = 0;                 // kMaxLights を超えて使わなかった数
    int shadow_dropped = 0;          // 影を落とす設定だが kMaxShadowLights を超えて影なしにした数
    bool fallback = false;           // ライトが無いので既定のキーライトを入れた
    bool sun = false;                // lights の先頭が大気の太陽 (M2-22)
};

// ディレクショナルライトの「影の拡散」の基準の距離 (物からこの距離の所で、ぼけの半径が拡散の値になる)
inline constexpr float kDirectionalDiffusionDistance = 1000.0f;

// その瞬間のシーン (evaluate の結果) のライトを集める。見えないもの (自分か親が非表示) は照らさない
LightRig resolve_lights(const Scene& scene);

// 距離による減衰 (0〜1)
float light_falloff(const ShadeLight& light, float distance);

// 点 p (ワールド)・法線 n・視線 v (表面から視点へ)・粗さで、light がその点に届ける光。届かなければ radiance = 0
text3d::DirectLight sample_light(const ShadeLight& light, Vec3 p, Vec3 n, Vec3 v, float roughness);

// 新しく足すライトの「影の拡散」(px。M2-24)。エリアは面の大きさで柔らかくなるので 0
float new_light_shadow_diffusion(LightType type);

// ライトのオブジェクトを足す (種類ごとの既定の場所・向き)。足した id
std::string add_light(Scene& scene, LightType type);

}  // namespace scene3d
