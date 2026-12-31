#pragma once
// レイトレーシング (M2-34) で光線が調べる形: 描く物 (DrawItem) の三角形から木を作り、GPU のバッファに置く
// (docs/m2-raytracing.md)
//
// 木の作り方は core の bvh.hpp、たどり方は raytrace.hlsl。ここは三角形の取り出し・作り置き・GPU へ送る所だけを受け持つ。
//   - 形の木は、形・変形・見えない面の組が同じなら作り直さない (物を動かす・カメラを回す・質感の値を変えるだけなら使い回す)
//   - つないだバッファは、使う形の組が変わったときだけ作り直す
//   - 物の木・物の行列・質感は毎フレーム送る
#include <d3d11.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "text3d/bvh.hpp"

namespace text3d {
struct MeshMaterials;
}

namespace text3d::win {

struct DrawItem;

inline constexpr UINT kRaySrvFirst = 14;  // t14〜t18 (raytrace.hlsl の ray_nodes・ray_triangles・ray_corners・ray_instances・ray_materials)
inline constexpr UINT kRaySrvs = 5;

class RayScene {
public:
    // 光線で調べる物 1 つ
    struct Object {
        const DrawItem* item = nullptr;
        const MeshMaterials* materials = nullptr;  // 面の枠の質感 (見えない枠の三角形を除くため)
        std::uint32_t material_base = 0;           // 質感の表の中での始まり
        std::uint32_t effects = 0;                 // 文字の質感の効果の組の番号 (0 = 効果なし。M2-79)
        bool alone = false;                        // この物だけを調べることがある (root_of を使う。クリスタル)
    };
    struct Stats {
        int built = 0;               // 今回作った形の木の数
        double build_ms = 0.0;       // その時間
        std::size_t triangles = 0;   // 使う形の三角形の数 (同じ形は 1 回)
        std::size_t objects = 0;     // 置いた物の数 (写しも 1 つずつ数える)
        std::size_t bytes = 0;       // 形のバッファの大きさ
    };
    // 木を用意して GPU へ送る。materials: raytrace.hlsl の Material の並び (stride バイトずつ)。
    // 送れなければ (メモリ不足など) false と理由
    bool update(ID3D11Device* device, ID3D11DeviceContext* ctx, std::span<const Object> objects,
                std::span<const std::byte> materials, UINT stride, Stats& stats, std::wstring& error);
    // ピクセルシェーダの t14〜t18 に置く / 外す
    void bind(ID3D11DeviceContext* ctx) const;
    void bind_compute(ID3D11DeviceContext* ctx) const;  // 計算シェーダへ
    static void unbind(ID3D11DeviceContext* ctx);
    // update に渡した objects の何番目かから、raytrace.hlsl の ray_instances の番号へ (木に入っていない物は kNoInstance)
    static constexpr std::uint32_t kNoInstance = 0xffffffffu;
    std::uint32_t instance_of(std::size_t object) const { return object < instance_of_.size() ? instance_of_[object] : kNoInstance; }
    // この物の面だけを調べるときに、木をたどり始める所 (raytrace.hlsl の ray_root)。写しのある物は、その写しだけの木 (Object::alone のとき)
    std::uint32_t root_of(std::size_t object) const { return object < root_of_.size() ? root_of_[object] : kBvhLeaf; }
    // 持ち主 (DrawItem::cache_key) の形を捨てる
    void forget(const void* cache_key);

private:
    struct Shape {
        const void* owner = nullptr;
        RayMesh mesh;
        std::uint64_t serial = 0;     // 作るたびに変わる番号
        std::uint64_t last_used = 0;  // 最後に使った update の番号
        std::uint32_t node_base = 0, triangle_base = 0;  // つないだバッファの中での始まり
    };
    struct Buffer {
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        std::size_t count = 0;  // 入る要素の数
    };
    static HRESULT create(ID3D11Device* device, UINT stride, std::size_t count, bool dynamic, Buffer& out);
    static HRESULT write(ID3D11Device* device, ID3D11DeviceContext* ctx, UINT stride, std::size_t count, const void* data, Buffer& buffer);
    bool upload_shapes(ID3D11Device* device, ID3D11DeviceContext* ctx, std::span<Shape* const> used, std::size_t top_nodes, std::wstring& error);
    void evict();

    std::unordered_map<std::string, Shape> shapes_;  // 鍵 (shape_key) → 木。要素の場所は変わらない
    std::vector<std::uint32_t> instance_of_, root_of_;  // instance_of・root_of の答え
    // 物の木。物の外接直方体が前と同じなら作り直さない (写しが多いとき)
    std::vector<Bounds> top_boxes_;
    Bvh top_;
    std::uint64_t tick_ = 0;
    std::uint64_t serial_ = 0;
    std::vector<std::uint64_t> uploaded_;  // つないだバッファに入っている形の serial
    std::size_t top_capacity_ = 0;         // 節のバッファの先頭に空けてある、物の木の節の数
    std::size_t bytes_ = 0;
    Buffer nodes_, triangles_, corners_, instances_, materials_;
};

}  // namespace text3d::win
