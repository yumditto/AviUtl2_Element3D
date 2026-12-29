#pragma once
// 機能ごとのシェーダの中間コードの組と、それを裏のスレッドで用意する所 (M2-60。docs/code-map.md)。
// 1 つずつ受け取る所は shader_code.hpp、シェーダの一覧は shaders.cmake。Renderer の中 (renderer_*.cpp) だけで使う
#include <d3dcommon.h>
#include <wrl/client.h>

#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace text3d::win {

using Microsoft::WRL::ComPtr;

// シェーダの中間コード (デバイスによらない)。ふだんはビルド時に作ったものを読むだけ (shader_code.hpp。M2-58)。
// 実行時にコンパイルすると数秒かかるので、プロセスで 1 回だけ用意し、メディアオブジェクトとエディタの両方の Renderer で使う。
// 起動時に warm_up_shaders() で裏のスレッドで用意し始め、最初の描画で待つ時間を減らす
struct ShaderBlobs {
    ComPtr<ID3DBlob> vs, ps, post_vs, post_ps, bloom_vs, bloom_pre, bloom_down, bloom_up, glint_bright, glint_rowmax,
        glint_select, glint_streak, ao_ps[2], ao_blur[2], ao_apply, dof_split[2], dof_far, dof_tile,
        dof_spread, dof_near, dof_apply[2], shadow_vs, background_vs, background_ps;
    std::wstring error;
    double compile_ms = 0.0;
};

// 質感の画像 (M1-5) を読むシェーダ。画像のある質感を描くときだけ待つ
struct TextureBlobs {
    ComPtr<ID3DBlob> scene_ps, shadow_vs, shadow_ps;
    std::wstring error;
};

// シェーダーの種類 (M2-26。トゥーンなど) も描く版。標準でない質感を描くときと、エディタを開いたときだけ作る
struct StyleBlobs {
    ComPtr<ID3DBlob> scene_ps;
    std::wstring error;
};

// 被写界深度の高品質 (M2-25d) のシェーダ。使うときに初めて作る (約 0.3 秒。起動時の時間を延ばさない)
struct LensBlobs {
    ComPtr<ID3DBlob> vs, add_ps, mean_ps;
    std::wstring error;
};

// レイトレーシング (M2-34) のシェーダ。使うときだけ作る (10 秒前後かかるので、2 つを並べて)
struct RayBlobs {
    ComPtr<ID3DBlob> surface_ps, list_cs, trace_cs, mix_ps;
    ComPtr<ID3DBlob> noise_ps, stop_ps, hide_ps, add_ps, mean_ps;  // 粒が消えた画素を早く終える (M2-36)
    std::wstring error;
};

// クリスタルの中を通る光 (M2-35) と、通ったライトの光 (M2-37) のシェーダ
struct CrystalBlobs {
    ComPtr<ID3DBlob> cs, photon_cs, splat_vs, splat_ps;
    std::wstring error, caustic_error;
};

// 映り込み (M2-39) のシェーダ。数秒かかるので 3 つを並べて作る
struct ReflectBlobs {
    ComPtr<ID3DBlob> surface_ps, draw_ps, trace_cs, blur_cs;
    std::wstring error;
};

// 霧 (M2-54) のシェーダ
struct FogBlobs {
    ComPtr<ID3DBlob> cs, sum_cs, back_ps, ray_ps, ao_ps[2];
    std::wstring error;
};

// 煙・雲 (M2-55) のシェーダと、ムラの模様 (作るのに数十 ms かかるので一緒に裏で作る)
struct VolumeBlobs {
    ComPtr<ID3DBlob> cs, light_cs, vs, ps, depth_ps;
    std::vector<std::int16_t> pattern;
    std::wstring error;
};

struct MotesBlobs {
    ComPtr<ID3DBlob> cs, vs, ps, alpha_ps;
    std::wstring error;
};

// 裏のスレッドで用意し始める (済んでいれば、それを返す)。使うときは get() で出来るまで待つ
std::shared_future<std::shared_ptr<const ShaderBlobs>> shader_blobs_future();
std::shared_future<std::shared_ptr<const TextureBlobs>> texture_blobs_future();
std::shared_future<std::shared_ptr<const StyleBlobs>> style_blobs_future();
std::shared_future<std::shared_ptr<const RayBlobs>> ray_blobs_future();
std::shared_future<std::shared_ptr<const CrystalBlobs>> crystal_blobs_future();
std::shared_future<std::shared_ptr<const ReflectBlobs>> reflect_blobs_future();
std::shared_future<std::shared_ptr<const FogBlobs>> fog_blobs_future();
std::shared_future<std::shared_ptr<const VolumeBlobs>> volume_blobs_future();
std::shared_future<std::shared_ptr<const MotesBlobs>> motes_blobs_future();
const LensBlobs& lens_blobs();  // その場で作る

}  // namespace text3d::win
