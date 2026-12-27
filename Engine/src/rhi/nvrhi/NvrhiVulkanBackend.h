#pragma once
// NVIDIA NVRHI Vulkan 1.3 + Hardware Ray Tracing backend behind IRHIBackend.
//
// Zero Vulkan or NVRHI headers appear here — all SDK types live inside the
// isolated static library EngineRHINvrhi (.cpp pimpl).

#include "../IRHIBackend.h"

#include <memory>

namespace MyCoreEngine {

    class NvrhiVulkanBackend final : public IRHIBackend {
    public:
        NvrhiVulkanBackend();
        ~NvrhiVulkanBackend() override;

        const char* Name() const override { return "Vulkan"; }
        GraphicsAPI API() const override { return GraphicsAPI::Vulkan; }

        bool Initialize() override;
        void Shutdown() override;
        bool IsInitialized() const override;

        const RHICapabilities& Capabilities() const override;

        RHIBufferHandle CreateBuffer(const RHIBufferDesc& desc) override;
        void            DestroyBuffer(RHIBufferHandle handle) override;
        bool            UpdateBuffer(RHIBufferHandle handle,
                                     std::size_t offsetBytes,
                                     const void* data,
                                     std::size_t sizeBytes) override;

        RHITextureHandle CreateTexture(const RHITextureDesc& desc) override;
        void             DestroyTexture(RHITextureHandle handle) override;

        RHIShaderHandle CreateShader(const RHIShaderDesc& desc) override;
        void            DestroyShader(RHIShaderHandle handle) override;

        RHIRenderTargetHandle CreateRenderTarget(const RHIRenderTargetDesc& desc) override;
        void                  DestroyRenderTarget(RHIRenderTargetHandle handle) override;
        RHITextureHandle      GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const override;
        RHITextureHandle      GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const override;

        RHIAccelStructHandle CreateAccelerationStructure(const RHIAccelStructDesc& desc) override;
        void                 DestroyAccelerationStructure(RHIAccelStructHandle handle) override;

        bool BuildBottomLevelAS(RHIAccelStructHandle blas,
                                RHIBufferHandle vertexBuffer,
                                uint32_t vertexCount,
                                uint32_t vertexStrideBytes,
                                RHIBufferHandle indexBuffer = {},
                                uint32_t indexCount = 0,
                                bool performUpdate = false) override;
        bool BuildTopLevelAS(RHIAccelStructHandle tlas,
                             const std::vector<RHIRayTracingInstance>& instances) override;
        bool DispatchRayQueryCompute(const RHIRayQueryDispatchDesc& desc) override;
        bool DispatchCompute(const RHIComputeDispatchDesc& desc) override;
        bool Execute2DOverlayPass(const RHI2DOverlayPassDesc& desc) override;
        bool ReadbackTextureRGBA8(RHITextureHandle tex,
                                  uint32_t width,
                                  uint32_t height,
                                  std::vector<uint8_t>& outRGBA) override;
        bool ExportTextureSharedHandle(RHITextureHandle tex,
                                       uint64_t& outHandle,
                                       uint64_t& outAllocationBytes) const override;
        void WaitIdle() override;
        bool IsDeviceLost() const override;

        uint32_t RegisterBindlessTexture(RHITextureHandle tex) override;
        void     UnregisterBindlessTexture(uint32_t slot) override;

        bool  CreateSwapchain(void* glfwWindow, uint32_t width, uint32_t height, bool vsync) override;
        bool  ResizeSwapchain(uint32_t width, uint32_t height, bool vsync) override;
        void  DestroySwapchain() override;
        bool  HasSwapchain() const override;
        bool  PresentTextureToSwapchain(RHITextureHandle srcTexture) override;
        bool  BeginSwapchainFrame(void*& outCmdBuf,
                                  void*& outFramebuffer,
                                  uint32_t& outWidth,
                                  uint32_t& outHeight) override;
        bool  EndSwapchainFrame() override;
        bool  GetNativeVulkanInfo(RHIVulkanNativeInfo& outInfo) const override;
        void* GetNativeVulkanImageView(RHITextureHandle tex) const override;

        void        EndFrame() override;
        float       LastGpuFrameMs() const override;
        std::size_t LiveResourceCount() const override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
