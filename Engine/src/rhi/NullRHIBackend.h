#pragma once
// Headless, zero-dependency Null RHI backend. Always registered so CI tests
// and AssetCooker can exercise RenderGraph and resource lifetimes without a GPU.

#include "IRHIBackend.h"

#include <unordered_set>

namespace MyCoreEngine {

    class NullRHIBackend final : public IRHIBackend {
    public:
        const char* Name() const override { return "Null"; }
        GraphicsAPI API() const override { return GraphicsAPI::Null; }

        bool Initialize() override {
            caps_.api = GraphicsAPI::Null;
            caps_.deviceName = "Cat Splat Null RHI";
            caps_.maxTextureSize = 8192;
            caps_.supportsCompute = false;
            caps_.supportsRayQuery = false;
            initialized_ = true;
            return true;
        }

        void Shutdown() override {
            buffers_.clear();
            textures_.clear();
            shaders_.clear();
            renderTargets_.clear();
            initialized_ = false;
        }

        bool IsInitialized() const override { return initialized_; }
        const RHICapabilities& Capabilities() const override { return caps_; }

        RHIBufferHandle CreateBuffer(const RHIBufferDesc& desc) override {
            if (!initialized_ || desc.sizeBytes == 0) return {};
            const uint64_t id = nextId_++;
            buffers_.insert(id);
            return RHIBufferHandle{ id };
        }
        void DestroyBuffer(RHIBufferHandle h) override { buffers_.erase(h.id); }
        bool UpdateBuffer(RHIBufferHandle h, std::size_t, const void*, std::size_t) override {
            return buffers_.count(h.id) != 0;
        }

        RHITextureHandle CreateTexture(const RHITextureDesc& desc) override {
            if (!initialized_ || desc.width == 0 || desc.height == 0) return {};
            const uint64_t id = nextId_++;
            textures_.insert(id);
            return RHITextureHandle{ id };
        }
        void DestroyTexture(RHITextureHandle h) override { textures_.erase(h.id); }

        RHIShaderHandle CreateShader(const RHIShaderDesc& desc) override {
            if (!initialized_ || desc.bytecode.empty()) return {};
            const uint64_t id = nextId_++;
            shaders_.insert(id);
            return RHIShaderHandle{ id };
        }
        void DestroyShader(RHIShaderHandle h) override { shaders_.erase(h.id); }

        RHIRenderTargetHandle CreateRenderTarget(const RHIRenderTargetDesc& desc) override {
            if (!initialized_ || desc.width == 0 || desc.height == 0) return {};
            const uint64_t id = nextId_++;
            renderTargets_.insert(id);
            return RHIRenderTargetHandle{ id };
        }
        void DestroyRenderTarget(RHIRenderTargetHandle h) override { renderTargets_.erase(h.id); }
        RHITextureHandle GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const override {
            return renderTargets_.count(rt.id) ? RHITextureHandle{ rt.id * 10u + 1u } : RHITextureHandle{};
        }
        RHITextureHandle GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const override {
            return renderTargets_.count(rt.id) ? RHITextureHandle{ rt.id * 10u + 2u } : RHITextureHandle{};
        }

        std::size_t LiveResourceCount() const override {
            return buffers_.size() + textures_.size() + shaders_.size() + renderTargets_.size();
        }

    private:
        bool initialized_ = false;
        RHICapabilities caps_{};
        uint64_t nextId_ = 1;
        std::unordered_set<uint64_t> buffers_;
        std::unordered_set<uint64_t> textures_;
        std::unordered_set<uint64_t> shaders_;
        std::unordered_set<uint64_t> renderTargets_;
    };

} // namespace MyCoreEngine
