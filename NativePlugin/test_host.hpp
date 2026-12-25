#pragma once
// Offscreen D3D12 host shared by the tests. Readback is used only here.
#include "surface.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <d3d12sdklayers.h>
#include <optional>
#include <stdexcept>

namespace {
constexpr UINT side = 512;
constexpr auto format = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr auto depthFormat = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
enum Display { shaded, wire, shadedWire, subdivision, normals, pieces, influenceOf, zebra };
using Image = std::vector<uint32_t>;

int failures = 0;
void expect(bool ok, const std::string& name) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", name.c_str());
    failures += !ok;
}
int coverage(const Image& image) {
    return int(std::count_if(image.begin(), image.end(), [](uint32_t c) { return c != 0; }));
}

struct Shape {
    std::vector<float> points, weights;
    std::vector<double> knots;
    std::vector<Seam> seams;
    int degreeU = 3, degreeV = 3, countU = 4, countV = 4, patches = 1;
    Content content;
    void update() {
        ShapeInput in;
        in.degreeU = degreeU;
        in.degreeV = degreeV;
        in.countU = countU;
        in.countV = countV;
        in.patchCount = patches;
        in.points = points;
        in.weights = weights;
        in.knotsU = in.knotsV = knots;
        in.seams = seams;
        content = build_content(in, content);
    }
    std::string reason() {
        try {
            update();
            return {};
        } catch (const std::exception& e) {
            return e.what();
        }
    }
};
// The default 4 x 4 grid of the Unity component with a raised middle.
Shape grid4(float lift, bool nurbs = false) {
    Shape s;
    for (int i = 0; i < 16; ++i)
        s.points.insert(s.points.end(), {float((i / 4) / 1.5 - 1), (i / 4 == 1 || i / 4 == 2) ? lift : 0, float((i % 4) / 1.5 - 1)});
    if (nurbs) {
        s.degreeU = s.degreeV = 2;
        s.knots = {0, 0, 0, 0.5, 1, 1, 1};
        s.weights.assign(16, 1);
    }
    s.update();
    return s;
}

// Same points and weights as SphereSample.cs. q = sqrt(2)/2: sphere of radius 0.8, q = 1: all weights equal.
Shape sphere(float q) {
    const float ring[8][2] = {{0, 1}, {1, 1}, {1, 0}, {1, -1}, {0, -1}, {-1, -1}, {-1, 0}, {-1, 1}};  // x, z
    const float width[5] = {0, 1, 1, 1, 0}, height[5] = {-1, -1, 0, 1, 1};
    Shape s;
    s.degreeU = s.degreeV = 2;
    s.countU = s.countV = 3;
    s.patches = 8;
    for (int u = 0; u < 4; ++u)
        for (int v = 0; v < 2; ++v) {
            for (int k = 0; k < 9; ++k) {
                const int i = (2 * u + k / 3) % 8, j = 2 * v + k % 3;
                s.points.insert(s.points.end(), {0.8f * width[j] * ring[i][0], 0.8f * height[j], 0.8f * width[j] * ring[i][1]});
                s.weights.push_back((i % 2 ? q : 1) * (j % 2 ? q : 1));
            }
            s.seams.push_back({2 * u + v, 1, 2 * ((u + 1) % 4) + v, 0, 0});
            if (v == 0) s.seams.push_back({2 * u, 3, 2 * u + 1, 2, 0});
        }
    s.update();
    return s;
}
// The 3 x 3 setting of NurbsWeightSample.cs.
Shape grid3(float weight) {
    Shape s;
    s.degreeU = s.degreeV = 2;
    s.countU = s.countV = 3;
    s.knots = {0, 0, 0, 1, 1, 1};
    for (int i = 0; i < 9; ++i) {
        s.points.insert(s.points.end(), {float(i / 3 - 1), i == 4 ? 1.f : 0.f, float(i % 3 - 1)});
        s.weights.push_back(i == 4 ? weight : 1);
    }
    s.update();
    return s;
}

Matrix matrix(std::array<float, 16> rows) {
    Matrix m;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) m.m[4 * c + r] = rows[4 * r + c];
    return m;
}
Matrix place(float x, float y, float z, float sx = 1, float sy = 1, float sz = 1) {
    return matrix({sx, 0, 0, x, 0, sy, 0, y, 0, 0, sz, z, 0, 0, 0, 1});
}
// Camera at the given distance from the origin, pitched downwards. Same oblique view as the Inspector for pitch = atan(3/4).
View camera(float pitch, float distance, float zoom, bool perspective, bool reversed) {
    const float c = std::cos(pitch), s = std::sin(pitch), zn = 0.05f, zf = 100;
    View v{};
    v.view = matrix({1, 0, 0, 0, 0, c, s, 0, 0, s, -c, -distance, 0, 0, 0, 1});
    float a = perspective ? zf / (zn - zf) : 1 / (zn - zf);
    float b = perspective ? zn * zf / (zn - zf) : zn / (zn - zf);
    if (reversed && perspective) { a = -a - 1; b = -b; }
    else if (reversed) { a = -a; b = 1 - b; }
    v.projection = perspective ? matrix({zoom, 0, 0, 0, 0, zoom, 0, 0, 0, 0, a, b, 0, 0, -1, 0})
                               : matrix({zoom, 0, 0, 0, 0, zoom, 0, 0, 0, 0, a, b, 0, 0, 0, 1});
    v.width = v.height = side;
    v.nearPlane = zn;
    v.orthographic = !perspective;
    v.colorFormat = format;
    v.depthFormat = depthFormat;
    v.samples = 1;
    v.reversedZ = reversed;
    v.encodeGamma = 1;
    v.lightDirection[0] = -0.43f; v.lightDirection[1] = 0.86f; v.lightDirection[2] = -0.26f;
    for (int i = 0; i < 3; ++i) { v.lightColor[i] = 1; v.ambient[i] = 0.2f; }
    return v;
}

struct Drawn {
    const Shape* shape;
    Matrix world = place(0, 0, 0);
    int display = shaded;
    std::array<float, 3> color{0.05f, 0.3f, 0.85f};
    int perPixel = 0;  // Item::normals
};

struct Target {
    ComPtr<ID3D12Resource> color, depth, resolved, readback;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv, dsv;
};

struct Gpu {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12InfoQueue> messages;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtvs, dsvs;
    ComPtr<ID3D12Resource> argsReadback;
    std::array<Target, 3> targets;  // two single-sampled, one 4x MSAA
    uint64_t serial = 0;
    Renderer renderer;
    std::map<ID3D12Resource*, D3D12_RESOURCE_STATES> hostStates;
    std::vector<int> triangles;

    ComPtr<ID3D12Resource> resource(D3D12_HEAP_TYPE type, D3D12_RESOURCE_DESC d, D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear = nullptr) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = type;
        ComPtr<ID3D12Resource> r;
        check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, state, clear, IID_PPV_ARGS(&r)));
        return r;
    }
    ComPtr<ID3D12Resource> linear(D3D12_HEAP_TYPE type, uint64_t bytes, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) {
        return resource(type, {D3D12_RESOURCE_DIMENSION_BUFFER, 0, bytes, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, flags}, state);
    }

    Gpu() {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
        else std::puts("note  D3D12 debug layer is not available");
        check(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)));
        if (debug) {
            check(device.As(&messages));
            // One depth target is cleared to several values on purpose.
            D3D12_MESSAGE_ID ignored[] = {D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE};
            D3D12_INFO_QUEUE_FILTER filter{};
            filter.DenyList.NumIDs = 1;
            filter.DenyList.pIDList = ignored;
            check(messages->AddStorageFilterEntries(&filter));
        }
        D3D12_COMMAND_QUEUE_DESC q{};
        check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)));
        check(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&allocator)));
        check(device->CreateCommandList(0, q.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
        check(list->Close());
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 3};
        check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvs)));
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvs)));
        for (UINT i = 0; i < targets.size(); ++i) {
            auto& t = targets[i];
            D3D12_RESOURCE_DESC d{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, side, side, 1, 1, format, {i == 2 ? 4u : 1u, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN,
                                  D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET};
            const D3D12_CLEAR_VALUE clear{format, {}};
            t.color = resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_RENDER_TARGET, &clear);
            d.SampleDesc.Count = 1;
            t.resolved = resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_RESOLVE_DEST, &clear);
            d.SampleDesc.Count = i == 2 ? 4 : 1;
            d.Format = depthFormat;
            d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
            t.depth = resource(D3D12_HEAP_TYPE_DEFAULT, d, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            t.rtv = {rtvs->GetCPUDescriptorHandleForHeapStart().ptr + i * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV)};
            t.dsv = {dsvs->GetCPUDescriptorHandleForHeapStart().ptr + i * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV)};
            device->CreateRenderTargetView(t.color.Get(), nullptr, t.rtv);
            device->CreateDepthStencilView(t.depth.Get(), nullptr, t.dsv);
            t.readback = linear(D3D12_HEAP_TYPE_READBACK, side * side * 4, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        argsReadback = linear(D3D12_HEAP_TYPE_READBACK, 32 * 2048, D3D12_RESOURCE_STATE_COPY_DEST);
        renderer.init(device.Get());
    }

    void begin() {
        check(allocator->Reset());
        check(list->Reset(allocator.Get(), nullptr));
    }
    void submit() {
        check(list->Close());
        ID3D12CommandList* submitted[] = {list.Get()};
        queue->ExecuteCommandLists(1, submitted);
        check(queue->Signal(fence.Get(), ++serial));
        check(fence->SetEventOnCompletion(serial, nullptr));
        check(device->GetDeviceRemovedReason());
        for (auto& [r, state] : hostStates) state = D3D12_RESOURCE_STATE_COMMON;  // buffers decay
    }
    void transition(ID3D12Resource* r, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        if (before != after) list->ResourceBarrier(1, &b);
    }

    void copy_target(size_t index, bool msaa) {
        auto& t = targets[index];
        const auto source = msaa ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE;
        transition(t.color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, source);
        if (msaa) {
            list->ResolveSubresource(t.resolved.Get(), 0, t.color.Get(), 0, format);
            transition(t.resolved.Get(), D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        }
        D3D12_TEXTURE_COPY_LOCATION src{msaa ? t.resolved.Get() : t.color.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION dst{t.readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        dst.PlacedFootprint.Footprint = {format, side, side, 1, side * 4};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        if (msaa) transition(t.resolved.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RESOLVE_DEST);
        transition(t.color.Get(), source, D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
    Image read_target(size_t index) {
        void* mapped = nullptr;
        check(targets[index].readback->Map(0, nullptr, &mapped));
        auto data = static_cast<const uint32_t*>(mapped);
        Image image(data, data + side * side);
        for (auto& c : image) c &= 0xffffff;
        const D3D12_RANGE none{};
        targets[index].readback->Unmap(0, &none);
        return image;
    }

    // Records all views into one command list, as Unity does for the Scene and Game views.
    std::vector<Image> shots(const std::vector<std::pair<View, std::vector<Drawn>>>& views, float clearDepth) {
        std::vector<Frame> frames;
        for (const auto& [view, draws] : views) {
            Frame f;
            f.view = view;
            for (const auto& d : draws) {
                Item item{0, d.display, d.world, {d.color[0], d.color[1], d.color[2], 1}, {1, 1, 1, 1}, 0, d.perPixel};
                f.draws.push_back({item, d.shape->content});
            }
            frames.push_back(std::move(f));
        }
        begin();
        auto request = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES state) {
            transition(r, hostStates[r], state);
            hostStates[r] = state;
        };
        for (auto& f : frames) renderer.prepare(list.Get(), f, serial, serial + 1, request);
        auto target = [&](size_t i) -> Target& { return targets[frames[i].view.samples > 1 ? 2 : i]; };
        for (size_t i = 0; i < frames.size(); ++i) {
            if (!frames[i].error.empty()) throw std::runtime_error(frames[i].error);
            auto& t = target(i);
            const float black[4]{};
            list->OMSetRenderTargets(1, &t.rtv, FALSE, &t.dsv);
            list->ClearRenderTargetView(t.rtv, black, 0, nullptr);
            list->ClearDepthStencilView(t.dsv, D3D12_CLEAR_FLAG_DEPTH, clearDepth, 0, 0, nullptr);
            renderer.draw(list.Get(), frames[i], serial + 1);
        }
        UINT args = 0;
        for (size_t i = 0; i < frames.size(); ++i) {
            copy_target(frames[i].view.samples > 1 ? 2 : i, frames[i].view.samples > 1);
            for (auto& d : frames[i].draws) {
                auto* r = Renderer::indirect_args(d);
                transition(r, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
                list->CopyBufferRegion(argsReadback.Get(), 2048 * args++, r, 0, 2048);
            }
        }
        submit();
        std::vector<Image> images;
        for (size_t i = 0; i < frames.size(); ++i)
            images.push_back(read_target(frames[i].view.samples > 1 ? 2 : i));
        const std::byte* mapped = nullptr;
        check(argsReadback->Map(0, nullptr, reinterpret_cast<void**>(const_cast<std::byte**>(&mapped))));
        triangles.clear();
        for (UINT a = 0; a < args; ++a) {
            int total = 0;
            for (uint32_t k = 0; k < cd::surface_args_class_count; ++k) {
                uint32_t command[7];
                std::memcpy(command, mapped + 2048 * a + cd::surface_args_classes_offset + k * cd::surface_args_class_stride, sizeof command);
                total += int(command[2] / 3 * command[3]);
            }
            triangles.push_back(total);
        }
        const D3D12_RANGE none{};
        argsReadback->Unmap(0, &none);
        return images;
    }
    Image shot(const View& view, const std::vector<Drawn>& draws, std::optional<float> clearDepth = {}) {
        return shots({{view, draws}}, clearDepth.value_or(view.reversedZ ? 0.f : 1.f))[0];
    }
};

// Background pixels that are not connected to the border of the image: cracks.
int holes(Image image) {
    std::vector<UINT> open;
    auto visit = [&](UINT x, UINT y) {
        if (x >= side || y >= side || image[y * side + x]) return;
        image[y * side + x] = 1;
        open.push_back(y * side + x);
    };
    for (UINT i = 0; i < side; ++i) visit(i, 0), visit(i, side - 1), visit(0, i), visit(side - 1, i);
    while (!open.empty()) {
        const UINT x = open.back() % side, y = open.back() / side;
        open.pop_back();
        visit(x + 1, y), visit(x - 1, y), visit(x, y + 1), visit(x, y - 1);
    }
    return int(std::count(image.begin(), image.end(), 0u));
}

// Errors and warnings of the debug layer count as failures.
void expect_no_messages(Gpu& gpu) {
    if (!gpu.messages) return;
    int reported = 0;
    for (UINT64 i = 0; i < gpu.messages->GetNumStoredMessages(); ++i) {
        SIZE_T n = 0;
        gpu.messages->GetMessage(i, nullptr, &n);
        std::vector<std::byte> data(n);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(data.data());
        check(gpu.messages->GetMessage(i, msg, &n));
        if (msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING && ++reported <= 10) std::puts(msg->pDescription);
    }
    expect(reported == 0, "D3D12 debug layer: " + std::to_string(reported) + " errors or warnings");
}
}
