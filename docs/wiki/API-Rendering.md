# API: Rendering

Verified: 2026-12-21 @ 5a3a55d

Reference for the OpenGL renderer, its passes, and the mesh, material and shader types it draws. [Rendering (OpenGL)](Rendering-OpenGL.md) explains how they work together.

General rules:

- **GL context:** unless a row says otherwise, everything here must run on the thread that owns the current OpenGL context, after GLAD is loaded.
- **Ownership:** types that own GL objects can be moved or neither moved nor copied. None can be copied.
- **Namespaces:** most types are in `MyCoreEngine`. The pass types (`IRenderPass`, `PassContext`, `FrameParams`, the snapshots, `RenderPipeline` and the pass classes) are in the global namespace.
- Scene-side render settings, such as `PostFXSettings`, `EnvironmentSettings` and LOD, are members of `Scene`. See [API: Scene and ECS](API-Scene.md).

## Renderer

Owns the passes, HDR targets, sun, shadows and environment for one view. A host with two views needs two renderers.

**Header:** `Engine/src/core/Renderer.h`

| Method | Description |
|---|---|
| `void Setup(int fbWidth, int fbHeight)` | Create targets and the shadow pass. Call once |
| `void RenderFrame(Scene& scene, Shader& shader, Camera& camera, int fbWidth, int fbHeight, float deltaTime, unsigned targetFBO)` | Draw one frame. Target 0 is the window. Resizes itself. The first call keeps a pointer to `shader`, so keep that object alive and pass the same one |
| `void ApplyQualityTier(Scene::QualityLevel level, Scene& scene)` | Set LOD, culling, prepass, FXAA, bloom and shadow size. `Custom` changes nothing |
| `void setExposure(float e)` | Minimum 0.01. Not read from the scene automatically |
| `float exposure() const` | Default 1 |
| `void SetUIDraw(UIDrawFn fn)` | Callback run after all effects. An empty function disables it |
| `bool hasUIDraw() const` | |
| `Renderer2D& renderer2D()` | This renderer's 2D batcher |

```cpp
#include "core/Renderer.h"
#include "core/Scene.h"
#include "core/Shader.h"

using namespace MyCoreEngine;

// Needs a current GL context. EnsureGLADLoaded() must have succeeded.
void DrawFrames(Scene& scene, Camera& camera, int frames) {
    Shader forward("Exported/Shaders/vertex.glsl", "Exported/Shaders/frag.glsl");
    if (!forward.isValid()) return;

    Renderer renderer;
    renderer.Setup(1280, 720);
    renderer.ApplyQualityTier(Scene::QualityLevel::High, scene);
    for (int i = 0; i < frames; ++i) {
        scene.UpdateTransforms();
        renderer.setExposure(scene.PostFX().exposure);
        renderer.RenderFrame(scene, forward, camera, 1280, 720, 1.0f / 60.0f);
    }
}
```

### Sun

| Method | Description |
|---|---|
| `glm::vec3 sunDir() const` | Direction the light travels |
| `void setSunDir(const glm::vec3& d)` | Normalised. Overwritten every frame while yaw and pitch mode is on |
| `void setUseSunYawPitch(bool e)` | On by default |
| `bool getUseSunYawPitch() const` | |
| `void setSunYawPitchDegrees(float yawDeg, float pitchDeg)` | Default -30 and 50 |
| `void getSunYawPitchDegrees(float& yawDeg, float& pitchDeg) const` | |

This is the direction for shadows and the procedural sky. Shading uses `Scene::LightDir()`. Keep them equal.

### Environment

`RenderFrame` calls `SyncEnvironment`, so hosts rarely need these.

| Method | Description |
|---|---|
| `bool ApplyEnvironment(const EnvironmentSettings& env, const glm::vec3& sunDir)` | Bake now. Takes milliseconds. A bad HDRi falls back to the procedural sky |
| `void SyncEnvironment(const EnvironmentSettings& env, const glm::vec3& sunDir)` | Bake only if an input changed |
| `const std::string& EnvironmentError() const` | Last bake error, or empty. A bad HDRi also leaves it empty, because the fallback sky bake succeeds and clears it |
| `void SetIBLTextures(unsigned int irradianceCube, unsigned int prefilteredCube, unsigned int brdfLUT2D, float prefilteredMipCount)` | Use your own maps. The last value is the highest mip index. The next bake replaces them |
| `void SetEnvironmentCube(unsigned int cube)` | Cube the sky draws. 0 for none |
| `unsigned int EnvironmentCube() const` | |

### Shadows

Each has a matching getter. Defaults are the values after `Setup`.

| Setter | Default | Range and meaning |
|---|---|---|
| `setCSMEnabled(bool e)` | true | |
| `setCSMNumCascades(int n)` | 4 | 1 to 4 |
| `setCSMBaseResolution(int r)` | 2048 | Pixels per side, for every cascade |
| `setCSMMaxShadowDistance(float d)` | 200 | At least 1 |
| `setCSMLambda(float v)` | 0.7 | 0 uniform, 1 logarithmic. Selects lambda split mode |
| `setCSMCascadePadding(float m)` | 0 | Extra extent, at least 0 |
| `setCSMDepthMargin(float m)` | 5 | Extra depth, at least 0 |
| `setCSMSlopeDepthBias(float v)` | 2 | Polygon offset factor |
| `setCSMConstantDepthBias(float v)` | 4 | Polygon offset units |
| `setCSMCullFrontFaces(bool on)` | true | Draw back faces into the map |
| `setShadowBiasConst(float v)` | 1.5 | Receiver bias in texels |
| `setShadowBiasSlope(float v)` | 2 | Receiver bias at grazing angles, in texels |
| `setCascadeKernel(int cascade, int radius)` | 1 | Filter radius, 0 to 4 |
| `setCSMUpdatePolicy(ShadowCSMPass::UpdatePolicy p)` | `CameraOrSunMoved` | When cascades redraw |
| `setCSMCascadeBudget(int n)` | 0 | Most cascades per frame. 0 is no limit |
| `setCSMDynamicIntervalCap(int frames)` | 4 | 1 to 4. Longest wait for far cascades |
| `setCSMEpsilons(float posMeters, float angDegrees)` | 0.05, 0.5 | Only the angle is used |
| `setCSMDebugMode(int m)` | 0 | 0 to 5. Read it with `csmDebugMode()` |

| Method | Description |
|---|---|
| `void forceCSMUpdate()` | Redraw all cascades next frame. Call after a scene load |
| `const CSMSnapshot& getCSMSnapshot() const` | Matrices and textures of the last frame |
| `void CopyShadowSettingsFrom(const Renderer& src)` | Copies only changed values, and never lambda. Safe every frame |

## Shader

A GLSL program built from two files. Move-only.

**Header:** `Engine/src/core/Shader.h`

| Symbol | Description |
|---|---|
| `Shader(const char* vertexPath, const char* fragmentPath)` | Load, compile, link. Logs errors and does not throw |
| `Shader(const char* vertexPath, const char* fragmentPath, const char* defines)` | Inserts `defines` after the `#version` line |
| `isValid()` | **Check this.** A failed shader is still an object |
| `ID` | GL program id |
| `void use() const` | Make current. The setters below need this |
| `bool bindUniformBlock(const std::string& blockName, unsigned binding) const` | False if the block does not exist |
| `setBool`, `setInt`, `setFloat` | Scalars, by uniform name |
| `setVec2`, `setVec3`, `setVec4` | From a `glm` vector or from components |
| `setMat2`, `setMat3`, `setMat4` | From a `glm` matrix |

Uniform locations are cached by name. Setting a name the shader does not use has no effect.

## Material

Plain data shared by every mesh that uses it.

**Header:** `Engine/src/core/Material.h`

| Field | Default | Description |
|---|---|---|
| `baseColor` | 1, 1, 1 | Multiplies the albedo map |
| `metallic` | 0 | Used when there is no metallic map |
| `roughness` | 0.5 | Used when there is no roughness map |
| `ao` | 1 | Used when there is no AO map |
| `emissive` | 0, 0, 0 | Added light |
| `alphaMode` | `Opaque` | See `AlphaMode` |
| `opacity` | 1 | Blend only |
| `alphaCutoff` | 0.5 | Mask only |
| `doubleSided` | false | Draw back faces |
| `shadingModel` | `PBR` | See `ShadingModel` |
| `toonBands` | 4 | Diffuse steps |
| `toonSpecStrength` | 0.35 | Highlight strength |
| `toonSpecSize` | 0.5 | Highlight size |
| `toonRimStrength` | 0.25 | Rim light |
| `albedoTex`, `normalTex`, `metallicTex`, `roughnessTex`, `aoTex` | 0 | GL texture ids, for the OpenGL renderer |
| `emissiveTex` | 0 | GL id. The OpenGL renderer never binds it |
| `albedoPath`, `normalPath`, `metallicPath`, `roughnessPath`, `aoPath`, `emissivePath` | empty | Source files, for the Vulkan renderer |

| Member | Description |
|---|---|
| `hasAlbedo()`, `hasNormal()`, `hasMetallic()`, `hasRoughness()`, `hasAO()`, `hasEmissive()` | The GL id is set. Paths are not considered |
| `isBlended()`, `isMasked()` | Alpha mode tests |
| `MaterialHandle` | `std::shared_ptr` to a `Material` |

| Enum value | Meaning |
|---|---|
| `AlphaMode::Opaque` | Ignore alpha |
| `AlphaMode::Mask` | Discard below the cutoff |
| `AlphaMode::Blend` | Transparent |
| `ShadingModel::PBR` | Cook-Torrance |
| `ShadingModel::Toon` | Banded |
| `TexSlot::Albedo`, `TexSlot::Normal`, `TexSlot::Metallic`, `TexSlot::Roughness`, `TexSlot::AO`, `TexSlot::Emissive` | Texture slots |

```cpp
#include "core/Components.h"
#include "core/Material.h"
#include "core/Scene.h"

// Give one entity its own red material in slot 0. Other users of the model keep theirs.
void MakeRed(MyCoreEngine::Scene& scene, entt::entity e) {
    auto mat = std::make_shared<MyCoreEngine::Material>();
    mat->baseColor = { 1.0f, 0.1f, 0.1f };
    mat->roughness = 0.3f;
    scene.registry.get_or_emplace<MaterialOverrides>(e).byIndex[0] = mat;
}
```

## Mesh

Vertex and index buffers with three levels of detail and an optional skin. Move-only.

**Headers:** `Engine/src/core/Model.h`, `Engine/src/core/Mesh.h`

`Mesh` is declared in `Model.h`. `Engine/src/core/Mesh.h` contains only commented-out code and declares nothing.

| Method | Description |
|---|---|
| `Mesh(const std::vector<Vertex>& vertices, const std::vector<unsigned int>& indices, const std::vector<Texture>& textures)` | Builds LODs and uploads. Slow for large meshes |
| `Mesh(std::vector<Vertex> vertices, std::vector<unsigned int> indices, LodIndexArrays precomputedLods)` | Upload only |
| `static LodIndexArrays ComputeLodIndices(const std::vector<Vertex>& vertices, const std::vector<unsigned int>& indices)` | No GL. Safe on a worker thread |
| `void UploadSkin(const SkinData& skin)` | Joints at attribute 5, weights at 6 |
| `bool Skinned() const`, `bool HasSkinData() const` | |
| `const SkinData& Skin() const` | CPU copy, used by the Vulkan renderer |
| `const std::vector<Vertex>& Vertices() const` | CPU copy |
| `const std::vector<unsigned int>& Indices() const` | CPU copy |
| `unsigned int IndexCount() const` | Level 0 |
| `unsigned int VAO() const` | GL id |
| `kLodCount` | 3 |
| `LodIndexArrays` | One index list per level |
| `LodRange::ebo`, `LodRange::indexCount` | Index buffer and count of one level |
| `const LodRange& Lod(int level) const` | Level is clamped. A missing level repeats the previous one |
| `void BindForDrawWith(MyCoreEngine::Shader& shader, const MyCoreEngine::Material& mat) const` | Bind a material and the VAO |
| `void BindForDraw(MyCoreEngine::Shader& shader) const` | Bind the mesh's own material. Does not set alpha or toon values |
| `void IssueDraw(int lod) const` | Draw. The VAO must be bound |
| `void IssueDrawInstanced(GLsizei instanceCount, int lod) const` | Instance matrices must be bound at attributes 8 to 11 |
| `void Draw(Shader& shader) const` | Bind and draw level 0 |
| `void SetMaterial(const MyCoreEngine::MaterialHandle& m, size_t slot)` | |
| `const MyCoreEngine::MaterialHandle& GetMaterial() const` | May be null |
| `size_t MaterialIndex() const` | Slot, the key in `MaterialOverrides` |
| `uint64_t TextureSignature() const` | Batch key for a mesh without a material |
| `FindEmbeddedTextureRGBA` | Same lookup as on `Model` |

| Data type | Fields |
|---|---|
| `Vertex::Position`, `Vertex::Normal`, `Vertex::TexCoords`, `Vertex::Tangent`, `Vertex::Bitangent` | Attributes 0 to 4 |
| `Texture::id`, `Texture::type`, `Texture::path` | Legacy texture record |

## Model

An imported file: meshes, materials, skeleton and clips. Load through the asset manager where you can, because it shares and streams models. See [API: Assets](API-Assets.md).

**Header:** `Engine/src/core/Model.h`

| Method | Description |
|---|---|
| `Model(const std::string& path, bool gamma)` | Import and upload. Blocks |
| `static ModelCPUData Decode(const std::string& path, bool gamma, const std::unordered_set<std::string>* skipDecodeKeys)` | No GL. Safe on a worker thread. Check `valid` |
| `static std::unordered_set<std::string> CachedTextureKeys()` | Main thread. Pass to `Decode` to skip loaded textures |
| `Model(ModelCPUData&& cpu)` | The GL half |
| `void Draw(Shader& shader)` | Draw all meshes, without scene batching |
| `const std::vector<Mesh>& Meshes() const` | |
| `const std::vector<MyCoreEngine::MaterialHandle>& Materials() const` | By slot. Shared by all users of the model |
| `const std::string& SourcePath() const` | |
| `bool IsSkinned() const` | Has a skeleton |
| `const Skeleton& GetSkeleton() const` | |
| `const ClipSet& GetClips() const` | |
| `const ModelCPUData::PoseBounds& GetPoseBounds() const` | Box around every clip frame |
| `static bool FindEmbeddedTextureRGBA(const std::string& virtualPath, int& outWidth, int& outHeight, std::vector<unsigned char>& outRgba)` | Pixels of a texture stored inside the model file |

GL textures are cached for the life of the process and are not freed with the model.

```cpp
#include "core/Model.h"
#include <memory>

using namespace MyCoreEngine;

ModelCPUData DecodeOnWorker(const std::string& path) { return Model::Decode(path); }

std::shared_ptr<Model> FinishOnMainThread(ModelCPUData&& cpu) {
    return cpu.valid ? std::make_shared<Model>(std::move(cpu)) : nullptr;
}
```

### ModelCPUData

| Field | Default | Description |
|---|---|---|
| `textures`, `materials`, `meshes` | empty | Decoded parts |
| `skeleton`, `clips` | empty | Animation data |
| `poseBounds` | invalid | Pose box |
| `sourcePath`, `directory` | empty | Origin |
| `valid` | false | The import succeeded |
| `importError` | empty | Reason for failure |

| Nested type and fields | Description |
|---|---|
| `TextureData::key`, `TextureData::file` | Cache key and resolved file |
| `TextureData::width`, `TextureData::height`, `TextureData::pixels` | RGBA8, bottom row first |
| `TextureData::srgb`, `TextureData::decoded`, `TextureData::embedded` | Flags, all false by default |
| `MaterialData::name`, `MaterialData::base` | Name and scalar values |
| `MaterialData::albedo`, `MaterialData::normal`, `MaterialData::metallic`, `MaterialData::roughness`, `MaterialData::ao`, `MaterialData::emissive` | Index into `textures`, or -1 |
| `MeshData::vertices`, `MeshData::indices`, `MeshData::lodIndices` | Geometry |
| `MeshData::materialIndex`, `MeshData::skin` | Slot, or -1, and weights |
| `PoseBounds::min`, `PoseBounds::max`, `PoseBounds::valid` | Box |

## RenderTarget

An off-screen RGBA8 colour buffer with no depth. `Renderer` brings its own depth.

**Header:** `Engine/src/core/RenderTarget.h`

| Method | Description |
|---|---|
| `void Create(int width, int height)` | |
| `void Resize(int width, int height)` | No work if the size is the same |
| `void Destroy()` | Also run by the destructor |
| `unsigned fbo() const` | Pass to `Renderer::RenderFrame` |
| `unsigned colorTexture() const` | |
| `int width() const`, `int height() const` | |

## GL and image helpers

**Headers:** `Engine/src/core/GLInit.h`, `Engine/src/core/ImageIO.h`

| Function | Description |
|---|---|
| `bool EnsureGLADLoaded()` | Load GL functions for the Engine library. Needs a current context. An executable that calls GL itself needs its own GLAD load |
| `void SetImageFlipVerticallyOnLoad(bool enable)` | Changes stb_image's global flag for the whole process |

## Render passes

What a pass implements and what it is given. These types are in the global namespace.

**Header:** `Engine/src/render/IRenderPass.h`

| Method | Description |
|---|---|
| `const char* name() const` | Label |
| `void setup(PassContext&)` | Runs once, before the first `execute` |
| `void resize(PassContext&, int, int)` | Output size changed |
| `bool execute(PassContext&, MyCoreEngine::Scene&, Camera&, const FrameParams&)` | Runs every frame, also when the effect is off. Return early |
| `bool wantsLdrSlot(const PassContext&, const MyCoreEngine::Scene&) const` | True only if `execute` will consume an LDR slot. Must not look at `ldrTex_A`. Default false |

### FrameParams

| Field | Default | Description |
|---|---|---|
| `view`, `proj` | | Camera matrices |
| `deltaTime` | 0 | Seconds |
| `frameIndex` | 0 | Counts up |
| `viewportW`, `viewportH` | 0 | Pixels |

### PassContext

| Field | Default | Description |
|---|---|---|
| `defaultFBO` | 0 | Final target |
| `hdrFBO`, `hdrColorTex`, `hdrDepthTex` | 0 | HDR target. Depth can be sampled |
| `ldrFBO_A`, `ldrTex_A`, `ldrFBO_B`, `ldrTex_B` | 0 | LDR pair |
| `postPassesLeft` | 0 | LDR effects still to run |
| `postSrcTex` | 0 | Texture the next effect samples |
| `unsigned tonemapTarget() const` | | Where the tonemap writes |
| `PostTarget nextPostTarget()` | | Take one slot. Call exactly once per effect that draws |
| `PostTarget::srcTex`, `PostTarget::dstFBO`, `PostTarget::isFinal` | 0, 0, false | Result of the call above |
| `fsQuadVAO` | 0 | Fullscreen quad, 6 vertices |
| `tonemapShader` | null | Owned by the renderer |
| `sunDir`, `exposure` | down, 1 | |
| `splitBlend` | 0 | Cascade cross-fade in metres. The renderer sets 4 |
| `csmDebug` | 0 | Debug view |
| `shadowBiasConst`, `shadowBiasSlope`, `cascadeKernel` | 1.5, 2, all 1 | Shadow filter |
| `csm`, `ibl` | empty | Snapshots |

### Snapshots

| Field | Default | Description |
|---|---|---|
| `CSMSnapshot::cascades` | 0 | Number in use |
| `CSMSnapshot::lightVP`, `CSMSnapshot::splitFar` | | Matrix and far distance per cascade |
| `CSMSnapshot::depthTex`, `CSMSnapshot::resPer` | 0 | Texture and size per cascade |
| `CSMSnapshot::enabled` | false | |
| `IBLSnapshot::environment`, `IBLSnapshot::irradiance`, `IBLSnapshot::prefiltered`, `IBLSnapshot::brdfLUT` | 0 | GL textures |
| `IBLSnapshot::mipCount` | 0 | Highest mip **index**, not the count |

An image effect usually looks like this:

```cpp
#include "render/IRenderPass.h"

class InvertPass final : public IRenderPass {
public:
    const char* name() const override { return "Invert"; }
    bool wantsLdrSlot(const PassContext&, const MyCoreEngine::Scene&) const override {
        return enabled_;            // the same test as execute()
    }
    bool execute(PassContext& ctx, MyCoreEngine::Scene&, Camera&, const FrameParams&) override {
        if (!enabled_ || ctx.postPassesLeft <= 0) return true;
        const PassContext::PostTarget target = ctx.nextPostTarget();
        (void)target;               // bind dstFBO, sample srcTex, draw fsQuadVAO
        return true;
    }
private:
    bool enabled_ = true;
};
```

## RenderPipeline

Runs passes in the order they were added.

**Header:** `Engine/src/render/RenderPipeline.h`

| Method | Description |
|---|---|
| `T& add(Args&&...args)` | Construct a pass at the end. The pipeline owns it |
| `void setup(PassContext& ctx)` | Set up passes added since the last call |
| `void resize(PassContext& ctx, int w, int h)` | |
| `void executeAll(PassContext& ctx, MyCoreEngine::Scene& scene, Camera& cam, const FrameParams& fp)` | Ignores return values |
| `int countLdrSlots(const PassContext& ctx, const MyCoreEngine::Scene& scene) const` | Passes that want an LDR slot |

There is no way to remove or reorder a pass.

## CSM splits

**Header:** `Engine/src/render/CSMSplits.h`

| Function | Description |
|---|---|
| `std::vector<float> ComputeCSMSplits(float nearZ, float farZ, int cascades, float lambda)` | Returns `cascades + 1` distances, from `nearZ` to `farZ`. Asserts `0 < nearZ < farZ`. No GL |
| `float Lerp(float a, float b, float t)` | Linear interpolation |

## SkinPaletteUBO

Uniform buffer with the joint matrices of one draw. Move-only.

**Header:** `Engine/src/render/SkinPalette.h`

| Symbol | Description |
|---|---|
| `kBinding` | Binding point 0 |
| `kBlockName` | `"uBones"`, the block name in GLSL |
| `SkinPaletteUBO()` | Allocates room for 128 matrices. Empty without a GL context |
| `void Upload(const glm::mat4* palette, std::size_t count) const` | Extra joints are dropped |
| `void Bind() const` | Bind to `kBinding` |
| `bool Valid() const` | |
| `unsigned Id() const` | GL buffer id |

## IBLBaker

Bakes environment lighting. `Renderer` owns one, so use this directly only outside the renderer. Not copyable.

**Header:** `Engine/src/render/IBLBaker.h`

| Method | Description |
|---|---|
| `bool BakeFromFile(const std::string& hdrPath, const Settings& s)` | Equirectangular `.hdr` inside the project. Paths that leave it are rejected |
| `bool BakeProceduralSky(const SkyParams& sky, const Settings& s)` | |
| `const IBLTextures& textures() const` | Owned by the baker |
| `const std::string& lastError() const` | |
| `void Release()` | Free everything |
| `void SetShaderDirectory(std::string dir)` | Default `Exported/Shaders` |

A file that cannot be read leaves the previous bake in place. Bakes restore the framebuffer, viewport, depth, cull, blend and active texture state.

| Field | Default | Description |
|---|---|---|
| `IBLSettings::envSize` | 512 | Sky cube face |
| `IBLSettings::irradianceSize` | 32 | Diffuse cube face |
| `IBLSettings::prefilterSize`, `IBLSettings::prefilterMips` | 128, 5 | Reflection cube |
| `IBLSettings::brdfSize` | 512 | BRDF table |
| `SkyParams::sunDir` | down | Direction the light travels |
| `SkyParams::zenith`, `SkyParams::horizon`, `SkyParams::ground` | sky colours | Gradient |
| `SkyParams::sunIntensity` | 3 | Sun disc |
| `IBLTextures::environment`, `IBLTextures::irradiance`, `IBLTextures::prefiltered`, `IBLTextures::brdfLUT` | 0 | GL textures |
| `IBLTextures::maxMip` | 0 | Highest prefiltered mip index |
| `IBLTextures::valid()` | | The three lighting maps exist |

## Pass classes

`Renderer` creates these. You need them only for tests or a custom pipeline.

### ShadowCSMPass

Most settings are reached through `Renderer`. These are not:

**Header:** `Engine/src/render/passes/ShadowCSMPass.h`

| Symbol | Description |
|---|---|
| `ShadowCSMPass(int cascades, int baseRes)` | Defaults 4 and 2048 |
| `UpdatePolicy::Always` | Redraw every frame |
| `UpdatePolicy::CameraOrSunMoved` | Redraw what became stale. Default |
| `UpdatePolicy::Manual` | Redraw only on a settings change or `forceUpdate` |
| `SplitMode::Fixed`, `SplitMode::Lambda` | Fixed table of 5, 15, 40 and 100%, or `ComputeCSMSplits` |
| `void setSplitMode(SplitMode m)` | The only way back to `Fixed` after setting lambda |
| `void setUpdateMarginFraction(float f)` | Default 0.15, range 0.02 to 0.5. Larger redraws less often with coarser texels |
| `const CSMSnapshot& snapshot() const` | |

### Other passes

**Headers:** `Engine/src/render/passes/ForwardOpaquePass.h`, `Engine/src/render/passes/ForwardShading.h`, `Engine/src/render/passes/SkyboxPass.h`, `Engine/src/render/passes/TransparentPass.h`, `Engine/src/render/passes/BloomPass.h`, `Engine/src/render/passes/TonemapPass.h`, `Engine/src/render/passes/OutlinePass.h`, `Engine/src/render/passes/ColorGradePass.h`, `Engine/src/render/passes/VignettePass.h`, `Engine/src/render/passes/FXAAPass.h`, `Engine/src/render/passes/UIPass.h`

| Symbol | Description |
|---|---|
| `ForwardOpaquePass(Shader& shader)` | Borrows the forward shader and builds its prepass and skinned variants |
| `TransparentPass(Shader& shader)` | Same shader. Must run after the sky |
| `void ApplyForwardShadingState(Shader& shader, const PassContext& ctx, const FrameParams& fp)` | Shared uniforms and texture units |
| `SkyboxPass`, `BloomPass`, `TonemapPass` | HDR stages |
| `OutlinePass`, `ColorGradePass`, `VignettePass` | LDR effects, configured by `Scene::PostFX()` |
| `FXAAPass` | Last LDR effect |
| `void setEdgeThreshold(float t)` | FXAA, default 0.125 |
| `void setEdgeThresholdMin(float t)` | FXAA, default 0.0312 |
| `void setSubpixel(float s)` | FXAA, default 0.75 |
| `UIPass` | Runs the UI callback |
| `UIDrawFn` | `void(Renderer2D&, int widthPx, int heightPx, float dt)` |

## Related pages

- [Rendering (OpenGL)](Rendering-OpenGL.md)
- [API: Scene and ECS](API-Scene.md), [API: Assets](API-Assets.md), [API: RHI](API-RHI.md), [API: UI and 2D](API-UI.md)
