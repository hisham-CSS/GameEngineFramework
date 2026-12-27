#pragma once
// The Render Hardware Interface (RHI) seam: OpenGL, NVRHI (Vulkan 1.3 + DX12 +
// Hardware Ray Tracing), WebGPU, and Null all implement this contract.

#include "../core/Core.h"
#include "RHITypes.h"

#include <cstddef>
#include <cstdint>

namespace MyCoreEngine {

    class ENGINE_API IRHIBackend {
    public:
        virtual ~IRHIBackend() = default;

        virtual const char* Name() const = 0;
        virtual GraphicsAPI API() const = 0;

        virtual bool Initialize() = 0;
        virtual void Shutdown() = 0;
        virtual bool IsInitialized() const = 0;

        virtual const RHICapabilities& Capabilities() const = 0;

        // ---- Buffers ----
        virtual RHIBufferHandle CreateBuffer(const RHIBufferDesc& desc) = 0;
        virtual void            DestroyBuffer(RHIBufferHandle handle) = 0;
        virtual bool            UpdateBuffer(RHIBufferHandle handle,
                                             std::size_t offsetBytes,
                                             const void* data,
                                             std::size_t sizeBytes) = 0;

        // ---- Textures ----
        virtual RHITextureHandle CreateTexture(const RHITextureDesc& desc) = 0;
        virtual void             DestroyTexture(RHITextureHandle handle) = 0;

        // ---- Shaders ----
        virtual RHIShaderHandle CreateShader(const RHIShaderDesc& desc) = 0;
        virtual void            DestroyShader(RHIShaderHandle handle) = 0;

        // ---- Render Targets ----
        virtual RHIRenderTargetHandle CreateRenderTarget(const RHIRenderTargetDesc& desc) = 0;
        virtual void                  DestroyRenderTarget(RHIRenderTargetHandle handle) = 0;
        virtual RHITextureHandle      GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const = 0;
        virtual RHITextureHandle      GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const = 0;

        // ---- Hardware Ray Tracing (optional capability) ----
        virtual RHIAccelStructHandle CreateAccelerationStructure(const RHIAccelStructDesc&) {
            return {};
        }
        virtual void DestroyAccelerationStructure(RHIAccelStructHandle) {}

        virtual bool BuildBottomLevelAS(RHIAccelStructHandle /*blas*/,
                                        RHIBufferHandle /*vertexBuffer*/,
                                        uint32_t /*vertexCount*/,
                                        uint32_t /*vertexStrideBytes*/,
                                        RHIBufferHandle /*indexBuffer*/ = {},
                                        uint32_t /*indexCount*/ = 0,
                                        bool /*performUpdate*/ = false) {
            return false;
        }
        virtual bool BuildTopLevelAS(RHIAccelStructHandle /*tlas*/,
                                     const std::vector<RHIRayTracingInstance>& /*instances*/) {
            return false;
        }
        virtual bool DispatchRayQueryCompute(const RHIRayQueryDispatchDesc& /*desc*/) {
            return false;
        }
        virtual bool DispatchCompute(const RHIComputeDispatchDesc& /*desc*/) {
            return false;
        }
        // Composites batched 2D UI / game-mode quads directly onto `desc.targetTexture`
        // using hardware alpha blending and top-left scissor rects (preserving existing
        // pixels unless `desc.clearTarget` is true).
        virtual bool Execute2DOverlayPass(const RHI2DOverlayPassDesc& /*desc*/) {
            return false;
        }
        virtual bool ReadbackTextureRGBA8(RHITextureHandle /*tex*/,
                                          uint32_t /*width*/,
                                          uint32_t /*height*/,
                                          std::vector<uint8_t>& /*outRGBA*/) {
            return false;
        }
        // Exports a platform shared memory handle (Win32 HANDLE on Windows) for
        // a texture created with RHITextureDesc::exportSharedHandle = true.
        // Caller owns the returned OS handle.
        virtual bool ExportTextureSharedHandle(RHITextureHandle /*tex*/,
                                               uint64_t& /*outHandle*/,
                                               uint64_t& /*outAllocationBytes*/) const {
            return false;
        }
        virtual void WaitIdle() {}
        virtual bool IsDeviceLost() const { return false; }

        // ---- Bindless Texture Descriptor Table (set=1, binding=0 in SPIR-V) ----
        // Registers a Texture2D in the global bindless array and returns its slot index
        // (UINT32_MAX when bindless is unavailable or table is full).
        virtual uint32_t RegisterBindlessTexture(RHITextureHandle /*tex*/) { return UINT32_MAX; }
        virtual void     UnregisterBindlessTexture(uint32_t /*slot*/) {}

        // ---- Native OS Window Swapchain & Direct Presentation (VK_KHR_swapchain) ----
        virtual bool CreateSwapchain(void* /*glfwWindow*/,
                                     uint32_t /*width*/,
                                     uint32_t /*height*/,
                                     bool /*vsync*/) { return false; }
        virtual bool ResizeSwapchain(uint32_t /*width*/,
                                     uint32_t /*height*/,
                                     bool /*vsync*/) { return false; }
        virtual void DestroySwapchain() {}
        virtual bool HasSwapchain() const { return false; }
        virtual bool PresentTextureToSwapchain(RHITextureHandle /*srcTexture*/) { return false; }
        virtual bool BeginSwapchainFrame(void*& /*outCmdBuf*/,
                                         void*& /*outFramebuffer*/,
                                         uint32_t& /*outWidth*/,
                                         uint32_t& /*outHeight*/) { return false; }
        virtual bool EndSwapchainFrame() { return false; }
        virtual bool GetNativeVulkanInfo(RHIVulkanNativeInfo& /*outInfo*/) const { return false; }
        virtual void* GetNativeVulkanImageView(RHITextureHandle /*tex*/) const { return nullptr; }

        // ---- Frame & Diagnostics ----
        virtual void   BeginFrame() {}
        virtual void   EndFrame() {}
        virtual float  LastGpuFrameMs() const { return 0.0f; }
        virtual std::size_t LiveResourceCount() const = 0;

        // Optional escape hatch for interop (e.g. ImGui texture display) while
        // keeping backend types out of headers. Returns 0 when unavailable.
        virtual uint64_t NativeTextureHandle(RHITextureHandle) const { return 0; }
    };

} // namespace MyCoreEngine
