#include "preview.hpp"
#include <algorithm>
#include <cstdio>
#include <d3d12sdklayers.h>
#include <stdexcept>

using namespace Microsoft::WRL;
constexpr UINT side = Preview::size;
constexpr UINT bytes = side * side * 4;

int main() try {
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    ComPtr<ID3D12Device> device;
    check(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)));
    ComPtr<ID3D12InfoQueue> messages;
    if (debug) check(device.As(&messages));
    ComPtr<ID3D12CommandQueue> queue;
    D3D12_COMMAND_QUEUE_DESC q{};
    check(device->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)));
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    check(device->CreateCommandAllocator(q.Type, IID_PPV_ARGS(&allocator)));
    check(device->CreateCommandList(0, q.Type, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
    check(list->Close());
    ComPtr<ID3D12Fence> fence;
    check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = d.Height = side;
    d.MipLevels = d.DepthOrArraySize = 1;
    d.SampleDesc.Count = 1;
    d.Format = Preview::format;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    ComPtr<ID3D12Resource> color, readback;
    constexpr auto target = D3D12_RESOURCE_STATE_RENDER_TARGET;
    const D3D12_CLEAR_VALUE clearValue{Preview::format, {}};
    check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, target, &clearValue, IID_PPV_ARGS(&color)));
    ComPtr<ID3D12DescriptorHeap> heap;
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1};
    check(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap)));
    auto rtv = heap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(color.Get(), nullptr, rtv);
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.Format = DXGI_FORMAT_UNKNOWN;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = D3D12_RESOURCE_FLAG_NONE;
    check(device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, D3D12_RESOURCE_STATE_COPY_DEST,
                                          nullptr, IID_PPV_ARGS(&readback)));

    Preview preview;
    preview.init(device.Get());
    UINT64 serial = 0;
    auto shot = [&](double lift, bool wire) {
        Points points{};
        for (int i = 0; i < 16; ++i) {
            points[3*i] = (i/4) / 1.5 - 1;
            points[3*i+1] = (i/4 == 1 || i/4 == 2) ? lift : 0;
            points[3*i+2] = (i%4) / 1.5 - 1;
        }
        check(allocator->Reset());
        check(list->Reset(allocator.Get(), nullptr));
        const float clear[4]{};
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
        preview.draw(list.Get(), points, wire);
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {color.Get(), 0, target, D3D12_RESOURCE_STATE_COPY_SOURCE};
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION src{color.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        D3D12_TEXTURE_COPY_LOCATION dst{readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        dst.PlacedFootprint.Footprint = {Preview::format, side, side, 1, side * 4};
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        list->ResourceBarrier(1, &b);
        check(list->Close());
        ID3D12CommandList* submitted[] = {list.Get()};
        queue->ExecuteCommandLists(1, submitted);
        check(queue->Signal(fence.Get(), ++serial));
        check(fence->SetEventOnCompletion(serial, nullptr));
        check(device->GetDeviceRemovedReason());
        void* mapped = nullptr;
        check(readback->Map(0, nullptr, &mapped));
        auto data = static_cast<const uint32_t*>(mapped);
        std::vector<uint32_t> pixels(data, data + side * side);
        const D3D12_RANGE none{};
        readback->Unmap(0, &none);
        return pixels;
    };
    auto flat = shot(0, false);
    auto curved = shot(0.65, false);
    auto wire = shot(0.65, true);
    auto repeat = shot(0, false);
    auto coverage = [](const auto& image) {
        return static_cast<int>(std::count_if(image.begin(), image.end(), [](auto c){return c != 0;}));
    };
    std::printf("D3D12 preview: flat=%d curved=%d wire=%d pixels\n", coverage(flat), coverage(curved), coverage(wire));
    bool valid = coverage(flat) > 90000 && coverage(curved) > 90000 && flat != curved &&
                 flat == repeat && coverage(wire) > 0 && coverage(wire) < coverage(curved);
    if (messages) {
        for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
            SIZE_T n = 0;
            messages->GetMessage(i, nullptr, &n);
            std::vector<std::byte> data(n);
            auto* msg = reinterpret_cast<D3D12_MESSAGE*>(data.data());
            check(messages->GetMessage(i, msg, &n));
            if (msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
                std::puts(msg->pDescription);
                valid = false;
            }
        }
    }
    return valid ? 0 : 1;
} catch (const std::exception& e) {
    std::puts(e.what());
    return 1;
}
