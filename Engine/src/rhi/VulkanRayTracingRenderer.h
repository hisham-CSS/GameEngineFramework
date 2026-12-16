#pragma once
// Real-time Vulkan 1.3 Hardware Ray-Traced Scene Renderer (ADR-024 Phase 3.2).
//
// Consumes an existing IRHIBackend ("Vulkan") + Slang rt_scene_v2.slang shader
// and renders any ECS Scene (ModelComponents + Transforms + Sun Light) from any
// 3D Camera into an RGBA8 framebuffer using hardware BLAS/TLAS + VK_KHR_ray_query.
// Zero Vulkan/NVRHI headers leak here.

#include "../core/Core.h"
#include "IRHIBackend.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace MyCoreEngine {

    class Scene;

    struct ENGINE_API RTCameraParams {
        glm::vec3 position{ 0.0f, 3.0f, -6.0f };
        glm::vec3 forward{ 0.0f, -0.3f, 1.0f };
        glm::vec3 right{ 1.0f, 0.0f, 0.0f };
        glm::vec3 up{ 0.0f, 1.0f, 0.0f };
        float     fovDeg = 60.0f;
        bool      enableReflections = true;
    };

    class ENGINE_API VulkanRayTracingRenderer {
    public:
        VulkanRayTracingRenderer();
        ~VulkanRayTracingRenderer();

        VulkanRayTracingRenderer(const VulkanRayTracingRenderer&) = delete;
        VulkanRayTracingRenderer& operator=(const VulkanRayTracingRenderer&) = delete;

        // Initializes shader + shared primitive BLASes on a Vulkan IRHIBackend
        // that supports RayQuery. Caller retains ownership of `rhi`.
        bool Initialize(IRHIBackend* rhi,
                        const std::string& shaderPath = "Exported/Shaders/rt_scene_v2.slang");
        void Shutdown();
        bool IsInitialized() const;

        // Renders the ECS scene at `width x height` and reads back RGBA8 pixels
        // (top-down row order, width * height * 4 bytes).
        bool RenderScene(Scene& scene,
                         const RTCameraParams& camera,
                         uint32_t width,
                         uint32_t height,
                         float timeSeconds,
                         std::vector<uint8_t>& outRGBA);

        // Diagnostic stats from the most recent RenderScene call.
        uint32_t LastInstanceCount() const;
        float    LastGpuMs() const;
        const std::string& LastError() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
