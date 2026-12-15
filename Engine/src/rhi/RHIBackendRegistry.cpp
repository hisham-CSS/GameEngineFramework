#include "RHIBackendRegistry.h"

#include "NullRHIBackend.h"
#include "opengl/OpenGLRHIBackend.h"
#include "webgpu/WebGPURHIBackend.h"
#ifdef CSE_WITH_NVRHI
#include "nvrhi/NvrhiVulkanBackend.h"
#endif

#include <mutex>
#include <unordered_map>

namespace MyCoreEngine {

    const char* GraphicsAPIName(GraphicsAPI api) {
        switch (api) {
        case GraphicsAPI::Null:   return "Null";
        case GraphicsAPI::OpenGL: return "OpenGL";
        case GraphicsAPI::Vulkan: return "Vulkan";
        case GraphicsAPI::DX12:   return "DX12";
        case GraphicsAPI::WebGPU: return "WebGPU";
        }
        return "Null";
    }

    const char* ResourceStateName(ResourceState state) {
        switch (state) {
        case ResourceState::Undefined:        return "Undefined";
        case ResourceState::RenderTarget:     return "RenderTarget";
        case ResourceState::DepthWrite:       return "DepthWrite";
        case ResourceState::DepthRead:        return "DepthRead";
        case ResourceState::ShaderRead:       return "ShaderRead";
        case ResourceState::UnorderedAccess:  return "UnorderedAccess";
        case ResourceState::CopySrc:          return "CopySrc";
        case ResourceState::CopyDst:          return "CopyDst";
        case ResourceState::Present:          return "Present";
        case ResourceState::AccelStructBuild: return "AccelStructBuild";
        case ResourceState::AccelStructRead:  return "AccelStructRead";
        }
        return "Undefined";
    }

    namespace {
        struct RegistryState {
            std::mutex mutex;
            std::vector<std::string> order;
            std::unordered_map<std::string, RHIBackendFactory> factories;
            bool builtinsRegistered = false;
        };

        RegistryState& state() {
            static RegistryState s;
            return s;
        }
    } // namespace

    void RegisterRHIBackend(const std::string& name, RHIBackendFactory factory) {
        if (name.empty() || !factory) return;
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.factories.find(name) == s.factories.end()) {
            s.order.push_back(name);
        }
        s.factories[name] = std::move(factory);
    }

    std::unique_ptr<IRHIBackend> CreateRHIBackend(const std::string& name) {
        RegisterBuiltinRHIBackends();
        auto& s = state();
        RHIBackendFactory fn;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            auto it = s.factories.find(name);
            if (it == s.factories.end()) return nullptr;
            fn = it->second;
        }
        return fn ? fn() : nullptr;
    }

    std::vector<std::string> RegisteredRHIBackends() {
        RegisterBuiltinRHIBackends();
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        return s.order;
    }

    std::string DefaultRHIBackendName() {
        RegisterBuiltinRHIBackends();
        auto& s = state();
        std::lock_guard<std::mutex> lock(s.mutex);
        if (s.factories.count("Vulkan")) return "Vulkan";
        if (s.factories.count("DX12"))   return "DX12";
        if (s.factories.count("WebGPU")) return "WebGPU";
        if (s.factories.count("OpenGL")) return "OpenGL";
        return "Null";
    }

    void RegisterBuiltinRHIBackends() {
        auto& s = state();
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            if (s.builtinsRegistered) return;
            s.builtinsRegistered = true;
        }
        RegisterRHIBackend("Null", []() { return std::make_unique<NullRHIBackend>(); });
        RegisterRHIBackend("OpenGL", []() { return std::make_unique<OpenGLRHIBackend>(); });
        RegisterRHIBackend("WebGPU", []() { return std::make_unique<WebGPURHIBackend>(); });
#ifdef CSE_WITH_NVRHI
        RegisterRHIBackend("Vulkan", []() { return std::make_unique<NvrhiVulkanBackend>(); });
#endif
    }

} // namespace MyCoreEngine
