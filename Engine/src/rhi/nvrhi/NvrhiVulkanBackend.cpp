#include "NvrhiVulkanBackend.h"

#include "../../core/Log.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>
#include <nvrhi/vulkan.h>

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Single dynamic Vulkan-HPP dispatch table storage for static NVRHI.
VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

namespace MyCoreEngine {

    namespace {
        class NvrhiMessageBridge final : public nvrhi::IMessageCallback {
        public:
            void message(nvrhi::MessageSeverity severity, const char* messageText) override {
                if (!messageText) return;
                LogLevel lvl = LogLevel::Info;
                switch (severity) {
                case nvrhi::MessageSeverity::Info:    lvl = LogLevel::Info;  break;
                case nvrhi::MessageSeverity::Warning: lvl = LogLevel::Warn;  break;
                case nvrhi::MessageSeverity::Error:   lvl = LogLevel::Error; break;
                case nvrhi::MessageSeverity::Fatal:   lvl = LogLevel::Fatal; break;
                }
                LogSystem::Instance().Log(lvl, "NVRHI", messageText);
            }
        };

        nvrhi::Format toNvrhiFormat(TextureFormat f) {
            switch (f) {
            case TextureFormat::RGBA8_UNORM: return nvrhi::Format::RGBA8_UNORM;
            case TextureFormat::RGBA8_SRGB:  return nvrhi::Format::SRGBA8_UNORM;
            case TextureFormat::RGBA16F:     return nvrhi::Format::RGBA16_FLOAT;
            case TextureFormat::RGBA32F:     return nvrhi::Format::RGBA32_FLOAT;
            case TextureFormat::R8_UNORM:    return nvrhi::Format::R8_UNORM;
            case TextureFormat::DEPTH24:     return nvrhi::Format::D24S8;
            case TextureFormat::DEPTH32F:    return nvrhi::Format::D32;
            case TextureFormat::BC7_UNORM:   return nvrhi::Format::BC7_UNORM;
            case TextureFormat::BC7_SRGB:    return nvrhi::Format::BC7_UNORM_SRGB;
            case TextureFormat::BC5_UNORM:   return nvrhi::Format::BC5_UNORM;
            }
            return nvrhi::Format::RGBA8_UNORM;
        }

        nvrhi::ShaderType toNvrhiStage(ShaderStage s) {
            switch (s) {
            case ShaderStage::Vertex:     return nvrhi::ShaderType::Vertex;
            case ShaderStage::Fragment:   return nvrhi::ShaderType::Pixel;
            case ShaderStage::Compute:    return nvrhi::ShaderType::Compute;
            case ShaderStage::RayGen:     return nvrhi::ShaderType::RayGeneration;
            case ShaderStage::ClosestHit: return nvrhi::ShaderType::ClosestHit;
            case ShaderStage::Miss:       return nvrhi::ShaderType::Miss;
            case ShaderStage::AnyHit:     return nvrhi::ShaderType::AnyHit;
            }
            return nvrhi::ShaderType::Vertex;
        }
    } // namespace

    struct NvrhiVulkanBackend::Impl {
        struct RenderTargetRec {
            nvrhi::FramebufferHandle fb;
            RHITextureHandle         colorTex{};
            RHITextureHandle         depthTex{};
        };

        bool                         initialized = false;
        RHICapabilities              caps{};
        NvrhiMessageBridge           msgCallback{};
        VkInstance                   vkInstance = VK_NULL_HANDLE;
        VkPhysicalDevice             vkPhysDev  = VK_NULL_HANDLE;
        VkDevice                     vkDevice   = VK_NULL_HANDLE;
        VkQueue                      vkGraphicsQueue = VK_NULL_HANDLE;
        uint32_t                     graphicsQueueFamily = 0;

        nvrhi::vulkan::DeviceHandle  nvrhiDevice;
        nvrhi::CommandListHandle     uploadCmd;

        uint64_t nextId = 1;
        std::unordered_map<uint64_t, nvrhi::BufferHandle>         buffers;
        std::unordered_map<uint64_t, nvrhi::TextureHandle>        textures;
        std::unordered_map<uint64_t, nvrhi::ShaderHandle>         shaders;
        std::unordered_map<uint64_t, RenderTargetRec>             renderTargets;
        std::unordered_map<uint64_t, nvrhi::rt::AccelStructHandle> accelStructs;
    };

    NvrhiVulkanBackend::NvrhiVulkanBackend() : impl_(std::make_unique<Impl>()) {}
    NvrhiVulkanBackend::~NvrhiVulkanBackend() { Shutdown(); }

    bool NvrhiVulkanBackend::Initialize() {
        if (impl_->initialized) return true;

        VULKAN_HPP_DEFAULT_DISPATCHER.init(vkGetInstanceProcAddr);

        VkApplicationInfo appInfo{};
        appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName = "Cat Splat Engine";
        appInfo.applicationVersion = VK_MAKE_VERSION(2, 0, 0);
        appInfo.pEngineName = "Cat Splat Engine";
        appInfo.engineVersion = VK_MAKE_VERSION(2, 0, 0);
        appInfo.apiVersion = VK_API_VERSION_1_3;

        VkInstanceCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &appInfo;

        if (vkCreateInstance(&ici, nullptr, &impl_->vkInstance) != VK_SUCCESS) {
            CSE_LOG_ERROR("RHI", "Vulkan: vkCreateInstance failed");
            return false;
        }
        VULKAN_HPP_DEFAULT_DISPATCHER.init(vk::Instance(impl_->vkInstance));

        uint32_t devCount = 0;
        vkEnumeratePhysicalDevices(impl_->vkInstance, &devCount, nullptr);
        if (devCount == 0) {
            CSE_LOG_ERROR("RHI", "Vulkan: no physical GPU devices found");
            Shutdown();
            return false;
        }
        std::vector<VkPhysicalDevice> physDevs(devCount);
        vkEnumeratePhysicalDevices(impl_->vkInstance, &devCount, physDevs.data());

        // Prefer discrete GPU (e.g. RTX 3050) over integrated graphics.
        VkPhysicalDevice chosen = VK_NULL_HANDLE;
        int bestScore = -1;
        uint32_t chosenQueueFamily = 0;

        for (VkPhysicalDevice pd : physDevs) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(pd, &props);

            uint32_t qCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, nullptr);
            std::vector<VkQueueFamilyProperties> qProps(qCount);
            vkGetPhysicalDeviceQueueFamilyProperties(pd, &qCount, qProps.data());

            int gfxIdx = -1;
            for (uint32_t i = 0; i < qCount; ++i) {
                if ((qProps[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                    (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) {
                    gfxIdx = static_cast<int>(i);
                    break;
                }
            }
            if (gfxIdx < 0) continue;

            int score = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) ? 1000 : 100;
            if (props.apiVersion >= VK_API_VERSION_1_3) score += 500;
            if (score > bestScore) {
                bestScore = score;
                chosen = pd;
                chosenQueueFamily = static_cast<uint32_t>(gfxIdx);
            }
        }

        if (chosen == VK_NULL_HANDLE) {
            CSE_LOG_ERROR("RHI", "Vulkan: no GPU with graphics+compute queue found");
            Shutdown();
            return false;
        }
        impl_->vkPhysDev = chosen;
        impl_->graphicsQueueFamily = chosenQueueFamily;

        // Query supported device extensions
        uint32_t extCount = 0;
        vkEnumerateDeviceExtensionProperties(chosen, nullptr, &extCount, nullptr);
        std::vector<VkExtensionProperties> extProps(extCount);
        vkEnumerateDeviceExtensionProperties(chosen, nullptr, &extCount, extProps.data());
        std::unordered_set<std::string> availExts;
        for (const auto& ep : extProps) availExts.insert(ep.extensionName);

        std::vector<const char*> enabledExts;
        auto tryEnableExt = [&](const char* name) {
            if (availExts.count(name)) {
                enabledExts.push_back(name);
                return true;
            }
            return false;
        };

        const bool hasAccelStruct = tryEnableExt(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        const bool hasDeferredOps = tryEnableExt(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        const bool hasRayQuery    = hasAccelStruct && hasDeferredOps &&
                                    tryEnableExt(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        const bool hasRtPipeline  = hasAccelStruct && hasDeferredOps &&
                                    tryEnableExt(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        tryEnableExt(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
        tryEnableExt(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
        tryEnableExt(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);

        // Build Vulkan 1.2 + 1.3 + Ray Tracing feature chain
        VkPhysicalDeviceVulkan12Features vk12{};
        vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        vk12.timelineSemaphore = VK_TRUE;
        vk12.bufferDeviceAddress = VK_TRUE;
        vk12.descriptorIndexing = VK_TRUE;
        vk12.runtimeDescriptorArray = VK_TRUE;
        vk12.descriptorBindingPartiallyBound = VK_TRUE;
        vk12.descriptorBindingVariableDescriptorCount = VK_TRUE;
        vk12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        vk12.scalarBlockLayout = VK_TRUE;

        VkPhysicalDeviceVulkan13Features vk13{};
        vk13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        vk13.synchronization2 = VK_TRUE;
        vk13.dynamicRendering = VK_TRUE;

        VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeat{};
        accelFeat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        accelFeat.accelerationStructure = VK_TRUE;

        VkPhysicalDeviceRayQueryFeaturesKHR rqFeat{};
        rqFeat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        rqFeat.rayQuery = VK_TRUE;

        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtpFeat{};
        rtpFeat.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
        rtpFeat.rayTracingPipeline = VK_TRUE;

        void* pNextChain = &vk12;
        vk12.pNext = &vk13;
        void** tail = &vk13.pNext;
        if (hasAccelStruct && hasDeferredOps) {
            *tail = &accelFeat;
            tail = &accelFeat.pNext;
            if (hasRayQuery) {
                *tail = &rqFeat;
                tail = &rqFeat.pNext;
            }
            if (hasRtPipeline) {
                *tail = &rtpFeat;
                tail = &rtpFeat.pNext;
            }
        }

        float queuePrio = 1.0f;
        VkDeviceQueueCreateInfo qci{};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = chosenQueueFamily;
        qci.queueCount = 1;
        qci.pQueuePriorities = &queuePrio;

        VkPhysicalDeviceFeatures coreFeat{};
        coreFeat.samplerAnisotropy = VK_TRUE;
        coreFeat.depthClamp = VK_TRUE;
        coreFeat.shaderInt64 = VK_TRUE;

        VkDeviceCreateInfo dci{};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.pNext = pNextChain;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.enabledExtensionCount = static_cast<uint32_t>(enabledExts.size());
        dci.ppEnabledExtensionNames = enabledExts.empty() ? nullptr : enabledExts.data();
        dci.pEnabledFeatures = &coreFeat;

        if (vkCreateDevice(chosen, &dci, nullptr, &impl_->vkDevice) != VK_SUCCESS) {
            CSE_LOG_ERROR("RHI", "Vulkan: vkCreateDevice failed");
            Shutdown();
            return false;
        }
        VULKAN_HPP_DEFAULT_DISPATCHER.init(vk::Device(impl_->vkDevice));
        vkGetDeviceQueue(impl_->vkDevice, chosenQueueFamily, 0, &impl_->vkGraphicsQueue);

        // Create NVRHI Vulkan Device
        nvrhi::vulkan::DeviceDesc nd{};
        nd.errorCB = &impl_->msgCallback;
        nd.instance = impl_->vkInstance;
        nd.physicalDevice = impl_->vkPhysDev;
        nd.device = impl_->vkDevice;
        nd.graphicsQueue = impl_->vkGraphicsQueue;
        nd.graphicsQueueIndex = static_cast<int>(chosenQueueFamily);
        nd.deviceExtensions = enabledExts.empty() ? nullptr : enabledExts.data();
        nd.numDeviceExtensions = enabledExts.size();
        nd.bufferDeviceAddressSupported = true;

        impl_->nvrhiDevice = nvrhi::vulkan::createDevice(nd);
        if (!impl_->nvrhiDevice) {
            CSE_LOG_ERROR("RHI", "NVRHI: nvrhi::vulkan::createDevice returned null");
            Shutdown();
            return false;
        }
        impl_->uploadCmd = impl_->nvrhiDevice->createCommandList();

        // Populate real hardware capabilities
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(chosen, &props);
        VkPhysicalDeviceMemoryProperties memProps{};
        vkGetPhysicalDeviceMemoryProperties(chosen, &memProps);
        uint64_t deviceLocalBytes = 0;
        for (uint32_t i = 0; i < memProps.memoryHeapCount; ++i) {
            if (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                deviceLocalBytes += memProps.memoryHeaps[i].size;
            }
        }

        impl_->caps.api = GraphicsAPI::Vulkan;
        impl_->caps.deviceName = props.deviceName;
        impl_->caps.maxTextureSize = props.limits.maxImageDimension2D;
        impl_->caps.vramBudgetMB = static_cast<uint32_t>(deviceLocalBytes / (1024ull * 1024ull));
        impl_->caps.supportsCompute = true;
        impl_->caps.supportsBindless = true;
        impl_->caps.supportsRayQuery = impl_->nvrhiDevice->queryFeatureSupport(nvrhi::Feature::RayQuery);
        impl_->caps.supportsRayTracingPipeline =
            impl_->nvrhiDevice->queryFeatureSupport(nvrhi::Feature::RayTracingPipeline);
        impl_->caps.supportsMeshShaders =
            impl_->nvrhiDevice->queryFeatureSupport(nvrhi::Feature::Meshlets);
        impl_->caps.supportsTimestamps = (props.limits.timestampComputeAndGraphics == VK_TRUE);

        impl_->initialized = true;
        CSE_LOG_INFO("RHI", "Vulkan 1.3 (NVRHI) initialized on " + impl_->caps.deviceName +
                            " (" + std::to_string(impl_->caps.vramBudgetMB) + " MB VRAM, RayQuery=" +
                            (impl_->caps.supportsRayQuery ? "YES" : "NO") + ", RTPipeline=" +
                            (impl_->caps.supportsRayTracingPipeline ? "YES" : "NO") + ")");
        return true;
    }

    void NvrhiVulkanBackend::Shutdown() {
        if (!impl_) return;
        if (impl_->nvrhiDevice) {
            impl_->nvrhiDevice->waitForIdle();
        }
        impl_->accelStructs.clear();
        impl_->renderTargets.clear();
        impl_->shaders.clear();
        impl_->textures.clear();
        impl_->buffers.clear();
        impl_->uploadCmd = nullptr;
        if (impl_->nvrhiDevice) {
            impl_->nvrhiDevice->runGarbageCollection();
            impl_->nvrhiDevice = nullptr;
        }
        if (impl_->vkDevice != VK_NULL_HANDLE) {
            vkDestroyDevice(impl_->vkDevice, nullptr);
            impl_->vkDevice = VK_NULL_HANDLE;
        }
        if (impl_->vkInstance != VK_NULL_HANDLE) {
            vkDestroyInstance(impl_->vkInstance, nullptr);
            impl_->vkInstance = VK_NULL_HANDLE;
        }
        impl_->vkPhysDev = VK_NULL_HANDLE;
        impl_->vkGraphicsQueue = VK_NULL_HANDLE;
        impl_->initialized = false;
    }

    bool NvrhiVulkanBackend::IsInitialized() const { return impl_->initialized; }
    const RHICapabilities& NvrhiVulkanBackend::Capabilities() const { return impl_->caps; }

    RHIBufferHandle NvrhiVulkanBackend::CreateBuffer(const RHIBufferDesc& desc) {
        if (!impl_->initialized || desc.sizeBytes == 0) return {};
        nvrhi::BufferDesc bd;
        bd.byteSize = desc.sizeBytes;
        bd.debugName = desc.debugName;
        bd.isVertexBuffer   = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Vertex)) != 0;
        bd.isIndexBuffer    = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Index)) != 0;
        bd.isConstantBuffer = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Uniform)) != 0;
        bd.canHaveUAVs      = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Storage)) != 0;
        bd.isDrawIndirectArgs = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Indirect)) != 0;
        bd.isAccelStructBuildInput = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::AccelInput)) != 0;
        bd.initialState = nvrhi::ResourceStates::Common;
        bd.keepInitialState = true;
        if (bd.isConstantBuffer) {
            bd.isVolatile = false;
        }

        nvrhi::BufferHandle buf = impl_->nvrhiDevice->createBuffer(bd);
        if (!buf) return {};

        if (desc.initialData && impl_->uploadCmd) {
            impl_->uploadCmd->open();
            impl_->uploadCmd->writeBuffer(buf, desc.initialData, desc.sizeBytes, 0);
            impl_->uploadCmd->close();
            impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
            impl_->nvrhiDevice->waitForIdle();
        }

        const uint64_t id = impl_->nextId++;
        impl_->buffers.emplace(id, std::move(buf));
        return RHIBufferHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyBuffer(RHIBufferHandle handle) {
        impl_->buffers.erase(handle.id);
    }

    bool NvrhiVulkanBackend::UpdateBuffer(RHIBufferHandle handle, std::size_t offsetBytes,
                                          const void* data, std::size_t sizeBytes) {
        auto it = impl_->buffers.find(handle.id);
        if (it == impl_->buffers.end() || !data || !impl_->uploadCmd) return false;
        impl_->uploadCmd->open();
        impl_->uploadCmd->writeBuffer(it->second, data, sizeBytes, offsetBytes);
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        impl_->nvrhiDevice->waitForIdle();
        return true;
    }

    RHITextureHandle NvrhiVulkanBackend::CreateTexture(const RHITextureDesc& desc) {
        if (!impl_->initialized || desc.width == 0 || desc.height == 0) return {};
        nvrhi::TextureDesc td;
        td.width = desc.width;
        td.height = desc.height;
        td.mipLevels = std::max(1u, desc.mipLevels);
        td.arraySize = std::max(1u, desc.arrayLayers);
        td.format = toNvrhiFormat(desc.format);
        td.isRenderTarget = desc.renderTarget;
        td.isUAV = desc.storage;
        td.debugName = desc.debugName;
        td.initialState = desc.renderTarget
            ? ((desc.format == TextureFormat::DEPTH24 || desc.format == TextureFormat::DEPTH32F)
                   ? nvrhi::ResourceStates::DepthWrite
                   : nvrhi::ResourceStates::RenderTarget)
            : nvrhi::ResourceStates::ShaderResource;
        td.keepInitialState = true;
        if (desc.dimension == TextureDimension::TexCube) {
            td.dimension = nvrhi::TextureDimension::TextureCube;
            td.arraySize = 6;
        } else if (desc.dimension == TextureDimension::Tex2DArray) {
            td.dimension = nvrhi::TextureDimension::Texture2DArray;
        } else {
            td.dimension = nvrhi::TextureDimension::Texture2D;
        }

        nvrhi::TextureHandle tex = impl_->nvrhiDevice->createTexture(td);
        if (!tex) return {};

        const uint64_t id = impl_->nextId++;
        impl_->textures.emplace(id, std::move(tex));
        return RHITextureHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyTexture(RHITextureHandle handle) {
        impl_->textures.erase(handle.id);
    }

    RHIShaderHandle NvrhiVulkanBackend::CreateShader(const RHIShaderDesc& desc) {
        if (!impl_->initialized || desc.bytecode.empty() || desc.format != ShaderBytecodeFormat::SPIRV) {
            return {};
        }
        nvrhi::ShaderDesc sd;
        sd.shaderType = toNvrhiStage(desc.stage);
        sd.entryName = desc.entryPoint.empty() ? "main" : desc.entryPoint;
        sd.debugName = desc.debugName;

        nvrhi::ShaderHandle sh = impl_->nvrhiDevice->createShader(
            sd, desc.bytecode.data(), desc.bytecode.size());
        if (!sh) return {};

        const uint64_t id = impl_->nextId++;
        impl_->shaders.emplace(id, std::move(sh));
        return RHIShaderHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyShader(RHIShaderHandle handle) {
        impl_->shaders.erase(handle.id);
    }

    RHIRenderTargetHandle NvrhiVulkanBackend::CreateRenderTarget(const RHIRenderTargetDesc& desc) {
        if (!impl_->initialized || desc.width == 0 || desc.height == 0) return {};

        RHITextureDesc cdesc;
        cdesc.width = desc.width;
        cdesc.height = desc.height;
        cdesc.format = desc.colorFormat;
        cdesc.renderTarget = true;
        cdesc.debugName = desc.debugName + "_color";
        const RHITextureHandle colorTex = CreateTexture(cdesc);
        if (!colorTex.IsValid()) return {};

        RHITextureHandle depthTex{};
        if (desc.withDepth) {
            RHITextureDesc ddesc;
            ddesc.width = desc.width;
            ddesc.height = desc.height;
            ddesc.format = desc.depthFormat;
            ddesc.renderTarget = true;
            ddesc.debugName = desc.debugName + "_depth";
            depthTex = CreateTexture(ddesc);
        }

        nvrhi::FramebufferDesc fbd;
        fbd.addColorAttachment(impl_->textures.at(colorTex.id));
        if (depthTex.IsValid()) {
            fbd.setDepthAttachment(impl_->textures.at(depthTex.id));
        }

        nvrhi::FramebufferHandle fb = impl_->nvrhiDevice->createFramebuffer(fbd);
        if (!fb) {
            DestroyTexture(colorTex);
            if (depthTex.IsValid()) DestroyTexture(depthTex);
            return {};
        }

        const uint64_t id = impl_->nextId++;
        impl_->renderTargets.emplace(id, Impl::RenderTargetRec{ std::move(fb), colorTex, depthTex });
        return RHIRenderTargetHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyRenderTarget(RHIRenderTargetHandle handle) {
        auto it = impl_->renderTargets.find(handle.id);
        if (it == impl_->renderTargets.end()) return;
        const RHITextureHandle colorTex = it->second.colorTex;
        const RHITextureHandle depthTex = it->second.depthTex;
        impl_->renderTargets.erase(it);
        if (colorTex.IsValid()) DestroyTexture(colorTex);
        if (depthTex.IsValid()) DestroyTexture(depthTex);
    }

    RHITextureHandle NvrhiVulkanBackend::GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const {
        auto it = impl_->renderTargets.find(rt.id);
        return (it != impl_->renderTargets.end()) ? it->second.colorTex : RHITextureHandle{};
    }

    RHITextureHandle NvrhiVulkanBackend::GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const {
        auto it = impl_->renderTargets.find(rt.id);
        return (it != impl_->renderTargets.end()) ? it->second.depthTex : RHITextureHandle{};
    }

    RHIAccelStructHandle NvrhiVulkanBackend::CreateAccelerationStructure(const RHIAccelStructDesc& desc) {
        if (!impl_->initialized ||
            !impl_->nvrhiDevice->queryFeatureSupport(nvrhi::Feature::RayTracingAccelStruct)) {
            return {};
        }
        nvrhi::rt::AccelStructDesc ad;
        ad.debugName = desc.debugName;
        if (desc.allowUpdate) {
            ad.buildFlags = nvrhi::rt::AccelStructBuildFlags::AllowUpdate;
        }
        if (desc.type == AccelStructType::TopLevel) {
            ad.isTopLevel = true;
            ad.topLevelMaxInstances = std::max<uint32_t>(1u, desc.maxPrimitivesOrInstances);
        } else {
            ad.isTopLevel = false;
            nvrhi::rt::GeometryDesc geom;
            geom.geometryType = nvrhi::rt::GeometryType::Triangles;
            geom.geometryData.triangles.vertexFormat = nvrhi::Format::RGB32_FLOAT;
            geom.geometryData.triangles.vertexCount = std::max<uint32_t>(3u, desc.maxPrimitivesOrInstances * 3u);
            geom.geometryData.triangles.vertexStride = sizeof(float) * 3u;
            ad.addBottomLevelGeometry(geom);
        }

        nvrhi::rt::AccelStructHandle as = impl_->nvrhiDevice->createAccelStruct(ad);
        if (!as) return {};

        const uint64_t id = impl_->nextId++;
        impl_->accelStructs.emplace(id, std::move(as));
        return RHIAccelStructHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyAccelerationStructure(RHIAccelStructHandle handle) {
        impl_->accelStructs.erase(handle.id);
    }

    void NvrhiVulkanBackend::EndFrame() {
        if (impl_->nvrhiDevice) {
            impl_->nvrhiDevice->runGarbageCollection();
        }
    }

    std::size_t NvrhiVulkanBackend::LiveResourceCount() const {
        return impl_->buffers.size() + impl_->textures.size() +
               impl_->shaders.size() + impl_->renderTargets.size() +
               impl_->accelStructs.size();
    }

} // namespace MyCoreEngine
