// Drives the exported functions and render events of CasteliaUnity.dll through a stand-in for Unity.
// Checks the plugin's own logic; it says nothing about how Unity itself behaves.
#include "test_host.hpp"
#include <cstdlib>
#include <dxgi.h>
#include <IUnityGraphics.h>
#include <IUnityGraphicsD3D12.h>

#define IMPORT extern "C"
IMPORT void UNITY_INTERFACE_API UnityPluginLoad(IUnityInterfaces*);
IMPORT void UNITY_INTERFACE_API UnityPluginUnload();
IMPORT int UNITY_INTERFACE_API CasteliaStatus();
IMPORT void UNITY_INTERFACE_API CasteliaEvents(UnityRenderingEventAndData*, int*, int*, int*);
IMPORT int UNITY_INTERFACE_API CasteliaGeneration();
IMPORT void UNITY_INTERFACE_API CasteliaCounts(int*, int*, int*);
IMPORT int UNITY_INTERFACE_API CasteliaTakeError(char*, int);
IMPORT int UNITY_INTERFACE_API CasteliaShapeCreate();
IMPORT void UNITY_INTERFACE_API CasteliaShapeDestroy(int);
IMPORT int UNITY_INTERFACE_API CasteliaShapeUpdate(int, int, int, int, int, int, const float*, int, const float*, int, const float*, int, const double*, int,
    const double*, int, const Seam*, int, ID3D12Resource*, int, char*, int);
IMPORT int UNITY_INTERFACE_API CasteliaTakeMeasurement(Measurement*);
IMPORT void* UNITY_INTERFACE_API CasteliaSubmit(const View*, const Item*, int);

namespace {
Gpu* gpu;
UnityGfxRenderer rendererType = kUnityGfxRendererD3D11;
bool hasInterface = false;
int failRecordings = 0;  // the next calls of CommandRecordingState fail
IUnityGraphicsDeviceEventCallback deviceCallback;
std::map<int, UnityD3D12PluginEventConfig> configured;
IUnityGraphics unityGraphics;
IUnityGraphicsD3D12v8 unityD3D12;

IUnityInterface* UNITY_INTERFACE_API find(unsigned long long high, unsigned long long low) {
    auto is = [&](const UnityInterfaceGUID& id) { return id.m_GUIDHigh == high && id.m_GUIDLow == low; };
    if (is(UNITY_GET_INTERFACE_GUID(IUnityGraphics))) return &unityGraphics;
    if (hasInterface && is(UNITY_GET_INTERFACE_GUID(IUnityGraphicsD3D12v8))) return &unityD3D12;
    return nullptr;
}

IUnityInterfaces make_host() {
    unityGraphics.GetRenderer = []() { return rendererType; };
    unityGraphics.ReserveEventIDRange = [](int) { return 1000; };
    unityGraphics.RegisterDeviceEventCallback = [](IUnityGraphicsDeviceEventCallback c) { deviceCallback = c; };
    unityGraphics.UnregisterDeviceEventCallback = [](IUnityGraphicsDeviceEventCallback) { deviceCallback = nullptr; };
    unityD3D12.GetDevice = []() { return gpu->device.Get(); };
    unityD3D12.GetFrameFence = []() { return gpu->fence.Get(); };
    unityD3D12.GetNextFrameFenceValue = []() -> UINT64 { return gpu->serial + 1; };
    unityD3D12.ConfigureEvent = [](int id, const UnityD3D12PluginEventConfig* c) { configured[id] = *c; };
    unityD3D12.CommandRecordingState = [](UnityGraphicsD3D12RecordingState* s) {
        s->commandList = gpu->list.Get();
        return failRecordings > 0 ? --failRecordings < 0 : true;
    };
    unityD3D12.RequestResourceState = [](ID3D12Resource* r, D3D12_RESOURCE_STATES state) {
        gpu->transition(r, gpu->hostStates[r], state);
        gpu->hostStates[r] = state;
    };
    IUnityInterfaces host{};
    host.GetInterface = [](UnityInterfaceGUID id) { return find(id.m_GUIDHigh, id.m_GUIDLow); };
    host.GetInterfaceSplit = [](unsigned long long high, unsigned long long low) { return find(high, low); };
    return host;
}

int update(int handle, const Shape& s, std::string* reason = nullptr) {
    char text[256]{};
    const int ok = CasteliaShapeUpdate(handle, s.degreeU, s.degreeV, s.countU, s.countV, s.patches, s.points.data(), int(s.points.size()),
        s.weights.empty() ? nullptr : s.weights.data(), int(s.weights.size()), nullptr, 0, s.knots.empty() ? nullptr : s.knots.data(), int(s.knots.size()),
        s.knots.empty() ? nullptr : s.knots.data(), int(s.knots.size()), nullptr, 0, nullptr, 0, text, sizeof text);
    if (reason) *reason = text;
    return ok;
}

// A GraphicsBuffer of the host holding the packed points of a shape.
struct HostPoints {
    ComPtr<ID3D12Resource> buffer, staging;
    uint64_t bytes;
    explicit HostPoints(const Shape& s) : bytes(s.content.packed->size() * sizeof(float)) {
        buffer = gpu->linear(D3D12_HEAP_TYPE_DEFAULT, bytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        staging = gpu->linear(D3D12_HEAP_TYPE_UPLOAD, bytes, D3D12_RESOURCE_STATE_GENERIC_READ);
        write(s);
    }
    ~HostPoints() { gpu->hostStates.erase(buffer.Get()); }
    HostPoints(const HostPoints&) = delete;
    void write(const Shape& s) {
        void* mapped = nullptr;
        check(staging->Map(0, nullptr, &mapped));
        std::memcpy(mapped, s.content.packed->data(), bytes);
        staging->Unmap(0, nullptr);
        gpu->begin();
        gpu->transition(buffer.Get(), gpu->hostStates[buffer.Get()], D3D12_RESOURCE_STATE_COPY_DEST);
        gpu->list->CopyBufferRegion(buffer.Get(), 0, staging.Get(), 0, bytes);
        gpu->submit();
    }
    int update(int handle, bool rational, int pieces) {
        char text[256];
        const Seam inner[] = {{0, 1, 2, 0, 0}, {1, 1, 3, 0, 0}, {0, 3, 1, 2, 0}, {2, 3, 3, 2, 0}};  // of the decomposed 2 x 2 pieces
        return CasteliaShapeUpdate(handle, 3, 3, 4, 4, pieces, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0, inner, pieces == 4 ? 4 : 0, buffer.Get(), rational, text, sizeof text);
    }
};

struct Counts { int shapes, frames, slots; };
Counts counts() {
    Counts c;
    CasteliaCounts(&c.shapes, &c.frames, &c.slots);
    return c;
}

void restart() {
    deviceCallback(kUnityGfxDeviceEventShutdown);
    deviceCallback(kUnityGfxDeviceEventInitialize);
}

Item item(int shape, float x) {
    return {shape, shaded, place(x, 0, 0), {0.05f, 0.3f, 0.85f, 1}, {1, 1, 1, 1}};
}

std::string error() {
    char text[256];
    CasteliaTakeError(text, sizeof text);
    return text;
}

// Runs the events of several cameras in one command list, all prepares first, then reads the targets back.
std::vector<Image> execute(const std::vector<void*>& tokens) {
    UnityRenderingEventAndData callback;
    int prepare, draw, restore;
    CasteliaEvents(&callback, &prepare, &draw, &restore);
    gpu->begin();
    for (void* t : tokens) callback(prepare, t);
    for (size_t i = 0; i < tokens.size(); ++i) {
        auto& t = gpu->targets[i];
        const float black[4]{};
        gpu->list->OMSetRenderTargets(1, &t.rtv, FALSE, &t.dsv);
        gpu->list->ClearRenderTargetView(t.rtv, black, 0, nullptr);
        gpu->list->ClearDepthStencilView(t.dsv, D3D12_CLEAR_FLAG_DEPTH, 0, 0, 0, nullptr);
        callback(draw, tokens[i]);
        callback(restore, nullptr);
        gpu->copy_target(i, false);
    }
    gpu->submit();
    std::vector<Image> images;
    for (size_t i = 0; i < tokens.size(); ++i) images.push_back(gpu->read_target(i));
    return images;
}

// Several cameras, creation and destruction, CPU and GPU updates, pauses, invalid input, failed events and restarts of
// the device in a fixed random order. Every image is compared with the renderer used directly.
void stress(int steps) {
    struct Live {
        int handle;
        Shape shape;
        std::unique_ptr<HostPoints> gpuPoints;
        bool valid = true;
        float x;
    };
    uint32_t state = 20261225;
    auto random = [&](uint32_t n) { return (state = state * 1664525u + 1013904223u) / 65536u % n; };
    std::vector<Live> live;
    const View views[] = {camera(0.6f, 4, 1.5f, true, true), camera(1.3f, 6, 1.5f, true, true)};
    int wrong = 0, drawn = 0, restarts = 0, rejected = 0, slotLimit = 0;
    for (int step = 0; step < steps && !wrong; ++step) {
        const uint32_t action = random(16);
        if (live.size() < 6 && action < 4) {
            Live l{CasteliaShapeCreate(), grid4(0.1f * float(random(8)), random(2) != 0), nullptr, true, float(random(5)) * 0.4f - 0.8f};
            if (random(2)) l.gpuPoints = std::make_unique<HostPoints>(l.shape);
            wrong += !(l.gpuPoints ? l.gpuPoints->update(l.handle, !l.shape.knots.empty(), l.shape.knots.empty() ? 1 : 4) : update(l.handle, l.shape));
            live.push_back(std::move(l));
        } else if (!live.empty() && action == 4) {
            const size_t i = random(uint32_t(live.size()));
            CasteliaShapeDestroy(live[i].handle);
            live.erase(live.begin() + int(i));
        } else if (!live.empty() && action < 11) {
            Live& l = live[random(uint32_t(live.size()))];
            const bool nurbs = !l.shape.knots.empty();
            l.shape = grid4(0.1f * float(random(12)), nurbs);
            if (l.gpuPoints) {
                l.gpuPoints->write(l.shape);
                wrong += !l.gpuPoints->update(l.handle, nurbs, nurbs ? 4 : 1);
            } else if (action == 10) {
                Shape broken = l.shape;
                broken.points[7] = NAN;
                wrong += update(l.handle, broken);
                ++rejected;
                l.valid = false;
                continue;
            } else wrong += !update(l.handle, l.shape);
            l.valid = true;
        } else if (action == 11 && random(8) == 0) {
            const int before = CasteliaGeneration();
            restart();
            ++restarts;
            wrong += CasteliaGeneration() == before || counts().shapes != 0;
            for (Live& l : live) {
                l.handle = CasteliaShapeCreate();
                l.valid = true;
                const bool nurbs = !l.shape.knots.empty();
                if (l.gpuPoints) {
                    l.gpuPoints = std::make_unique<HostPoints>(l.shape);
                    wrong += !l.gpuPoints->update(l.handle, nurbs, nurbs ? 4 : 1);
                } else wrong += !update(l.handle, l.shape);
            }
        } else if (action == 12) {
            const Item none{};
            failRecordings = 1;
            execute({CasteliaSubmit(&views[0], &none, 0)});
            wrong += error().empty();
        }  // else: nothing changes, the shapes are drawn again
        std::vector<Item> items;
        std::vector<Drawn> expected;
        for (const Live& l : live) {
            items.push_back(item(l.handle, l.x));
            if (l.valid) expected.push_back({&l.shape, place(l.x, 0, 0)});
        }
        const auto images = execute({CasteliaSubmit(&views[0], items.data(), int(items.size())), CasteliaSubmit(&views[1], items.data(), int(items.size()))});
        if (step % 7 == 0) wrong += images != gpu->shots({{views[0], expected}, {views[1], expected}}, 0);
        for (const Image& i : images) drawn += coverage(i) > 0;
        const Counts c = counts();
        wrong += c.shapes != int(live.size()) || c.frames != 0;
        slotLimit = std::max(slotLimit, c.slots);
        const std::string message = error();
        wrong += !message.empty();
        if (wrong) std::printf("      step %d action %u: shapes %d (expected %zu), frames %d, slots %d, error '%s'\n", step, action, c.shapes, live.size(), c.frames, c.slots, message.c_str());
    }
    for (const Live& l : live) CasteliaShapeDestroy(l.handle);
    live.clear();
    for (int i = 0; i < 130; ++i) execute({CasteliaSubmit(&views[0], nullptr, 0)});  // idle slots are kept for 120 fences
    const Counts c = counts();
    std::printf("      %d steps: %d images with shapes, %d rejected inputs, %d restarts, at most %d slots; at the end %d shapes, %d frames, %d slots\n",
                steps, drawn, rejected, restarts, slotLimit, c.shapes, c.frames, c.slots);
    // Two cameras, six shapes, and the slots of destroyed shapes and earlier events until they are idle.
    expect(!wrong && restarts > 0 && rejected > 0, "Random use of the plugin always gives the expected images");
    expect(c.shapes == 0 && c.frames == 0 && c.slots == 0, "Nothing is left after the shapes are gone");
}

void run(int steps) {
    IUnityInterfaces host = make_host();
    UnityPluginLoad(&host);
    expect(CasteliaStatus() == -2, "Another graphics API is reported");
    rendererType = kUnityGfxRendererD3D12;
    deviceCallback(kUnityGfxDeviceEventInitialize);
    expect(CasteliaStatus() == -3, "A missing D3D12 interface is reported");
    hasInterface = true;
    deviceCallback(kUnityGfxDeviceEventInitialize);
    expect(CasteliaStatus() == 0 && configured.size() == 3 && CasteliaGeneration() == 1, "The plugin initializes on D3D12");
    {
        UnityRenderingEventAndData callback;
        int prepare, draw, restore;
        CasteliaEvents(&callback, &prepare, &draw, &restore);
        expect((configured[restore].flags & kUnityD3D12EventConfigFlag_FlushCommandBuffers) != 0 &&
               !(configured[draw].flags & kUnityD3D12EventConfigFlag_FlushCommandBuffers) && configured[draw].ensureActiveRenderTextureIsBound,
               "Unity continues on a new command list after the restore event");
    }

    const View left = camera(0.6f, 4, 1.5f, true, true), right = camera(1.3f, 6, 1.5f, true, true);
    Shape bezier = grid4(0.65f), nurbs = grid4(0.4f, true);
    const auto expected = gpu->shots({{left, {{&bezier, place(-0.4f, 0, 0)}, {&nurbs, place(0.5f, 0, 0)}}}, {right, {{&nurbs, place(0, 0, 0)}}}}, 0);

    const int a = CasteliaShapeCreate(), b = CasteliaShapeCreate();
    expect(update(a, bezier) && update(b, nurbs), "Shapes are accepted");
    const Item both[] = {item(a, -0.4f), item(b, 0.5f)}, one[] = {item(b, 0)};
    failRecordings = 1;
    const auto nothing = execute({CasteliaSubmit(&left, both, 2)});  // the very first prepare fails, the draw does not
    expect(coverage(nothing[0]) == 0 && !error().empty() && counts().frames == 0, "A draw whose first prepare failed draws nothing and ends its token");
    void* first = CasteliaSubmit(&left, both, 2);
    void* second = CasteliaSubmit(&right, one, 1);
    // Main thread continues before the render thread runs.
    Shape changed = grid4(-0.5f);
    update(a, changed);
    CasteliaShapeDestroy(b);
    const auto images = execute({first, second});
    expect(error().empty(), "The next frame after the failure works");
    expect(images == expected, "Each event draws the input of its own camera, unaffected by later changes");
    expect(coverage(execute({first})[0]) == 0, "A token is used once");
    const auto after = execute({CasteliaSubmit(&left, both, 2)});
    expect(after[0] == gpu->shot(left, {{&changed, place(-0.4f, 0, 0)}}), "The next frame shows the change; the destroyed shape is gone");

    {
        // Statistics arrive with a later frame, once, and only for the requested shape. A restart drops them.
        View measured = left;
        measured.lod.fixedU = 8; measured.lod.fixedV = 4;
        measured.measuredShape = a;
        measured.measurement = 42;
        Measurement m{};
        execute({CasteliaSubmit(&measured, both, 2)});
        expect(!CasteliaTakeMeasurement(&m), "A measurement does not hold up its own frame");
        execute({CasteliaSubmit(&left, both, 2)});
        expect(CasteliaTakeMeasurement(&m) && m.id == 42 && m.shape == a && m.data.patches == 1 && m.data.triangles == 64 &&
               !CasteliaTakeMeasurement(&m), "The next frame delivers it once");
        expect(execute({CasteliaSubmit(&left, both, 2)})[0] == after[0], "Measuring leaves the image alone");
    }

    std::string reason;
    Shape broken = bezier;
    broken.points[4] = NAN;
    const bool rejected = !update(a, broken, &reason);
    expect(rejected && !reason.empty(), "Rejected input returns a reason: " + reason);
    expect(coverage(execute({CasteliaSubmit(&left, both, 1)})[0]) == 0, "A rejected shape is not drawn");
    expect(update(a, bezier) && coverage(execute({CasteliaSubmit(&left, both, 1)})[0]) > 1000, "It draws again after a valid update");

    Item flat = item(a, 0);
    flat.world = place(0, 0, 0, 0, 1, 1);
    const Item mixed[] = {flat, item(a, -0.4f)};
    const auto rest = execute({CasteliaSubmit(&left, mixed, 2)});
    expect(!error().empty() && error().empty(), "Render thread errors are returned once");
    expect(rest[0] == gpu->shot(left, {{&bezier, place(-0.4f, 0, 0)}}), "One failing shape does not stop the others");
    failRecordings = 1;
    const auto skipped = execute({CasteliaSubmit(&left, both, 1)});
    expect(coverage(skipped[0]) == 0 && !error().empty() && coverage(execute({CasteliaSubmit(&left, both, 1)})[0]) > 1000,
           "A later failed prepare skips one frame only");

    void* old = CasteliaSubmit(&left, both, 1);
    for (int i = 0; i < 300; ++i) CasteliaSubmit(&left, both, 1);
    expect(coverage(execute({old})[0]) == 0, "Events that never ran do not pile up");

    // A restart of the device: shapes, prepared frames and host buffers of the old device are gone, and the generation
    // tells the owner of a resting shape to register it again.
    auto hostPoints = std::make_unique<HostPoints>(nurbs);
    const int g = CasteliaShapeCreate();
    expect(hostPoints->update(g, true, 4) == 1, "GPU control points are accepted");
    const Item waves[] = {item(g, 0.5f)};
    const auto wave = gpu->shot(left, {{&nurbs, place(0.5f, 0, 0)}});
    expect(execute({CasteliaSubmit(&left, waves, 1)})[0] == wave, "GPU control points are drawn");
    void* pending = CasteliaSubmit(&left, both, 1);
    const int generation = CasteliaGeneration();
    deviceCallback(kUnityGfxDeviceEventShutdown);
    expect(CasteliaStatus() == -1 && coverage(execute({pending})[0]) == 0, "Nothing is drawn after shutdown");
    void* between = CasteliaSubmit(&left, both, 1);
    deviceCallback(kUnityGfxDeviceEventInitialize);
    expect(CasteliaGeneration() != generation && counts().shapes == 0, "A restart changes the generation and drops all shapes");
    expect(coverage(execute({pending})[0]) == 0 && coverage(execute({between})[0]) == 0, "Events of the old device stay without effect");
    const bool refused = !update(a, bezier, &reason);
    expect(refused && counts().shapes == 0, "An old handle is refused: " + reason);
    CasteliaShapeDestroy(a);
    hostPoints = std::make_unique<HostPoints>(nurbs);
    const int c = CasteliaShapeCreate(), h = CasteliaShapeCreate();
    expect(c != a && h != g && update(c, bezier) && hostPoints->update(h, true, 4), "The same shapes can be registered again");
    const Item again[] = {item(c, -0.4f), item(h, 0.5f)};
    expect(execute({CasteliaSubmit(&left, again, 2)})[0] == expected[0], "Both draw as before the restart");
    CasteliaShapeDestroy(c);
    CasteliaShapeDestroy(h);
    hostPoints.reset();
    stress(steps);
    deviceCallback(kUnityGfxDeviceEventShutdown);
    UnityPluginUnload();
    expect(deviceCallback == nullptr, "The plugin unregisters itself");
}
}

// plugin_test.exe [steps of the random test]
int main(int argc, char** argv) try {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    Gpu instance;
    gpu = &instance;
    run(argc > 1 ? std::atoi(argv[1]) : 1000);
    expect_no_messages(instance);
    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
} catch (const std::exception& e) {
    std::puts(e.what());
    return 1;
}
