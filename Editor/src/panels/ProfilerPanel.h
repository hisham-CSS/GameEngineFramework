#pragma once
// Live CPU/GPU Profiler & Render Graph Inspector panel.
// Displays rolling frame-time sparklines, per-stage CPU breakdowns, active RHI
// capabilities, and optional RenderGraph pass timings & barrier transitions.

#include "Engine.h"

#include <array>

class ProfilerPanel {
public:
    struct FrameSample {
        float totalMs = 0.0f;
        float sceneRenderMs = 0.0f;
        float uiMs = 0.0f;
        float swapMs = 0.0f;
        MyCoreEngine::RenderStats stats{};
        bool     isVulkanRt = false;
        uint32_t rtDispatches = 0;
        uint32_t rtInstances = 0;
        uint32_t rtBindlessMaps = 0;
        uint32_t rtSkinnedBlas = 0;
        uint32_t rtWidth = 0;
        uint32_t rtHeight = 0;
    };

    void PushSample(const FrameSample& sample);

    void Draw(const MyCoreEngine::IRHIBackend* rhi,
              const MyCoreEngine::RenderGraph* graph,
              bool* pOpen = nullptr,
              bool* pVsync = nullptr);

private:
    static constexpr int kHistorySize = 120;
    std::array<float, kHistorySize> totalHistory_{};
    std::array<float, kHistorySize> renderHistory_{};
    int cursor_ = 0;
    int count_  = 0;
    FrameSample latest_{};
    bool paused_ = false;
};
