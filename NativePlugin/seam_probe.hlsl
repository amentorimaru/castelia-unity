// Test only: writes the positions that the vertex shader gives to the edges of every piece, so that surface_test can
// compare both sides of a seam bit by bit. Per piece: 4 edges x 65 vertices (xyz, count), then (request, size).
#include "castelia/renderer/hlsl/castelia_surface.hlsli"

StructuredBuffer<float4> points : register(t0);
StructuredBuffer<CasteliaPatchTopology> topology : register(t1);
StructuredBuffer<CasteliaPatchState> states : register(t2);
RWStructuredBuffer<float4> result : register(u0);
cbuffer Constants : register(b0) { uint rational; }

#define ROOT "RootConstants(num32BitConstants=1,b0),SRV(t0),SRV(t1),SRV(t2),UAV(u0)"

// Every vertex of every rational piece divided 64 x 64: position and flags, then the normal.
[RootSignature(ROOT)]
[numthreads(1, 1, 1)]
void Grid(uint3 id : SV_DispatchThreadID) {
    float3 position, normal;
    uint flags;
    castelia_rational_surface_vertex(points, topology, id.x, 64, 64, id.y, id.z, position, normal, flags);
    const uint at = 2 * (65 * (65 * id.x + id.y) + id.z);
    result[at] = float4(position, flags);
    result[at + 1] = float4(normal, 0);
}

[RootSignature(ROOT)]
[numthreads(1, 1, 1)]
void Probe(uint3 id : SV_DispatchThreadID) {
    const uint p = id.x, base = p * 261;
    const uint2 size = states[p].size;
    for (uint edge = 0; edge < 4; ++edge) {
        const uint count = edge < 2 ? size.y : size.x;
        for (uint k = 0; k <= 64; ++k) {
            float3 position = 0, normal;
            uint flags;
            if (k <= count) {
                const uint i = edge == 0 ? 0 : edge == 1 ? size.x : k, j = edge == 2 ? 0 : edge == 3 ? size.y : k;
                if (rational) castelia_rational_surface_vertex(points, topology, p, size.x, size.y, i, j, position, normal, flags);
                else castelia_surface_vertex(points, topology, p, size.x, size.y, i, j, position, normal, flags);
            }
            result[base + 65 * edge + k] = float4(position, count);
        }
    }
    result[base + 260] = float4(states[p].request, size);
}
