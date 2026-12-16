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
#include <chrono>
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

        // Read the actual OpEntryPoint name from a SPIR-V binary (e.g. Slang's
        // direct SPIR-V emitter normalizes single entry points to "main").
        std::string extractSpirvEntryPoint(const std::vector<uint8_t>& bytes,
                                           const std::string& fallback) {
            if (bytes.size() < 20 || (bytes.size() % 4) != 0) return fallback;
            const auto* words = reinterpret_cast<const uint32_t*>(bytes.data());
            const size_t wordCount = bytes.size() / 4;
            if (words[0] != 0x07230203u) return fallback;
            size_t i = 5; // skip 5-word SPIR-V header
            while (i < wordCount) {
                const uint32_t insn = words[i];
                const uint16_t op   = static_cast<uint16_t>(insn & 0xFFFFu);
                const uint16_t len  = static_cast<uint16_t>(insn >> 16);
                if (len == 0 || i + len > wordCount) break;
                if (op == 15u && len >= 4) { // OpEntryPoint: [hdr, execModel, id, name...]
                    const char* namePtr = reinterpret_cast<const char*>(&words[i + 3]);
                    const size_t maxBytes = (len - 3) * 4;
                    size_t n = 0;
                    while (n < maxBytes && namePtr[n] != '\0') ++n;
                    if (n > 0) return std::string(namePtr, n);
                }
                i += len;
            }
            return fallback;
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

        struct CachedRayQueryState {
            uint64_t shaderId = 0;
            uint64_t outTexId = 0;
            uint64_t tlasId = 0;
            uint64_t uboId = 0;
            uint64_t sb0Id = 0;
            uint64_t sb1Id = 0;
            uint64_t sb2Id = 0;
            uint64_t srvTex0Id = 0;
            nvrhi::BindingLayoutHandle   layout;
            nvrhi::ComputePipelineHandle pso;
            nvrhi::BindingSetHandle      bindingSet;

            bool matches(const RHIRayQueryDispatchDesc& d) const {
                return pso && bindingSet &&
                       shaderId  == d.computeShader.id &&
                       outTexId  == d.outputTexture.id &&
                       tlasId    == d.tlas.id &&
                       uboId     == d.uniformBuffer.id &&
                       sb0Id     == d.storageBuffer0.id &&
                       sb1Id     == d.storageBuffer1.id &&
                       sb2Id     == d.storageBuffer2.id &&
                       srvTex0Id == d.sampledTexture0.id;
            }
            void reset() {
                bindingSet = nullptr;
                pso = nullptr;
                layout = nullptr;
                shaderId = outTexId = tlasId = uboId = sb0Id = sb1Id = sb2Id = srvTex0Id = 0;
            }
        };

        nvrhi::vulkan::DeviceHandle  nvrhiDevice;
        nvrhi::CommandListHandle     uploadCmd;
        nvrhi::SamplerHandle         linearSampler;
        CachedRayQueryState          rqCache;
        nvrhi::StagingTextureHandle  readbackStaging;
        uint32_t                     readbackW = 0;
        uint32_t                     readbackH = 0;
        float                        lastGpuFrameMs = 0.0f;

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
        {
            nvrhi::SamplerDesc sampDesc;
            sampDesc.setAllAddressModes(nvrhi::SamplerAddressMode::ClampToEdge);
            sampDesc.setAllFilters(true);
            impl_->linearSampler = impl_->nvrhiDevice->createSampler(sampDesc);
        }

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
        impl_->rqCache.reset();
        impl_->readbackStaging = nullptr;
        impl_->readbackW = 0;
        impl_->readbackH = 0;
        impl_->accelStructs.clear();
        impl_->renderTargets.clear();
        impl_->shaders.clear();
        impl_->textures.clear();
        impl_->buffers.clear();
        impl_->linearSampler = nullptr;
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
        bd.structStride = desc.structStride;
        bd.debugName = desc.debugName;
        bd.isVertexBuffer   = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Vertex)) != 0;
        bd.isIndexBuffer    = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Index)) != 0;
        bd.isConstantBuffer = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Uniform)) != 0;
        bd.canHaveUAVs      = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Storage)) != 0;
        bd.canHaveRawViews  = (desc.usageFlags & static_cast<uint32_t>(BufferUsage::Storage)) != 0;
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
        if (handle.id == impl_->rqCache.uboId || handle.id == impl_->rqCache.sb0Id ||
            handle.id == impl_->rqCache.sb1Id || handle.id == impl_->rqCache.sb2Id) {
            impl_->rqCache.reset();
        }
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
            : (desc.storage ? nvrhi::ResourceStates::UnorderedAccess
                            : nvrhi::ResourceStates::ShaderResource);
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

        if (desc.initialData && impl_->uploadCmd) {
            size_t bytesPerPixel = 4;
            switch (desc.format) {
            case TextureFormat::R8_UNORM:    bytesPerPixel = 1;  break;
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:  bytesPerPixel = 4;  break;
            case TextureFormat::RGBA16F:     bytesPerPixel = 8;  break;
            case TextureFormat::RGBA32F:     bytesPerPixel = 16; break;
            default:                         bytesPerPixel = 4;  break;
            }
            impl_->uploadCmd->open();
            impl_->uploadCmd->writeTexture(tex, 0, 0, desc.initialData,
                                           static_cast<size_t>(desc.width) * bytesPerPixel);
            impl_->uploadCmd->close();
            impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
            impl_->nvrhiDevice->waitForIdle();
        }

        const uint64_t id = impl_->nextId++;
        impl_->textures.emplace(id, std::move(tex));
        return RHITextureHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyTexture(RHITextureHandle handle) {
        if (handle.id == impl_->rqCache.outTexId || handle.id == impl_->rqCache.srvTex0Id) {
            impl_->rqCache.reset();
        }
        impl_->textures.erase(handle.id);
    }

    RHIShaderHandle NvrhiVulkanBackend::CreateShader(const RHIShaderDesc& desc) {
        if (!impl_->initialized || desc.bytecode.empty() || desc.format != ShaderBytecodeFormat::SPIRV) {
            return {};
        }
        nvrhi::ShaderDesc sd;
        sd.shaderType = toNvrhiStage(desc.stage);
        sd.entryName = extractSpirvEntryPoint(desc.bytecode,
                                              desc.entryPoint.empty() ? "main" : desc.entryPoint);
        sd.debugName = desc.debugName;

        nvrhi::ShaderHandle sh = impl_->nvrhiDevice->createShader(
            sd, desc.bytecode.data(), desc.bytecode.size());
        if (!sh) return {};

        const uint64_t id = impl_->nextId++;
        impl_->shaders.emplace(id, std::move(sh));
        return RHIShaderHandle{ id };
    }

    void NvrhiVulkanBackend::DestroyShader(RHIShaderHandle handle) {
        if (handle.id == impl_->rqCache.shaderId) {
            impl_->rqCache.reset();
        }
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
        if (handle.id == impl_->rqCache.tlasId) {
            impl_->rqCache.reset();
        }
        impl_->accelStructs.erase(handle.id);
    }

    bool NvrhiVulkanBackend::BuildBottomLevelAS(RHIAccelStructHandle blas,
                                                RHIBufferHandle vertexBuffer,
                                                uint32_t vertexCount,
                                                uint32_t vertexStrideBytes,
                                                RHIBufferHandle indexBuffer,
                                                uint32_t indexCount) {
        if (!impl_->initialized || !impl_->uploadCmd) return false;
        auto asIt = impl_->accelStructs.find(blas.id);
        auto vbIt = impl_->buffers.find(vertexBuffer.id);
        if (asIt == impl_->accelStructs.end() || vbIt == impl_->buffers.end() || vertexCount < 3) {
            return false;
        }

        nvrhi::rt::GeometryDesc geom;
        geom.geometryType = nvrhi::rt::GeometryType::Triangles;
        geom.flags = nvrhi::rt::GeometryFlags::Opaque;
        geom.geometryData.triangles.vertexBuffer = vbIt->second;
        geom.geometryData.triangles.vertexFormat = nvrhi::Format::RGB32_FLOAT;
        geom.geometryData.triangles.vertexCount = vertexCount;
        geom.geometryData.triangles.vertexStride = vertexStrideBytes;

        if (indexBuffer.IsValid() && indexCount > 0) {
            auto ibIt = impl_->buffers.find(indexBuffer.id);
            if (ibIt == impl_->buffers.end()) return false;
            geom.geometryData.triangles.indexBuffer = ibIt->second;
            geom.geometryData.triangles.indexFormat = nvrhi::Format::R32_UINT;
            geom.geometryData.triangles.indexCount = indexCount;
        }

        impl_->uploadCmd->open();
        impl_->uploadCmd->buildBottomLevelAccelStruct(asIt->second, &geom, 1);
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        impl_->nvrhiDevice->waitForIdle();
        return true;
    }

    bool NvrhiVulkanBackend::BuildTopLevelAS(RHIAccelStructHandle tlas,
                                             const std::vector<RHIRayTracingInstance>& instances) {
        if (!impl_->initialized || !impl_->uploadCmd) return false;
        auto asIt = impl_->accelStructs.find(tlas.id);
        if (asIt == impl_->accelStructs.end()) return false;

        std::vector<nvrhi::rt::InstanceDesc> nvrhiInstances;
        nvrhiInstances.reserve(instances.size());
        for (const auto& inst : instances) {
            auto blasIt = impl_->accelStructs.find(inst.blas.id);
            if (blasIt == impl_->accelStructs.end()) return false;
            nvrhi::rt::InstanceDesc nd;
            std::memcpy(nd.transform, inst.transform3x4, sizeof(float) * 12);
            nd.instanceID = inst.instanceID;
            nd.instanceMask = inst.instanceMask;
            nd.flags = nvrhi::rt::InstanceFlags::None;
            nd.bottomLevelAS = blasIt->second;
            nvrhiInstances.push_back(nd);
        }

        impl_->uploadCmd->open();
        impl_->uploadCmd->buildTopLevelAccelStruct(asIt->second,
                                                   nvrhiInstances.data(),
                                                   nvrhiInstances.size());
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        return true;
    }

    bool NvrhiVulkanBackend::DispatchRayQueryCompute(const RHIRayQueryDispatchDesc& desc) {
        if (!impl_->initialized || !impl_->uploadCmd || !impl_->caps.supportsRayQuery) return false;

        if (!impl_->rqCache.matches(desc)) {
            auto shIt = impl_->shaders.find(desc.computeShader.id);
            auto txIt = impl_->textures.find(desc.outputTexture.id);
            auto asIt = impl_->accelStructs.find(desc.tlas.id);
            if (shIt == impl_->shaders.end() || txIt == impl_->textures.end() || asIt == impl_->accelStructs.end()) {
                return false;
            }

            nvrhi::IBuffer* ubo = nullptr;
            if (desc.uniformBuffer.IsValid()) {
                auto ubIt = impl_->buffers.find(desc.uniformBuffer.id);
                if (ubIt == impl_->buffers.end()) return false;
                ubo = ubIt->second;
            }
            nvrhi::IBuffer* sb0 = nullptr;
            if (desc.storageBuffer0.IsValid()) {
                auto it = impl_->buffers.find(desc.storageBuffer0.id);
                if (it == impl_->buffers.end()) return false;
                sb0 = it->second;
            }
            nvrhi::IBuffer* sb1 = nullptr;
            if (desc.storageBuffer1.IsValid()) {
                auto it = impl_->buffers.find(desc.storageBuffer1.id);
                if (it == impl_->buffers.end()) return false;
                sb1 = it->second;
            }
            nvrhi::IBuffer* sb2 = nullptr;
            if (desc.storageBuffer2.IsValid()) {
                auto it = impl_->buffers.find(desc.storageBuffer2.id);
                if (it == impl_->buffers.end()) return false;
                sb2 = it->second;
            }
            nvrhi::ITexture* srvTex0 = nullptr;
            if (desc.sampledTexture0.IsValid()) {
                auto it = impl_->textures.find(desc.sampledTexture0.id);
                if (it == impl_->textures.end()) return false;
                srvTex0 = it->second;
            }

            nvrhi::VulkanBindingOffsets zeroOffsets{};
            zeroOffsets.shaderResource = 0;
            zeroOffsets.sampler = 0;
            zeroOffsets.constantBuffer = 0;
            zeroOffsets.unorderedAccess = 0;

            nvrhi::BindingLayoutDesc layoutDesc;
            layoutDesc.visibility = nvrhi::ShaderType::Compute;
            layoutDesc.bindingOffsets = zeroOffsets;
            layoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_UAV(0));
            layoutDesc.addItem(nvrhi::BindingLayoutItem::RayTracingAccelStruct(1));
            if (ubo)     layoutDesc.addItem(nvrhi::BindingLayoutItem::ConstantBuffer(2));
            if (sb0)     layoutDesc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(3));
            if (sb1)     layoutDesc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(4));
            if (sb2)     layoutDesc.addItem(nvrhi::BindingLayoutItem::StructuredBuffer_SRV(5));
            if (srvTex0) {
                layoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(6));
                layoutDesc.addItem(nvrhi::BindingLayoutItem::Sampler(7));
            }

            nvrhi::BindingLayoutHandle layout = impl_->nvrhiDevice->createBindingLayout(layoutDesc);
            if (!layout) {
                CSE_LOG_ERROR("RHI", "DispatchRayQueryCompute: createBindingLayout failed");
                return false;
            }

            nvrhi::ComputePipelineDesc psoDesc;
            psoDesc.CS = shIt->second;
            psoDesc.addBindingLayout(layout);
            nvrhi::ComputePipelineHandle pso = impl_->nvrhiDevice->createComputePipeline(psoDesc);
            if (!pso) {
                CSE_LOG_ERROR("RHI", "DispatchRayQueryCompute: createComputePipeline failed (entry=" +
                                     shIt->second->getDesc().entryName + ")");
                return false;
            }

            nvrhi::BindingSetDesc setDesc;
            setDesc.addItem(nvrhi::BindingSetItem::Texture_UAV(0, txIt->second));
            setDesc.addItem(nvrhi::BindingSetItem::RayTracingAccelStruct(1, asIt->second));
            if (ubo)     setDesc.addItem(nvrhi::BindingSetItem::ConstantBuffer(2, ubo));
            if (sb0)     setDesc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(3, sb0));
            if (sb1)     setDesc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(4, sb1));
            if (sb2)     setDesc.addItem(nvrhi::BindingSetItem::StructuredBuffer_SRV(5, sb2));
            if (srvTex0) {
                setDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(6, srvTex0));
                setDesc.addItem(nvrhi::BindingSetItem::Sampler(7, impl_->linearSampler));
            }
            nvrhi::BindingSetHandle bindingSet = impl_->nvrhiDevice->createBindingSet(setDesc, layout);
            if (!bindingSet) {
                CSE_LOG_ERROR("RHI", "DispatchRayQueryCompute: createBindingSet failed");
                return false;
            }

            impl_->rqCache.layout     = std::move(layout);
            impl_->rqCache.pso        = std::move(pso);
            impl_->rqCache.bindingSet = std::move(bindingSet);
            impl_->rqCache.shaderId   = desc.computeShader.id;
            impl_->rqCache.outTexId   = desc.outputTexture.id;
            impl_->rqCache.tlasId     = desc.tlas.id;
            impl_->rqCache.uboId      = desc.uniformBuffer.id;
            impl_->rqCache.sb0Id      = desc.storageBuffer0.id;
            impl_->rqCache.sb1Id      = desc.storageBuffer1.id;
            impl_->rqCache.sb2Id      = desc.storageBuffer2.id;
            impl_->rqCache.srvTex0Id  = desc.sampledTexture0.id;
        }

        const auto t0 = std::chrono::steady_clock::now();
        impl_->uploadCmd->open();
        nvrhi::ComputeState state;
        state.pipeline = impl_->rqCache.pso;
        state.addBindingSet(impl_->rqCache.bindingSet);
        impl_->uploadCmd->setComputeState(state);
        impl_->uploadCmd->dispatch(std::max(1u, desc.groupsX),
                                   std::max(1u, desc.groupsY),
                                   std::max(1u, desc.groupsZ));
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        const auto t1 = std::chrono::steady_clock::now();
        impl_->lastGpuFrameMs = std::chrono::duration<float, std::milli>(t1 - t0).count();
        return true;
    }

    bool NvrhiVulkanBackend::ReadbackTextureRGBA8(RHITextureHandle tex,
                                                  uint32_t width,
                                                  uint32_t height,
                                                  std::vector<uint8_t>& outRGBA) {
        if (!impl_->initialized || !impl_->uploadCmd || width == 0 || height == 0) return false;
        auto txIt = impl_->textures.find(tex.id);
        if (txIt == impl_->textures.end()) return false;

        if (!impl_->readbackStaging || impl_->readbackW != width || impl_->readbackH != height) {
            impl_->nvrhiDevice->waitForIdle();
            nvrhi::TextureDesc sd;
            sd.width = width;
            sd.height = height;
            sd.format = nvrhi::Format::RGBA8_UNORM;
            sd.debugName = "ReadbackStagingRGBA8";
            impl_->readbackStaging =
                impl_->nvrhiDevice->createStagingTexture(sd, nvrhi::CpuAccessMode::Read);
            if (!impl_->readbackStaging) return false;
            impl_->readbackW = width;
            impl_->readbackH = height;
        }

        nvrhi::TextureSlice slice;
        slice.x = 0; slice.y = 0; slice.z = 0;
        slice.width = width;
        slice.height = height;
        slice.depth = 1;

        const auto t0 = std::chrono::steady_clock::now();
        impl_->uploadCmd->open();
        impl_->uploadCmd->copyTexture(impl_->readbackStaging, slice, txIt->second, slice);
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        impl_->nvrhiDevice->waitForIdle();
        const auto t1 = std::chrono::steady_clock::now();
        impl_->lastGpuFrameMs += std::chrono::duration<float, std::milli>(t1 - t0).count();

        size_t rowPitch = 0;
        const void* mapped = impl_->nvrhiDevice->mapStagingTexture(
            impl_->readbackStaging, slice, nvrhi::CpuAccessMode::Read, &rowPitch);
        if (!mapped) return false;

        outRGBA.resize(static_cast<size_t>(width) * height * 4u);
        const auto* src = static_cast<const uint8_t*>(mapped);
        const size_t rowBytes = static_cast<size_t>(width) * 4u;
        if (rowPitch == rowBytes) {
            std::memcpy(outRGBA.data(), src, rowBytes * height);
        } else {
            for (uint32_t y = 0; y < height; ++y) {
                std::memcpy(outRGBA.data() + static_cast<size_t>(y) * rowBytes,
                            src + static_cast<size_t>(y) * rowPitch,
                            rowBytes);
            }
        }
        impl_->nvrhiDevice->unmapStagingTexture(impl_->readbackStaging);
        return true;
    }

    void NvrhiVulkanBackend::EndFrame() {
        if (impl_->nvrhiDevice) {
            impl_->nvrhiDevice->runGarbageCollection();
        }
    }

    float NvrhiVulkanBackend::LastGpuFrameMs() const {
        return impl_->lastGpuFrameMs;
    }

    std::size_t NvrhiVulkanBackend::LiveResourceCount() const {
        return impl_->buffers.size() + impl_->textures.size() +
               impl_->shaders.size() + impl_->renderTargets.size() +
               impl_->accelStructs.size();
    }

} // namespace MyCoreEngine
