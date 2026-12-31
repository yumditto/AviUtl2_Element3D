#pragma once
// 3Dシーン プラグイン: 描いた視点の絵を読み戻してメモリに残す・残した絵を視点に出す (M2-76 の先読み。docs/m3-operation.md の「PR 4」)
//
// 読み戻しは GPU を待たない: 描いたすぐ後に写しを頼み (capture)、次のフレームから、終わっていれば裏のスレッドで詰める (take)。
// グリッドを出しているときは、物で隠すための奥行きも一緒に残す。
// どれを残すか・捨てるかは core の PlayCache (play_cache.hpp)。画面のスレッドだけが呼ぶ
#include <d3d11.h>
#include <wrl/client.h>

#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include "scene3d/play_ahead.hpp"
#include "scene3d/play_cache.hpp"
#include "view_grid_gpu.hpp"

namespace scene3d::plugin {

class PictureKeeper {
public:
    PictureKeeper() = default;
    ~PictureKeeper() { release(); }
    PictureKeeper(const PictureKeeper&) = delete;
    PictureKeeper& operator=(const PictureKeeper&) = delete;

    struct Kept {
        long long frame = 0;
        PictureKey key;
        KeptPicture picture;
    };
    // グリッド用の奥行きも残すとき: 今の絵の深度と、描いたカメラの近く・遠くの面
    struct Depth {
        text3d::win::DepthView view;
        float near_z = 1.0f, far_z = 2.0f;
    };
    // 今描いた絵 color (BGRA8) を残し始める。前の絵がまだ終わっていなくて空きが無ければ false (この絵は残さない)
    bool capture(ID3D11DeviceContext* context, ID3D11Texture2D* color, const std::optional<Depth>& depth, long long frame, const PictureKey& key);
    // 残し終わった絵を 1 枚受け取る。無ければ nullopt。wait: 途中の絵が終わるまで待つ (見た目のテスト用)
    std::optional<Kept> take(ID3D11DeviceContext* context, bool wait = false);

    // capture したが、まだ take で受け取っていない絵の数と、続けて capture できる数
    int pending() const;
    int reading() const;  // そのうち、GPU がまだ描き終わっていない絵の数
    int room() const { return static_cast<int>(slots_.size()) - pending(); }

    // 残した絵を color (BGRA8) へ書く。縦横半分 (half_of) の絵なら、color の大きさに広げる。奥行きもあれば、次に描くまで grid_depth() で読める
    bool show(ID3D11DeviceContext* context, const KeptPicture& picture, ID3D11Texture2D* color);
    // 今の絵は、残した絵ではなく描いた絵 (描いたときに呼ぶ)
    void drawn() { showing_ = false; }
    bool showing() const { return showing_; }
    view_grid_gpu::GridDepth grid_depth() const;

    // 途中の絵を捨てて、GPU とメモリの物を全部放す
    void release();

private:
    enum class State { Free, Reading, Packing, Packed };
    struct Slot {
        State state = State::Free;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> color, depth;  // 読み戻し先 (大きさが変わったら作り直す)
        bool with_depth = false;
        D3D11_MAPPED_SUBRESOURCE color_map{}, depth_map{};
        int width = 0, height = 0;
        long long frame = 0;
        PictureKey key;
        KeptPicture picture;
    };
    bool ensure_slot(ID3D11Device* device, Slot& slot, UINT width, UINT height, bool with_depth);
    bool draw_depth(ID3D11Device* device, ID3D11DeviceContext* context, const Depth& depth, UINT width, UINT height);
    bool enlarge(ID3D11DeviceContext* context, const PackedPicture& picture, ID3D11Texture2D* color);
    void unmap(ID3D11DeviceContext* context, Slot& slot);
    void run();

    std::array<Slot, 4> slots_;
    // 奥行きを R16_UINT に書く全画面の描画
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_[2];  // [0] 1 サンプル・[1] MSAA
    Microsoft::WRL::ComPtr<ID3D11Buffer> cb_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_out_;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> depth_rtv_;
    UINT depth_w_ = 0, depth_h_ = 0;
    // 残した奥行きを出すとき
    Microsoft::WRL::ComPtr<ID3D11Texture2D> shown_depth_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> shown_srv_;
    UINT shown_w_ = 0, shown_h_ = 0;
    // 縦横半分の絵を広げるとき
    struct {
        Microsoft::WRL::ComPtr<ID3D11VertexShader> vs;
        Microsoft::WRL::ComPtr<ID3D11PixelShader> ps;
        Microsoft::WRL::ComPtr<ID3D11Buffer> cb;
        Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    } small_;
    bool showing_ = false, showing_depth_ = false;
    std::vector<std::uint8_t> unpacked_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;  // 読み戻し先を開いているデバイス

    // 詰める裏のスレッド (初めて残すときに始める)
    std::thread thread_;
    mutable std::mutex mutex_;
    std::condition_variable wake_, done_;
    std::vector<Slot*> jobs_;
    bool stop_ = false;
};

}  // namespace scene3d::plugin
