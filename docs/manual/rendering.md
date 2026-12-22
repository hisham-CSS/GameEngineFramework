# Rendering

Verified: 2026-12-21 @ 5a3a55d

The OpenGL renderer draws one frame as a fixed sequence of passes: cascaded shadow
maps, a forward PBR pass into an HDR target, the sky, sorted transparency,
bloom, a tonemap, and then a chain of LDR post effects (ink outline, colour
grade, vignette, anti-aliasing) into the output framebuffer. Everything else —
culling, LOD, instancing, batching — happens inside the scene traversal that
the forward pass drives.

This page explains that pipeline, the knobs that control it, and — importantly
— which of those knobs actually change your frame time. The last section is
measurement, not intuition, and it contradicts the obvious guess.

> **Note** — this page covers the OpenGL renderer only. The engine also has a
> hardware ray traced renderer on Vulkan, which the editor and player use when
> the project's `renderBackend` is `Vulkan` or they start with `--vulkan`. It
> reads the same scene but ignores shadow cascades, culling, LOD, instancing and
> the UI pass. See [Vulkan ray tracing](../wiki/Vulkan-Ray-Tracing.md) for how it
> works and a feature comparison, and
> [Rendering (OpenGL)](../wiki/Rendering-OpenGL.md) for diagrams of this pipeline.

## The pass pipeline

`Renderer` (`Engine/src/core/Renderer.h`) owns the passes, the HDR targets, and
the render settings. It owns nothing else: the window, input, camera, timing and
main loop live in `Application`.

```c++
void Setup(int fbWidth, int fbHeight);

void RenderFrame(Scene& scene, Shader& shader, Camera& camera,
                 int fbWidth, int fbHeight, float deltaTime,
                 unsigned targetFBO = 0);
```

`Setup` requires a current GL context with GLAD loaded (`Application::InitGL`
does both). `RenderFrame` renders into `targetFBO` — `0` is the window
backbuffer; the editor passes a `RenderTarget`'s FBO so the scene appears inside
its Scene panel.

Passes are held in a `RenderPipeline` (`Engine/src/render/RenderPipeline.h`), a
flat vector of `IRenderPass` that runs in insertion order:

| Order | Pass | Space | Does |
|---|---|---|---|
| 1 | `ShadowCSMPass` | — | Renders depth-only cascade maps from the sun |
| 2 | `ForwardOpaquePass` | HDR | Shades the opaque scene into the HDR framebuffer, optionally behind a depth pre-pass (off by default; every quality tier except `Custom` turns it on) |
| 3 | `SkyboxPass` | HDR | Draws the environment behind the scene, depth-tested `LEQUAL` |
| 4 | `TransparentPass` | HDR | Blend-mode geometry only, sorted back-to-front, depth-primed then alpha-composited (the blend draw does not write depth); skipped when the frame has no blend geometry |
| 5 | `BloomPass` *(if on)* | HDR | Bright-pass + blur, composited additively back into the HDR buffer |
| 6 | `TonemapPass` | HDR→LDR | ACES tonemap + gamma; writes the output, or the first LDR buffer if a chain follows |
| 7 | `OutlinePass` *(if on)* | LDR | Depth-edge ink outline |
| 8 | `ColorGradePass` *(if on)* | LDR | Procedural colour grade |
| 9 | `VignettePass` *(if on)* | LDR | Radial edge darkening |
| 10 | `FXAAPass` *(if on)* | LDR | Post-process anti-aliasing |
| 11 | `UIPass` *(if a callback is set)* | LDR | In-game 2D/UI overlay, painted onto the finished image |

Passes marked *(if on)* self-skip when their effect is disabled. The LDR post
passes (7–10) ping-pong through a pair of gamma-space buffers and the last one
resolves to the output; the pair is allocated only while at least one is
enabled (see `Renderer::countLdrPostPasses_`). Each is per-scene and serialized
(`Scene::PostFX()`). See **[Post-processing](post-processing.md)** for the
effects and the **[quality tiers](post-processing.md#quality-tiers)** that gate
them.

`UIPass` is last and is **not** part of that chain: it paints onto the finished
image rather than transforming it, so it never consumes a ping-pong slot and is
excluded from `countLdrPostPasses_`. Running after tonemap and FXAA is
deliberate — text and thin UI edges are the first things to suffer from bloom,
grading and anti-aliasing tuned for the rendered world. See
**[In-game UI](ui.md)**.

Passes never talk to each other directly. They read and write a shared
`PassContext` (`Engine/src/render/IRenderPass.h`), which carries the GL targets,
the sun direction, exposure, the shadow-filtering knobs, the IBL texture ids,
and the `CSMSnapshot` that the shadow pass publishes and the forward pass
consumes.

```c++
struct IRenderPass {
    virtual ~IRenderPass() = default;
    virtual const char* name() const = 0;
    virtual void setup(PassContext&) {}
    virtual void resize(PassContext&, int /*w*/, int /*h*/) {}
    virtual bool execute(PassContext&, MyCoreEngine::Scene&, Camera&, const FrameParams&) = 0;
};
```

`FrameParams` is the immutable per-frame view: `view`, `proj`, `deltaTime`,
`frameIndex`, `viewportW`, `viewportH`.

### Lights

The scene has one **directional light** — the sun — held as scene-level state
(`Scene::LightDir()`, `LightColor()`, `LightIntensity()`, edited under
**Settings → Rendering → Lighting → Direct Light**). It is scene-level rather
than a component because every surface in the scene shades against it.

Everything else is a **`LightComponent`** on an entity, positioned by that
entity's `Transform`:

| Type | Behaviour |
| --- | --- |
| `LightType::Point` | radiates in all directions from the entity's position |
| `LightType::Spot` | cone aimed down the entity's **-Z** axis (same convention as a camera) |

Punctual lights use a windowed inverse-square falloff, so brightness drops off
physically but reaches exactly zero at `range` — a hard cutoff would show up as
a visible disc edge on the floor. Spot lights fade between `innerAngleDeg` and
`outerAngleDeg`; an outer angle smaller than the inner is clamped, because an
inverted cone would run the falloff backwards and light everything *outside*
the cone.

> **Punctual lights do not cast shadows.** Only the sun does. This is why they
> are a separate, bounded array rather than an extension of the sun path.

**The array is bounded** (`Scene::kMaxPunctualLights`, currently 16, matching
`MAX_PUNCTUAL_LIGHTS` in `frag.glsl`). A scene may contain any number of
lights; each frame `Scene::SelectPunctualLights` resolves them to world space,
drops the disabled and zero-contribution ones, and keeps the most influential
for the current camera — intensity over distance-squared, so a nearby lamp
outranks a distant floodlight. Overflow therefore degrades by dropping the
lights that matter least, not an arbitrary tail. The Rendering Stats panel
shows `Lights (act/cull)`.

Selection is a pure function of the registry — no GL, no renderer state — so it
is unit-tested headlessly in `tests/test_lights.cpp`. If you raise the limit,
change **both** constants.

### HDR target and tonemap

The forward pass renders to an offscreen `GL_RGBA16F` colour texture with a
sampleable `GL_DEPTH_COMPONENT24` depth *texture* — not a renderbuffer, and no
stencil, because nothing in the renderer uses one. Both are created in
`Renderer::Setup` (the depth texture through the `makeDepthTex_` helper, which
`recreateHDR_` reuses on resize). Depth is a texture so post passes can read
scene depth; that is what the ink outline samples — `OutlinePass` binds
`ctx.hdrDepthTex` and `outline_frag.glsl` reads it as `uDepth`. Lighting is
computed in linear HDR; nothing clamps until the tonemap.

`TonemapPass` binds `targetFBO`, disables depth test, and draws a fullscreen
quad sampling the HDR texture. The shader
(`Editor/src/Exported/Shaders/tonemap_frag.glsl`) multiplies by exposure,
applies the ACES filmic curve (Narkowicz 2015), then encodes to sRGB with a
`pow(x, 1/2.2)` approximation.

```c++
float exposure() const;
void  setExposure(float e); // clamped to >= 0.01
```

The editor exposes this as **Settings → Rendering → Environment → Exposure** (range 0.2–5.0).
The slider edits `Scene::PostFX().exposure`, which is saved with the scene. The
renderer never reads that field itself: the host copies it across with
`setExposure`, as the editor does every frame. ACES is the only curve here; the
scene's **Tone Mapper** choice applies to the Vulkan renderer alone.

The HDR pipeline reallocates automatically whenever the output size changes —
a window resize in the player, a Scene panel resize in the editor.

> **Gotcha** — `Setup` seeds `lastFbW_`/`lastFbH_` with the size it actually
> allocated. An earlier `lastFbW_ != 0` guard skipped the *first* differing
> frame, which permanently locked any renderer whose render size never changed
> again (the editor's Game view) to the `Setup` size. If you add another size
> path, keep the tracking seeded.

## Transparency

Materials carry an **alpha mode** (glTF's model):

| Mode | Use | How it draws |
| --- | --- | --- |
| Opaque | default | the fast path — writes depth, batches, no blending |
| Mask | foliage, chain-link | binary cutout: albedo alpha below `alphaCutoff` is discarded |
| Blend | glass, water | true translucency: sorted back-to-front, alpha-composited |

Set it per material in the Inspector: expand **Model → Materials → Material N**.
A slot with no override is marked **(shared)** and shown read-only — editing the
shared material would change every entity using that model — so press **Make
unique for this entity** first; the resulting **(override)** exposes **Alpha
mode**. Blend adds an **Opacity** slider; Mask a **Cutoff**; both add **Double
sided** (draw back faces too — glass and foliage usually want it).
Both Mask and Blend read the per-pixel alpha from the albedo texture, so a
texture with an alpha channel varies coverage across the surface; opacity/cutoff
scale it uniformly.

### How it renders

Blend geometry is pulled out of the opaque draw list into a separate list that
is **sorted back-to-front** (a near surface must blend over what is behind it)
and drawn by a dedicated pass **after the skybox** — so it composites over the
whole scene — and **before tonemapping**, so the blend happens in linear HDR (a
50%-opacity surface is a true radiance mix, tonemapped once with everything
else). The blend draw itself does not write depth, but an always-on, colour-less
depth pre-pass over the transparent list primes the buffer with the frontmost
transparent surface first (`GL_LESS`, depth writes on), and the blend draw then
runs `GL_LEQUAL` against it. (This is internal to the transparent pass and
unrelated to the opt-in opaque depth prepass below.) That fixes concave meshes —
a bottle's far interior faces can no longer blend over its near ones — at the
cost that where two transparent objects overlap you see only the nearer one, not
through it. It is lit and shadowed exactly like opaque geometry (same sun,
punctual lights, IBL, and cascades).

Mask geometry stays in the forward pass — it is effectively opaque coverage —
and just discards cut-out fragments in the shader.

The **opaque path is unchanged**: a scene with no transparent materials sorts,
batches, and performs exactly as before, and the transparent pass early-outs.

### What sorted blending cannot do

These are properties of the approach, not a queue. A renderer feature arrives
only when the showcase needs it ([ARCHITECTURE.md](../ARCHITECTURE.md) section 2),
so read these as the shape of the tool rather than as a list of things coming:

- **The sort is per-object and keyed on the object origin**, not a mesh
  centroid, so overlapping transparents with off-centre pivots can mis-order.
- **Sorted blending is the whole mechanism** — there is no order-independent
  transparency, so heavily overlapping translucent surfaces can still show sort
  artefacts.
- The shared forward shader's Mask `discard` can cost early-Z on some GPUs when
  the (opt-in, off-by-default) depth prepass is enabled.
- Nothing refracts. Glass tints and blends; it does not bend what is behind it.

## Anti-aliasing (FXAA)

**Settings → Rendering → Post & Toggles → Anti-aliasing (FXAA)**, on by default.

FXAA runs last in the LDR post chain, resolving the intermediate LDR surface to
the final output. (Only `UIPass` runs after it, and that paints onto the finished
image rather than transforming it — see the pass table.) That intermediate exists
because FXAA is a *post-tonemap* filter: every threshold in it is tuned against
perceptual luma, so it has to see gamma-space LDR. Run on linear HDR the same
constants mean something else entirely -- highlights smear and dark detail is
ignored. So `TonemapPass` binds `ctx.tonemapTarget()`, which routes it into LDR
ping-pong buffer A (`ctx.ldrFBO_A`) instead of the output whenever
`ctx.postPassesLeft > 0` — that is, whenever any LDR post pass runs this frame
(outline, colour grade, vignette or FXAA), not FXAA alone. FXAA, inserted last in
the chain, then consumes the final slot: it samples the current ping-pong texture
and resolves to `ctx.defaultFBO`.

### Why FXAA and not MSAA

MSAA costs rasterization, and this renderer is **rasterization-bound** at ~40k
instances -- it would attack the exact bottleneck. Measurement showed fill rate
is the resource with headroom (a 16x reduction in pixel count barely moved
frame time), and FXAA spends only fill. It also needs no multisampled targets,
which matters against the 4 GB VRAM ceiling.

### Cost

**+0.197 ms**, measured by A/B *inside a single run* (`PerfFixture.FXAA_CostIsSmall`).
That last part matters: comparing against a previous run suggested 2 ms, but CPU
time moved just as much, and FXAA cannot affect CPU time. Machine drift between
runs exceeded the effect. Back-to-back on the same scene, CPU time is identical
and the delta is real.

### What it does and does not fix

It smooths **staircased** edges -- the sloped geometry edges that alias. A
perfectly axis-aligned edge lands exactly on a pixel boundary, leaving no
sub-pixel coverage to recover, and FXAA correctly leaves it alone. Flat regions
are rejected by an early-out, which is both why it is cheap and why the image
does not go soft; `test_fxaa.cpp` asserts both halves of that contract, because
"the image changed" alone would pass for a filter that blurs everything.

### FXAA is the only option

There is no MSAA path, no TAA, and no sharpening pass to offset FXAA's slight
softness — one anti-aliasing implementation, chosen for the reasons above.

## Environment lighting (skybox + IBL)

Image-based lighting is what stops surfaces facing away from the sun reading as
flat black. The engine bakes four things from an environment:

| Product | What it is | Used for |
| --- | --- | --- |
| environment cube | the sky itself, mipped | drawn by `SkyboxPass` |
| irradiance cube | cosine-convolved, 32³ | the diffuse ambient term |
| prefiltered cube | GGX-importance-sampled, mipped by roughness | glossy reflections |
| BRDF LUT | 512² RG16F, view- and environment-independent | the split-sum scale/bias |

### Choosing an environment

**Settings → Rendering → Environment → Sky / IBL source → Source.**

- **HDRi file** (default) — a new scene starts on the shipped
  `Exported/Env/kloofendal_puresky_2k.hdr`, so it is properly lit before you
  configure anything.
- **Procedural sky** — an analytic gradient with a sun lobe, driven by the sun
  direction from *Sun & Shadows*. Needs no asset, and is also the
  automatic fallback if an HDRi fails to load.
Any equirectangular `.hdr` works. If a path fails to load, the engine falls
back to the procedural sky rather than going black, and prints the reason to
standard output with an `[ibl]` prefix. (The panel has a line for the error
next to the field, but it stays empty: the successful fallback bake clears it.)

The default is a **pure sky** — sky only, with no ground, terrain, or buildings
baked in. That is deliberate: a location-specific HDRi imposes someone else's
horizon on every scene you make, which reads as wrong the moment your own
geometry does not line up with it. It is CC0 from Poly Haven; see
`Exported/Env/CREDITS.md`.

A second example ships at `Exported/Env/studio.hdr` — type that path into the HDRi
field to try it. It is generated by `tools/make_example_env.py` rather than
downloaded, so it is reproducible and small (105 KB). It deliberately contains
three bright rectangular softboxes: a blurry gradient looks fine even when the
specular prefilter chain is wrong, whereas rectangular highlights that smear
smoothly from sharp to soft as roughness rises are proof it is correct.

For real-world environments, [Poly Haven](https://polyhaven.com/hdris) publishes
CC0 HDRis that drop straight into `Exported/Env/`.

`IBL Intensity` controls how much the environment *lights the scene*.
`Sky brightness` dims only the *drawn* sky. They are deliberately separate: a
dim backdrop with bright lighting is a normal thing to want.

### When it re-bakes

Baking costs milliseconds, so `Renderer::SyncEnvironment` re-bakes only when a
setting the baker **reads** changes — or, for the procedural sky, when the sun
moves more than 1.5°, since that sky has the sun baked into it. It is driven
from `RenderFrame`, so neither the editor nor the player has to remember to call
it and Play cannot end up lit differently from the shipped build.

The gate is `EnvironmentSettings::sameBakeInputs`, **not** `operator==`. Two
fields are deliberately outside it:

| Field | Why it does not re-bake |
|---|---|
| `Sky brightness` (`skyIntensity`) | A uniform on the skybox pass, applied after the bake |
| `Draw skybox` (`drawSkybox`) | Chooses which cube the skybox draws, applied after the bake |

Both are still applied on the frame they change — `SyncEnvironment` runs the
bake-free half of the work on the no-bake path. `operator==` stays full-value
because the serializer round-trip and the editor's undo `snapEq` need every
field to count; only the *gate* is narrower.

### Two failure modes worth knowing

**IBL requires both a toggle and resources.** `uUseIBL` is set from
`iblEnabled_ && iblAvailable_`. The second flag is runtime state published by
the forward pass. Before it existed, `iblEnabled_` defaulted to `true` with no
maps bound, so the shader sampled unbound cubemaps — which read as black,
making ambient exactly **zero** rather than the intended `0.03` fallback.

**`uPrefilterMipCount` is a max mip INDEX, not a count.** The shader does
`mip = roughness * uPrefilterMipCount`, so roughness 1.0 must land on the last
mip. Off by one and rough metal samples a sharp mip and sparkles.

### Cost

About 0.3 ms/frame at 1080p (the skybox pass plus real IBL sampling in the
fragment shader). The bake itself is one-off per change, not per frame.

### One global environment, re-baked every run

There is no cubemap disk cache, so every run bakes; there are no reflection
probes and no parallax-corrected boxes, so the whole scene shares one
environment; and the HDRi path is typed rather than browsed. The bake is cheap
enough (see above) that caching it has not been worth a format.

## PBR material inputs

A `Material` (`Engine/src/core/Material.h`) is scalar parameters plus optional
GL texture ids. A texture id of `0` means "absent" and the matching scalar is
used instead.

| Field | Type | Default | Notes |
|---|---|---|---|
| `baseColor` | `glm::vec3` | `1,1,1` | Multiplies the albedo map. With no map the mesh binds a built-in 1×1 white instead of texture 0 (which samples black), so an untextured material renders its base colour. |
| `metallic` | `float` | `0.0f` | |
| `roughness` | `float` | `0.5f` | |
| `ao` | `float` | `1.0f` | |
| `emissive` | `glm::vec3` | `0,0,0` | |
| `albedoTex` | `unsigned` | `0` | uploaded as sRGB |
| `normalTex` | `unsigned` | `0` | linear |
| `metallicTex` | `unsigned` | `0` | linear, R or RGB |
| `roughnessTex` | `unsigned` | `0` | linear, R or RGB |
| `aoTex` | `unsigned` | `0` | linear |
| `emissiveTex` | `unsigned` | `0` | usually sRGB. Loaded, but this renderer never binds it: only the `emissive` colour shows |

> **Gotcha** — `frag.glsl` reads the **red** channel of the metallic, roughness
> and AO maps. glTF packs roughness in green and metallic in blue of one texture,
> and the importer hands that same texture to both slots, so a packed glTF map
> gives wrong metallic and roughness values here. Separate greyscale maps are fine.

Presence helpers (`hasAlbedo()`, `hasNormal()`, …) test the ids. Materials are
shared through `using MaterialHandle = std::shared_ptr<Material>;`.

`Mesh::BindForDrawWith` (`Engine/src/core/Model.cpp`) binds a material to fixed
texture units: 0 albedo, 1 normal, 2 metallic, 3 roughness, 4 AO. It also
uploads `uHasNormalMap`, `uHasMetallicMap`, `uHasRoughnessMap`, `uHasAOMap` so
the shader knows which maps exist, then binds the mesh VAO. IBL cubemaps use
units 5 (irradiance), 6 (prefiltered) and 7 (BRDF LUT); shadow cascades start at
unit 8 (`ForwardOpaquePass::kBaseUnit`).

### Per-entity material overrides

Which material a mesh draws with is resolved per entity, per mesh, by
`Scene::chooseMaterial_`: if the entity has a `MaterialOverrides` component
(`Engine/src/core/Components.h`) with an entry for that mesh's
`Mesh::MaterialIndex()`, the override wins; otherwise the mesh's shared
`GetMaterial()` is used; if that is null, the legacy `BindForDraw` path runs.

```c++
struct MaterialOverrides {
    std::unordered_map<size_t, MyCoreEngine::MaterialHandle> byIndex;
};
```

### Scene-level shading settings

`Scene` also carries global shading state uploaded once per frame in
`RenderScene`. In *Settings → Rendering*, the editor exposes the scene's direct
light under **Lighting → Direct Light**, IBL under **Environment**, and the PBR
and normal-mapping toggles under **Post & Toggles**. The scene-level Metallic /
Roughness / AO scalars and the three map-enable flags have no editor UI at all —
they are code- and serializer-only:

| Setting | Accessors | Default |
|---|---|---|
| PBR on/off | `GetPBREnabled` / `SetPBREnabled` | `true` |
| Metallic / Roughness / AO | `GetMetallic` / `SetMetallic`, … | `0.0` / `0.5` / `1.0` |
| Use metallic / roughness / AO maps | `GetMetallicMapEnabled` / `SetMetallicMapEnabled`, … | `true` |
| Normal mapping | `GetNormalMapEnabled` / `SetNormalMapEnabled` | `true` |
| Light direction / colour / intensity | `LightDir()` / `LightColor()` / `LightIntensity()` (mutable refs) | `normalize(0.3,-1,0.2)` / white / `3.0` |
| IBL on/off, intensity | `GetIBLEnabled` / `SetIBLEnabled`, `GetIBLIntensity` / `SetIBLIntensity` | `true` / `1.0` |

IBL textures are supplied to the renderer separately:

```c++
void SetIBLTextures(unsigned int irradianceCube, unsigned int prefilteredCube,
                    unsigned int brdfLUT2D, float prefilteredMipCount);
```

If any of the three ids is `0`, the forward pass sets `uPrefilterMipCount` to
`0.0f` and skips the IBL binds entirely.

> **Note** — `Scene::LightDir()` (the shading light) and `Renderer::sunDir()`
> (the shadow-casting sun) are two separate values. The editor has a
> **Use Sun Dir for Shading Light** checkbox that copies one into the other;
> nothing keeps them in sync automatically.

## Cascaded shadow maps

`ShadowCSMPass` renders a depth map per cascade from the sun's direction and
publishes a `CSMSnapshot` (light-view-projection matrix, split far distance,
depth texture id and resolution per cascade) for the forward pass to sample.

### Defaults

`Renderer::Setup` constructs the pass as `ShadowCSMPass(4, 2048)` and seeds it:

| Property | Default | Setter (on `Renderer`) |
|---|---|---|
| Enabled | `true` | `setCSMEnabled(bool)` |
| Cascade count | `4` (max 4) | `setCSMNumCascades(int)` |
| Base resolution | `2048` (square, same for every cascade) | `setCSMBaseResolution(int)` |
| Max shadow distance | `200.0f` m | `setCSMMaxShadowDistance(float)` |
| Lambda | `0.7f` | `setCSMLambda(float)` |
| Split mode | `Lambda` — seeded by the `setLambda` above, *not* the class default; see [Split modes](#split-modes) | `setCSMLambda(float)` / `ShadowCSMPass::setSplitMode(...)` |
| Update policy | `CameraOrSunMoved` | `setCSMUpdatePolicy(...)` |
| Cascade update budget | `0` (= update all stale cascades) | `setCSMCascadeBudget(int)` |
| Stability epsilons | `0.05` m, `0.5` degrees | `setCSMEpsilons(float, float)` |
| Cascade padding | `0.0f` m | `setCSMCascadePadding(float)` |
| Depth margin | `5.0f` m | `setCSMDepthMargin(float)` |
| Slope depth bias (`glPolygonOffset` factor) | `2.0f` | `setCSMSlopeDepthBias(float)` |
| Constant depth bias (`glPolygonOffset` units) | `4.0f` | `setCSMConstantDepthBias(float)` |
| Cull front faces during depth render | `true` | `setCSMCullFrontFaces(bool)` |
| Dynamic-caster interval cap | `4` frames | `setCSMDynamicIntervalCap(int)` |

Receiver-side filtering lives on `Renderer` rather than the pass, and is
uploaded to the fragment shader every frame:

| Property | Default | Setter |
|---|---|---|
| Receiver bias, constant (texels) | `1.5f` | `setShadowBiasConst(float)` |
| Receiver bias, slope (texels, scaled by `1 - N·L`) | `2.0f` | `setShadowBiasSlope(float)` |
| PCF radius per cascade | `{1,1,1,1}`, clamped 0–4 | `setCascadeKernel(int cascade, int radius)` |
| Split cross-fade band (view-space metres) | `4.0f` | private `splitBlend_` |

> **Important** — the split blend band is 4 m, not the 20 m it once was. 20 m
> was tuned for a 1000 m shadow distance; against the current 200 m default it
> spanned entire mid cascades.

### Split modes

`ShadowCSMPass::SplitMode` is `Fixed` or `Lambda`. The class initialiser is
`Fixed` (`ShadowCSMPass.h`), but **that is not the mode you get**:
`Renderer::Setup` seeds every pass it builds with `setLambda(0.7f)`, and that
setter *selects* `Lambda`. Every pass the engine creates — the player, the
editor's Scene view, the editor's Game view — is in `Lambda` mode from frame
one. Reaching `Fixed` takes an explicit `setSplitMode(SplitMode::Fixed)`, which
nothing in either host calls.

- **Lambda** (what actually runs) is practical-split PSSM via
  `MyCoreEngine::ComputeCSMSplits` (`Engine/src/render/CSMSplits.h`) —
  `lambda = 0` is uniform, `1` is logarithmic, in between is a blend.
- **Fixed** uses the ratio table `{0.05, 0.15, 0.40, 1.0}` of the shadow range,
  right-aligned for fewer cascades (3 cascades → 15/40/100 %). Reachable only by
  calling `setSplitMode` yourself; the tests exercise it, the hosts do not.

```c++
ENGINE_API inline std::vector<float> ComputeCSMSplits(float nearZ, float farZ,
                                                      int cascades, float lambda);
```

Splits always start at the camera's real near plane and stop at
`min(maxShadowDistance, camera.FarClip)`. Changing the camera's near or far clip
at runtime refits the cascades even if the camera never moved.

Setting a lambda **selects** Lambda mode. `Renderer::setCSMLambda` forwards to
`ShadowCSMPass::setLambda`, which clamps the value, sets `splitMode_` to
`Lambda`, and marks the cascades dirty — so the editor's **Split Lambda** slider
takes effect that frame rather than whenever something else next invalidates the
cascades. Since `Renderer::Setup` already made that call at boot, the slider is
adjusting a mode the pass is in, not switching it into one. To go back, call
`setSplitMode(SplitMode::Fixed)`.

> **Gotcha** — `Renderer::CopyShadowSettingsFrom`, which the editor uses to keep
> the Game view's second renderer in step with the Scene view's, mirrors every
> other CSM setting but **not** the lambda, because `setLambda` also selects the
> split mode. The **Split Lambda** slider therefore changes the Scene view only;
> the Game view stays at `0.7`.

> **Gotcha** — the Fixed table used to be indexed such that the 5 % entry was
> skipped, producing splits of `{15, 40, 100, 100}%`: cascade 0 stretched to
> 15 % and the last cascade collapsed to a degenerate sliver, so 4-cascade
> setups really ran 3. Both split modes now enforce strictly-increasing splits
> with a range-relative epsilon plus a `std::nextafter` guard, because equal
> splits reach `glm::perspective` as `zNear == zFar` and produce NaN cascade
> matrices.

### Stabilisation

Two things keep cascades from shimmering as the camera turns:

1. **Bounding-sphere fit.** Each cascade's ortho extent comes from the bounding
   *sphere* of its view frustum slice. The radius depends only on FOV (or, for
   an orthographic camera, its half-height), aspect and split distances —
   rigid geometry — not on camera position or orientation. The slice corners
   come from `Camera::ProjectionFor(aspect, splitNear, splitFar)`, the same
   builder the renderer draws with, so a perspective and an orthographic
   camera are fitted by one path; a half-height edit or a mode switch refits
   every cascade like a FOV change does. A box fit to the slice corners changes size as you turn, which
   resizes the texel grid every update and makes snapping useless.
2. **Texel snapping.** The light projection is nudged so the world origin lands
   on a texel corner. With a constant extent the texel size is constant, so
   translating the camera shifts the shadow map by whole texels.

Casters closer to the light than the ortho near plane are pancaked onto it with
`GL_DEPTH_CLAMP` rather than clipped away, so their shadows still land in the
slice.

> **Important** — casters are culled against the **light** frustum only, never
> against the camera's Z slice. An object behind or beside the camera can still
> cast into the slice; dropping it makes shadows pop as the camera moves.
> Receiver-side slice selection happens in the fragment shader. This is why
> the screen-space size cull (below) deliberately does *not* remove casters.

### Update cadence

Re-rendering every cascade every frame is expensive, and re-rendering none of
them leaves stale light matrices that no longer cover the current slice. The
pass takes a middle road with two independent throttles.

**Movement-proportional cadence.** Each cascade bakes a movement margin into
its extent when rendered — `max(1.0f, updateMarginFraction() * radius)`, with
`updateMarginFrac_` defaulting to `0.15f`. The cascade re-renders only once the
slice centre drifts past 95 % of that margin. Near cascades update often but
are cheap (small light frustum, few casters); the far cascade updates rarely.
Coverage is guaranteed inside the margin, so nothing pops.

```c++
void  setUpdateMarginFraction(float f); // clamped to [0.02, 0.5]
float updateMarginFraction() const;
```

**Dynamic-caster throttle.** A caster that moved or rotated invalidates every
cascade its shadow can reach — and far cascades are huge, so a single spinning
object used to double the frame time. `Scene::HasDynamicCasterInViewRange`
approximates each moved caster's shadow footprint as a sphere swept along the
light direction (lengthened as the sun drops) and tests it against the cascade's
view-depth range. Cascade *i* then re-renders for dynamic casters at most every
`min(2^(i-1), cap)` frames:

```c++
void setDynamicIntervalCap(int frames); // clamped to [1, 4]; 1 disables the throttle
int  dynamicIntervalCap() const;
```

Cascades 0 and 1 stay every-frame; far ones amortise. Staleness is bounded — a
pending flag guarantees the final refresh once the caster stops.

`Scene::UpdateTransforms` is what records dirty casters, and it records **both**
the departure and arrival sphere. Recording only the new position leaves a baked
"ghost" shadow behind teleports and fast moves.

> **Gotcha** — a caster only counts if its `ModelComponent` actually has a
> loaded model. An empty `ModelComponent` renders and casts nothing, and every
> render path null-checks it; the dirty-caster predicate must too.

Add the `NoShadow` tag component to an entity to keep it out of every shadow map:

```c++
struct NoShadow {};
```

### Update policy and budget

```c++
enum class UpdatePolicy { Always, CameraOrSunMoved, Manual };
```

`Always` re-renders every cascade every frame. `CameraOrSunMoved` (the default)
applies the cadence rules above. `Manual` refreshes only on global invalidation
— a settings change, or an explicit `Renderer::forceCSMUpdate()`.

`setCSMCascadeBudget(n)` with `n > 0` caps how many cascades update per frame,
nearest first.

> **Gotcha** — round-robin amortisation is **off by default** (`budget = 0`,
> meaning "all stale cascades"). A non-zero budget leaves stale cascades whose
> light matrices no longer cover the current slice, so shadows pop while the
> camera moves. Opt in only if you know you need it.

> **Important** — wholesale changes to the caster set bypass dirty tracking.
> After `Scene::ResetToDefaults`, a scene load, or swapping a model on an
> entity without touching its transform, call `Renderer::forceCSMUpdate()`.
> The editor's `forceAllCSMUpdate_()` does this at every such point, including
> after undo.

### Editor knobs

Under **Settings → Rendering → Lighting → Sun & Shadows** in the editor
(`Editor/src/EditorSettingsPanels.cpp`):

| Control | Range | Maps to |
|---|---|---|
| Rotate Sun (Yaw/Pitch) | checkbox | `setUseSunYawPitch` |
| Yaw / Pitch | −180…180 / −89…89 | `setSunYawPitchDegrees` |
| Sun dir | −1…1 per axis | `setSunDir` |
| CSM Enabled | checkbox | `setCSMEnabled` |
| Cascades | 1–4 | `setCSMNumCascades` |
| Base Resolution | 512–4096 | `setCSMBaseResolution` |
| Split Lambda | 0–1 | `setCSMLambda` (see gotcha above) |
| Max Shadow Distance | 10–2000 | `setCSMMaxShadowDistance` |
| Cascade Padding (m) | 0–50 | `setCSMCascadePadding` |
| Depth Margin (m) | 0–50 | `setCSMDepthMargin` |
| Stability Pos / Ang Epsilon | 0–0.5 m / 0–5° | `setCSMEpsilons` (only the angle has an effect; the movement margin replaced the position one) |
| Update Budget (cascades/frame) | 0–cascades | `setCSMCascadeBudget` |
| Far Re-render Interval (frames) | 1–4 | `setCSMDynamicIntervalCap` |
| Slope / Constant Depth Bias | 0–8 / 0–16 | `setCSMSlopeDepthBias`, `setCSMConstantDepthBias` |
| Cull Front Faces | checkbox | `setCSMCullFrontFaces` |
| Receiver Bias Const / Slope (texels) | 0–8 | `setShadowBiasConst`, `setShadowBiasSlope` |
| PCF Radius (cascade 0–3) | 0–4 | `setCascadeKernel` |
| Force Rebuild CSM | button | `forceCSMUpdate` on both renderers |

**CSM Debug** switches the forward shader into a visualisation mode via
`setCSMDebugMode(int)` (clamped 0–5): `0` off, `1` cascade index, `2` shadow
factor, `3` light depth, `4` sampled depth, `5` projected UV.

`getCSMSnapshot()` returns the live `CSMSnapshot` for debug UI.

Sun direction is either set directly or derived every frame from yaw/pitch,
which is on by default with Unity-like values (`yaw -30°`, `pitch 50°`).

> **Note** — `setSunDir` compares against the current direction with an epsilon
> and only marks shadow params dirty if it actually changed, so calling it
> every frame with a constant value is free.

## Skinning — the CPU half

Animation playback, state machines and blending are described in
[Animation](../wiki/Animation.md). This section covers what the renderer needs.

Skinning is the one renderer feature the showcase freeze admits ([ADR-019](../adr/ADR-019-placeholders-through-blender.md) D1; ARCHITECTURE §2). Its CPU half is in place since ROADMAP M3.2b–d and needs no GL: a model's `Skeleton` (joints parent-first, with bind and inverse bind), each skinned mesh's `SkinData` (four joint indices and weights per vertex, beside the static `Vertex`), and its `ClipSet` (integer frames of local transforms) all come out of `Model::Decode` — how, and what is refused, is in [Assets](assets.md).

**The sampler** (`Engine/src/anim/ClipSampler.h`) is one pure function: `SamplePalette(skeleton, clip, frame, out)` composes each joint's local transform under its parent in a single pass (the skeleton is parent-first) and multiplies by the inverse bind. It takes an **integer** frame — the overloads for `float` and `double` are deleted, so a caller who computes "elapsed seconds × 60" gets a compile error rather than a pose that drifts from the frame data by a rounding — clamps a frame past the end to the last sample (holding is the honest picture of a clip authored one frame short, wrapping would hide it), and has no clock, no delta time and no state: the same frame yields the same bytes whatever was sampled before it, which is what a rollback host and a frame-stepping playtester both need. `RestPalette` is the identity for a skeleton whose inverse bind matrices invert its bind hierarchy, and `SampleWorld` gives the model-space joint transforms before the inverse bind for bounds and debug draws. `tests/test_clip_sampler.cpp` pins all of it.

**Pose bounds.** Culling reads one box per entity, and the rest-pose AABB is wrong the moment a limb extends past it. `Decode` therefore computes `ModelCPUData::poseBounds`: each joint's bounds in its own rest space (the vertices it influences, through its inverse bind), swept as eight corners through the joint's sampled world transform on every frame of every clip and the rest pose, unioned and lightly padded. A vertex blended between joints lies inside the hull of its per-joint positions, so the union contains it; `ModelDecodeSkin.TheSkinnedBoundsContainEveryVertexOfEveryClipFrame` skins every vertex of the fixture to prove it. Per-joint corners rather than every vertex keep a Debug hot reload cheap.

**The GPU half** (since ROADMAP M3.2e). A skinned mesh carries its joints and weights in a second VBO at attributes 5 (`ivec4`) and 6 (`vec4`), uploaded by `Mesh::UploadSkin` beside the untouched static buffer. The palette is a std140 uniform block, `uBones { mat4[128] }` — 8 KB, under the 16 KB minimum every GL 3.3 core driver guarantees, where a plain uniform array could not hold a humanoid's joints beside `uLightVP[4]` inside the 1024-component minimum, and shader storage buffers are GL 4.3 — owned by `SkinPaletteUBO` (`Engine/src/render/SkinPalette.h`) and bound at binding point 0; a program routes its block there once with `Shader::bindUniformBlock`. `vertex.glsl` and `shadow_depth_vert.glsl` gained `#ifdef SKINNED` blocks and nothing else: the skinned programs are the **same files** built with `#define SKINNED 1` injected after `#version` (the three-argument `Shader` constructor), so a skinned program can differ from its static twin in nothing but the skin, `invariant gl_Position` still holds across the skinned prepass and colour pair, and the blended skin matrix moves the normal and tangent along with the position (toon bands and the outline read the normal). `ForwardOpaquePass`, `ShadowCSMPass` and `TransparentPass` each build their variant at setup and hand it to the `Scene` every frame. `tests/test_skinned_draw.cpp` (label `gl`) pins the path by probing pixels: a posed joint moves only the vertices it owns, the prepassed and plain draws of a posed strip are identical byte for byte, and a tilted joint shades by its posed normal.

**Strict GLSL 3.30.** `frag.glsl` reads the cascade maps through `cascadeDepth(ci, uv)` and `cascadeTexelSize(ci)`, constant-index ladders over `uShadowCascade[4]`, because GLSL 3.30 forbids indexing a sampler array with a runtime value: NVIDIA and AMD accept `uShadowCascade[ci]` as an extension, Mesa (llvmpipe on the CI GL job, every Linux Intel/AMD driver) rejects the whole program. For the same reason `ApplyForwardShadingState` assigns every sampler its texture unit every frame, map or no map: an unset sampler defaults to unit 0, and a `samplerCube` sharing a unit with the albedo's `sampler2D` fails program validation, so Mesa refuses the draw with `GL_INVALID_OPERATION` and renders nothing while NVIDIA draws anyway. The CI GL job renders the production forward pair through the Scene-driven `SkinnedDrawFixture` tests, so a regression in either rule fails there, not on a user's Linux box.

**Submission of a posed item** (since ROADMAP M3.2f). An entity whose model is skinned and whose `SkinnedPose` is valid (and sized for the skeleton) produces draw items that carry that pose; everything else draws at rest through the static program. Posed items sort to a **suffix** after every static run, the pose pointer is part of the run key by identity — two fighters sharing one `Model` never instance-collapse into one draw with one palette — and a posed run is always one item. It skips the depth prepass (the prepass bounds overdraw across thousands of static instances; two fighters are two draws, and a posed item drawn there through the static program would write its rest depth and then fail `GL_EQUAL`) and draws under normal depth writes through the skinned program: the per-frame uniforms are uploaded to that program once on the first posed run, the material binds on it, `SkinPaletteUBO` uploads the entity's palette and binds it, and the static program is made current again afterwards with the bind caches dropped. The same rule holds in `RenderTransparent` (the skinned transparent variant) and `RenderShadowsCombined` (the skinned depth program, per cascade). If a variant failed to build the item falls through and draws at rest — visible and logged, never a crash. Culling reads the entity's `AABB`, and `generateAABB` gives a skinned model its **pose bounds** rather than its rest box, so a swung limb is not culled; and a posed entity counts as a dynamic caster every frame it wears a valid pose, so a fighter animating in place with a clean `Transform` still refreshes its shadow cascade. The three `SkinnedDrawFixture` tests for this drive the real `ForwardOpaquePass` over a real `Scene`: two fighters on one mesh keep their own poses, a limb swung outside the rest box is drawn where the rest box alone would have culled it, and a posed caster with a clean transform reads as dynamic.

## Frustum culling

The forward pass builds the culling frustum from the same camera and the same
clip planes as the projection matrix it renders with:

```c++
const Frustum camFrustum = createFrustumFromCamera(
    cam, float(fp.viewportW) / float(fp.viewportH), glm::radians(cam.Zoom),
    cam.NearClip, cam.FarClip);
scene.RenderScene(camFrustum, *shader_, cam, fp.viewportH);
```

Under an orthographic camera (`Camera::Projection`, M3.2g) the same call returns a
parallel box: the side planes run along `Front`, offset by `±OrthoHalfHeight` and
`±OrthoHalfHeight × aspect`, so a wide object next to the camera is visible and a
wide object far away is culled — the opposite of a perspective frustum
(`OrthoCamera.TheCullingFrustumIsAParallelBox`).

`createFrustumFromCamera` (`Engine/src/core/Components.h`) produces six `Plane`s
from the camera basis. Each entity's `AABB` is tested with
`AABB::isOnFrustum(frustum, transform)`, which transforms the box centre by the
world matrix and rebuilds axis-aligned extents from the scaled orientation
vectors, then does the standard projection-radius test against all six planes.
Rejected entities increment `RenderStats::culled`.

Culling requires the entity to have `ModelComponent`, `Transform` **and**
`AABB` — `RenderScene` iterates exactly that view. An entity missing `AABB` is
never drawn.

> **Gotcha** — the AABB generator uses `std::numeric_limits<float>::lowest()`,
> not `min()`. `min()` is the smallest *positive* float, which breaks the
> max-reduction for meshes whose vertices are all negative on an axis and
> produces wrong bounds, hence misculling.

## Mesh LOD

Every mesh is loaded with up to three index buffers over **one shared vertex
buffer** (`Mesh::kLodCount == 3`). Level 0 is the full mesh; levels 1 and 2 are
meshoptimizer simplifications targeting roughly 25 % and 8 % of the original
index count.

```c++
struct LodRange {
    unsigned ebo = 0;
    GLsizei  indexCount = 0;
};
const LodRange& Lod(int level) const; // level is clamped to [0, kLodCount-1]
```

Because only indices differ between levels, LODs cost VRAM in indices alone and
share the same VAO, vertex attributes and material state — so switching level
mid-batch never forces a rebind of anything except the element buffer. Each
issue path binds its own element buffer explicitly, since LOD draws mutate the
shared VAO's element-array binding:

```c++
void IssueDraw(int lod = 0) const;
void IssueDrawInstanced(GLsizei instanceCount, int lod = 0) const;
```

A level is only accepted if simplification meaningfully reduced the previous
level (`count >= 3 && count < prevCount * 9 / 10`); otherwise its slot stays
empty and `uploadLods_` aliases the previous level's EBO. Meshes with fewer than
192 indices are not simplified at all. Aliased levels are never double-deleted.

### How a level is chosen

`Scene::RenderScene` picks a level per entity from the projected size proxy
`distance / world radius`:

```c++
int lod = 0;
if (lodEnabled_) {
    // lodDist is dist, except under an orthographic camera (see the size cull)
    const float ratio = lodDist / (radius * lodDistanceScale_);
    lod = (ratio > 60.f) ? 2 : (ratio > 25.f) ? 1 : 0;
}
```

`radius` is the world-space bounding-sphere radius (half the AABB diagonal
scaled by the largest axis scale, floored at `0.01`), and `dist` is the distance
from the camera to the world-space bounding-sphere centre. A large object stays
at LOD 0 much farther out than a small one, which is the point.

```c++
void  SetLODEnabled(bool v);
bool  GetLODEnabled() const;
void  SetLODDistanceScale(float s); // clamped to [0.1, 8.0]
float GetLODDistanceScale() const;
```

`lodDistanceScale_` defaults to `1.0f`; above 1 keeps high detail farther out,
below 1 switches down sooner. The editor exposes both under **Settings →
Rendering → Post & Toggles** (slider range 0.25–4).

Shadow maps use a coarser rule — `Scene::RenderShadowsCombined` draws cascades
0 and 1 at LOD 1 and cascades 2+ at LOD 2, since the cascade index is already a
distance proxy and shadow silhouettes tolerate coarse geometry.

> **Gotcha** — LOD was silently inert for OBJ assets from the start. Assimp's
> OBJ importer emitted per-face vertices (disconnected soup) without
> `aiProcess_JoinIdenticalVertices`, so meshoptimizer could not collapse a
> single edge and every level was rejected. The flag is now set in
> `Model::Decode`. If you add importer flags, do not drop it. The asset cooker
> reports per-model LOD acceptance, so you can check a new asset directly.

## Screen-space size cull

Separately from LOD, the forward pass can drop entities whose bounding sphere
projects to fewer than N pixels tall:

```c++
void  SetSmallCullEnabled(bool v);
bool  GetSmallCullEnabled() const;
void  SetSmallCullPixels(float px); // clamped to [0, 64]; 0 disables
float GetSmallCullPixels() const;
```

The test, in `Scene::RenderScene`:

```c++
const float pixelH = (float)viewportHeightPx * radius / (dist * tanHalfFov);
if (pixelH < smallCullPixels_) { stats.culledSmall++; continue; }
```

It needs the viewport pixel height, which `ForwardOpaquePass` passes as
`fp.viewportH`. Passing `0` disables the cull, as does a `Camera::Zoom` that
degenerates `tan(fov/2)`. Under an orthographic camera projected size does not
depend on distance, so the formula is `viewportHeightPx * radius / OrthoHalfHeight`,
and LOD selection uses the distance at which a perspective camera of the same
FOV would show the same half-height — both modes pick the same LOD for the same
on-screen size.

**What it trades.** Defaults are `smallCullEnabled_ = false` and
`smallCullPixels_ = 3.0f` — off, because it changes what is visible. The
tradeoffs, all of which only bite at high pixel floors:

- **Distant popping.** There is no hysteresis, so objects hovering at the
  threshold flicker in and out as the camera moves.
- **Orphaned shadows.** The object is dropped from the **forward pass only**.
  Its caster entry is deliberately left alone, so with a low sun you can
  briefly see the shadow of something you cannot see. This is intentional: the
  shadow pass is effectively free (see below), and camera-dependent caster
  culling reintroduces the cascade-ghosting bug.

The radius used is a conservative circumscribing sphere, so the cull
under-culls — it never drops an object that would have appeared larger.

Editor: **Settings → Rendering → Post & Toggles → Cull tiny objects** plus a **Min on-screen px**
slider (0–48). The `culledSmall` stat reports how many entities it dropped.

> **Note** — the size-cull settings *are* persisted. `SceneSerializer` writes
> `smallCullEnabled` and `smallCullPixels` into the `settings` block alongside
> `lodEnabled`, `lodDistanceScale`, `instancingEnabled` and `depthPrepass`, and
> restores all six on load, so they survive a scene round-trip
> (`SceneSerializer.RoundTripSmallObjectCull` in `tests/test_scene_serializer.cpp`
> guards it). `Load` resets the scene to defaults first, so a file written before
> those keys existed loads the defaults — off, 3 px — rather than inheriting
> whatever the editing session had.

## GPU instancing and the batching key

`Scene::RenderScene` builds a `DrawItem` per mesh per surviving entity, sorts
them, then walks the sorted list looking for consecutive runs it can collapse
into one instanced draw.

```c++
struct DrawItem {
    uint64_t texKey = 0;
    const Mesh* mesh = nullptr;
    glm::mat4 model{ 1.0f };
    float     depth = 0.0f;
    int       lod = 0;                 // mesh LOD level chosen for this item
    entt::entity entity = entt::null;  // producer entity (for material overrides)
    int       alphaMode = 0;           // 0 Opaque, 1 Mask, 2 Blend
    bool      doubleSided = false;
    int       shadingModel = 0;        // 0 PBR, 1 Toon
    const SkinnedPose* pose = nullptr; // the pose a skinned item wears; part of the key by IDENTITY
};
```

**The sort key** puts posed skinned items last, then orders by `alphaMode`, then `doubleSided` (single-sided
first), then `shadingModel`, then `texKey`, then mesh pointer, then LOD, then
view depth front-to-back. The three leading fields are cached from the resolved
material so the comparator never re-resolves it, and they put the runs the depth
prepass covers — opaque *and* single-sided — in a contiguous prefix. In an
all-opaque, all-single-sided, all-PBR scene they are constant and the order
collapses exactly to the old `{texKey, mesh, lod, depth}`.

`texKey` is an FNV-1a hash from `Scene::texKeyFromMaterial_`, over the material
actually chosen for that entity (so overrides bucket correctly). It covers
**everything `BindForDrawWith` uploads on a bind**, not just textures:

- the five bound texture ids — albedo, normal, metallic, roughness, AO
  (`emissiveTex` is deliberately absent: the bind never touches it, so it cannot
  affect the draw);
- the per-material scalars — `baseColor`, `emissive`, `metallic`, `roughness`,
  `ao` — hashed by their exact float bits;
- `shadingModel`, plus `toonBands` / `toonSpecStrength` / `toonSpecSize` /
  `toonRimStrength` **for toon materials only**;
- for non-opaque materials only, `alphaMode` / `opacity` / `alphaCutoff`.

The two conditional groups mirror the bind exactly, which is what keeps them
easy to keep in sync. They matter because a run is drawn from *one* bind: two
entities that "Make unique for this entity" and then differ only in base colour
share every texture id, and two cutout materials differing only in cutoff both
draw on the instanced opaque path — either would otherwise collapse into a
single run and render with whichever item happened to sort first.

If an item has no material at all, `texKey` falls back to
`Mesh::TextureSignature()`.

**The run key** is `(texKey, mesh, lod, alphaMode, doubleSided, shadingModel, pose)` —
a run is a maximal span of consecutive items agreeing on all seven, so it is
homogeneous in textures, geometry, LOD, blend mode, cull state, shading model
and pose. A static run of 2 or more becomes a single `glDrawElementsInstanced`; a run of 1
is a plain `glDrawElements` with a `model` uniform.

> **The rule behind all of this**: an instanced run is drawn with a *single*
> bind of `items_[first]`'s material, and the sort's last tiebreaker is camera
> depth. Any value the bind uploads that is missing from the key therefore makes
> the whole batch visibly flip as the camera crosses the midpoint between two
> entities. Adding a uniform to `BindForDrawWith` means adding it here too.

Instance matrices for the whole frame go into one buffer:
`uploadInstanceMats_` orphans `instanceVBO_` at its high-water capacity with
`glBufferData(nullptr)` then fills with `glBufferSubData`, and each run points
attributes 8–11 (divisor 1) at its own byte offset. This replaced a per-run
`glBufferData` + `glMapBuffer` cycle, which cost a driver sync per run and was
the top frame cost at high instance counts.

```c++
void SetInstancingEnabled(bool enabled);
bool GetInstancingEnabled() const;
```

> **Gotcha** — the instance buffer's capacity **never shrinks**. Mesh VAOs keep
> instanced-attribute pointers baked at large byte offsets; a smaller store
> would make later fetches out of bounds, which is undefined behaviour in GL.

> **Note** — inside a non-instanced run, the material is re-bound per item.
> Entities can share a `texKey` bucket (same textures) while carrying different
> override instances with different scalars, so the scalars must be re-uploaded.

### Optional depth prepass

```c++
void SetDepthPrepassEnabled(bool v);
bool GetDepthPrepassEnabled() const;
void SetDepthPrepassShader(Shader* s); // non-owning; set per frame by the forward pass
```

When enabled, `RenderScene` first draws the exact same runs, LODs and matrices
with a no-op fragment shader and colour writes masked, then shades with
`GL_EQUAL` and depth writes off, so the PBR/PCF shader runs at most once per
pixel. The prepass program uses the *same* vertex shader as the colour pass, so
`gl_Position` is bit-identical and `GL_EQUAL` is exact.

It is **off by default**, but the Low, Medium and High quality tiers turn it on: early-Z already rejects most occluded fragments in
roughly front-to-back scenes, so on typical content the extra geometry
submission costs more than the shading it saves. Enable it for scenes with heavy
fragment cost and bad depth ordering.

## Render statistics

`Scene::GetRenderStats()` returns the previous frame's `RenderStats`, which the
editor's Rendering Stats panel displays:

| Field | Meaning |
|---|---|
| `entitiesTotal` | Entities considered |
| `culled` | Rejected by the frustum |
| `culledSmall` | Rejected by the projected-size cull |
| `itemsBuilt` | `DrawItem`s surviving culling |
| `draws` | Non-instanced draw calls |
| `instancedDraws` | Instanced draw calls |
| `instances` | Total instances drawn via instancing |
| `submitted` | Items submitted to the GPU (draws + instances) |
| `vaoBinds`, `textureBinds` | State changes |
| `lodInstances[3]` | Submitted instances per LOD level |
| `lightsActive`, `lightsCulled` | Punctual lights uploaded this frame / dropped as disabled, zero-contribution (zero intensity or range), or ranked out beyond `kMaxPunctualLights` |

## Performance characteristics

These are measured results from a per-pass A/B harness
(`tests/test_perf_render.cpp`, headless, RTX 3050 @ 1080p, 2026-07-20), run
across static bird's-eye, moving bird's-eye and low oblique wide shots. Every
configuration agreed. The findings are recorded in
the [performance page](performance.md).

**Wide and bird's-eye frames are vertex/instance-count bound. They are not
shadow-bound, not PCF-bound, and not fill-bound.**

- **Shadows are effectively free.** `setCSMEnabled(false)` — which disables both
  the cascade re-render *and* the forward shader's PCF via `uShadowsOn = 0` —
  changed the median frame time by roughly 0 ms. So did lower shadow resolution
  (1024), fewer cascades (2), a shorter shadow distance (80), and a PCF kernel
  radius of 0. Cascades are already cached by the movement-margin cadence, and
  the depth-only LOD 2 draws are cheap.
- **Not fill or fragment bound.** Rendering at **quarter resolution**
  (480×270, sixteen times fewer pixels) produced the *same* median as 1080p.
  PCF taps are not the cost.
- **Only geometry volume moves the number.** Turning LOD off was the only knob
  that changed anything, at +9 to +11 ms (all LOD 0 versus mostly LOD 2).
  Roughly 37–44k instances cost roughly 14–20 ms regardless of every other
  setting.

**Practical consequence: to speed up a wide view you must draw fewer objects,
or fewer vertices per object. Nothing else helps.** Turning down "shadow
quality" will not improve your frame rate.

That is what the screen-space size cull exists for. Measured on a low oblique
25×25 shot with a 48 px floor: 39.3k → 16.2k instances, 16.6 → 7.1 ms (−57 %).

Two related conclusions worth keeping:

- **Do not build shadow-caster culling.** It measured zero benefit and it risks
  the known ghosting invariant — camera-dependent caster culling leaves stale
  bakes in cascades that are still considered valid.
- **The dynamic-caster throttle was the fix that mattered for moving scenes.**
  A wide, moving shot with a spinning hero object went from 94.3 ms to 51.4 ms
  median (−45 %), and the spin penalty alone from +44.5 ms to +1.4 ms. Earlier
  measurement had shown that case was ~78 ms GPU against only ~16 ms
  main-thread CPU, which is why parallel cull/submission was not built.

If editor frame times are far worse than the equivalent headless run, the
renderer is probably not the culprit. `Application` exposes
`frameSceneRenderMs`, `frameUiMs` and `frameSwapMs`, shown in the Rendering
Stats panel as `3D submit` / `editor UI` / `swap/wait`, to attribute the frame
before you start tuning render settings.
