#pragma once
// OpenGL 3.3 Core RHI backend behind IRHIBackend.
//
// Zero GL headers leak out of this header: all GL object ids live inside the
// .cpp's pimpl state, mirroring how Jolt/PhysX/Miniaudio isolate their SDKs.

#include "../IRHIBackend.h"

#include <memory>

namespace MyCoreEngine {

    class OpenGLRHIBackend final : public IRHIBackend {
    public:
        OpenGLRHIBackend();
        ~OpenGLRHIBackend() override;

        const char* Name() const override { return "OpenGL"; }
        GraphicsAPI API() const override { return GraphicsAPI::OpenGL; }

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
        uint64_t    NativeTextureHandle(RHITextureHandle handle) const override;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
