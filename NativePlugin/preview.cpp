#include "preview.hpp"
#include <cstring>
#include <stdexcept>
#include "preview_vs.h"
#include "preview_ps.h"

void check(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("D3D12 HRESULT " + std::to_string(hr));
}

namespace {
using Role = cd::SurfaceBufferRole;
using Ref = cd::SurfaceBufferRef;
constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
void require(castelia::Status status, const std::string& reason) {
    if (status != castelia::Status::ok) throw std::runtime_error(reason);
}

castelia::SurfaceView patch(const Points& points) {
    castelia::SurfaceView p;
    p.id = 1;
    p.degree_u = p.degree_v = 3;
    p.count_u = p.count_v = 4;
    p.control_points = points;
    return p;
}

void upload(Ref ref, const void* data, size_t bytes) {
    if (bytes != ref.size) throw std::runtime_error("Invalid upload size");
    void* destination = nullptr;
    const D3D12_RANGE empty{};
    check(ref.resource->Map(0, &empty, &destination));
    std::memcpy(destination, data, bytes);
    ref.resource->Unmap(0, nullptr);
}

D3D12_RESOURCE_BARRIER barrier(Ref ref, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES next) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {ref.resource, 0, before, next};
    return b;
}
}

void Preview::init(ID3D12Device* device) {
    std::string reason;
    generator = cd::SurfaceGenerator::create(device, reason);
    if (!generator) throw std::runtime_error(reason);
    check(device->CreateRootSignature(0, preview_vs, sizeof preview_vs, IID_PPV_ARGS(&root)));
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = root.Get();
    pso.VS = {preview_vs, sizeof preview_vs};
    pso.PS = {preview_ps, sizeof preview_ps};
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pso.SampleMask = UINT_MAX;
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = format;
    pso.SampleDesc.Count = 1;
    check(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&solid)));
    pso.RasterizerState.FillMode = D3D12_FILL_MODE_WIREFRAME;
    check(device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&lines)));

    D3D12_INDIRECT_ARGUMENT_DESC args[2]{};
    args[0].Type = D3D12_INDIRECT_ARGUMENT_TYPE_CONSTANT;
    args[0].Constant = {0, 0, 2};
    args[1].Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
    D3D12_COMMAND_SIGNATURE_DESC cmd{cd::surface_args_class_stride, 2, args, 0};
    check(device->CreateCommandSignature(&cmd, root.Get(), IID_PPV_ARGS(&signature)));

    desc.patch_count = 1;
    Points plane{};
    for (int i = 0; i < 16; ++i) {
        plane[3*i] = i / 4;
        plane[3*i+2] = i % 4;
    }
    const std::array patches{patch(plane)};
    std::vector<uint32_t> topology;
    require(cd::build_surface_topology(patches, {}, topology, desc.group_count, reason), reason);
    std::vector<cd::SurfaceBufferRequirement> requirements;
    require(cd::surface_batch_requirements(desc, requirements, reason), reason);
    for (auto& r : requirements) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = r.written_by_user ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC d{};
        d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        d.Width = r.bytes;
        d.Height = d.DepthOrArraySize = d.MipLevels = 1;
        d.SampleDesc.Count = 1;
        d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (r.unordered_access) d.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        ComPtr<ID3D12Resource> resource;
        check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
            r.written_by_user ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource)));
        Ref ref{resource.Get(), 0, r.bytes};
        resources.push_back(resource);
        switch (r.role) {
        case Role::frame_constants: buffers.frame_constants = ref; break;
        case Role::control_points: buffers.control_points = ref; break;
        case Role::topology: buffers.topology = ref; break;
        case Role::patch_states: buffers.patch_states = ref; break;
        case Role::axis_groups: buffers.axis_groups = ref; break;
        case Role::control: buffers.control = ref; break;
        case Role::indirect_args: buffers.indirect_args = ref; break;
        case Role::class_lists: buffers.class_lists = ref; break;
        case Role::shared_grid_indices: buffers.shared_grid_indices = ref; break;
        default: throw std::runtime_error("Unexpected shared-grid buffer");
        }
    }
    require(cd::check_surface_batch_buffers(desc, buffers, reason), reason);
    upload(buffers.topology, topology.data(), topology.size() * sizeof(uint32_t));
    auto grid = cd::surface_shared_grid_indices();
    upload(buffers.shared_grid_indices, grid.data(), grid.size() * sizeof(uint32_t));

    cd::SurfaceCamera camera;
    camera.rows[0][0] = 0.8f * size / 2;
    camera.rows[1][1] = 0.64f * size / 2;
    camera.rows[1][2] = 0.48f * size / 2;
    camera.view_direction[1] = -0.6f;
    camera.view_direction[2] = 0.8f;
    cd::SurfaceFrameOptions options;
    options.points_dirty = true;
    std::array<std::byte, 256> constants;
    require(cd::fill_surface_frame_constants(desc, camera, options, constants, reason), reason);
    upload(buffers.frame_constants, constants.data(), constants.size());
}

void Preview::draw(ID3D12GraphicsCommandList* list, const Points& points, bool wire) {
    const std::array patches{patch(points)};
    std::string reason;
    std::array<float, 64> packed;
    require(cd::pack_surface_control_points(patches, std::span<float>(packed), reason), reason);
    upload(buffers.control_points, packed.data(), sizeof packed);
    constexpr auto common = D3D12_RESOURCE_STATE_COMMON;
    D3D12_RESOURCE_BARRIER work[] = {
        barrier(buffers.patch_states, common, uav), barrier(buffers.axis_groups, common, uav),
        barrier(buffers.control, common, uav), barrier(buffers.indirect_args, common, uav),
        barrier(buffers.class_lists, common, uav)};
    list->ResourceBarrier(5, work);
    require(generator->record_front_end(list, desc, buffers, reason), reason);
    D3D12_RESOURCE_BARRIER transitions[] = {
        barrier(buffers.indirect_args, uav, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT),
        barrier(buffers.class_lists, uav, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)};
    list->ResourceBarrier(2, transitions);
    const D3D12_VIEWPORT viewport{0, 0, size, size, 0, 1};
    const D3D12_RECT rect{0, 0, size, size};
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &rect);
    list->SetPipelineState(wire ? lines.Get() : solid.Get());
    list->SetGraphicsRootSignature(root.Get());
    list->SetGraphicsRootShaderResourceView(1, buffers.control_points.address());
    list->SetGraphicsRootShaderResourceView(2, buffers.topology.address());
    list->SetGraphicsRootShaderResourceView(3, buffers.class_lists.address());
    const auto& indices = buffers.shared_grid_indices;
    D3D12_INDEX_BUFFER_VIEW view{indices.address(), static_cast<UINT>(indices.size), DXGI_FORMAT_R32_UINT};
    list->IASetIndexBuffer(&view);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->ExecuteIndirect(signature.Get(), cd::surface_args_class_count, buffers.indirect_args.resource,
                          cd::surface_args_classes_offset, nullptr, 0);
    for (auto& b : work) std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    work[3].Transition.StateBefore = D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
    work[4].Transition.StateBefore = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    list->ResourceBarrier(5, work);
}
