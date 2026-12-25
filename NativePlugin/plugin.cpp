// Connects the renderer to Unity. Unity owns the device, the command list and submission.
//
// Main thread:    CasteliaShape* keep one immutable Content per shape; CasteliaSubmit() captures the contents, the
//                 transforms and the camera of one draw and returns a token.
// Render thread:  the prepare and draw events look the token up, so no event reads input of another camera and no
//                 managed memory has to outlive a call.
#include "surface.hpp"
#include <dxgi.h>
#include <IUnityGraphics.h>
#include <IUnityGraphicsD3D12.h>
#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>

#define EXPORT extern "C" UNITY_INTERFACE_EXPORT

namespace {
// Keep in sync with CasteliaNative.Problem.
enum Status { ready = 0, notInitialized = -1, notD3D12 = -2, oldInterface = -3, rendererFailed = -4 };

IUnityInterfaces* interfaces;
IUnityGraphicsD3D12v8* graphics;
int prepareEvent, drawEvent, restoreEvent;
std::atomic<int> status{notInitialized};
std::atomic<int> generation{0};  // counts initialized devices; shapes of an earlier device no longer exist
std::atomic<int> slots{0};       // for CasteliaCounts

std::mutex mutex;  // guards everything below except renderer
std::unordered_map<int, Content> shapes;
std::map<uint64_t, std::shared_ptr<Frame>> frames;
uint64_t lastToken = 0;
int lastShape = 0;
std::string lastError;
std::deque<Measurement> measurements;  // finished, not taken yet

std::unique_ptr<Renderer> renderer;  // render thread only

void report(const std::string& message) {
    std::lock_guard lock(mutex);
    lastError = message;
}

int copy_text(const std::string& text, char* out, int capacity) {
    if (!out || capacity < 1) return 0;
    const int n = std::min(int(text.size()), capacity - 1);
    std::copy_n(text.data(), n, out);
    out[n] = 0;
    return n;
}

void UNITY_INTERFACE_API render(int id, void* data) noexcept {
    if (id == restoreEvent) return;  // see deviceEvent
    const auto token = reinterpret_cast<uint64_t>(data);
    std::shared_ptr<Frame> frame;
    try {
        {
            std::lock_guard lock(mutex);
            const auto it = frames.find(token);
            if (it == frames.end()) return;
            frame = it->second;
            if (id == drawEvent) frames.erase(it);
        }
        if (!graphics || status != ready) return;
        UnityGraphicsD3D12RecordingState recording{};
        if (!graphics->CommandRecordingState(&recording) || !recording.commandList) {
            report("Unity has no command list to record into");
            return;
        }
        const uint64_t next = graphics->GetNextFrameFenceValue();
        if (id == drawEvent) {
            // The prepare event of this frame, and of all before it, may have failed.
            if (renderer) renderer->draw(recording.commandList, *frame, next);
            return;
        }
        if (!renderer) {
            auto created = std::make_unique<Renderer>();
            try {
                created->init(graphics->GetDevice());
            } catch (...) {
                status = rendererFailed;  // for example no wave operations; do not retry every frame
                throw;
            }
            renderer = std::move(created);
        }
        const uint64_t completed = graphics->GetFrameFence()->GetCompletedValue();
        if (const auto finished = renderer->take_measurements(completed); !finished.empty()) {
            std::lock_guard lock(mutex);
            measurements.insert(measurements.end(), finished.begin(), finished.end());
            while (measurements.size() > 8) measurements.pop_front();  // nobody asks any more
        }
        renderer->prepare(recording.commandList, *frame, completed, next,
            [](ID3D12Resource* resource, D3D12_RESOURCE_STATES state) { graphics->RequestResourceState(resource, state); });
        slots = int(renderer->slot_count());
        if (!frame->error.empty()) report(frame->error);
    } catch (const std::exception& e) {
        report(e.what());
    } catch (...) {
        report("Unknown error on the render thread");
    }
}

void UNITY_INTERFACE_API deviceEvent(UnityGfxDeviceEventType event) {
    if (event == kUnityGfxDeviceEventShutdown || event == kUnityGfxDeviceEventBeforeReset) {
        status = notInitialized;
        {
            std::lock_guard lock(mutex);
            frames.clear();
            shapes.clear();
            measurements.clear();
        }
        renderer.reset();  // Unity has finished its GPU work at this point
        slots = 0;
        graphics = nullptr;
    } else if (event == kUnityGfxDeviceEventInitialize || event == kUnityGfxDeviceEventAfterReset) {
        if (interfaces->Get<IUnityGraphics>()->GetRenderer() != kUnityGfxRendererD3D12) {
            status = notD3D12;
            return;
        }
        graphics = interfaces->Get<IUnityGraphicsD3D12v8>();
        if (!graphics) {
            status = oldInterface;
            return;
        }
        UnityD3D12PluginEventConfig config{};
        config.graphicsQueueAccess = kUnityD3D12GraphicsQueueAccess_DontCare;
        config.flags = kUnityD3D12EventConfigFlag_ModifiesCommandBuffersState;
        config.ensureActiveRenderTextureIsBound = false;
        graphics->ConfigureEvent(prepareEvent, &config);
        config.ensureActiveRenderTextureIsBound = true;
        graphics->ConfigureEvent(drawEvent, &config);
        // Unity 6000.0.62f1 keeps, per command list, the root signature and pipeline that it set last, and does not
        // forget them after an event that modifies state. If its next draw uses the same pipeline as its last draw
        // before ours, it writes descriptor tables into our root signature and the driver crashes; IMGUI does exactly
        // that after a preview in the Inspector. An empty event that submits the list first makes Unity continue on a
        // new one, where nothing is assumed to be set. It has to follow every draw event, outside any render pass.
        config.flags |= kUnityD3D12EventConfigFlag_FlushCommandBuffers;
        config.ensureActiveRenderTextureIsBound = false;
        graphics->ConfigureEvent(restoreEvent, &config);
        ++generation;
        status = ready;
    }
}
}

EXPORT void UNITY_INTERFACE_API UnityPluginLoad(IUnityInterfaces* api) {
    interfaces = api;
    auto* unity = api->Get<IUnityGraphics>();
    prepareEvent = unity->ReserveEventIDRange(3);
    drawEvent = prepareEvent + 1;
    restoreEvent = prepareEvent + 2;
    unity->RegisterDeviceEventCallback(deviceEvent);
    deviceEvent(kUnityGfxDeviceEventInitialize);
}

EXPORT void UNITY_INTERFACE_API UnityPluginUnload() {
    interfaces->Get<IUnityGraphics>()->UnregisterDeviceEventCallback(deviceEvent);
}

EXPORT int UNITY_INTERFACE_API CasteliaStatus() { return status; }

EXPORT void UNITY_INTERFACE_API CasteliaEvents(UnityRenderingEventAndData* callback, int* prepare, int* draw, int* restore) {
    *callback = render;
    *prepare = prepareEvent;
    *draw = drawEvent;
    *restore = restoreEvent;
}

// Changes when the device was initialized again. All shape handles of the previous generation are gone.
EXPORT int UNITY_INTERFACE_API CasteliaGeneration() { return generation; }

// What the plugin holds at the moment. Used by the tests to find leaks.
EXPORT void UNITY_INTERFACE_API CasteliaCounts(int* shapeCount, int* frameCount, int* slotCount) {
    std::lock_guard lock(mutex);
    *shapeCount = int(shapes.size());
    *frameCount = int(frames.size());
    *slotCount = slots;
}

// Returns and clears the last error of the render thread.
EXPORT int UNITY_INTERFACE_API CasteliaTakeError(char* out, int capacity) {
    std::lock_guard lock(mutex);
    const int n = copy_text(lastError, out, capacity);
    lastError.clear();
    return n;
}

// Commit of the SDK that the plugin was built with; empty if unknown.
EXPORT int UNITY_INTERFACE_API CasteliaSdkCommit(char* out, int capacity) { return copy_text(CASTELIA_SDK_COMMIT, out, capacity); }

// Returns 1 and the oldest finished measurement, or 0. Never waits.
EXPORT int UNITY_INTERFACE_API CasteliaTakeMeasurement(Measurement* out) {
    std::lock_guard lock(mutex);
    if (measurements.empty()) return 0;
    *out = measurements.front();
    measurements.pop_front();
    return 1;
}

EXPORT int UNITY_INTERFACE_API CasteliaShapeCreate() {
    std::lock_guard lock(mutex);
    shapes[++lastShape] = {};
    return lastShape;
}

EXPORT void UNITY_INTERFACE_API CasteliaShapeDestroy(int shape) {
    std::lock_guard lock(mutex);
    shapes.erase(shape);  // submitted frames and the renderer keep what they still use
}

// Copies all input. Returns 1, or 0 with the reason in error; the shape is not drawn until a later update succeeds.
EXPORT int UNITY_INTERFACE_API CasteliaShapeUpdate(int shape, int degreeU, int degreeV, int countU, int countV, int patchCount,
    const float* points, int pointFloats, const float* weights, int weightCount, const float* influence, int influenceCount, const double* knotsU, int knotCountU,
    const double* knotsV, int knotCountV, const Seam* seams, int seamCount, ID3D12Resource* gpuPoints, int gpuRational,
    char* error, int capacity) noexcept {
    std::string reason;
    try {
        Content content;
        {
            std::lock_guard lock(mutex);
            const auto it = shapes.find(shape);
            if (it == shapes.end()) throw std::runtime_error("Unknown shape handle");
            content = it->second;
        }
        ShapeInput in;
        in.degreeU = degreeU;
        in.degreeV = degreeV;
        in.countU = countU;
        in.countV = countV;
        in.patchCount = patchCount;
        in.points = {points, size_t(points ? pointFloats : 0)};
        in.weights = {weights, size_t(weights ? weightCount : 0)};
        in.influence = {influence, size_t(influence ? influenceCount : 0)};
        in.knotsU = {knotsU, size_t(knotsU ? knotCountU : 0)};
        in.knotsV = {knotsV, size_t(knotsV ? knotCountV : 0)};
        in.seams = {seams, size_t(seams ? seamCount : 0)};
        in.gpuPoints = gpuPoints;
        in.gpuRational = gpuRational != 0;
        content = build_content(in, content);
        std::lock_guard lock(mutex);
        // The device may have been shut down meanwhile; do not bring back buffers of the old one.
        const auto it = shapes.find(shape);
        if (it == shapes.end()) throw std::runtime_error("Unknown shape handle");
        it->second = std::move(content);
        return 1;
    } catch (const std::exception& e) {
        reason = e.what();
    } catch (...) {
        reason = "Unknown error";
    }
    std::lock_guard lock(mutex);
    if (const auto it = shapes.find(shape); it != shapes.end()) it->second = {};
    copy_text(reason, error, capacity);
    return 0;
}

// Captures one camera's draw. The token is the data argument of both events.
EXPORT void* UNITY_INTERFACE_API CasteliaSubmit(const View* view, const Item* items, int count) noexcept {
    try {
        auto frame = std::make_shared<Frame>();
        frame->view = *view;
        std::lock_guard lock(mutex);
        for (int i = 0; i < count; ++i) {
            const auto it = shapes.find(items[i].shape);
            if (it != shapes.end() && it->second.structure) frame->draws.push_back({items[i], it->second});
        }
        frames[++lastToken] = std::move(frame);
        while (frames.begin()->first + 256 < lastToken) frames.erase(frames.begin());  // events Unity never executed
        return reinterpret_cast<void*>(lastToken);
    } catch (...) {
        return nullptr;
    }
}
