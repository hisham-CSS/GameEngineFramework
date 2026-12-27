# API: RHI

Verified: 2026-12-21 @ 5a3a55d

Reference for the graphics API interface, its backends, the render graph, the shader compiler and the Vulkan ray tracing renderer. All types are in namespace `MyCoreEngine`. Read [RHI and render graph](RHI-and-RenderGraph.md) first: several backends are stand-ins, and that page says which.

General rules:

- **Errors** are return values: an invalid handle, `false` or `nullptr`. Nothing here throws by design.
- **Threads:** use a backend and everything built on it from one thread. Only the registry locks.
- **Ownership:** handles are plain integers. Whoever creates a resource must destroy it before `Shutdown`.

## GraphicsAPI

Which API a backend uses.

**Header:** `Engine/src/rhi/RHITypes.h`

| Value | Number | Backend exists |
|---|---|---|
| `Null` | 0 | yes |
| `OpenGL` | 1 | yes |
| `Vulkan` | 2 | yes, optional at build time |
| `DX12` | 3 | no |
| `WebGPU` | 4 | stand-in only |

| Function | Description |
|---|---|
| `const char* GraphicsAPIName(GraphicsAPI api)` | Readable name |

## Handles

Typed integer references. Handles of different types do not convert to each other.

**Header:** `Engine/src/rhi/RHITypes.h`

| Symbol | Description |
|---|---|
| `RHIHandle` | Template. `id` is 0 when invalid |
| `RHIHandle::IsValid()` | True when `id` is not 0 |
| `RHIBufferHandle` | Buffer |
| `RHITextureHandle` | Texture |
| `RHIShaderHandle` | Shader stage |
| `RHIRenderTargetHandle` | Colour texture with optional depth |
| `RHIAccelStructHandle` | Ray tracing acceleration structure |
| `RHISamplerHandle` | Declared, but no interface method uses it |
| `RHIPipelineHandle` | Declared, but no interface method uses it |

The matching `Tag` structs, such as `RHIBufferTag`, exist only to make the types distinct.

## Enumerations

**Header:** `Engine/src/rhi/RHITypes.h`

`BufferUsage` values are bit flags for `RHIBufferDesc::usageFlags`.

| Value | Use |
|---|---|
| `BufferUsage::Vertex` | Vertex data |
| `BufferUsage::Index` | Index data |
| `BufferUsage::Uniform` | Constant buffer |
| `BufferUsage::Storage` | Structured buffer |
| `BufferUsage::Indirect` | Indirect arguments |
| `BufferUsage::AccelInput` | Input to an acceleration structure build |

| Texture format | Notes |
|---|---|
| `TextureFormat::RGBA8_UNORM` | Default |
| `TextureFormat::RGBA8_SRGB` | Colour maps |
| `TextureFormat::RGBA16F`, `TextureFormat::RGBA32F` | HDR |
| `TextureFormat::R8_UNORM` | One channel |
| `TextureFormat::DEPTH24`, `TextureFormat::DEPTH32F` | Depth |
| `TextureFormat::BC7_UNORM`, `TextureFormat::BC7_SRGB`, `TextureFormat::BC5_UNORM` | Block compressed. No backend uploads these correctly |

| Texture dimension | Notes |
|---|---|
| `TextureDimension::Tex2D` | Default, supported everywhere |
| `TextureDimension::TexCube`, `TextureDimension::Tex2DArray` | The OpenGL backend returns a handle with no storage |

| Shader stage | Notes |
|---|---|
| `ShaderStage::Vertex`, `ShaderStage::Fragment` | Raster stages |
| `ShaderStage::Compute` | Used by the Vulkan renderer |
| `ShaderStage::RayGen`, `ShaderStage::ClosestHit`, `ShaderStage::Miss`, `ShaderStage::AnyHit` | No backend can dispatch them |

| Shader format | Accepted by |
|---|---|
| `ShaderBytecodeFormat::GLSL` | OpenGL |
| `ShaderBytecodeFormat::SPIRV` | Vulkan |
| `ShaderBytecodeFormat::WGSL` | WebGPU stand-in |
| `ShaderBytecodeFormat::DXIL`, `ShaderBytecodeFormat::HLSL` | none |

| Resource state | Meaning |
|---|---|
| `ResourceState::Undefined` | Contents unknown |
| `ResourceState::RenderTarget` | Colour output |
| `ResourceState::DepthWrite`, `ResourceState::DepthRead` | Depth use |
| `ResourceState::ShaderRead` | Sampled or read |
| `ResourceState::UnorderedAccess` | Shader write |
| `ResourceState::CopySrc`, `ResourceState::CopyDst` | Copies |
| `ResourceState::Present` | Swapchain present |
| `ResourceState::AccelStructBuild`, `ResourceState::AccelStructRead` | Acceleration structures |
| `const char* ResourceStateName(ResourceState state)` | Readable name |

| Acceleration structure type | Meaning |
|---|---|
| `AccelStructType::BottomLevel` | Triangles |
| `AccelStructType::TopLevel` | Instances of bottom-level structures |

## Resource descriptions

**Header:** `Engine/src/rhi/RHITypes.h`

### RHIBufferDesc

| Field | Default | Description |
|---|---|---|
| `sizeBytes` | 0 | Size. 0 is rejected |
| `usageFlags` | `Vertex` | Combined `BufferUsage` bits |
| `structStride` | 0 | Element size for a structured buffer |
| `dynamic` | false | Updated often |
| `initialData` | null | `sizeBytes` bytes, read during the call |
| `debugName` | empty | Shown in debug tools |

### RHITextureDesc

| Field | Default | Description |
|---|---|---|
| `width`, `height` | 1 | Size in pixels |
| `mipLevels`, `arrayLayers` | 1 | Counts. Only mip 0 and layer 0 are filled |
| `format` | `RGBA8_UNORM` | Pixel format |
| `dimension` | `Tex2D` | Shape |
| `renderTarget` | false | Can be drawn to |
| `storage` | false | Can be written by compute |
| `exportSharedHandle` | false | Request shared memory. Vulkan on Windows, `RGBA8_UNORM` only |
| `initialData` | null | Tightly packed pixels, read during the call |
| `debugName` | empty | Shown in debug tools |

### RHIShaderDesc

| Field | Default | Description |
|---|---|---|
| `stage` | `Vertex` | Shader stage |
| `format` | `GLSL` | Must be one the backend accepts |
| `entryPoint` | `"main"` | Entry function |
| `bytecode` | empty | Binary, or source text as bytes |
| `debugName` | empty | Shown in debug tools |

### RHIRenderTargetDesc

| Field | Default | Description |
|---|---|---|
| `width`, `height` | 1 | Size in pixels |
| `colorFormat` | `RGBA16F` | Colour format |
| `withDepth` | true | Create a depth texture |
| `depthFormat` | `DEPTH24` | Depth format |
| `debugName` | empty | Shown in debug tools |

## Ray tracing and compute descriptions

**Header:** `Engine/src/rhi/RHITypes.h`

### RHIAccelStructDesc

| Field | Default | Description |
|---|---|---|
| `type` | `BottomLevel` | Level |
| `allowUpdate` | false | Permit in-place updates |
| `maxPrimitivesOrInstances` | 0 | Capacity. Set it for a top-level structure |
| `debugName` | empty | Shown in debug tools |

### RHIRayTracingInstance

| Field | Default | Description |
|---|---|---|
| `blas` | invalid | Geometry to place |
| `transform3x4` | identity | Row-major 3x4 matrix. `glm` matrices are column-major, so transpose |
| `instanceID` | 0 | Value the shader reads as the committed instance ID |
| `instanceMask` | `0xFF` | Tested against the ray's mask |

### RHIRayQueryDispatchDesc

Compute dispatch with an acceleration structure. Binding numbers are fixed.

| Field | Binding | Description |
|---|---|---|
| `computeShader` | | Shader to run |
| `outputTexture` | 0 | Writable texture |
| `tlas` | 1 | Scene |
| `uniformBuffer` | 2 | Constants |
| `storageBuffer0`, `storageBuffer1`, `storageBuffer2` | 3, 4, 5 | Read-only structured buffers |
| `sampledTexture0` | 6 | Texture. The sampler is at 7 |
| `sampledTexture1`, `sampledTexture2`, `sampledTexture3` | 8, 9, 10 | More textures |
| `outputTexture1` | 11 | Second writable texture |
| `useBindlessTextures` | set 1, 0 | Bind the global texture table. Default false |
| `groupsX`, `groupsY`, `groupsZ` | | Thread group counts. Default 1 |

### RHIComputeDispatchDesc

| Field | Binding | Description |
|---|---|---|
| `computeShader` | | Shader to run |
| `uav0`, `uav1` | 0, 1 | Writable textures |
| `ubo` | 2 | Constants |
| `srv0`, `srv1`, `srv2`, `srv3` | 3 to 6 | Textures. The sampler is at 7 |
| `groupsX`, `groupsY`, `groupsZ` | | Thread group counts. Default 1 |

### RHI2DPlainVertex, RHI2DBoxVertex, RHI2DDrawRun, and RHI2DOverlayPassDesc

Hardware-accelerated 2D overlay pass descriptors used by `Renderer2D::InitRHI` to composite UI
documents and `IGameMode::Draw` directly onto an RGBA8 render-target texture on Vulkan.

| Type | Fields |
|---|---|
| `RHI2DPlainVertex` | `pos[2]`, `uv[2]`, `color[4]` |
| `RHI2DBoxVertex` | `pos[2]`, `uv[2]`, `color[4]`, `local[2]`, `half[2]`, `border[4]`, `shape[2]` |
| `RHI2DDrawRun` | `isBox`, `texture`, `vertexOffset`, `quadCount`, `hasScissor`, `scissorMinX`, `scissorMinY`, `scissorMaxX`, `scissorMaxY` |
| `RHI2DOverlayPassDesc` | `targetTexture`, `viewportW`, `viewportH`, `viewProj[16]`, `clearTarget`, `clearColor[4]`, `plainVS`, `plainFS`, `boxVS`, `boxFS`, `plainVertices`, `plainVertexCount`, `boxVertices`, `boxVertexCount`, `runs`, `runCount` |

## Device information

**Header:** `Engine/src/rhi/RHITypes.h`

### RHICapabilities

| Field | Default | Description |
|---|---|---|
| `api` | `Null` | API in use |
| `deviceName` | `"Null Device"` | Adapter name |
| `maxTextureSize` | 4096 | Largest texture side |
| `vramBudgetMB` | 0 | Device memory |
| `supportsCompute` | false | Do not trust it on the WebGPU stand-in |
| `supportsBindless` | false | Texture table available |
| `supportsRayQuery` | false | Needed by `VulkanRayTracingRenderer` |
| `supportsRayTracingPipeline` | false | Describes the device. The interface cannot use it |
| `supportsMeshShaders` | false | Describes the device |
| `supportsTimestamps` | false | Describes the device. `LastGpuFrameMs` does not use them |

### RHIVulkanNativeInfo

Raw Vulkan objects as `void*`, for the ImGui Vulkan backend. The RHI keeps ownership.

| Field | Default |
|---|---|
| `instance`, `physicalDevice`, `device`, `graphicsQueue` | null |
| `graphicsQueueFamily` | 0 |
| `swapchainRenderPass`, `uiSampler` | null |
| `swapchainImageCount` | 2 |
| `swapchainWidth`, `swapchainHeight` | 0 |

## IRHIBackend

The interface each backend implements.

**Header:** `Engine/src/rhi/IRHIBackend.h`

### Lifecycle and resources

Every backend implements these.

| Method | Description |
|---|---|
| `const char* Name() const` | Registry name |
| `GraphicsAPI API() const` | API in use |
| `bool Initialize()` | Create the device. OpenGL needs a current context first |
| `void Shutdown()` | Release everything |
| `bool IsInitialized() const` | State |
| `const RHICapabilities& Capabilities() const` | Valid after `Initialize` |
| `RHIBufferHandle CreateBuffer(const RHIBufferDesc& desc)` | Invalid on failure |
| `void DestroyBuffer(RHIBufferHandle handle)` | Ignores unknown handles |
| `bool UpdateBuffer(RHIBufferHandle handle, std::size_t offsetBytes, const void* data, std::size_t sizeBytes)` | Copies data in |
| `RHITextureHandle CreateTexture(const RHITextureDesc& desc)` | Contents can only be supplied here |
| `void DestroyTexture(RHITextureHandle handle)` | |
| `RHIShaderHandle CreateShader(const RHIShaderDesc& desc)` | Fails if the format is not accepted |
| `void DestroyShader(RHIShaderHandle handle)` | |
| `RHIRenderTargetHandle CreateRenderTarget(const RHIRenderTargetDesc& desc)` | Creates its textures too |
| `void DestroyRenderTarget(RHIRenderTargetHandle handle)` | Also destroys those textures |
| `RHITextureHandle GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const` | |
| `RHITextureHandle GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const` | Invalid without depth |
| `std::size_t LiveResourceCount() const` | Useful for leak checks |

### Compute and ray tracing

The default bodies return failure. Only the Vulkan backend overrides them.

| Method | Description |
|---|---|
| `RHIAccelStructHandle CreateAccelerationStructure(const RHIAccelStructDesc&)` | |
| `void DestroyAccelerationStructure(RHIAccelStructHandle)` | |
| `bool BuildBottomLevelAS(RHIAccelStructHandle, RHIBufferHandle, uint32_t, uint32_t, RHIBufferHandle, uint32_t, bool)` | Structure, vertex buffer, vertex count, stride, then optional index buffer, index count and in-place update flag |
| `bool BuildTopLevelAS(RHIAccelStructHandle, const std::vector<RHIRayTracingInstance>&)` | |
| `bool DispatchRayQueryCompute(const RHIRayQueryDispatchDesc&)` | Submits work. Does not wait |
| `bool DispatchCompute(const RHIComputeDispatchDesc&)` | Submits work. Does not wait |
| `bool Execute2DOverlayPass(const RHI2DOverlayPassDesc&)` | Composites batched 2D UI and game-mode quads onto `targetTexture` with hardware alpha blending and top-left scissor rects |
| `bool ReadbackTextureRGBA8(RHITextureHandle, uint32_t, uint32_t, std::vector<uint8_t>&)` | Blocks until the pixels are on the CPU |
| `bool ExportTextureSharedHandle(RHITextureHandle, uint64_t&, uint64_t&) const` | OS handle and allocation size. The caller owns the OS handle |
| `void WaitIdle()` | Blocks until the GPU is idle |
| `bool IsDeviceLost() const` | After a loss, recreate the backend |
| `uint32_t RegisterBindlessTexture(RHITextureHandle)` | Table slot, or `UINT32_MAX` on failure |
| `void UnregisterBindlessTexture(uint32_t)` | Free the slot |

### Presentation

| Method | Description |
|---|---|
| `bool CreateSwapchain(void*, uint32_t, uint32_t, bool)` | `GLFWwindow*`, size, vsync. The window must have no GL context |
| `bool ResizeSwapchain(uint32_t, uint32_t, bool)` | Also applies a vsync change |
| `void DestroySwapchain()` | Call before `Shutdown` |
| `bool HasSwapchain() const` | |
| `bool PresentTextureToSwapchain(RHITextureHandle)` | Scale a texture to the window and present it |
| `bool BeginSwapchainFrame(void*&, void*&, uint32_t&, uint32_t&)` | Start a render pass and return the command buffer, framebuffer and size |
| `bool EndSwapchainFrame()` | Finish and present |
| `bool GetNativeVulkanInfo(RHIVulkanNativeInfo&) const` | |
| `void* GetNativeVulkanImageView(RHITextureHandle) const` | For RGBA8 textures only |

### Frame and debugging

| Method | Description |
|---|---|
| `void BeginFrame()` | Start of frame |
| `void EndFrame()` | End of frame, releases finished resources |
| `float LastGpuFrameMs() const` | CPU time around submit and wait, despite the name |
| `uint64_t NativeTextureHandle(RHITextureHandle) const` | GL texture id on the OpenGL backend |

## Backends

Backend classes are created through the registry. Their headers contain no SDK types.

**Headers:** `Engine/src/rhi/NullRHIBackend.h`, `Engine/src/rhi/opengl/OpenGLRHIBackend.h`, `Engine/src/rhi/webgpu/WebGPURHIBackend.h`, `Engine/src/rhi/nvrhi/NvrhiVulkanBackend.h`

| Class | Registry name | Behaviour |
|---|---|---|
| `NullRHIBackend` | `Null` | Tracks handles only. Header-only, good for tests |
| `OpenGLRHIBackend` | `OpenGL` | Real buffers, 2D textures, shader stages and framebuffers. Needs a current GL context |
| `WebGPURHIBackend` | `WebGPU` | Keeps data in RAM. No GPU work |
| `NvrhiVulkanBackend` | `Vulkan` | Full implementation. Compiled only with `CSE_ENABLE_NVRHI` |

## Backend registry

**Header:** `Engine/src/rhi/RHIBackendRegistry.h`

| Symbol | Description |
|---|---|
| `RHIBackendFactory` | Function returning a new backend |
| `void RegisterRHIBackend(const std::string& name, RHIBackendFactory factory)` | Add or replace. Empty names and factories are ignored |
| `std::unique_ptr<IRHIBackend> CreateRHIBackend(const std::string& name)` | Not yet initialised. Null if unknown |
| `std::vector<std::string> RegisteredRHIBackends()` | Names |
| `std::string DefaultRHIBackendName()` | First registered of Vulkan, DX12, WebGPU, OpenGL, Null. Can name the WebGPU stand-in |
| `void RegisterBuiltinRHIBackends()` | Register the compiled-in backends. Safe to repeat |

```cpp
#include "rhi/RHIBackendRegistry.h"

bool HasRayQuery() {
    using namespace MyCoreEngine;
    RegisterBuiltinRHIBackends();
    auto rhi = CreateRHIBackend("Vulkan");
    if (!rhi || !rhi->Initialize()) return false;
    const bool ok = rhi->Capabilities().supportsRayQuery;
    rhi->Shutdown();
    return ok;
}
```

## RenderGraph

Orders passes from declared reads and writes. It plans only. See [its limits](RHI-and-RenderGraph.md#the-render-graph).

**Header:** `Engine/src/rhi/RenderGraph.h`

| Symbol | Description |
|---|---|
| `RenderGraph::SetupFn` | Callback that declares accesses. Runs inside `AddPass` |
| `RenderGraph::ExecuteFn` | Callback that does the work |
| `void Reset()` | Remove all passes and resources |
| `RGResourceHandle CreateTexture(const std::string& name, const RHITextureDesc& desc)` | Declare a transient resource. Allocates nothing |
| `RGResourceHandle ImportTexture(const std::string& name, RHITextureHandle externalHandle, ResourceState initialState)` | Declare an existing texture |
| `void AddPass(const std::string& name, SetupFn setup, ExecuteFn execute)` | Add a pass |
| `void MarkOutput(RGResourceHandle res)` | Keep the passes that produce this resource |
| `bool Compile(std::string* errorOut)` | False on a cycle |
| `void Execute(IRHIBackend& rhi)` | Run surviving callbacks in order |
| `const std::vector<std::string>& CompiledPassOrder() const` | Names in execution order |
| `const std::vector<RGPassTiming>& LastTimings() const` | CPU times from the last `Execute` |
| `const std::vector<RGResourceLifetime>& ResourceLifetimes() const` | First and last use |
| `const std::vector<RGBarrier>& BarriersBeforePass(std::size_t execIndex) const` | Planned state changes |
| `std::size_t TotalBarriers() const` | Count |

### RGPassBuilder

| Method | Description |
|---|---|
| `RGResourceHandle Read(RGResourceHandle res, ResourceState state)` | Default state `ShaderRead` |
| `RGResourceHandle Write(RGResourceHandle res, ResourceState state)` | Default state `RenderTarget` |
| `void SetSideEffect(bool hasSideEffect)` | Never cull this pass |

### Graph data

| Type and fields | Description |
|---|---|
| `RGResourceHandle::index` | Graph index. Invalid by default |
| `RGResourceHandle::IsValid()` | |
| `RGBarrier::resource`, `RGBarrier::resourceName` | What changes |
| `RGBarrier::before`, `RGBarrier::after` | States |
| `RGPassTiming::passName`, `RGPassTiming::cpuMs` | Callback time |
| `RGPassTiming::culled`, `RGPassTiming::barriers` | Status and planned barriers |
| `RGResourceLifetime::resource`, `RGResourceLifetime::name` | Which resource |
| `RGResourceLifetime::imported` | From `ImportTexture` |
| `RGResourceLifetime::firstPass`, `RGResourceLifetime::lastPass` | Execution indices, or -1 if unused |

[RHI and render graph](RHI-and-RenderGraph.md#example) has a complete example.

## ShaderCompiler

Compiles Slang source in-process. Each call creates a new compiler session and nothing is cached, so compile at load time.

**Header:** `Engine/src/rhi/ShaderCompiler.h`

| Method | Description |
|---|---|
| `static bool IsAvailable()` | False when built without Slang |
| `static ShaderCompileResult Compile(const ShaderCompileRequest& req)` | Compile source text |
| `static ShaderCompileResult CompileFile(const std::string& filePath, const std::string& entryPoint, ShaderStage stage, ShaderBytecodeFormat target)` | Read and compile a file. No include paths are set |

### ShaderCompileRequest

| Field | Default | Description |
|---|---|---|
| `sourceName` | `"shader.slang"` | Name used in messages |
| `sourceCode` | empty | Slang text |
| `entryPoint` | `"main"` | Entry function |
| `stage` | `Vertex` | Stage |
| `target` | `SPIRV` | Output. `WGSL` always fails |
| `searchPaths` | empty | Import directories |
| `defines` | empty | Preprocessor name and value pairs |

### ShaderCompileResult

| Field | Default | Description |
|---|---|---|
| `ok` | false | Success |
| `format` | `SPIRV` | Format of `bytecode` |
| `bytecode` | empty | Binary, or text for text targets |
| `diagnostics` | empty | Errors and warnings |
| `parameters` | empty | Reflected bindings |

### ShaderParamReflection

| Field | Default | Description |
|---|---|---|
| `name` | empty | Parameter name |
| `binding` | 0 | Binding index |
| `space` | 0 | Descriptor set |

```cpp
#include "rhi/IRHIBackend.h"
#include "rhi/ShaderCompiler.h"
#include <cstdio>

using namespace MyCoreEngine;

RHIShaderHandle LoadCompute(IRHIBackend& rhi, const std::string& path) {
    const ShaderCompileResult r = ShaderCompiler::CompileFile(
        path, "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
    if (!r.ok) {
        std::printf("%s\n", r.diagnostics.c_str());
        return {};
    }
    RHIShaderDesc desc;
    desc.stage = ShaderStage::Compute;
    desc.format = r.format;
    desc.entryPoint = "CSMain";
    desc.bytecode = r.bytecode;
    return rhi.CreateShader(desc);
}
```

## VulkanRayTracingRenderer

Ray traces a `Scene`. Not copyable. See [Vulkan ray tracing](Vulkan-Ray-Tracing.md) for how it works and a full example.

**Header:** `Engine/src/rhi/VulkanRayTracingRenderer.h`

| Method | Description |
|---|---|
| `bool Initialize(IRHIBackend* rhi, const std::string& shaderPath, const std::string& denoiseShaderPath)` | Borrows an initialised backend with ray query support. Compiles both shaders. The paths default to the shipped files under `Exported/Shaders/` |
| `void Shutdown()` | Call before the backend shuts down |
| `bool IsInitialized() const` | |
| `bool RenderSceneToGpu(Scene& scene, const RTCameraParams& camera, uint32_t width, uint32_t height, float timeSeconds)` | Render, then wait for the GPU. Calls `Scene::UpdateTransforms` |
| `bool RenderScene(Scene& scene, const RTCameraParams& camera, uint32_t width, uint32_t height, float timeSeconds, std::vector<uint8_t>& outRGBA)` | Same, then copy out top-down RGBA8 |
| `RHITextureHandle OutputTexture() const` | Owned by the renderer. Replaced on resize |
| `uint64_t OutputTextureVersion() const` | Increases when the output texture is recreated |
| `bool GetOutputSharedHandle(uint64_t& outHandle, uint64_t& outAllocBytes, uint32_t& outW, uint32_t& outH) const` | OS memory handle. False where sharing is not available |
| `void ResetTemporalHistory()` | Call after a camera cut |
| `uint32_t LastInstanceCount() const` | Instances in the last frame |
| `uint32_t LastActiveLightCount() const` | Punctual lights plus one for the sun |
| `uint32_t BindlessTextureCount() const` | Textures loaded |
| `uint32_t SkinnedEntityCount() const` | Entities with their own posed geometry |
| `float LastGpuMs() const` | See `LastGpuFrameMs` above: not a GPU timer |
| `bool HasHdrEnvironment() const` | An HDRi is loaded |
| `const std::string& LastError() const` | Reason for the last failure |

### RTCameraParams

| Field | Default | Description |
|---|---|---|
| `position` | (0, 3, -6) | World position |
| `forward`, `right`, `up` | looking along +Z | Camera axes. Normalised for you |
| `fovDeg` | 60 | Vertical field of view, clamped to 15..120 |
| `orthographic` | false | Parallel projection |
| `orthoHalfHeight` | 10 | Half the visible height when orthographic |
| `enableReflections` | true | One reflection bounce |
| `enableRtao` | true | Ambient occlusion ray |
| `enableSoftShadows` | true | Jittered shadow rays |
| `enableTemporalDenoise` | true | Reuse the last frame |
| `enableSpatialDenoise` | true | Edge-aware 3x3 blur |
| `exposure` | 1 | Multiplied by `PostFX().exposure`. Hosts leave it at 1 |

## Related pages

- [RHI and render graph](RHI-and-RenderGraph.md), [Vulkan ray tracing](Vulkan-Ray-Tracing.md)
- [API: Rendering](API-Rendering.md), [Backend seams](Backend-Seams.md)
