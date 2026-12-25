#include "surface.hlsl"
// Test only: writes what the shading receives instead of a color. Uses the vertex shaders, the draw and the functions
// of the real pixel shaders; only the outputs differ.
struct Probe {
    float4 where : SV_Target0;   // u, v, piece, 1 + state of the normal (0 = background)
    float4 normal : SV_Target1;  // world space, before it is turned towards the viewer; depth
};
Probe probe(Vertex v, PixelNormal n) {
    Probe o;
    o.where = float4(saturate(v.uv), v.piece, 1 + n.state);
    o.normal = float4(n.world, v.clip.z);
    return o;
}
[RootSignature(ROOT)]
Probe probe_ps_main(Vertex v) { return probe(v, interpolated_normal(v)); }
[RootSignature(ROOT)]
Probe probe_pixel_ps_main(Vertex v) { return probe(v, evaluated_normal(v, false)); }
[RootSignature(ROOT)]
Probe probe_rational_pixel_ps_main(Vertex v) { return probe(v, evaluated_normal(v, true)); }
