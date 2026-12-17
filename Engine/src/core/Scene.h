// Scene.h
#pragma once

#include <entt/entt.hpp>
#include <vector>
#include <algorithm>
#include <cstdint>
#include <memory>

#include "Entity.h"
#include "Components.h"
#include "Shader.h"
#include "Model.h"
#include "../render/SkinPalette.h"
#include "Scene.h"

//forward declaration of glad unit
typedef unsigned int GLuint;

// Batched draw item
struct DrawItem {
    uint64_t texKey = 0;
    const Mesh* mesh = nullptr;
    glm::mat4 model{ 1.0f };
    float     depth = 0.0f;
    int       lod = 0;                 // mesh LOD level chosen for this item
    entt::entity entity = entt::null;  // producer entity (for material overrides)
    // 0 Opaque, 1 Mask, 2 Blend. Cached from the resolved material so the sort
    // and the opaque/masked split do not re-resolve it per comparison. Leads
    // the opaque sort so Opaque runs precede Mask runs; Blend items never enter
    // items_ at all (they go to a separately sorted transparent list).
    int       alphaMode = 0;
    bool      doubleSided = false;
    // 0 PBR, 1 Toon. MUST be part of the batch key: a run is drawn with ONE
    // material bind (items_[first]), so instances with different shading models
    // that share textures would otherwise merge into one run and all render as
    // whichever item happened to be first after culling -- a whole batch of
    // objects flipping PBR<->Toon as the camera moved.
    int       shadingModel = 0;
    // The pose this item is drawn in (ROADMAP M3.2f), null for a static or
    // unposed item. Part of the run key by IDENTITY: two fighters sharing one
    // Model must never instance-collapse into one draw with one palette.
    const SkinnedPose* pose = nullptr;
};

// Tag component: add to an entity to skip it from shadow maps.
struct NoShadow {};

namespace MyCoreEngine {

    // Environment lighting for a scene. PURE DATA — the renderer bakes GL
    // resources from it; nothing here is a texture id, so it serializes and
    // survives undo/restore like any other scene setting.
    struct EnvironmentSettings {
        enum class Source { ProceduralSky = 0, HDRi = 1 };

        // Defaults to the SHIPPED sky, so a brand-new scene is properly lit
        // without the author configuring anything. Safe to default to a file
        // because a missing/unreadable path falls back to the procedural sky
        // (see Renderer::ApplyEnvironment) — both paths are tested, so a
        // project that deletes the asset still gets an environment rather
        // than a black scene.
        //
        // The shipped default is a PURE SKY (no ground/terrain baked in): a
        // location-specific HDRi imposes someone else's horizon on every
        // scene, which reads as wrong as soon as your own geometry does not
        // line up with it.
        Source      source = Source::HDRi;
        std::string hdriPath = "Exported/Env/kloofendal_puresky_2k.hdr";

        // NOTE: how strongly the environment LIGHTS the scene lives in
        // Scene::SetIBLIntensity, which already existed and is already
        // serialized. Duplicating it here would give the Inspector two
        // sliders that disagree.
        float skyIntensity = 1.0f;        // scales the DRAWN sky only
        bool  drawSkybox = true;

        // Procedural sky. Defaults are a clear-ish daytime sky; the sun
        // direction is taken from the scene's sun so the environment and the
        // shadow-casting light cannot disagree about where it is.
        glm::vec3 zenith{ 0.10f, 0.22f, 0.45f };
        glm::vec3 horizon{ 0.62f, 0.72f, 0.86f };
        glm::vec3 ground{ 0.22f, 0.20f, 0.18f };
        float     sunIntensity = 3.0f;

        // Cheap value comparison so hosts can re-bake only on a real change:
        // baking is milliseconds, far too slow to do every frame.
        bool operator==(const EnvironmentSettings& o) const {
            return source == o.source && hdriPath == o.hdriPath &&
                   skyIntensity == o.skyIntensity &&
                   drawSkybox == o.drawSkybox && zenith == o.zenith &&
                   horizon == o.horizon && ground == o.ground &&
                   sunIntensity == o.sunIntensity;
        }
        bool operator!=(const EnvironmentSettings& o) const { return !(*this == o); }

        // What the BAKER actually consumes (see Renderer::ApplyEnvironment):
        // hdriPath feeds IBLBaker::BakeFromFile, the rest feed SkyParams.
        // skyIntensity and drawSkybox are deliberately ABSENT -- both are
        // applied AFTER the bake and change nothing it produces. Routing them
        // through the re-bake gate meant dragging "Sky brightness", or ticking
        // "Draw skybox", re-read the HDRi off disk and re-baked the whole IBL
        // chain -- milliseconds per frame of the drag, to change a uniform.
        //
        // operator== stays full-value on purpose: serializer round-trips and
        // the editor's undo snapEq both need every field to count.
        bool sameBakeInputs(const EnvironmentSettings& o) const {
            return source == o.source && hdriPath == o.hdriPath &&
                   zenith == o.zenith && horizon == o.horizon &&
                   ground == o.ground && sunIntensity == o.sunIntensity;
        }
    };

    struct RenderStats {
        unsigned draws = 0;           // non-instanced draw calls
        unsigned instancedDraws = 0;  // instanced draw calls
        unsigned instances = 0;       // total instances drawn via instancing
        unsigned vaoBinds = 0;
        unsigned textureBinds = 0;    // when a new texture bucket is bound
        unsigned culled = 0;          // entities rejected by frustum
        unsigned culledSmall = 0;     // entities rejected by projected-size cull
        unsigned submitted = 0;       // items submitted to GPU (draws + instances)
        unsigned itemsBuilt = 0;      // items_ after culling (meshes that passed)
        unsigned entitiesTotal = 0;   // 'total' (as you already increment)
        unsigned lodInstances[3] = { 0, 0, 0 }; // submitted instances per LOD level
        unsigned lightsActive = 0;    // punctual lights uploaded this frame
        unsigned lightsCulled = 0;    // in the scene but out of range / disabled
    };

    // One punctual light resolved to world space and ready to upload. Kept
    // separate from LightComponent so the selection step is pure data and can
    // be unit-tested without a GL context.
    struct PunctualLight {
        glm::vec3 position{ 0.f };
        float     range = 0.f;
        glm::vec3 color{ 1.f };
        float     intensity = 0.f;
        glm::vec3 spotDir{ 0.f, 0.f, -1.f }; // world-space aim (spot only)
        float     cosOuter = -1.f;
        float     cosInner = 1.f;
        int       type = 0;                  // matches LightType
    };

    // --- transform hierarchy helpers (P2-8) --------------------------------
    // True if `node` is `ancestor` itself or sits anywhere below it.
    ENGINE_API bool IsSameOrDescendantOf(entt::registry& reg, entt::entity node,
                                         entt::entity ancestor);
    // World matrix resolved through the Parent chain from local TRS values
    // (correct even when cached modelMatrix values are stale/dirty).
    ENGINE_API glm::mat4 ResolveWorldMatrix(entt::registry& reg, entt::entity e);
    // --- game camera helpers -----------------------------------------------
    // The camera entity the game renders from: highest-priority ENABLED
    // CameraComponent with a Transform (ties: lowest entity index);
    // entt::null when the scene has none (callers fall back to their own).
    // Stateless — for blending between cameras use a CameraDirector, which
    // runs this same selection internally.
    ENGINE_API entt::entity FindActiveCamera(entt::registry& reg);
    // Copies the entity's world pose + lens into `cam` (Position/Front/Up/
    // Right from the world matrix columns, Zoom from fovDeg, NearClip/
    // FarClip from the clip planes). Returns false if the entity is not a
    // valid camera (cam is left untouched).
    ENGINE_API bool SyncCameraFromEntity(entt::registry& reg, entt::entity e,
                                         Camera& cam);

    // Decompose an affine TRS matrix into position / YXZ euler degrees /
    // scale — EXACTLY the conventions Transform::localMatrix rebuilds, so a
    // decompose->rebuild round-trip is lossless for shear-free matrices.
    // (ImGuizmo's DecomposeMatrixToComponents uses a different euler order
    // and silently re-orients compound rotations — never use it to fill
    // Transform::rotation.)
    ENGINE_API void DecomposeTRS(const glm::mat4& m, glm::vec3& outPos,
                                 glm::vec3& outRotDeg, glm::vec3& outScale);
    // Reparent `child` under `newParent` (entt::null = make root) while
    // preserving its world transform: the local TRS is rewritten against the
    // new parent. Refuses cycles and entities without Transforms.
    ENGINE_API bool SetParentKeepWorld(entt::registry& reg, entt::entity child,
                                       entt::entity newParent);

    class ENGINE_API Scene {
    public:
        entt::registry registry;

        virtual ~Scene(); // frees instanceVBO_

        // Create a new entity and return the wrapper.
        Entity createEntity();

        // "New scene": destroys every entity and restores the scene-level
        // settings (lighting, material scalars, toggles) to their defaults.
        // GL resources (instance buffer) are kept. Callers own the follow-up
        // bookkeeping: stale entity handles (selection, undo history) and a
        // shadow rebuild (wholesale caster removal bypasses dirty tracking).
        void ResetToDefaults();

        void UpdateTransforms();
        // Renderer calls this; builds a draw list with frustum culling +
        // optional projected-size culling, sorts, then batches by texture key.
        // viewportHeightPx (pixels) drives the screen-size cull; 0 disables it
        // (e.g. callers with no framebuffer size handy).
        virtual void RenderScene(const Frustum& camFrustum, Shader& shader, Camera& camera,
                                 int viewportHeightPx = 0);

        // Draws the Blend-mode geometry collected by the most recent
        // RenderScene, back-to-front and alpha-composited. MUST run after the
        // skybox and with the SAME forward shader, so transparents blend over
        // the opaque scene and the sky. Global lighting uniforms are re-uploaded
        // here (RenderScene set them, but this keeps the pass self-contained).
        // No-op when the last frame collected no transparent geometry.
        void RenderTransparent(Shader& shader, Camera& camera);
        bool HasTransparent() const { return !transparentItems_.empty(); }

        // Depth-only shadow pass (directional)
        void RenderShadowDepth(Shader & shadowShader, const glm::mat4 & lightVP);

        // Toggle instancing at runtime
        void SetInstancingEnabled(bool enabled) { instancingEnabled_ = enabled; }
        bool GetInstancingEnabled() const { return instancingEnabled_; }

        // Punctual lights are a BOUNDED set: the shader carries a fixed array,
        // so when a scene has more lights than this the strongest ones win
        // rather than an arbitrary prefix. Must match MAX_PUNCTUAL_LIGHTS in
        // Exported/Shaders/frag.glsl.
        static constexpr size_t kMaxPunctualLights = 16;

        // Gathers every enabled LightComponent with a Transform, resolves it to
        // world space, and keeps the kMaxPunctualLights most influential
        // (brightest per unit distance-squared from the camera).
        //
        // Camera distance is a RANKING term only — nothing is dropped for being
        // far away, because a lamp 400 units from the camera can still be the
        // only thing lighting the wall the camera is pointed at. The shader's
        // windowed range falloff is what zeroes a light that cannot reach a
        // fragment. Pure function of the registry — no GL, no renderer state —
        // so it is directly testable.
        static void SelectPunctualLights(entt::registry& reg, const glm::vec3& camPos,
                                         std::vector<PunctualLight>& out,
                                         size_t maxLights = kMaxPunctualLights,
                                         unsigned* culledOut = nullptr);

        // Mesh LOD: level picked per entity from camera distance vs object size
        void  SetLODEnabled(bool v) { lodEnabled_ = v; }
        bool  GetLODEnabled() const { return lodEnabled_; }
        // >1 keeps high detail farther out; <1 switches down sooner (cheaper)
        void  SetLODDistanceScale(float s) { lodDistanceScale_ = std::clamp(s, 0.1f, 8.f); }
        float GetLODDistanceScale() const { return lodDistanceScale_; }

        // Projected-size cull: drop objects whose bounding sphere projects
        // smaller than N pixels tall from the forward pass. Adaptive with
        // camera distance/altitude — the lever that actually helps a
        // vertex/instance-bound wide view (shadows/PCF/fill measured free).
        // Needs the viewport pixel height passed to RenderScene.
        void  SetSmallCullEnabled(bool v) { smallCullEnabled_ = v; }
        bool  GetSmallCullEnabled() const { return smallCullEnabled_; }
        // pixel-height floor; higher culls more (and pops sooner). 0 disables.
        void  SetSmallCullPixels(float px) { smallCullPixels_ = std::clamp(px, 0.f, 64.f); }
        float GetSmallCullPixels() const { return smallCullPixels_; }

        // Depth prepass: lay depth down first (cheap shader), then shade color
        // with depth-equal so each pixel runs the PBR shader exactly once.
        void  SetDepthPrepassEnabled(bool v) { depthPrepassEnabled_ = v; }
        bool  GetDepthPrepassEnabled() const { return depthPrepassEnabled_; }
        // Non-owning; set each frame by the forward pass (same vertex shader as
        // the color pass so gl_Position matches bit-for-bit under GL_EQUAL).
        void  SetDepthPrepassShader(Shader* s) { depthPrepassShader_ = s; }
        // Non-owning, set each frame by the passes that build them (ROADMAP
        // M3.2e): the SKINNED variants of the forward colour program, its
        // depth prepass, the CSM depth program and the transparent forward
        // program. The draw paths route skinned items to them (M3.2f); a null
        // means the variant failed to compile and skinned items fall back to
        // the static program in their rest pose.
        void  SetSkinnedShaders(Shader* color, Shader* prepass) { skinnedShader_ = color; skinnedPrepassShader_ = prepass; }
        void  SetSkinnedShadowShader(Shader* s) { skinnedShadowShader_ = s; }
        void  SetSkinnedTransparentShader(Shader* s) { skinnedTransparentShader_ = s; }
        Shader* SkinnedShader() const { return skinnedShader_; }
        Shader* SkinnedPrepassShader() const { return skinnedPrepassShader_; }
        Shader* SkinnedShadowShader() const { return skinnedShadowShader_; }
        Shader* SkinnedTransparentShader() const { return skinnedTransparentShader_; }

        // True if the SHADOW FOOTPRINT of any caster whose transform changed
        // this frame overlaps the camera view-depth range [zNear, zFar].
        // Fragments pick their cascade by view depth, so only cascades whose
        // slice range the shadow can reach ever sample it — a spinning object
        // near the camera must not re-render the (huge, expensive) far
        // cascades every frame.
        bool HasDynamicCasterInViewRange(const glm::vec3& camPos, const glm::vec3& camFwd,
                                         float zNear, float zFar,
                                         const glm::vec3& sunDir) const;
        
        // Read-only stats for the last frame
        const RenderStats &GetRenderStats() const { return lastStats_; }

        // Environment lighting. Scene-level (like the sun) rather than a
        // component: there is exactly one environment, and it is what the
        // single CSM-casting sun is lighting alongside.
        EnvironmentSettings&       Environment() { return environment_; }
        const EnvironmentSettings& Environment() const { return environment_; }
        void SetEnvironment(const EnvironmentSettings& e) { environment_ = e; }
        bool GetNormalMapEnabled() const { return normalMapEnabled_; }
        void SetNormalMapEnabled(bool v) { normalMapEnabled_ = v; }
        
        bool  GetPBREnabled() const { return pbrEnabled_; }
        void  SetPBREnabled(bool v) { pbrEnabled_ = v; }
        float GetMetallic()  const { return metallic_; }
        float GetRoughness() const { return roughness_; }
        float GetAO()        const { return ao_; }
        void  SetMetallic(float v) { metallic_ = std::clamp(v, 0.f, 1.f); }
        void  SetRoughness(float v) { roughness_ = std::clamp(v, 0.f, 1.f); }
        void  SetAO(float v) { ao_ = std::clamp(v, 0.f, 1.f); }
        glm::vec3& LightDir() { return lightDir_; }     // editable
        glm::vec3& LightColor() { return lightColor_; }
        float& LightIntensity() { return lightIntensity_; }
        bool GetMetallicMapEnabled()  const { return metallicMapEnabled_; }
        bool GetRoughnessMapEnabled() const { return roughnessMapEnabled_; }
        bool GetAOMapEnabled()        const { return aoMapEnabled_; }
        void SetMetallicMapEnabled(bool v) { metallicMapEnabled_ = v; }
        void SetRoughnessMapEnabled(bool v) { roughnessMapEnabled_ = v; }
        void SetAOMapEnabled(bool v) { aoMapEnabled_ = v; }
        // Post-process antialiasing (FXAA). On by default: every edge in the
        // renderer aliases without it, and measurement says fill rate is the
        // resource with headroom here.
        bool  GetAAEnabled() const { return aaEnabled_; }
        void  SetAAEnabled(bool v) { aaEnabled_ = v; }

        // Post-process stack, applied after tonemapping: tonemap -> [effects]
        // -> FXAA. Scene-level and serialized like the other render settings.
        // Grows as effects land (vignette, colour grade, outline, bloom, ...).
        struct PostFXSettings {
            struct Vignette {
                bool  enabled    = false;
                float intensity  = 0.35f; // corner darkening, 0..1
                float roundness  = 1.0f;  // 0 = frame rectangle .. 1 = circular
                float smoothness = 0.5f;  // falloff softness, 0..1
            } vignette;

            // Ink outline from scene-depth discontinuities (silhouettes +
            // depth edges) -- the comic-book line that pairs with cel shading.
            struct Outline {
                bool  enabled   = false;
                float thickness = 1.5f;   // neighbour tap offset, pixels
                float threshold = 0.15f;  // edge sensitivity (relative depth)
                float strength  = 0.9f;   // ink opacity, 0..1
                glm::vec3 color{ 0.02f, 0.02f, 0.03f }; // near-black ink
            } outline;

            // Bloom: bright-pass + blurred glow composited back into the HDR
            // image before tonemap (an HDR pass, not part of the LDR chain).
            struct Bloom {
                bool  enabled   = false;
                float threshold = 1.0f; // HDR luminance above which pixels bloom
                float intensity = 0.5f; // composite strength
            } bloom;

            // Procedural colour grade (no external LUT asset needed): white
            // balance + lift/gain + contrast + saturation, applied to the
            // tonemapped image. Covers the day-to-day of a LUT workflow.
            struct ColorGrade {
                bool  enabled     = false;
                float contrast    = 1.0f; // 1 = neutral
                float saturation  = 1.0f; // 1 = neutral, 0 = greyscale
                float temperature = 0.0f; // -1 cool .. +1 warm
                float tint        = 0.0f; // -1 green .. +1 magenta
                float lift        = 0.0f; // black-point offset, -0.5..0.5
                float gain        = 1.0f; // white-point scale, 0.5..2
            } colorGrade;

            // Atmospheric height-fog + volumetric light scattering (sun & punctual halos).
            struct Fog {
                bool      enabled       = true;
                float     density       = 0.0018f; // exponential distance fog density
                float     heightFalloff = 0.06f;   // exponential falloff above ground
                float     maxOpacity    = 0.45f;   // max fog blend factor, 0..1
                float     scattering    = 0.30f;   // volumetric sun & point/spot light scattering
                glm::vec3 color{ 0.62f, 0.72f, 0.84f };
            } fog;

            enum class ToneMapper : int {
                ACES    = 0,
                AgX     = 1,
                Neutral = 2
            };
            ToneMapper toneMapper = ToneMapper::ACES;
            float      exposure   = 1.0f;
        };
        PostFXSettings&       PostFX()       { return postFX_; }
        const PostFXSettings& PostFX() const { return postFX_; }

        // HDRP-lite quality tiers. A preset (Low/Med/High) is applied by
        // Renderer::ApplyQualityTier, which fans out into all the individual
        // render toggles; Custom means "leave the individual settings alone".
        // Stored so the editor and the Player boot to the same tier.
        enum class QualityLevel { Low = 0, Medium = 1, High = 2, Custom = 3 };
        QualityLevel GetQualityLevel() const { return qualityLevel_; }
        void SetQualityLevel(QualityLevel q) { qualityLevel_ = q; }

        bool  GetIBLEnabled() const { return iblEnabled_; }
        void  SetIBLEnabled(bool v) { iblEnabled_ = v; }
        // Whether the environment maps actually EXIST this frame. Runtime
        // state set by the render pass, deliberately NOT serialized: it
        // describes GL resources, not authoring intent. IBL needs both this
        // and the user's iblEnabled_ toggle.
        void  SetIBLAvailable(bool v) { iblAvailable_ = v; }
        bool  GetIBLAvailable() const { return iblAvailable_; }
        float GetIBLIntensity() const { return iblIntensity_; }
        void  SetIBLIntensity(float v) { iblIntensity_ = std::max(0.0f, v); }
        // add a forward-only method (public)
        virtual void RenderDepth(class Shader& depthProg, const glm::mat4& lightVP);
        virtual void RenderDepthCascade(Shader& prog, const glm::mat4& lightVP, float splitNear, float splitFar, const glm::mat4& camView);

#include <functional>

        struct CascadeParam {
            glm::mat4 lightVP;
            float splitNear;
            float splitFar;
            glm::mat4 viewMatrix; // camera view matrix to check splitZ
            // THE TRUE CASCADE INDEX this entry represents, which is NOT its
            // position in the vector.
            //
            // ShadowCSMPass submits only the cascades that went stale this
            // frame, compacted -- so cascade 3 alone arrives as bucket 0. The
            // pass remaps buckets back through its own table for the depth
            // ATTACHMENT, and that remap is why the depth always landed in the
            // right texture while anything else keyed off the bucket counter
            // silently used the wrong cascade. Shadow LOD was exactly that:
            // a lone far cascade got the near cascade's detail.
            int cascadeIndex = 0;
        };
        // Culls and buckets entities for all cascades in one go.
        // preDrawCallback(index) is invoked for EVERY cascade before its bucket
        // is drawn -- including cascades whose bucket is empty, because the
        // callback is what binds and CLEARS the cascade's depth target. Skipping
        // it for empty buckets left last frame's depth baked in, so a scene that
        // lost its last caster kept a permanent phantom shadow. Callers must
        // therefore not treat "callback fired" as "geometry was drawn".
        virtual void RenderShadowsCombined(Shader& shadowShader, const std::vector<CascadeParam>& cascades, std::function<void(int)> preDrawCallback = nullptr);

     protected:
        // Test seam: the per-cascade caster buckets built by the last
        // RenderShadowsCombined call, so culling can be asserted directly
        // instead of inferred from callback invocations.
        const std::vector<DrawItem>& shadowBucketForTest_(int cascade) const {
            return shadowCascadeItems_[cascade];
        }
        // Test seam: the instanced batch key. Two materials that upload any
        // different value MUST hash differently, or their draws merge into one
        // run that binds only the first item's material.
        static uint64_t batchKeyForTest_(const Material& m) {
            return texKeyFromMaterial_(m);
        }

     private:
         std::vector<DrawItem> items_;
         // Blend-mode items, built by RenderScene and consumed by
         // RenderTransparent later in the same frame (after the skybox, so they
         // composite over it). Kept OUT of items_ because they sort back-to-
         // front, do not write depth, and cannot batch like opaque geometry.
         std::vector<DrawItem> transparentItems_;
         // Reusable storage for shadow items per cascade (up to 4)
         std::vector<DrawItem> shadowCascadeItems_[4];
         // private:
         GLuint instanceVBO_ = 0;
         std::size_t instanceVBOCapacity_ = 0; // high-water mark, never shrinks
         void ensureInstanceBuffer_();
         // Orphan at capacity + subdata: the store must NEVER shrink, because
         // mesh VAOs keep instanced-attrib pointers baked at large offsets and
         // a smaller store would make later fetches out-of-bounds (GL UB).
         void uploadInstanceMats_();
         // sets attribs 8..11 + divisors on the current VAO, reading from
         // instanceVBO_ starting at byteOffset
         void bindInstanceAttribs_(std::size_t byteOffset) const;

         // Choose material (override -> shared) for an item and bind it for drawing
         static bool aabbIntersectsLightFrustum(const glm::mat4& lightVP, const AABB& aabb, const glm::mat4& model);
         
         const Material * chooseMaterial_(entt::entity e, const Mesh & mesh) const;
         void bindMaterialForItem_(const DrawItem & di, Shader & shader) const;
         static uint64_t texKeyFromMaterial_(const Material & m);
         // Per-frame sun/punctual-light/IBL uniform upload shared by the
         // opaque and transparent passes so both shade identically.
         void uploadGlobalShadingUniforms_(Shader& shader, Camera& camera, RenderStats& stats);

         bool instancingEnabled_ = true;
         bool lodEnabled_ = true;
         float lodDistanceScale_ = 1.0f;
         // Off by default: it changes what's visible (distant objects pop out),
         // so it's opt-in. Editor exposes an enable + pixel-floor slider; the
         // player can turn it on per project. 3px is a safe "sub-visible" floor.
         bool  smallCullEnabled_ = false;
         float smallCullPixels_ = 3.0f;
         // Off by default: early-Z already rejects most occluded fragments in
         // front-to-back-ish scenes, so on this content the extra geometry
         // submission costs more than the shading it saves. Enable for scenes
         // with heavy fragment cost + bad depth ordering.
         bool depthPrepassEnabled_ = false;
         Shader* depthPrepassShader_ = nullptr; // non-owning (forward pass owns it)
         Shader* skinnedShader_            = nullptr; // non-owning (forward pass owns it), M3.2e
         Shader* skinnedPrepassShader_     = nullptr; // non-owning (forward pass owns it)
         Shader* skinnedShadowShader_      = nullptr; // non-owning (CSM pass owns it)
         Shader* skinnedTransparentShader_ = nullptr; // non-owning (transparent pass owns it)

         // Per-frame scratch: instanced-run table + gathered instance matrices
         // (single buffer upload per frame; per-run map/unmap cycles were the
         // top frame cost at high instance counts)
         struct DrawRun {
             uint64_t texKey;
             const Mesh* mesh;
             int lod;
             std::size_t first;     // index into items_
             std::size_t count;
             std::size_t matOffset; // index into instanceMats_
             int alphaMode = 0;     // homogeneous within a run (0 Opaque, 1 Mask)
             const SkinnedPose* pose = nullptr; // a posed run is one item, drawn skinned (M3.2f)
         };
         std::vector<DrawRun> runs_;
         // The one palette buffer every skinned draw uploads into, created on
         // first use on the main thread (a Scene can be built headless).
         std::unique_ptr<SkinPaletteUBO> palette_;
         void ensurePalette_();
         std::vector<glm::mat4> instanceMats_;
         // per-frame scratch for the selected punctual lights (reused so the
         // light upload does not allocate every frame)
         std::vector<PunctualLight> punctualScratch_;

         // world-space bounding spheres of casters whose transforms changed
         // this frame
         struct DirtyCaster { glm::vec3 center; float radius; };
         std::vector<DirtyCaster> dirtyCasters_;

         RenderStats lastStats_;
         EnvironmentSettings environment_{};
         PostFXSettings postFX_{};
         QualityLevel qualityLevel_ = QualityLevel::Custom;
         bool normalMapEnabled_ = true;

         bool  pbrEnabled_ = true;
         float metallic_ = 0.0f;
         float roughness_ = 0.5f;
         float ao_ = 1.0f;
         glm::vec3 lightDir_ = glm::normalize(glm::vec3(0.3f, -1.0f, 0.2f));
         glm::vec3 lightColor_ = glm::vec3(1.0f);
         float     lightIntensity_ = 3.0f;
         bool metallicMapEnabled_ = true;
         bool roughnessMapEnabled_ = true;
         bool aoMapEnabled_ = true;
         bool  aaEnabled_ = true;
         bool  iblEnabled_ = true;
         bool  iblAvailable_ = false; // runtime; set by the render pass
         float iblIntensity_ = 1.0f;
    };

} // namespace MyCoreEngine
