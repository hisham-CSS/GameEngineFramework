# Rendering (OpenGL)

Verified: 2026-12-21 @ 5a3a55d

`Renderer` draws a `Scene` with OpenGL 3.3 as a fixed list of eleven passes: shadow maps, forward PBR into an HDR buffer, sky, transparency, bloom, tonemap, four optional image effects, and the 2D/UI overlay. It is the renderer behind the editor's Scene and Game views and the player whenever they run in OpenGL mode. It calls OpenGL directly. It does not use the [RHI or the render graph](RHI-and-RenderGraph.md).

This page explains how the parts fit together. For each setting, its default and its editor control, use the manual: [Rendering](../manual/rendering.md), [Post-processing](../manual/post-processing.md) and [Performance](../manual/performance.md). The ray traced renderer is a separate system, described in [Vulkan ray tracing](Vulkan-Ray-Tracing.md).

![The sample platformer in the OpenGL player](images/platformer-opengl.jpg)

## The whole frame

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Scene["Scene<br/>entities, lights, settings"] --> CSM["1 ShadowCSM"]
    CSM -->|"CSMSnapshot"| Fwd["2 ForwardOpaque"]
    IBL["IBLBaker<br/>only when the sky changes"] -->|"IBLSnapshot"| Fwd
    IBL --> Sky["3 Skybox"]
    Fwd -->|"HDR colour + depth"| Sky
    Sky --> Tr["4 Transparent"]
    Tr --> Bloom["5 Bloom"]
    Bloom --> Tone["6 Tonemap"]
    Tone -->|"LDR"| Out["7 Outline"]
    Fwd -.->|"depth texture"| Out
    Out --> Grade["8 ColorGrade"]
    Grade --> Vig["9 Vignette"]
    Vig --> FXAA["10 FXAA"]
    FXAA --> UI["11 UI"]
    UI --> Target["targetFBO<br/>window or editor panel"]
```

Passes 5 and 7 to 10 skip themselves when their effect is off. The order is the order in which `Renderer::RenderFrame` adds them. `RenderPipeline` only appends, so there is no sorting and no dependency resolution.

## Where the code is

| File | Role |
|---|---|
| `Engine/src/core/Renderer.h`, `Engine/src/core/Renderer.cpp` | Owns the passes, HDR and LDR targets, sun, exposure, environment and quality tiers |
| `Engine/src/render/IRenderPass.h` | `PassContext`, `FrameParams`, the snapshots and the pass interface |
| `Engine/src/render/RenderPipeline.h` | The list of passes |
| `Engine/src/render/passes/` | One class per pass |
| `Engine/src/render/passes/ForwardShading.h` | Uniforms and texture units shared by the opaque and transparent passes |
| `Engine/src/render/IBLBaker.cpp` | Bakes the environment maps |
| `Engine/src/render/SkinPalette.h` | Uniform buffer holding joint matrices |
| `Engine/src/core/Scene.cpp` | Culling, LOD, sorting, batching and the actual draw calls |
| `Engine/src/core/Model.cpp` | Mesh buffers, LOD generation, material binding |
| `Editor/src/Exported/Shaders/` | GLSL source. The build copies it next to the executables |

The split is worth remembering: **a pass owns targets and GL state, and `Scene` owns geometry submission**. To change what a pass writes to, look in `passes`. To change what gets drawn, look in `Scene.cpp`.

## Passes, inputs and outputs

| # | Pass | Reads | Writes | Runs when |
|---|---|---|---|---|
| 1 | `ShadowCSMPass` | casters, sun, camera | one `DEPTH_COMPONENT24` texture per stale cascade, `ctx.csm` | shadows enabled |
| 2 | `ForwardOpaquePass` | shadow maps, IBL maps, materials | HDR colour (`RGBA16F`) and depth (`DEPTH_COMPONENT24`) | always |
| 3 | `SkyboxPass` | environment cube, HDR depth | HDR colour | an environment cube is set |
| 4 | `TransparentPass` | items kept by pass 2, shadow and IBL maps | HDR colour, and depth of the nearest transparent surface | the frame has Blend items |
| 5 | `BloomPass` | HDR colour | HDR colour (additive) | `PostFX().bloom.enabled` |
| 6 | `TonemapPass` | HDR colour | LDR buffer A, or the target if no effect follows | always |
| 7 | `OutlinePass` | LDR, HDR depth | next LDR buffer or the target | outline enabled |
| 8 | `ColorGradePass` | LDR | next LDR buffer or the target | grade enabled |
| 9 | `VignettePass` | LDR | next LDR buffer or the target | vignette enabled |
| 10 | `FXAAPass` | LDR | the target | `Scene::GetAAEnabled()` |
| 11 | `UIPass` | nothing | the target | a callback is set with `Renderer::SetUIDraw` |

### One call to RenderFrame

`Setup` creates the HDR target, the fullscreen quad, the tonemap shader and the shadow pass. The other ten passes are created by the first `RenderFrame`, because the forward pass needs the caller's shader.

```mermaid
sequenceDiagram
    participant App as Application or editor
    participant R as Renderer
    participant P as RenderPipeline
    participant S as Scene
    App->>R: RenderFrame(scene, shader, camera, w, h, dt, fbo)
    R->>R: resize HDR and LDR targets if w or h changed
    R->>P: count passes that want an LDR slot
    R->>R: SyncEnvironment, bake only on change
    R->>R: compute matrices and sun, fill PassContext
    R->>P: executeAll
    P->>S: RenderShadowsCombined
    P->>S: RenderScene
    P->>S: RenderTransparent
    P->>P: bloom, tonemap, image effects
    P->>App: UI callback with a Renderer2D
```

Passes never call each other. They share a `PassContext`. For example, `ShadowCSMPass` publishes a `CSMSnapshot` in `ctx.csm` and `ForwardOpaquePass` reads it.

## Cascaded shadow maps

The sun's shadow uses up to four depth maps. Each covers a slice of the view depth, so texels are small near the camera and large far away.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Range["near plane to<br/>max shadow distance"] --> Split["ComputeCSMSplits<br/>lambda 0.7"]
    Split --> Fit["Bounding sphere<br/>of each slice"]
    Fit --> Margin["Add a movement<br/>margin"]
    Margin --> Snap["Snap to<br/>shadow texels"]
    Snap --> VP["lightVP per cascade"]
    VP --> Draw["Scene::<br/>RenderShadowsCombined"]
    Draw --> Snapshot["CSMSnapshot"]
```

The sphere fit keeps a cascade the same size while the camera turns. Snapping then moves the map by whole texels only. Together they stop shadow edges from shimmering.

Cascades are cached. Each frame, a cascade is redrawn only if one of these is true:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Start["Cascade i"] --> G{"Sun, lens or a<br/>CSM setting changed?"}
    G -->|"yes"| Draw["Redraw"]
    G -->|"no"| M{"Slice centre moved past<br/>95% of its margin?"}
    M -->|"yes"| Draw
    M -->|"no"| D{"Moved or animated caster<br/>reaches this slice?"}
    D -->|"no"| Keep["Keep last map"]
    D -->|"yes"| T{"Interval elapsed?<br/>1, 1, 2, 4 frames"}
    T -->|"yes"| Draw
    T -->|"no"| Pend["Mark pending,<br/>redraw later"]
```

This is the default `CameraOrSunMoved` policy with no update budget. The pending flag guarantees a final redraw after a caster stops.

Three details explain most surprises:

- Casters are culled against the light's frustum, never the camera's. An object behind the camera can still cast into view.
- `Renderer::Setup` calls `setLambda(0.7f)`, which selects the `Lambda` split mode. The `Fixed` initialiser in the header is not what runs.
- `Scene::CascadeParam::cascadeIndex` holds the real cascade number. The vector passed to `RenderShadowsCombined` only has stale cascades, so its position means nothing.

## Forward shading

`Editor/src/Exported/Shaders/frag.glsl` computes the sun with shadows, up to 16 punctual lights without shadows, and ambient light from the environment. The BRDF is Cook-Torrance, or a banded toon model when `Material::shadingModel` is `Toon`.

Every sampler has a fixed texture unit, assigned on every frame:

| Unit | Texture |
|---|---|
| 0 to 4 | albedo, normal, metallic, roughness, AO |
| 5, 6, 7 | irradiance cube, prefiltered cube, BRDF table |
| 8 to 11 | shadow cascades 0 to 3 |

`ApplyForwardShadingState` sets all of them even when a map is missing. An unset sampler defaults to unit 0. A cube sampler that shares a unit with a 2D sampler makes Mesa refuse the draw. For the same family of reasons the shader never indexes the cascade array with a runtime value, which GLSL 3.30 forbids.

### From entities to draw calls

`Scene::RenderScene` turns entities into batched draws. An entity needs `ModelComponent`, `Transform` and `AABB`, or it is never drawn.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    E["Entities with<br/>ModelComponent,<br/>Transform and AABB"] --> F{"In camera<br/>frustum?"}
    F -->|"no"| X["culled"]
    F -->|"yes"| Sz{"Tall enough<br/>in pixels?"}
    Sz -->|"no, if enabled"| X2["culledSmall"]
    Sz -->|"yes"| L["Pick LOD 0, 1 or 2"]
    L --> I["One DrawItem per mesh"]
    I --> B{"Blend<br/>material?"}
    B -->|"yes"| TL["transparentItems_<br/>for pass 4"]
    B -->|"no"| Sort["Sort, then split into runs"]
    Sort --> Many["2 or more static items:<br/>one instanced draw"]
    Sort --> One["1 item:<br/>one plain draw"]
    Sort --> Pose["Posed item:<br/>skinned program"]
```

- **LOD** depends on distance divided by object radius. Above 25 it uses level 1, above 60 level 2, after scaling by `SetLODDistanceScale`.
- **A run** is a set of neighbouring items that agree on material key, mesh, LOD, alpha mode, double-sidedness, shading model and pose. One run gets one material bind.
- **The material key** hashes every value `Mesh::BindForDrawWith` uploads. If you add a uniform there and not in `Scene::texKeyFromMaterial_`, whole batches change appearance as the camera moves.
- **The depth prepass** is optional. When on, it draws opaque, single-sided, unposed runs first, and the colour pass then tests with `GL_EQUAL`. It relies on both programs using the same `vertex.glsl`.

### Transparency

`TransparentPass` runs after the sky so glass blends over it, and before tonemapping so blending is linear. It sorts items back to front, writes the nearest transparent depth with colour off, then blends with `GL_LEQUAL`. The result is that a concave object looks right, but only the nearest of two overlapping transparent objects is visible.

### Skinned meshes

A skinned program is the same GLSL file compiled with `#define SKINNED 1`. The joint matrices go in a uniform block with room for 128 joints.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Anim["AnimatorSystem or title code"] --> Pose["SkinnedPose<br/>palette + valid flag"]
    Pose --> Check{"palette size equals<br/>joint count?"}
    Check -->|"yes"| UBO["SkinPaletteUBO<br/>upload and bind"]
    UBO --> Draw["Skinned colour, shadow or<br/>transparent program"]
    Check -->|"no"| Rest["Static program,<br/>rest pose"]
```

Posed items are never instanced and skip the depth prepass. If a skinned variant fails to compile, the model draws in its rest pose. See [Animation](Animation.md) for how the pose is produced.

## Environment lighting

`IBLBaker` renders one environment into four textures: the sky cube, a 32-pixel irradiance cube for diffuse light, a 128-pixel prefiltered cube with 5 roughness mips for reflections, and a 512-pixel BRDF table.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Check: every RenderFrame
    Check --> Apply: bake inputs unchanged
    Check --> BakeFile: HDRi source changed
    Check --> BakeSky: procedural source<br/>changed or sun moved<br/>over 1.5 degrees
    BakeFile --> Apply: loaded
    BakeFile --> BakeSky: load failed,<br/>reason printed
    BakeSky --> Apply
    Apply --> [*]: sky brightness<br/>and draw flag
```

A failed bake is also remembered, so a bad path is not read again every frame. The reason is printed to standard output with an `[ibl]` prefix. An HDRi path that leaves the project directory is rejected.

## The image-effect chain

Bloom works on HDR colour at half resolution: a bright pass with a soft knee, five blur iterations, then an additive composite. Everything after the tonemap works on gamma-space LDR colour.

The LDR effects alternate between two buffers, and the last one writes to the target. This example has outline and FXAA enabled:

```mermaid
sequenceDiagram
    participant T as Tonemap
    participant A as LDR buffer A
    participant O as Outline
    participant B as LDR buffer B
    participant F as FXAA
    participant D as targetFBO
    Note over T,D: postPassesLeft starts at 2
    T->>A: write
    O->>A: sample
    O->>B: write, 1 left
    F->>B: sample
    F->>D: write, 0 left, final
```

The routing depends on an exact count. Each effect answers `IRenderPass::wantsLdrSlot`, and its `execute` must use the same condition. If the count is too high, no pass believes it is last and the frame stays in an off-screen buffer.

The LDR pair is allocated only while at least one effect is on.

## Limits and gotchas

- **Emissive textures are not drawn.** `Mesh::BindForDrawWith` uploads the emissive colour but never binds `Material::emissiveTex`.
- **Packed glTF metallic-roughness maps are read wrongly.** glTF stores roughness in green and metallic in blue. `Model::Decode` gives both slots the same file, and `frag.glsl` samples red for both. Separate greyscale maps work. The Vulkan renderer reads the right channels.
- **A map replaces its scalar.** With a roughness map, `Material::roughness` has no effect.
- **Fog and the tone mapper choice are ignored.** `PostFX().fog` and `PostFX().toneMapper` are saved with the scene, but only the Vulkan renderer reads them. OpenGL always uses the ACES curve.
- **`Renderer` does not read `PostFX().exposure`.** The host has to call `setExposure`. The editor does this each frame.
- **The editor cannot show why an HDRi failed.** The fallback bake in `IBLBaker::BakeProceduralSky` clears the error, so `Renderer::EnvironmentError()` is empty by the time the panel reads it. Look at standard output.
- **Only the sun casts shadows.** Point and spot lights do not.
- **The shading light and the shadow sun are two values**, `Scene::LightDir()` and `Renderer::sunDir()`. The host must keep them equal.
- **The Game view keeps its own split lambda.** `CopyShadowSettingsFrom` skips lambda, so the editor's Split Lambda slider changes only the Scene view.
- **Cascade cache misses wholesale changes.** After loading a scene or deleting many casters, call `Renderer::forceCSMUpdate()`.
- **The texture cache never evicts.** Textures loaded by `Model` live until the process ends.

## Changing this system

**To add an image effect:** copy `Engine/src/render/passes/VignettePass.cpp`, add its fragment shader, add its settings to `Scene::PostFXSettings`, add the pass in `Renderer::RenderFrame` at the right place, and serialise the settings in `Engine/src/core/SceneSerializer.cpp`. Return the same condition from `wantsLdrSlot` and `execute`, including "the shader compiled". The ray traced renderer has its own effects in `Editor/src/Exported/Shaders/rt_temporal_denoise.slang`, so an effect added here does not appear there.

**To add a material value:** touch `Engine/src/core/Material.h`, `Mesh::BindForDrawWith`, `Scene::texKeyFromMaterial_`, `frag.glsl` and the serializer.

| Test | Covers |
|---|---|
| `tests/test_render_passes.cpp` | cascade fit, cadence, tonemap target, orthographic camera |
| `tests/test_splits.cpp` | split distances |
| `tests/test_post_chain.cpp` | LDR slot counting, final target, GL state restore |
| `tests/test_fxaa.cpp` | FXAA softens edges and leaves flat areas alone |
| `tests/test_ibl.cpp` | bakes, fallback, rebake rules |
| `tests/test_skinned_draw.cpp` | posed drawing, prepass equality, culling |
| `tests/test_lights.cpp` | which punctual lights are kept |
| `tests/test_perf_render.cpp` | frame-time budgets |

Most need a GL context and carry the `gl` label. See [Testing](Testing.md).

Invariants to keep:

- Each pass restores the GL state it changes. `PostChainTest.PassesRestoreGLState` checks the image effects.
- The instance buffer never shrinks, because mesh VAOs keep offsets into it.
- Colour and prepass programs share one vertex shader.
- All of this runs on the thread that owns the GL context.

## Related pages

- [API: Rendering](API-Rendering.md)
- [Vulkan ray tracing](Vulkan-Ray-Tracing.md), including a feature comparison
- [RHI and render graph](RHI-and-RenderGraph.md)
- [Frame lifecycle](Frame-Lifecycle.md), [ECS and scenes](ECS-and-Scene.md), [Asset pipeline](Asset-Pipeline.md), [UI toolkit](UI-Toolkit.md)
