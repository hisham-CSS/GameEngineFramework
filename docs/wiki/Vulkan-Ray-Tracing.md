# Vulkan ray tracing

Verified: 2026-12-21 @ 5a3a55d

`VulkanRayTracingRenderer` draws a `Scene` with hardware ray queries on Vulkan 1.3. Two compute shaders do all the work: one traces and shades, the other denoises, applies image effects and tonemaps. The same `Scene`, materials and lights feed it and the [OpenGL renderer](Rendering-OpenGL.md), but the two share no rendering code, so they do not look identical.

![The sample platformer, ray traced](images/platformer-vulkan.jpg)

## The whole system

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Scene["Scene<br/>registry, PostFX,<br/>Environment"] --> Gather["Gather instances,<br/>materials, lights"]
    Gather --> BLAS["BLAS per model<br/>and material slot"]
    BLAS --> TLAS["TLAS<br/>one per scene"]
    Gather --> Buf["Instance, vertex attribute<br/>and light buffers"]
    Gather --> Tex["Bindless textures<br/>and environment map"]
    TLAS --> P1["Pass 1<br/>rt_scene_v2.slang"]
    Buf --> P1
    Tex --> P1
    P1 -->|"HDR colour"| P2["Pass 2<br/>rt_temporal_denoise.slang"]
    P1 -->|"normal + distance"| P2
    Hist["History from<br/>last frame"] --> P2
    P2 --> Hist2["History for<br/>next frame"]
    P2 --> Out["RGBA8 output"]
    Out --> A["Native swapchain"]
    Out --> B["OpenGL texture<br/>shared memory"]
    Out --> C["CPU readback"]
```

It is a compute renderer. There is no rasterised G-buffer and no ray tracing pipeline with hit shaders. Every ray is an inline `RayQuery` in a compute shader.

## Where the code is

| File | Role |
|---|---|
| `Engine/src/rhi/VulkanRayTracingRenderer.h` | Public class and `RTCameraParams` |
| `Engine/src/rhi/VulkanRayTracingRenderer.cpp` | Scene gather, caches, uploads, both dispatches |
| `Editor/src/Exported/Shaders/rt_scene_v2.slang` | Rays, shading, fog |
| `Editor/src/Exported/Shaders/rt_temporal_denoise.slang` | Denoising, bloom, tonemap, image effects |
| `Engine/src/rhi/nvrhi/NvrhiVulkanBackend.cpp` | Device, memory, acceleration structures, swapchain |
| `Editor/src/EditorVulkanViewport.cpp` | Device choice, viewport rendering, OpenGL interop, device loss |
| `Editor/src/EditorApplication.cpp` | The Scene view and its options popup |
| `Player/src/PlayerMain.cpp` | Native Vulkan player loop |

## Requirements

`Initialize` returns false, with a reason in `LastError()`, unless all of these hold:

| Requirement | Where it comes from |
|---|---|
| The Vulkan backend is compiled in | `CSE_ENABLE_NVRHI`, the `ThirdParty/nvrhi` submodule and a Vulkan loader |
| The Slang compiler is compiled in | `CSE_ENABLE_SLANG`. Shaders are compiled from source at start |
| Vulkan 1.3 device | required by the backend |
| Ray query support | `RHICapabilities::supportsRayQuery` |
| The two `.slang` files | found relative to the working directory |

A shipped game therefore needs the Slang library and the `.slang` sources beside it. There is no precompiled path.

## How a host reaches it

There are three ways to put its output on screen.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Start["Editor or Player starts"] --> Flag{"--vulkan, or project<br/>renderBackend is Vulkan?"}
    Flag -->|"no"| GL["OpenGL window"]
    Flag -->|"yes"| Avail{"Vulkan backend and<br/>Slang compiled in?"}
    Avail -->|"no"| GL
    Avail -->|"yes"| Native["Vulkan window<br/>and swapchain"]
    GL --> Box{"Editor: Vulkan RT<br/>checkbox ticked?"}
    Box -->|"no"| Raster["OpenGL renderer"]
    Box -->|"yes"| Interop{"GL memory-object<br/>extension works?"}
    Interop -->|"yes"| Shared["Shared GPU memory"]
    Interop -->|"no"| Read["CPU readback"]
```

`--opengl` always wins over the project setting. The fallback to OpenGL happens only at the "compiled in" check. **If the build has Vulkan but the machine cannot run it, native mode fails instead of falling back**: the editor throws and the player reports a fatal error. If the device has Vulkan 1.3 but no ray queries, the editor opens with empty viewports and the player still stops. Start with `--opengl` in these cases.

A player built with a title front end, such as Untitled Fighting Game, ignores `renderBackend` unless `startupSceneFromBuild` is also set. `--vulkan` still works.

| Path | Used by | Size limit | Synchronisation |
|---|---|---|---|
| Native swapchain | Editor and Player in Vulkan mode | editor viewport 2560x1440, player full window | `WaitIdle` after each scene render |
| Shared memory (Windows only) | Editor in OpenGL mode | 2560x1440 | `WaitIdle` and `glFinish` |
| CPU readback | Editor in OpenGL mode, when sharing fails | 1280x720 | full read and re-upload |

The editor multiplies the panel size by the resolution scale (25% to 150%), clamps it to the limit and rounds down to a multiple of 8. It keeps the old size while the left mouse button is held, so dragging a splitter does not reallocate textures every frame. The Scene view and Game view each have their own renderer and share one device.

## One frame

```mermaid
sequenceDiagram
    participant H as Host
    participant R as VulkanRayTracingRenderer
    participant S as Scene
    participant D as IRHIBackend
    H->>R: RenderSceneToGpu(scene, camera, w, h, time)
    R->>S: UpdateTransforms
    R->>R: gather instances, materials, lights
    opt a skinned pose changed
        R->>D: upload vertices, rebuild its BLAS
    end
    R->>R: hash instances, materials, poses, lights
    opt hash changed
        R->>D: upload instances, rebuild TLAS
        R->>R: drop temporal history
    end
    R->>D: DispatchRayQueryCompute
    R->>D: DispatchCompute
    R->>D: WaitIdle
    R-->>H: true, OutputTexture is ready
```

### Gathering the scene

- Every entity with a `Transform` is considered. There is no frustum culling and no LOD, because rays can hit objects behind the camera.
- If the scene contains any model, entities without one are skipped. If it contains none, each remaining entity is drawn as a unit cube.
- Materials resolve like in OpenGL: `MaterialOverrides` first, then the model's material for that slot.
- The first 64 enabled lights are used, in registry order. OpenGL keeps the 16 strongest instead.
- `NoShadow` clears the shadow bit in the instance mask, so shadow rays pass through that object.

### Acceleration structures

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Static: model first seen
    Static --> Static: reused while<br/>renderer lives
    [*] --> Posed: skinned entity<br/>first seen
    Posed --> Rebuilt: palette hash changed
    Rebuilt --> Posed: BLAS built again
    Posed --> Freed: entity gone or no<br/>longer posed
    Freed --> [*]
```

Static geometry has one bottom-level structure per model and material slot, shared by all its instances. A skinned entity gets its own. The CPU skins its vertices whenever its palette hash changes, uploads them and builds the structure from scratch. Names and tooltips in the code say "refit", but the call passes `performUpdate = false`.

### Materials and textures

Textures live in one bindless table, indexed per instance. The renderer reads image files from the paths stored in `Material` (`albedoPath`, `normalPath` and so on) and decodes them on the calling thread. It does not use the OpenGL texture ids. A material created in code with only GL ids has no textures here.

| Texture | Largest size |
|---|---|
| Albedo, normal, emissive | 4096, or the device limit if lower |
| Occlusion, roughness, metallic, packed into one | 2048, or the device limit if lower |
| HDRi environment | 1024x512, resampled to nearest |

When the roughness and metallic paths are the same file, it is read as a packed glTF map: green is roughness, blue is metallic. Textures have no mip levels, so distant detail can shimmer until the denoiser settles.

## Pass 1: tracing

For each pixel, with one sample per effect:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Ray["Primary ray"] --> Hit{"Hit?"}
    Hit -->|"no"| Sky["HDRi or procedural sky"]
    Hit -->|"yes"| Mask{"Mask texel<br/>cut out?"}
    Mask -->|"yes, up to 3 tries"| Ray
    Mask -->|"no"| Amb["Ambient + emissive<br/>x ambient occlusion ray"]
    Amb --> Sun["Sun + shadow ray"]
    Sun --> Pt["Each light + shadow ray"]
    Pt --> Refl["Reflection ray<br/>if smooth or metallic"]
    Refl --> Trans["Straight-through ray<br/>if Blend"]
    Trans --> Fog["Height fog"]
    Sky --> Fog
    Fog --> Store["HDR colour,<br/>normal, distance"]
```

- **Ambient occlusion** is one ray, 2.2 units long. A hit multiplies ambient light by 0.25. Toon materials skip it.
- **Soft shadows** jitter the shadow ray inside a small cone. With the option off, the edge is hard.
- **Reflections** are one bounce. What a reflection shows is lit without shadows. Toon materials do not reflect.
- **Blend** materials trace straight on. Nothing refracts, and a second transparent layer is drawn as if opaque.
- **Ambient light** samples the environment directly. It is an approximation, not the prefiltered maps the OpenGL renderer uses.
- **Fog** is an exponential height formula evaluated once per pixel, plus a sun glow and halos around up to 16 lights. It is not ray marched and shadows do not cut shafts into it. **It is on by default.**

## Pass 2: denoise and finish

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    In["Noisy HDR"] --> Sp["3x3 edge-aware blur"]
    Sp --> Tm["Blend with<br/>reprojected history"]
    Tm --> Save["History"]
    Tm --> Bl["Bloom"]
    Bl --> To["Exposure + ACES,<br/>AgX or Neutral"]
    To --> Ol["Outline"]
    Ol --> Gr["Gamma, grade,<br/>vignette"]
    Gr --> Out["RGBA8"]
```

History is reused only where the previous frame saw the same surface: similar normal and distance after reprojecting. The reused colour is clamped to the range of the current neighbourhood, then mixed as 86% history and 14% new.

**A moving camera keeps its history. A moving scene does not.** Any change to an instance, material, pose or light clears the history for the whole image. With a character animating on screen, each frame has only the 3x3 blur to remove noise.

## OpenGL and Vulkan compared

Every row was read from the shader or renderer code.

| Feature | OpenGL | Vulkan ray tracing |
|---|---|---|
| Sun shadows | cascaded maps, up to 4 | one ray, optionally soft |
| Point and spot lights | 16 strongest, no shadows | first 64, one shadow ray each |
| Ambient occlusion | AO map only | AO map and one ray |
| Reflections | environment only | scene and environment, one bounce |
| Environment light | prefiltered maps and BRDF table | direct samples of a map up to 1024x512 |
| Normal maps | yes | yes |
| Emissive colour | yes | yes |
| Emissive texture | no | yes |
| Packed glTF metallic-roughness | red channel used for both | correct channels |
| Metallic, roughness and AO values with a map | the map replaces the value | the map is multiplied by the value |
| Toon shading | yes | yes |
| Alpha mask | yes | yes, but shadows ignore the cutout |
| Alpha blend | sorted, linear blend | one straight-through ray |
| Skinned models | GPU | CPU skinning and BLAS rebuild |
| Orthographic camera | yes | yes |
| Culling, LOD, instancing | yes | no |
| Bloom | 5 blur iterations at half resolution | one small pass |
| Fog | no | yes |
| Tone mapper | ACES only | ACES, AgX, Neutral |
| Outline | depth edges | depth and normal edges |
| Colour grade, vignette | yes | yes, with slightly different maths |
| Anti-aliasing | FXAA | none, apart from temporal smoothing |
| 2D and UI overlay (`SetUIDraw`) | yes (`UIPass`) | yes (`Renderer2D::InitRHI` + `sprite2d_vk.slang`) |
| Cascade debug views | yes | no |
| Quality tiers | yes | only the tier's bloom setting has an effect |

## Options

The editor's **RT Opts** popup sets these fields of `RTCameraParams`. The player turns them all on, except that reflections follow the project setting.

| Option | Field | Cost when on |
|---|---|---|
| Temporal denoise | `enableTemporalDenoise` | memory for history |
| Spatial denoise | `enableSpatialDenoise` | nine texture reads |
| Ambient occlusion | `enableRtao` | one ray per pixel |
| Soft shadows | `enableSoftShadows` | no extra rays, more noise |
| Reflections | `enableReflections` | up to one ray per pixel |

The project setting `enableRayTracing` controls **only reflections**. It does not switch the renderer off.

## Using it from C++

```cpp
#include "core/Scene.h"
#include "rhi/RHIBackendRegistry.h"
#include "rhi/VulkanRayTracingRenderer.h"
#include <cstdio>

using namespace MyCoreEngine;

bool RenderOneFrame(Scene& scene, std::vector<uint8_t>& rgba) {
    RegisterBuiltinRHIBackends();
    auto rhi = CreateRHIBackend("Vulkan");
    if (!rhi || !rhi->Initialize()) return false;

    bool ok = false;
    {
        VulkanRayTracingRenderer rt;
        if (rt.Initialize(rhi.get())) {
            RTCameraParams cam;
            cam.position = { 0.0f, 3.0f, 8.0f };
            cam.forward  = { 0.0f, 0.0f, -1.0f };
            ok = rt.RenderScene(scene, cam, 1280, 720, 0.0f, rgba);
        }
        if (!ok) std::printf("%s\n", rt.LastError().c_str());
        rt.Shutdown();
    }
    rhi->Shutdown();
    return ok;
}
```

Shut the renderer down before the backend. `RenderScene` returns top-down RGBA8 rows. Use `RenderSceneToGpu` and `OutputTexture` when the image stays on the GPU.

## Limits and gotchas

- **OpenGL-hosted Editor with "Vulkan RT" ticked in Game view.** In an OpenGL Editor window, ticking **Vulkan RT** in the Game panel replaces the OpenGL `gameRenderer_.RenderFrame` pass, so HUDs pause until you either switch to Native Vulkan (`Editor --vulkan`) or untick Vulkan RT; modes that own the screen fall back to OpenGL automatically. Both `Player --vulkan` and `Editor --vulkan` composite in-game UI and game modes directly onto the Vulkan RT output texture.
- **The sun cannot be dimmed below 1.** `rt_scene_v2.slang` uses `max(sunDir.w, 1.0)`. A sun below the horizon is flipped to shine from above.
- **Sky and environment light have a floor of 0.1**, so an intensity of 0 is not black.
- **Masked and blended objects cast solid shadows.** Shadow rays do not test alpha.
- **Model geometry is cached by pointer and never evicted** until `Shutdown`. Loading many scenes in one session keeps growing GPU memory.
- **Vertex attributes of removed skinned entities are not reclaimed** until `Shutdown`.
- **`LastGpuMs` is not a GPU timer.** The backend measures CPU time around submits and waits.
- **Textures load on the calling thread.** The first frame with a new model can stall.
- **A lost device turns ray tracing off.** The message says the editor switched back to OpenGL. In OpenGL-hosted mode that is true, and **Reinitialize RHI Device** in the Engine v2 settings brings Vulkan back. In native mode there is no OpenGL renderer and that button is hidden, so restart the editor.
- **Shared memory works on Windows only.** Elsewhere the OpenGL-hosted editor uses readback.

## Changing this system

- **To add a scene parameter:** extend the matching struct in `VulkanRayTracingRenderer.cpp` and in the shader together. They are separate declarations with the same layout, and nothing checks that they agree.
- **To add a material value:** extend `RTInstanceInfoGPU` in the `.cpp` and `RTInstanceInfo` in the shader. It is hashed with the rest of the instance, which clears history when it changes.
- **To add a buffer or texture:** `RHIRayQueryDispatchDesc` has fixed binding slots. A new slot means changing `NvrhiVulkanBackend.cpp` as well.
- **To change an image effect:** decide whether OpenGL needs the same change. The two implementations are independent.

| Test | Covers |
|---|---|
| `tests/test_vulkan_rt_scene.cpp` | scene rendering, resize, fog and tone mappers, the showcase scene, orthographic skinned fighters |
| `tests/test_vulkan_rayquery.cpp` | primary and shadow rays through the RHI |
| `tests/test_vulkan_swapchain.cpp` | native swapchain present and resize |

They skip themselves without a ray query device, and CI runners have none. **A green CI run does not test this renderer.** Run them on a machine with a ray tracing GPU.

## Related pages

- [API: RHI](API-RHI.md) for `VulkanRayTracingRenderer` and `RTCameraParams`
- [RHI and render graph](RHI-and-RenderGraph.md)
- [Rendering (OpenGL)](Rendering-OpenGL.md)
- [Editor](Editor.md), [Build system and CI](Build-System-and-CI.md)
