#pragma once
// Real-time Vulkan 1.3 Hardware Ray-Traced PBR + HDR IBL + Temporal Denoiser (ADR-024).
//
// Consumes an existing IRHIBackend ("Vulkan") + Slang compute shaders:
//   Pass 1 (rt_scene_v2.slang):         Hardware BLAS/TLAS + VK_KHR_ray_query PBR,
//                                       normal/ORM atlases, HDR equirectangular IBL,
//                                       soft sun shadows, RTAO, glossy reflections.
//   Pass 2 (rt_temporal_denoise.slang): Analytic temporal reprojection, disocclusion
//                                       rejection, variance clamping, edge-aware
//                                       bilateral filter, ACES filmic tone map.
// Supports zero-readback Win32 shared VRAM interop (RenderSceneToGpu +
// GetOutputSharedHandle) as well as CPU RGBA8 readback (RenderScene).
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
        bool      orthographic = false;
        float     orthoHalfHeight = 10.0f;
        bool      enableReflections = true;
        bool      enableRtao = true;
        bool      enableSoftShadows = true;
        bool      enableTemporalDenoise = true;
        bool      enableSpatialDenoise = true;
        float     exposure = 1.0f;
    };

    class ENGINE_API VulkanRayTracingRenderer {
    public:
        VulkanRayTracingRenderer();
        ~VulkanRayTracingRenderer();

        VulkanRayTracingRenderer(const VulkanRayTracingRenderer&) = delete;
        VulkanRayTracingRenderer& operator=(const VulkanRayTracingRenderer&) = delete;

        // Initializes RT + temporal denoiser shaders & shared primitive BLAS on a
        // Vulkan IRHIBackend supporting RayQuery. Caller retains ownership of `rhi`.
        bool Initialize(IRHIBackend* rhi,
                        const std::string& shaderPath = "Exported/Shaders/rt_scene_v2.slang",
                        const std::string& denoiseShaderPath = "Exported/Shaders/rt_temporal_denoise.slang");
        void Shutdown();
        bool IsInitialized() const;

        // Zero-readback GPU render path: renders Pass 1 + Pass 2 directly into
        // the Vulkan output texture (exportable to OpenGL via GetOutputSharedHandle).
        bool RenderSceneToGpu(Scene& scene,
                              const RTCameraParams& camera,
                              uint32_t width,
                              uint32_t height,
                              float timeSeconds);

        // Renders the ECS scene at `width x height` and reads back RGBA8 pixels
        // (top-down row order, width * height * 4 bytes).
        bool RenderScene(Scene& scene,
                         const RTCameraParams& camera,
                         uint32_t width,
                         uint32_t height,
                         float timeSeconds,
                         std::vector<uint8_t>& outRGBA);

        // Exports the Win32 shared memory handle of the final RGBA8 output texture
        // for zero-copy OpenGL GL_EXT_memory_object_win32 display.
        bool     GetOutputSharedHandle(uint64_t& outHandle,
                                       uint64_t& outAllocBytes,
                                       uint32_t& outW,
                                       uint32_t& outH) const;
        RHITextureHandle OutputTexture() const;
        uint64_t OutputTextureVersion() const;

        // Resets temporal accumulation history (e.g. after camera cut or scene swap).
        void ResetTemporalHistory();

        // Diagnostic stats from the most recent render call.
        uint32_t LastInstanceCount() const;
        uint32_t LastActiveLightCount() const;
        uint32_t BindlessTextureCount() const;
        uint32_t SkinnedEntityCount() const;
        float    LastGpuMs() const;
        bool     HasHdrEnvironment() const;
        const std::string& LastError() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
