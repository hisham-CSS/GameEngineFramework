#include "WebGPURHIBackend.h"

#include "../../core/Log.h"

#include <cstring>
#include <unordered_map>
#include <vector>

namespace MyCoreEngine {

    struct WebGPURHIBackend::Impl {
        struct BufferRec {
            std::vector<uint8_t> shadowBytes;
            uint32_t             usageFlags = 0;
        };
        struct TextureRec {
            RHITextureDesc desc{};
        };
        struct ShaderRec {
            ShaderStage          stage = ShaderStage::Vertex;
            std::string          entryPoint;
            std::vector<uint8_t> wgsl;
        };
        struct RenderTargetRec {
            RHITextureHandle color{};
            RHITextureHandle depth{};
        };

        bool            initialized = false;
        RHICapabilities caps{};
        uint64_t        nextId = 1;

        std::unordered_map<uint64_t, BufferRec>       buffers;
        std::unordered_map<uint64_t, TextureRec>      textures;
        std::unordered_map<uint64_t, ShaderRec>       shaders;
        std::unordered_map<uint64_t, RenderTargetRec> renderTargets;
    };

    WebGPURHIBackend::WebGPURHIBackend() : impl_(std::make_unique<Impl>()) {}
    WebGPURHIBackend::~WebGPURHIBackend() { Shutdown(); }

    bool WebGPURHIBackend::Initialize() {
        if (impl_->initialized) return true;

        impl_->caps.api = GraphicsAPI::WebGPU;
#if defined(__EMSCRIPTEN__)
        impl_->caps.deviceName = "Browser WebGPU Adapter";
#elif defined(CSE_WITH_DAWN)
        impl_->caps.deviceName = "Native Dawn WebGPU Adapter";
#else
        impl_->caps.deviceName = "WebGPU Portable Adapter (WGSL)";
#endif
        impl_->caps.maxTextureSize = 8192;
        impl_->caps.vramBudgetMB = 2048;
        impl_->caps.supportsCompute = true;
        impl_->caps.supportsBindless = false;
        impl_->caps.supportsRayQuery = false;
        impl_->caps.supportsRayTracingPipeline = false;
        impl_->caps.supportsMeshShaders = false;
        impl_->caps.supportsTimestamps = true;

        impl_->initialized = true;
        CSE_LOG_INFO("RHI", "WebGPU backend initialized (" + impl_->caps.deviceName + ")");
        return true;
    }

    void WebGPURHIBackend::Shutdown() {
        if (!impl_) return;
        impl_->renderTargets.clear();
        impl_->shaders.clear();
        impl_->textures.clear();
        impl_->buffers.clear();
        impl_->initialized = false;
    }

    bool WebGPURHIBackend::IsInitialized() const { return impl_->initialized; }
    const RHICapabilities& WebGPURHIBackend::Capabilities() const { return impl_->caps; }

    RHIBufferHandle WebGPURHIBackend::CreateBuffer(const RHIBufferDesc& desc) {
        if (!impl_->initialized || desc.sizeBytes == 0) return {};
        Impl::BufferRec rec;
        rec.usageFlags = desc.usageFlags;
        rec.shadowBytes.resize(desc.sizeBytes, 0);
        if (desc.initialData) {
            std::memcpy(rec.shadowBytes.data(), desc.initialData, desc.sizeBytes);
        }
        const uint64_t id = impl_->nextId++;
        impl_->buffers.emplace(id, std::move(rec));
        return RHIBufferHandle{ id };
    }

    void WebGPURHIBackend::DestroyBuffer(RHIBufferHandle handle) {
        impl_->buffers.erase(handle.id);
    }

    bool WebGPURHIBackend::UpdateBuffer(RHIBufferHandle handle,
                                        std::size_t offsetBytes,
                                        const void* data,
                                        std::size_t sizeBytes) {
        auto it = impl_->buffers.find(handle.id);
        if (it == impl_->buffers.end() || !data) return false;
        if (offsetBytes + sizeBytes > it->second.shadowBytes.size()) return false;
        std::memcpy(it->second.shadowBytes.data() + offsetBytes, data, sizeBytes);
        return true;
    }

    RHITextureHandle WebGPURHIBackend::CreateTexture(const RHITextureDesc& desc) {
        if (!impl_->initialized || desc.width == 0 || desc.height == 0) return {};
        const uint64_t id = impl_->nextId++;
        impl_->textures.emplace(id, Impl::TextureRec{ desc });
        return RHITextureHandle{ id };
    }

    void WebGPURHIBackend::DestroyTexture(RHITextureHandle handle) {
        impl_->textures.erase(handle.id);
    }

    RHIShaderHandle WebGPURHIBackend::CreateShader(const RHIShaderDesc& desc) {
        // WebGPU exclusively consumes WGSL shader modules.
        if (!impl_->initialized || desc.bytecode.empty() || desc.format != ShaderBytecodeFormat::WGSL) {
            return {};
        }
        const uint64_t id = impl_->nextId++;
        impl_->shaders.emplace(id, Impl::ShaderRec{ desc.stage, desc.entryPoint, desc.bytecode });
        return RHIShaderHandle{ id };
    }

    void WebGPURHIBackend::DestroyShader(RHIShaderHandle handle) {
        impl_->shaders.erase(handle.id);
    }

    RHIRenderTargetHandle WebGPURHIBackend::CreateRenderTarget(const RHIRenderTargetDesc& desc) {
        if (!impl_->initialized || desc.width == 0 || desc.height == 0) return {};
        RHITextureDesc colorDesc;
        colorDesc.width = desc.width;
        colorDesc.height = desc.height;
        colorDesc.format = desc.colorFormat;
        colorDesc.renderTarget = true;
        colorDesc.debugName = desc.debugName + "_color";
        const RHITextureHandle colorTex = CreateTexture(colorDesc);

        RHITextureHandle depthTex{};
        if (desc.withDepth) {
            RHITextureDesc depthDesc;
            depthDesc.width = desc.width;
            depthDesc.height = desc.height;
            depthDesc.format = desc.depthFormat;
            depthDesc.renderTarget = true;
            depthDesc.debugName = desc.debugName + "_depth";
            depthTex = CreateTexture(depthDesc);
        }

        const uint64_t id = impl_->nextId++;
        impl_->renderTargets.emplace(id, Impl::RenderTargetRec{ colorTex, depthTex });
        return RHIRenderTargetHandle{ id };
    }

    void WebGPURHIBackend::DestroyRenderTarget(RHIRenderTargetHandle handle) {
        auto it = impl_->renderTargets.find(handle.id);
        if (it == impl_->renderTargets.end()) return;
        const RHITextureHandle c = it->second.color;
        const RHITextureHandle d = it->second.depth;
        impl_->renderTargets.erase(it);
        if (c.IsValid()) DestroyTexture(c);
        if (d.IsValid()) DestroyTexture(d);
    }

    RHITextureHandle WebGPURHIBackend::GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const {
        auto it = impl_->renderTargets.find(rt.id);
        return (it != impl_->renderTargets.end()) ? it->second.color : RHITextureHandle{};
    }

    RHITextureHandle WebGPURHIBackend::GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const {
        auto it = impl_->renderTargets.find(rt.id);
        return (it != impl_->renderTargets.end()) ? it->second.depth : RHITextureHandle{};
    }

    std::size_t WebGPURHIBackend::LiveResourceCount() const {
        return impl_->buffers.size() + impl_->textures.size() +
               impl_->shaders.size() + impl_->renderTargets.size();
    }

} // namespace MyCoreEngine
