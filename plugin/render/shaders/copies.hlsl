// 1 つの形の写しを並べて描く (散布 M2-49)。行列は core の text3d::CopyMatrix と同じ並びで、変形した後・world の前に掛ける
struct CopyMatrix { float4 row[3]; };
StructuredBuffer<CopyMatrix> copy_matrices : register(t28);

float3 copy_point(uint k, float3 p) {
    CopyMatrix c = copy_matrices[k];
    float4 q = float4(p, 1.0);
    return float3(dot(c.row[0], q), dot(c.row[1], q), dot(c.row[2], q));
}
// 面に垂直なまま移した法線 (余因子行列。core の copy_normal と同じ)。長さは 1 でない
float3 copy_normal(uint k, float3 n) {
    CopyMatrix c = copy_matrices[k];
    return float3(dot(cross(c.row[1].xyz, c.row[2].xyz), n), dot(cross(c.row[2].xyz, c.row[0].xyz), n), dot(cross(c.row[0].xyz, c.row[1].xyz), n));
}
