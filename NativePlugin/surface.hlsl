#include "castelia/renderer/hlsl/castelia_surface.hlsli"

#define ROOT "RootConstants(num32BitConstants=4,b0),CBV(b1)," \
    "SRV(t0),SRV(t1,visibility=SHADER_VISIBILITY_VERTEX),SRV(t2,visibility=SHADER_VISIBILITY_VERTEX)," \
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
StructuredBuffer<float4> points : register(t0);  // read by both stages
StructuredBuffer<CasteliaPatchTopology> topology : register(t1);
StructuredBuffer<uint> classes : register(t2);
StructuredBuffer<float4> influences : register(t3);  // same layout as points, value in x

// Same order as CasteliaDisplay in C#.
static const uint DISPLAY_SHADED = 0, DISPLAY_WIRE = 1, DISPLAY_SHADED_WIRE = 2;
static const uint DISPLAY_SUBDIVISION = 3, DISPLAY_NORMAL = 4, DISPLAY_PATCH = 5, DISPLAY_INFLUENCE = 6, DISPLAY_ZEBRA = 7;
static const uint OPTION_DISPLAY = 15, OPTION_REVERSED_Z = 16, OPTION_GAMMA = 32;

struct Vertex {
    float4 clip : SV_Position;
    float3 world : POSITION1;
    float3 normal : NORMAL;
    float2 uv : UV;  // of the Bezier piece, perspective correct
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
    o.uv = g.uv;  // castelia_param(i, nu), castelia_param(j, nv)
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

// Where the normal of a pixel comes from.
static const uint NORMAL_OK = 0, NORMAL_SUBSTITUTED = 1, NORMAL_NONE = 2;
struct PixelNormal {
    float3 world;  // unit length, not turned towards the viewer; zero with NORMAL_NONE
    uint state;
};

// Normalizes only what has a finite length above zero.
bool normalize_valid(inout float3 n) {
    const float length2 = dot(n, n);
    const bool finite = (asuint(length2) & 0x7f800000) != 0x7f800000;  // not removed by fast math
    if (!finite || !(length2 > 1e-20)) return false;
    n *= rsqrt(length2);
    return true;
}

// The normals of the vertices, interpolated.
PixelNormal interpolated_normal(Vertex v) {
    PixelNormal o;
    o.world = v.normal;
    const bool valid = normalize_valid(o.world);
    if (!valid) o.world = 0;
    o.state = valid ? NORMAL_OK : NORMAL_NONE;
    return o;
}

// Cross product of the partial derivatives of this Bezier piece at the pixel's own parameters. The parameters are
// interpolated over the triangle, so this is not an intersection of the view ray with the surface.
PixelNormal evaluated_normal(Vertex v, bool rational) {
    const float2 uv = saturate(v.uv);  // a pixel center can lie outside a partly covered triangle
    float3 position, su, sv, n;
    uint flags = 0;
    if (rational) flags = castelia_evaluate_rational(points, v.piece, uv.x, uv.y, position, su, sv);
    else castelia_evaluate(points, v.piece, uv.x, uv.y, position, su, sv);
    flags |= castelia_rational_normal(su, sv, n);  // takes any two partials, with the threshold of the vertices
    PixelNormal o;
    o.world = mul((float3x3)normalToWorld, n);
    o.state = NORMAL_OK;
    if (flags == 0 && normalize_valid(o.world)) return o;
    o = interpolated_normal(v);
    if (o.state == NORMAL_OK) o.state = NORMAL_SUBSTITUTED;
    return o;
}

// Dark and light bands fixed in the world, seen in the reflection. The integral of a square wave over the width of the
// pixel is exact for a straight ramp and approaches the mean where the bands are too narrow to be seen.
float zebra(float3 normal, float3 view) {
    const float3 axis = normalize(float3(0.25, 1, 0.15));
    const float bands = 10;
    const float phase = dot(reflect(-view, normal), axis) * bands + 0.5;  // the extremes lie inside a band, not on its edge
    const float width = max(fwidth(phase), 1e-4);
    const float2 ends = abs(frac(0.5 * (phase + float2(-0.5, 0.5) * width)) - 0.5);
    return saturate(0.5 + (ends.y - ends.x) / width);
}

float4 shade(Vertex v, PixelNormal pixel) {
    const uint display = options & OPTION_DISPLAY;
    float3 result;
    if (wire) {
        result = to_linear(float3(uint3(wireColor, wireColor >> 8, wireColor >> 16) & 255) / 255.0);
    } else {
        const float3 view = normalize(eye.xyz - eye.w * v.world);
        const float3 normal = pixel.state == NORMAL_NONE ? view : pixel.world;
        if (display == DISPLAY_NORMAL) {
            // Black: no normal at all. Magenta: the evaluation failed here and the interpolated normal is used.
            result = pixel.state == NORMAL_OK ? to_linear(normal * 0.5 + 0.5) : pixel.state == NORMAL_NONE ? 0 : float3(1, 0, 1);
        } else if (display == DISPLAY_ZEBRA) {
            result = lerp(0.02, 0.85, zebra(normal, view));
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

// One pipeline per method: only the displays that show the normal pay for its evaluation (Renderer::draw).
[RootSignature(ROOT)]
float4 ps_main(Vertex v) : SV_Target { return shade(v, interpolated_normal(v)); }
[RootSignature(ROOT)]
float4 pixel_ps_main(Vertex v) : SV_Target { return shade(v, evaluated_normal(v, false)); }
[RootSignature(ROOT)]
float4 rational_pixel_ps_main(Vertex v) : SV_Target { return shade(v, evaluated_normal(v, true)); }
