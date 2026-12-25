// What reaches the shading, read as floating point numbers and compared with an independent evaluation.
//   normal_test                  checks
//   normal_test --csv <file>     checks, with a table of the angular errors
//   normal_test --perf <file>    GPU times of the surface draw instead of the checks
#include "test_host.hpp"
#include <fstream>
#include <functional>
#include "gpu_wave_cs.h"
#include "probe_pixel_ps.h"
#include "probe_ps.h"
#include "probe_rational_pixel_ps.h"

namespace {
using Vec = std::array<double, 3>;
double dot(Vec a, Vec b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec cross(Vec a, Vec b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
double angle(Vec a, Vec b) {
    const Vec c = cross(a, b);
    return std::atan2(std::sqrt(dot(c, c)), dot(a, b)) * 180 / 3.14159265358979323846;
}

// ---- Reference: Bernstein polynomials in double precision. Shares no code with the shaders or the SDK. ----

struct Surface {
    std::vector<float> points;  // as given to the GPU: 16 float4 per piece, (w x, w y, w z, w) if rational
    bool rational = false;
};
Surface surface(const Shape& s) {
    return {*s.content.packed, s.content.structure->desc.output == cd::SurfaceBatchOutput::shared_grid_rational};
}
// Not normalized, so that a missing normal is visible as a length near zero.
Vec reference(const Surface& s, int piece, double u, double v, const Matrix& world) {
    auto basis = [](double t, double* b, double* d) {
        const double w = 1 - t;
        b[0] = w * w * w; b[1] = 3 * t * w * w; b[2] = 3 * t * t * w; b[3] = t * t * t;
        d[0] = -3 * w * w; d[1] = 3 * w * w - 6 * t * w; d[2] = 6 * t * w - 3 * t * t; d[3] = 3 * t * t;
    };
    double bu[4], du[4], bv[4], dv[4], h[4]{}, hu[4]{}, hv[4]{};
    basis(u, bu, du);
    basis(v, bv, dv);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            for (int k = 0; k < 4; ++k) {
                const double x = s.points[size_t(64) * piece + 16 * r + 4 * c + k];
                h[k] += bu[r] * bv[c] * x;
                hu[k] += du[r] * bv[c] * x;
                hv[k] += bu[r] * dv[c] * x;
            }
    Vec su, sv;
    for (int k = 0; k < 3; ++k) {
        su[k] = s.rational ? (hu[k] * h[3] - h[k] * hu[3]) / (h[3] * h[3]) : hu[k];
        sv[k] = s.rational ? (hv[k] * h[3] - h[k] * hv[3]) / (h[3] * h[3]) : hv[k];
    }
    // Tangents move with the matrix; the side follows the untransformed normal, also under mirroring.
    auto direction = [&](Vec t) {
        Vec o{};
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) o[r] += double(world(r, c)) * t[c];
        return o;
    };
    const Vec wu = direction(su), wv = direction(sv), ex = direction({1, 0, 0}), ey = direction({0, 1, 0}), ez = direction({0, 0, 1});
    Vec n = cross(wu, wv);
    if (dot(cross(ex, ey), ez) < 0) n = {-n[0], -n[1], -n[2]};
    return n;
}

// ---- Shapes ----

std::vector<Seam> grid_seams(int n) {
    std::vector<Seam> seams;
    for (int u = 0; u < n; ++u)
        for (int v = 0; v < n; ++v) {
            const int p = u * n + v;
            if (u + 1 < n) seams.push_back({p, 1, p + n, 0, 0});
            if (v + 1 < n) seams.push_back({p, 3, p + 1, 2, 0});
        }
    return seams;
}
// Same control points as CpuWaveSample.cs at the given time.
Shape cpu_wave(float time) {
    constexpr int n = 6, spline = n + 3;
    float heights[spline][spline];
    for (int i = 0; i < spline; ++i)
        for (int j = 0; j < spline; ++j) {
            const float x = 2.f * float(i - 1) / n - 1, z = 2.f * float(j - 1) / n - 1, r = std::sqrt(x * x + z * z);
            heights[i][j] = 0.35f * std::cos(6 * r - 3 * time) / (1 + 2 * r);
        }
    const float weights[3][3] = {{1 / 6.f, 4 / 6.f, 1 / 6.f}, {0, 2 / 3.f, 1 / 3.f}, {0, 1 / 3.f, 2 / 3.f}};
    Shape s;
    s.patches = n * n;
    for (int p = 0; p < n * n; ++p)
        for (int k = 0; k < 16; ++k) {
            const int i = 3 * (p / n) + k / 4, j = 3 * (p % n) + k % 4;
            float y = 0;
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    if (weights[i % 3][a] * weights[j % 3][b] > 0) y += weights[i % 3][a] * weights[j % 3][b] * heights[i / 3 + a][j / 3 + b];
            s.points.insert(s.points.end(), {2.f * float(i) / (3 * n) - 1, y, 2.f * float(j) / (3 * n) - 1});
        }
    s.seams = grid_seams(n);
    s.update();
    return s;
}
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
Shape nurbs(float weight) {
    Shape s = grid4(0.65f, true);
    s.weights[5] = weight;
    s.update();
    return s;
}
// Two bent patches that meet in a ridge along x = 0. They share the edge, not the tangent plane.
Shape ridge() {
    Shape s;
    s.patches = 2;
    for (int p = 0; p < 2; ++p)
        for (int k = 0; k < 16; ++k) {
            const float x = float(3 * p + k / 4) / 3 - 1, z = float(k % 4) / 1.5f - 1;
            s.points.insert(s.points.end(), {x, 0.5f - 0.5f * std::abs(x) - 0.6f * x * x, z});
        }
    s.seams = {{0, 1, 1, 0, 0}};
    s.update();
    return s;
}

// The compute shader of the GPU wave sample, copied by the renderer like a buffer of Unity.
struct GpuWave {
    static constexpr UINT patches = 16;
    static constexpr UINT64 bytes = patches * patches * 256;
    Gpu& gpu;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12Resource> points;
    Shape shape;
    Surface values;

    GpuWave(Gpu& g) : gpu(g) {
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
        check(gpu.device->CreateComputePipelineState(&pd, IID_PPV_ARGS(&pipeline)));
        points = gpu.linear(D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    }
    ~GpuWave() { gpu.hostStates.erase(points.Get()); }
    void write(float phase) {
        auto readback = gpu.linear(D3D12_HEAP_TYPE_READBACK, bytes, D3D12_RESOURCE_STATE_COPY_DEST);
        gpu.begin();
        const struct { UINT u, v; float amplitude, phase; } constants{patches, patches, 0.16f, phase};
        gpu.transition(points.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        gpu.list->SetComputeRootSignature(root.Get());
        gpu.list->SetPipelineState(pipeline.Get());
        gpu.list->SetComputeRoot32BitConstants(0, 4, &constants, 0);
        gpu.list->SetComputeRootUnorderedAccessView(1, points->GetGPUVirtualAddress());
        gpu.list->Dispatch(patches / 8, patches / 8, 1);
        gpu.transition(points.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.list->CopyResource(readback.Get(), points.Get());
        gpu.submit();
        const float* mapped = nullptr;
        check(readback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<float**>(&mapped))));
        values = {{mapped, mapped + bytes / 4}, false};
        readback->Unmap(0, nullptr);
        ShapeInput in;
        in.patchCount = patches * patches;
        in.gpuPoints = points.Get();
        const auto seams = grid_seams(patches);
        in.seams = seams;
        shape.content = build_content(in, shape.content);
    }
};

// ---- Drawing into two floating point targets ----

struct Pixel {
    float u, v, piece, state;  // state: 0 background, 1 valid, 2 substituted by interpolation, 3 none
    float n[3], z;
};
constexpr float background = 0, valid = 1, substituted = 2, none = 3;
struct Shot {
    std::vector<Pixel> pixels;
    uint32_t triangles = 0;
};

struct Prober {
    static constexpr auto floats = DXGI_FORMAT_R32G32B32A32_FLOAT;
    Gpu& gpu;
    Renderer renderer;
    ComPtr<ID3D12Resource> color[2], readback[2], depth;
    ComPtr<ID3D12DescriptorHeap> rtvs, dsvs;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[2];

    Prober(Gpu& g) : gpu(g) {
        const Renderer::PixelStage stage{{{{probe_ps, sizeof probe_ps}, {probe_pixel_ps, sizeof probe_pixel_ps},
                                           {probe_rational_pixel_ps, sizeof probe_rational_pixel_ps}}}, 2};
        renderer.init(gpu.device.Get(), &stage);
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2};
        check(gpu.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs)));
        hd = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
        check(gpu.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvs)));
        D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, side, side, 1, 1, floats, {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN,
                              D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
        const D3D12_CLEAR_VALUE clear{floats, {}};
        for (int i = 0; i < 2; ++i) {
            color[i] = gpu.resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear);
            readback[i] = gpu.linear(D3D12_HEAP_TYPE_READBACK, side * side * 16, D3D12_RESOURCE_STATE_COPY_DEST);
            rtv[i] = {rtvs->GetCPUDescriptorHandleForHeapStart().ptr + i * gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV)};
            gpu.device->CreateRenderTargetView(color[i].Get(), nullptr, rtv[i]);
        }
        d.Format = depthFormat;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        depth = gpu.resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_DEPTH_WRITE);
        gpu.device->CreateDepthStencilView(depth.Get(), nullptr, dsvs->GetCPUDescriptorHandleForHeapStart());
    }

    Shot shot(View view, const Shape& shape, const Matrix& world, int perPixel) {
        view.colorFormat = floats;
        view.measuredShape = view.measurement = 1;
        Frame frame;
        frame.view = view;
        frame.draws.push_back({Item{1, shaded, world, {}, {}, 0, perPixel}, shape.content});
        gpu.begin();
        renderer.prepare(gpu.list.Get(), frame, gpu.serial, gpu.serial + 1, [&](ID3D12Resource* r, D3D12_RESOURCE_STATES state) {
            gpu.transition(r, gpu.hostStates[r], state);
            gpu.hostStates[r] = state;
        });
        if (!frame.error.empty()) throw std::runtime_error(frame.error);
        const auto dsv = dsvs->GetCPUDescriptorHandleForHeapStart();
        const float zero[4]{};
        gpu.list->OMSetRenderTargets(2, rtv, FALSE, &dsv);
        for (auto r : rtv) gpu.list->ClearRenderTargetView(r, zero, 0, nullptr);
        gpu.list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, view.reversedZ ? 0.f : 1.f, 0, 0, nullptr);
        renderer.draw(gpu.list.Get(), frame, gpu.serial + 1);
        for (int i = 0; i < 2; ++i) {
            gpu.transition(color[i].Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION src{color[i].Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            D3D12_TEXTURE_COPY_LOCATION dst{readback[i].Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            dst.PlacedFootprint.Footprint = {floats, side, side, 1, side * 16};
            gpu.list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            gpu.transition(color[i].Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
        gpu.submit();
        Shot result;
        result.pixels.resize(side * side);
        for (int i = 0; i < 2; ++i) {
            const float* mapped = nullptr;
            check(readback[i]->Map(0, nullptr, reinterpret_cast<void**>(const_cast<float**>(&mapped))));
            for (size_t p = 0; p < result.pixels.size(); ++p) std::memcpy(&result.pixels[p].u + 4 * i, mapped + 4 * p, 16);
            readback[i]->Unmap(0, nullptr);
        }
        const auto measured = renderer.take_measurements(gpu.serial);
        if (measured.size() != 1) throw std::runtime_error("No measurement");
        result.triangles = measured[0].data.triangles;
        return result;
    }
};

struct Error {
    int samples = 0, replaced = 0, missing = 0;
    double most = 0, sum = 0;
    double mean() const { return samples ? sum / samples : 0; }
};
Error compare(const Shot& shot, const Surface& s, const Matrix& world) {
    Error e;
    for (const Pixel& p : shot.pixels) {
        if (p.state == background) continue;
        e.replaced += p.state == substituted;
        e.missing += p.state == none;
        if (p.state != valid) continue;
        const double a = angle({p.n[0], p.n[1], p.n[2]}, reference(s, int(p.piece), p.u, p.v, world));
        if (!(a <= e.most)) e.most = a;  // also keeps a NaN
        e.sum += a;
        ++e.samples;
    }
    return e;
}
// Same pixels, pieces, parameters and depths, bit for bit.
bool same_geometry(const Shot& a, const Shot& b) {
    if (a.triangles != b.triangles) return false;
    for (size_t i = 0; i < a.pixels.size(); ++i) {
        const Pixel &p = a.pixels[i], &q = b.pixels[i];
        if (std::memcmp(&p, &q, 3 * sizeof(float)) || p.z != q.z || (p.state == background) != (q.state == background)) return false;
    }
    return true;
}

// Largest and mean angle between the normals of both sides along common edges, from the control points alone.
std::pair<double, double> edge_angles(const Surface& s, const std::vector<Seam>& seams) {
    double most = 0, sum = 0;
    int count = 0;
    for (const Seam& seam : seams)
        for (int k = 0; k <= 16; ++k) {
            const double t = k / 16.;
            auto normal = [&](int piece, int edge, double at) {
                return edge < 2 ? reference(s, piece, edge, at, place(0, 0, 0)) : reference(s, piece, at, edge - 2, place(0, 0, 0));
            };
            const double a = angle(normal(seam.patchA, seam.edgeA, t), normal(seam.patchB, seam.edgeB, seam.reversed ? 1 - t : t));
            most = std::max(most, a);
            sum += a;
            ++count;
        }
    return {most, sum / count};
}

constexpr float pi = 3.14159265f, oblique = 0.6435f;

void run(Gpu& gpu, std::ostream* csv) {
    Prober prober(gpu);
    if (csv) *csv << "case,grid,method,triangles,samples,max_deg,mean_deg,substituted,undefined\n";
    const auto standard = camera(0.64f, 3.3f, 1.5f, true, true);
    struct Pair { Error interpolated, evaluated; };
    // Both methods in the same view. The reference sees the parameters that the pixel shader used.
    auto both = [&](const std::string& name, View view, const Shape& shape, const Surface& s, const Matrix& world, int fixed) {
        view.lod.fixedU = view.lod.fixedV = fixed;
        const auto a = prober.shot(view, shape, world, 0), b = prober.shot(view, shape, world, 1);
        const Pair r{compare(a, s, world), compare(b, s, world)};
        const std::string grid = fixed ? std::to_string(fixed) + "x" + std::to_string(fixed) : "adaptive";
        std::printf("      %-34s %-8s T=%-8u n=%-6d interpolated max %8.4f mean %7.4f   per pixel max %8.5f mean %8.6f  subst %d undef %d\n", name.c_str(),
                    grid.c_str(), a.triangles, r.evaluated.samples, r.interpolated.most, r.interpolated.mean(), r.evaluated.most, r.evaluated.mean(),
                    r.evaluated.replaced, r.evaluated.missing);
        if (csv)
            for (const auto& [method, e] : {std::pair{"interpolated", r.interpolated}, {"per pixel", r.evaluated}})
                *csv << name << ',' << grid << ',' << method << ',' << a.triangles << ',' << e.samples << ',' << e.most << ',' << e.mean() << ','
                     << e.replaced << ',' << e.missing << '\n';
        if (!same_geometry(a, b)) expect(false, name + ": the method changes the geometry");
        return r;
    };
    auto accurate = [](const Error& e) { return e.samples > 5000 && e.most <= 0.1 && e.replaced == 0 && e.missing == 0; };

    GpuWave wave(gpu);
    wave.write(0.7f);
    const Shape cpu = cpu_wave(0.7f), one = nurbs(1), six = nurbs(6), round = cylinder(), roof = ridge(), three = grid3(6), ball = sphere(std::sqrt(0.5f)), cube = sphere(1);
    struct Case { std::string name; const Shape* shape; Surface s; };
    const Case cases[] = {{"CPU wave", &cpu, surface(cpu)}, {"GPU wave", &wave.shape, wave.values}, {"NURBS weight 1", &one, surface(one)},
                          {"NURBS weight 6", &six, surface(six)}, {"Cylinder", &round, surface(round)}, {"Ridge", &roof, surface(roof)},
                          {"NURBS 3 x 3 weight 6", &three, surface(three)}, {"Sphere", &ball, surface(ball)}, {"Sphere, equal weights", &cube, surface(cube)}};
    for (const auto& c : cases) {
        const auto coarse = both(c.name, standard, *c.shape, c.s, place(0, 0, 0), 2);
        expect(accurate(coarse.evaluated) && coarse.interpolated.most > 0.5 && coarse.interpolated.mean() > 20 * coarse.evaluated.mean(),
               c.name + " 2 x 2: per pixel within 0.1 degrees, interpolation is not");
        for (int fixed : {8, 64, 0}) {
            const auto r = both(c.name, standard, *c.shape, c.s, place(0, 0, 0), fixed);
            expect(accurate(r.evaluated) && r.evaluated.mean() < r.interpolated.mean(), c.name + (fixed ? " " + std::to_string(fixed) : " adaptive") + ": per pixel within 0.1 degrees");
        }
    }

    // Views and transforms.
    for (const auto* c : {&cases[0], &cases[3]}) {
        const std::pair<const char*, View> views[] = {{"below", camera(-0.64f, 3.3f, 1.5f, true, true)}, {"orthographic", camera(oblique, 3, 0.8f, false, true)},
                                                      {"normal Z", camera(0.64f, 3.3f, 1.5f, true, false)}, {"near", camera(0.5f, 1.2f, 1.5f, true, true)}};
        for (const auto& [name, view] : views)
            expect(accurate(both(c->name + ", " + name, view, *c->shape, c->s, place(0, 0, 0), 4).evaluated), c->name + ", " + name);
        const std::pair<const char*, Matrix> worlds[] = {{"scale (1.3, 3, 0.4)", place(0.2f, 0, 0.1f, 1.3f, 3, 0.4f)}, {"mirrored", place(0, 0, 0, -1, 0.5f, 1)},
                                                         {"sheared", matrix({1, 0.8f, 0, 0, 0, 1, 0, 0, 0.3f, 0, 1, 0, 0, 0, 0, 1})}};
        for (const auto& [name, world] : worlds)
            expect(accurate(both(c->name + ", " + name, standard, *c->shape, c->s, world, 4).evaluated), c->name + ", " + name);
    }

    // Close to the poles, where one edge of every piece is a point.
    for (float side_ : {1.f, -1.f})
        for (int fixed : {8, 64, 0}) {
            const auto e = both(side_ > 0 ? "Sphere, north pole" : "Sphere, south pole", camera(side_ * 1.5f, 1.1f, 1.5f, true, true), ball, surface(ball), place(0, 0, 0), fixed).evaluated;
            expect(e.samples > 5000 && e.most <= 0.1 && e.missing == 0 && e.replaced <= 1, "Pole of the sphere: valid normals around it");
        }

    // Copied GPU points stay readable for the pixels: updated, not updated, updated again.
    {
        const auto a = prober.shot(standard, wave.shape, place(0, 0, 0), 1), b = prober.shot(standard, wave.shape, place(0, 0, 0), 1);
        wave.write(1.1f);
        const auto c = compare(prober.shot(standard, wave.shape, place(0, 0, 0), 1), wave.values, place(0, 0, 0));
        expect(same_geometry(a, b) && !std::memcmp(a.pixels.data(), b.pixels.data(), a.pixels.size() * sizeof(Pixel)) && accurate(c), "GPU points: reuse without a copy, then an update");
    }

    // Common edges, from the control points in double precision.
    {
        const std::vector<Seam> inner{{0, 1, 2, 0, 0}, {1, 1, 3, 0, 0}, {0, 3, 1, 2, 0}, {2, 3, 3, 2, 0}};  // of the 2 x 2 pieces of a NURBS
        const std::vector<Seam> ring{{0, 1, 1, 0, 0}, {1, 1, 2, 0, 0}, {2, 1, 3, 0, 0}, {3, 1, 0, 0, 0}};
        auto edges = [&](const std::string& name, const Surface& s, const std::vector<Seam>& seams, double least, double most) {
            const auto [largest, mean] = edge_angles(s, seams);
            std::printf("      edges of %-20s max %.6f mean %.6f degrees\n", name.c_str(), largest, mean);
            if (csv) *csv << "edges of " << name << ",,control points,," << 17 * seams.size() << ',' << largest << ',' << mean << ",,\n";
            expect(largest >= least && largest <= most, "Normals across common edges: " + name);
        };
        edges("CPU wave", cases[0].s, grid_seams(6), 0, 0.01);
        edges("GPU wave", wave.values, grid_seams(16), 0, 0.01);
        edges("NURBS weight 1", cases[2].s, inner, 0, 0.01);
        edges("NURBS weight 6", cases[3].s, inner, 0, 0.01);
        edges("Cylinder", cases[4].s, ring, 0, 0.01);
        const double crease = 2 * std::atan(0.5 + 0.6 / 3) * 180 / pi;  // slope from the ridge to the next control point
        edges("Ridge", cases[5].s, roof.seams, crease - 0.01, crease + 0.01);
        // The crease must survive in the picture: on both sides of the ridge the own normal, nothing in between.
        const auto top = prober.shot(camera(pi / 2 - 0.001f, 3, 1.5f, true, true), roof, place(0, 0, 0), 1);
        double least = 180;
        for (UINT y = side / 4; y < 3 * side / 4; ++y)
            for (UINT x = 1; x < side; ++x) {
                const Pixel &p = top.pixels[y * side + x - 1], &q = top.pixels[y * side + x];
                if (p.state == valid && q.state == valid && p.piece != q.piece) least = std::min(least, angle({p.n[0], p.n[1], p.n[2]}, {q.n[0], q.n[1], q.n[2]}));
            }
        expect(std::abs(least - crease) < 1, "A crease keeps both normals per pixel: " + std::to_string(least) + " degrees");
    }

    // Missing normals.
    {
        Shape cone = grid4(0.5f);
        for (int j = 0; j < 4; ++j) cone.points[3 * j] = -1, cone.points[3 * j + 1] = cone.points[3 * j + 2] = 0;  // edge u = 0 is one point
        cone.update();
        const auto e = both("Collapsed edge", standard, cone, surface(cone), place(0, 0, 0), 8).evaluated;
        expect(e.samples > 5000 && e.most <= 0.1 && e.missing == 0, "Collapsed edge: valid up to the pole");
        Shape line = grid4(0), rational = grid4(0, true);
        for (auto* s : {&line, &rational}) {
            // All rows lie on one curve in the plane y = 0 that is drawn with a width by v, but dP/du = 0.
            for (int i = 0; i < 16; ++i) s->points[3 * i] = float(i % 4) / 1.5f - 1, s->points[3 * i + 1] = 0.4f * float(i % 4 == 1), s->points[3 * i + 2] = 0;
            s->update();
            const auto shot = prober.shot(standard, *s, place(0, 0, 0), 1);
            bool sound = true;
            for (const Pixel& p : shot.pixels)
                if (p.state != background) sound &= p.state == none && p.n[0] == 0 && p.n[1] == 0 && p.n[2] == 0;
            expect(sound, "Degenerate piece: no pixel claims a normal");
        }
        // Partial derivatives whose product overflows single precision. No infinity or NaN may reach the shading.
        Shape vast = grid4(0.65f);
        for (float& x : vast.points) x *= 1e20f;
        vast.update();
        bool finite = true;
        int covered = 0;
        for (const Pixel& p : prober.shot(standard, vast, place(0, 0, 0, 1e-20f, 1e-20f, 1e-20f), 1).pixels) {
            finite &= std::isfinite(p.n[0]) && std::isfinite(p.n[1]) && std::isfinite(p.n[2]) && (p.state != valid || std::abs(p.n[0] * p.n[0] + p.n[1] * p.n[1] + p.n[2] * p.n[2] - 1) < 1e-3f);
            covered += p.state != background;
        }
        expect(finite && covered > 10000, "Overflowing derivatives give no infinite normals");
    }

    // Finite derivatives at the corners, overflow in between: the interpolated normal steps in, and says so.
    {
        const float at[] = {-1, -1 + 1e-6f, 1 - 1e-6f, 1};
        Shape s = grid4(0);
        for (int i = 0; i < 16; ++i) s.points[3 * i] = 1e14f * at[i / 4], s.points[3 * i + 1] = 0, s.points[3 * i + 2] = 1e14f * at[i % 4];
        s.update();
        View v = standard;
        v.lod.fixedU = v.lod.fixedV = 1;
        const auto shot = prober.shot(v, s, place(0, 0, 0, 1e-14f, 1e-14f, 1e-14f), 1);
        int replaced = 0, wrong = 0;
        for (const Pixel& p : shot.pixels) {
            replaced += p.state == substituted;
            wrong += p.state == none || (p.state != background && std::abs(std::abs(p.n[1]) - 1) > 1e-3f);
        }
        expect(replaced > 1000 && wrong == 0, "Failed pixels fall back to the interpolated normal: " + std::to_string(replaced));
        Drawn d{&s, place(0, 0, 0, 1e-14f, 1e-14f, 1e-14f), normals};
        d.perPixel = 1;
        const auto picture = gpu.shot(v, {d});
        expect(std::count(picture.begin(), picture.end(), 0xff00ffu) == replaced, "The normal display marks these pixels");
    }

    // Pictures: displays that do not show normals are the same with both methods, the others differ. MSAA.
    {
        View v = standard;
        v.lod.fixedU = v.lod.fixedV = 2;
        auto image = [&](const Shape& s, int display, int perPixel, int samples = 1) {
            View w = v;
            w.samples = samples;
            Drawn d{&s, place(0, 0, 0), display};
            d.perPixel = perPixel;
            return gpu.shot(w, {d});
        };
        for (const Shape* s : {&cpu, &six}) {
            const std::string kind = s == &cpu ? " (non-rational)" : " (rational)";
            bool same = true, differ = true;
            for (int display : {wire, subdivision, pieces}) same &= image(*s, display, 0) == image(*s, display, 1);
            for (int display : {shaded, shadedWire, normals, zebra}) differ &= image(*s, display, 0) != image(*s, display, 1);
            expect(same, "Wireframe, subdivision and pieces do not depend on the method" + kind);
            expect(differ, "Shading, normals and zebra follow the method" + kind);
            expect(coverage(image(*s, zebra, 1)) == coverage(image(*s, shaded, 1)), "Zebra covers the surface" + kind);
            // Interior pixels are shaded once at their center, with one sample or four.
            const auto one1 = image(*s, normals, 1), four = image(*s, normals, 1, 4);
            int interior = 0, off = 0;
            for (UINT y = 1; y + 1 < side; ++y)
                for (UINT x = 1; x + 1 < side; ++x) {
                    const UINT i = y * side + x;
                    if (!one1[i] || !one1[i - 1] || !one1[i + 1] || !one1[i - side] || !one1[i + side]) continue;
                    ++interior;
                    for (int c = 0; c < 24; c += 8)
                        if (std::abs(int(one1[i] >> c & 255) - int(four[i] >> c & 255)) > 12) { ++off; break; }
                }
            std::printf("      MSAA 4x: %d of %d interior pixels differ by more than 12/255\n", off, interior);
            expect(interior > 10000 && off < interior / 100, "4x MSAA gives the same normals inside the surface" + kind);
        }
    }
}

// ---- GPU time ----

// Repeats of one draw in one list, separated by barriers. Clocks are not fixed, so the two methods alternate.
void measure_time(Gpu& gpu, const std::string& file) {
    constexpr UINT width = 1280, height = 720, repeats = 40, rounds = 12, skipped = 2;
    constexpr auto hdr = DXGI_FORMAT_R16G16B16A16_FLOAT;
    D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, width, height, 1, 1, hdr, {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN,
                          D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
    const D3D12_CLEAR_VALUE clear{hdr, {}};
    auto color = gpu.resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear);
    d.Format = depthFormat;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    auto depth = gpu.resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ComPtr<ID3D12DescriptorHeap> rtvs, dsvs;
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    check(gpu.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs)));
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    check(gpu.device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvs)));
    const auto rtv = rtvs->GetCPUDescriptorHandleForHeapStart(), dsv = dsvs->GetCPUDescriptorHandleForHeapStart();
    gpu.device->CreateRenderTargetView(color.Get(), nullptr, rtv);
    gpu.device->CreateDepthStencilView(depth.Get(), nullptr, dsv);
    ComPtr<ID3D12QueryHeap> times, statistics;
    D3D12_QUERY_HEAP_DESC qd{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 4 * repeats, 0};
    check(gpu.device->CreateQueryHeap(&qd, IID_PPV_ARGS(&times)));
    qd = {D3D12_QUERY_HEAP_TYPE_PIPELINE_STATISTICS, 1, 0};
    check(gpu.device->CreateQueryHeap(&qd, IID_PPV_ARGS(&statistics)));
    auto readback = gpu.linear(D3D12_HEAP_TYPE_READBACK, 4 * repeats * 8 + 256, D3D12_RESOURCE_STATE_COPY_DEST);
    UINT64 frequency = 0;
    check(gpu.queue->GetTimestampFrequency(&frequency));

    GpuWave wave(gpu);
    wave.write(0.7f);
    const Shape cpu = cpu_wave(0.7f), six = nurbs(6), round = cylinder();
    std::ofstream csv(file);
    csv << "shape,view,display,grid,method,triangles,pixel_shader_invocations,frames,median_ms,p95_ms\n";
    const std::pair<const char*, View> views[] = {{"whole", camera(0.64f, 3.3f, 1.5f, true, true)}, {"near", camera(0.64f, 1.5f, 1.5f, true, true)}};
    for (const auto& [name, shape] : {std::pair<const char*, const Shape*>{"CPU wave", &cpu}, {"GPU wave", &wave.shape}, {"NURBS weight 6", &six}, {"Cylinder", &round}})
        for (auto [viewName, view] : views)
            for (int display : {shaded, zebra})
                for (int fixed : {0, 8, 64}) {
                    view.width = width; view.height = height;
                    view.projection.m[0] = view.projection.m[5] * height / width;
                    view.colorFormat = hdr;
                    view.encodeGamma = 0;
                    view.lod.fixedU = view.lod.fixedV = fixed;
                    std::vector<double> samples[2];
                    UINT64 invocations[2]{};
                    uint32_t triangles = 0;
                    for (UINT round_ = 0; round_ < rounds; ++round_) {
                        Frame frames[2];
                        gpu.begin();
                        for (int m = 0; m < 2; ++m) {
                            frames[m].view = view;
                            frames[m].view.measuredShape = 1;
                            frames[m].view.measurement = 1;
                            frames[m].draws.push_back({Item{1, display, place(0, 0, 0), {0.05f, 0.3f, 0.85f, 1}, {}, 0, m}, shape->content});
                            gpu.renderer.prepare(gpu.list.Get(), frames[m], gpu.serial, gpu.serial + 1, [&](ID3D12Resource* r, D3D12_RESOURCE_STATES state) {
                                gpu.transition(r, gpu.hostStates[r], state);
                                gpu.hostStates[r] = state;
                            });
                            if (!frames[m].error.empty()) throw std::runtime_error(frames[m].error);
                        }
                        gpu.list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
                        for (UINT i = 0; i < 2 * repeats; ++i) {
                            gpu.list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
                            gpu.transition(color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                            gpu.transition(color.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
                            const bool counted = i == round_ % 2;
                            if (counted) gpu.list->BeginQuery(statistics.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
                            gpu.list->EndQuery(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * i);
                            gpu.renderer.draw(gpu.list.Get(), frames[i % 2], gpu.serial + 1);
                            gpu.list->EndQuery(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 2 * i + 1);
                            if (counted) gpu.list->EndQuery(statistics.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0);
                        }
                        gpu.list->ResolveQueryData(times.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 4 * repeats, readback.Get(), 0);
                        gpu.list->ResolveQueryData(statistics.Get(), D3D12_QUERY_TYPE_PIPELINE_STATISTICS, 0, 1, readback.Get(), 4 * repeats * 8);
                        gpu.submit();
                        for (const auto& m : gpu.renderer.take_measurements(gpu.serial)) triangles = m.data.triangles;
                        const UINT64* mapped = nullptr;
                        check(readback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<UINT64**>(&mapped))));
                        if (round_ >= skipped)
                            for (UINT i = 4; i < 2 * repeats; ++i) samples[i % 2].push_back(1000. * double(mapped[2 * i + 1] - mapped[2 * i]) / double(frequency));
                        invocations[round_ % 2] = reinterpret_cast<const D3D12_QUERY_DATA_PIPELINE_STATISTICS*>(mapped + 4 * repeats)->PSInvocations;
                        readback->Unmap(0, nullptr);
                    }
                    for (int m = 0; m < 2; ++m) {
                        auto& s = samples[m];
                        std::sort(s.begin(), s.end());
                        csv << name << ',' << viewName << ',' << (display == zebra ? "zebra" : "shaded") << ',' << (fixed ? std::to_string(fixed) : "adaptive") << ','
                            << (m ? "per pixel" : "interpolated") << ',' << triangles << ',' << invocations[m] << ',' << s.size() << ',' << s[s.size() / 2] << ','
                            << s[s.size() * 95 / 100] << '\n';
                    }
                }
}
}

int main(int argc, char** argv) try {
    const std::string option = argc > 2 ? argv[1] : "";
    Gpu gpu;
    if (option == "--perf") {
        measure_time(gpu, argv[2]);
    } else {
        std::ofstream csv;
        if (option == "--csv") csv.open(argv[2]);
        run(gpu, csv.is_open() ? &csv : nullptr);
    }
    expect_no_messages(gpu);
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
} catch (const std::exception& e) {
    std::puts(e.what());
    return 1;
}
