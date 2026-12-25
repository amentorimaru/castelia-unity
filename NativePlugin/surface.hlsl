#include "castelia/renderer/hlsl/castelia_surface.hlsli"

#define ROOT "RootConstants(num32BitConstants=4,b0),CBV(b1)," \
    "SRV(t0,visibility=SHADER_VISIBILITY_VERTEX),SRV(t1,visibility=SHADER_VISIBILITY_VERTEX),SRV(t2,visibility=SHADER_VISIBILITY_VERTEX)," \
    "SRV(t3,visibility=SHADER_VISIBILITY_VERTEX)"
// first and shape are written by the indirect arguments. The others are set per draw.
cbuffer Grid : register(b0) { uint first; uint shape; uint wire; uint hasInfluence; }
cbuffer Draw : register(b1) {
    row_major float4x4 objectToClip;
    row_major float3x4 objectToWorld;
    row_major float3x4 normalToWorld;  // inverse transpose up to a positive factor
    float4 eye;           // w = 1: position, w = 0: direction towards an orthographic camera
    float4 lightDirection;
    float4 lightColor;
    float3 ambient;
    uint wireColor;       // rgba8
    float3 color;
    uint options;         // display | OPTION_*
};
StructuredBuffer<float4> points : register(t0);
StructuredBuffer<CasteliaPatchTopology> topology : register(t1);
StructuredBuffer<uint> classes : register(t2);
StructuredBuffer<float4> influences : register(t3);  // same layout as points, value in x

// Same order as CasteliaDisplay in C#.
static const uint DISPLAY_SHADED = 0, DISPLAY_WIRE = 1, DISPLAY_SHADED_WIRE = 2;
static const uint DISPLAY_SUBDIVISION = 3, DISPLAY_NORMAL = 4, DISPLAY_PATCH = 5, DISPLAY_INFLUENCE = 6;
static const uint OPTION_DISPLAY = 15, OPTION_REVERSED_Z = 16, OPTION_GAMMA = 32;

struct Vertex {
    float4 clip : SV_Position;
    float3 world : POSITION1;
    float3 normal : NORMAL;
    float influence : INFLUENCE;
    nointerpolation uint cells : CELLS;
    nointerpolation uint piece : PIECE;
};

Vertex evaluate(uint vertex, uint instance, bool rational) {
    CasteliaGridVertex g = castelia_shared_grid_vertex(classes, first, shape, vertex, instance);
    float3 p, n;
    uint flags;
    if (rational)
        castelia_rational_surface_vertex(points, topology, g.patch, g.nu, g.nv, g.i, g.j, p, n, flags);
    else
        castelia_surface_vertex(points, topology, g.patch, g.nu, g.nv, g.i, g.j, p, n, flags);
    Vertex o;
    o.clip = mul(objectToClip, float4(p, 1));
    if (wire) o.clip.z += (options & OPTION_REVERSED_Z ? 2e-4 : -2e-4) * o.clip.w;
    o.world = mul(objectToWorld, float4(p, 1));
    o.normal = mul((float3x3)normalToWorld, n);  // stays zero where the SDK reports an undefined normal
    o.cells = g.nu * g.nv;
    o.piece = g.patch;
    o.influence = 0;
    if (hasInfluence) {
        if (rational)
            castelia_rational_surface_vertex(influences, topology, g.patch, g.nu, g.nv, g.i, g.j, p, n, flags);
        else
            castelia_surface_vertex(influences, topology, g.patch, g.nu, g.nv, g.i, g.j, p, n, flags);
        o.influence = p.x;
    }
    return o;
}

[RootSignature(ROOT)]
Vertex vs_main(uint vertex : SV_VertexID, uint instance : SV_InstanceID) { return evaluate(vertex, instance, false); }
[RootSignature(ROOT)]
Vertex rational_vs_main(uint vertex : SV_VertexID, uint instance : SV_InstanceID) { return evaluate(vertex, instance, true); }

// 1 to 4096 cells per piece on a logarithmic scale. CasteliaLegend.Ramp draws the same colors.
float3 subdivision_color(uint cells) {
    static const float3 ramp[5] = {
        float3(0.10, 0.20, 0.60), float3(0.05, 0.60, 0.75), float3(0.25, 0.75, 0.25), float3(0.95, 0.80, 0.15), float3(0.85, 0.15, 0.10)
    };
    const float t = firstbithigh(cells) / 3.0;
    const uint k = min(uint(t), 3u);
    return lerp(ramp[k], ramp[k + 1], t - k);
}

// Square root scale, because an inner point rarely reaches half. CasteliaLegend.Influence draws the same colors.
float3 influence_color(float value) {
    const float t = 2 * sqrt(saturate(value));
    const float3 low = float3(0.16, 0.20, 0.30), middle = float3(0.90, 0.35, 0.10), high = float3(1.00, 0.95, 0.55);
    return t < 1 ? lerp(low, middle, t) : lerp(middle, high, t - 1);
}

float3 piece_color(uint piece) {
    const float3 h = frac(piece * 0.61803399 + 0.1 + float3(0, 2, 1) / 3.0);
    return 0.25 + 0.65 * saturate(abs(h * 6 - 3) - 1);
}

float3 to_linear(float3 c) { return pow(c, 2.2); }

[RootSignature(ROOT)]
float4 ps_main(Vertex v) : SV_Target {
    const uint display = options & OPTION_DISPLAY;
    float3 result;
    if (wire) {
        result = to_linear(float3(uint3(wireColor, wireColor >> 8, wireColor >> 16) & 255) / 255.0);
    } else {
        const float3 view = normalize(eye.xyz - eye.w * v.world);
        const float length2 = dot(v.normal, v.normal);
        const bool defined = length2 > 1e-20;
        const float3 normal = defined ? v.normal * rsqrt(length2) : view;
        if (display == DISPLAY_NORMAL) {
            result = defined ? to_linear(normal * 0.5 + 0.5) : 0;
        } else {
            const float3 n = dot(normal, view) < 0 ? -normal : normal;  // two-sided
            const float3 l = lightDirection.xyz;
            const float diffuse = saturate(dot(n, l));
            const float specular = diffuse > 0 ? 0.45 * pow(saturate(dot(n, normalize(l + view + 1e-6))), 48) : 0;
            float3 albedo = color;
            if (display == DISPLAY_SUBDIVISION) albedo = to_linear(subdivision_color(v.cells));
            if (display == DISPLAY_PATCH) albedo = to_linear(piece_color(v.piece));
            const bool influence = display == DISPLAY_INFLUENCE && hasInfluence;
            if (influence) albedo = to_linear(influence_color(v.influence));
            if (display == DISPLAY_SUBDIVISION || display == DISPLAY_PATCH || influence)
                result = albedo * (0.75 + 0.25 * abs(dot(n, view)));  // keep the legend readable
            else
                result = albedo * (ambient + lightColor.rgb * diffuse) + lightColor.rgb * specular;
        }
    }
    if (options & OPTION_GAMMA) result = pow(saturate(result), 1 / 2.2);
    return float4(result, 1);
}
