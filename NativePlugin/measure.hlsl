#include "castelia/renderer/hlsl/castelia_surface.hlsli"
// Sums what the GPU decided for one shape and one camera. Runs only when a measurement was asked for.
#define ROOT "RootConstants(num32BitConstants=1,b0),SRV(t0),UAV(u0)"
cbuffer Input : register(b0) { uint count; }
StructuredBuffer<CasteliaPatchState> states : register(t0);
RWStructuredBuffer<uint> result : register(u0);  // Measurement in surface.hpp, without id and shape

static const uint HEADER = 8, LISTED = 16, STRIDE = 8;

[RootSignature(ROOT)]
[numthreads(1, 1, 1)]
void measure_main() {
    uint triangles = 0, nearby = 0, capped = 0, failed = 0;
    uint2 raised = 0;
    for (uint p = 0; p < count; ++p) {
        const CasteliaPatchState s = states[p];
        triangles += 2 * s.size.x * s.size.y;
        raised += uint2(s.size.x > s.request.x, s.size.y > s.request.y);
        nearby += (s.lod_flags & CASTELIA_LOD_NEAR) != 0;
        capped += (s.lod_flags & CASTELIA_LOD_CAPPED) != 0;
        failed += (s.lod_flags & CASTELIA_LOD_RATIONAL_FAILED) != 0;
        if (p >= LISTED) continue;
        const uint at = HEADER + STRIDE * p;
        result[at] = s.request.x;
        result[at + 1] = s.request.y;
        result[at + 2] = s.size.x;
        result[at + 3] = s.size.y;
        result[at + 4] = s.lod_flags;
        result[at + 5] = asuint(s.sampled_px);
        result[at + 6] = asuint(s.sampled_normal_deg);
        result[at + 7] = asuint(s.sampled_depth);
    }
    result[0] = count;
    result[1] = triangles;
    result[2] = raised.x;
    result[3] = raised.y;
    result[4] = nearby;
    result[5] = capped;
    result[6] = failed;
    result[7] = min(count, LISTED);
}
