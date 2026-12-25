#pragma once
// Shape data, GPU resources and drawing shared by every shape. Knows nothing about Unity or about any demo.
//
//   main thread    build_content(): copies the input, decomposes NURBS, builds the topology, packs the points
//   render thread  Renderer::prepare(): LOD and indirect arguments (compute, outside any render pass)
//                  Renderer::draw():    ExecuteIndirect into the bound color/depth targets
#include <castelia/renderer/surface_geometry.hpp>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
namespace cd = castelia::d3d12;

void check(HRESULT hr);
ComPtr<ID3D12Resource> create_buffer(ID3D12Device* device, uint64_t bytes, D3D12_HEAP_TYPE heap, bool unordered);

// Blittable structures. Keep in sync with CasteliaNative.cs.
struct Seam {
    int patchA, edgeA, patchB, edgeB;  // edges: u_min, u_max, v_min, v_max
    int reversed;
};
struct Matrix {  // UnityEngine.Matrix4x4: column-major storage, column vectors
    float m[16];
    float operator()(int row, int column) const { return m[column * 4 + row]; }
};
struct Lod {  // SurfaceFrameOptions of the SDK, same defaults
    float pixels = 1, normalDegrees = 10, depth = 0;
    int criterion = 0;           // LodCriterion: normal, depth, both
    int fixedU = 0, fixedV = 0;  // both 0: adaptive
};
struct View {
    Matrix view;        // world to camera, camera looks along -z
    Matrix projection;  // as given to the GPU (GL.GetGPUProjectionMatrix)
    float width, height, nearPlane;
    int orthographic;
    int colorFormat, depthFormat;  // DXGI_FORMAT, depth 0 = no depth buffer
    int samples;
    int reversedZ;
    int encodeGamma;  // 1: the target stores display values without sRGB conversion
    float lightDirection[3];  // towards the light, world space
    float lightColor[3];
    float ambient[3];
    Lod lod;
    int measuredShape;  // handle whose subdivision is measured, 0 = none
    int measurement;    // id returned with the result
};
struct Item {
    int shape;
    int display;  // Display in surface.hlsl
    Matrix world;
    float color[4];
    float wireColor[4];
    int overlay = 0;  // 1: wireframe on top of any filled display
    int normals = 0;  // 0: of the vertices, interpolated, 1: evaluated in every pixel
};
// What the GPU decided for one shape in one view.
struct Measurement {
    struct Piece {
        uint32_t request[2], size[2];  // before and after reconciling common edges
        uint32_t flags;                // CASTELIA_LOD_*
        float pixels, normalDegrees, depth;  // last samples; meaningless for fixed counts and with NEAR or FAILED
    };
    int id, shape;
    struct Data {  // written by measure.hlsl
        uint32_t patches, triangles, raisedU, raisedV, nearby, capped, failed, listed;
        Piece pieces[16];
    } data;
};

struct ShapeInput {
    int degreeU = 3, degreeV = 3, countU = 4, countV = 4, patchCount = 1;
    std::span<const float> points;    // xyz, patch by patch, v fastest
    std::span<const float> weights;   // empty: non-rational
    std::span<const float> influence;  // empty, or one value per control point, see Content
    std::span<const double> knotsU, knotsV;  // empty: Bezier
    std::span<const Seam> seams;
    // Alternative to points: a buffer already in the SDK layout (16 float4 per bicubic piece).
    ID3D12Resource* gpuPoints = nullptr;
    bool gpuRational = false;
};

struct Slot;
// Everything that stays valid while only positions and weights change.
// CPU members are immutable; GPU members belong to the render thread.
struct Structure {
    std::vector<double> key;
    cd::SurfaceBatchDesc desc;
    std::vector<uint32_t> topology;
    bool gpuPoints = false;
    ComPtr<ID3D12Resource> topologyBuffer;
    std::vector<std::unique_ptr<Slot>> slots;
    ~Structure();
};
// One immutable state of a shape. A frame keeps the content it was submitted with.
struct Content {
    std::shared_ptr<Structure> structure;
    std::shared_ptr<const std::vector<float>> packed;
    // The surface with the influence values as x coordinates and the same weights. Evaluating it like the shape itself
    // gives the sum of (normalized basis function * value) at every vertex. May be null.
    std::shared_ptr<const std::vector<float>> influence;
    ComPtr<ID3D12Resource> gpuPoints;
    uint64_t generation = 0;
};
// Throws std::runtime_error with the reason for unsupported input. Reuses previous.structure when possible.
Content build_content(const ShapeInput& input, const Content& previous);

struct Frame {
    struct Draw {
        Item item;
        Content content;
        Slot* slot = nullptr;
    };
    View view{};
    std::vector<Draw> draws;
    std::string error;  // written by prepare()
};

// Copies sums of patch states into a small ring that is read once the GPU has finished with it.
class Meter {
public:
    void record(ID3D12Device* device, ID3D12GraphicsCommandList* list, cd::SurfaceBufferRef states, uint32_t patches,
                int id, int shape, uint64_t next);
    std::vector<Measurement> take(uint64_t completed);

private:
    struct Entry {
        ComPtr<ID3D12Resource> sums, readback;
        uint64_t fence = 0;  // 0 = free
        int id = 0, shape = 0;
    };
    std::array<Entry, 4> entries;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12PipelineState> pipeline;
};

class Renderer {
public:
    // Moves a buffer owned by the host into the given state on the list being recorded.
    using RequestState = std::function<void(ID3D12Resource*, D3D12_RESOURCE_STATES)>;

    // Pixel shaders for interpolated normals, normals per pixel, and the same for rational pieces. Tests exchange them to
    // read what reaches the shading.
    struct PixelStage {
        std::array<D3D12_SHADER_BYTECODE, 3> shaders;
        UINT targets = 1;  // all of the view's color format
    };

    void init(ID3D12Device* device, const PixelStage* pixels = nullptr);
    // completed / next: values of the fence signalled when submitted frames finish.
    void prepare(ID3D12GraphicsCommandList* list, Frame& frame, uint64_t completed, uint64_t next, const RequestState& request);
    void draw(ID3D12GraphicsCommandList* list, Frame& frame, uint64_t next);

    // Finished measurements, each returned once.
    std::vector<Measurement> take_measurements(uint64_t completed) { return meter.take(completed); }

    size_t slot_count() const;
    // For tests, which read back what the GPU decided.
    static ID3D12Resource* indirect_args(const Frame::Draw& draw);
    static const cd::SurfaceBatchBuffers& batch_buffers(const Frame::Draw& draw);

private:
    ID3D12PipelineState* pipeline(const View& view, bool rational, bool wire, bool perPixel);
    ComPtr<ID3D12Resource> buffer(uint64_t bytes, D3D12_HEAP_TYPE heap, bool uav = false) { return create_buffer(device.Get(), bytes, heap, uav); }
    Slot& acquire(Structure& structure, uint64_t completed);
    void collect(uint64_t completed);

    ComPtr<ID3D12Device> device;
    PixelStage pixels;
    Meter meter;
    std::unique_ptr<cd::SurfaceGenerator> generator;
    ComPtr<ID3D12RootSignature> root;
    ComPtr<ID3D12CommandSignature> signature;
    ComPtr<ID3D12Resource> gridIndices;
    std::map<std::array<int, 7>, ComPtr<ID3D12PipelineState>> pipelines;
    std::vector<std::shared_ptr<Structure>> structures;
};
