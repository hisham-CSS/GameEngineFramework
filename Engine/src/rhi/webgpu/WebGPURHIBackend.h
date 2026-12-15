#pragma once
// WebGPU RHI backend seam (ADR-024 Phase 3.3 / Web-WASM32 target).
//
// Targets WebGPU (WGSL shaders, compute pipelines, RGBA16F/DEPTH24 RTs) for
// Emscripten browser exports and native Dawn/wgpu-native hosts. Keeps all
// WebGPU C headers strictly inside the .cpp translation unit.

#include "../IRHIBackend.h"

#include <memory>

namespace MyCoreEngine {

    class WebGPURHIBackend final : public IRHIBackend {
    public:
        WebGPURHIBackend();
        ~WebGPURHIBackend() override;

        const char* Name() const override { return "WebGPU"; }
        GraphicsAPI API() const override { return GraphicsAPI::WebGPU; }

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

        std::size_t LiveResourceCount() const override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
