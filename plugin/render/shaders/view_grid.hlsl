// エディタの視点のグリッド (view_grid_gpu.cpp)。物の面より奥の線を、シーンの深度で消す。
// 深度が MSAA のときは GRID_MSAA を 1 にする。先読みで残した奥行き (pskeepdepth が書いたもの) を読むときは GRID_KEPT を 1 にする。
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
#if GRID_KEPT
Texture2D<uint> scene_depth : register(t1);
#elif GRID_MSAA
Texture2DMS<float> scene_depth : register(t1);
#else
Texture2D<float> scene_depth : register(t1);
#endif
// クリップ座標の z / w → 視点からの奥行き (text3d::perspective_px の逆)
float linear_depth(float z) { return near_z * far_z / max(far_z - z * (far_z - near_z), 1e-6); }
// p の物の面の、視点からの奥行き。何も無ければ負
float scene_distance(int2 p) {
#if GRID_KEPT
    uint kept = scene_depth.Load(int3(p, 0));
    return kept == 0 ? -1.0 : near_z * exp(float(kept - 1) / 16382.0 * log(far_z / near_z));
#else
#if GRID_MSAA
    float d = scene_depth.Load(p, 0);
#else
    float d = scene_depth.Load(int3(p, 0));
#endif
    return d < 1.0 ? linear_depth(d) : -1.0;
#endif
}
float4 psgrid(PS_INPUT input) : SV_Target {
    if (use_depth > 0.5) {
        int2 p = int2((input.pos.xy - origin) * to_texel);
        if (p.x >= 0 && p.y >= 0 && p.x < (int)limit.x && p.y < (int)limit.y) {
            float d = scene_distance(p);
            // 物の面より奥の線は描かない (床に置いた物の接する所がちらつかないよう、少しだけ余裕を持つ)
            if (d >= 0.0 && linear_depth(input.uv.x) > d * 1.002 + 0.05) discard;
        }
    }
    float a = saturate((1.0 - abs(input.uv.y)) * half_width);
    return float4(input.col.rgb, input.col.a * a);
}
#if !GRID_KEPT
// 先読みで絵と一緒に残す奥行き (M2-76。全画面に描き、R16_UINT へ書く)。0 = 何も無い、1〜16383 = 近くの面から遠くの面までを、比で等分した番号。
// 1 つの差は奥行きの 0.07% (上の余裕 0.2% より小さい)。差が小さいほど詰めたときに小さくなるので、16 ビットを使い切らない
uint pskeepdepth(float4 pos : SV_Position) : SV_Target {
    float d = scene_distance(int2(pos.xy));
    return d < 0.0 ? 0 : 1 + (uint)round(saturate(log(max(d, near_z) / near_z) / log(far_z / near_z)) * 16382.0);
}
#endif
