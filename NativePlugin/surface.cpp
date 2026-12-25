#include "surface.hpp"
#include <castelia/surface_conversion.hpp>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include "surface_vs.h"
#include "surface_rational_vs.h"
#include "surface_ps.h"
#include "surface_pixel_ps.h"
#include "surface_rational_pixel_ps.h"

void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("D3D12 HRESULT " + std::to_string(hr));
}

namespace {
using Role = cd::SurfaceBufferRole;
using Ref = cd::SurfaceBufferRef;
using castelia::PatchEdge;
constexpr auto common = D3D12_RESOURCE_STATE_COMMON;
constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto shader = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr auto allShaders = shader | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr uint64_t constantBytes = 256;
constexpr uint64_t idleFences = 120;  // release a slot after about this many unused frames

[[noreturn]] void fail(const std::string& reason) { throw std::runtime_error(reason); }
void require(castelia::Status status, const std::string& reason) {
    if (status == castelia::Status::ok) return;
    fail(reason.empty() ? std::string(castelia::to_string(status)) : reason);
}

// ---- Shape input ----

// Distinct knot values mapped to [0, 1]; a Bezier axis is one span.
std::vector<double> breakpoints(std::span<const double> knots) {
    std::vector<double> result;
    for (double k : knots)
        if (result.empty() || k > result.back()) result.push_back(k);
    if (result.size() < 2) return {0, 1};
    const double first = result.front(), length = result.back() - first;
    for (double& k : result) k = (k - first) / length;
    return result;
}

// All knots mapped to [0, 1] with their multiplicity, which breakpoints() drops. Two edges with the same control
// points are the same curve only if these agree. Works for a Bezier axis as well.
std::vector<double> normalized_knots(std::span<const double> knots, int degree) {
    std::vector<double> result(knots.begin(), knots.end());
    if (result.empty()) {
        result.assign(size_t(degree) + 1, 0);
        result.resize(2 * (size_t(degree) + 1), 1);
    }
    const double first = result.front(), length = result.back() - first;
    if (!(length > 0)) fail("Knots must span an interval");
    for (double& k : result) k = (k - first) / length;
    return result;
}

bool same_knots(const std::vector<double>& a, std::vector<double> b, bool reversed) {
    if (reversed) {
        std::reverse(b.begin(), b.end());
        for (double& k : b) k = 1 - k;
    }
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](double x, double y) { return std::abs(x - y) < 1e-9; });
}

bool along_v(int edge) { return edge < 2; }  // u_min and u_max run along v

// Control point of an edge, in the direction of its parameter.
int edge_point(const ShapeInput& in, int edge, int k) {
    switch (edge) {
    case 0: return k;
    case 1: return (in.countU - 1) * in.countV + k;
    case 2: return k * in.countV;
    default: return k * in.countV + in.countV - 1;
    }
}

int edge_piece(int patch, int edge, int k, int spansU, int spansV) {
    const int first = patch * spansU * spansV;
    switch (edge) {
    case 0: return first + k;
    case 1: return first + (spansU - 1) * spansV + k;
    case 2: return first + k * spansV;
    default: return first + k * spansV + spansV - 1;
    }
}

// The SDK aligns subdivisions along a seam, but the boundary curves must already be the same.
// extent: largest absolute coordinate of the shape, measured once per update.
void check_seam_curves(const ShapeInput& in, double extent, const Seam& seam, const std::string& name) {
    const int count = along_v(seam.edgeA) ? in.countV : in.countU;
    for (int k = 0; k < count; ++k) {
        const int size = in.countU * in.countV;
        const int a = seam.patchA * size + edge_point(in, seam.edgeA, k);
        const int b = seam.patchB * size + edge_point(in, seam.edgeB, seam.reversed ? count - 1 - k : k);
        for (int c = 0; c < 3; ++c)
            if (std::abs(double(in.points[3 * a + c]) - in.points[3 * b + c]) > 1e-6 * extent)
                fail(name + ": boundary control points differ");
        if (!in.weights.empty() && std::abs(double(in.weights[a]) - in.weights[b]) > 1e-6 * in.weights[a])
            fail(name + ": boundary weights differ");
    }
}

std::vector<castelia::PatchAdjacency> adjacency(const ShapeInput& in, double extent) {
    const auto u = breakpoints(in.knotsU), v = breakpoints(in.knotsV);
    const auto knotsU = normalized_knots(in.knotsU, in.degreeU), knotsV = normalized_knots(in.knotsV, in.degreeV);
    const int spansU = int(u.size()) - 1, spansV = int(v.size()) - 1;
    std::vector<castelia::PatchAdjacency> result;
    auto add = [&](int a, int edgeA, int b, int edgeB, bool reversed) {
        result.push_back({size_t(a), size_t(b), PatchEdge(edgeA), PatchEdge(edgeB), reversed, uint32_t(result.size() + 1)});
    };
    for (int p = 0; p < in.patchCount; ++p)
        for (int i = 0; i < spansU; ++i)
            for (int j = 0; j < spansV; ++j) {
                const int piece = (p * spansU + i) * spansV + j;
                if (i + 1 < spansU) add(piece, 1, piece + spansV, 0, false);
                if (j + 1 < spansV) add(piece, 3, piece + 1, 2, false);
            }
    for (size_t s = 0; s < in.seams.size(); ++s) {
        const Seam& seam = in.seams[s];
        const std::string name = "Seam " + std::to_string(s);
        for (int p : {seam.patchA, seam.patchB})
            if (p < 0 || p >= in.patchCount) fail(name + ": patch index out of range");
        for (int e : {seam.edgeA, seam.edgeB})
            if (e < 0 || e > 3) fail(name + ": unknown edge");
        const bool a = along_v(seam.edgeA), b = along_v(seam.edgeB);
        // The spans are compared too: knots closer than the tolerance could still be split differently.
        const auto &from = a ? v : u, &to = b ? v : u;
        if (!same_knots(a ? knotsV : knotsU, b ? knotsV : knotsU, seam.reversed != 0) || !same_knots(from, to, seam.reversed != 0) || (a ? in.degreeV : in.degreeU) != (b ? in.degreeV : in.degreeU) ||
            (a ? in.countV : in.countU) != (b ? in.countV : in.countU))
            fail(name + ": edges have different degrees or knots");
        if (!in.gpuPoints) check_seam_curves(in, extent, seam, name);
        const int spans = int(from.size()) - 1;
        for (int k = 0; k < spans; ++k)
            add(edge_piece(seam.patchA, seam.edgeA, k, spansU, spansV), seam.edgeA,
                edge_piece(seam.patchB, seam.edgeB, seam.reversed ? spans - 1 - k : k, spansU, spansV), seam.edgeB,
                seam.reversed != 0);
    }
    return result;
}

std::vector<float> pack(const ShapeInput& in, const std::vector<double>& points, bool rational, uint32_t pieceCount) {
    const size_t size = size_t(in.countU) * in.countV;
    std::vector<double> weights(in.weights.begin(), in.weights.end());
    if (rational && weights.empty()) weights.assign(size * in.patchCount, 1);  // lower degrees go through the rational path
    std::vector<std::vector<castelia::SurfacePatch>> owned;
    std::vector<castelia::SurfaceView> views;
    for (int p = 0; p < in.patchCount; ++p) {
        castelia::SurfaceView source;
        source.id = castelia::ShapeId(p + 1);
        source.degree_u = in.degreeU;
        source.degree_v = in.degreeV;
        source.count_u = in.countU;
        source.count_v = in.countV;
        source.control_points = std::span(points).subspan(3 * size * p, 3 * size);
        if (rational) source.weights = std::span(weights).subspan(size * p, size);
        source.knots_u = in.knotsU;
        source.knots_v = in.knotsV;
        if (in.knotsU.empty() && in.knotsV.empty()) {
            views.push_back(source);
            continue;
        }
        auto pieces = castelia::decompose(source);
        if (!pieces) fail("Patch " + std::to_string(p) + ": " + std::string(castelia::to_string(pieces.status())));
        owned.push_back(std::move(pieces).value());
        for (const auto& piece : owned.back()) views.push_back(piece.view());
    }
    if (views.size() != pieceCount) fail("Unexpected number of pieces after decomposition");
    std::vector<float> result(views.size() * 64);
    std::string reason;
    if (rational) require(cd::pack_rational_surface_control_points(views, std::span<float>(result), reason), reason);
    else require(cd::pack_surface_control_points(views, std::span<float>(result), reason), reason);
    return result;
}

// ---- GPU data ----

struct DrawConstants {
    float objectToClip[4][4];
    float objectToWorld[3][4];
    float normalToWorld[3][4];
    float eye[4];
    float lightDirection[4];
    float lightColor[4];
    float ambient[3];
    uint32_t wireColor;
    float color[3];
    uint32_t options;
};
static_assert(sizeof(DrawConstants) == 240);

D3D12_RESOURCE_BARRIER barrier(Ref ref, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {ref.resource, 0, before, after};
    return b;
}

void upload(ID3D12Resource* resource, uint64_t offset, const void* data, size_t bytes) {
    std::byte* destination = nullptr;
    const D3D12_RANGE empty{};
    check(resource->Map(0, &empty, reinterpret_cast<void**>(&destination)));
    std::memcpy(destination + offset, data, bytes);
    resource->Unmap(0, nullptr);
}

using Vec3 = std::array<double, 3>;
double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// World camera expressed in object space so that LOD sees the same pixels and depths as the draw.
void fill_constants(const View& view, const Item& item, cd::SurfaceCamera& camera, DrawConstants& out) {
    std::array<Vec3, 3> column, viewRow;
    Vec3 translation, viewTranslation;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            column[c][r] = item.world(r, c);
            viewRow[r][c] = view.view(r, c);
        }
        translation[r] = item.world(r, 3);
        viewTranslation[r] = view.view(r, 3);
    }
    const Vec3 right = viewRow[0], up = viewRow[1], forward{-viewRow[2][0], -viewRow[2][1], -viewRow[2][2]};
    Vec3 eye;
    for (int i = 0; i < 3; ++i)
        eye[i] = -(right[i] * viewTranslation[0] + up[i] * viewTranslation[1] - forward[i] * viewTranslation[2]);

    // Columns of cofactor(M) = det(M) * inverse(transpose(M)).
    const std::array<Vec3, 3> cofactor{cross(column[1], column[2]), cross(column[2], column[0]), cross(column[0], column[1])};
    const double det = dot(column[0], cofactor[0]);
    const double scale = std::sqrt(dot(column[0], column[0]) * dot(column[1], column[1]) * dot(column[2], column[2]));
    if (!(std::abs(det) > 1e-9 * scale)) fail("Transform is not invertible (a scale is zero)");

    const Vec3 offset{eye[0] - translation[0], eye[1] - translation[1], eye[2] - translation[2]};
    // Pixels per unit; a non-square pixel ratio goes into the right axis.
    const double pixelsX = std::abs(view.projection(0, 0)) * view.width / 2;
    const double pixelsY = std::abs(view.projection(1, 1)) * view.height / 2;
    camera.perspective = view.orthographic == 0;
    camera.focal_px = float(pixelsY);
    camera.near_depth = view.nearPlane;
    for (int i = 0; i < 3; ++i) {
        camera.eye[i] = float(dot(cofactor[i], offset) / det);
        camera.forward[i] = camera.view_direction[i] = float(dot(column[i], forward));
        camera.right[i] = float(dot(column[i], right) * pixelsX / pixelsY);
        camera.up[i] = float(dot(column[i], up));
        camera.rows[0][i] = float(dot(column[i], right) * pixelsX);
        camera.rows[1][i] = float(dot(column[i], up) * pixelsY);
    }

    out = {};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double sum = 0;
            for (int k = 0; k < 4; ++k)
                for (int l = 0; l < 4; ++l) sum += double(view.projection(r, k)) * view.view(k, l) * item.world(l, c);
            out.objectToClip[r][c] = float(sum);
            if (r < 3) out.objectToWorld[r][c] = item.world(r, c);
        }
    std::copy_n(out.objectToClip[0], 16, camera.view_projection);
    double largest = 0;
    for (const auto& c : cofactor) largest = std::max(largest, std::sqrt(dot(c, c)));
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) out.normalToWorld[r][c] = float(cofactor[c][r] / std::copysign(largest, det));
    for (int i = 0; i < 3; ++i) {
        out.eye[i] = float(view.orthographic ? -forward[i] : eye[i]);
        out.lightDirection[i] = view.lightDirection[i];
        out.lightColor[i] = view.lightColor[i];
        out.ambient[i] = view.ambient[i];
        out.color[i] = item.color[i];
        out.wireColor |= uint32_t(std::clamp(item.wireColor[i], 0.f, 1.f) * 255 + 0.5f) << (8 * i);
    }
    out.eye[3] = view.orthographic ? 0.f : 1.f;
    out.options = uint32_t(item.display & 15) | (view.reversedZ ? 16u : 0u) | (view.encodeGamma ? 32u : 0u);
}
}

// Buffers of one draw of one shape. In use by the GPU until its fence completes, so that several cameras and
// queued frames never overwrite each other. By then all buffers have decayed to COMMON.
struct Slot {
    std::vector<ComPtr<ID3D12Resource>> resources;
    cd::SurfaceBatchBuffers buffers;
    ComPtr<ID3D12Resource> constants;  // 256 B for the SDK, 256 B for drawing
    ComPtr<ID3D12Resource> influence;  // only after a content had one
    uint64_t fence = 0;
    uint64_t generation = 0;  // content held by buffers.control_points
};
Structure::~Structure() = default;

Content build_content(const ShapeInput& in, const Content& previous) {
    static std::atomic<uint64_t> generations{0};
    if (in.patchCount < 1 || in.countU < 2 || in.countV < 2 || in.degreeU < 1 || in.degreeV < 1 ||
        in.countU > 4096 || in.countV > 4096 || in.patchCount > 4096)
        fail("Invalid patch count, degree or control point count");
    const size_t count = size_t(in.countU) * in.countV * in.patchCount;
    double extent = 0;
    if (in.gpuPoints) {
        if (in.countU != 4 || in.countV != 4 || in.degreeU != 3 || in.degreeV != 3 || !in.knotsU.empty() || !in.knotsV.empty())
            fail("GPU control points must be bicubic Bezier pieces (4 x 4)");
        if (in.gpuPoints->GetDesc().Width < count * 16) fail("GPU control point buffer is too small");
    } else {
        if (in.points.size() != 3 * count) fail("Expected " + std::to_string(count) + " control points");
        if (!in.weights.empty() && in.weights.size() != count) fail("Expected " + std::to_string(count) + " weights");
        if (!in.influence.empty() && in.influence.size() != count) fail("Expected " + std::to_string(count) + " influence values");
        for (float x : in.points) {
            if (!std::isfinite(x)) fail("Control points must be finite");
            extent = std::max(extent, std::abs(double(x)));
        }
        for (float w : in.weights)
            if (!std::isfinite(w) || w <= 0) fail("Weights must be positive and finite");
    }
    for (const auto& [knots, points, degree] : {std::tuple{in.knotsU, in.countU, in.degreeU}, std::tuple{in.knotsV, in.countV, in.degreeV}}) {
        if (knots.empty() ? points != degree + 1 : knots.size() != size_t(points + degree + 1)) fail("Knot count does not match the control points");
        for (size_t i = 0; i < knots.size(); ++i)
            if (!std::isfinite(knots[i]) || (i && knots[i] < knots[i - 1])) fail("Knots must be finite and ascending");
    }
    const size_t pieces = (breakpoints(in.knotsU).size() - 1) * (breakpoints(in.knotsV).size() - 1) * in.patchCount;
    if (pieces > cd::surface_batch_max_patches)
        fail(std::to_string(pieces) + " pieces after decomposition; one shape holds at most " + std::to_string(cd::surface_batch_max_patches));

    const bool rational = in.gpuPoints ? in.gpuRational : !in.weights.empty() || in.degreeU != 3 || in.degreeV != 3;
    std::vector<double> key{double(in.degreeU), double(in.degreeV), double(in.countU), double(in.countV), double(in.patchCount),
                            double(rational), double(in.gpuPoints != nullptr), double(in.knotsU.size())};
    key.insert(key.end(), in.knotsU.begin(), in.knotsU.end());
    key.insert(key.end(), in.knotsV.begin(), in.knotsV.end());
    for (const Seam& s : in.seams)
        for (int x : {s.patchA, s.edgeA, s.patchB, s.edgeB, s.reversed}) key.push_back(x);

    Content result;
    result.generation = ++generations;
    if (previous.structure && previous.structure->key == key) {
        result.structure = previous.structure;
        if (!in.gpuPoints)
            for (size_t s = 0; s < in.seams.size(); ++s) check_seam_curves(in, extent, in.seams[s], "Seam " + std::to_string(s));
    } else {
        auto structure = std::make_shared<Structure>();
        structure->key = std::move(key);
        structure->gpuPoints = in.gpuPoints != nullptr;
        structure->desc.output = rational ? cd::SurfaceBatchOutput::shared_grid_rational : cd::SurfaceBatchOutput::shared_grid;
        structure->desc.patch_count = uint32_t(pieces);
        std::string reason;
        require(cd::build_surface_topology(pieces, adjacency(in, extent), structure->topology, structure->desc.group_count, reason), reason);
        result.structure = std::move(structure);
    }
    if (in.gpuPoints) result.gpuPoints = in.gpuPoints;
    else {
        result.packed = std::make_shared<const std::vector<float>>(pack(in, {in.points.begin(), in.points.end()}, rational, uint32_t(pieces)));
        if (!in.influence.empty()) {
            std::vector<double> values(3 * count);
            for (size_t i = 0; i < count; ++i) values[3 * i] = in.influence[i];
            result.influence = std::make_shared<const std::vector<float>>(pack(in, values, rational, uint32_t(pieces)));
        }
    }
    return result;
}

ComPtr<ID3D12Resource> create_buffer(ID3D12Device* device, uint64_t bytes, D3D12_HEAP_TYPE type, bool unordered) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (unordered) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ComPtr<ID3D12Resource> resource;
    check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
        type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ :
        type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : common, nullptr, IID_PPV_ARGS(&resource)));
    return resource;
}

void Renderer::init(ID3D12Device* d, const PixelStage* stage) {
    device = d;
    pixels = stage ? *stage : PixelStage{{{{surface_ps, sizeof surface_ps}, {surface_pixel_ps, sizeof surface_pixel_ps},
                                          {surface_rational_pixel_ps, sizeof surface_rational_pixel_ps}}}};
    std::string reason;
    generator = cd::SurfaceGenerator::create(d, reason);
    if (!generator) fail(reason);
    check(d->CreateRootSignature(0, surface_vs, sizeof surface_vs, IID_PPV_ARGS(&root)));
    D3D12_INDIRECT_ARGUMENT_DESC args[2]{};
    args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
    args[0].Constant = {0, 0, 2};
    args[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
    D3D12_COMMAND_SIGNATURE_DESC cmd{cd::surface_args_class_stride, 2, args, 0};
    check(d->CreateCommandSignature(&cmd, root.Get(), IID_PPV_ARGS(&signature)));
    const auto grid = cd::surface_shared_grid_indices();
    gridIndices = buffer(grid.size() * sizeof grid[0], D3D12_HEAP_TYPE_UPLOAD);
    upload(gridIndices.Get(), 0, grid.data(), grid.size() * sizeof grid[0]);
}

ID3D12PipelineState* Renderer::pipeline(const View& view, bool rational, bool wire, bool perPixel) {
    auto& pso = pipelines[{view.colorFormat, view.depthFormat, view.samples, view.reversedZ, rational, wire, perPixel}];
    if (pso) return pso.Get();
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
    d.pRootSignature = root.Get();
    if (rational) d.VS = {surface_rational_vs, sizeof surface_rational_vs};
    else d.VS = {surface_vs, sizeof surface_vs};
    d.PS = pixels.shaders[!perPixel ? 0 : rational ? 2 : 1];
    d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = wire ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = pixels.targets;
    std::fill_n(d.RTVFormats, pixels.targets, DXGI_FORMAT(view.colorFormat));
    d.DSVFormat = DXGI_FORMAT(view.depthFormat);
    d.DepthStencilState.DepthEnable = view.depthFormat != 0;
    d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    d.DepthStencilState.DepthFunc = view.reversedZ ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_LESS_EQUAL;
    d.SampleDesc.Count = UINT(view.samples);
    check(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso)));
    return pso.Get();
}

Slot& Renderer::acquire(Structure& s, uint64_t completed) {
    for (auto& slot : s.slots)
        if (slot->fence <= completed) return *slot;
    std::string reason;
    if (!s.topologyBuffer) {
        s.topologyBuffer = buffer(s.topology.size() * sizeof(uint32_t), D3D12_HEAP_TYPE_UPLOAD);
        upload(s.topologyBuffer.Get(), 0, s.topology.data(), s.topology.size() * sizeof(uint32_t));
    }
    auto slot = std::make_unique<Slot>();
    slot->constants = buffer(2 * constantBytes, D3D12_HEAP_TYPE_UPLOAD);
    auto& b = slot->buffers;
    b.frame_constants = {slot->constants.Get(), 0, constantBytes};
    b.topology = {s.topologyBuffer.Get(), 0, 0};
    b.shared_grid_indices = {gridIndices.Get(), 0, 0};
    std::vector<cd::SurfaceBufferRequirement> requirements;
    require(cd::surface_batch_requirements(s.desc, requirements, reason), reason);
    for (const auto& r : requirements) {
        Ref* ref = nullptr;
        switch (r.role) {
        case Role::frame_constants: case Role::topology: case Role::shared_grid_indices: continue;
        case Role::control_points: ref = &b.control_points; break;
        case Role::patch_states: ref = &b.patch_states; break;
        case Role::axis_groups: ref = &b.axis_groups; break;
        case Role::control: ref = &b.control; break;
        case Role::indirect_args: ref = &b.indirect_args; break;
        case Role::class_lists: ref = &b.class_lists; break;
        default: fail("Unexpected shared-grid buffer");
        }
        const bool uploaded = r.role == Role::control_points && !s.gpuPoints;
        slot->resources.push_back(buffer(r.bytes, uploaded ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT, r.unordered_access));
        *ref = {slot->resources.back().Get(), 0, r.bytes};
    }
    require(cd::check_surface_batch_buffers(s.desc, b, reason), reason);
    s.slots.push_back(std::move(slot));
    return *s.slots.back();
}

// Shapes drop their structure on the main thread; the GPU resources go here once no frame uses them.
void Renderer::collect(uint64_t completed) {
    std::erase_if(structures, [&](const auto& s) {
        std::erase_if(s->slots, [&](const auto& slot) { return slot->fence + idleFences < completed; });
        return s.use_count() == 1 &&
               std::all_of(s->slots.begin(), s->slots.end(), [&](const auto& slot) { return slot->fence <= completed; });
    });
}

void Renderer::prepare(ID3D12GraphicsCommandList* list, Frame& frame, uint64_t completed, uint64_t next, const RequestState& request) {
    collect(completed);
    for (auto& d : frame.draws) try {
        auto& structure = *d.content.structure;
        cd::SurfaceCamera camera;
        DrawConstants draw;
        fill_constants(frame.view, d.item, camera, draw);
        if (std::find(structures.begin(), structures.end(), d.content.structure) == structures.end())
            structures.push_back(d.content.structure);
        Slot& slot = acquire(structure, completed);
        slot.fence = next;
        auto& b = slot.buffers;

        std::string reason;
        const Lod& lod = frame.view.lod;
        cd::SurfaceFrameOptions options;
        options.tolerance_px = lod.pixels;
        options.criterion = castelia::LodCriterion(lod.criterion);
        options.normal_tolerance_deg = lod.normalDegrees;
        options.depth_tolerance = lod.depth;
        options.fixed_nu = uint32_t(lod.fixedU);
        options.fixed_nv = uint32_t(lod.fixedV);
        options.points_dirty = slot.generation != d.content.generation;
        std::array<std::byte, constantBytes> constants;
        require(cd::fill_surface_frame_constants(structure.desc, camera, options, constants, reason), reason);
        upload(slot.constants.Get(), 0, constants.data(), constants.size());
        upload(slot.constants.Get(), constantBytes, &draw, sizeof draw);
        if (structure.gpuPoints) {
            // Copy, so that the host may write its buffer again while this frame is in flight.
            if (options.points_dirty) {
                request(d.content.gpuPoints.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
                list->CopyBufferRegion(b.control_points.resource, 0, d.content.gpuPoints.Get(), 0, b.control_points.size);
                const auto readable = barrier(b.control_points, D3D12_RESOURCE_STATE_COPY_DEST, allShaders);  // LOD, vertices and pixels
                list->ResourceBarrier(1, &readable);
            }
        } else if (options.points_dirty) {
            upload(b.control_points.resource, 0, d.content.packed->data(), d.content.packed->size() * sizeof(float));
        }
        if (options.points_dirty && d.content.influence) {
            const auto& values = *d.content.influence;
            if (!slot.influence) slot.influence = buffer(values.size() * sizeof(float), D3D12_HEAP_TYPE_UPLOAD);
            upload(slot.influence.Get(), 0, values.data(), values.size() * sizeof(float));
        }
        slot.generation = d.content.generation;

        const D3D12_RESOURCE_BARRIER before[] = {
            barrier(b.patch_states, common, uav), barrier(b.axis_groups, common, uav), barrier(b.control, common, uav),
            barrier(b.indirect_args, common, uav), barrier(b.class_lists, common, uav)};
        list->ResourceBarrier(UINT(std::size(before)), before);
        require(generator->record_front_end(list, structure.desc, b, reason), reason);
        const D3D12_RESOURCE_BARRIER after[] = {
            barrier(b.indirect_args, uav, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT), barrier(b.class_lists, uav, shader)};
        list->ResourceBarrier(UINT(std::size(after)), after);
        d.slot = &slot;
        if (frame.view.measuredShape && frame.view.measuredShape == d.item.shape)
            meter.record(device.Get(), list, b.patch_states, structure.desc.patch_count, frame.view.measurement, d.item.shape, next);
    } catch (const std::exception& e) {
        frame.error = "Shape " + std::to_string(d.item.shape) + ": " + e.what();  // the other shapes are still drawn
    }
}

// Runs inside the host's render pass: no barriers, no dispatches.
void Renderer::draw(ID3D12GraphicsCommandList* list, Frame& frame, uint64_t next) {
    const D3D12_VIEWPORT viewport{0, 0, frame.view.width, frame.view.height, 0, 1};
    const D3D12_RECT rect{0, 0, LONG(frame.view.width), LONG(frame.view.height)};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &rect);
    list->SetGraphicsRootSignature(root.Get());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_INDEX_BUFFER_VIEW indices{gridIndices->GetGPUVirtualAddress(), UINT(gridIndices->GetDesc().Width), DXGI_FORMAT_R32_UINT};
    list->IASetIndexBuffer(&indices);
    for (auto& d : frame.draws) {
        if (!d.slot) continue;
        d.slot->fence = std::max(d.slot->fence, next);
        const bool rational = d.content.structure->desc.output == cd::SurfaceBatchOutput::shared_grid_rational;
        const auto& b = d.slot->buffers;
        list->SetGraphicsRootConstantBufferView(1, d.slot->constants->GetGPUVirtualAddress() + constantBytes);
        list->SetGraphicsRootShaderResourceView(2, b.control_points.address());
        list->SetGraphicsRootShaderResourceView(3, b.topology.address());
        list->SetGraphicsRootShaderResourceView(4, b.class_lists.address());
        enum { shaded = 0, wireOnly = 1, solidAndWire = 2, normal = 4, influence = 6, zebra = 7 };
        const bool colored = d.item.display == influence && d.content.influence;
        list->SetGraphicsRootShaderResourceView(5, colored ? d.slot->influence->GetGPUVirtualAddress() : b.control_points.address());
        list->SetGraphicsRoot32BitConstant(0, colored, 3);
        const int display = d.item.display;
        // The evaluation in every pixel is only worth its cost where the normal decides the color.
        const bool perPixel = d.item.normals == 1 && (display == shaded || display == solidAndWire || display == normal || display == zebra);
        for (UINT wire : {0u, 1u}) {
            if (wire ? !d.item.overlay && d.item.display != wireOnly && d.item.display != solidAndWire : d.item.display == wireOnly) continue;
            list->SetPipelineState(pipeline(frame.view, rational, wire != 0, perPixel && !wire));
            list->SetGraphicsRoot32BitConstant(0, wire, 2);
            list->ExecuteIndirect(signature.Get(), cd::surface_args_class_count, b.indirect_args.resource,
                                  cd::surface_args_classes_offset, nullptr, 0);
        }
    }
}

size_t Renderer::slot_count() const {
    size_t count = 0;
    for (const auto& s : structures) count += s->slots.size();
    return count;
}

ID3D12Resource* Renderer::indirect_args(const Frame::Draw& draw) { return draw.slot->buffers.indirect_args.resource; }
const cd::SurfaceBatchBuffers& Renderer::batch_buffers(const Frame::Draw& draw) { return draw.slot->buffers; }
