#include "castelia/renderer/hlsl/castelia_surface.hlsli"

#define ROOT "RootConstants(num32BitConstants=2,b0),SRV(t0,visibility=SHADER_VISIBILITY_VERTEX),SRV(t1,visibility=SHADER_VISIBILITY_VERTEX),SRV(t2,visibility=SHADER_VISIBILITY_VERTEX)"
cbuffer Grid : register(b0) { uint first; uint shape; }
StructuredBuffer<float4> points : register(t0);
StructuredBuffer<CasteliaPatchTopology> topology : register(t1);
StructuredBuffer<uint> classes : register(t2);

struct Vertex {
    float4 clip : SV_Position;
    float3 normal : NORMAL;
};

[RootSignature(ROOT)]
Vertex vs_main(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    CasteliaGridVertex g = castelia_shared_grid_vertex(classes, first, shape, vertex, instance);
    float3 p, n;
    uint flags;
    castelia_surface_vertex(points, topology, g.patch, g.nu, g.nv, g.i, g.j, p, n, flags);
    Vertex o;
    // Fixed orthographic camera. Keep the pixel scale in preview.cpp in sync.
    o.clip = float4(0.8 * p.x, 0.64 * p.y + 0.48 * p.z, 0.5, 1);
    o.normal = n;
    return o;
}

[RootSignature(ROOT)]
float4 ps_main(Vertex v) : SV_Target {
    float3 n = normalize(v.normal);
    float3 l = normalize(float3(-0.5, 1, 0.3));
    float diffuse = abs(dot(n, l));
    float specular = pow(abs(dot(n, normalize(l + float3(0, 0.6, -0.8)))), 36);
    return float4(float3(0.055, 0.32, 0.86) * (0.23 + 0.77 * diffuse) + 0.55 * specular, 1);
}
