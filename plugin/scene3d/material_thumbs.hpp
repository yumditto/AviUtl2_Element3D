#pragma once
// 3Dシーン エディタ: 質感のサムネイルとプレビューの絵 (M1-3。docs/m1-material-design.md 6 章・8 章の 10)
//
// 質感 1 つを core の make_material_preview_scene で小さなシーンにし、エディタのデバイスで画像に描いて作り置く。
//   - get() は画面を作る間に呼ぶ。今ある絵を返し (無ければ 0)、鍵 (質感・環境・形) が変わっていれば描き直しを頼む
//   - render_pending() は次のフレームの初めに呼ぶ。頼まれた絵を時間の許す数だけ描く (1 フレームに全部は描かない)
// 描き直すのは質感が変わったときだけ (UI_GUIDE 6 章)。しばらく使われなかった絵は捨てる。
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <unordered_map>

#include "imgui.h"
#include "scene3d/scene.hpp"
#include "scene3d/shape.hpp"
#include "scene_renderer.hpp"

namespace scene3d::plugin {

class MaterialThumbnails {
public:
    // slot: 絵の持ち主 (「m:<質感の id>」「p:<プリセットの番号>」「preview」)。preview: make_material_preview_scene の結果。
    // size: 描く大きさ (px、正方形)。今ある絵 (大きさ・鍵が違っても描き直すまでは前の絵) か 0
    ImTextureID get(const std::string& slot, const Scene& preview, int size);
    // 頼まれた絵を描く (1 つは必ず、あとは budget_ms まで)。描いたら true (画面を描き直す)
    bool render_pending(ID3D11Device* device, GlyphSourceFactory* glyphs, double budget_ms);
    // まだ描いていない絵・クリスタルのシェーダを待っている絵がある
    bool pending() const { return pending_ > 0 || waiting_; }
    // 全部捨てる (デバイスを作り直すとき・エディタを閉じるとき)
    void reset();
    // 全部を描き直す (質感の画像のファイルが変わったとき。M1-5)。今の絵は描き終わるまで出しておく
    void refresh();

private:
    struct Entry {
        std::string key;   // 描いた絵の鍵 (material_preview_key)
        std::string want;  // 次に描く絵の鍵 (key と違えば描き直す)
        Scene scene;       // 次に描くシーン
        int size = 0;      // 描いた大きさ
        int want_size = 0;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        bool waiting = false;    // クリスタルのシェーダができたら描き直す (それまでは表面だけの絵。M2-44)
        std::uint64_t used = 0;  // 最後に get されたフレーム
    };
    bool draw(ID3D11Device* device, GlyphSourceFactory* glyphs, Entry& e);

    std::unordered_map<std::string, Entry> entries_;
    SceneRenderer renderer_;
    // 形ごとに作り置く (サムネイルの球・宝石と、プレビューの箱・文字を交互に描いても作り直さない。id はどれも同じ)
    ShapeBuilder builders_[4];
    std::uint64_t frame_ = 0;
    int pending_ = 0;
    bool waiting_ = false;
};

}  // namespace scene3d::plugin
