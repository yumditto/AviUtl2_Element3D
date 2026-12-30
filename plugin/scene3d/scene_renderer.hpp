#pragma once
// 3Dシーン プラグイン: その瞬間のシーンを D3D11 で描く (メディアオブジェクトとエディタで共通)
//
// 形 (BuiltShape) は呼び出し側が渡す (メディアオブジェクトは ShapeBuilder、エディタは ShapeWorker)。
// ここでは形を GPU の頂点に直して作り置き、カメラ・質感・環境を FrameParams にして Renderer に渡す。
#include <d3d11_1.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "d3d_renderer.hpp"
#include "scene3d/deform.hpp"
#include "scene3d/light_profile.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"

namespace scene3d::plugin {

// 描いた物の形 (本体の 3D 空間へ置くとき、同じ形を本体にも描かせる。M2-18)。次の render() まで有効
struct SceneGeometryItem {
    const text3d::win::GpuVertices* vertices = nullptr;
    const std::vector<std::uint32_t>* indices = nullptr;  // null・空なら 3 頂点ずつ
    text3d::Mat4 world;
    DrawDeform deform;  // 頂点シェーダで掛けた変形
    bool two_sided = false;  // 裏からも見える質感がある
    std::shared_ptr<const CopyList> copies;  // 散布 (M2-49) の写し。変形した後・world の前に掛ける。null なら 1 つ
};
// 3D配置で、散布の写しに使える三角形の合計 (形を 1 枚ずつ CPU で本体へ渡すため)。超える分の写しは描かない。写しでない物は数えない
inline constexpr std::size_t kHostCopyTriangles = 100000;

struct SceneRenderInput {
    const Scene* scene = nullptr;  // evaluate() 済み
    // 頂点の作り置きの持ち主 (メディアオブジェクトのインスタンスなど)。別のシーンで id が重なっても混ざらない
    const void* owner = nullptr;
    // 書き込み先の大きさは target のまま。出力 (シーンの設定) の高さと比べて写り方を合わせる
    RenderQuality quality;
    // 写すカメラ (ワールドの値)。null ならシーンの描画カメラ (エディタのエディットカメラで見るときに渡す。M2-1)
    const Camera* camera = nullptr;
    std::function<std::shared_ptr<const BuiltShape>(const Object&)> shape_of;
    text3d::win::StateGuard guard = text3d::win::StateGuard::Swap;
    bool measure_gpu = false;
    int measure_wait_ms = 500;  // measure_gpu で GPU を待つ時間の上限 (FrameParams と同じ)
    std::vector<SceneGeometryItem>* geometry = nullptr;  // 描いた物の形を受け取る
    bool moving = false;       // エディタで動かしている途中か再生中 (クリスタルを軽くする。M2-35)
    bool wait_shaders = true;  // クリスタルのシェーダができるまで待つか。false なら、できるまで表面だけから計算した絵になる
    // 出力の枠 (M2-66。エディタの視点だけ): target の中の、出力になる四角 (px)。無ければ target の全体が出力
    text3d::win::FrameParams::OutputFrame frame;
    // 質感の画像を先に読んだもの (一覧の小さな絵。M2-71)。鍵 = preloaded_key。あれば、ファイルを探さず・読まずに使う
    const std::map<std::string, std::shared_ptr<const text3d::win::TextureRequest>>* textures = nullptr;
    bool uv_checker = false;  // 質感の代わりに UV の市松模様で描く (エディタの視点の「UV チェッカー」。M1-4)
};

// SceneRenderInput::textures の鍵
std::string preloaded_key(const AssetPath& file, TextureKind kind);

struct SceneRenderReport {
    text3d::win::RenderReport render;
    std::wstring env_error;  // 環境の画像を読めなかった理由 (スタジオで描いた)
    std::wstring light_error;  // 配光 (IES) を読めなかった理由 (配光なしで照らした。M2-23)
    // 質感の画像 (M1-5) のうち読めなかったもの (その画像なしで描いた)。質感の id・スロット・理由
    struct TextureError {
        std::string material;
        TextureKind kind = TextureKind::BaseColor;
        std::wstring reason;
    };
    std::vector<TextureError> texture_errors;
    std::wstring texture_error_text(const Scene& scene) const;  // ログ用の 1 行 (無ければ空)
    int objects = 0;
    int meshes_converted = 0;   // 形を GPU の頂点に直した数 (作り置きに無かった)
    double convert_ms = 0.0;    // その時間 (頂点バッファの作成は render.* に含まれる)
    int anims_built = 0;        // 文字アニメで動かした頂点を作った数 (作り置きに無かった)
    double anim_ms = 0.0;       // その時間
    double motes_ms = 0.0;      // 空気中の浮遊物 (M2-56) の粒を作って並べた時間
    int shadow_lights = 0;      // 影を落としたライトの数 (S4-6)
    std::size_t copies = 0;           // 描いた写し (散布 M2-49) の数
    std::size_t copies_left_out = 0;  // 3D配置の上限 (kHostCopyTriangles) で描かなかった写しの数
    double prepare_ms = 0.0;    // 描く前の CPU の準備 (物の並び・行列・影の範囲。頂点を作った時間を含む。S4-8)
};

class SceneRenderer {
public:
    bool render(ID3D11Texture2D* target, const SceneRenderInput& input, SceneRenderReport& report);
    // 何もしない (頂点の作り置きは形ごとに持ち、使われなくなったものから捨てる)。
    // 以前はインスタンスの破棄で捨てていたが、レイヤーを隠して出し直すと本体がインスタンスを作り直すことがあり、
    // そのたびに頂点を作り直していた
    void forget(const void* owner);
    void reset();
    // 最後に描いた絵の深度 (エディタの視点のグリッドを物で隠す。12/22)
    text3d::win::DepthView depth_view() const { return renderer_.depth_view(); }

private:
    // 形 (BuiltShape::version) ごとの GPU の頂点。同じ形なら、どのインスタンス・オブジェクトからでも使い回す
    struct GpuMesh {
        text3d::win::GpuVertices vertices;
        std::vector<std::uint32_t> indices;  // 頂点を共有する形 (読み込んだモデル) の三角形の番号。空なら 3 頂点ずつ
        std::vector<text3d::MaterialRange> ranges;  // 質感の範囲 (読み込んだモデル。M1-2)。空なら頂点の面の枠で質感を決める
        std::uint64_t last_used = 0;
    };
    void evict(std::uint64_t keep_tick);
    const text3d::EnvMips* environment(const Scene& scene, const std::string& project_file, std::wstring& error);

    // 文字アニメで動かした頂点 (持ち主とオブジェクトごとに 1 つ。値が同じフレームなら使い回す)
    struct AnimMesh {
        std::uint64_t shape_version = 0;
        std::string key;  // text_anim_key
        text3d::win::GpuVertices vertices;
        std::vector<text3d::win::TranslucentRange> translucent;
        text3d::Bounds bounds;  // 動かした頂点の外接直方体 (影の範囲を決める)
        std::uint64_t version = 0;
        std::uint64_t last_used = 0;
    };

    text3d::win::Renderer renderer_;
    std::shared_ptr<const text3d::AtmosphereEnvironment> atmosphere_;  // 環境が大気のときだけ (画像なら env_)
    std::map<std::pair<const void*, std::string>, AnimMesh> anims_;  // (持ち主, オブジェクトの id) → 頂点
    std::uint64_t anim_version_ = 0;
    std::unordered_map<std::uint64_t, GpuMesh> meshes_;  // 形の版 → 頂点 (要素の場所は変わらない)
    std::uint64_t tick_ = 0;
    std::shared_ptr<const text3d::EnvMips> env_;
    std::vector<std::shared_ptr<const LightProfile>> light_profiles_;  // 描いている間、表を持っておく
    struct {
        std::uint64_t id = 0;  // EnvMips::id
        text3d::EnvAdjust adjust;
        Vec3 color;
    } env_mean_;  // 環境の平均の色 (霧に使う。M2-54)
};

// 用意してある環境を先に作っておく (最初の描画で数百 ms 止まらないように)
void warm_up_environment();

}  // namespace scene3d::plugin
