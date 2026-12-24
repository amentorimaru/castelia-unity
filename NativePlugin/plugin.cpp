#include "preview.hpp"
#include <dxgi.h>
#include <IUnityGraphics.h>
#include <IUnityGraphicsD3D12.h>
#include <atomic>
#include <algorithm>
#include <mutex>

namespace {
IUnityInterfaces* interfaces;
IUnityGraphicsD3D12v7* graphics;
int eventId;
std::atomic<int> status{-1};
struct Frame {
    Points points;
    bool wire;
};
std::mutex inputMutex;
Frame latest{};
struct Slot {
    std::unique_ptr<Preview> preview;
    UINT64 fence = 0;
};
std::array<Slot, 4> slots;

void UNITY_INTERFACE_API render(int id) noexcept {
    if (id != eventId || !graphics) return;
    try {
        UnityGraphicsD3D12RecordingState recording{};
        if (!graphics->CommandRecordingState(&recording) || !recording.commandList) {
            status = -2;
            return;
        }
        // Unity owns submission. Never overwrite uploads in use by outstanding frames.
        auto completed = graphics->GetFrameFence()->GetCompletedValue();
        for (auto& slot : slots) {
            if (completed < slot.fence) continue;
            if (!slot.preview) {
                auto preview = std::make_unique<Preview>();
                preview->init(graphics->GetDevice());
                slot.preview = std::move(preview);
            }
            Frame input;
            {
                std::lock_guard lock(inputMutex);
                input = latest;
            }
            slot.fence = graphics->GetNextFrameFenceValue();
            slot.preview->draw(recording.commandList, input.points, input.wire);
            status = 0;
            return;
        }
        status = 1;
    } catch (const std::exception& e) {
        OutputDebugStringA(e.what());
        status = -3;
    } catch (...) {
        status = -3;
    }
}

void UNITY_INTERFACE_API deviceEvent(UnityGfxDeviceEventType event) {
    if (event == kUnityGfxDeviceEventShutdown || event == kUnityGfxDeviceEventBeforeReset) {
        status = -1;
        slots = {};
        graphics = nullptr;
    } else if (event == kUnityGfxDeviceEventInitialize || event == kUnityGfxDeviceEventAfterReset) {
        auto* unity = interfaces->Get<IUnityGraphics>();
        if (unity->GetRenderer() != kUnityGfxRendererD3D12) return;
        graphics = interfaces->Get<IUnityGraphicsD3D12v7>();
        if (!graphics) return;
        UnityD3D12PluginEventConfig config{};
        config.graphicsQueueAccess = kUnityD3D12GraphicsQueueAccess_DontCare;
        config.flags = kUnityD3D12EventConfigFlag_ModifiesCommandBuffersState;
        config.ensureActiveRenderTextureIsBound = true;
        graphics->ConfigureEvent(eventId, &config);
        status = 0;
    }
}
}

extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API UnityPluginLoad(IUnityInterfaces* api) {
    interfaces = api;
    auto* unity = api->Get<IUnityGraphics>();
    eventId = unity->ReserveEventIDRange(1);
    unity->RegisterDeviceEventCallback(deviceEvent);
    deviceEvent(kUnityGfxDeviceEventInitialize);
}

extern "C" void UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API UnityPluginUnload() {
    interfaces->Get<IUnityGraphics>()->UnregisterDeviceEventCallback(deviceEvent);
    deviceEvent(kUnityGfxDeviceEventShutdown);
}

// Single preview. Copy the input before returning to managed code.
extern "C" int UNITY_INTERFACE_EXPORT UNITY_INTERFACE_API CasteliaPreview(
    const float* xyz, int count, int wire, UnityRenderingEvent* callback, int* id) {
    if (!xyz || count != 48 || !callback || !id) return -4;
    const int result = status.load();
    if (result < 0) return result;
    std::lock_guard lock(inputMutex);
    std::copy_n(xyz, count, latest.points.begin());
    latest.wire = wire != 0;
    *callback = render;
    *id = eventId;
    return result;
}
