// Optional statistics. Drawing never waits for them and works the same without them.
#include "surface.hpp"
#include <cstring>
#include "measure_cs.h"

void Meter::record(ID3D12Device* device, ID3D12GraphicsCommandList* list, cd::SurfaceBufferRef states, uint32_t patches,
                   int id, int shape, uint64_t next) {
    Entry* entry = nullptr;
    for (auto& e : entries)
        if (!e.fence) entry = &e;
    if (!entry) return;  // the GPU is behind; the next request will do
    if (!root) {
        check(device->CreateRootSignature(0, measure_cs, sizeof measure_cs, IID_PPV_ARGS(&root)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
        d.pRootSignature = root.Get();
        d.CS = {measure_cs, sizeof measure_cs};
        check(device->CreateComputePipelineState(&d, IID_PPV_ARGS(&pipeline)));
    }
    if (!entry->readback) {
        entry->sums = create_buffer(device, sizeof(Measurement::Data), D3D12_HEAP_TYPE_DEFAULT, true);
        entry->readback = create_buffer(device, sizeof(Measurement::Data), D3D12_HEAP_TYPE_READBACK, false);
    }
    auto transition = [&](ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {resource, 0, before, after};
        list->ResourceBarrier(1, &b);
    };
    // The states are read by nothing else until the slot is used again, when they have decayed to COMMON.
    transition(states.resource, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    transition(entry->sums.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    list->SetComputeRootSignature(root.Get());
    list->SetPipelineState(pipeline.Get());
    list->SetComputeRoot32BitConstant(0, patches, 0);
    list->SetComputeRootShaderResourceView(1, states.address());
    list->SetComputeRootUnorderedAccessView(2, entry->sums->GetGPUVirtualAddress());
    list->Dispatch(1, 1, 1);
    transition(entry->sums.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    list->CopyBufferRegion(entry->readback.Get(), 0, entry->sums.Get(), 0, sizeof(Measurement::Data));
    entry->fence = next;
    entry->id = id;
    entry->shape = shape;
}

std::vector<Measurement> Meter::take(uint64_t completed) {
    std::vector<Measurement> result;
    for (auto& e : entries) {
        if (!e.fence || e.fence > completed) continue;
        e.fence = 0;
        void* mapped = nullptr;
        check(e.readback->Map(0, nullptr, &mapped));
        auto& m = result.emplace_back();
        m.id = e.id;
        m.shape = e.shape;
        std::memcpy(&m.data, mapped, sizeof m.data);
        const D3D12_RANGE none{};
        e.readback->Unmap(0, &none);
    }
    return result;
}
