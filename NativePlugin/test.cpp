// Draws through the same Renderer as the Unity plugin, without Unity.
#include "test_host.hpp"
#include <fstream>
#include <random>
#include "gpu_wave_cs.h"
#include "grid_probe_cs.h"
#include "seam_probe_cs.h"

namespace {
// 2 x 2 patches over [-1, 1]^2 with a curved height field. Patch 3 has both parameters reversed.
Shape quad_of_patches(bool rational) {
    Shape s;
    s.patches = 4;
    if (rational) s.degreeU = s.degreeV = 2, s.countU = s.countV = 3;
    const int n = s.countU - 1;
    for (int p = 0; p < 4; ++p)
        for (int i = 0; i <= n; ++i)
            for (int j = 0; j <= n; ++j) {
                const int a = p == 3 ? n - i : i, b = p == 3 ? n - j : j;
                const int gu = (p / 2) * n + a, gv = (p % 2) * n + b;
                const float x = float(gu) / n - 1, z = float(gv) / n - 1;
                s.points.insert(s.points.end(), {x, 0.25f * std::cos(2.3f * x + 0.4f) * std::cos(1.7f * z), z});
                if (rational) s.weights.push_back(0.4f + 0.13f * float((gu * 7 + gv * 5) % 9));
            }
    s.seams = {{0, 1, 2, 0, 0}, {0, 3, 1, 2, 0}, {1, 1, 3, 1, 1}, {2, 3, 3, 3, 1}};
    return s;
}

// Quarter cylinder: exact arc in x and y with weight sqrt(2)/2, copied along z.
Shape quarter_cylinder(float weight) {
    Shape s;
    s.degreeU = 2; s.degreeV = 1; s.countU = 3; s.countV = 2;
    const float arc[3][2] = {{1, 0}, {1, 1}, {0, 1}};
    for (int i = 0; i < 3; ++i)
        for (float z : {-1.f, 1.f}) {
            s.points.insert(s.points.end(), {arc[i][0], arc[i][1], z});
            s.weights.push_back(i == 1 ? weight : 1);
        }
    s.update();
    return s;
}

// Four rational patches like quad_of_patches with random weights, boundary curves and inner points. The inner points
// differ in height, so the pieces ask for different subdivisions along the same edge.
Shape uneven_patches(std::mt19937& random) {
    auto between = [&](float a, float b) { return a + (b - a) * float(random() >> 8) / float(1 << 24); };
    float height[5][5], weight[5][5];
    for (int u = 0; u < 5; ++u)
        for (int v = 0; v < 5; ++v) {
            const bool inner = u % 2 && v % 2;
            height[u][v] = inner ? between(-0.1f, 0.1f) : between(-0.5f, 0.5f);
            weight[u][v] = std::exp(between(-1.6f, 1.6f));
        }
    const uint32_t steep = random() % 4;
    height[1 + 2 * (steep / 2)][1 + 2 * (steep % 2)] = between(1.5f, 2.5f);
    Shape s = quad_of_patches(true);
    for (size_t i = 0; i < s.weights.size(); ++i) {
        const int u = int(std::lround(2 * s.points[3 * i] + 2)), v = int(std::lround(2 * s.points[3 * i + 2] + 2));
        s.points[3 * i + 1] = height[u][v];
        s.weights[i] = weight[u][v];
    }
    s.update();
    return s;
}

struct SeamReport {
    int differentRequests = 0;  // edges whose pieces asked for different subdivisions
    int differentCounts = 0;    // edges whose final subdivisions differ
    int differentVertices = 0;  // vertices of equally divided edges that are not bitwise equal
};
// Reads back what the GPU decided and the vertices it uses along each seam. The shape consists of Bezier patches.
using Row = std::array<float, 4>;
// What a compute shader reads from the prepared buffers of one shape. rows: results per piece.
std::vector<Row> probe(Gpu& gpu, const View& view, const Shape& shape, D3D12_SHADER_BYTECODE code, UINT rows, UINT perPiece = 1) {
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pso;
    check(gpu.device->CreateRootSignature(0, code.pShaderBytecode, code.BytecodeLength, IID_PPV_ARGS(&root)));
    D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = root.Get();
    pd.CS = code;
    check(gpu.device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)));
    const auto& desc = shape.content.structure->desc;
    const uint64_t bytes = uint64_t(desc.patch_count) * rows * sizeof(Row);
    auto result = gpu.linear(D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    auto readback = gpu.linear(D3D12_HEAP_TYPE_READBACK, bytes, D3D12_RESOURCE_STATE_COPY_DEST);
    Frame frame;
    frame.view = view;
    frame.draws.push_back({Item{0, shaded, place(0, 0, 0)}, shape.content});
    gpu.begin();
    gpu.renderer.prepare(gpu.list.Get(), frame, gpu.serial, gpu.serial + 1, {});
    if (!frame.error.empty()) throw std::runtime_error(frame.error);
    const auto& b = Renderer::batch_buffers(frame.draws[0]);
    gpu.transition(b.patch_states.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    gpu.transition(result.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    gpu.list->SetComputeRootSignature(root.Get());
    gpu.list->SetPipelineState(pso.Get());
    gpu.list->SetComputeRoot32BitConstant(0, desc.output == cd::SurfaceBatchOutput::shared_grid_rational, 0);
    gpu.list->SetComputeRootShaderResourceView(1, b.control_points.address());
    gpu.list->SetComputeRootShaderResourceView(2, b.topology.address());
    gpu.list->SetComputeRootShaderResourceView(3, b.patch_states.address());
    gpu.list->SetComputeRootUnorderedAccessView(4, result->GetGPUVirtualAddress());
    gpu.list->Dispatch(desc.patch_count, perPiece, perPiece);
    gpu.transition(result.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    gpu.list->CopyResource(readback.Get(), result.Get());
    gpu.submit();
    void* mapped = nullptr;
    check(readback->Map(0, nullptr, &mapped));
    std::vector<Row> values(desc.patch_count * rows);
    std::memcpy(values.data(), mapped, bytes);
    const D3D12_RANGE none{};
    readback->Unmap(0, &none);
    return values;
}
// Position (and flags) and normal of vertex (i, j) of piece p, 64 x 64 cells.
struct Grid {
    std::vector<Row> rows;
    Grid(Gpu& gpu, const View& view, const Shape& s) : rows(probe(gpu, view, s, {grid_probe_cs, sizeof grid_probe_cs}, 2 * 65 * 65, 65)) {}
    const Row& position(int p, int i, int j) const { return rows[2 * (65 * (65 * p + i) + j)]; }
    const Row& normal(int p, int i, int j) const { return rows[2 * (65 * (65 * p + i) + j) + 1]; }
};

SeamReport probe_seams(Gpu& gpu, const View& view, const Shape& shape, const std::vector<Seam>& seams) {
    const auto values = probe(gpu, view, shape, {seam_probe_cs, sizeof seam_probe_cs}, 261);
    const Row* rows = values.data();
    SeamReport report;
    for (const Seam& s : seams) {
        const Row *a = rows + 261 * s.patchA, *c = rows + 261 * s.patchB;
        report.differentRequests += a[260][s.edgeA < 2] != c[260][s.edgeB < 2];
        const Row *edgeA = a + 65 * s.edgeA, *edgeB = c + 65 * s.edgeB;
        const int count = int(edgeA[0][3]);
        if (count != int(edgeB[0][3])) {
            ++report.differentCounts;
            continue;
        }
        for (int k = 0; k <= count; ++k)
            report.differentVertices += std::memcmp(&edgeA[k], &edgeB[s.reversed ? count - k : k], 12) != 0;
    }
    return report;
}

// n x n patches over [-1, 1]^2 on one height field, with all inner seams.
Shape patch_grid(int n) {
    Shape s;
    s.patches = n * n;
    for (int pu = 0; pu < n; ++pu)
        for (int pv = 0; pv < n; ++pv) {
            for (int k = 0; k < 16; ++k) {
                const float x = float(6 * pu + 2 * (k / 4)) / (3 * n) - 1, z = float(6 * pv + 2 * (k % 4)) / (3 * n) - 1;
                s.points.insert(s.points.end(), {x, 0.2f * std::cos(4 * x) * std::cos(3 * z), z});
            }
            const int p = pu * n + pv;
            if (pu + 1 < n) s.seams.push_back({p, 1, p + n, 0, 0});
            if (pv + 1 < n) s.seams.push_back({p, 3, p + 1, 2, 0});
        }
    s.update();
    return s;
}

// The cylinder of the Unity sample: four closed quarters around y, u = arc, v = height.
Shape cylinder() {
    const float ring[8][2] = {{1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}, {-1, -1}, {0, -1}, {1, -1}};
    Shape s;
    s.degreeU = 2; s.degreeV = 1; s.countU = 3; s.countV = 2; s.patches = 4;
    for (int p = 0; p < 4; ++p) {
        for (int i = 0; i < 3; ++i)
            for (float y : {-0.8f, 0.8f}) {
                const auto& c = ring[(2 * p + i) % 8];
                s.points.insert(s.points.end(), {0.8f * c[0], y, 0.8f * c[1]});
                s.weights.push_back(i == 1 ? std::sqrt(0.5f) : 1);
            }
        s.seams.push_back({p, 1, (p + 1) % 4, 0, 0});
    }
    s.update();
    return s;
}

// Asks for statistics of one shape next to a second one that must not be counted.
Measurement measure(Gpu& gpu, View view, const Shape& shape, int id, std::string* error = nullptr) {
    static const Shape other = grid4(0.4f);
    view.measuredShape = 7;
    view.measurement = id;
    Frame frame;
    frame.view = view;
    frame.draws.push_back({Item{8, shaded, place(0, 0, 0)}, other.content});
    frame.draws.push_back({Item{7, shadedWire, place(0, 0, 0)}, shape.content});
    gpu.begin();
    gpu.renderer.prepare(gpu.list.Get(), frame, gpu.serial, gpu.serial + 1, {});
    const bool early = !gpu.renderer.take_measurements(gpu.serial).empty();
    gpu.submit();
    if (error) *error = frame.error;
    auto done = gpu.renderer.take_measurements(gpu.serial);
    if (early || done.size() > 1 || (!done.empty() && (done[0].id != id || done[0].shape != 7))) throw std::runtime_error("Unexpected measurement");
    return done.empty() ? Measurement{} : done[0];
}

// PPM files for a look at the results: surface_test.exe <existing directory>
std::string outputDirectory;
void save(const Image& image, const std::string& name) {
    if (outputDirectory.empty()) return;
    std::ofstream file(outputDirectory + "/" + name + ".ppm", std::ios::binary);
    file << "P6 " << side << ' ' << side << " 255\n";
    for (uint32_t c : image) file.write(reinterpret_cast<const char*>(&c), 3);
}

void run(Gpu& gpu) {
    const float oblique = std::atan(0.75f);
    const View inspector = camera(oblique, 10, 0.8f, false, false);
    const View scene = camera(oblique, 4, 1.5f, true, true);

    // Existing regressions: Bezier deformation, NURBS weight 1 -> 6 -> 1, solid and wire, identical images after restoring.
    {
        Shape s = grid4(0);
        const auto flat = gpu.shot(inspector, {{&s}});
        Shape lifted = grid4(0.65f);
        s.points = lifted.points;
        const auto* structure = s.content.structure.get();
        s.update();
        const auto curved = gpu.shot(inspector, {{&s}});
        const auto lines = gpu.shot(inspector, {{&s, place(0, 0, 0), wire}});
        s = grid4(0);
        const auto restored = gpu.shot(inspector, {{&s}});
        expect(coverage(flat) > 90000 && coverage(curved) > 90000 && flat != curved, "Bezier deformation changes the image");
        expect(coverage(lines) > 0 && coverage(lines) < coverage(curved), "Bezier wireframe");
        expect(flat == restored, "Bezier restored bit for bit");
        lifted.points[3 * 5 + 1] = 0.7f;
        const auto* before = lifted.content.structure.get();
        lifted.update();
        expect(structure != nullptr && before == lifted.content.structure.get(), "Moving a point reuses the topology");
        save(curved, "bezier");

        Shape n = grid4(0.65f, true);
        const auto base = gpu.shot(inspector, {{&n}});
        n.weights[5] = 6;
        n.update();
        const auto weighted = gpu.shot(inspector, {{&n}});
        const auto weightedLines = gpu.shot(inspector, {{&n, place(0, 0, 0), wire}});
        n.weights[5] = 1;
        n.update();
        expect(coverage(base) > 90000 && coverage(weighted) > 90000 && base != weighted, "NURBS weight 1 -> 6 changes the image");
        expect(coverage(weightedLines) > 0 && coverage(weightedLines) < coverage(weighted), "NURBS wireframe");
        expect(base == gpu.shot(inspector, {{&n}}), "NURBS weight back to 1 restores the image");
        expect(n.content.structure->desc.patch_count == 4, "NURBS decomposes into 2 x 2 pieces");
        save(weighted, "nurbs_weighted");
    }

    // Two cameras and two shapes in one command list do not exchange inputs.
    {
        Shape a = grid4(0.65f), b = grid4(0.4f, true);
        const View top = camera(1.4f, 6, 2, true, true);
        const std::vector<Drawn> left{{&a, place(-0.6f, 0, 0)}, {&b, place(0.6f, 0.1f, 0.2f)}}, right{{&b, place(0, 0, 0.5f)}};
        const auto soloLeft = gpu.shot(scene, left), soloRight = gpu.shot(top, right);
        const auto both = gpu.shots({{scene, left}, {top, right}}, 0);
        expect(both[0] == soloLeft && both[1] == soloRight && soloLeft != soloRight, "Two views in one list equal their solo images");
        // A frame keeps the content it was submitted with.
        Frame f;
        f.draws.push_back({Item{}, a.content});
        a.points[1] = 0.5f;
        a.update();
        expect(f.draws[0].content.generation != a.content.generation && f.draws[0].content.packed != a.content.packed, "Submitted frames keep their input");
    }

    // Mixed Bezier and NURBS share depth in either order, with normal and reversed Z.
    for (bool reversed : {false, true}) {
        const View v = camera(oblique, 4, 1.5f, true, reversed);
        Shape a = grid4(0.65f), b = grid4(-0.3f, true);
        const Drawn first{&a, place(0, 0, 0), pieces}, second{&b, place(0.2f, 0.25f, 0.1f), normals};
        const auto ab = gpu.shot(v, {first, second}), ba = gpu.shot(v, {second, first});
        const auto onlyA = gpu.shot(v, {first}), onlyB = gpu.shot(v, {second});
        int fromA = 0, fromB = 0, other = 0;
        for (size_t i = 0; i < ab.size(); ++i) {
            if (!onlyA[i] || !onlyB[i]) continue;
            fromA += ab[i] == onlyA[i];
            fromB += ab[i] == onlyB[i];
            other += ab[i] != onlyA[i] && ab[i] != onlyB[i];
        }
        const std::string z = reversed ? " (reversed Z)" : " (normal Z)";
        expect(ab == ba && fromA > 1000 && fromB > 1000 && other == 0, "Bezier and NURBS occlude each other" + z);
        save(ab, reversed ? "mixed_reversed" : "mixed");
        // Depth already written by the host hides the part behind it.
        const float distance = 4, zn = 0.05f, zf = 100;
        const float d = zf / (zf - zn) * (1 - zn / distance);
        const auto clipped = gpu.shot(v, {first}, reversed ? 1 - d : d);
        expect(coverage(clipped) > 1000 && coverage(clipped) < coverage(onlyA) - 1000, "Existing depth hides the far part" + z);
    }

    // LOD follows distance, field of view, object scale and render size.
    {
        Shape a = grid4(0.65f);
        auto count = [&](const View& v, const Matrix& m) {
            gpu.shot(v, {{&a, m}});
            return gpu.triangles[0];
        };
        const auto near_ = camera(oblique, 3, 1.5f, true, true), far_ = camera(oblique, 60, 1.5f, true, true);
        const auto tele = camera(oblique, 60, 30, true, true);
        const int n = count(near_, place(0, 0, 0)), f = count(far_, place(0, 0, 0)), t = count(tele, place(0, 0, 0));
        const int scaled = count(far_, place(0, 0, 0, 20, 20, 20));
        std::printf("      triangles near=%d far=%d narrow fov=%d scaled=%d\n", n, f, t, scaled);
        expect(n > f && t > f && scaled > f && count(near_, place(0, 0, 0)) == n, "LOD depends on distance, field of view and scale");
        const auto colorNear = gpu.shot(near_, {{&a, place(0, 0, 0), subdivision}});
        save(colorNear, "subdivision");
        // Uniform scale with a matching distance gives the same picture, so it must give the same LOD.
        expect(count(camera(oblique, 6, 1.5f, true, true), place(0, 0, 0, 2, 2, 2)) == n, "Object-space camera matches the transform");
        // Crossing the near plane must stay finite and within the limit.
        Shape plane = grid4(0);
        const auto inside = gpu.shot(camera(oblique, 0.3f, 1.5f, true, true), {{&plane}});
        expect(coverage(inside) > 0 && gpu.triangles[0] <= 8192, "Shape crossing the near plane");
        // Orthographic LOD.
        const int o1 = count(camera(oblique, 10, 0.02f, false, true), place(0, 0, 0)), o2 = count(camera(oblique, 10, 0.8f, false, true), place(0, 0, 0));
        expect(o2 > o1, "Orthographic LOD depends on size");
    }

    // Normals use the inverse transpose; the back side is lit; degenerate shapes give no NaN.
    {
        Shape slope = grid4(0);
        for (int i = 0; i < 16; ++i) slope.points[3 * i + 1] = slope.points[3 * i];  // y = x
        slope.update();
        for (float sy : {3.f, -3.f}) {
            const auto image = gpu.shot(inspector, {{&slope, place(0, 0, 0, 1, sy, 1), normals}});
            // y = sy * x: normal (Su x Sv) = (sy, -1, 0) / |..| for Su = (1, sy, 0), Sv = (0, 0, 1), up to the sign of the determinant.
            const float length = std::sqrt(sy * sy + 1), flip = sy < 0 ? -1.f : 1.f;
            const float nx = flip * sy / length, ny = flip * -1 / length;
            const uint32_t c = image[side * side / 2 + side / 2];
            const float px = (c & 255) / 255.f * 2 - 1, py = (c >> 8 & 255) / 255.f * 2 - 1;
            expect(std::abs(px - nx) < 0.02f && std::abs(py - ny) < 0.02f, sy > 0 ? "Normal under non-uniform scale" : "Normal under mirroring");
        }
        Shape a = grid4(0.65f);
        const auto below = gpu.shot(camera(-oblique, 10, 0.8f, false, true), {{&a}});
        expect(coverage(below) > 90000, "Back side is visible");
        Shape point = grid4(0);
        for (int i = 0; i < 16; ++i) for (int c = 0; c < 3; ++c) if (i % 4 == 0) point.points[3 * i + c] = 0;  // collapsed edge
        point.update();
        const auto collapsed = gpu.shot(inspector, {{&point}});
        const auto lit = std::count_if(collapsed.begin(), collapsed.end(), [](uint32_t c) { return (c >> 16) > 40; });
        expect(coverage(collapsed) > 10000 && lit == coverage(collapsed), "Collapsed edge has no black (NaN) pixels");
        Frame flat;
        flat.view = scene;
        flat.draws.push_back({Item{7, 0, place(0, 0, 0, 1, 0, 1)}, a.content});
        flat.draws.push_back({Item{8, 0, place(0, 0, 0)}, a.content});
        gpu.begin();
        gpu.renderer.prepare(gpu.list.Get(), flat, gpu.serial, gpu.serial + 1, {});
        gpu.submit();
        expect(!flat.error.empty() && !flat.draws[0].slot && flat.draws[1].slot, "Zero scale is reported without stopping other shapes");
    }

    // Seams: reversed edges, a corner of four patches, different subdivisions; oblique and top views.
    for (bool rational : {false, true}) {
        Shape s = quad_of_patches(rational);
        s.update();
        int cracks = 0, visible = 1 << 30;
        for (float pitch : {0.5f, 0.9f, 1.2f, 1.5707f})
            for (float distance : {3.f, 3.3f, 7.f}) {
                const auto image = gpu.shot(camera(pitch, distance, 1.5f, true, true), {{&s, place(0, 0, 0), pieces}});
                cracks += holes(image);
                visible = std::min(visible, coverage(image));
            }
        const std::string kind = rational ? "rational" : "Bezier";
        expect(cracks == 0 && visible > 5000, "No cracks across reversed seams and the shared corner (" + kind + ")");
        save(gpu.shot(scene, {{&s, place(0, 0, 0), pieces}}), "seams_" + kind);
        // The same patches without seam information crack, so the check above can fail.
        Shape loose = s;
        loose.seams.clear();
        loose.update();
        int looseCracks = 0;
        for (float pitch : {0.5f, 0.9f, 1.2f, 1.5707f})
            for (float distance : {3.f, 3.3f, 7.f})
                looseCracks += holes(gpu.shot(camera(pitch, distance, 1.5f, true, true), {{&loose, place(0, 0, 0), pieces}}));
        std::printf("      crack pixels with seams=%d without=%d\n", cracks, looseCracks);
        Shape broken = s;
        broken.points[3 * (s.countU * s.countV - 1) + 1] += 0.1f;
        expect(broken.reason().find("boundary control points differ") != std::string::npos, "Seam with a gap is rejected (" + kind + ")");
        broken = s;
        broken.seams[2].reversed = 0;
        expect(!broken.reason().empty(), "Seam with the wrong direction is rejected (" + kind + ")");
        if (!rational) continue;
        broken = s;
        broken.weights[s.countU * s.countV - 1] *= 2;
        expect(broken.reason().find("boundary weights differ") != std::string::npos, "Seam with different weights is rejected");
    }
    // The smallest such case: one steep patch next to three flat ones, including the reversed one and the common corner.
    {
        Shape s = quad_of_patches(true);
        s.points[3 * 4 + 1] = 2;  // inner point of patch 0
        s.update();
        Shape loose = s;
        loose.seams.clear();
        loose.update();
        const View v = camera(0.7f, 3.5f, 1.5f, true, true);
        const SeamReport joined = probe_seams(gpu, v, s, s.seams), separate = probe_seams(gpu, v, loose, s.seams);
        std::printf("      steep patch: requests differ on %d of 4 edges, counts %d joined / %d separate\n",
                    joined.differentRequests, joined.differentCounts, separate.differentCounts);
        expect(joined.differentRequests > 0 && joined.differentCounts == 0 && joined.differentVertices == 0 && separate.differentCounts > 0,
               "A steep rational patch and its neighbours agree on their seams, and only because of the seams");
    }
    // Rational seams under different weights, curvatures, angles and distances. Each case is drawn and read back with the
    // seams and, as a control, without them: the control must fail, otherwise the check proves nothing.
    {
        std::mt19937 random(20261225);
        SeamReport joined, separate;
        int cases = 0, undetected = 0, cracks = 0, looseCracks = 0, crackedCases = 0;
        for (int seed = 0; seed < 32; ++seed) {
            const Shape s = uneven_patches(random);
            Shape loose = s;
            loose.seams.clear();
            loose.update();
            for (float pitch : {0.7f, 1.1f, 1.5707f})
                for (float distance : {3.5f, 8.f}) {
                    const View v = camera(pitch, distance, 1.5f, true, true);
                    const SeamReport a = probe_seams(gpu, v, s, s.seams), b = probe_seams(gpu, v, loose, s.seams);
                    joined.differentRequests += a.differentRequests;
                    joined.differentCounts += a.differentCounts;
                    joined.differentVertices += a.differentVertices;
                    separate.differentCounts += b.differentCounts;
                    if (a.differentRequests) {
                        ++cases;
                        undetected += b.differentCounts == 0;
                    }
                    cracks += holes(gpu.shot(v, {{&s, place(0, 0, 0), pieces}}));
                    const int open = holes(gpu.shot(v, {{&loose, place(0, 0, 0), pieces}}));
                    looseCracks += open;
                    crackedCases += open > 0;
                }
        }
        std::printf("      192 cases, %d with different requests on a seam; edges: requests differ %d, counts differ %d joined / %d separate; "
                    "vertices differ %d; crack pixels %d joined / %d separate (%d cases)\n",
                    cases, joined.differentRequests, joined.differentCounts, separate.differentCounts, joined.differentVertices, cracks,
                    looseCracks, crackedCases);
        expect(cases > 100 && joined.differentCounts == 0 && joined.differentVertices == 0, "Rational seams: equal subdivisions and bitwise equal vertices");
        expect(cracks == 0, "Rational seams: no crack pixels");
        expect(undetected == 0 && looseCracks > 0, "Rational seams: the same checks fail when the seams are left out");
    }
    // Seam between NURBS patches with inner knots.
    {
        Shape n = grid4(0.3f, true);
        n.patches = 2;
        const auto one = n.points;
        for (int i = 0; i < 16; ++i) {
            const int q = 4 * (3 - i / 4) + i % 4;  // starts at the u_max edge of the first patch
            n.points.insert(n.points.end(), {2 - one[3 * q], one[3 * q + 1], one[3 * q + 2]});
        }
        n.weights.assign(32, 1);
        n.weights[13] = n.weights[17] = 3;
        n.seams = {{0, 1, 1, 0, 0}};
        n.update();
        const auto image = gpu.shot(camera(1.2f, 5, 1.5f, true, true), {{&n, place(-1, 0, 0), pieces}});
        expect(n.content.structure->desc.patch_count == 8 && holes(image) == 0 && coverage(image) > 20000, "NURBS seam connects the decomposed pieces");
    }

    // Inner knots of different multiplicity: equal control points and spans, but another curve when reversed.
    {
        std::vector<float> points, weights(24, 1);
        for (int p = 0; p < 2; ++p)
            for (int i = 0; i < 2; ++i)
                for (int j = 0; j < 6; ++j) points.insert(points.end(), {float(p + i), 0, float(p == 0 ? j : 5 - j)});
        auto reason = [&](std::vector<double> knotsV, bool reversed) -> std::string {
            const Seam seam[] = {{0, 1, 1, 0, reversed}};
            std::vector<float> own = points;
            if (!reversed)
                for (int j = 0; j < 12; ++j) own[3 * (12 + j) + 2] = float(j % 6);
            ShapeInput in;
            in.degreeU = 1; in.degreeV = 2; in.countU = 2; in.countV = 6; in.patchCount = 2;
            in.points = own; in.weights = weights; in.knotsV = knotsV; in.seams = seam;
            const std::vector<double> knotsU{0, 0, 1, 1};
            in.knotsU = knotsU;
            try {
                build_content(in, {});
                return {};
            } catch (const std::exception& e) {
                return e.what();
            }
        };
        const std::vector<double> uneven{0, 0, 0, 0.25, 0.25, 0.75, 1, 1, 1};
        expect(reason(uneven, true).find("different degrees or knots") != std::string::npos, "Reversed seam with asymmetric knot multiplicity is rejected");
        expect(reason(uneven, false).empty(), "The same knots in the same direction are accepted");
        expect(reason({0, 0, 0, 0.25, 0.5, 0.75, 1, 1, 1}, true).empty() && reason({2, 2, 2, 3, 3, 4, 5, 5, 5}, true).size() > 0 &&
               reason({-1, -1, -1, 0, 1, 2, 3, 3, 3}, true).empty(), "Symmetric knots can be reversed, in any parameter range");

        // A Bezier axis without knots against the same axis with explicit knots.
        Shape s = quad_of_patches(true);
        ShapeInput in;
        in.degreeU = in.degreeV = 2; in.countU = in.countV = 3; in.patchCount = 2;
        std::vector<float> two(s.points.begin(), s.points.begin() + 27);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) {
                const int q = 3 * (6 + i);  // v_min of the second patch is u_max of the first
                two.insert(two.end(), {two[q] + float(j), two[q + 1], two[q + 2]});
            }
        const std::vector<float> ones(18, 1);
        const std::vector<double> bezier{3, 3, 3, 7, 7, 7};
        const Seam corner[] = {{0, 1, 1, 2, 0}};
        in.points = two; in.weights = ones; in.knotsV = bezier; in.seams = corner;
        const Content content = build_content(in, {});
        expect(content.structure->desc.patch_count == 2, "An edge along u joins an edge along v, with implicit and explicit Bezier knots");
    }

    // Bicubic B-spline without weights: decomposed, drawn by the non-rational path.
    {
        Shape b;
        b.countU = b.countV = 5;
        b.knots = {0, 0, 0, 0, 0.5, 1, 1, 1, 1};
        for (int i = 0; i < 25; ++i)
            b.points.insert(b.points.end(), {(i / 5) / 2.f - 1, i == 12 ? 0.8f : 0, (i % 5) / 2.f - 1});
        b.update();
        const auto image = gpu.shot(scene, {{&b}});
        expect(b.content.structure->desc.patch_count == 4 && b.content.structure->desc.output == cd::SurfaceBatchOutput::shared_grid &&
               coverage(image) > 10000 && holes(image) == 0, "Bicubic B-spline decomposes into non-rational pieces");
    }

    // The exact arc: every pixel of the quarter cylinder seen along z lies at radius 1.
    {
        const View axis = camera(0, 10, 0.8f, false, true);
        const float exact = std::sqrt(0.5f);
        auto silhouette = [&](float weight) {
            Shape c = quarter_cylinder(weight);
            // A slight rotation about x keeps the thin wall visible; the wire display draws its outline.
            return gpu.shot(axis, {{&c, place(0, 0, 0), wire}});
        };
        const auto arc = silhouette(exact), square = silhouette(1), again = silhouette(exact);
        float worst = 0;
        for (UINT y = 0; y < side; ++y)
            for (UINT x = 0; x < side; ++x) {
                if (!arc[y * side + x]) continue;
                const float px = (x + 0.5f) / side * 2 - 1, py = 1 - (y + 0.5f) / side * 2;
                worst = std::max(worst, std::abs(std::hypot(px, py) / 0.8f - 1));
            }
        std::printf("      largest radius error %.4f (one pixel = %.4f)\n", worst, 2.f / side / 0.8f);
        expect(coverage(arc) > 100 && worst < 2 * 2.f / side / 0.8f, "Quarter cylinder is circular with weight sqrt(2)/2");
        expect(arc != square && arc == again, "Middle weight 1 deforms the arc and returns");
    }

    // Control points written by the GPU give the same picture as the CPU path.
    for (bool rational : {false, true}) {
        Shape s = grid4(0.65f, rational);
        if (rational) s.weights[5] = 4, s.update();
        const uint64_t bytes = s.content.packed->size() * sizeof(float);
        auto staging = gpu.linear(D3D12_HEAP_TYPE_UPLOAD, 2 * bytes, D3D12_RESOURCE_STATE_GENERIC_READ);
        auto host = gpu.linear(D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        Shape flat = grid4(0, rational);
        std::byte* mapped = nullptr;
        check(staging->Map(0, nullptr, reinterpret_cast<void**>(&mapped)));
        std::memcpy(mapped, s.content.packed->data(), bytes);
        std::memcpy(mapped + bytes, flat.content.packed->data(), bytes);
        staging->Unmap(0, nullptr);
        auto write = [&](uint64_t offset) {
            gpu.begin();
            gpu.transition(host.Get(), gpu.hostStates[host.Get()], D3D12_RESOURCE_STATE_COPY_DEST);
            gpu.list->CopyBufferRegion(host.Get(), 0, staging.Get(), offset, bytes);
            gpu.submit();
        };
        Shape g;
        auto update = [&] {
            ShapeInput in;
            in.patchCount = rational ? 4 : 1;
            in.gpuPoints = host.Get();
            in.gpuRational = rational;
            const Seam inner[] = {{0, 1, 2, 0, 0}, {1, 1, 3, 0, 0}, {0, 3, 1, 2, 0}, {2, 3, 3, 2, 0}};
            if (rational) in.seams = inner;
            g.content = build_content(in, g.content);
        };
        write(0);
        update();
        const std::string kind = rational ? " (rational)" : " (Bezier)";
        expect(gpu.shot(scene, {{&g}}) == gpu.shot(scene, {{&s}}), "GPU points equal CPU points" + kind);
        write(bytes);
        update();
        expect(gpu.shot(scene, {{&g}}) == gpu.shot(scene, {{&flat}}), "GPU points are refreshed after an update" + kind);
        gpu.hostStates.erase(host.Get());
    }

    // The compute shader of the GPU wave sample: a 16 x 16 grid, two phases.
    {
        constexpr UINT patches = 16, bytes = patches * patches * 256;
        ComPtr<ID3D12RootSignature> root;
        ComPtr<ID3D12PipelineState> pso;
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.Num32BitValues = 4;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        const D3D12_ROOT_SIGNATURE_DESC rd{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob;
        check(D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr));
        check(gpu.device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&root)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature = root.Get();
        pd.CS = {gpu_wave_cs, sizeof gpu_wave_cs};
        check(gpu.device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pso)));
        auto points = gpu.linear(D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        std::vector<Seam> seams;
        for (int u = 0; u < int(patches); ++u)
            for (int v = 0; v < int(patches); ++v) {
                const int p = u * patches + v;
                if (u + 1 < int(patches)) seams.push_back({p, 1, p + int(patches), 0, 0});
                if (v + 1 < int(patches)) seams.push_back({p, 3, p + 1, 2, 0});
            }
        Shape wave;
        auto dispatch = [&](float phase) {
            gpu.begin();
            gpu.transition(points.Get(), gpu.hostStates[points.Get()], D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            const struct { UINT u, v; float amplitude, phase; } constants{patches, patches, 0.16f, phase};
            gpu.list->SetComputeRootSignature(root.Get());
            gpu.list->SetPipelineState(pso.Get());
            gpu.list->SetComputeRoot32BitConstants(0, 4, &constants, 0);
            gpu.list->SetComputeRootUnorderedAccessView(1, points->GetGPUVirtualAddress());
            gpu.list->Dispatch(patches / 8, patches / 8, 1);
            gpu.submit();
            ShapeInput in;
            in.patchCount = patches * patches;
            in.gpuPoints = points.Get();
            in.seams = seams;
            wave.content = build_content(in, wave.content);
        };
        dispatch(0);
        const auto first = gpu.shot(scene, {{&wave}});
        int cracks = 0;
        for (float pitch : {0.6f, 1.5707f})
            for (float distance : {3.f, 9.f, 25.f}) cracks += holes(gpu.shot(camera(pitch, distance, 1.5f, true, true), {{&wave}}));
        dispatch(0.7f);
        const auto second = gpu.shot(scene, {{&wave}});
        save(second, "gpu_wave");
        save(gpu.shot(scene, {{&wave, place(0, 0, 0), subdivision}}), "gpu_wave_subdivision");
        dispatch(0);
        expect(cracks == 0 && coverage(first) > 20000 && first != second, "GPU wave: 256 patches without cracks, animated");
        expect(gpu.shot(scene, {{&wave}}) == first, "GPU wave returns to its first image");
        gpu.hostStates.erase(points.Get());
    }

    // Statistics and LOD options.
    {
        const Shape grid = patch_grid(16);
        View v = scene;
        for (int n : {8, 64}) {
            v.lod.fixedU = v.lod.fixedV = n;
            const auto m = measure(gpu, v, grid, n).data;
            expect(m.patches == 256 && m.triangles == uint32_t(512 * n * n) && m.raisedU + m.raisedV + m.failed == 0 && m.listed == 16,
                   "256 patches fixed at " + std::to_string(n) + ": " + std::to_string(m.triangles) + " triangles");
        }
        v.lod.fixedU = 16; v.lod.fixedV = 2;
        const auto uneven = measure(gpu, v, grid, 1).data;
        expect(uneven.triangles == 256 * 64 && uneven.pieces[3].size[0] == 16 && uneven.pieces[3].size[1] == 2, "Fixed counts differ by axis");
        v.lod = {};
        gpu.shot(v, {{&grid}});
        const int drawn = gpu.triangles[0];
        const auto adaptive = measure(gpu, v, grid, 2).data;
        expect(adaptive.triangles == uint32_t(drawn) && drawn < 256 * 8192, "Measured triangles equal the indirect arguments: " + std::to_string(drawn));
        v.lod.pixels = 0.1f; v.lod.normalDegrees = 1;
        expect(measure(gpu, v, grid, 3).data.triangles > adaptive.triangles, "Smaller tolerances give more triangles");
        v.lod = {1, 10, 0.0005f, 2, 0, 0};
        expect(measure(gpu, v, grid, 4).data.triangles >= adaptive.triangles, "An additional depth criterion never gives fewer triangles");
        std::string error;
        v.lod = {};
        v.lod.fixedU = 8;
        const auto invalid = measure(gpu, v, grid, 5, &error);
        expect(!error.empty() && invalid.data.patches == 0, "One fixed axis alone is refused: " + error);

        // The ring is full after four requests in flight. Later ones are skipped and nothing waits.
        Frame frame;
        frame.view = scene;
        frame.view.measuredShape = 7;
        frame.draws.push_back({Item{7, shaded, place(0, 0, 0)}, grid.content});
        gpu.begin();
        for (int i = 0; i < 6; ++i) {
            frame.view.measurement = 100 + i;
            gpu.renderer.prepare(gpu.list.Get(), frame, gpu.serial, gpu.serial + 1, {});
        }
        gpu.submit();
        expect(gpu.renderer.take_measurements(gpu.serial).size() == 4 && gpu.renderer.take_measurements(gpu.serial).empty(), "A full ring skips measurements");
        frame.view.measuredShape = 0;
        gpu.begin();
        gpu.renderer.prepare(gpu.list.Get(), frame, gpu.serial, gpu.serial + 1, {});
        gpu.submit();
        expect(gpu.renderer.take_measurements(gpu.serial).empty(), "Nothing is measured without a request");
    }

    // The conditions that the SDK team measured with 5c43f51 (unity-lod-result.md): 1280 x 720, 60 degrees, looking along -z.
    {
        const Shape s = cylinder();
        const std::tuple<float, uint32_t, uint32_t> cases[] = {{2.f, 128, 0}, {0.88f, 320, 18}, {0.4f, 384, 17}, {0.f, 512, 17}};
        auto seen = [&](const Shape& shape, float z, int fixed) {
            const float focal = std::sqrt(3.f), zn = 0.05f, zf = 100;
            View v = scene;
            v.view = place(0, 0, -z);
            v.projection = matrix({focal * 720 / 1280, 0, 0, 0, 0, focal, 0, 0, 0, 0, zf / (zn - zf), zn * zf / (zn - zf), 0, 0, -1, 0});
            v.reversedZ = 0;
            v.width = 1280; v.height = 720;
            v.lod.fixedU = v.lod.fixedV = fixed;
            const auto m = measure(gpu, v, shape, 1).data;
            std::printf("      cylinder z=%.2f T=%u", z, m.triangles);
            for (int p = 0; p < 4; ++p) {
                const auto& q = m.pieces[p];
                std::printf("  %ux%u>%ux%u f%u", q.request[0], q.request[1], q.size[0], q.size[1], q.flags);
            }
            std::puts("");
            return m;
        };
        for (const auto& [z, triangles, flags] : cases) {
            const auto m = seen(s, z, 0);
            uint32_t sum = 0;
            for (int p = 0; p < 4; ++p) sum += 2 * m.pieces[p].size[0] * m.pieces[p].size[1];
            expect(m.patches == 4 && m.triangles == triangles && sum == triangles && m.pieces[0].flags == flags,
                   "Cylinder seen from z = " + std::to_string(z) + " equals the SDK measurement");
        }
        // Fixed counts are not reduced along the straight axis.
        for (int fixed : {8, 64}) expect(seen(s, 0, fixed).triangles == uint32_t(8 * fixed * fixed), "Cylinder with fixed counts: " + std::to_string(fixed));
        // A moved inner point bends piece 0 along v. It needs its segments again, and its neighbours follow along the seams.
        Shape bent = s;
        bent.points[3 * 3] += 0.2f;
        bent.points[3 * 3 + 1] += 0.3f;
        bent.update();
        const auto m = seen(bent, 0, 0);
        const uint32_t linearV = 16;
        expect(!(m.pieces[0].flags & linearV) && m.pieces[0].request[1] == 64 && m.pieces[1].size[1] == 64 && m.triangles > 512, "A bent cylinder is divided along v");
    }

    // The 3 x 3 NURBS: height w / (w + 3) in the middle, and an outline that the weight does not touch.
    {
        const Grid one(gpu, scene, grid3(1)), six(gpu, scene, grid3(6));
        std::printf("      3 x 3 height at u = v = 0.5: %.7f and %.7f\n", one.position(0, 32, 32)[1], six.position(0, 32, 32)[1]);
        float moved = 0;  // only rounding: the weights are scaled to at most 1
        for (int k = 0; k <= 64; ++k)
            for (const auto [i, j] : {std::pair{0, k}, {64, k}, {k, 0}, {k, 64}}) 
                for (int c = 0; c < 3; ++c) moved = std::max(moved, std::abs(one.position(0, i, j)[c] - six.position(0, i, j)[c]));
        std::printf("      3 x 3 outline moves by %.3g\n", moved);
        expect(std::abs(one.position(0, 32, 32)[1] - 0.25f) < 1e-6f && std::abs(six.position(0, 32, 32)[1] - 2 / 3.f) < 1e-6f && moved < 1e-6f, "3 x 3 NURBS: 1/4 and 2/3, same outline");
        const Shape three = grid3(1), large = grid4(0.65f, true);
        View v = scene;
        v.lod.fixedU = v.lod.fixedV = 8;
        for (int perPixel : {0, 1}) {
            Drawn a{&three}, b{&large};
            a.perPixel = b.perPixel = perPixel;
            gpu.shot(v, {a, b});
            expect(gpu.triangles == std::vector{128, 512}, "3 x 3 and 4 x 4 with fixed 8 x 8: 128 and 512 triangles");
        }
        // Influence of the corner point (0, 0) of the 4 x 4 net and of the middle point of the 3 x 3 net.
        auto influence = [&](Shape s, int point) {
            const int n = s.countU * s.countV;
            for (int i = 0; i < n; ++i) s.points[3 * i] = float(i == point), s.points[3 * i + 1] = s.points[3 * i + 2] = 0;
            s.update();
            return Grid(gpu, scene, s);
        };
        const auto corner = influence(large, 0);
        float beyond = 0;
        for (int p = 1; p < 4; ++p)
            for (int i = 0; i <= 64; ++i)
                for (int j = 0; j <= 64; ++j) beyond = std::max(beyond, std::abs(corner.position(p, i, j)[0]));
        expect(beyond == 0 && corner.position(0, 0, 0)[0] == 1, "4 x 4: the corner point ends at the inner knots");
        const auto middle1 = influence(grid3(1), 4), middle6 = influence(grid3(6), 4);
        expect(std::abs(middle1.position(0, 32, 32)[0] - 0.25f) < 1e-6f && std::abs(middle6.position(0, 32, 32)[0] - 2 / 3.f) < 1e-6f, "3 x 3: influence of the middle point is 1/4 and 2/3");
    }

    // The sphere of eight pieces over a cube of control points.
    {
        const float circle = std::sqrt(0.5f);
        // From the input alone, in double precision.
        for (const auto [q, exact] : {std::pair{std::sqrt(0.5), true}, {1., false}}) {
            const float ring[9][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}, {0, 1}};
            const double width[5] = {0, 1, 1, 1, 0}, height[5] = {-1, -1, 0, 1, 1};
            double worst = 0, middle = 0;
            for (int p = 0; p < 8; ++p)
                for (int i = 0; i <= 64; ++i)
                    for (int j = 0; j <= 64; ++j) {
                        const double u = i / 64., v = j / 64.;
                        const double bu[3] = {(1 - u) * (1 - u), 2 * u * (1 - u) * q, u * u}, bv[3] = {(1 - v) * (1 - v), 2 * v * (1 - v) * q, v * v};
                        double h[4]{};
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b) {
                                const int r = p / 2 * 2 + a, c = p % 2 * 2 + b;
                                const double w = bu[a] * bv[b];
                                h[0] += w * width[c] * ring[r][0]; h[1] += w * height[c]; h[2] += w * width[c] * ring[r][1]; h[3] += w;
                            }
                        const double radius = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) / h[3];
                        worst = std::max(worst, std::abs(radius - 1));
                        if (i == 32 && j == 32) middle = std::max(middle, radius);
                    }
            std::printf("      input q=%.4f: largest radius error %.3g, middle of a piece %.6f\n", q, worst, middle);
            expect(exact ? worst <= 1e-12 : std::abs(middle - std::sqrt(153 / 128.)) < 1e-12, "Sphere from the input in double precision");
        }
        for (float q : {circle, 0.85f, 1.f}) {
            const Shape s = sphere(q);
            const Grid g(gpu, scene, s);
            double worst = 0, tilt = 0, middle = 0;
            int undefined = 0, invalid = 0, poles = 0, regular = 0, missing = 0, inward = 0;
            for (int p = 0; p < 8; ++p)
                for (int i = 0; i <= 64; ++i)
                    for (int j = 0; j <= 64; ++j) {
                        const Row &x = g.position(p, i, j), &n = g.normal(p, i, j);
                        const double r = std::sqrt(double(x[0]) * x[0] + double(x[1]) * x[1] + double(x[2]) * x[2]);
                        invalid += !std::isfinite(r + n[0] + n[1] + n[2]);
                        worst = std::max(worst, std::abs(r / double(0.8f) - 1));
                        if (i == 32 && j == 32) middle = std::max(middle, r / double(0.8f));
                        // One edge of every piece is a pole. Only there a normal may be undefined.
                        if (p % 2 ? j == 64 : j == 0) { ++poles; undefined += x[3] != 0; continue; }
                        ++regular;
                        // Checked apart from the angle: a zero normal has the angle atan2(0, 0) = 0.
                        const double length = std::sqrt(double(n[0]) * n[0] + double(n[1]) * n[1] + double(n[2]) * n[2]);
                        missing += x[3] != 0 || !(std::abs(length - 1) < 1e-5);
                        inward += !(double(x[0]) * n[0] + double(x[1]) * n[1] + double(x[2]) * n[2] > 0);
                        const double c[3] = {double(x[1]) * n[2] - double(x[2]) * n[1], double(x[2]) * n[0] - double(x[0]) * n[2], double(x[0]) * n[1] - double(x[1]) * n[0]};
                        tilt = std::max(tilt, std::atan2(std::sqrt(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]), double(x[0]) * n[0] + double(x[1]) * n[1] + double(x[2]) * n[2]) * 57.29577951308232);
                    }
            int different = 0;
            for (const Seam& e : s.seams)
                for (int k = 0; k <= 64; ++k)
                    different += std::memcmp(&g.position(e.patchA, e.edgeA == 1 ? 64 : k, e.edgeA == 1 ? k : 64), &g.position(e.patchB, e.edgeB == 0 ? 0 : k, e.edgeB == 0 ? k : 0), 12) != 0;
            std::printf("      q=%.4f: largest radius error %.3g, normal %.4f degrees off the radius, middle %.6f, %d pole vertices without normal\n", q, worst, tilt, middle, undefined);
            expect(invalid == 0 && different == 0 && s.seams.size() == 12, "Sphere q = " + std::to_string(q) + ": finite, both sides of 12 seams equal");
            expect(poles == 520 && regular == 33280 && missing == 0 && inward == 0, "Sphere q = " + std::to_string(q) + ": " + std::to_string(regular) + " vertices beside " + std::to_string(poles) + " at the poles have a defined outward unit normal");
            if (q == circle) expect(worst <= 1e-5 && tilt <= 0.1, "Sphere on the GPU: radius within 1e-5, outward normals within 0.1 degrees");
            if (q == 1) expect(std::abs(middle - std::sqrt(153 / 128.)) < 1e-5, "Equal weights: pieces bulge to 1.0933");
            // Adaptive subdivision from many sides, and pictures without a gap.
            int bad = 0, gaps = 0;
            for (float pitch : {-1.55f, -0.8f, 0.f, 0.5f, 1.55f})
                for (float distance : {1.4f, 2.6f, 9.f}) {
                    View v = camera(pitch, distance, 1.5f, true, true);
                    for (int fixed : {0, 2, 8}) {
                        v.lod.fixedU = v.lod.fixedV = fixed;
                        const auto r = probe_seams(gpu, v, s, s.seams);
                        bad += r.differentCounts + r.differentVertices;
                        for (int perPixel : {0, 1}) {
                            Drawn d{&s};
                            d.perPixel = perPixel;
                            gaps += holes(gpu.shot(v, {d}));
                        }
                    }
                }
            expect(bad == 0 && gaps == 0, "Sphere q = " + std::to_string(q) + ": seams agree and no background shows through");
        }
        const Shape s = sphere(circle);
        for (int fixed : {8, 64}) {
            View v = scene;
            v.lod.fixedU = v.lod.fixedV = fixed;
            gpu.shot(v, {{&s}});
            expect(gpu.triangles[0] == 16 * fixed * fixed, "Sphere with fixed counts: " + std::to_string(gpu.triangles[0]));
        }
        for (const auto [name, pitch] : {std::pair{"sphere_north", 1.5f}, {"sphere_south", -1.5f}, {"sphere_side", 0.5f}}) {
            Drawn d{&s, place(0, 0, 0), zebra};
            d.perPixel = 1;
            save(gpu.shot(camera(pitch, 1.6f, 1.5f, true, true), {d}), name);
        }
    }

    // Influence values go through the same decomposition: moving point k by d moves the surface by d * influence.
    {
        Shape s = grid4(0.65f, true);
        for (int i = 0; i < 16; ++i) s.weights[i] = 0.5f + 0.25f * float(i % 5);
        auto content = [&](std::vector<float> points, std::vector<float> influence) {
            ShapeInput in;
            in.degreeU = in.degreeV = 2;
            in.points = points;
            in.weights = s.weights;
            in.knotsU = in.knotsV = s.knots;
            in.influence = influence;
            return build_content(in, {});
        };
        std::vector<float> one(16, 0.f);
        one[6] = 1;
        auto moved = s.points;
        moved[3 * 6] += 0.5f;
        const auto a = content(s.points, one), b = content(moved, {});
        float worst = 0, largest = 0;
        for (size_t i = 0; i < a.packed->size(); i += 4) {
            worst = std::max(worst, std::abs((*b.packed)[i] - (*a.packed)[i] - 0.5f * (*a.influence)[i]));
            largest = std::max(largest, (*a.influence)[i]);
        }
        expect(worst < 1e-6f && largest > 0.1f && !b.influence, "Influence is the displacement per unit of movement");
        Shape all = s, single = s, none = s;
        all.content = content(s.points, std::vector<float>(16, 1.f));
        single.content = a;
        none.content = b;
        constexpr int influence = 6;
        const auto picture = gpu.shot(inspector, {{&single, place(0, 0, 0), influence}});
        save(picture, "influence");
        expect(picture != gpu.shot(inspector, {{&all, place(0, 0, 0), influence}}) && coverage(picture) > 90000, "Influence colors the surface");
        expect(gpu.shot(inspector, {{&none, place(0, 0, 0), influence}}) == gpu.shot(inspector, {{&none}}), "Without influence values the surface is shaded as usual");
        expect(content(s.points, one).influence != nullptr, "Influence is accepted for all 16 points");
    }

    // 4x MSAA target.
    {
        Shape a = grid4(0.65f);
        View v = scene;
        const auto one = gpu.shot(v, {{&a}});
        v.samples = 4;
        const auto four = gpu.shot(v, {{&a, place(0, 0, 0), shadedWire}});
        expect(coverage(four) >= coverage(one) && one != four, "4x MSAA");
        save(four, "msaa_wire");
    }

    // Unsupported input.
    {
        Shape s = grid4(0);
        s.points[0] = NAN;
        expect(!s.reason().empty(), "Non-finite point is rejected");
        s = grid4(0, true);
        s.weights[3] = 0;
        expect(!s.reason().empty(), "Zero weight is rejected");
        s = grid4(0);
        s.weights.assign(16, 1);
        expect(!s.reason().empty(), "Rational bicubic input is rejected: " + s.reason());
        s = {};
        s.degreeU = s.degreeV = 1;
        s.countU = s.countV = 66;  // 65 x 65 spans
        s.knots = {0};
        for (int i = 0; i < 66; ++i) s.knots.push_back(i / 65.0);
        s.knots.push_back(1);
        s.points.assign(66 * 66 * 3, 0);
        expect(s.reason().find("4225 pieces") != std::string::npos, "The limit applies after decomposition: " + s.reason());
    }

    // Creation, destruction and long runs do not accumulate resources.
    {
        Shape keep = grid4(0.65f);
        const auto reference = gpu.shot(scene, {{&keep}});
        for (int i = 0; i < 300; ++i) {
            Shape temporary = grid4(0.01f * float(i), i % 2 != 0);
            gpu.shot(scene, {{&keep}, {&temporary, place(0.5f, 0, 0)}});
        }
        const bool same = gpu.shot(scene, {{&keep}}) == reference;
        gpu.shot(scene, {{&keep}});
        std::printf("      slots after 300 temporary shapes: %zu\n", gpu.renderer.slot_count());
        expect(same && gpu.renderer.slot_count() <= 2, "Destroyed shapes release their buffers and the rest still draws");
    }
}
}

int main(int argc, char** argv) try {
    if (argc > 1) outputDirectory = argv[1];
    Gpu gpu;
    run(gpu);
    expect_no_messages(gpu);
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
} catch (const std::exception& e) {
    std::puts(e.what());
    return 1;
}
