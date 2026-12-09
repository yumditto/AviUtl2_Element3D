#pragma once
// 3Dシーン プラグイン: その瞬間のシーンを D3D11 で描く (メディアオブジェクトとエディタで共通)
//
// 形 (BuiltShape) は呼び出し側が渡す (メディアオブジェクトは ShapeBuilder、エディタは ShapeWorker)。
// ここでは形を GPU の頂点に直して作り置き、カメラ・質感・環境を FrameParams にして Renderer に渡す。
#include <d3d11_1.h>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include "d3d_renderer.hpp"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"

namespace scene3d::plugin {

struct SceneRenderInput {
    const Scene* scene = nullptr;  // evaluate() 済み
    // 頂点の作り置きの持ち主 (メディアオブジェクトのインスタンスなど)。別のシーンで id が重なっても混ざらない
    const void* owner = nullptr;
    std::wstring scene_dir;        // 環境の画像の相対パスの基準
    // 書き込み先の大きさは target のまま。出力 (シーンの設定) の高さと比べて写り方を合わせる
    RenderQuality quality;
    std::function<std::shared_ptr<const BuiltShape>(const Object&)> shape_of;
    text3d::win::StateGuard guard = text3d::win::StateGuard::Swap;
    bool measure_gpu = false;
};

struct SceneRenderReport {
    text3d::win::RenderReport render;
    std::wstring env_error;  // 環境の画像を読めなかった理由 (スタジオで描いた)
    int objects = 0;
};

class SceneRenderer {
public:
    bool render(ID3D11Texture2D* target, const SceneRenderInput& input, SceneRenderReport& report);
    // owner の頂点の作り置きを捨てる (インスタンスの破棄時)
    void forget(const void* owner);
    void reset();

private:
    struct GpuMesh {
        std::uint64_t version = 0;
        std::vector<text3d::win::GpuVertex> vertices;
        const void* owner = nullptr;
        bool used = false;
    };
    static std::string mesh_key(const void* owner, const std::string& id);
    const text3d::EnvMips* environment(const Scene& scene, const std::wstring& scene_dir, std::wstring& error);

    text3d::win::Renderer renderer_;
    std::unordered_map<std::string, GpuMesh> meshes_;  // 持ち主 + オブジェクトの id → 頂点 (要素の場所は変わらない)
    std::shared_ptr<const text3d::EnvMips> env_;
};

// 用意してある環境を先に作っておく (最初の描画で数百 ms 止まらないように)
void warm_up_environment();

}  // namespace scene3d::plugin
