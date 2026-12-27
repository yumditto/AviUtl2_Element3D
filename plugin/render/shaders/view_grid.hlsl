// エディタの視点のグリッド (view_grid_gpu.cpp)。物の面より奥の線を、シーンの深度で消す。
// 深度が MSAA のときは GRID_MSAA を 1 にする。
//
// 入力は ImGui の頂点シェーダの出力 (imgui_impl_dx11.cpp の PS_INPUT と同じ並び)。
// uv.x = 線の奥行き (z / w)、uv.y = 線の幅の向きの位置 (-1〜1。縁を薄くする)
cbuffer GridParams : register(b0) {
    float2 origin;      // 視点の絵の左上 (フレームバッファの px)
    float2 to_texel;    // フレームバッファの px → 深度のテクセル
    float2 limit;       // 深度の大きさ (テクセル)
    float near_z;
    float far_z;
    float half_width;   // 線の幅の半分 (フレームバッファの px)
    float use_depth;    // 0 なら深度で切らない (まだ描いていない・大きさが合わない)
    float2 pad;
};
struct PS_INPUT {
    float4 pos : SV_POSITION;
    float4 col : COLOR0;
    float2 uv  : TEXCOORD0;
};
#if GRID_MSAA
Texture2DMS<float> scene_depth : register(t1);
#else
Texture2D<float> scene_depth : register(t1);
#endif
// クリップ座標の z / w → 視点からの奥行き (text3d::perspective_px の逆)
float linear_depth(float z) { return near_z * far_z / max(far_z - z * (far_z - near_z), 1e-6); }
float4 psgrid(PS_INPUT input) : SV_Target {
    if (use_depth > 0.5) {
        int2 p = int2((input.pos.xy - origin) * to_texel);
        if (p.x >= 0 && p.y >= 0 && p.x < (int)limit.x && p.y < (int)limit.y) {
#if GRID_MSAA
            float d = scene_depth.Load(p, 0);
#else
            float d = scene_depth.Load(int3(p, 0));
#endif
            // 物の面より奥の線は描かない (床に置いた物の接する所がちらつかないよう、少しだけ余裕を持つ)
            if (d < 1.0 && linear_depth(input.uv.x) > linear_depth(d) * 1.002 + 0.05) discard;
        }
    }
    float a = saturate((1.0 - abs(input.uv.y)) * half_width);
    return float4(input.col.rgb, input.col.a * a);
}
