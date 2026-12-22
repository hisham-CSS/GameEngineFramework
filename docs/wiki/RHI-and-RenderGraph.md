# RHI and render graph

Verified: 2026-12-21 @ 5a3a55d

The rendering hardware interface (RHI) is a C++ interface over graphics APIs, with interchangeable backends chosen by name. Today it has one real consumer, the [Vulkan ray tracing renderer](Vulkan-Ray-Tracing.md), and one complete backend, Vulkan. The render graph and three of the four backends exist and are tested, but nothing on screen depends on them.

## What is really connected

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    GLR["Renderer<br/>OpenGL, 11 passes"] -->|"direct calls"| GL["OpenGL 3.3"]
    VRT["VulkanRayTracingRenderer"] --> IF["IRHIBackend"]
    IF --> VK["Vulkan backend<br/>NVRHI"]
    VK --> V["Vulkan 1.3"]
    IF -.-> OGL["OpenGL backend"]
    IF -.-> NUL["Null backend"]
    IF -.-> WEB["WebGPU backend"]
    SL["ShaderCompiler<br/>Slang"] -->|"SPIR-V"| VRT
    RG["RenderGraph"] -.->|"tests only"| IF
```

Solid lines run in the shipped programs. Dashed lines compile and have tests, but no renderer uses them.

**The OpenGL renderer does not go through the RHI.** `Engine/src/core/Renderer.cpp` and its passes call `gl*` functions directly. Choosing the `OpenGL` RHI backend does not change how it draws.

## Where the code is

| File | Role |
|---|---|
| `Engine/src/rhi/RHITypes.h` | Handles, enums, descriptions, capabilities |
| `Engine/src/rhi/IRHIBackend.h` | The interface |
| `Engine/src/rhi/RHIBackendRegistry.cpp` | Name to factory |
| `Engine/src/rhi/NullRHIBackend.h` | Handle bookkeeping only |
| `Engine/src/rhi/opengl/OpenGLRHIBackend.cpp` | OpenGL resources |
| `Engine/src/rhi/webgpu/WebGPURHIBackend.cpp` | In-memory stand-in |
| `Engine/src/rhi/nvrhi/NvrhiVulkanBackend.cpp` | Vulkan through NVRHI |
| `Engine/src/rhi/RenderGraph.cpp` | Pass ordering and barrier planning |
| `Engine/src/rhi/ShaderCompiler.cpp`, `Engine/src/rhi/SlangShaderCompiler.cpp` | Slang front end |

## The interface

`IRHIBackend` hands out typed integer handles. A handle with `id == 0` is invalid. There are no exceptions: a call that fails returns an invalid handle or `false`.

```mermaid
classDiagram
    class IRHIBackend {
        <<abstract>>
        +Initialize() bool
        +Capabilities()
        +CreateBuffer(desc)
        +CreateTexture(desc)
        +CreateShader(desc)
        +CreateRenderTarget(desc)
        +BuildBottomLevelAS()
        +DispatchRayQueryCompute(desc)
        +DispatchCompute(desc)
        +CreateSwapchain()
    }
    IRHIBackend <|-- NullRHIBackend
    IRHIBackend <|-- OpenGLRHIBackend
    IRHIBackend <|-- WebGPURHIBackend
    IRHIBackend <|-- NvrhiVulkanBackend
```

Resource calls are pure virtual, so every backend has them. Ray tracing, compute, readback, bindless and swapchain calls have default bodies that return failure. Check `Capabilities()` before using them.

**There is no draw call.** The interface has no graphics pipeline, vertex layout or draw method, and no way to create a sampler. `RHIPipelineHandle` and `RHISamplerHandle` are declared but no method uses them. You can run compute work and present an image. You cannot rasterise a mesh through it.

## Backends

| | Null | OpenGL | WebGPU | Vulkan |
|---|---|---|---|---|
| Registered | always | always | always | when built with `CSE_ENABLE_NVRHI` |
| Talks to a GPU | no | yes | **no** | yes |
| Buffers | id only | real | bytes in RAM | real |
| 2D textures | id only | real | description only | real |
| Cube and array textures | id only | handle with no storage | description only | created, first layer uploaded |
| Shader input | anything | GLSL vertex and fragment | WGSL text, not compiled | SPIR-V |
| Compute | no | no | no | yes |
| Ray query | no | no | no | when the device supports it |
| Swapchain | no | no | no | yes |
| Needs | nothing | a current GL context | nothing | Vulkan 1.3 device |

Facts that are easy to get wrong:

- **WebGPU is a stand-in on every platform.** It makes no WebGPU calls, including in an Emscripten build. It reports `supportsCompute = true`, but `DispatchCompute` is the default that returns false. Do not trust its capabilities.
- **There is no DX12 backend.** `GraphicsAPI::DX12` is an enum value, and `CreateRHIBackend("DX12")` returns null.
- **`DefaultRHIBackendName()` returns `WebGPU` when Vulkan is not compiled in**, because it checks that name before `OpenGL`. Only a test calls it. Hosts choose from flags and project settings.

### Selecting a backend

```mermaid
sequenceDiagram
    participant H as Host
    participant R as Registry
    participant B as Backend
    H->>R: RegisterBuiltinRHIBackends
    H->>R: CreateRHIBackend("Vulkan")
    alt registered
        R-->>H: backend, not initialised
        H->>B: Initialize
        B-->>H: true or false
        H->>B: Capabilities
    else not registered
        R-->>H: null
    end
```

Creating a backend only proves that it was compiled in. `Initialize` finds out if the machine can run it. The OpenGL-hosted editor tries the preferred name, then Vulkan, OpenGL and Null, and shows the result in **Settings > Engine v2**.

### The Vulkan backend

`NvrhiVulkanBackend` creates the instance and device itself and gives them to NVRHI, which tracks resource states and lifetimes.

- It picks a Vulkan 1.3 device and prefers a discrete GPU. It does not prefer one with ray tracing, so a machine with two GPUs can end up without it.
- Only inline ray queries are implemented. There is no pipeline with ray generation and hit shaders.
- The bindless table has 1024 slots.
- Initial data fills only the first mip and first layer. No method updates a texture later.
- Block-compressed formats upload with the wrong row pitch. Pass uncompressed data.
- Shared-memory export works for `RGBA8_UNORM` 2D textures on Windows. Otherwise the texture is created without sharing and `ExportTextureSharedHandle` returns false.
- `LastGpuFrameMs` measures CPU time around submission and waiting. It does not read GPU timestamps.

There are two ways to present. The player calls `PresentTextureToSwapchain`, which scales a texture onto the window. The editor calls `BeginSwapchainFrame`, records ImGui into the command buffer it gets, then calls `EndSwapchainFrame`.

## Shaders and Slang

`ShaderCompiler` wraps Slang. It runs inside the game process, compiles when asked and keeps no cache. `IsAvailable()` is false in a build without Slang.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    G["*.glsl"] -->|"Shader class,<br/>driver compiles"| GLR["OpenGL Renderer"]
    S1["rt_scene_v2.slang"] --> SC["ShaderCompiler"]
    S2["rt_temporal_denoise.slang"] --> SC
    SC -->|"SPIR-V"| VRT["VulkanRayTracingRenderer"]
    S3["pbr_v2.slang"] -.->|"tests only"| SC
    S4["rt_shadows_v2.slang"] -.->|"tests only"| SC
```

| Shader source | Compiled by | Used by |
|---|---|---|
| every `.glsl` file | the OpenGL driver, through `Shader` | the OpenGL renderer and 2D UI |
| `rt_scene_v2.slang`, `rt_temporal_denoise.slang` | Slang at start-up | the Vulkan renderer |
| `pbr_v2.slang`, `rt_shadows_v2.slang` | Slang | `tests/test_slang_compiler.cpp`, `tests/test_rhi_vulkan.cpp`, `tests/test_vulkan_rayquery.cpp` |

The asset cooker does not compile shaders.

| Target | Result |
|---|---|
| `SPIRV` | works, SPIR-V 1.5 |
| `GLSL` | GLSL 4.50, which the engine's OpenGL 3.3 context cannot use |
| `HLSL`, `DXIL` | shader model 6.5. Nothing consumes it |
| `WGSL` | always fails with a diagnostic |

The WebGPU backend accepts only WGSL and the compiler cannot produce it, so no engine shader reaches that backend.

## The render graph

`RenderGraph` takes passes that declare what they read and write. It works out an order, removes passes nobody needs and lists the state changes between them.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Add["AddPass<br/>declare reads, writes"] --> Mark["MarkOutput"]
    Mark --> Comp["Compile"]
    Comp --> Order["Pass order"]
    Comp --> Cull["Unneeded passes<br/>removed"]
    Comp --> Bar["Barrier list"]
    Comp --> Life["First and last use<br/>of each resource"]
    Order --> Ex["Execute<br/>run callbacks, time them"]
```

It is a **planner**. `Execute` calls each callback in order and records CPU time. It does not do the following:

- **Allocate textures.** `CreateTexture` stores a description and returns a graph handle. No RHI texture is created.
- **Submit barriers.** They are computed for inspection. The Vulkan backend tracks states on its own.
- **Resolve handles.** A callback receives only the `IRHIBackend&` and cannot turn an `RGResourceHandle` into a texture. Capture the real handles yourself.
- **Share memory** between resources whose lifetimes do not overlap.

No shipped renderer builds one, and the editor passes a null graph to its Profiler panel. `tests/test_render_graph.cpp` is the only user.

### Example

This uses the Null backend, so it runs without a GPU.

```cpp
#include "rhi/NullRHIBackend.h"
#include "rhi/RenderGraph.h"
#include <cstdio>

using namespace MyCoreEngine;

void PlanAFrame() {
    NullRHIBackend rhi;
    rhi.Initialize();

    RenderGraph graph;
    RHITextureDesc hdrDesc;
    hdrDesc.width = 1280;
    hdrDesc.height = 720;
    hdrDesc.format = TextureFormat::RGBA16F;

    const auto hdr  = graph.CreateTexture("HDR", hdrDesc);
    const auto back = graph.ImportTexture("Backbuffer", {}, ResourceState::Present);

    graph.AddPass("Scene",
        [&](RGPassBuilder& b) { b.Write(hdr); },
        [](IRHIBackend&) { /* record work */ });
    graph.AddPass("Tonemap",
        [&](RGPassBuilder& b) { b.Read(hdr); b.Write(back); },
        [](IRHIBackend&) { /* record work */ });
    graph.MarkOutput(back);

    std::string error;
    if (!graph.Compile(&error)) { std::printf("%s\n", error.c_str()); return; }
    graph.Execute(rhi);
    for (const auto& name : graph.CompiledPassOrder()) std::printf("%s\n", name.c_str());
}
```

Declaration order does not decide the result. A pass that reads a resource depends on every pass that writes it, so reading a resource before a later pass writes it creates a cycle and `Compile` fails.

## Changing this system

**To add a backend:** implement `IRHIBackend`, keep SDK types out of its header, and register it in `RHIBackendRegistry.cpp`. If it needs a library, build it as an isolated static library in `Engine/CMakeLists.txt`. [Backend seams](Backend-Seams.md) explains why.

**To add an operation:** give it a default body that fails, so other backends still compile, and add a capability flag if callers must ask first.

**To add a binding:** `RHIRayQueryDispatchDesc` and `RHIComputeDispatchDesc` have fixed slots. Change the description, the layout and the binding set in `NvrhiVulkanBackend.cpp`, and the shader, together.

| Test | Covers |
|---|---|
| `tests/test_rhi.cpp` | registry, Null and WebGPU bookkeeping |
| `tests/test_render_graph.cpp` | order, culling, barriers, cycles |
| `tests/test_slang_compiler.cpp` | targets, reflection, error text |
| `tests/test_rhi_vulkan.cpp` | device, SPIR-V, acceleration structures |
| `tests/test_vulkan_rayquery.cpp` | ray dispatch and readback |
| `tests/test_vulkan_swapchain.cpp` | swapchain present and resize |

The Vulkan tests skip without a suitable device, which includes CI.

Invariants: destroy resources before `Shutdown`, use a backend from one thread, and never include an SDK header from a file under `Engine/src/rhi/` that others include.

## Related pages

- [API: RHI](API-RHI.md)
- [Vulkan ray tracing](Vulkan-Ray-Tracing.md), [Rendering (OpenGL)](Rendering-OpenGL.md)
- [Backend seams](Backend-Seams.md), [Build and export](Build-and-Export.md)
- [ADR-024](../adr/ADR-024-engine-v2-architecture.md), the design decision. It describes intentions, some of which the code does not implement
