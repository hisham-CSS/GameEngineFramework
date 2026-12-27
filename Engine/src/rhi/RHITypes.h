#pragma once
// Backend-agnostic Render Hardware Interface (RHI) vocabulary types.
//
// Zero OpenGL, Vulkan, DX12, WebGPU, or NVRHI headers appear here. Every GPU
// resource crosses the engine boundary as a strongly typed opaque handle so
// backends remain strictly isolated (mirroring IPhysicsBackend / IAudioBackend).

#include "../core/Core.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace MyCoreEngine {

    enum class GraphicsAPI : uint8_t {
        Null   = 0,
        OpenGL = 1,
        Vulkan = 2,
        DX12   = 3,
        WebGPU = 4
    };

    ENGINE_API const char* GraphicsAPIName(GraphicsAPI api);

    template <typename Tag>
    struct RHIHandle {
        uint64_t id = 0;
        constexpr bool IsValid() const { return id != 0; }
        constexpr bool operator==(const RHIHandle& o) const { return id == o.id; }
        constexpr bool operator!=(const RHIHandle& o) const { return id != o.id; }
    };

    struct RHIBufferTag {};
    struct RHITextureTag {};
    struct RHISamplerTag {};
    struct RHIShaderTag {};
    struct RHIPipelineTag {};
    struct RHIRenderTargetTag {};
    struct RHIAccelStructTag {};

    using RHIBufferHandle       = RHIHandle<RHIBufferTag>;
    using RHITextureHandle      = RHIHandle<RHITextureTag>;
    using RHISamplerHandle      = RHIHandle<RHISamplerTag>;
    using RHIShaderHandle       = RHIHandle<RHIShaderTag>;
    using RHIPipelineHandle     = RHIHandle<RHIPipelineTag>;
    using RHIRenderTargetHandle = RHIHandle<RHIRenderTargetTag>;
    using RHIAccelStructHandle  = RHIHandle<RHIAccelStructTag>;

    enum class BufferUsage : uint32_t {
        Vertex   = 1u << 0,
        Index    = 1u << 1,
        Uniform  = 1u << 2,
        Storage  = 1u << 3,
        Indirect = 1u << 4,
        AccelInput = 1u << 5
    };

    enum class TextureFormat : uint8_t {
        RGBA8_UNORM = 0,
        RGBA8_SRGB,
        RGBA16F,
        RGBA32F,
        R8_UNORM,
        DEPTH24,
        DEPTH32F,
        BC7_UNORM,
        BC7_SRGB,
        BC5_UNORM
    };

    enum class TextureDimension : uint8_t {
        Tex2D = 0,
        TexCube,
        Tex2DArray
    };

    enum class ShaderStage : uint8_t {
        Vertex = 0,
        Fragment,
        Compute,
        RayGen,
        ClosestHit,
        Miss,
        AnyHit
    };

    enum class ShaderBytecodeFormat : uint8_t {
        GLSL = 0,
        SPIRV,
        DXIL,
        WGSL,
        HLSL
    };

    // Resource usage states tracked by RenderGraph to emit exact barriers on
    // Vulkan/DX12/NVRHI and no-op cleanly on OpenGL/Null.
    enum class ResourceState : uint8_t {
        Undefined = 0,
        RenderTarget,
        DepthWrite,
        DepthRead,
        ShaderRead,
        UnorderedAccess,
        CopySrc,
        CopyDst,
        Present,
        AccelStructBuild,
        AccelStructRead
    };

    ENGINE_API const char* ResourceStateName(ResourceState state);

    enum class AccelStructType : uint8_t {
        BottomLevel = 0,
        TopLevel    = 1
    };

    struct RHIBufferDesc {
        std::size_t sizeBytes = 0;
        uint32_t    usageFlags = static_cast<uint32_t>(BufferUsage::Vertex);
        uint32_t    structStride = 0; // non-zero for StructuredBuffer SRV/UAV
        bool        dynamic = false;
        const void* initialData = nullptr;
        std::string debugName;
    };

    struct RHITextureDesc {
        uint32_t         width = 1;
        uint32_t         height = 1;
        uint32_t         mipLevels = 1;
        uint32_t         arrayLayers = 1;
        TextureFormat    format = TextureFormat::RGBA8_UNORM;
        TextureDimension dimension = TextureDimension::Tex2D;
        bool             renderTarget = false;
        bool             storage = false;
        bool             exportSharedHandle = false; // Win32/FD external memory for zero-readback interop
        const void*      initialData = nullptr;
        std::string      debugName;
    };

    struct RHIShaderDesc {
        ShaderStage          stage = ShaderStage::Vertex;
        ShaderBytecodeFormat format = ShaderBytecodeFormat::GLSL;
        std::string          entryPoint = "main";
        std::vector<uint8_t> bytecode;
        std::string          debugName;
    };

    struct RHIRenderTargetDesc {
        uint32_t      width = 1;
        uint32_t      height = 1;
        TextureFormat colorFormat = TextureFormat::RGBA16F;
        bool          withDepth = true;
        TextureFormat depthFormat = TextureFormat::DEPTH24;
        std::string   debugName;
    };

    struct RHIAccelStructDesc {
        AccelStructType type = AccelStructType::BottomLevel;
        bool            allowUpdate = false; // true for skinned BLAS refit / TLAS
        uint32_t        maxPrimitivesOrInstances = 0;
        std::string     debugName;
    };

    // Row-major 3x4 affine instance transform for TLAS builds.
    struct RHIRayTracingInstance {
        RHIAccelStructHandle blas{};
        float                transform3x4[12] = {
            1.f, 0.f, 0.f, 0.f,
            0.f, 1.f, 0.f, 0.f,
            0.f, 0.f, 1.f, 0.f
        };
        uint32_t             instanceID = 0;
        uint8_t              instanceMask = 0xFF;
    };

    struct RHIRayQueryDispatchDesc {
        RHIShaderHandle      computeShader{};
        RHITextureHandle     outputTexture{};    // binding 0 (Texture_UAV)
        RHIAccelStructHandle tlas{};             // binding 1 (RayTracingAccelStruct)
        RHIBufferHandle      uniformBuffer{};    // binding 2 (ConstantBuffer, optional)
        RHIBufferHandle      storageBuffer0{};   // binding 3 (StructuredBuffer_SRV, optional)
        RHIBufferHandle      storageBuffer1{};   // binding 4 (StructuredBuffer_SRV, optional)
        RHIBufferHandle      storageBuffer2{};   // binding 5 (StructuredBuffer_SRV, optional)
        RHITextureHandle     sampledTexture0{};  // binding 6 (Texture_SRV) + binding 7 (Sampler)
        RHITextureHandle     sampledTexture1{};  // binding 8 (Texture_SRV, optional - e.g. NormalAtlas)
        RHITextureHandle     sampledTexture2{};  // binding 9 (Texture_SRV, optional - e.g. OrmAtlas)
        RHITextureHandle     sampledTexture3{};  // binding 10 (Texture_SRV, optional - e.g. HDRI EnvMap)
        RHITextureHandle     outputTexture1{};   // binding 11 (Texture_UAV, optional - e.g. GBuffer)
        bool                 useBindlessTextures = false; // binds global Texture2D[] table at set=1, binding=0
        uint32_t             groupsX = 1;
        uint32_t             groupsY = 1;
        uint32_t             groupsZ = 1;
    };

    // General compute dispatch (temporal denoiser, spatial filters, post-process).
    struct RHIComputeDispatchDesc {
        RHIShaderHandle  computeShader{};
        RHITextureHandle uav0{};       // binding 0 (Texture_UAV)
        RHITextureHandle uav1{};       // binding 1 (Texture_UAV, optional)
        RHIBufferHandle  ubo{};        // binding 2 (ConstantBuffer, optional)
        RHITextureHandle srv0{};       // binding 3 (Texture_SRV, optional)
        RHITextureHandle srv1{};       // binding 4 (Texture_SRV, optional)
        RHITextureHandle srv2{};       // binding 5 (Texture_SRV, optional)
        RHITextureHandle srv3{};       // binding 6 (Texture_SRV, optional)
        uint32_t         groupsX = 1;
        uint32_t         groupsY = 1;
        uint32_t         groupsZ = 1;
    };

    // Hardware-accelerated 2D overlay pass descriptors (used by Renderer2D on
    // Vulkan/RHI backends to composite in-game UI documents and IGameMode
    // overlays directly onto a render-target texture without OpenGL).
    struct RHI2DPlainVertex {
        float pos[2]   = { 0.f, 0.f };
        float uv[2]    = { 0.f, 0.f };
        float color[4] = { 1.f, 1.f, 1.f, 1.f };
    };

    struct RHI2DBoxVertex {
        float pos[2]    = { 0.f, 0.f };
        float uv[2]     = { 0.f, 0.f };
        float color[4]  = { 1.f, 1.f, 1.f, 1.f };
        float local[2]  = { 0.f, 0.f };
        float half[2]   = { 0.f, 0.f };
        float border[4] = { 0.f, 0.f, 0.f, 0.f };
        float shape[2]  = { 0.f, 0.f };
    };

    struct RHI2DDrawRun {
        bool             isBox = false;
        RHITextureHandle texture{};
        uint32_t         vertexOffset = 0; // first vertex in plainVertices or boxVertices
        uint32_t         quadCount = 0;    // draws quadCount * 6 indices
        bool             hasScissor = false;
        int32_t          scissorMinX = 0;
        int32_t          scissorMinY = 0;
        int32_t          scissorMaxX = 0;
        int32_t          scissorMaxY = 0;
    };

    struct RHI2DOverlayPassDesc {
        RHITextureHandle        targetTexture{}; // RGBA8_UNORM with renderTarget = true
        uint32_t                viewportW = 0;
        uint32_t                viewportH = 0;
        float                   viewProj[16] = {};
        bool                    clearTarget = false;
        float                   clearColor[4] = { 0.f, 0.f, 0.f, 1.f };
        RHIShaderHandle         plainVS{};
        RHIShaderHandle         plainFS{};
        RHIShaderHandle         boxVS{};
        RHIShaderHandle         boxFS{};
        const RHI2DPlainVertex* plainVertices = nullptr;
        uint32_t                plainVertexCount = 0;
        const RHI2DBoxVertex*   boxVertices = nullptr;
        uint32_t                boxVertexCount = 0;
        const RHI2DDrawRun*     runs = nullptr;
        uint32_t                runCount = 0;
    };

    struct ENGINE_API RHICapabilities {
        GraphicsAPI api = GraphicsAPI::Null;
        std::string deviceName = "Null Device";
        uint32_t    maxTextureSize = 4096;
        uint32_t    vramBudgetMB = 0;
        bool        supportsCompute = false;
        bool        supportsBindless = false;
        bool        supportsRayQuery = false;
        bool        supportsRayTracingPipeline = false;
        bool        supportsMeshShaders = false;
        bool        supportsTimestamps = false;
    };

    // Opaque Vulkan 1.3 handles exposed for native swapchain UI integration
    // (e.g. imgui_impl_vulkan in Editor) without leaking vulkan.h into Engine.dll headers.
    struct RHIVulkanNativeInfo {
        void*    instance = nullptr;
        void*    physicalDevice = nullptr;
        void*    device = nullptr;
        void*    graphicsQueue = nullptr;
        uint32_t graphicsQueueFamily = 0;
        void*    swapchainRenderPass = nullptr;
        void*    uiSampler = nullptr;
        uint32_t swapchainImageCount = 2;
        uint32_t swapchainWidth = 0;
        uint32_t swapchainHeight = 0;
    };

} // namespace MyCoreEngine
