#pragma once
// B方式 (自前 D3D11 描画) のレンダラ
//
// 本体の object 画像 (get_image_texture2d) から ID3D11Device を取り、自前の MSAA + 深度バッファに
// メッシュを描いてから、object 画像へ書き戻す。手順は SDK サンプル MediaObject.cpp の case 3 を拡張したもの。
//
// 本体のデバイスコンテキストの状態 (シェーダ・レンダーターゲット・ビューポートなど) は描画の前後で退避・復元する。
//   - Swap   : ID3D11DeviceContext1::SwapDeviceContextState で丸ごと入れ替える (既定)
//   - Manual : このレンダラが触るスロットだけを Get して Set し直す (Swap が使えない環境の予備)
// どちらでも、描画の前後で主要な状態を比べて「本体の状態が変わっていないか」を報告する (検証 #9)。
#include <d3d11_1.h>
#include <wrl/client.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "text3d/atmosphere.hpp"
#include "text3d/bloom.hpp"
#include "text3d/camera.hpp"
#include "text3d/caustics.hpp"
#include "text3d/copies.hpp"
#include "text3d/environment.hpp"
#include "text3d/fog.hpp"
#include "text3d/motes.hpp"
#include "text3d/volume.hpp"
#include "text3d/mesh.hpp"
#include "text3d/pbr.hpp"
#include "text3d/refraction.hpp"
#include "text3d/shine.hpp"
#include "text3d/side_groove.hpp"
#include "text3d/surface_pattern.hpp"
#include "text3d/gradient.hpp"
#include "text3d/letter_material.hpp"
#include "text3d/material_draw.hpp"
#include "text3d/parallax.hpp"
#include "text3d/iridescence.hpp"
#include "text3d/text_glow.hpp"
#include "text3d/ambient_occlusion.hpp"
#include "text3d/depth_of_field.hpp"
#include "text3d/text_animator.hpp"
#include "text3d/texture_map.hpp"
#include "ray_scene.hpp"
#include "texture_cache.hpp"

namespace text3d::win {

inline constexpr int kMaxTextureSize = 16384;  // D3D11 のテクスチャの上限 (内部の大きさもこれまで)

// GPU に渡す頂点。face = FaceGroup | (段番号 << 8) | (縁の番号 << 16) | (透明度 << 24)。
// 透明度は 0 = 不透明、255 = 透明 (文字アニメの不透明度。scene.hlsl の face_alpha)
struct GpuVertex {
    float px, py, pz;
    float nx, ny, nz;
    std::uint32_t face;
    float rx, ry, rz;    // 文字アニメで動かす前の位置 (MeshVertex::rest)。模様・グラデーションに使う
    float glyph_box[4];  // 文字の外接矩形 (lo.x, lo.y, hi.x, hi.y)。グラデーションの「文字ごと」に使う
    std::uint32_t letter;  // 文字列での位置 (MeshVertex::letter)。文字ごとの質感に使う
    float u, v;            // 画像の座標 (MeshVertex::uv。M1-4)
};

// 要素を 0 で埋めずに確保するアロケータ (大きなモデルの頂点は 1GB を超えることがあり、0 で埋めるだけで数百 ms かかる。
// 中身はすぐ全部書く)
template <class T>
struct NoInitAllocator : std::allocator<T> {
    using value_type = T;
    template <class U>
    struct rebind {
        using other = NoInitAllocator<U>;
    };
    NoInitAllocator() noexcept = default;
    template <class U>
    NoInitAllocator(const NoInitAllocator<U>&) noexcept {}
    template <class U>
    void construct(U* p) noexcept(std::is_nothrow_default_constructible_v<U>) {
        ::new (static_cast<void*>(p)) U;  // 既定の初期化 (GpuVertex は何も書かない)
    }
    template <class U, class... Args>
    void construct(U* p, Args&&... args) {
        ::new (static_cast<void*>(p)) U(std::forward<Args>(args)...);
    }
};
using GpuVertices = std::vector<GpuVertex, NoInitAllocator<GpuVertex>>;

GpuVertices to_gpu_vertices(const TriangleList& tris);
// 形全体 (文字 → 縁取り、それぞれ側面 → 面の順。concat_triangles と同じ並び) を、つなげた写しを作らずに直す。
// 大きな形 (モデル) は CPU のコアに分けて直す
GpuVertices to_gpu_vertices(const TextMesh& mesh);
// 頂点を共有する形 (読み込んだモデル、ExtrudedGlyph::indices) があれば、頂点は共有したまま直し、indices に三角形の番号
// (3 つずつ) を入れる (S4-8。大きなモデルで頂点のメモリが約 1/3)。無ければ indices は空で、上と同じ 3 頂点ずつの並び
GpuVertices to_gpu_vertices(const TextMesh& mesh, std::vector<std::uint32_t>& indices);
// 上と同じに直し、塊に質感の番号がある形 (読み込んだモデル) は質感の範囲 (core の material_ranges。番号があれば番号の位置) も返す。
// 無ければ ranges は空 (頂点の面の枠で質感を決める)
GpuVertices to_gpu_vertices(const TextMesh& mesh, std::vector<std::uint32_t>& indices, std::vector<MaterialRange>& ranges);
// 3 頂点ずつの並び (indices が空) を、全部の値が同じ頂点を 1 つにまとめて番号で引く並びに直す (三角形の順は変えない)。
// 変形のために細かく切った形 (M2-28) は隣り合う三角形が多く、頂点シェーダの仕事が約 1/4〜1/6 になる
void share_vertices(GpuVertices& vertices, std::vector<std::uint32_t>& indices);

// シェーダの用意 (ビルド時のものを読む。無ければコンパイルする。shader_code.hpp) を裏のスレッドで始める
// (プロセスで 1 回。起動時に呼ぶと最初の描画で待たない)
void warm_up_shaders();
// シェーダーの種類 (M2-26。トゥーンなど) も描く版の用意を裏のスレッドで始める (プロセスで 1 回)。
// 標準だけのプロジェクトで無駄に作らないよう、エディタを開いたときに呼ぶ (呼ばなくても、使うときに作る)
void warm_up_style_shaders();
// レイトレーシング (M2-34) のシェーダの用意を裏のスレッドで始める (プロセスで 1 回。コンパイルすると数秒かかるので、使うシーンを開いたときに呼ぶ)
void warm_up_ray_shaders();
// クリスタルの中を通る光 (M2-35) のシェーダも同じ。ready: 作り終えたか (まだ始めていなければ始める)
void warm_up_crystal_shaders();
bool crystal_shaders_ready();
// 映り込み (M2-39) のシェーダも同じ
void warm_up_reflection_shaders();
bool reflection_shaders_ready();
// 霧 (M2-54) のシェーダも同じ
void warm_up_fog_shaders();
bool fog_shaders_ready();
// 煙・雲 (M2-55) のシェーダも同じ
void warm_up_volume_shaders();
bool volume_shaders_ready();
// 空気中の浮遊物 (M2-56) も同じ
void warm_up_motes_shaders();
bool motes_shaders_ready();

// 半透明の文字 1 つ分の頂点の範囲。描くときに奥から順に並べ、文字ごとに「深度だけ → 色」の 2 回描く
struct TranslucentRange {
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    Vec3 center;  // オブジェクト座標での文字の中心
    Bounds bounds;  // オブジェクト座標での文字の範囲 (屈折で写しを取り直すか決める。M1-6)
};

// 文字アニメの結果 (不透明 → 半透明の順) を GPU の頂点にする。半透明の文字は face に透明度を入れ、範囲を ranges に返す
GpuVertices to_gpu_vertices(const AnimatedTextMesh& mesh, std::vector<TranslucentRange>& ranges);
// 四角形リスト (core の make_uv_sphere など) を三角形 2 枚ずつに分けて変換する。頂点順の規約は保つ
GpuVertices quads_to_gpu_vertices(const QuadList& quads);

enum class StateGuard : int { Swap = 0, Manual = 1 };

// 変形 1 つ (S6-5。core の scene3d::DeformOp と同じ値。plugin/render は scene3d に依存しないので写す)。
// type: 0 曲げ, 1 ねじり, 2 先細り, 3 波打ち, 4 ノイズ。式は deform.hlsl の apply_deform (core の apply_deform を写したもの)
inline constexpr int kMaxMeshDeforms = 8;
struct MeshDeform {
    int type = 0;
    Vec3 axis, u, v, center;
    float lo = 0.0f, hi = 0.0f, base = 0.0f, length = 1.0f;
    float amount = 0.0f, freq = 0.0f, phase = 0.0f;
};

// 質感 1 つの画像 (M1-5)。maps[i].on のスロットの画像を files[i] から探す (前から順に。色かデータかは TextureKind で決まる)
struct MaterialTextures {
    TextureMaps maps{};
    // 切り抜き・半透明のとき、画像の不透明度をどう使うか (質感の値)
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float opacity = 1.0f;
    float alpha_cutoff = 0.5f;
    UvProjection projection = UvProjection::Uv;
    struct File {
        std::vector<std::wstring> paths;  // 探す順
        int image = -1;                   // 0 以上なら、モデルに埋め込まれた画像の番号 (M1-9)
        std::shared_ptr<const TextureRequest> loaded;  // 先に読んだもの (preload_texture)。あれば上の 2 つは見ない (M2-71)
    };
    std::array<File, kTextureKindCount> files;
};

struct DrawItem {
    const GpuVertices* vertices = nullptr;  // 内容が変わったら version を変える
    // 三角形の番号 (3 つずつ。vertices と同じ version)。null か空なら vertices を 3 頂点ずつ描く。
    // 番号で描くもの (読み込んだモデル) は半透明の範囲 (translucent) を持たないこと
    const std::vector<std::uint32_t>* indices = nullptr;
    std::uint64_t version = 0;                         // 頂点バッファを作り直すかどうかの判断に使う
    const void* cache_key = nullptr;                   // 頂点バッファのキャッシュの持ち主 (インスタンスなど)
    Mat4 world;
    // 半透明の範囲 (null か空なら全部不透明)。範囲は不透明な頂点より後ろに置くこと: 先頭の範囲の first までを不透明として描く
    const std::vector<TranslucentRange>* translucent = nullptr;
    // このメッシュの質感。null なら FrameParams::materials (3Dシーンで追加: オブジェクトごとに質感が違うため)
    const MeshMaterials* materials = nullptr;
    // 質感の範囲 (M1-2。読み込んだモデル: to_gpu_vertices が返したもの。vertices と同じ version)。null か空なら頂点の面の枠
    // (materials) で質感を決める。範囲の質感の値は range_materials[MaterialRange::material] (36 個目までは materials の枠と同じ値)
    const std::vector<MaterialRange>* ranges = nullptr;
    const std::vector<PbrMaterial>* range_materials = nullptr;
    // 文字の質感の効果 (FrameParams のシャイン・模様・グラデーションなど) を当てるか。基本図形は false (S4-2)
    bool text_effects = true;
    // 後ろに重ねて描く (乗算済みαで混ぜる)。後ろが透けて見える質感のもの。不透明なものの後に奥から並べること (S4-2)。
    // 半透明 (AlphaMode::Blend) の質感の範囲は、これに関わらず不透明の範囲の後に乗算済みαで重ねる (M1-2)
    bool blend = false;
    // ライトの影 (S4-6)。shadow_slices: 影を落とすスライスのビット (FrameParams::shadow_slices の番号。0 なら影を落とさない)。
    // receive_shadows: 影を受ける。shadow_only: 自分は見えず、受けた影の濃さだけをαで出す (影だけの床)
    std::uint64_t shadow_slices = 0;
    bool receive_shadows = true;
    bool shadow_only = false;
    // 変形 (S6-5)。頂点シェーダで上から順に掛ける (deform_count 0 ならなし)。deform_eps: 法線を求めるときにずらす距離
    std::array<MeshDeform, kMaxMeshDeforms> deforms{};
    int deform_count = 0;
    float deform_eps = 1.0f;
    // くり抜き・合体のグループの変形 (M2-17): 形の座標でなく、deform_to で移した座標で変形し、deform_from で戻す
    bool deform_in_group = false;
    Mat4 deform_to, deform_from;
    // 同じ変形を CPU で頂点に掛けるもの (位置と法線を書き換える)。レイトレーシングで描き、変形があるときに入れる (M2-34)
    std::function<void(Vec3&, Vec3&)> deform_vertex;
    ProjectionFrame projection;  // 平面・三面投影の範囲 (M1-4。形の座標)
    Bounds bounds;  // 動かした・変形した後の外接直方体 (ワールド。写しがあれば全部)。後ろの物の屈折で写しを取り直すか決める (M1-6)
    // 写し (散布 M2-49): この物を、行列を変えて何度も描く (変形した後・world の前に掛ける)。null なら 1 つだけ
    std::shared_ptr<const CopyList> copies;
    Bounds copy_box;  // 写し 1 つ分の、変形した後の形が必ず入る箱 (形の座標)。画面の外の写しを省き、奥行きの順に並べるため
};

// ライト 1 つ (core の scene3d::ShadeLight と同じ値。plugin/render は scene3d に依存しないので写す)。
// type: 0 ディレクショナル, 1 ポイント, 2 スポット, 3 エリア。falloff: 0 なし, 1 なめらか, 2 逆 2 乗
inline constexpr int kMaxSceneLights = 32;
// 影のスライス (core の scene3d::ShadowSlice と同じ値)。影を落とすライト 8 個 × ポイントの 6 面まで
inline constexpr int kMaxShadowSlices = 48;
struct SceneShadowSlice {
    Mat4 view_proj;  // ワールド → スライスのクリップ
    float near_z = 1.0f;
    float far_z = 1000.0f;
    float scale = 1.0f;  // 正射影: 幅 (ワールド)、透視: 2 × tan(画角の半分)
    bool ortho = false;
    bool empty = false;  // 何も写らない (描かない。調べると影なし)
};
struct SceneLight {
    int type = 0;
    Vec3 radiance{1.0f, 1.0f, 1.0f};
    Vec3 position;
    Vec3 forward{0.0f, 0.0f, 1.0f};
    Vec3 half_right;
    Vec3 half_up;
    bool disc = false;
    int falloff = 0;
    float radius = 0.0f;
    float falloff_distance = 0.0f;
    float cos_outer = 0.0f;
    float cos_inner = 1.0f;
    // 影 (S4-6): 最初のスライス (-1 なら影なし)・暗さ (0〜1)・光る所の半径 (ディレクショナルは tan)
    int shadow_first = -1;
    float shadow_darkness = 1.0f;
    float source_radius = 0.0f;
    // 配光 (M2-23): FrameParams::light_profiles の番号 (-1 なら使わない)。使うときは half_right・half_up が右・上の向き (長さ 1)
    int profile = -1;
    float fog = 1.0f;  // 霧を照らす強さ (M2-54)
};

// クリスタルを通った光の絵 1 枚 (M2-37。core の scene3d::plan_caustics)
struct SceneCaustics {
    CausticFrame frame;
    int light = 0;          // FrameParams::lights の番号
    float strength = 1.0f;  // 光の強さ (ライトの「集光模様」)
};

// 煙・雲 1 つ (M2-55。core/include/text3d/volume.hpp・docs/m2-volume.md)
struct SceneVolume {
    VolumeParams params;
    Mat4 world, local;             // 物の座標 (範囲の真ん中が原点) → ワールドと、その逆
    Vec3 color{1.0f, 1.0f, 1.0f};  // 散らす光に掛ける色 (リニア)
    float light = 1.0f;            // ライトの光を散らす強さ
    float anisotropy = 0.0f;       // 散らす向きの偏り (FogParams と同じ)
    float shadow = 1.0f;           // 自分の影の濃さ
    Vec3 ambient;                  // 周りから来る光 (リニア。color を掛ける)
    Vec3 glow;                     // 光る色 (リニア)
};

// 空気中の浮遊物の質感 (M2-56。core/include/text3d/motes.hpp・docs/m2-volume.md)。motes.hlsl の MoteLook と同じ並び
struct MoteLook {
    Vec3 color{1.0f, 1.0f, 1.0f};  // 散らす光に掛ける色 (リニア)
    float light = 1.0f;            // ライトの光を散らす強さ
    Vec3 ambient;                  // 周りから来る光 (リニア。color を掛ける)
    float anisotropy = 0.0f;       // 散らす向きの偏り (FogParams と同じ)
    Vec3 glow;                     // 光る色 (リニア)
    float soft = 0.0f;             // 粒のぼかし (0〜1)
};

// 配光の表 (core の scene3d::LightProfile)。全部同じ大きさにする。id が同じなら送り直さない。texels は描き終わるまで持つこと
struct LightProfileImage {
    std::uint64_t id = 0;
    int width = 0;
    int height = 0;
    const float* texels = nullptr;
};

struct FrameParams {
    Mat4 view_proj;
    Vec3 eye;
    // 文字と縁取りの、前面・ベベル・側面・背面ごとの質感 (core/include/text3d/pbr.hpp)
    MeshMaterials materials;
    // 環境マップ。null なら既定のスタジオ環境 (default_environment())。
    // 中身を変えたら別のオブジェクトを渡すこと (ポインタが変わったときだけ GPU へ送り直す)
    const EnvMips* environment = nullptr;
    float exposure = 1.0f;
    float env_rotation_deg = 0.0f;
    float env_intensity = 1.0f;
    EnvAdjust env_adjust;  // 環境の詳しい調節 (M2-21)
    // 環境を背景に描く (M2-20)。opacity 0 なら描かない。blur: 0 = くっきり〜1 = 粗さ 1 と同じぼけ、
    // brightness: 環境の明るさに掛ける。質感 (view_mode 0) のときだけ
    struct Background {
        float blur = 0.0f;
        float brightness = 1.0f;
        float opacity = 0.0f;
        // 環境の画像 (探す順)。あれば environment の解像度ではなく、画像のままの細かさ (横 kBackdropWidth まで) で描く。
        // 空か読めないときは environment を描く
        std::vector<std::wstring> files;
        // 大気の空 (M2-22)。あれば、くっきり描く所は environment を引き伸ばさず、画面の細かさで計算する。render の間だけ使う
        const AtmosphereSky* sky = nullptr;
    } background;
    // ライト (最大 kMaxSceneLights。3Dシーンで変更: 3Dtext のキーライト 1 つの代わり) と環境光 (リニア、拡散に足す)。
    // 空なら直接の光なし (環境だけ)。既定のキーライトは呼ぶ側 (scene3d::resolve_lights) で入れる
    std::vector<SceneLight> lights;
    std::vector<LightProfileImage> light_profiles;  // SceneLight::profile が指す配光 (同じ物は 1 つ)
    Vec3 ambient{0.0f, 0.0f, 0.0f};
    // ライトの影のスライス (最大 kMaxShadowSlices) と、その縦横 (px)。空なら影なし
    std::vector<SceneShadowSlice> shadow_slices;
    int shadow_resolution = 2048;
    int view_mode = 0;  // 0 質感, 1 法線, 2 面の種類, 3 UV チェッカー (M1-4)
    bool culling = true;
    bool tonemap = true;
    bool output_srgb = true;  // 出力を sRGB の曲線でエンコードする (本体の画像はガンマ済み・乗算済みα。docs/s4-color.md)
    int msaa = 4;  // 1/2/4/8。使えない値は下げる
    BloomParams bloom;  // ブルーム (core/include/text3d/bloom.hpp)。intensity 0 ならなし
    GlintParams glint;  // グリント (core/include/text3d/bloom.hpp)。intensity 0 ならなし
    ShineParams shine;  // シャイン (core/include/text3d/shine.hpp)。strength 0 ならなし
    float shine_center = 0.0f;  // 帯の中心 (shine_center(bounds, shine) で求めた値)
    SurfacePatterns patterns{};  // 傷や模様 (core/include/text3d/surface_pattern.hpp)。type None ならなし
    ColorGradient gradient;      // 多色グラデーション (core/include/text3d/gradient.hpp)。enabled false ならなし
    Vec2 gradient_lo, gradient_hi;  // 「文字列全体」の範囲 (TextMesh::letters_bounds の xy)
    // 縁取りごとのグラデーション ([i] = 縁取り i + 1)。縁取りの面では文字のグラデーションより優先する (core の GradientSet)。
    // 範囲はその縁取りの外接矩形 (TextMesh::layer_bounds[i + 1] の xy)
    std::array<ColorGradient, kEffectBorderLayers> border_gradients{};
    std::array<Vec2, kEffectBorderLayers> border_gradient_lo{}, border_gradient_hi{};
    // 縁取りの発光の強さ ([i] = 縁取り i + 1)。縁取りのグラデーションを当てた面はグラデーションの色で光る (core の GradientSet::border_glow)
    std::array<float, kEffectBorderLayers> border_glow{};
    // 文字ごとの質感 (core/include/text3d/letter_material.hpp)。letter_ids = letter_material_ids(文字列, letter_materials)。
    // 空なら変えない
    LetterMaterials letter_materials{};
    std::vector<std::uint8_t> letter_ids;
    IridescenceParams iridescence;  // 虹色の映り込み (core/include/text3d/iridescence.hpp)。strength 0 ならなし
    AoParams ao;                    // すき間の陰り (core/include/text3d/ambient_occlusion.hpp)。strength 0 ならなし
    // 投影のパラメータ (view_proj を作った perspective_px の値)。AO で深度から位置を戻すのに使う。0 なら AO なし
    float proj_focal_px = 0.0f;
    float proj_near = 1.0f;
    float proj_far = 100000.0f;
    // 高品質の縮小: 内部を出力の ssaa 倍 (1〜4) で描き、最後に縮める。core の supersample_scale で下げることがある。
    // view_proj・proj_focal_px は内部の大きさ (出力 × supersample_scale(ssaa, 出力の幅, 高さ, 16384)) で作ること
    int ssaa = 1;
    // 被写界深度 (core/include/text3d/depth_of_field.hpp)。blur 0 ならなし。blur は出力の px (エディタは表示の倍率を掛けて渡す)。
    // dof_focus_z は視点からピントまでの距離。深度から戻すのに proj_near/far を使う
    DofParams dof;
    float dof_focus_z = 1024.0f;
    // 高品質 (M2-25d): レンズの位置をずらして何回描くか (core の dof_lens_views)。1 以下なら 1 回だけ描いて深度からぼかす。
    // 2 以上のときは絵ごとに縁もずらすので、msaa・ssaa は 1 でよい
    int dof_views = 0;
    // レイトレーシング (M2-34。docs/m2-raytracing.md): 光線で描いて平均する回数。0 なら今までの描き方。質感 (view_mode 0) のときだけ。
    // 描くたびに縁もずらすので ssaa は 1 にすること。被写界深度があれば、dof_views の代わりにこの回数でレンズの位置をずらす
    int ray_passes = 0;
    // クリスタルの中を通る光 (M2-35。docs/m2-crystal.md): 0 = 表面だけから計算、1 = 標準、2 = 高品質。質感 (view_mode 0) で、
    // ray_passes が 0 のときだけ
    int crystal = 0;               // core の kCrystalOff など
    // 出力の枠 (M2-66。エディタの視点だけ): 描く先の中の、出力になる四角 (px)。width 0 なら描く先の全体が出力。
    // 画面の大きさに頼る計算 (ブルーム・グリント・網点・屈折のぼけ・霧の格子) は枠を基準にし、枠の外も同じ大きさで続ける
    struct OutputFrame {
        int x = 0, y = 0, width = 0, height = 0;
        bool own_glow = false;  // 枠の中のブルームとグリントは、枠の中の光だけで作る (出力と同じ。枠の外の光は入れない)
    } frame;
    bool crystal_moving = false;   // エディタで動かしている途中 (軽くする。映り込みも)
    bool wait_crystal = true;      // シェーダができるまで待つか。false なら、できるまで表面だけから計算する (RenderReport::crystal_pending)
    // 映り込み (M2-39。docs/m2-reflection.md): 金属・つやのある面に、ほかの物を映す。0 = 環境だけ、1 = 標準、2 = 高品質。
    // 質感 (view_mode 0) で、ray_passes が 0 のときだけ。シェーダを待つかは wait_crystal と同じ (RenderReport::reflection_pending)
    int reflection = 0;            // core の kReflectionOff など
    // クリスタルを通ったライトの光 (M2-37。集光模様と色の付いた影)。空なら、クリスタルの影はふつうの物と同じ濃さ
    std::vector<SceneCaustics> caustics;
    // 霧と光の筋 (M2-54。core/include/text3d/fog.hpp・docs/m2-volume.md)。params.density 0 なら霧なし。質感 (view_mode 0) のときだけ。
    // シェーダを待つかは wait_crystal と同じ (RenderReport::fog_pending)
    struct Fog {
        FogParams params;
        FogQuality quality = FogQuality::Standard;
        bool backdrop = true;  // 何も無い所にも敷く。false なら描いた物に掛かる分だけ
    } fog;
    // 煙・雲 (M2-55)。質感 (view_mode 0) のときだけ。同じ物は、並びの同じ番号で渡し続けると格子を使い回せる。
    // シェーダを待つかは wait_crystal と同じ (RenderReport::volume_pending)
    std::vector<SceneVolume> volumes;
    FogQuality volume_quality = FogQuality::Standard;
    // 空気中の浮遊物 (M2-56)。質感のときだけ。全部の浮遊物の粒を 1 つにまとめて、奥から並べたもの (sort_motes)。
    // シェーダを待つかは wait_crystal と同じ (RenderReport::motes_pending)
    std::vector<MoteDot> motes;
    std::vector<MoteLook> mote_looks;  // [MoteDot::look]
    // 煙・雲と粒を描く順 (air_passes)。before は render() の items の番号 (物の数以上なら最後)。不透明な物はそれより前に並んでいること
    std::vector<AirPass> airs;
    // 側面の溝 (core/include/text3d/side_groove.hpp)。[縁の番号 (0 = 文字, 1〜4 = 縁取り。5 本目からは 4 と同じ)]。
    // count 0 ならなし。底まで切った溝 (cut) の底は groove_inlays の質感。side_z は TextMesh::side_z (縁ごとの側面の奥行きの範囲)
    std::array<SideGrooveParams, kEffectBorderLayers + 1> side_grooves{};
    std::array<SideGrooveInlay, kEffectBorderLayers + 1> groove_inlays{};
    std::array<Vec2, kMaxBorderLayers + 1> side_z{};
    // 質感の画像 (M1-5)。PbrMaterial::textures = ここの番号 + 1。描く物が使う質感の分だけ読む
    std::vector<MaterialTextures> textures;
    TextGlowParams text_glow;       // 文字本体の発光。strength 0 ならなし。点滅 (text_glow_pulse) は掛けてから渡す
    StateGuard guard = StateGuard::Swap;
    bool measure_gpu = false;  // GPU の完了を待って時間を測る (重くなる)
    int measure_wait_ms = 500;  // その待つ時間の上限 (レイトレーシングは長く掛かるので使わない)。遅い PC の計測では長くする (M2-59)
};

struct RenderReport {
    bool ok = false;
    std::wstring error;
    int msaa_used = 0;
    int ssaa_used = 1;  // 高品質の縮小の倍率
    StateGuard guard_used = StateGuard::Swap;
    bool state_unchanged = true;
    std::wstring state_diff;  // 変わっていた状態の名前 (空なら変化なし)
    double gpu_ms = -1.0;     // measure_gpu のときだけ。測れなければ -1
    // CPU で描く命令を出し終えるまで (render() の始めから、GPU を待つ前まで)。重さの内訳 (S4-8)
    double submit_ms = 0.0;
    double wait_ms = 0.0;     // measure_gpu のとき、GPU の完了を待った時間
    std::size_t triangles = 0;
    std::size_t copies_in_view = 0;   // 視点の絵に描いた散布の写しの数 (画面の外は描かない。M2-52)
    // 初回・変化時のログ用
    D3D11_TEXTURE2D_DESC target_desc{};
    bool resources_recreated = false;
    double shader_compile_ms = -1.0;  // シェーダの用意を待った時間 (今回デバイスの物を作った場合だけ)
    double shader_build_ms = -1.0;    // シェーダの用意にかかった時間 (プロセスで 1 回。裏のスレッドの分も入る。ビルド時のものは読むだけ)
    double env_upload_ms = -1.0;      // 今回環境マップを GPU へ送った場合だけ (既定の環境を作る時間を含む)
    int shadow_slices = 0;            // 描いた影のスライスの数 (S4-6)
    int shadow_reused = 0;            // 前の絵のまま使った影のスライスの数 (M2-24)
    std::size_t shadow_triangles = 0; // 影のスライスに描いた三角形の数
    int scene_copies = 0;             // 後ろの物の屈折のために絵の写しを取った回数 (M1-6)
    int dof_views = 0;                // 被写界深度の高品質で描いた回数 (使わなければ 0。M2-25d)
    // レイトレーシング (M2-34)
    int ray_passes = 0;               // 描いて平均した回数 (使わなければ 0)
    int ray_tiles = 0;                // 1 回を何枚に分けて GPU へ渡したか
    double ray_pass_ms = -1.0;        // 最初の 1 回にかかった時間 (GPU の完了まで)
    double ray_mean_passes = -1.0;    // 物のある画素 1 つあたりの、実際に描いた回数の平均 (measure_gpu のときだけ。M2-36)
    double ray_surface_ms = -1.0;     // 2 回目の 1 回の内訳: 見える面を描く・光を集める (measure_gpu のときだけ。GPU の時間)
    double ray_trace_ms = -1.0;
    RayScene::Stats ray_scene;        // 光線で調べる形
    std::wstring ray_error;           // 使えずに今までの描き方で描いた理由
    // クリスタルの中を通る光 (M2-35)。使えないときは表面だけから計算した絵になる
    int crystals = 0;                 // 光を追った回数 (物の数 × 描いた絵の数)
    bool crystal_pending = false;     // シェーダを作っている途中 (wait_crystal が false のとき)
    std::wstring crystal_error;       // 使えなかった理由
    // 映り込み (M2-39)。使えないときは環境だけが映る
    int reflections = 0;              // 光線で調べた回数 (不透明な物はまとめて 1 回、透ける物は 1 つずつ)
    bool reflection_pending = false;  // シェーダを作っている途中
    std::wstring reflection_error;    // 使えなかった理由
    // クリスタルを通ったライトの光 (M2-37)
    int caustics = 0;                 // 使った絵の数 (ライトの数)
    int caustics_drawn = 0;           // そのうち、今回描いた数 (前の絵のまま使えれば 0)
    std::wstring caustic_error;       // 使えずに、ふつうの影で描いた理由
    // 霧 (M2-54)
    int fog_cells = 0;                // 格子の点の数 (使わなければ 0)
    bool fog_pending = false;         // シェーダを作っている途中 (wait_crystal が false のとき)
    std::wstring fog_error;           // 使えずに、霧なしで描いた理由
    // 煙・雲 (M2-55)
    int volumes = 0;                  // 描いた数
    int volumes_built = 0;            // そのうち、濃さの格子を作り直した数 (形・ムラが同じなら前のまま)
    bool volume_pending = false;      // シェーダを作っている途中
    std::wstring volume_error;        // 使えずに、煙・雲なしで描いた理由
    // 空気中の浮遊物 (M2-56)
    int motes = 0;                    // 描いた粒の数
    bool motes_pending = false;       // シェーダを作っている途中
    std::wstring motes_error;         // 使えずに、浮遊物なしで描いた理由
    // 質感の画像 (M1-5)
    int textures = 0;                 // 使った画像の数 (スロットの数)
    TextureStats texture_stats;       // 今回読んだ・送った数と時間
    UINT backdrop_width = 0;          // 背景に描いた画像の横 (px)。背景に出していない・用意してある環境なら 0
    // 読めなかった画像: FrameParams::textures の番号・スロット・理由
    struct TextureError {
        std::size_t set = 0;
        TextureKind kind = TextureKind::BaseColor;
        std::wstring reason;
    };
    std::vector<TextureError> texture_errors;
};

// 既定のスタジオ環境 (= preset_environment(EnvPreset::Studio))。
// 初めて呼んだときに作る (数百 ms)。スレッド安全
const EnvMips& default_environment();
// 用意してある環境 (core の make_preset_environment + prefilter_environment)。種類ごとに初めて呼んだときに作る。スレッド安全
const EnvMips& preset_environment(EnvPreset preset);
inline constexpr int kEnvWidth = 1024;  // 環境マップの横 (鏡の映り込みの細かさ)
// 読み込んだ画像から環境を作る (横 width に作り直してプリフィルタ。数百 ms)。空の画像なら null
std::shared_ptr<const EnvMips> environment_from_image(const EnvImage& image, int width = kEnvWidth);

// 最後に描いた絵の深度 (D32 を R32_FLOAT で読む SRV)。samples > 1 なら Texture2DMS。
// エディタの視点のグリッドを物の奥行きで隠すのに使う (12/22)。描き直すまで有効
struct DepthView {
    ID3D11ShaderResourceView* srv = nullptr;
    UINT width = 0;
    UINT height = 0;
    int samples = 1;
};

class Renderer {
public:
    // target: 本体の object 画像 (書き込み先)。サイズはそのまま描画の解像度になる
    bool render(ID3D11Texture2D* target, const std::vector<DrawItem>& items, const FrameParams& params,
                RenderReport& report);

    // デバイスの情報 (ログ用)。render() の後に有効
    std::wstring device_summary() const { return device_summary_; }
    // 最後に描いた絵の深度 (まだ描いていなければ srv が null)
    DepthView depth_view() const { return {depth_srv_.Get(), width_, height_, msaa_ > 1 ? msaa_ : 1}; }

    void forget(const void* cache_key);  // インスタンスの破棄時に頂点バッファを捨てる
    void reset();

private:
    struct MeshBuffer {
        std::uint64_t version = 0;
        std::uint64_t serial = 0;  // 頂点バッファを作るたびに変わる番号 (使い回さない。影のスライスの使い回しの判断)
        Microsoft::WRL::ComPtr<ID3D11Buffer> vb;
        UINT count = 0;
        Microsoft::WRL::ComPtr<ID3D11Buffer> ib;  // 三角形の番号 (DrawItem::indices があるときだけ)
        UINT index_count = 0;
        // 三角形を面の枠の順に並べた番号 (M1-2。枠ごとに描き方が違うときだけ作る。先頭から slot_limit 要素まで)
        bool slot_ready = false;
        UINT slot_limit = 0;
        Microsoft::WRL::ComPtr<ID3D11Buffer> slot_ib;
        std::array<std::uint32_t, kMeshMaterialSlots + 1> slot_start{};
        std::uint64_t slot_present = 0;
        // 半透明の文字の三角形を、文字ごとに面の枠の順に並べた番号 (M1-5。letters_need_slots のときだけ作る)
        bool letters_ready = false;
        Microsoft::WRL::ComPtr<ID3D11Buffer> letters_ib;
        std::vector<std::array<std::uint32_t, kMeshMaterialSlots + 1>> letters_start;  // DrawItem::translucent の順。番号の位置
    };
    // 1 つの DrawItem の描く範囲 (M1-2)。limit: 不透明に描く要素の数 (半透明の文字の前まで)
    struct ItemPlan {
        std::vector<DrawSegment> segments;  // 描く順 (見えない範囲は無い)
        bool any_hidden = false;            // 見えない範囲があった (影も範囲ごとに描く)
        bool letters_cull = true;           // 半透明の文字を裏面カリングで描く (枠ごとに描かないとき)
        bool any_clip = false;              // 画像で切り抜く範囲があった (影も範囲ごとに描く。M1-5)
        bool refract = false;               // 後ろの物を屈折させる質感がある (M1-6)
        float refract_reach = 0.0f;         // 屈折した先が届く距離 (一番厚い質感の厚み)
        bool styled = false;                // 面の枠の質感に、標準でないシェーダーの種類がある (M2-26)
        bool any_styled = false;            // 上か、範囲ごとの質感 (モデル) にある
        bool reflect = false;               // ほかの物が映り込む質感がある (M2-39)
        bool letters_by_slot = false;       // 半透明の文字を面の枠ごとに描く (letters_need_slots。M1-10)
        SlotStates states{};                // 面の枠ごとの描き方
        UINT limit = 0;
    };

    bool ensure_device(ID3D11Device* device, RenderReport& report);
    bool ensure_targets(UINT width, UINT height, int msaa, RenderReport& report);
    // 頂点バッファ (と番号のバッファ) を用意する。作れなければ null
    MeshBuffer* vertex_buffer(const DrawItem& item, RenderReport& report);
    void bind_mesh(ID3D11DeviceContext* ctx, const MeshBuffer& mb);
    // 用意したバッファを入力に置いて描く (番号があれば DrawIndexed)。描いた頂点 (番号) の数
    UINT draw_mesh(ID3D11DeviceContext* ctx, const MeshBuffer& mb, UINT count_limit);
    // 描く範囲を決める (面の枠の描き方が違えば、枠の順の番号を作る)
    ItemPlan plan_item(const DrawItem& item, MeshBuffer& mb, const FrameParams& params);
    bool ensure_slot_order(const DrawItem& item, MeshBuffer& mb, UINT limit);
    // 範囲 1 つを描く (入力のバッファは置いてあること)。sorted なら枠の順の番号で
    void draw_segment(ID3D11DeviceContext* ctx, const MeshBuffer& mb, const DrawSegment& seg);
    bool ensure_environment(const EnvMips& env, RenderReport& report);
    bool ensure_light_profiles(const std::vector<LightProfileImage>& profiles, RenderReport& report);
    struct BloomLevel {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        UINT width = 0, height = 0;
    };
public:
    // bloom.hlsl の cbuffer Bloom と同じ並び (64 バイト)
    struct GlowConstants {
        float src_size[2];
        float dst_size[2];
        float threshold;
        float knee;
        float scatter;
        float pad;
        float streak_dir[2];
        float streak_step;
        float streak_atten;
        float streak_gain;
        std::int32_t glint_radius;
        float pad2[2];
    };

    // dof.hlsl の cbuffer Dof と同じ並び (112 バイト)
    struct DofConstants {
        float full_size[2];
        float small_size[2];
        float layer_size[2];
        float near_z;
        float far_z;
        float focus_z;
        float blur;
        float focus_range;
        float falloff;
        float to_small;
        std::uint32_t factor;
        float dir[2];
        std::int32_t span;
        std::uint32_t backdrop;
        float lens;
        float near_scale;
        float limit;
        float empty_radius;
        float rim;
        std::int32_t max_rings;
        float sharp;
        float soft;
        float max_alpha;
        std::uint32_t favor_small;
    };

    // scene.hlsl の cbuffer Lens と同じ並び
    struct LensConstants {
        float slabs[kDofMaxLensSlabs][4];
        float at[2];
        float jitter[2];
    };

    // background.hlsl の cbuffer Background と同じ並び (160 バイト)
    struct BackgroundConstants {
        float center[3];
        float level;
        float right[3];
        float scale;
        float down[3];
        float opacity;
        float size[2];
        float inv_average;
        float contrast;
        float tint[3];
        float saturation;
        std::uint32_t colors;
        std::uint32_t sky;
        float sun_side[2];
        float sun[3];
        float sky_gain;
        float disc[3];
        float disc_radius;
        float ground[3];
        float pad0;
        float haze[3];
        float pad1;
    };

    // ao.hlsl の cbuffer Ao と同じ並び (32 バイト)
    struct AoConstants {
        float size[2];
        float focal;
        float near_z;
        float far_z;
        float radius;
        float bias;
        float strength;
    };

private:
    static constexpr std::size_t kGlintTextures = 6;  // 明るい所・横の最大・間引いた光源・作業 2 枚・筋の合計
    // mips > 1 なら、書いた後に GenerateMips で段々に縮めた絵を作れる
    HRESULT create_level(UINT w, UINT h, DXGI_FORMAT format, BloomLevel& lv, UINT mips = 1, UINT bind = 0);
    // 出力の枠 (内部の px)。無ければ全体
    struct InnerFrame {
        UINT x = 0, y = 0, width = 0, height = 0;
    };
    InnerFrame inner_frame(const FrameParams& params) const;
    // ブルームとグリントの絵 1 組。枠の外まで描くときは、全体と枠の 2 組を使う (M2-66)
    struct GlowTargets {
        std::vector<BloomLevel> down;   // 縮小 (1/2, 1/4, …)
        std::vector<BloomLevel> up;     // 拡大して重ねた結果 (段の数 - 1)
        std::vector<BloomLevel> glint;  // グリント (1/2 の大きさ、kGlintTextures 枚)
    };
    // 光らせる絵と、長さの基準にする出力の大きさ (内部の px)
    struct GlowSource {
        ID3D11ShaderResourceView* srv = nullptr;
        UINT width = 0, height = 0;
        UINT frame_width = 0, frame_height = 0;
    };
    bool ensure_bloom(GlowTargets& to, UINT width, UINT height, int levels, RenderReport& report);
    bool ensure_glint(GlowTargets& to, UINT width, UINT height, RenderReport& report);
    void begin_glow_passes(ID3D11DeviceContext* ctx);
    void glow_pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, ID3D11ShaderResourceView* t0, ID3D11ShaderResourceView* t1,
                   UINT src_w, UINT src_h, const BloomLevel& dst, GlowConstants c, ID3D11BlendState* blend);
    void end_glow_passes(ID3D11DeviceContext* ctx);
    ID3D11ShaderResourceView* run_bloom(ID3D11DeviceContext* ctx, const FrameParams& params, const GlowSource& image, GlowTargets& to, RenderReport& report);
    ID3D11ShaderResourceView* run_glint(ID3D11DeviceContext* ctx, const FrameParams& params, const GlowSource& image, GlowTargets& to, RenderReport& report);
    // 仕上げ: 光 (ブルーム・グリント) を足し、トーンマップして target へ書く
    void finish_image(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, const FrameParams& params, RenderReport& report);
    void post_pass(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, const FrameParams& params, const InnerFrame& area,
                   ID3D11ShaderResourceView* bloom, ID3D11ShaderResourceView* glint);
    bool ensure_ao(RenderReport& report);
    void run_ao(ID3D11DeviceContext* ctx, const FrameParams& params, ID3D11RenderTargetView* target, RenderReport& report);
    bool ensure_dof(UINT layer_w, UINT layer_h, UINT tile_w, UINT tile_h, RenderReport& report);
    // view があれば、その区切りの形でぼかす (dof は dof_view_params の値)
    void run_dof(ID3D11DeviceContext* ctx, const FrameParams& params, const DofParams& dof, const DofLensView* view, RenderReport& report);
    // 被写界深度の高品質 (M2-25d): レンズの位置をずらした絵 1 枚の描き方
    struct LensDraw {
        std::vector<DofLensSlab> slabs;
        Vec2 at;            // レンズの位置 (ぼけの半径 1 px あたりの、クリップ座標のずれ)
        Vec2 jitter;        // クリップ座標
        float reach = 0.0f;  // 一番大きいぼけの半径 (出力の px)
        Vec2 margin;         // どの回でも、絵がこれより大きくはずれない幅 (クリップ座標、w に対する割合)
    };
    bool ensure_lens(RenderReport& report);
    void draw_lens_views(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                         const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                         RenderReport& report);
    // レイトレーシング (M2-34): 今描いている 1 回
    struct RayPass {
        int index = 0;
        int passes = 1;
        int tiles = 1;            // 光を集める所を、縦横それぞれ何枚に分けて GPU へ渡すか
        int band = 0, bands = 1;  // 見える面を描く所を、横長の帯に分けたときの今の帯と数
        ID3D11ShaderResourceView* hide = nullptr;  // もう描かない画素 (0 より大きい所。M2-36)。無ければ全部描く
        ID3D11Query* hidden = nullptr;             // この回で、描かない画素の数を数える
        bool timed = false;                        // この回で、内訳の時間を計る
    };
    bool ensure_ray_shaders(std::wstring& error);
    bool ensure_ray_targets(std::wstring& error);
    // 光線を詰め直しながら追うための入れ物 (M2-36。raytrace.hlsl の csraylist・csraytrace)
    struct RayQueue {  // 光線の並び。size = DispatchIndirect の引数 (4 × 3 バイト) と、並んだ数
        Microsoft::WRL::ComPtr<ID3D11Buffer> list, size;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> list_srv, size_srv;
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> list_uav, size_uav;
    };
    struct RayQueues {
        std::array<RayQueue, 2> queue;
        Microsoft::WRL::ComPtr<ID3D11Buffer> paths;  // 途中まで追った光線 (1 本 64 バイト)
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> paths_uav;
        UINT capacity = 0;  // paths に入る数
        std::array<BloomLevel, 2> light;  // 集めた光。[0] = 鏡の向き、[1] = 拡散か屈折
        std::array<Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>, 2> light_uav;
    };
    bool ensure_ray_queues(std::wstring& error);
    // 光線で調べる形と質感を用意する
    bool prepare_rays(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<ItemPlan>& plans, const FrameParams& params,
                      const std::vector<MeshBuffer*>& buffers, RenderReport& report);
    bool put_ray_constants(ID3D11DeviceContext* ctx, const FrameParams& params, const RayPass& ray);
    void trace_rays(ID3D11DeviceContext* ctx, const FrameParams& params);
    // クリスタルの中を通る光 (M2-35)
    static bool traces_crystals(const FrameParams& params);
    bool ensure_crystal(const FrameParams& params, RenderReport& report);
    void release_crystal();
    // 物 1 つ (items の index 番目) の写る所の光を crystal_light_ に書き、t19 に置く。描く先・シェーダは変わったままになる
    void trace_crystal(ID3D11DeviceContext* ctx, std::size_t index, const DrawItem& item, const FrameParams& params, RenderReport& report);
    // 映り込み (M2-39)
    static bool traces_reflections(const FrameParams& params);
    bool ensure_reflection(const FrameParams& params, RenderReport& report);
    void release_reflection();
    // reflect_position_・reflect_normals_ に書いてある面から光線を出して、映った物の色を reflect_seen_ に書く。rect: 調べる範囲
    void trace_reflection(ID3D11DeviceContext* ctx, const ScreenRect& rect, const FrameParams& params, RenderReport& report);
    HRESULT ensure_depth_copy();  // 絵の写し (copy_scene) と同じときの深度の入れ物
    // クリスタルを通ったライトの光 (M2-37) を caustic_map_ に描く。前と同じ場面なら描き直さない。effects: 文字の質感の効果の値
    // (同じ場面かを比べる)。描く先・シェーダは変わったままになる
    bool ensure_caustics(int size, int count, std::wstring& error);
    void draw_caustics(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<MeshBuffer*>& buffers,
                       const std::vector<ItemPlan>& plans, const FrameParams& params, std::span<const std::byte> effects, RenderReport& report);
    void draw_caustic_depth(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const std::vector<MeshBuffer*>& buffers,
                            const std::vector<ItemPlan>& plans, const FrameParams& params, std::size_t index);
    void release_caustics();
    // 霧 (M2-54)
    static bool draws_fog(const FrameParams& params);
    bool ensure_fog(const FrameParams& params, RenderReport& report);
    void release_fog();
    // 立体の格子に霧を書く (1 フレームに 1 回)。影のスライスを描いてから呼ぶ
    void build_fog(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report);
    void bind_fog(ID3D11DeviceContext* ctx, bool compute = false) const;  // シェーダに置く (霧が無ければ外す)
    static void unbind_fog(ID3D11DeviceContext* ctx, bool compute = false);
    // 何も無い所の霧を、描いた絵の下に敷く (環境の背景の前に)
    void draw_fog_backdrop(ID3D11DeviceContext* ctx);
    // 空気中の光を求める計算シェーダ (霧・煙・雲) に、ライトと影を渡す
    bool bind_air_lights(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows);
    static void unbind_air_lights(ID3D11DeviceContext* ctx);
    // 煙・雲 (M2-55)
    static bool draws_volumes(const FrameParams& params);
    bool ensure_volumes(const FrameParams& params, RenderReport& report);
    void release_volumes();
    // 濃さと届く光の格子を書く (1 フレームに 1 回)。影のスライスを描いてから呼ぶ
    void build_volumes(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report);
    bool put_volume(ID3D11DeviceContext* ctx, const FrameParams& params, std::size_t index);  // cbuffer Volume を書く
    // 今の絵に重ねる。depth: 色の代わりに、煙・雲が見え始める所の奥行きを深度に書く
    void draw_volume(ID3D11DeviceContext* ctx, const FrameParams& params, std::size_t index, bool depth);
    // 煙・雲と浮遊物を、params.airs の順に描く
    bool draws_air(const AirPass& air) const;
    void draw_air(ID3D11DeviceContext* ctx, const FrameParams& params, const AirPass& air);
    // 空気中の浮遊物 (M2-56)
    static bool draws_motes(const FrameParams& params);
    bool ensure_motes(const FrameParams& params, RenderReport& report);
    void release_motes();
    // 粒ごとに届く光を求める (1 フレームに 1 回)。影のスライスと霧の格子ができてから呼ぶ
    void build_motes(ID3D11DeviceContext* ctx, const FrameParams& params, bool shadows, RenderReport& report);
    // 粒の first から count 個を、今の絵に重ねる。view: 被写界深度の高品質で描いている 1 回 (無ければ null)、max_alpha: DofParams::max_alpha
    void draw_motes(ID3D11DeviceContext* ctx, const FrameParams& params, std::uint32_t first, std::uint32_t count, const DofLensView* view,
                    float max_alpha);
    void wait_for_gpu(ID3D11DeviceContext* ctx, ID3D11Query* query) const;
    // 粒が消えた画素を早く終える (M2-36。ray_stop.hlsl の cbuffer RayStop)
    struct RayStopConstants {
        float first_inverse = 0.0f;
        float rest_inverse = 0.0f;
        float noise_scale = 0.0f;
        float noise_limit = 0.0f;
        float all_inverse = 0.0f;
        std::uint32_t tonemap = 0;
        std::int32_t size[2] = {0, 0};
    };
    bool ensure_ray_stop(std::size_t checks, std::wstring& error);
    void ray_stop_pass(ID3D11DeviceContext* ctx, ID3D11PixelShader* ps, std::initializer_list<ID3D11ShaderResourceView*> inputs,
                       ID3D11RenderTargetView* to, ID3D11BlendState* blend, float weight, const RayStopConstants& c);
    // 粒の残りを確かめて、終える画素を決める。count があれば、物のある画素の数を数える
    void check_ray_noise(ID3D11DeviceContext* ctx, RayStopConstants c, ID3D11Query* count);
    // 物が通る奥行きの区切り (最初の番号, 数)
    static std::pair<UINT, UINT> lens_slabs_of(const LensDraw& lens, const FrameParams& params, const DrawItem& item);
    // 物を描き、MSAA を解決し、すき間の陰りと被写界深度を掛ける (結果は resolved_)
    void draw_view(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                   const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                   const DofParams& dof, const DofLensView* view, RenderReport& report);
    void draw_items(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items, const FrameParams& params,
                    const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans, bool shadows, bool refraction,
                    RenderReport& report);
    // 物が写る画面の範囲 (レンズの位置をずらしているときは、ずれる分だけ広げる)
    ScreenRect item_rect(const FrameParams& params, const Bounds& bounds, float reach) const;
    void draw(ID3D11DeviceContext* ctx, UINT count, UINT first, bool indexed) const;
    bool background_constants(const FrameParams& params, BackgroundConstants& c) const;
    void ensure_sky(const FrameParams& params);
    void draw_background(ID3D11DeviceContext* ctx, const BackgroundConstants& c);
    std::size_t draw_translucent(ID3D11DeviceContext* ctx, const DrawItem& item, const MeshBuffer& mb, const ItemPlan& plan,
                                 const FrameParams& params, SceneCopyTracker& copies, RenderReport& report);
    // 後ろの物の屈折 (M1-6): 描いている途中の絵の写し
    bool ensure_scene_copy(RenderReport& report);
    void copy_scene(ID3D11DeviceContext* ctx, RenderReport& report);
    bool ensure_letters_order(const DrawItem& item, MeshBuffer& mb);
    // 半透明の文字 1 つ (translucent の番号) を、描き方が同じ面の枠ごとに分ける (見えない枠は渡さない)。fn(最初の番号, 数, 描き方)
    static void for_letter_groups(const MeshBuffer& mb, const ItemPlan& plan, std::size_t letter,
                                  const std::function<void(UINT, UINT, const SegmentState&)>& fn);
    // 質感の画像 (M1-5)。描く範囲が使う組の画像を読んで texture_sets_ に入れる
    bool prepare_textures(const std::vector<ItemPlan>& plans, const FrameParams& params, RenderReport& report);
    bool ensure_texture_shaders(RenderReport& report);
    bool ensure_style_shader(RenderReport& report);
    // 色を描くピクセルシェーダ (標準 / 画像 / シェーダーの種類) を選び、組 set の画像を置く
    ID3D11PixelShader* color_shader(ID3D11DeviceContext* ctx, bool styled, std::uint32_t set, const FrameParams& params);
    void bind_no_textures(ID3D11DeviceContext* ctx);
    // 組 set (PbrMaterial::textures) の画像・サンプラー・cbuffer (b3) を置く。画像が 1 枚も無ければ false
    bool bind_textures(ID3D11DeviceContext* ctx, std::uint32_t set, const FrameParams& params);
    bool draw_scene(ID3D11DeviceContext* ctx, ID3D11Texture2D* target, const std::vector<DrawItem>& items,
                    const FrameParams& params, RenderReport& report);
    bool ensure_shadow_maps(int resolution, int count, RenderReport& report);
    void draw_shadow_maps(ID3D11DeviceContext* ctx, const std::vector<DrawItem>& items,
                          const std::vector<MeshBuffer*>& buffers, const std::vector<ItemPlan>& plans,
                          const FrameParams& params, RenderReport& report);

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3DDeviceContextState> state_;  // Swap 用の自前の状態
    Microsoft::WRL::ComPtr<ID3D11VertexShader> scene_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> scene_ps_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> layout_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> post_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> post_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> scene_cb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> range_cb_;  // b2: 範囲ごとの質感 (M1-2)
    Microsoft::WRL::ComPtr<ID3D11Buffer> post_cb_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_cull_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_nocull_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_back_;  // 裏の面だけ (SegmentState::front_first の 2 回目)
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_post_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> ds_test_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> ds_off_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> ds_equal_;      // 半透明の色: 深度が同じ所だけ、書き込まない
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_premultiplied_;  // 半透明の色: ONE, INV_SRC_ALPHA
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_no_color_;       // 半透明の深度だけ: 色を書かない
    Microsoft::WRL::ComPtr<ID3D11Query> q_disjoint_;
    Microsoft::WRL::ComPtr<ID3D11Query> q_begin_;
    Microsoft::WRL::ComPtr<ID3D11Query> q_end_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> env_sampler_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> env_mirror_sampler_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linear_clamp_;  // ブルームと最後の変換
    Microsoft::WRL::ComPtr<ID3D11VertexShader> bloom_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> bloom_prefilter_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> bloom_down_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> bloom_up_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> bloom_cb_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> glint_bright_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> glint_rowmax_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> glint_select_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> glint_streak_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ao_ps_[2];       // [0] 深度が MSAA でない / [1] MSAA
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ao_blur_ps_[2];
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ao_apply_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> ao_cb_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_split_ps_[2];  // [0] 深度が MSAA でない / [1] MSAA
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_far_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_tile_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_spread_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_near_ps_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_apply_ps_[2];
    // 環境を背景に描く (M2-20)
    Microsoft::WRL::ComPtr<ID3D11VertexShader> background_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> background_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> background_cb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> dof_cb_, dof_kernel_cb_;
    // 被写界深度の高品質 (M2-25d)。使うときだけ作る
    Microsoft::WRL::ComPtr<ID3D11VertexShader> lens_vs_;
    Microsoft::WRL::ComPtr<ID3D11InputLayout> lens_layout_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> dof_add_ps_, dof_mean_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> lens_cb_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_weighted_;  // 今の絵 + 出力 × 重み (blend factor)
    BloomLevel lens_sum_;               // 重みを掛けて足した絵 (元の大きさ)
    const LensDraw* lens_ = nullptr;    // 今描いている絵 (draw_items の間だけ)
    // レイトレーシング (M2-34)。使うときだけ作る
    static constexpr std::size_t kRayTargets = 8;  // raytrace.hlsl の RayTargets
    static constexpr std::size_t kRayQueue = 8;    // GPU へ先に積んでおく回数の上限
    RayPass* ray_ = nullptr;            // 今描いている回 (draw_lens_views の間だけ)
    RayScene ray_scene_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ray_surface_ps_, ray_mix_ps_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> ray_list_cs_, ray_trace_cs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> ray_round_cb_;
    RayQueues ray_queues_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_ray_cull_, rs_ray_nocull_;  // 帯に分けて描く (シザー)
    Microsoft::WRL::ComPtr<ID3D11Buffer> rays_cb_;
    std::array<Microsoft::WRL::ComPtr<ID3D11Query>, kRayQueue> ray_done_;
    std::array<BloomLevel, kRayTargets> ray_targets_;  // 最初に見える面
    int ray_tiles_ = 8;                 // RayPass::tiles。前のフレームの 1 回の重さから決める (初めは一番細かく)
    int ray_idle_ = 0;                  // レイトレーシングを使わずに描いた回数 (続いたら GPU のメモリを放す)
    // 粒が消えた画素を早く終える (M2-36)。回数が 16 より多いときだけ作る
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ray_noise_ps_, ray_stop_ps_, ray_hide_ps_, ray_add_ps_, ray_mean_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> ray_stop_cb_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> ds_ray_hide_;  // いつも書く
    std::vector<Microsoft::WRL::ComPtr<ID3D11Query>> ray_counts_;  // [0] = 物のある画素、[1 + i] = i 番目に見た後の、描かない画素
    std::array<Microsoft::WRL::ComPtr<ID3D11Query>, 3> ray_times_;  // 1 回の内訳を計る時刻: 初め・見える面の後・光の後
    BloomLevel ray_first_;                 // 前に見たときの、足した絵
    std::array<BloomLevel, 2> ray_stop_;   // 終えた画素 = 足した重みの逆数、続けている画素 = 0。[0] が今の値
    // クリスタルの中を通る光 (M2-35)。使うときだけ作り、使わなくなって kRayKeepRenders 回描いたら放す
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> crystal_cs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> crystal_next_;  // 次に見る画素の番号 (M2-38)
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> crystal_next_uav_, crystal_light_uav_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> crystal_cb_, crystal_scene_cb_;  // b7、b0 (文字の質感の効果も入った値)
    BloomLevel crystal_light_;          // 結果 (出力の大きさ)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> crystal_depth_;  // 絵の写しと同じときの深度
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> crystal_depth_srv_;
    // 映り込み (M2-39)。使うときだけ作り、使わなくなって kRayKeepRenders 回描いたら放す
    Microsoft::WRL::ComPtr<ID3D11PixelShader> reflect_surface_ps_, reflect_draw_ps_;
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> reflect_cs_, reflect_blur_cs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> reflect_cb_, reflect_scene_cb_;  // b7、b0 (文字の質感の効果も入った値)
    BloomLevel reflect_position_, reflect_normals_;  // 映り込む面 (出力の大きさ)
    BloomLevel reflect_seen_, reflect_width_, reflect_work_;  // 映った物の色・そのぼけの大きさ・ならすときの作業
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> reflect_seen_uav_, reflect_width_uav_, reflect_work_uav_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> reflect_depth_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> reflect_dsv_;
    bool reflecting_ = false;               // 今描いている物は、映り込みを読む版で描く
    int lens_view_ = 0;                     // レンズの位置をずらした何枚目か
    // クリスタルを通ったライトの光 (M2-37)。使うときだけ作り、クリスタルと一緒に放す
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> photon_cs_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> splat_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> splat_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> photons_cb_, caustics_cb_;  // b7 (caustics.hlsl)、b8 (scene.hlsl)
    Microsoft::WRL::ComPtr<ID3D11Buffer> splats_, splat_args_;       // 落ちた点の並びと、描く数
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> splats_uav_, splat_args_uav_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> splats_srv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> caustic_map_, caustic_depth_;  // ライトごとの絵と、ガラスでない面の奥行き
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> caustic_map_srv_, caustic_depth_srv_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>> caustic_rtv_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> caustic_dsv_;
    int caustic_size_ = 0;
    std::vector<unsigned char> caustic_key_;  // 描いてある場面。同じなら描き直さない。空 = 描き直す
    bool caustics_ready_ = false;             // 今のフレームの絵がある
    bool caustics_tried_ = false;             // 今のフレームで描こうとした (被写界深度の高品質は 1 フレームに何回も描く)
    std::vector<std::byte> ray_materials_;    // ray_scene_ に渡した質感の表 (同じ場面かを比べる)
    std::vector<std::size_t> ray_objects_;  // items の番号 → ray_scene_ に渡した番号
    UINT instances_ = 1;                // 物を描く回数 (奥行きの区切りの数)
    // 写し (散布 M2-49) の行列。CopyList::serial ごとに 1 つ
    struct CopyBuffer {
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        std::size_t count = 0;        // 入る数
        std::uint64_t last_used = 0;  // 最後に使った描画の番号 (copy_tick_)
    };
    HRESULT create_copy_buffer(std::size_t count, const CopyMatrix* data, CopyBuffer& out) const;
    // 物の写しのうち画面に掛かるもの (M2-52) を頂点・ピクセルシェーダに置き、draw が描く数を決める。
    // シェーダの copy_count に入れる数を返す (0 なら、写しではないか、描くものが無い)。
    // clip: 写しを掛けた後の座標 → 描く先のクリップ。keep: 同じ値でもう一度描くので、選んだ写しを覚えておく (視点の絵)
    std::uint32_t bind_copies(ID3D11DeviceContext* ctx, const DrawItem& item, const Mat4& clip, CopyOrder order = CopyOrder::Listed,
                              const Vec2& margin = {}, bool keep = false);
    // 選んだ写しを書いたバッファ
    struct PickedCopies {
        std::uint64_t serial = 0;       // CopyList::serial
        std::array<float, 25> view{};   // 選び方を決める値
        std::uint32_t count = 0;
        CopyBuffer buffer;
    };
    std::unordered_map<std::uint64_t, CopyBuffer> copy_buffers_;  // 全部の写し
    std::vector<PickedCopies> picked_copies_;
    CopyBuffer copy_scratch_;      // 覚えておかない分 (描くたびに書き直す)
    std::size_t copies_in_view_ = 0;  // この render で視点の絵に描いた写しの数
    std::uint64_t copy_tick_ = 0;  // render の回数
    UINT copies_ = 1;              // 今の物の写しの数
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_multiply_;  // AO を色に掛ける
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_under_;     // 今ある絵の下に敷く (環境を背景に。M2-20)
    Microsoft::WRL::ComPtr<ID3D11SamplerState> border_zero_;     // グリントの筋 (画像の外は 0)
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_additive_;    // グリントの筋を足す
    // ライトの影 (S4-6): 奥行きだけを描くシェーダ・スライスごとの行列・全スライスの値 (scene.hlsl の cbuffer Shadows)
    Microsoft::WRL::ComPtr<ID3D11VertexShader> shadow_vs_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> shadow_pass_cb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> shadows_cb_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs_shadow_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> shadow_cmp_;    // 比べて 2×2 を線形補間 (LESS_EQUAL、端で止める)
    Microsoft::WRL::ComPtr<ID3D11SamplerState> point_clamp_;   // 遮る物を探す (Gather)
    // 霧 (M2-54)。使うときだけ作り、使わなくなって kRayKeepRenders 回描いたら放す
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> fog_cs_, fog_sum_cs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> fog_back_ps_, fog_ray_ps_, fog_ao_ps_[2];
    Microsoft::WRL::ComPtr<ID3D11Buffer> fog_cb_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_fog_ao_, blend_fog_ray_;
    // [0] = 区切りの中で散らす光と濃さ、[1] = 手前から足した光と、奥の光が届く割合
    std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, 2> fog_srv_;
    std::array<Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView>, 2> fog_uav_;
    FogGrid fog_grid_;
    bool fog_ready_ = false;  // 今のフレームの格子がある
    int fog_idle_ = 0;        // 霧を使わずに描いた回数
    // 煙・雲 (M2-55)。放し方は霧と同じ
    struct VolumeCells {
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> value, lit;  // 切り詰める前の値、届く光
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> value_uav, lit_uav;
        VolumeGrid grid;
        VolumeParams built;  // value に書いた値 (濃さは関係しない)
        bool ready = false;
    };
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> volume_cs_, volume_light_cs_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> volume_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> volume_ps_, volume_depth_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> volume_cb_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> volume_pattern_srv_;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> linear_wrap_;
    std::vector<VolumeCells> volume_cells_;  // [FrameParams::volumes の番号]
    bool volumes_ready_ = false;             // 今のフレームの格子がある
    bool ao_done_ = false;                   // すき間の陰りを、煙・雲・浮遊物の前に掛け終えた
    int volume_idle_ = 0;
    // 空気中の浮遊物 (M2-56)。放し方は霧と同じ
    Microsoft::WRL::ComPtr<ID3D11ComputeShader> motes_cs_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> motes_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> motes_ps_, motes_alpha_ps_;  // 色・不透明度
    Microsoft::WRL::ComPtr<ID3D11Buffer> motes_cb_, motes_dots_, motes_looks_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blend_motes_[3];  // 色・不透明度・何十枚も平均する絵の不透明度 (1 を超えることがある)
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> motes_dots_srv_, motes_looks_srv_, motes_lit_srv_;
    Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> motes_lit_uav_;
    std::size_t motes_room_ = 0, motes_looks_room_ = 0;  // 入る数
    bool motes_ready_ = false;                           // 今のフレームの光がある
    bool motes_late_ = false;                            // 被写界深度でぼかした後に描く (粒ごとにぼかすため)
    int motes_idle_ = 0;
    // 影のスライス (R32 の配列。スライスごとに DSV)
    std::uint64_t mesh_serial_ = 0;  // MeshBuffer::serial の最後の番号
    int shadow_res_ = 0;
    int shadow_count_ = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> shadow_tex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shadow_srv_;
    std::vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> shadow_dsv_;
    // スライスごとの、描いてある内容 (行列・形・変形)。同じなら描き直さない (M2-24)。空 = 描き直す
    std::vector<std::vector<unsigned char>> shadow_keys_;

    // 配光 (R16_FLOAT の配列。profile_ids_ の順。M2-23)
    std::vector<std::uint64_t> profile_ids_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> profile_srv_;

    // 環境マップ (R16G16B16A16_FLOAT)。env_mirror_ = 粗さ 0 とその縮小版、env_ = 粗さ 1 段目から (ミップ = 粗さ)
    const EnvMips* env_source_ = nullptr;
    std::uint64_t env_id_ = 0;
    float env_max_level_ = 0.0f;
    float env_inv_average_ = 1.0f;  // 1 / EnvMips::average (コントラストの中心。M2-21)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> env_mirror_tex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> env_mirror_srv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> backdrop_srv_;  // 背景に描く画像 (texture_cache_ のもの。無ければ env_mirror を描く)
    std::uint64_t sky_id_ = 0;                                   // sky_srv_ の空 (AtmosphereSky::id)
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sky_srv_;   // 大気の空の表 (背景に描く。M2-22)
    Microsoft::WRL::ComPtr<ID3D11Texture2D> env_tex_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> env_srv_;

    // サイズ依存
    UINT width_ = 0, height_ = 0;
    int msaa_ = 0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> color_ms_;  // msaa > 1 のときだけ
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> color_ms_rtv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView> dsv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depth_srv_;  // AO で深度を読む
    Microsoft::WRL::ComPtr<ID3D11Texture2D> resolved_;  // R16G16B16A16_FLOAT
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> resolved_rtv_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> resolved_srv_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> copy_;  // 後ろの物の屈折で読む写し (ミップ付き。使うときだけ作る。M1-6)
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> copy_srv_;

    GlowTargets glow_whole_, glow_frame_;  // ブルームとグリント: 全体・出力の枠だけ
    BloomLevel frame_copy_;                // 出力の枠の中だけの写し (光を枠の中だけで作るとき)
    int ssaa_ = 1;                       // 今のフレームの高品質の縮小の倍率
    std::vector<BloomLevel> ao_;         // AO: 生と ぼかした後 (元の大きさ、2 枚)
    // 被写界深度: 層など (縮小した大きさ。並びは renderer_dof.cpp の DofTexture) と、元の画像のコピー
    std::vector<BloomLevel> dof_;
    BloomLevel dof_sharp_;
    // 持ち主 (DrawItem::cache_key) → バッファ。物ごとに探すので表にする (並びを順に探すと物の数の 2 乗。S4-8)
    std::unordered_map<const void*, MeshBuffer> meshes_;
    std::wstring device_summary_;

    // 質感の画像 (M1-5)
    struct BoundTextures {
        std::array<Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>, kTextureKindCount> srvs;
        std::uint32_t bits = 0;  // 読めたスロット
        HeightRange height;      // 高さの画像の値の範囲と大きさ (M1-11)
        UINT height_w = 0, height_h = 0;
        Texels average{};        // 画像全体の平均 (光線の先の面に使う。M2-34)
    };
    std::shared_ptr<TextureCache> texture_cache_;
    std::unordered_map<std::uint32_t, BoundTextures> texture_sets_;  // 組の番号 → 今のフレームの画像
    static constexpr std::uint32_t kNoTextures = 0xffffffffu;        // bound_textures_: 「画像なし」の設定を置いてある
    std::uint32_t bound_textures_ = 0;                               // 今置いてある組 (0 = なし)
    Microsoft::WRL::ComPtr<ID3D11PixelShader> scene_tex_ps_;         // scene.hlsl の TEXTURES の版
    Microsoft::WRL::ComPtr<ID3D11PixelShader> scene_style_ps_;  // シェーダーの種類も描く版 (M2-26)
    Microsoft::WRL::ComPtr<ID3D11VertexShader> shadow_mask_vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> shadow_mask_ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> textures_cb_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> styles_cb_;  // b4: シェーダーの種類 (M2-26)
    std::array<Microsoft::WRL::ComPtr<ID3D11SamplerState>, kTextureWrapCount> texture_samplers_;
};

}  // namespace text3d::win
