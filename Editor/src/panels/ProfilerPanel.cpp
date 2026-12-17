#include "ProfilerPanel.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>

void ProfilerPanel::PushSample(const FrameSample& sample) {
    if (paused_) return;
    latest_ = sample;
    totalHistory_[cursor_] = sample.totalMs;
    renderHistory_[cursor_] = sample.sceneRenderMs;
    cursor_ = (cursor_ + 1) % kHistorySize;
    if (count_ < kHistorySize) ++count_;
}

void ProfilerPanel::Draw(const MyCoreEngine::IRHIBackend* rhi,
                         const MyCoreEngine::RenderGraph* graph,
                         bool* pOpen,
                         bool* pVsync) {
    if (!ImGui::Begin("Profiler", pOpen)) {
        ImGui::End();
        return;
    }

    ImGui::Checkbox("Pause", &paused_);
    if (pVsync) {
        ImGui::SameLine();
        ImGui::Checkbox("VSync", pVsync);
    }
    ImGui::SameLine();
    const float fps = (latest_.totalMs > 0.001f) ? (1000.0f / latest_.totalMs) : 0.0f;
    ImGui::Text("| %.1f FPS (%.2f ms)", fps, latest_.totalMs);

    // Frame-time sparkline
    float ordered[kHistorySize]{};
    const int n = count_;
    const int start = (count_ == kHistorySize) ? cursor_ : 0;
    float maxMs = 16.7f;
    for (int i = 0; i < n; ++i) {
        ordered[i] = totalHistory_[(start + i) % kHistorySize];
        maxMs = std::max(maxMs, ordered[i]);
    }
    ImGui::PlotLines("Frame ms", ordered, n, 0, nullptr, 0.0f, maxMs * 1.15f, ImVec2(-1, 64.0f));

    if (ImGui::CollapsingHeader("CPU / GPU Breakdown", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text(latest_.isVulkanRt ? "RT Dispatch:   %.2f ms" : "Scene Submit:  %.2f ms",
                    latest_.sceneRenderMs);
        ImGui::Text("Editor UI:     %.2f ms", latest_.uiMs);
        ImGui::Text("Swap / Present:%.2f ms", latest_.swapMs);
        ImGui::Separator();
        if (latest_.isVulkanRt) {
            ImGui::Text("RT Dispatches: %u | TLAS Instances: %u (%ux%u)",
                        latest_.rtDispatches, latest_.rtInstances,
                        latest_.rtWidth, latest_.rtHeight);
            ImGui::Text("Bindless Maps: %u | Skinned BLAS: %u | Active Lights: %u",
                        latest_.rtBindlessMaps, latest_.rtSkinnedBlas, latest_.stats.lightsActive);
        } else {
            ImGui::Text("Draws: %u (Instanced: %u, Instances: %u)",
                        latest_.stats.draws, latest_.stats.instancedDraws, latest_.stats.instances);
            ImGui::Text("Culled: %u (Small: %u) | Active Lights: %u",
                        latest_.stats.culled, latest_.stats.culledSmall, latest_.stats.lightsActive);
        }
    }

    if (ImGui::CollapsingHeader("RHI & Hardware Capabilities", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (rhi && rhi->IsInitialized()) {
            const auto& c = rhi->Capabilities();
            ImGui::Text("Backend: %s (%s)", rhi->Name(), MyCoreEngine::GraphicsAPIName(c.api));
            ImGui::Text("Device:  %s", c.deviceName.c_str());
            ImGui::Text("Live RHI Resources: %zu | Max Tex: %u", rhi->LiveResourceCount(), c.maxTextureSize);
            ImGui::Text("Compute: %s | Bindless: %s | RayQuery: %s | RT Pipeline: %s",
                        c.supportsCompute ? "Yes" : "No",
                        c.supportsBindless ? "Yes" : "No",
                        c.supportsRayQuery ? "Yes" : "No",
                        c.supportsRayTracingPipeline ? "Yes" : "No");
        } else {
            ImGui::TextDisabled("Active Renderer: Legacy OpenGL 3.3 Core");
        }
        const auto backends = MyCoreEngine::RegisteredRHIBackends();
        std::string list;
        for (std::size_t i = 0; i < backends.size(); ++i) {
            if (i > 0) list += ", ";
            list += backends[i];
        }
        ImGui::TextDisabled("Registered RHI Backends: %s", list.c_str());
    }

    if (graph && ImGui::CollapsingHeader("Render Graph", ImGuiTreeNodeFlags_DefaultOpen)) {
        const auto& timings = graph->LastTimings();
        ImGui::Text("Passes: %zu | Total Barriers: %zu", timings.size(), graph->TotalBarriers());
        if (ImGui::BeginTable("##rg_passes", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("Pass");
            ImGui::TableSetupColumn("Status");
            ImGui::TableSetupColumn("CPU ms");
            ImGui::TableSetupColumn("Barriers");
            ImGui::TableHeadersRow();
            for (const auto& t : timings) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::TextUnformatted(t.passName.c_str());
                ImGui::TableNextColumn(); ImGui::TextUnformatted(t.culled ? "Culled" : "Active");
                ImGui::TableNextColumn(); ImGui::Text("%.3f", t.cpuMs);
                ImGui::TableNextColumn(); ImGui::Text("%zu", t.barriers.size());
            }
            ImGui::EndTable();
        }
    }

    ImGui::End();
}
