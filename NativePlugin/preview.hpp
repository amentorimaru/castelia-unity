#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <castelia/renderer/surface_geometry.hpp>

using Microsoft::WRL::ComPtr;
namespace cd = castelia::d3d12;
using Points = std::array<double, 48>;

struct Preview {
    static constexpr UINT size = 512;
    static constexpr DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    void init(ID3D12Device* device);
    void draw(ID3D12GraphicsCommandList* list, const Points& points, bool wire);

private:
    std::unique_ptr<cd::SurfaceGenerator> generator;
    cd::SurfaceBatchDesc desc;
    cd::SurfaceBatchBuffers buffers;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> signature;
    ComPtr<ID3D12PipelineState> solid, lines;
    std::vector<ComPtr<ID3D12Resource>> resources;
};

void check(HRESULT result);
