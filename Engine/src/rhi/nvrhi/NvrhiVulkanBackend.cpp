#include "NvrhiVulkanBackend.h"

#include "../../core/Log.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#endif
#define VULKAN_HPP_DISPATCH_LOADER_DYNAMIC 1
#include <vulkan/vulkan.hpp>
#ifdef _WIN32
#include <vulkan/vulkan_win32.h>
#endif
#include <nvrhi/vulkan.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <atomic>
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
            std::atomic<bool>* deviceLostFlag = nullptr;

            void message(nvrhi::MessageSeverity severity, const char* messageText) override {
                if (!messageText) return;
                LogLevel lvl = LogLevel::Info;
                switch (severity) {
                case nvrhi::MessageSeverity::Info:    lvl = LogLevel::Info;  break;
                case nvrhi::MessageSeverity::Warning: lvl = LogLevel::Warn;  break;
                case nvrhi::MessageSeverity::Error:   lvl = LogLevel::Error; break;
                case nvrhi::MessageSeverity::Fatal:   lvl = LogLevel::Fatal; break;
                }
                if (deviceLostFlag &&
                    (severity == nvrhi::MessageSeverity::Fatal ||
                     std::strstr(messageText, "DeviceLost") != nullptr ||
                     std::strstr(messageText, "DEVICE_LOST") != nullptr ||
                     std::strstr(messageText, "device lost") != nullptr)) {
                    deviceLostFlag->store(true);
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

        struct ExternalTexRec {
            VkImage        image = VK_NULL_HANDLE;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            uint64_t       allocBytes = 0;
        };

        bool                         initialized = false;
        std::atomic<bool>            deviceLost{ false };
        RHICapabilities              caps{};
        NvrhiMessageBridge           msgCallback{};
        VkInstance                   vkInstance = VK_NULL_HANDLE;
        VkPhysicalDevice             vkPhysDev  = VK_NULL_HANDLE;
        VkDevice                     vkDevice   = VK_NULL_HANDLE;
        VkQueue                      vkGraphicsQueue = VK_NULL_HANDLE;
        uint32_t                     graphicsQueueFamily = 0;
        bool                         hasExternalMemoryWin32 = false;
#ifdef _WIN32
        PFN_vkGetMemoryWin32HandleKHR vkGetMemoryWin32HandleKHR = nullptr;
#endif

        struct CachedRayQueryState {
            uint64_t shaderId = 0;
            uint64_t outTexId = 0;
            uint64_t outTex1Id = 0;
            uint64_t tlasId = 0;
            uint64_t uboId = 0;
            uint64_t sb0Id = 0;
            uint64_t sb1Id = 0;
            uint64_t sb2Id = 0;
            uint64_t srvTex0Id = 0;
            uint64_t srvTex1Id = 0;
            uint64_t srvTex2Id = 0;
            uint64_t srvTex3Id = 0;
            bool     useBindless = false;
            nvrhi::BindingLayoutHandle   layout;
            nvrhi::ComputePipelineHandle pso;
            nvrhi::BindingSetHandle      bindingSet;

            bool matches(const RHIRayQueryDispatchDesc& d) const {
                return pso && bindingSet &&
                       shaderId    == d.computeShader.id &&
                       outTexId    == d.outputTexture.id &&
                       outTex1Id   == d.outputTexture1.id &&
                       tlasId      == d.tlas.id &&
                       uboId       == d.uniformBuffer.id &&
                       sb0Id       == d.storageBuffer0.id &&
                       sb1Id       == d.storageBuffer1.id &&
                       sb2Id       == d.storageBuffer2.id &&
                       srvTex0Id   == d.sampledTexture0.id &&
                       srvTex1Id   == d.sampledTexture1.id &&
                       srvTex2Id   == d.sampledTexture2.id &&
                       srvTex3Id   == d.sampledTexture3.id &&
                       useBindless == d.useBindlessTextures;
            }
            bool referencesTexture(uint64_t id) const {
                return id && (id == outTexId || id == outTex1Id ||
                              id == srvTex0Id || id == srvTex1Id ||
                              id == srvTex2Id || id == srvTex3Id);
            }
            void reset() {
                bindingSet = nullptr;
                pso = nullptr;
                layout = nullptr;
                shaderId = outTexId = outTex1Id = tlasId = uboId = 0;
                sb0Id = sb1Id = sb2Id = 0;
                srvTex0Id = srvTex1Id = srvTex2Id = srvTex3Id = 0;
                useBindless = false;
            }
        };

        struct CachedComputeState {
            uint64_t shaderId = 0;
            uint64_t uav0Id = 0, uav1Id = 0, uboId = 0;
            uint64_t srv0Id = 0, srv1Id = 0, srv2Id = 0, srv3Id = 0;
            nvrhi::BindingLayoutHandle   layout;
            nvrhi::ComputePipelineHandle pso;
            nvrhi::BindingSetHandle      bindingSet;

            bool matches(const RHIComputeDispatchDesc& d) const {
                return pso && bindingSet &&
                       shaderId == d.computeShader.id &&
                       uav0Id == d.uav0.id && uav1Id == d.uav1.id && uboId == d.ubo.id &&
                       srv0Id == d.srv0.id && srv1Id == d.srv1.id &&
                       srv2Id == d.srv2.id && srv3Id == d.srv3.id;
            }
            bool referencesTexture(uint64_t id) const {
                return id && (id == uav0Id || id == uav1Id ||
                              id == srv0Id || id == srv1Id || id == srv2Id || id == srv3Id);
            }
            void reset() {
                bindingSet = nullptr;
                pso = nullptr;
                layout = nullptr;
                shaderId = uav0Id = uav1Id = uboId = srv0Id = srv1Id = srv2Id = srv3Id = 0;
            }
        };

        static constexpr uint32_t kMaxBindlessTextures = 1024;
        static constexpr uint32_t kMaxSwapFrames = 2;

        // Native OS Window Swapchain (VK_KHR_swapchain) state
        bool                         hasSwapchainExt = false;
        VkSurfaceKHR                 swapSurface = VK_NULL_HANDLE;
        VkSwapchainKHR               swapchain = VK_NULL_HANDLE;
        VkFormat                     swapFormat = VK_FORMAT_B8G8R8A8_UNORM;
        VkExtent2D                   swapExtent{ 0, 0 };
        bool                         swapVsync = false;
        std::vector<VkImage>         swapImages;
        std::vector<VkImageView>     swapImageViews;
        std::vector<VkFramebuffer>   swapFramebuffers;
        VkRenderPass                 swapRenderPass = VK_NULL_HANDLE;
        VkCommandPool                swapCmdPool = VK_NULL_HANDLE;
        VkSampler                    swapUiSampler = VK_NULL_HANDLE;
        VkCommandBuffer              swapCmdBufs[kMaxSwapFrames]{};
        VkSemaphore                  swapImgAvail[kMaxSwapFrames]{};
        VkSemaphore                  swapRenderDone[kMaxSwapFrames]{};
        VkFence                      swapInFlight[kMaxSwapFrames]{};
        uint32_t                     swapFrameIndex = 0;
        uint32_t                     swapAcquiredImg = 0;
        bool                         swapFrameActive = false;
        mutable std::unordered_map<uint64_t, VkImageView> nativeViewCache;

        nvrhi::vulkan::DeviceHandle  nvrhiDevice;
        nvrhi::CommandListHandle     uploadCmd;
        nvrhi::SamplerHandle         linearSampler;
        nvrhi::SamplerHandle         repeatSampler;
        nvrhi::BindingLayoutHandle   bindlessTexLayout;
        nvrhi::DescriptorTableHandle bindlessTexTable;
        uint32_t                     bindlessNextSlot = 0;
        std::vector<uint32_t>        bindlessFreeSlots;
        CachedRayQueryState          rqCache[8];
        size_t                       rqCacheNextEvict = 0;
        CachedComputeState           computeCache[8];
        size_t                       computeCacheNextEvict = 0;

        // Cached hardware 2D/UI overlay pass state (EV2.1)
        struct Cached2DPipeline {
            uint64_t                      vsId = 0;
            uint64_t                      fsId = 0;
            nvrhi::Format                 targetFmt = nvrhi::Format::UNKNOWN;
            nvrhi::GraphicsPipelineHandle pso;
            void reset() { pso = nullptr; vsId = fsId = 0; targetFmt = nvrhi::Format::UNKNOWN; }
        };
        nvrhi::BindingLayoutHandle   ui2dBindingLayout;
        nvrhi::InputLayoutHandle     ui2dPlainInputLayout;
        nvrhi::InputLayoutHandle     ui2dBoxInputLayout;
        Cached2DPipeline             ui2dPlainPso;
        Cached2DPipeline             ui2dBoxPso;
        nvrhi::BufferHandle          ui2dUbo;
        nvrhi::BufferHandle          ui2dPlainVb;
        size_t                       ui2dPlainVbCapBytes = 0;
        nvrhi::BufferHandle          ui2dBoxVb;
        size_t                       ui2dBoxVbCapBytes = 0;
        nvrhi::BufferHandle          ui2dIb;
        uint32_t                     ui2dIbQuadCap = 0;
        std::unordered_map<uint64_t, nvrhi::FramebufferHandle> ui2dFramebuffers;
        std::unordered_map<uint64_t, nvrhi::BindingSetHandle>  ui2dBindingSets;

        nvrhi::StagingTextureHandle  readbackStaging;
        uint32_t                     readbackW = 0;
        uint32_t                     readbackH = 0;
        float                        lastGpuFrameMs = 0.0f;

        uint64_t nextId = 1;
        std::unordered_map<uint64_t, nvrhi::BufferHandle>         buffers;
        std::unordered_map<uint64_t, nvrhi::TextureHandle>        textures;
        std::unordered_map<uint64_t, ExternalTexRec>              externalTextures;
        std::unordered_map<uint64_t, nvrhi::ShaderHandle>         shaders;
        std::unordered_map<uint64_t, RenderTargetRec>             renderTargets;
        std::unordered_map<uint64_t, nvrhi::rt::AccelStructHandle> accelStructs;

        void resetRqCacheForBuffer(uint64_t id) {
            for (auto& c : rqCache) {
                if (id && (c.uboId == id || c.sb0Id == id || c.sb1Id == id || c.sb2Id == id)) c.reset();
            }
        }
        void resetRqCacheForTexture(uint64_t id) {
            for (auto& c : rqCache) if (c.referencesTexture(id)) c.reset();
        }
        void resetRqCacheForShader(uint64_t id) {
            for (auto& c : rqCache) if (id && c.shaderId == id) c.reset();
        }
        void resetRqCacheForTlas(uint64_t id) {
            for (auto& c : rqCache) if (id && c.tlasId == id) c.reset();
        }
        void resetComputeCacheForBuffer(uint64_t id) {
            for (auto& c : computeCache) if (id && c.uboId == id) c.reset();
        }
        void resetComputeCacheForTexture(uint64_t id) {
            for (auto& c : computeCache) if (c.referencesTexture(id)) c.reset();
        }
        void resetComputeCacheForShader(uint64_t id) {
            for (auto& c : computeCache) if (id && c.shaderId == id) c.reset();
        }
        void reset2DCacheForTexture(uint64_t id) {
            if (!id) return;
            ui2dFramebuffers.erase(id);
            ui2dBindingSets.erase(id);
        }
        void reset2DCacheForShader(uint64_t id) {
            if (!id) return;
            if (ui2dPlainPso.vsId == id || ui2dPlainPso.fsId == id) ui2dPlainPso.reset();
            if (ui2dBoxPso.vsId == id || ui2dBoxPso.fsId == id) ui2dBoxPso.reset();
        }
        void reset2DCacheAll() {
            ui2dFramebuffers.clear();
            ui2dBindingSets.clear();
            ui2dPlainPso.reset();
            ui2dBoxPso.reset();
            ui2dPlainInputLayout = nullptr;
            ui2dBoxInputLayout = nullptr;
            ui2dBindingLayout = nullptr;
            ui2dUbo = nullptr;
            ui2dPlainVb = nullptr;
            ui2dPlainVbCapBytes = 0;
            ui2dBoxVb = nullptr;
            ui2dBoxVbCapBytes = 0;
            ui2dIb = nullptr;
            ui2dIbQuadCap = 0;
        }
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

        // Query available instance extensions and enable surface extensions for native swapchain
        uint32_t instExtCount = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &instExtCount, nullptr);
        std::vector<VkExtensionProperties> availInstExts(instExtCount);
        if (instExtCount > 0) {
            vkEnumerateInstanceExtensionProperties(nullptr, &instExtCount, availInstExts.data());
        }
        std::unordered_set<std::string> instExtSet;
        for (const auto& ep : availInstExts) instExtSet.insert(ep.extensionName);

        std::vector<const char*> enabledInstExts;
        auto addInstExt = [&](const char* name) {
            if (!name || !instExtSet.count(name)) return;
            for (const char* e : enabledInstExts) {
                if (std::strcmp(e, name) == 0) return;
            }
            enabledInstExts.push_back(name);
        };
        uint32_t glfwExtCount = 0;
        if (const char** glfwExts = glfwGetRequiredInstanceExtensions(&glfwExtCount)) {
            for (uint32_t i = 0; i < glfwExtCount; ++i) addInstExt(glfwExts[i]);
        }
        addInstExt(VK_KHR_SURFACE_EXTENSION_NAME);
#ifdef _WIN32
        addInstExt(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);
#endif

        VkInstanceCreateInfo ici{};
        ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        ici.pApplicationInfo = &appInfo;
        ici.enabledExtensionCount = static_cast<uint32_t>(enabledInstExts.size());
        ici.ppEnabledExtensionNames = enabledInstExts.empty() ? nullptr : enabledInstExts.data();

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

        const bool hasSwapchain   = tryEnableExt(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
        const bool hasAccelStruct = tryEnableExt(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        const bool hasDeferredOps = tryEnableExt(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
        const bool hasRayQuery    = hasAccelStruct && hasDeferredOps &&
                                    tryEnableExt(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        const bool hasRtPipeline  = hasAccelStruct && hasDeferredOps &&
                                    tryEnableExt(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
        tryEnableExt(VK_KHR_PIPELINE_LIBRARY_EXTENSION_NAME);
        tryEnableExt(VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME);
        tryEnableExt(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
        const bool hasExtMem = tryEnableExt(VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
#ifdef _WIN32
        const bool hasExtMemWin32 = hasExtMem && tryEnableExt(VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
#else
        (void)hasExtMem;
        const bool hasExtMemWin32 = false;
#endif

        // Build Vulkan 1.2 + 1.3 + Ray Tracing feature chain
        VkPhysicalDeviceVulkan12Features vk12{};
        vk12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        vk12.timelineSemaphore = VK_TRUE;
        vk12.bufferDeviceAddress = VK_TRUE;
        vk12.descriptorIndexing = VK_TRUE;
        vk12.runtimeDescriptorArray = VK_TRUE;
        vk12.descriptorBindingPartiallyBound = VK_TRUE;
        vk12.descriptorBindingVariableDescriptorCount = VK_TRUE;
        vk12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        vk12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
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
        impl_->hasSwapchainExt = hasSwapchain;
#ifdef _WIN32
        if (hasExtMemWin32) {
            impl_->vkGetMemoryWin32HandleKHR = reinterpret_cast<PFN_vkGetMemoryWin32HandleKHR>(
                vkGetDeviceProcAddr(impl_->vkDevice, "vkGetMemoryWin32HandleKHR"));
            impl_->hasExternalMemoryWin32 = (impl_->vkGetMemoryWin32HandleKHR != nullptr);
        }
#endif

        // Create NVRHI Vulkan Device
        impl_->deviceLost.store(false);
        impl_->msgCallback.deviceLostFlag = &impl_->deviceLost;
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

            nvrhi::SamplerDesc repDesc;
            repDesc.setAllAddressModes(nvrhi::SamplerAddressMode::Repeat);
            repDesc.setAllFilters(true);
            impl_->repeatSampler = impl_->nvrhiDevice->createSampler(repDesc);
        }
        {
            nvrhi::BindlessLayoutDesc bld;
            bld.visibility = nvrhi::ShaderType::Compute;
            bld.firstSlot = 0;
            bld.maxCapacity = Impl::kMaxBindlessTextures;
            bld.layoutType = nvrhi::BindlessLayoutDesc::LayoutType::Immutable;
            bld.addRegisterSpace(nvrhi::BindingLayoutItem::Texture_SRV(0));
            impl_->bindlessTexLayout = impl_->nvrhiDevice->createBindlessLayout(bld);
            if (impl_->bindlessTexLayout) {
                impl_->bindlessTexTable = impl_->nvrhiDevice->createDescriptorTable(impl_->bindlessTexLayout);
                if (impl_->bindlessTexTable) {
                    impl_->nvrhiDevice->resizeDescriptorTable(
                        impl_->bindlessTexTable, Impl::kMaxBindlessTextures, false);
                }
            }
            impl_->bindlessNextSlot = 0;
            impl_->bindlessFreeSlots.clear();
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
                            (impl_->caps.supportsRayTracingPipeline ? "YES" : "NO") + ", ExtMemWin32=" +
                            (impl_->hasExternalMemoryWin32 ? "YES" : "NO") + ")");
        return true;
    }

    void NvrhiVulkanBackend::Shutdown() {
        if (!impl_) return;
        DestroySwapchain();
        if (impl_->nvrhiDevice && !impl_->deviceLost.load()) {
            impl_->nvrhiDevice->waitForIdle();
        }
        if (impl_->vkDevice != VK_NULL_HANDLE) {
            for (auto& [id, view] : impl_->nativeViewCache) {
                if (view != VK_NULL_HANDLE) vkDestroyImageView(impl_->vkDevice, view, nullptr);
            }
        }
        impl_->nativeViewCache.clear();
        for (auto& c : impl_->rqCache) c.reset();
        for (auto& c : impl_->computeCache) c.reset();
        impl_->readbackStaging = nullptr;
        impl_->readbackW = 0;
        impl_->readbackH = 0;
        impl_->accelStructs.clear();
        impl_->renderTargets.clear();
        impl_->shaders.clear();
        impl_->textures.clear();
        impl_->reset2DCacheAll();
        for (auto& [id, ext] : impl_->externalTextures) {
            if (ext.image != VK_NULL_HANDLE) vkDestroyImage(impl_->vkDevice, ext.image, nullptr);
            if (ext.memory != VK_NULL_HANDLE) vkFreeMemory(impl_->vkDevice, ext.memory, nullptr);
        }
        impl_->externalTextures.clear();
        impl_->buffers.clear();
        impl_->bindlessTexTable = nullptr;
        impl_->bindlessTexLayout = nullptr;
        impl_->bindlessNextSlot = 0;
        impl_->bindlessFreeSlots.clear();
        impl_->repeatSampler = nullptr;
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
        impl_->deviceLost.store(false);
        impl_->initialized = false;
    }

    bool NvrhiVulkanBackend::IsInitialized() const { return impl_->initialized; }
    bool NvrhiVulkanBackend::IsDeviceLost() const { return impl_ && impl_->deviceLost.load(); }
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
        impl_->resetRqCacheForBuffer(handle.id);
        impl_->resetComputeCacheForBuffer(handle.id);
        impl_->buffers.erase(handle.id);
    }

    bool NvrhiVulkanBackend::UpdateBuffer(RHIBufferHandle handle, std::size_t offsetBytes,
                                          const void* data, std::size_t sizeBytes) {
        if (impl_->deviceLost.load()) return false;
        auto it = impl_->buffers.find(handle.id);
        if (it == impl_->buffers.end() || !data || !impl_->uploadCmd) return false;
        impl_->uploadCmd->open();
        impl_->uploadCmd->writeBuffer(it->second, data, sizeBytes, offsetBytes);
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        return !impl_->deviceLost.load();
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
        // Keep UnorderedAccess as initialState whenever storage == true so dual
        // UAV + RenderTarget outputs (e.g. RT output with 2D UI composited on top)
        // always rest in VK_IMAGE_LAYOUT_GENERAL for swapchain blit & ImGui sampling.
        td.initialState = desc.storage
            ? nvrhi::ResourceStates::UnorderedAccess
            : (desc.renderTarget
                   ? ((desc.format == TextureFormat::DEPTH24 || desc.format == TextureFormat::DEPTH32F)
                          ? nvrhi::ResourceStates::DepthWrite
                          : nvrhi::ResourceStates::RenderTarget)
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

        nvrhi::TextureHandle tex;
#ifdef _WIN32
        if (desc.exportSharedHandle && impl_->hasExternalMemoryWin32 &&
            desc.dimension == TextureDimension::Tex2D &&
            desc.format == TextureFormat::RGBA8_UNORM) {
            VkExternalMemoryImageCreateInfo extImgInfo{};
            extImgInfo.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
            extImgInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

            VkImageCreateInfo ici{};
            ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ici.pNext = &extImgInfo;
            ici.imageType = VK_IMAGE_TYPE_2D;
            ici.format = VK_FORMAT_R8G8B8A8_UNORM;
            ici.extent = { desc.width, desc.height, 1 };
            ici.mipLevels = 1;
            ici.arrayLayers = 1;
            ici.samples = VK_SAMPLE_COUNT_1_BIT;
            ici.tiling = VK_IMAGE_TILING_OPTIMAL;
            ici.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                        (desc.renderTarget ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0u);
            ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            VkImage vkImg = VK_NULL_HANDLE;
            if (vkCreateImage(impl_->vkDevice, &ici, nullptr, &vkImg) == VK_SUCCESS) {
                VkMemoryRequirements memReqs{};
                vkGetImageMemoryRequirements(impl_->vkDevice, vkImg, &memReqs);

                VkPhysicalDeviceMemoryProperties memProps{};
                vkGetPhysicalDeviceMemoryProperties(impl_->vkPhysDev, &memProps);
                uint32_t memTypeIdx = UINT32_MAX;
                for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
                    if ((memReqs.memoryTypeBits & (1u << i)) &&
                        (memProps.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                        memTypeIdx = i;
                        break;
                    }
                }
                if (memTypeIdx != UINT32_MAX) {
                    VkExportMemoryAllocateInfo exportInfo{};
                    exportInfo.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
                    exportInfo.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;

                    VkMemoryDedicatedAllocateInfo dedicatedInfo{};
                    dedicatedInfo.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
                    dedicatedInfo.pNext = &exportInfo;
                    dedicatedInfo.image = vkImg;

                    VkMemoryAllocateInfo mai{};
                    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
                    mai.pNext = &dedicatedInfo;
                    mai.allocationSize = memReqs.size;
                    mai.memoryTypeIndex = memTypeIdx;

                    VkDeviceMemory vkMem = VK_NULL_HANDLE;
                    if (vkAllocateMemory(impl_->vkDevice, &mai, nullptr, &vkMem) == VK_SUCCESS &&
                        vkBindImageMemory(impl_->vkDevice, vkImg, vkMem, 0) == VK_SUCCESS) {
                        nvrhi::TextureDesc wrapTd = td;
                        wrapTd.initialState = nvrhi::ResourceStates::UnorderedAccess;
                        wrapTd.keepInitialState = true;
                        tex = impl_->nvrhiDevice->createHandleForNativeTexture(
                            nvrhi::ObjectTypes::VK_Image, nvrhi::Object(vkImg), wrapTd);
                        if (tex && impl_->uploadCmd) {
                            impl_->uploadCmd->open();
                            impl_->uploadCmd->beginTrackingTextureState(
                                tex, nvrhi::AllSubresources, nvrhi::ResourceStates::Common);
                            impl_->uploadCmd->setTextureState(
                                tex, nvrhi::AllSubresources, nvrhi::ResourceStates::UnorderedAccess);
                            impl_->uploadCmd->commitBarriers();
                            impl_->uploadCmd->close();
                            impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
                            impl_->nvrhiDevice->waitForIdle();

                            const uint64_t id = impl_->nextId++;
                            impl_->textures.emplace(id, std::move(tex));
                            impl_->externalTextures.emplace(id, Impl::ExternalTexRec{ vkImg, vkMem, memReqs.size });
                            return RHITextureHandle{ id };
                        }
                        if (vkMem != VK_NULL_HANDLE) vkFreeMemory(impl_->vkDevice, vkMem, nullptr);
                    } else if (vkMem != VK_NULL_HANDLE) {
                        vkFreeMemory(impl_->vkDevice, vkMem, nullptr);
                    }
                }
                vkDestroyImage(impl_->vkDevice, vkImg, nullptr);
            }
        }
#endif

        tex = impl_->nvrhiDevice->createTexture(td);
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
        auto nvIt = impl_->nativeViewCache.find(handle.id);
        if (nvIt != impl_->nativeViewCache.end()) {
            if (impl_->vkDevice != VK_NULL_HANDLE && nvIt->second != VK_NULL_HANDLE) {
                if (!impl_->deviceLost.load()) vkDeviceWaitIdle(impl_->vkDevice);
                vkDestroyImageView(impl_->vkDevice, nvIt->second, nullptr);
            }
            impl_->nativeViewCache.erase(nvIt);
        }
        impl_->resetRqCacheForTexture(handle.id);
        impl_->resetComputeCacheForTexture(handle.id);
        impl_->reset2DCacheForTexture(handle.id);
        auto extIt = impl_->externalTextures.find(handle.id);
        if (extIt != impl_->externalTextures.end()) {
            if (impl_->nvrhiDevice) impl_->nvrhiDevice->waitForIdle();
            impl_->textures.erase(handle.id);
            if (impl_->nvrhiDevice) impl_->nvrhiDevice->runGarbageCollection();
            if (extIt->second.image != VK_NULL_HANDLE) vkDestroyImage(impl_->vkDevice, extIt->second.image, nullptr);
            if (extIt->second.memory != VK_NULL_HANDLE) vkFreeMemory(impl_->vkDevice, extIt->second.memory, nullptr);
            impl_->externalTextures.erase(extIt);
            return;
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
        impl_->resetRqCacheForShader(handle.id);
        impl_->resetComputeCacheForShader(handle.id);
        impl_->reset2DCacheForShader(handle.id);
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
            ad.buildFlags = nvrhi::rt::AccelStructBuildFlags::AllowUpdate |
                            nvrhi::rt::AccelStructBuildFlags::PreferFastBuild;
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
        impl_->resetRqCacheForTlas(handle.id);
        impl_->accelStructs.erase(handle.id);
    }

    bool NvrhiVulkanBackend::BuildBottomLevelAS(RHIAccelStructHandle blas,
                                                RHIBufferHandle vertexBuffer,
                                                uint32_t vertexCount,
                                                uint32_t vertexStrideBytes,
                                                RHIBufferHandle indexBuffer,
                                                uint32_t indexCount,
                                                bool performUpdate) {
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->uploadCmd) return false;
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

        nvrhi::rt::AccelStructBuildFlags flags = asIt->second->getDesc().buildFlags;
        if (performUpdate) {
            flags = flags | nvrhi::rt::AccelStructBuildFlags::AllowUpdate |
                            nvrhi::rt::AccelStructBuildFlags::PerformUpdate;
        }

        impl_->uploadCmd->open();
        impl_->uploadCmd->buildBottomLevelAccelStruct(asIt->second, &geom, 1, flags);
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        if (!performUpdate) {
            impl_->nvrhiDevice->waitForIdle();
        }
        return !impl_->deviceLost.load();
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
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->uploadCmd || !impl_->caps.supportsRayQuery) return false;

        Impl::CachedRayQueryState* slot = nullptr;
        for (auto& c : impl_->rqCache) {
            if (c.matches(desc)) { slot = &c; break; }
        }
        if (!slot) {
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
            nvrhi::ITexture* srvTex1 = nullptr;
            if (desc.sampledTexture1.IsValid()) {
                auto it = impl_->textures.find(desc.sampledTexture1.id);
                if (it == impl_->textures.end()) return false;
                srvTex1 = it->second;
            }
            nvrhi::ITexture* srvTex2 = nullptr;
            if (desc.sampledTexture2.IsValid()) {
                auto it = impl_->textures.find(desc.sampledTexture2.id);
                if (it == impl_->textures.end()) return false;
                srvTex2 = it->second;
            }
            nvrhi::ITexture* srvTex3 = nullptr;
            if (desc.sampledTexture3.IsValid()) {
                auto it = impl_->textures.find(desc.sampledTexture3.id);
                if (it == impl_->textures.end()) return false;
                srvTex3 = it->second;
            }
            nvrhi::ITexture* outTex1 = nullptr;
            if (desc.outputTexture1.IsValid()) {
                auto it = impl_->textures.find(desc.outputTexture1.id);
                if (it == impl_->textures.end()) return false;
                outTex1 = it->second;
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
            if (srvTex1) layoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(8));
            if (srvTex2) layoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(9));
            if (srvTex3) layoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_SRV(10));
            if (outTex1) layoutDesc.addItem(nvrhi::BindingLayoutItem::Texture_UAV(11));

            nvrhi::BindingLayoutHandle layout = impl_->nvrhiDevice->createBindingLayout(layoutDesc);
            if (!layout) {
                CSE_LOG_ERROR("RHI", "DispatchRayQueryCompute: createBindingLayout failed");
                return false;
            }

            const bool bindlessActive = desc.useBindlessTextures &&
                                        impl_->bindlessTexLayout && impl_->bindlessTexTable;

            nvrhi::ComputePipelineDesc psoDesc;
            psoDesc.CS = shIt->second;
            psoDesc.addBindingLayout(layout);
            if (bindlessActive) {
                psoDesc.addBindingLayout(impl_->bindlessTexLayout);
            }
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
                setDesc.addItem(nvrhi::BindingSetItem::Sampler(7, impl_->repeatSampler ? impl_->repeatSampler : impl_->linearSampler));
            }
            if (srvTex1) setDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(8, srvTex1));
            if (srvTex2) setDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(9, srvTex2));
            if (srvTex3) setDesc.addItem(nvrhi::BindingSetItem::Texture_SRV(10, srvTex3));
            if (outTex1) setDesc.addItem(nvrhi::BindingSetItem::Texture_UAV(11, outTex1));
            nvrhi::BindingSetHandle bindingSet = impl_->nvrhiDevice->createBindingSet(setDesc, layout);
            if (!bindingSet) {
                CSE_LOG_ERROR("RHI", "DispatchRayQueryCompute: createBindingSet failed");
                return false;
            }

            slot = &impl_->rqCache[impl_->rqCacheNextEvict];
            impl_->rqCacheNextEvict = (impl_->rqCacheNextEvict + 1u) % 8u;
            slot->layout      = std::move(layout);
            slot->pso         = std::move(pso);
            slot->bindingSet  = std::move(bindingSet);
            slot->shaderId    = desc.computeShader.id;
            slot->outTexId    = desc.outputTexture.id;
            slot->outTex1Id   = desc.outputTexture1.id;
            slot->tlasId      = desc.tlas.id;
            slot->uboId       = desc.uniformBuffer.id;
            slot->sb0Id       = desc.storageBuffer0.id;
            slot->sb1Id       = desc.storageBuffer1.id;
            slot->sb2Id       = desc.storageBuffer2.id;
            slot->srvTex0Id   = desc.sampledTexture0.id;
            slot->srvTex1Id   = desc.sampledTexture1.id;
            slot->srvTex2Id   = desc.sampledTexture2.id;
            slot->srvTex3Id   = desc.sampledTexture3.id;
            slot->useBindless = desc.useBindlessTextures;
        }

        const auto t0 = std::chrono::steady_clock::now();
        impl_->uploadCmd->open();
        nvrhi::ComputeState state;
        state.pipeline = slot->pso;
        state.addBindingSet(slot->bindingSet);
        if (slot->useBindless && impl_->bindlessTexTable) {
            state.addBindingSet(impl_->bindlessTexTable);
        }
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

    bool NvrhiVulkanBackend::DispatchCompute(const RHIComputeDispatchDesc& desc) {
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->uploadCmd) return false;

        Impl::CachedComputeState* slot = nullptr;
        for (auto& c : impl_->computeCache) {
            if (c.matches(desc)) { slot = &c; break; }
        }
        if (!slot) {
            auto shIt = impl_->shaders.find(desc.computeShader.id);
            auto u0It = impl_->textures.find(desc.uav0.id);
            if (shIt == impl_->shaders.end() || u0It == impl_->textures.end()) return false;

            auto findTex = [&](RHITextureHandle h) -> nvrhi::ITexture* {
                if (!h.IsValid()) return nullptr;
                auto it = impl_->textures.find(h.id);
                return (it != impl_->textures.end()) ? it->second.Get() : nullptr;
            };
            nvrhi::ITexture* uav1 = findTex(desc.uav1);
            nvrhi::ITexture* srv0 = findTex(desc.srv0);
            nvrhi::ITexture* srv1 = findTex(desc.srv1);
            nvrhi::ITexture* srv2 = findTex(desc.srv2);
            nvrhi::ITexture* srv3 = findTex(desc.srv3);
            nvrhi::IBuffer*  ubo  = nullptr;
            if (desc.ubo.IsValid()) {
                auto it = impl_->buffers.find(desc.ubo.id);
                if (it == impl_->buffers.end()) return false;
                ubo = it->second;
            }

            nvrhi::VulkanBindingOffsets zeroOffsets{};
            zeroOffsets.shaderResource = 0;
            zeroOffsets.sampler = 0;
            zeroOffsets.constantBuffer = 0;
            zeroOffsets.unorderedAccess = 0;

            nvrhi::BindingLayoutDesc ld;
            ld.visibility = nvrhi::ShaderType::Compute;
            ld.bindingOffsets = zeroOffsets;
            ld.addItem(nvrhi::BindingLayoutItem::Texture_UAV(0));
            if (uav1) ld.addItem(nvrhi::BindingLayoutItem::Texture_UAV(1));
            if (ubo)  ld.addItem(nvrhi::BindingLayoutItem::ConstantBuffer(2));
            if (srv0) ld.addItem(nvrhi::BindingLayoutItem::Texture_SRV(3));
            if (srv1) ld.addItem(nvrhi::BindingLayoutItem::Texture_SRV(4));
            if (srv2) ld.addItem(nvrhi::BindingLayoutItem::Texture_SRV(5));
            if (srv3) ld.addItem(nvrhi::BindingLayoutItem::Texture_SRV(6));
            if (srv0 || srv1 || srv2 || srv3) {
                ld.addItem(nvrhi::BindingLayoutItem::Sampler(7));
            }

            nvrhi::BindingLayoutHandle layout = impl_->nvrhiDevice->createBindingLayout(ld);
            if (!layout) return false;

            nvrhi::ComputePipelineDesc psoDesc;
            psoDesc.CS = shIt->second;
            psoDesc.addBindingLayout(layout);
            nvrhi::ComputePipelineHandle pso = impl_->nvrhiDevice->createComputePipeline(psoDesc);
            if (!pso) return false;

            nvrhi::BindingSetDesc sd;
            sd.addItem(nvrhi::BindingSetItem::Texture_UAV(0, u0It->second));
            if (uav1) sd.addItem(nvrhi::BindingSetItem::Texture_UAV(1, uav1));
            if (ubo)  sd.addItem(nvrhi::BindingSetItem::ConstantBuffer(2, ubo));
            if (srv0) sd.addItem(nvrhi::BindingSetItem::Texture_SRV(3, srv0));
            if (srv1) sd.addItem(nvrhi::BindingSetItem::Texture_SRV(4, srv1));
            if (srv2) sd.addItem(nvrhi::BindingSetItem::Texture_SRV(5, srv2));
            if (srv3) sd.addItem(nvrhi::BindingSetItem::Texture_SRV(6, srv3));
            if (srv0 || srv1 || srv2 || srv3) {
                sd.addItem(nvrhi::BindingSetItem::Sampler(7, impl_->linearSampler));
            }
            nvrhi::BindingSetHandle bindingSet = impl_->nvrhiDevice->createBindingSet(sd, layout);
            if (!bindingSet) return false;

            slot = &impl_->computeCache[impl_->computeCacheNextEvict];
            impl_->computeCacheNextEvict = (impl_->computeCacheNextEvict + 1u) % 8u;
            slot->layout     = std::move(layout);
            slot->pso        = std::move(pso);
            slot->bindingSet = std::move(bindingSet);
            slot->shaderId   = desc.computeShader.id;
            slot->uav0Id     = desc.uav0.id;
            slot->uav1Id     = desc.uav1.id;
            slot->uboId      = desc.ubo.id;
            slot->srv0Id     = desc.srv0.id;
            slot->srv1Id     = desc.srv1.id;
            slot->srv2Id     = desc.srv2.id;
            slot->srv3Id     = desc.srv3.id;
        }

        const auto t0 = std::chrono::steady_clock::now();
        impl_->uploadCmd->open();
        nvrhi::ComputeState state;
        state.pipeline = slot->pso;
        state.addBindingSet(slot->bindingSet);
        impl_->uploadCmd->setComputeState(state);
        impl_->uploadCmd->dispatch(std::max(1u, desc.groupsX),
                                   std::max(1u, desc.groupsY),
                                   std::max(1u, desc.groupsZ));
        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        const auto t1 = std::chrono::steady_clock::now();
        impl_->lastGpuFrameMs += std::chrono::duration<float, std::milli>(t1 - t0).count();
        return true;
    }

    bool NvrhiVulkanBackend::Execute2DOverlayPass(const RHI2DOverlayPassDesc& desc) {
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->uploadCmd) return false;
        if (!desc.targetTexture.IsValid() || desc.viewportW == 0 || desc.viewportH == 0) return false;

        auto targetIt = impl_->textures.find(desc.targetTexture.id);
        if (targetIt == impl_->textures.end()) return false;
        nvrhi::ITexture* targetTex = targetIt->second.Get();
        const auto& targetDesc = targetTex->getDesc();
        if (!targetDesc.isRenderTarget) return false;

        if (desc.runCount == 0 && !desc.clearTarget) return true;

        // 1. Framebuffer cached per target texture handle (invalidated on DestroyTexture)
        nvrhi::IFramebuffer* fb = nullptr;
        {
            auto fbIt = impl_->ui2dFramebuffers.find(desc.targetTexture.id);
            if (fbIt != impl_->ui2dFramebuffers.end() && fbIt->second) {
                fb = fbIt->second.Get();
            } else {
                nvrhi::FramebufferDesc fbd;
                fbd.addColorAttachment(targetTex);
                nvrhi::FramebufferHandle created = impl_->nvrhiDevice->createFramebuffer(fbd);
                if (!created) return false;
                fb = created.Get();
                impl_->ui2dFramebuffers.emplace(desc.targetTexture.id, std::move(created));
            }
        }

        // Clear-only early path (e.g. OwnsScreen mode with no quads emitted)
        if (desc.runCount == 0) {
            impl_->uploadCmd->open();
            impl_->uploadCmd->clearTextureFloat(
                targetTex, nvrhi::AllSubresources,
                nvrhi::Color(desc.clearColor[0], desc.clearColor[1],
                             desc.clearColor[2], desc.clearColor[3]));
            impl_->uploadCmd->close();
            impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
            return !impl_->deviceLost.load();
        }
        if (!desc.runs) return false;

        // 2. Shared binding layout, input layouts, and constant buffer (created once)
        if (!impl_->ui2dBindingLayout) {
            nvrhi::VulkanBindingOffsets zeroOffsets{};
            zeroOffsets.shaderResource = 0;
            zeroOffsets.sampler = 0;
            zeroOffsets.constantBuffer = 0;
            zeroOffsets.unorderedAccess = 0;
            nvrhi::BindingLayoutDesc ld;
            ld.visibility = nvrhi::ShaderType::AllGraphics;
            ld.bindingOffsets = zeroOffsets;
            ld.addItem(nvrhi::BindingLayoutItem::ConstantBuffer(0));
            ld.addItem(nvrhi::BindingLayoutItem::Texture_SRV(1));
            ld.addItem(nvrhi::BindingLayoutItem::Sampler(2));
            impl_->ui2dBindingLayout = impl_->nvrhiDevice->createBindingLayout(ld);
            if (!impl_->ui2dBindingLayout) return false;
        }
        if (!impl_->ui2dUbo) {
            nvrhi::BufferDesc bd;
            bd.byteSize = sizeof(float) * 16;
            bd.isConstantBuffer = true;
            bd.initialState = nvrhi::ResourceStates::ConstantBuffer;
            bd.keepInitialState = true;
            bd.debugName = "UI2D_ViewProjUBO";
            impl_->ui2dUbo = impl_->nvrhiDevice->createBuffer(bd);
            if (!impl_->ui2dUbo) return false;
        }
        if (!impl_->ui2dPlainInputLayout) {
            const nvrhi::VertexAttributeDesc attrs[] = {
                nvrhi::VertexAttributeDesc()
                    .setName("POSITION").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DPlainVertex, pos)))
                    .setElementStride(sizeof(RHI2DPlainVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("TEXCOORD").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DPlainVertex, uv)))
                    .setElementStride(sizeof(RHI2DPlainVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("COLOR").setFormat(nvrhi::Format::RGBA32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DPlainVertex, color)))
                    .setElementStride(sizeof(RHI2DPlainVertex)),
            };
            impl_->ui2dPlainInputLayout = impl_->nvrhiDevice->createInputLayout(attrs, 3);
            if (!impl_->ui2dPlainInputLayout) return false;
        }
        if (!impl_->ui2dBoxInputLayout) {
            const nvrhi::VertexAttributeDesc attrs[] = {
                nvrhi::VertexAttributeDesc()
                    .setName("POSITION").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, pos)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("TEXCOORD0").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, uv)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("COLOR0").setFormat(nvrhi::Format::RGBA32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, color)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("TEXCOORD1").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, local)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("TEXCOORD2").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, half)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("COLOR1").setFormat(nvrhi::Format::RGBA32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, border)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
                nvrhi::VertexAttributeDesc()
                    .setName("TEXCOORD3").setFormat(nvrhi::Format::RG32_FLOAT)
                    .setOffset(static_cast<uint32_t>(offsetof(RHI2DBoxVertex, shape)))
                    .setElementStride(sizeof(RHI2DBoxVertex)),
            };
            impl_->ui2dBoxInputLayout = impl_->nvrhiDevice->createInputLayout(attrs, 7);
            if (!impl_->ui2dBoxInputLayout) return false;
        }

        // 3. Pipelines (plain & box) cached per (VS, FS, target format)
        auto ensurePipeline = [&](Impl::Cached2DPipeline& cache,
                                  RHIShaderHandle vsH, RHIShaderHandle fsH,
                                  nvrhi::IInputLayout* inputLayout) -> nvrhi::IGraphicsPipeline* {
            if (!vsH.IsValid() || !fsH.IsValid()) return nullptr;
            if (cache.pso && cache.vsId == vsH.id && cache.fsId == fsH.id &&
                cache.targetFmt == targetDesc.format) {
                return cache.pso.Get();
            }
            auto vsIt = impl_->shaders.find(vsH.id);
            auto fsIt = impl_->shaders.find(fsH.id);
            if (vsIt == impl_->shaders.end() || fsIt == impl_->shaders.end()) return nullptr;

            nvrhi::BlendState::RenderTarget rtBlend;
            rtBlend.enableBlend()
                   .setSrcBlend(nvrhi::BlendFactor::SrcAlpha)
                   .setDestBlend(nvrhi::BlendFactor::InvSrcAlpha)
                   .setBlendOp(nvrhi::BlendOp::Add)
                   .setSrcBlendAlpha(nvrhi::BlendFactor::One)
                   .setDestBlendAlpha(nvrhi::BlendFactor::InvSrcAlpha)
                   .setBlendOpAlpha(nvrhi::BlendOp::Add);

            nvrhi::RenderState rs;
            rs.blendState.setRenderTarget(0, rtBlend);
            rs.depthStencilState.disableDepthTest().disableDepthWrite();
            rs.rasterState.setCullNone().enableScissor().disableDepthClip();

            nvrhi::GraphicsPipelineDesc pd;
            pd.setPrimType(nvrhi::PrimitiveType::TriangleList)
              .setInputLayout(inputLayout)
              .setVertexShader(vsIt->second)
              .setPixelShader(fsIt->second)
              .setRenderState(rs)
              .addBindingLayout(impl_->ui2dBindingLayout);

            cache.pso = impl_->nvrhiDevice->createGraphicsPipeline(pd, fb->getFramebufferInfo());
            if (!cache.pso) return nullptr;
            cache.vsId = vsH.id;
            cache.fsId = fsH.id;
            cache.targetFmt = targetDesc.format;
            return cache.pso.Get();
        };

        nvrhi::IGraphicsPipeline* plainPso =
            (desc.plainVertexCount > 0)
                ? ensurePipeline(impl_->ui2dPlainPso, desc.plainVS, desc.plainFS, impl_->ui2dPlainInputLayout)
                : nullptr;
        nvrhi::IGraphicsPipeline* boxPso =
            (desc.boxVertexCount > 0)
                ? ensurePipeline(impl_->ui2dBoxPso, desc.boxVS, desc.boxFS, impl_->ui2dBoxInputLayout)
                : nullptr;

        // 4. Growable vertex & index buffers
        uint32_t maxRunQuads = 0;
        for (uint32_t i = 0; i < desc.runCount; ++i) {
            maxRunQuads = std::max(maxRunQuads, desc.runs[i].quadCount);
        }
        if (maxRunQuads == 0 && !desc.clearTarget) return true;

        if (maxRunQuads > impl_->ui2dIbQuadCap) {
            const uint32_t newCap = std::max<uint32_t>(4096u, maxRunQuads * 2u);
            std::vector<uint32_t> idx;
            idx.reserve(size_t(newCap) * 6u);
            for (uint32_t q = 0; q < newCap; ++q) {
                const uint32_t b = q * 4u;
                idx.push_back(b + 0); idx.push_back(b + 1); idx.push_back(b + 2);
                idx.push_back(b + 2); idx.push_back(b + 3); idx.push_back(b + 0);
            }
            nvrhi::BufferDesc ibd;
            ibd.byteSize = idx.size() * sizeof(uint32_t);
            ibd.isIndexBuffer = true;
            ibd.initialState = nvrhi::ResourceStates::IndexBuffer;
            ibd.keepInitialState = true;
            ibd.debugName = "UI2D_QuadIB";
            impl_->ui2dIb = impl_->nvrhiDevice->createBuffer(ibd);
            if (!impl_->ui2dIb) return false;
            impl_->uploadCmd->open();
            impl_->uploadCmd->writeBuffer(impl_->ui2dIb, idx.data(), ibd.byteSize, 0);
            impl_->uploadCmd->close();
            impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
            impl_->ui2dIbQuadCap = newCap;
        }

        const size_t plainBytes = size_t(desc.plainVertexCount) * sizeof(RHI2DPlainVertex);
        if (plainBytes > impl_->ui2dPlainVbCapBytes) {
            const size_t newBytes = std::max<size_t>(plainBytes * 2u, 65536u);
            nvrhi::BufferDesc vbd;
            vbd.byteSize = newBytes;
            vbd.isVertexBuffer = true;
            vbd.initialState = nvrhi::ResourceStates::VertexBuffer;
            vbd.keepInitialState = true;
            vbd.debugName = "UI2D_PlainVB";
            impl_->ui2dPlainVb = impl_->nvrhiDevice->createBuffer(vbd);
            if (!impl_->ui2dPlainVb) return false;
            impl_->ui2dPlainVbCapBytes = newBytes;
        }

        const size_t boxBytes = size_t(desc.boxVertexCount) * sizeof(RHI2DBoxVertex);
        if (boxBytes > impl_->ui2dBoxVbCapBytes) {
            const size_t newBytes = std::max<size_t>(boxBytes * 2u, 32768u);
            nvrhi::BufferDesc vbd;
            vbd.byteSize = newBytes;
            vbd.isVertexBuffer = true;
            vbd.initialState = nvrhi::ResourceStates::VertexBuffer;
            vbd.keepInitialState = true;
            vbd.debugName = "UI2D_BoxVB";
            impl_->ui2dBoxVb = impl_->nvrhiDevice->createBuffer(vbd);
            if (!impl_->ui2dBoxVb) return false;
            impl_->ui2dBoxVbCapBytes = newBytes;
        }

        // 5. Resolve per-texture binding sets before opening the command list
        auto getBindingSet = [&](RHITextureHandle texH) -> nvrhi::IBindingSet* {
            auto bsIt = impl_->ui2dBindingSets.find(texH.id);
            if (bsIt != impl_->ui2dBindingSets.end() && bsIt->second) {
                return bsIt->second.Get();
            }
            auto txIt = impl_->textures.find(texH.id);
            if (txIt == impl_->textures.end()) return nullptr;
            nvrhi::BindingSetDesc sd;
            sd.addItem(nvrhi::BindingSetItem::ConstantBuffer(0, impl_->ui2dUbo));
            sd.addItem(nvrhi::BindingSetItem::Texture_SRV(1, txIt->second));
            sd.addItem(nvrhi::BindingSetItem::Sampler(2, impl_->linearSampler));
            nvrhi::BindingSetHandle created =
                impl_->nvrhiDevice->createBindingSet(sd, impl_->ui2dBindingLayout);
            if (!created) return nullptr;
            nvrhi::IBindingSet* raw = created.Get();
            impl_->ui2dBindingSets.emplace(texH.id, std::move(created));
            return raw;
        };

        std::vector<nvrhi::IBindingSet*> runBindings(desc.runCount, nullptr);
        for (uint32_t i = 0; i < desc.runCount; ++i) {
            runBindings[i] = getBindingSet(desc.runs[i].texture);
        }

        const auto t0 = std::chrono::steady_clock::now();
        impl_->uploadCmd->open();
        if (desc.clearTarget) {
            impl_->uploadCmd->clearTextureFloat(
                targetTex, nvrhi::AllSubresources,
                nvrhi::Color(desc.clearColor[0], desc.clearColor[1],
                             desc.clearColor[2], desc.clearColor[3]));
        }
        impl_->uploadCmd->writeBuffer(impl_->ui2dUbo, desc.viewProj, sizeof(float) * 16, 0);
        if (plainBytes > 0 && desc.plainVertices) {
            impl_->uploadCmd->writeBuffer(impl_->ui2dPlainVb, desc.plainVertices, plainBytes, 0);
        }
        if (boxBytes > 0 && desc.boxVertices) {
            impl_->uploadCmd->writeBuffer(impl_->ui2dBoxVb, desc.boxVertices, boxBytes, 0);
        }

        const nvrhi::Viewport fullVp(0.0f, float(desc.viewportW),
                                     0.0f, float(desc.viewportH),
                                     0.0f, 1.0f);
        const nvrhi::Rect fullScissor(0, int(desc.viewportW), 0, int(desc.viewportH));

        for (uint32_t i = 0; i < desc.runCount; ++i) {
            const RHI2DDrawRun& run = desc.runs[i];
            if (run.quadCount == 0 || !runBindings[i]) continue;
            nvrhi::IGraphicsPipeline* pso = run.isBox ? boxPso : plainPso;
            nvrhi::IBuffer* vb = run.isBox ? impl_->ui2dBoxVb.Get() : impl_->ui2dPlainVb.Get();
            const size_t stride = run.isBox ? sizeof(RHI2DBoxVertex) : sizeof(RHI2DPlainVertex);
            if (!pso || !vb) continue;

            nvrhi::Rect scissor = fullScissor;
            if (run.hasScissor) {
                const int minX = std::clamp<int>(run.scissorMinX, 0, int(desc.viewportW));
                const int minY = std::clamp<int>(run.scissorMinY, 0, int(desc.viewportH));
                const int maxX = std::clamp<int>(run.scissorMaxX, 0, int(desc.viewportW));
                const int maxY = std::clamp<int>(run.scissorMaxY, 0, int(desc.viewportH));
                if (maxX <= minX || maxY <= minY) continue;
                scissor = nvrhi::Rect(minX, maxX, minY, maxY);
            }

            nvrhi::GraphicsState gs;
            gs.setPipeline(pso)
              .setFramebuffer(fb)
              .setViewport(nvrhi::ViewportState().addViewport(fullVp).addScissorRect(scissor))
              .addBindingSet(runBindings[i])
              .addVertexBuffer(nvrhi::VertexBufferBinding()
                                   .setBuffer(vb)
                                   .setSlot(0)
                                   .setOffset(static_cast<uint64_t>(run.vertexOffset) * stride))
              .setIndexBuffer(nvrhi::IndexBufferBinding()
                                  .setBuffer(impl_->ui2dIb)
                                  .setFormat(nvrhi::Format::R32_UINT)
                                  .setOffset(0));
            impl_->uploadCmd->setGraphicsState(gs);

            nvrhi::DrawArguments da;
            da.setVertexCount(run.quadCount * 6u);
            impl_->uploadCmd->drawIndexed(da);
        }

        impl_->uploadCmd->close();
        impl_->nvrhiDevice->executeCommandList(impl_->uploadCmd);
        const auto t1 = std::chrono::steady_clock::now();
        impl_->lastGpuFrameMs += std::chrono::duration<float, std::milli>(t1 - t0).count();
        return !impl_->deviceLost.load();
    }

    bool NvrhiVulkanBackend::ExportTextureSharedHandle(RHITextureHandle tex,
                                                       uint64_t& outHandle,
                                                       uint64_t& outAllocationBytes) const {
        outHandle = 0;
        outAllocationBytes = 0;
#ifdef _WIN32
        if (!impl_->initialized || !impl_->hasExternalMemoryWin32 || !impl_->vkGetMemoryWin32HandleKHR) {
            return false;
        }
        auto it = impl_->externalTextures.find(tex.id);
        if (it == impl_->externalTextures.end()) return false;

        VkMemoryGetWin32HandleInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR;
        info.memory = it->second.memory;
        info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
        HANDLE h = nullptr;
        if (impl_->vkGetMemoryWin32HandleKHR(impl_->vkDevice, &info, &h) != VK_SUCCESS || !h) {
            return false;
        }
        outHandle = reinterpret_cast<uint64_t>(h);
        outAllocationBytes = it->second.allocBytes;
        return true;
#else
        (void)tex;
        return false;
#endif
    }

    void NvrhiVulkanBackend::WaitIdle() {
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->nvrhiDevice) return;
        const auto t0 = std::chrono::steady_clock::now();
        impl_->nvrhiDevice->waitForIdle();
        if (impl_->vkGraphicsQueue != VK_NULL_HANDLE) {
            const VkResult qr = vkQueueWaitIdle(impl_->vkGraphicsQueue);
            if (qr == VK_ERROR_DEVICE_LOST) {
                impl_->deviceLost.store(true);
                CSE_LOG_ERROR("RHI", "Vulkan GPU device lost (VK_ERROR_DEVICE_LOST / Windows TDR).");
                return;
            }
        }
        // Reclaim completed command buffers and NVRHI upload staging chunks every
        // frame so long-running Vulkan RT sessions maintain constant VRAM usage.
        impl_->nvrhiDevice->runGarbageCollection();
        const auto t1 = std::chrono::steady_clock::now();
        impl_->lastGpuFrameMs += std::chrono::duration<float, std::milli>(t1 - t0).count();
    }

    bool NvrhiVulkanBackend::ReadbackTextureRGBA8(RHITextureHandle tex,
                                                  uint32_t width,
                                                  uint32_t height,
                                                  std::vector<uint8_t>& outRGBA) {
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->uploadCmd || width == 0 || height == 0) return false;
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

    uint32_t NvrhiVulkanBackend::RegisterBindlessTexture(RHITextureHandle tex) {
        if (!impl_->initialized || impl_->deviceLost.load() || !impl_->bindlessTexTable) {
            return UINT32_MAX;
        }
        auto it = impl_->textures.find(tex.id);
        if (it == impl_->textures.end()) return UINT32_MAX;

        uint32_t slot = UINT32_MAX;
        if (!impl_->bindlessFreeSlots.empty()) {
            slot = impl_->bindlessFreeSlots.back();
            impl_->bindlessFreeSlots.pop_back();
        } else if (impl_->bindlessNextSlot < Impl::kMaxBindlessTextures) {
            slot = impl_->bindlessNextSlot++;
        } else {
            return UINT32_MAX;
        }

        if (!impl_->nvrhiDevice->writeDescriptorTable(
                impl_->bindlessTexTable,
                nvrhi::BindingSetItem::Texture_SRV(slot, it->second))) {
            impl_->bindlessFreeSlots.push_back(slot);
            return UINT32_MAX;
        }
        return slot;
    }

    void NvrhiVulkanBackend::UnregisterBindlessTexture(uint32_t slot) {
        if (!impl_ || slot >= Impl::kMaxBindlessTextures) return;
        if (impl_->nvrhiDevice && impl_->bindlessTexTable && !impl_->deviceLost.load()) {
            impl_->nvrhiDevice->writeDescriptorTable(
                impl_->bindlessTexTable, nvrhi::BindingSetItem::None(slot));
        }
        impl_->bindlessFreeSlots.push_back(slot);
    }

    namespace {
        void destroySwapchainObjects(VkDevice dev,
                                     VkSwapchainKHR& swapchain,
                                     std::vector<VkFramebuffer>& framebuffers,
                                     std::vector<VkImageView>& views,
                                     std::vector<VkImage>& images) {
            if (dev == VK_NULL_HANDLE) return;
            for (VkFramebuffer fb : framebuffers) {
                if (fb != VK_NULL_HANDLE) vkDestroyFramebuffer(dev, fb, nullptr);
            }
            framebuffers.clear();
            for (VkImageView v : views) {
                if (v != VK_NULL_HANDLE) vkDestroyImageView(dev, v, nullptr);
            }
            views.clear();
            images.clear();
            if (swapchain != VK_NULL_HANDLE) {
                vkDestroySwapchainKHR(dev, swapchain, nullptr);
                swapchain = VK_NULL_HANDLE;
            }
        }
    } // namespace

    bool NvrhiVulkanBackend::ResizeSwapchain(uint32_t width, uint32_t height, bool vsync) {
        if (!impl_->initialized || impl_->deviceLost.load() ||
            impl_->swapSurface == VK_NULL_HANDLE || width == 0 || height == 0) {
            return false;
        }
        vkDeviceWaitIdle(impl_->vkDevice);
        const VkFormat prevFormat = impl_->swapFormat;
        destroySwapchainObjects(impl_->vkDevice, impl_->swapchain,
                                impl_->swapFramebuffers, impl_->swapImageViews,
                                impl_->swapImages);

        VkSurfaceCapabilitiesKHR caps{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(impl_->vkPhysDev, impl_->swapSurface, &caps) != VK_SUCCESS) {
            return false;
        }

        uint32_t fmtCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(impl_->vkPhysDev, impl_->swapSurface, &fmtCount, nullptr);
        if (fmtCount == 0) return false;
        std::vector<VkSurfaceFormatKHR> fmts(fmtCount);
        vkGetPhysicalDeviceSurfaceFormatsKHR(impl_->vkPhysDev, impl_->swapSurface, &fmtCount, fmts.data());
        VkSurfaceFormatKHR chosenFmt = fmts[0];
        for (const auto& f : fmts) {
            if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
                f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                chosenFmt = f;
                break;
            }
        }
        impl_->swapFormat = chosenFmt.format;

        uint32_t pmCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(impl_->vkPhysDev, impl_->swapSurface, &pmCount, nullptr);
        std::vector<VkPresentModeKHR> modes(pmCount);
        if (pmCount > 0) {
            vkGetPhysicalDeviceSurfacePresentModesKHR(impl_->vkPhysDev, impl_->swapSurface, &pmCount, modes.data());
        }
        VkPresentModeKHR chosenMode = VK_PRESENT_MODE_FIFO_KHR;
        if (!vsync) {
            for (VkPresentModeKHR m : modes) {
                if (m == VK_PRESENT_MODE_MAILBOX_KHR) { chosenMode = m; break; }
            }
            if (chosenMode == VK_PRESENT_MODE_FIFO_KHR) {
                for (VkPresentModeKHR m : modes) {
                    if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) { chosenMode = m; break; }
                }
            }
        }
        impl_->swapVsync = vsync;

        VkExtent2D extent = caps.currentExtent;
        if (extent.width == UINT32_MAX || extent.width == 0 || extent.height == 0) {
            extent.width  = std::clamp(width,  caps.minImageExtent.width,  caps.maxImageExtent.width);
            extent.height = std::clamp(height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (extent.width == 0 || extent.height == 0) return false;
        impl_->swapExtent = extent;

        uint32_t imgCount = std::max(2u, caps.minImageCount + 1u);
        if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) {
            imgCount = caps.maxImageCount;
        }

        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) {
            usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        }

        VkSwapchainCreateInfoKHR sci{};
        sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        sci.surface = impl_->swapSurface;
        sci.minImageCount = imgCount;
        sci.imageFormat = chosenFmt.format;
        sci.imageColorSpace = chosenFmt.colorSpace;
        sci.imageExtent = extent;
        sci.imageArrayLayers = 1;
        sci.imageUsage = usage;
        sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        sci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
            ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
        sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        sci.presentMode = chosenMode;
        sci.clipped = VK_TRUE;

        if (vkCreateSwapchainKHR(impl_->vkDevice, &sci, nullptr, &impl_->swapchain) != VK_SUCCESS) {
            CSE_LOG_ERROR("RHI", "Vulkan: vkCreateSwapchainKHR failed");
            return false;
        }

        uint32_t actualCount = 0;
        vkGetSwapchainImagesKHR(impl_->vkDevice, impl_->swapchain, &actualCount, nullptr);
        impl_->swapImages.resize(actualCount);
        vkGetSwapchainImagesKHR(impl_->vkDevice, impl_->swapchain, &actualCount, impl_->swapImages.data());

        // Keep swapRenderPass stable across resizes (format unchanged) so native ImGui pipelines stay valid
        if (impl_->swapRenderPass != VK_NULL_HANDLE && prevFormat != impl_->swapFormat) {
            vkDestroyRenderPass(impl_->vkDevice, impl_->swapRenderPass, nullptr);
            impl_->swapRenderPass = VK_NULL_HANDLE;
        }
        if (impl_->swapRenderPass == VK_NULL_HANDLE) {
            VkAttachmentDescription colorAtt{};
            colorAtt.format = impl_->swapFormat;
            colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
            colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            colorAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            colorAtt.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

            VkAttachmentReference colorRef{};
            colorRef.attachment = 0;
            colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = &colorRef;

            VkSubpassDependency dep{};
            dep.srcSubpass = VK_SUBPASS_EXTERNAL;
            dep.dstSubpass = 0;
            dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dep.srcAccessMask = 0;
            dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

            VkRenderPassCreateInfo rpci{};
            rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpci.attachmentCount = 1;
            rpci.pAttachments = &colorAtt;
            rpci.subpassCount = 1;
            rpci.pSubpasses = &subpass;
            rpci.dependencyCount = 1;
            rpci.pDependencies = &dep;
            if (vkCreateRenderPass(impl_->vkDevice, &rpci, nullptr, &impl_->swapRenderPass) != VK_SUCCESS) {
                return false;
            }
        }

        impl_->swapImageViews.resize(actualCount, VK_NULL_HANDLE);
        impl_->swapFramebuffers.resize(actualCount, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < actualCount; ++i) {
            VkImageViewCreateInfo ivci{};
            ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            ivci.image = impl_->swapImages[i];
            ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
            ivci.format = impl_->swapFormat;
            ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            ivci.subresourceRange.levelCount = 1;
            ivci.subresourceRange.layerCount = 1;
            if (vkCreateImageView(impl_->vkDevice, &ivci, nullptr, &impl_->swapImageViews[i]) != VK_SUCCESS) {
                return false;
            }

            VkFramebufferCreateInfo fbci{};
            fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbci.renderPass = impl_->swapRenderPass;
            fbci.attachmentCount = 1;
            fbci.pAttachments = &impl_->swapImageViews[i];
            fbci.width = extent.width;
            fbci.height = extent.height;
            fbci.layers = 1;
            if (vkCreateFramebuffer(impl_->vkDevice, &fbci, nullptr, &impl_->swapFramebuffers[i]) != VK_SUCCESS) {
                return false;
            }
        }
        return true;
    }

    bool NvrhiVulkanBackend::CreateSwapchain(void* glfwWindow, uint32_t width, uint32_t height, bool vsync) {
        if (!impl_->initialized || impl_->deviceLost.load() || !glfwWindow || !impl_->hasSwapchainExt) {
            return false;
        }
        DestroySwapchain();

        if (glfwCreateWindowSurface(impl_->vkInstance, static_cast<GLFWwindow*>(glfwWindow),
                                    nullptr, &impl_->swapSurface) != VK_SUCCESS) {
            CSE_LOG_ERROR("RHI", "Vulkan: glfwCreateWindowSurface failed");
            return false;
        }

        VkBool32 presentSupported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(
            impl_->vkPhysDev, impl_->graphicsQueueFamily, impl_->swapSurface, &presentSupported);
        if (!presentSupported) {
            CSE_LOG_ERROR("RHI", "Vulkan: graphics queue family does not support surface presentation");
            DestroySwapchain();
            return false;
        }

        VkCommandPoolCreateInfo cpci{};
        cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        cpci.queueFamilyIndex = impl_->graphicsQueueFamily;
        if (vkCreateCommandPool(impl_->vkDevice, &cpci, nullptr, &impl_->swapCmdPool) != VK_SUCCESS) {
            DestroySwapchain();
            return false;
        }

        VkCommandBufferAllocateInfo cbai{};
        cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool = impl_->swapCmdPool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = Impl::kMaxSwapFrames;
        if (vkAllocateCommandBuffers(impl_->vkDevice, &cbai, impl_->swapCmdBufs) != VK_SUCCESS) {
            DestroySwapchain();
            return false;
        }

        VkSemaphoreCreateInfo semInfo{};
        semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        for (uint32_t i = 0; i < Impl::kMaxSwapFrames; ++i) {
            if (vkCreateSemaphore(impl_->vkDevice, &semInfo, nullptr, &impl_->swapImgAvail[i]) != VK_SUCCESS ||
                vkCreateSemaphore(impl_->vkDevice, &semInfo, nullptr, &impl_->swapRenderDone[i]) != VK_SUCCESS ||
                vkCreateFence(impl_->vkDevice, &fenceInfo, nullptr, &impl_->swapInFlight[i]) != VK_SUCCESS) {
                DestroySwapchain();
                return false;
            }
        }

        VkSamplerCreateInfo smci{};
        smci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        smci.magFilter = VK_FILTER_LINEAR;
        smci.minFilter = VK_FILTER_LINEAR;
        smci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        smci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        smci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        smci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        smci.maxLod = 1.0f;
        if (vkCreateSampler(impl_->vkDevice, &smci, nullptr, &impl_->swapUiSampler) != VK_SUCCESS) {
            DestroySwapchain();
            return false;
        }

        if (!ResizeSwapchain(std::max(1u, width), std::max(1u, height), vsync)) {
            DestroySwapchain();
            return false;
        }

        CSE_LOG_INFO("RHI", "Vulkan 1.3 Native Swapchain created (" +
                            std::to_string(impl_->swapExtent.width) + "x" +
                            std::to_string(impl_->swapExtent.height) + ", images=" +
                            std::to_string(impl_->swapImages.size()) + ", vsync=" +
                            (vsync ? "ON" : "OFF") + ")");
        return true;
    }

    void NvrhiVulkanBackend::DestroySwapchain() {
        if (!impl_) return;
        if (impl_->vkDevice != VK_NULL_HANDLE && !impl_->deviceLost.load()) {
            vkDeviceWaitIdle(impl_->vkDevice);
        }
        destroySwapchainObjects(impl_->vkDevice, impl_->swapchain,
                                impl_->swapFramebuffers, impl_->swapImageViews,
                                impl_->swapImages);
        if (impl_->vkDevice != VK_NULL_HANDLE) {
            if (impl_->swapRenderPass != VK_NULL_HANDLE) {
                vkDestroyRenderPass(impl_->vkDevice, impl_->swapRenderPass, nullptr);
                impl_->swapRenderPass = VK_NULL_HANDLE;
            }
            if (impl_->swapUiSampler != VK_NULL_HANDLE) {
                vkDestroySampler(impl_->vkDevice, impl_->swapUiSampler, nullptr);
                impl_->swapUiSampler = VK_NULL_HANDLE;
            }
            for (uint32_t i = 0; i < Impl::kMaxSwapFrames; ++i) {
                if (impl_->swapImgAvail[i] != VK_NULL_HANDLE)   vkDestroySemaphore(impl_->vkDevice, impl_->swapImgAvail[i], nullptr);
                if (impl_->swapRenderDone[i] != VK_NULL_HANDLE) vkDestroySemaphore(impl_->vkDevice, impl_->swapRenderDone[i], nullptr);
                if (impl_->swapInFlight[i] != VK_NULL_HANDLE)   vkDestroyFence(impl_->vkDevice, impl_->swapInFlight[i], nullptr);
                impl_->swapImgAvail[i] = VK_NULL_HANDLE;
                impl_->swapRenderDone[i] = VK_NULL_HANDLE;
                impl_->swapInFlight[i] = VK_NULL_HANDLE;
                impl_->swapCmdBufs[i] = VK_NULL_HANDLE;
            }
            if (impl_->swapCmdPool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(impl_->vkDevice, impl_->swapCmdPool, nullptr);
                impl_->swapCmdPool = VK_NULL_HANDLE;
            }
        }
        if (impl_->vkInstance != VK_NULL_HANDLE && impl_->swapSurface != VK_NULL_HANDLE) {
            vkDestroySurfaceKHR(impl_->vkInstance, impl_->swapSurface, nullptr);
            impl_->swapSurface = VK_NULL_HANDLE;
        }
        impl_->swapExtent = { 0, 0 };
        impl_->swapFrameIndex = 0;
        impl_->swapFrameActive = false;
    }

    bool NvrhiVulkanBackend::HasSwapchain() const {
        return impl_ && impl_->swapchain != VK_NULL_HANDLE;
    }

    bool NvrhiVulkanBackend::PresentTextureToSwapchain(RHITextureHandle srcTexture) {
        if (!impl_->initialized || impl_->deviceLost.load() || impl_->swapchain == VK_NULL_HANDLE) {
            return false;
        }
        auto texIt = impl_->textures.find(srcTexture.id);
        if (texIt == impl_->textures.end()) return false;
        const auto& srcDesc = texIt->second->getDesc();
        VkImage srcImg = static_cast<VkImage>(
            texIt->second->getNativeObject(nvrhi::ObjectTypes::VK_Image).pointer);
        if (srcImg == VK_NULL_HANDLE) return false;

        const uint32_t fi = impl_->swapFrameIndex;
        vkWaitForFences(impl_->vkDevice, 1, &impl_->swapInFlight[fi], VK_TRUE, UINT64_MAX);

        uint32_t imgIdx = 0;
        VkResult acq = vkAcquireNextImageKHR(
            impl_->vkDevice, impl_->swapchain, UINT64_MAX,
            impl_->swapImgAvail[fi], VK_NULL_HANDLE, &imgIdx);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            if (!ResizeSwapchain(impl_->swapExtent.width, impl_->swapExtent.height, impl_->swapVsync)) {
                return false;
            }
            acq = vkAcquireNextImageKHR(
                impl_->vkDevice, impl_->swapchain, UINT64_MAX,
                impl_->swapImgAvail[fi], VK_NULL_HANDLE, &imgIdx);
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            if (acq == VK_ERROR_DEVICE_LOST) impl_->deviceLost.store(true);
            return false;
        }

        vkResetFences(impl_->vkDevice, 1, &impl_->swapInFlight[fi]);
        VkCommandBuffer cmd = impl_->swapCmdBufs[fi];
        vkResetCommandBuffer(cmd, 0);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);

        VkImage dstImg = impl_->swapImages[imgIdx];

        VkImageMemoryBarrier preBarriers[2]{};
        // Ensure both compute RT writes and color-attachment 2D UI overlay writes
        // to srcImg are visible to the swapchain transfer blit.
        preBarriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        preBarriers[0].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        preBarriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        preBarriers[0].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        preBarriers[0].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        preBarriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        preBarriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        preBarriers[0].image = srcImg;
        preBarriers[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        // Transition swapchain image UNDEFINED -> TRANSFER_DST_OPTIMAL
        preBarriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        preBarriers[1].srcAccessMask = 0;
        preBarriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        preBarriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        preBarriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        preBarriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        preBarriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        preBarriers[1].image = dstImg;
        preBarriers[1].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, nullptr, 0, nullptr, 2, preBarriers);

        VkImageBlit blit{};
        blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        blit.srcOffsets[0]  = { 0, 0, 0 };
        blit.srcOffsets[1]  = { static_cast<int32_t>(srcDesc.width), static_cast<int32_t>(srcDesc.height), 1 };
        blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        blit.dstOffsets[0]  = { 0, 0, 0 };
        blit.dstOffsets[1]  = { static_cast<int32_t>(impl_->swapExtent.width), static_cast<int32_t>(impl_->swapExtent.height), 1 };

        vkCmdBlitImage(cmd,
                       srcImg, VK_IMAGE_LAYOUT_GENERAL,
                       dstImg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       1, &blit, VK_FILTER_LINEAR);

        VkImageMemoryBarrier postBarrier{};
        postBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        postBarrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        postBarrier.dstAccessMask = 0;
        postBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        postBarrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        postBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        postBarrier.image = dstImg;
        postBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, nullptr, 0, nullptr, 1, &postBarrier);

        vkEndCommandBuffer(cmd);

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &impl_->swapImgAvail[fi];
        si.pWaitDstStageMask = &waitStage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &impl_->swapRenderDone[fi];

        VkResult sub = vkQueueSubmit(impl_->vkGraphicsQueue, 1, &si, impl_->swapInFlight[fi]);
        if (sub != VK_SUCCESS) {
            if (sub == VK_ERROR_DEVICE_LOST) impl_->deviceLost.store(true);
            return false;
        }

        VkPresentInfoKHR pi{};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &impl_->swapRenderDone[fi];
        pi.swapchainCount = 1;
        pi.pSwapchains = &impl_->swapchain;
        pi.pImageIndices = &imgIdx;

        VkResult pres = vkQueuePresentKHR(impl_->vkGraphicsQueue, &pi);
        if (pres == VK_ERROR_DEVICE_LOST) {
            impl_->deviceLost.store(true);
            return false;
        }
        impl_->swapFrameIndex = (fi + 1u) % Impl::kMaxSwapFrames;
        return true;
    }

    bool NvrhiVulkanBackend::BeginSwapchainFrame(void*& outCmdBuf,
                                                 void*& outFramebuffer,
                                                 uint32_t& outWidth,
                                                 uint32_t& outHeight) {
        outCmdBuf = nullptr;
        outFramebuffer = nullptr;
        outWidth = outHeight = 0;
        if (!impl_->initialized || impl_->deviceLost.load() ||
            impl_->swapchain == VK_NULL_HANDLE || impl_->swapFrameActive) {
            return false;
        }

        const uint32_t fi = impl_->swapFrameIndex;
        vkWaitForFences(impl_->vkDevice, 1, &impl_->swapInFlight[fi], VK_TRUE, UINT64_MAX);

        uint32_t imgIdx = 0;
        VkResult acq = vkAcquireNextImageKHR(
            impl_->vkDevice, impl_->swapchain, UINT64_MAX,
            impl_->swapImgAvail[fi], VK_NULL_HANDLE, &imgIdx);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            if (!ResizeSwapchain(impl_->swapExtent.width, impl_->swapExtent.height, impl_->swapVsync)) {
                return false;
            }
            acq = vkAcquireNextImageKHR(
                impl_->vkDevice, impl_->swapchain, UINT64_MAX,
                impl_->swapImgAvail[fi], VK_NULL_HANDLE, &imgIdx);
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
            if (acq == VK_ERROR_DEVICE_LOST) impl_->deviceLost.store(true);
            return false;
        }

        vkResetFences(impl_->vkDevice, 1, &impl_->swapInFlight[fi]);
        VkCommandBuffer cmd = impl_->swapCmdBufs[fi];
        vkResetCommandBuffer(cmd, 0);

        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);

        VkClearValue clearVal{};
        clearVal.color.float32[0] = 0.06f;
        clearVal.color.float32[1] = 0.06f;
        clearVal.color.float32[2] = 0.07f;
        clearVal.color.float32[3] = 1.0f;

        VkRenderPassBeginInfo rpbi{};
        rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpbi.renderPass = impl_->swapRenderPass;
        rpbi.framebuffer = impl_->swapFramebuffers[imgIdx];
        rpbi.renderArea.offset = { 0, 0 };
        rpbi.renderArea.extent = impl_->swapExtent;
        rpbi.clearValueCount = 1;
        rpbi.pClearValues = &clearVal;
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);

        impl_->swapAcquiredImg = imgIdx;
        impl_->swapFrameActive = true;
        outCmdBuf = cmd;
        outFramebuffer = impl_->swapFramebuffers[imgIdx];
        outWidth = impl_->swapExtent.width;
        outHeight = impl_->swapExtent.height;
        return true;
    }

    bool NvrhiVulkanBackend::EndSwapchainFrame() {
        if (!impl_->initialized || !impl_->swapFrameActive) return false;
        const uint32_t fi = impl_->swapFrameIndex;
        VkCommandBuffer cmd = impl_->swapCmdBufs[fi];

        vkCmdEndRenderPass(cmd);
        vkEndCommandBuffer(cmd);

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.waitSemaphoreCount = 1;
        si.pWaitSemaphores = &impl_->swapImgAvail[fi];
        si.pWaitDstStageMask = &waitStage;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        si.signalSemaphoreCount = 1;
        si.pSignalSemaphores = &impl_->swapRenderDone[fi];

        VkResult sub = vkQueueSubmit(impl_->vkGraphicsQueue, 1, &si, impl_->swapInFlight[fi]);
        impl_->swapFrameActive = false;
        if (sub != VK_SUCCESS) {
            if (sub == VK_ERROR_DEVICE_LOST) impl_->deviceLost.store(true);
            return false;
        }

        VkPresentInfoKHR pi{};
        pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores = &impl_->swapRenderDone[fi];
        pi.swapchainCount = 1;
        pi.pSwapchains = &impl_->swapchain;
        pi.pImageIndices = &impl_->swapAcquiredImg;

        VkResult pres = vkQueuePresentKHR(impl_->vkGraphicsQueue, &pi);
        if (pres == VK_ERROR_DEVICE_LOST) {
            impl_->deviceLost.store(true);
            return false;
        }
        impl_->swapFrameIndex = (fi + 1u) % Impl::kMaxSwapFrames;
        return true;
    }

    bool NvrhiVulkanBackend::GetNativeVulkanInfo(RHIVulkanNativeInfo& outInfo) const {
        if (!impl_ || !impl_->initialized) return false;
        outInfo.instance            = impl_->vkInstance;
        outInfo.physicalDevice      = impl_->vkPhysDev;
        outInfo.device              = impl_->vkDevice;
        outInfo.graphicsQueue       = impl_->vkGraphicsQueue;
        outInfo.graphicsQueueFamily = impl_->graphicsQueueFamily;
        outInfo.swapchainRenderPass = impl_->swapRenderPass;
        outInfo.uiSampler           = impl_->swapUiSampler;
        outInfo.swapchainImageCount = static_cast<uint32_t>(std::max<size_t>(2u, impl_->swapImages.size()));
        outInfo.swapchainWidth      = impl_->swapExtent.width;
        outInfo.swapchainHeight     = impl_->swapExtent.height;
        return true;
    }

    void* NvrhiVulkanBackend::GetNativeVulkanImageView(RHITextureHandle tex) const {
        if (!impl_ || !impl_->initialized || !tex.IsValid()) return nullptr;
        auto cached = impl_->nativeViewCache.find(tex.id);
        if (cached != impl_->nativeViewCache.end()) return cached->second;

        auto it = impl_->textures.find(tex.id);
        if (it == impl_->textures.end()) return nullptr;
        VkImage img = static_cast<VkImage>(
            it->second->getNativeObject(nvrhi::ObjectTypes::VK_Image).pointer);
        if (img == VK_NULL_HANDLE) return nullptr;

        VkImageViewCreateInfo ivci{};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = img;
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = VK_FORMAT_R8G8B8A8_UNORM;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.layerCount = 1;

        VkImageView view = VK_NULL_HANDLE;
        if (vkCreateImageView(impl_->vkDevice, &ivci, nullptr, &view) != VK_SUCCESS) {
            return nullptr;
        }
        impl_->nativeViewCache.emplace(tex.id, view);
        return view;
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
