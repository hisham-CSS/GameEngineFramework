# API: scene and ECS

Verified: 2026-12-21 @ 5a3a55d

Reference for scenes, components, reflection, serialization, scene swaps and prefabs. [ECS and scenes](ECS-and-Scene.md) explains how they fit together. Types are in namespace `MyCoreEngine` unless a section says otherwise.

Use all of this from the main thread. Functions that load models or draw need the renderer's context, and say so.

## Scene

An EnTT registry plus scene-wide render settings.

**Header:** `Engine/src/core/Scene.h`

### Entities and transforms

| Member | What it does |
|---|---|
| `entt::registry registry` | Public. All entities and components live here |
| `Entity createEntity()` | New entity with no components |
| `void ResetToDefaults()` | Destroys every entity and restores settings. All handles become invalid |
| `void UpdateTransforms()` | Resolves world matrices from the roots down. The loop calls it once per frame |

| Free function | What it does |
|---|---|
| `bool IsSameOrDescendantOf(entt::registry& reg, entt::entity node, entt::entity ancestor)` | Walks up the parents |
| `glm::mat4 ResolveWorldMatrix(entt::registry& reg, entt::entity e)` | World matrix from local values. Correct even if caches are stale |
| `void DecomposeTRS(const glm::mat4& m, glm::vec3& outPos, glm::vec3& outRotDeg, glm::vec3& outScale)` | Matrix to `Transform` values. Assumes no shear and no negative scale |
| `bool SetParentKeepWorld(entt::registry& reg, entt::entity child, entt::entity newParent)` | Reparents in place. `entt::null` makes a root. False if invalid or a cycle |
| `entt::entity FindActiveCamera(entt::registry& reg)` | Highest-priority enabled camera, or null |
| `bool SyncCameraFromEntity(entt::registry& reg, entt::entity e, Camera& cam)` | Copies pose and lens into a `Camera` |

```cpp
auto& t = scene.registry.get<Transform>(door);
t.rotation.y = 90.f;
t.dirty = true;   // required, or the change is never seen
```

### Global shading settings

| Member | Default | Meaning |
|---|---|---|
| `glm::vec3& LightDir()` | 0.3, -1, 0.2 normalized | Sun direction |
| `glm::vec3& LightColor()` | white | Sun colour |
| `float& LightIntensity()` | 3 | Sun strength |
| `void SetPBREnabled(bool v)` | on | PBR shading |
| `bool GetPBREnabled() const` | | Reads it |
| `void SetMetallic(float v)` | 0 | Global fallback, 0 to 1 |
| `float GetMetallic() const` | | Reads it |
| `void SetRoughness(float v)` | 0.5 | Global fallback, 0 to 1 |
| `float GetRoughness() const` | | Reads it |
| `void SetAO(float v)` | 1 | Global fallback, 0 to 1 |
| `float GetAO() const` | | Reads it |
| `void SetNormalMapEnabled(bool v)` | on | Normal maps |
| `bool GetNormalMapEnabled() const` | | Reads it |
| `void SetMetallicMapEnabled(bool v)` | on | Metallic maps |
| `bool GetMetallicMapEnabled() const` | | Reads it |
| `void SetRoughnessMapEnabled(bool v)` | on | Roughness maps |
| `bool GetRoughnessMapEnabled() const` | | Reads it |
| `void SetAOMapEnabled(bool v)` | on | Occlusion maps |
| `bool GetAOMapEnabled() const` | | Reads it |
| `void SetIBLEnabled(bool v)` | on | Image-based lighting |
| `bool GetIBLEnabled() const` | | Reads it |
| `void SetIBLIntensity(float v)` | 1 | At least 0 |
| `float GetIBLIntensity() const` | | Reads it |
| `void SetIBLAvailable(bool v)` | off | Set by the renderer once a bake exists |
| `bool GetIBLAvailable() const` | | Reads it |
| `void SetAAEnabled(bool v)` | on | FXAA |
| `bool GetAAEnabled() const` | | Reads it |

### Quality and culling

| Member | Default | Meaning |
|---|---|---|
| `void SetQualityLevel(QualityLevel q)` | `Custom` | Stores the label only. `Renderer::ApplyQualityTier` applies a tier |
| `QualityLevel GetQualityLevel() const` | | Reads it |
| `void SetInstancingEnabled(bool enabled)` | on | Merge equal meshes into one draw |
| `bool GetInstancingEnabled() const` | | Reads it |
| `void SetLODEnabled(bool v)` | on | Mesh detail levels |
| `bool GetLODEnabled() const` | | Reads it |
| `void SetLODDistanceScale(float s)` | 1 | 0.1 to 8 |
| `float GetLODDistanceScale() const` | | Reads it |
| `void SetSmallCullEnabled(bool v)` | off | Skip objects small on screen |
| `bool GetSmallCullEnabled() const` | | Reads it |
| `void SetSmallCullPixels(float px)` | 3 | 0 to 64 |
| `float GetSmallCullPixels() const` | | Reads it |
| `void SetDepthPrepassEnabled(bool v)` | off | Depth-only pass first |
| `bool GetDepthPrepassEnabled() const` | | Reads it |

| `QualityLevel` value | Number |
|---|---|
| `Low` | 0 |
| `Medium` | 1 |
| `High` | 2 |
| `Custom` | 3 |

### Environment

`Environment()` returns the settings by reference. `SetEnvironment` replaces them. The renderer rebakes when a bake input changes.

| Member | What it does |
|---|---|
| `EnvironmentSettings& Environment()` | Read or edit in place |
| `void SetEnvironment(const EnvironmentSettings& e)` | Replaces all of it |
| `EnvironmentSettings::operator==` | Compares every field |
| `bool EnvironmentSettings::sameBakeInputs(const EnvironmentSettings& o) const` | Compares only what needs a rebake |

| `EnvironmentSettings` field | Default | Meaning |
|---|---|---|
| `source` | `HDRi` | `ProceduralSky` = 0 or `HDRi` = 1 |
| `hdriPath` | `"Exported/Env/kloofendal_puresky_2k.hdr"` | Checked by the path sandbox when baked |
| `skyIntensity` | 1 | Brightness of the drawn sky |
| `drawSkybox` | true | Draw it or only light with it |
| `zenith` | 0.10, 0.22, 0.45 | Procedural sky |
| `horizon` | 0.62, 0.72, 0.86 | Procedural sky |
| `ground` | 0.22, 0.20, 0.18 | Procedural sky |
| `sunIntensity` | 3 | Procedural sun |

### Post-processing

`PostFX()` returns `PostFXSettings` by reference.

| Member | What it does |
|---|---|
| `PostFXSettings& PostFX()` | Read or edit in place |
| `toneMapper` | `ACES` = 0 (default), `AgX` = 1, `Neutral` = 2 |
| `exposure` | 1. The serializer clamps it to 0.1 to 8 |

| Group | Fields and defaults |
|---|---|
| `Vignette` | `enabled` false, `intensity` 0.35, `roundness` 1, `smoothness` 0.5 |
| `Outline` | `enabled` false, `thickness` 1.5, `threshold` 0.15, `strength` 0.9, `color` near black |
| `Bloom` | `enabled` false, `threshold` 1, `intensity` 0.5 |
| `ColorGrade` | `enabled` false, `contrast` 1, `saturation` 1, `temperature` 0, `tint` 0, `lift` 0, `gain` 1 |
| `Fog` | `enabled` **true**, `density` 0.0018, `heightFalloff` 0.06, `maxOpacity` 0.45, `scattering` 0.30, `color` pale blue |

The OpenGL renderer ignores `Fog` and `toneMapper`: only the Vulkan ray tracer reads them. OpenGL takes its exposure from `Renderer::setExposure`. The editor copies `exposure` there, but the player does not. More in [Rendering (OpenGL)](Rendering-OpenGL.md) and [Vulkan ray tracing](Vulkan-Ray-Tracing.md).

### Drawing

The OpenGL render passes call these. They need a current GL context. They draw entities that have `ModelComponent`, `Transform` and `AABB`.

| Member | What it does |
|---|---|
| `void RenderScene(const Frustum& camFrustum, Shader& shader, Camera& camera, int viewportHeightPx = 0)` | Culls, sorts and draws opaque items. Collects transparent ones |
| `void RenderTransparent(Shader& shader, Camera& camera)` | Draws what the last `RenderScene` collected |
| `bool HasTransparent() const` | Anything collected |
| `void RenderShadowDepth(Shader& shadowShader, const glm::mat4& lightVP)` | Depth from one light matrix |
| `void RenderDepth(Shader& depthProg, const glm::mat4& lightVP)` | Virtual depth draw |
| `void RenderDepthCascade(Shader& prog, const glm::mat4& lightVP, float splitNear, float splitFar, const glm::mat4& camView)` | One shadow cascade |
| `void RenderShadowsCombined(Shader& shadowShader, const std::vector<CascadeParam>& cascades, std::function<void(int)> preDrawCallback = nullptr)` | All cascades in one scene walk |
| `bool HasDynamicCasterInViewRange(const glm::vec3& camPos, const glm::vec3& camFwd, float zNear, float zFar, const glm::vec3& sunDir) const` | A caster moved in this slice |
| `static void SelectPunctualLights(entt::registry& reg, const glm::vec3& camPos, std::vector<PunctualLight>& out, size_t maxLights = kMaxPunctualLights, unsigned* culledOut = nullptr)` | Picks the lights to upload |
| `kMaxPunctualLights` | 16 |
| `const RenderStats& GetRenderStats() const` | Counters from the last draw |
| `void SetDepthPrepassShader(Shader* s)` | Set by the renderer. Not owned |
| `void SetSkinnedShaders(Shader* color, Shader* prepass)` | Set by the renderer. Not owned |
| `void SetSkinnedShadowShader(Shader* s)` | Set by the renderer. Not owned |
| `void SetSkinnedTransparentShader(Shader* s)` | Set by the renderer. Not owned |
| `Shader* SkinnedShader() const` | Reads it back |
| `Shader* SkinnedPrepassShader() const` | Reads it back |
| `Shader* SkinnedShadowShader() const` | Reads it back |
| `Shader* SkinnedTransparentShader() const` | Reads it back |

| Helper struct | What it holds |
|---|---|
| `Scene::CascadeParam` | `lightVP`, `splitNear`, `splitFar`, `viewMatrix`, `cascadeIndex` |
| `PunctualLight` | A light ready for upload: `position`, `range`, `color`, `intensity`, `spotDir`, `cosOuter`, `cosInner`, `type` |
| `DrawItem` | One queued draw. Global namespace |

| `RenderStats` field | Counts |
|---|---|
| `draws` | Draw calls |
| `instancedDraws` | Of those, instanced |
| `instances` | Instances drawn |
| `vaoBinds` | Vertex array binds |
| `textureBinds` | Texture binds |
| `culled` | Rejected by the frustum |
| `culledSmall` | Rejected by size |
| `submitted` | Items that survived |
| `itemsBuilt` | Items queued |
| `entitiesTotal` | Entities looked at |
| `lodInstances` | Instances per detail level, three entries |
| `lightsActive` | Lights uploaded |
| `lightsCulled` | Lights left out |

### Shadow tag

| Component | What it does |
|---|---|
| `NoShadow` | Empty tag in the global namespace. The entity casts no shadow. Add it with `registry.emplace` |

## Entity

A handle and a registry pointer. It owns nothing, so copies are free.

**Header:** `Engine/src/core/Entity.h`

| Member | What it does |
|---|---|
| `Entity(entt::entity handle, entt::registry* registry)` | Wraps an existing handle |
| `T& addComponent<T>(Args&&... args)` | The component must not be there yet. Does not compile for empty tags |
| `T& getComponent<T>()` | The component must exist |
| `bool hasComponent<T>() const` | Tests for it |

An `Entity` converts to `entt::entity`, so it can be passed to any registry function.

## Components

Plain data in the **global** namespace. Including this header also applies `using namespace MyCoreEngine`.

**Header:** `Engine/src/core/Components.h`

| Component | Fields and defaults |
|---|---|
| `Name` | `value` = `"Entity"` |
| `Parent` | `value` = `entt::null` |
| `ModelComponent` | `model` = null. A null model is legal |
| `MaterialOverrides` | `byIndex`: material slot to `MaterialHandle` |
| `SkinnedPose` | `palette` empty, `valid` false. Derived each frame |

### Transform

| Member | What it does |
|---|---|
| `position` | Local if parented. Default zero |
| `rotation` | Euler degrees, Y then X then Z |
| `scale` | Default 1 |
| `modelMatrix` | World matrix. Written by `UpdateTransforms` |
| `dirty` | Set true after changing the values above |
| `glm::mat4 localMatrix() const` | From position, rotation and scale |
| `void updateMatrix()` | Writes the local matrix into `modelMatrix`. Only right for a root |
| `glm::vec3 getRight() const` | World X axis, scaled |
| `glm::vec3 getUp() const` | World Y axis, scaled |
| `glm::vec3 getBackward() const` | World Z axis, scaled |
| `glm::vec3 getForward() const` | The opposite of backward |
| `glm::vec3 getGlobalScale() const` | Lengths of the world axes |

### CameraComponent

| Field | Default | Meaning |
|---|---|---|
| `fovDeg` | 60 | Vertical field of view |
| `nearClip` | 0.1 | Must be above 0 |
| `farClip` | 1000 | Must be above `nearClip` |
| `priority` | 0 | Highest wins |
| `enabled` | true | |
| `projection` | `Perspective` | Or `Orthographic` |
| `orthoHalfHeight` | 10 | Orthographic only |

| Function | What it does |
|---|---|
| `float MinFarClipFor(float nearClip)` | Smallest far plane that is safely above the near plane |

### LightComponent

| Field | Default | Meaning |
|---|---|---|
| `type` | `Point` | `LightType` value |
| `color` | white | Linear |
| `intensity` | 10 | |
| `range` | 15 | Reaches zero here |
| `innerAngleDeg` | 20 | Spot only |
| `outerAngleDeg` | 30 | Spot only |
| `enabled` | true | |

| `LightType` value | Number |
|---|---|
| `Point` | 0 |
| `Spot` | 1 |

### Bounding volumes

| Symbol | What it does |
|---|---|
| `AABB(const glm::vec3& min, const glm::vec3& max)` | Model-space box. No default constructor |
| `AABB(const glm::vec3& inCenter, float iI, float iJ, float iK)` | From a centre and half extents |
| `std::array<glm::vec3, 8> getVertice() const` | The eight corners |
| `AABB generateAABB(const Model& model)` | Box of a model. Uses pose bounds for a skinned model |
| `Sphere generateSphereBV(const Model& model)` | Sphere around the model's box |
| `BoundingVolume` | Base of `Sphere`, `SquareAABB` and `AABB` |
| `bool isOnFrustum(const Frustum& camFrustum, const Transform& transform) const` | Tests the transformed volume |
| `bool isOnOrForwardPlane(const Plane& plane) const` | Tests one plane |
| `Plane` | `normal` and `distance` |
| `float getSignedDistanceToPlane(const glm::vec3& point) const` | Positive in front |
| `Frustum` | Six planes: `topFace`, `bottomFace`, `rightFace`, `leftFace`, `farFace`, `nearFace` |
| `Frustum createFrustumFromCamera(const Camera& cam, float aspect, float fovY, float zNear, float zFar)` | `fovY` in radians. Handles orthographic cameras |
| `Sphere` | `center` and `radius`. The transformed test halves the scaled radius, so prefer `AABB` |
| `SquareAABB` | `center` and one `extent` |

Physics, audio, script, animation and UI components are in [API: physics and audio](API-Physics-Audio.md), [API: scripting](API-Scripting.md), [API: animation](API-Animation.md) and [API: UI](API-UI.md).

## Reflection

Describes components by name for generic code.

**Header:** `Engine/src/core/Reflection.h`

### ComponentRegistry

A singleton. The 15 built-in components are registered on first use. No locking.

| Member | What it does |
|---|---|
| `static ComponentRegistry& Instance()` | The one instance |
| `void Register(ComponentMeta meta)` | Adds an entry, or replaces the one with that name |
| `void Unregister(const std::string& name)` | Removes it |
| `const ComponentMeta* Find(const std::string& name) const` | Null if unknown. Invalid after the next `Register` |
| `const std::vector<ComponentMeta>& All() const` | In registration order |
| `bool GetFieldValue(const entt::registry& reg, entt::entity e, const std::string& compName, const std::string& fieldName, PropertyValue& out) const` | False if anything is missing |
| `bool SetFieldValue(entt::registry& reg, entt::entity e, const std::string& compName, const std::string& fieldName, const PropertyValue& value) const` | Refuses read-only fields and marks a `Transform` dirty. A value of the wrong type is ignored but still returns true |
| `ReflectedComponentMap CaptureEntity(const entt::registry& reg, entt::entity e, bool onlyDynamic = false) const` | Reads every reflected component. `onlyDynamic` skips built-ins |
| `void ApplyEntity(entt::registry& reg, entt::entity e, const ReflectedComponentMap& data, bool onlyDynamic = false) const` | Writes them back. Removes removable components that `data` does not have |
| `static ReflectedComponentMap DiffComponents(const ReflectedComponentMap& base, const ReflectedComponentMap& instance)` | Fields that differ. Does not record removed components |
| `void ApplyOverrides(entt::registry& reg, entt::entity e, const ReflectedComponentMap& overrides) const` | Writes only what is listed |
| `static bool MapsEqual(const ReflectedComponentMap& a, const ReflectedComponentMap& b)` | Compares two captures |

### ComponentBuilder

| Member | What it does |
|---|---|
| `ComponentBuilder<T>(std::string name, std::string displayName, std::string category = "General", bool removable = true, bool builtinHandled = false)` | Leave `builtinHandled` false for your own types |
| `ComponentBuilder& Field(std::string name, std::string displayName, MemberT T::* member, FieldType type, float minVal = 0.0f, float maxVal = 0.0f, float step = 0.1f, bool readOnly = false)` | Adds a field. The range is only used by the Inspector |
| `ComponentBuilder& EnumField(std::string name, std::string displayName, EnumT T::* member, std::vector<std::pair<std::string, int>> options)` | Adds an enum with labels |
| `void Register()` | Registers it. The builder is empty afterwards |
| `ComponentMeta Build()` | Returns it without registering |

```cpp
struct Spin { float degreesPerSecond = 90.f; };

MyCoreEngine::ComponentBuilder<Spin>("Spin", "Spin", "Gameplay")
    .Field("degreesPerSecond", "Degrees / s", &Spin::degreesPerSecond,
           MyCoreEngine::FieldType::Float, -720.f, 720.f, 1.f)
    .Register();
```

### Metadata

| `ComponentMeta` field | Default | Meaning |
|---|---|---|
| `name` | | Key in files and scripts |
| `displayName` | | Inspector heading |
| `category` | `"General"` | Menu group |
| `removable` | true | The Inspector may remove it |
| `isTag` | false | The type is empty, so there is no data pointer |
| `builtinHandled` | false | The Inspector, undo and serializer have their own code for it |
| `fields` | | List of `FieldMeta` |
| `has` | | Tests an entity |
| `get` | | Data pointer, or null |
| `getConst` | | Read-only data pointer |
| `emplaceDefault` | | Adds the component |
| `remove` | | Removes it |

| Function | What it does |
|---|---|
| `const FieldMeta* FindField(const std::string& fieldName) const` | Null if unknown |

| `FieldMeta` field | Default | Meaning |
|---|---|---|
| `name` | | Key in files and scripts |
| `displayName` | | Label |
| `type` | `Float` | A `FieldType` |
| `minVal` | 0 | Inspector range |
| `maxVal` | 0 | Inspector range |
| `step` | 0.1 | Drag speed |
| `readOnly` | false | `SetFieldValue` refuses it |
| `serializable` | true | Saved to files |
| `enumOptions` | empty | Label and value pairs |
| `getter` | | Reads from a component pointer |
| `setter` | | Writes to a component pointer |

| `FieldType` value | Stored as |
|---|---|
| `Bool` | bool |
| `Int` | int |
| `Float` | float |
| `Vec2` | `glm::vec2` |
| `Vec3` | `glm::vec3` |
| `Vec4` | `glm::vec4` |
| `Color3` | `glm::vec3` |
| `Color4` | `glm::vec4` |
| `String` | string |
| `Enum` | int |
| `AssetPath` | string |

| Alias or function | What it is |
|---|---|
| `PropertyValue` | Variant of the stored types above |
| `ReflectedFieldMap` | Field name to value |
| `ReflectedComponentMap` | Component name to field map |
| `bool PropertyValuesEqual(const PropertyValue& a, const PropertyValue& b)` | Compares with a tolerance of 0.000001 for floats |

## SceneSerializer

Reads and writes scene files. Loading a scene with models needs the renderer's context.

**Header:** `Engine/src/core/SceneSerializer.h`

| Member | What it does |
|---|---|
| `SceneSerializer(Scene& scene, AssetManager& assets)` | Keeps references. Cheap to create |
| `bool Save(const std::string& path) const` | Overwrites the file in place |
| `bool Load(const std::string& path, SceneLoadReport* report = nullptr)` | Validates first, then replaces the scene. False leaves the scene untouched if validation failed |
| `static bool Validate(const std::string& path, AssetManager& assets, std::string* whyNot = nullptr)` | Dry run only |
| `static bool CollectModelPaths(const std::string& path, AssetManager& assets, std::vector<std::string>& out)` | Lists the models a load would ask for |
| `kVersion` | 1. Newer files are refused |

| `SceneLoadReport` member | Meaning |
|---|---|
| `entitiesCreated` | Entities made |
| `modelsRequested` | Models the file named |
| `failedModels` | Paths that did not load |
| `rejectedModels` | Paths outside the project |
| `bool complete() const` | True if both lists are empty |

`Load` does not rebuild physics, scripts or audio. Use `SceneLoader` for that.

## SceneLoader

Replaces the running scene at a safe point in the frame and tells observers.

**Header:** `Engine/src/core/SceneLoader.h`

| Member | What it does |
|---|---|
| `SceneLoader(Scene& scene, AssetManager& assets)` | Keeps references. The host owns the loader |
| `bool RequestSwap(std::string path, SceneSwapOrigin origin = SceneSwapOrigin::Game)` | Validates now, loads later. Replaces an earlier request |
| `bool RequestSwapAsync(std::string path, SceneSwapOrigin origin = SceneSwapOrigin::Game)` | Loads models first. Needs a job system, or it acts like `RequestSwap` |
| `void SetJobSystem(JobSystem* jobs)` | Enables the async form. Not owned |
| `bool DrainPendingSwap()` | Does the swap. True if teardown and load ran, even if the load failed. The loop calls it |
| `void CancelPendingSwap()` | Drops the request |
| `bool swapPending() const` | A request is waiting |
| `bool swapPrewarming() const` | Models are still loading |
| `std::size_t prewarmDone() const` | Models settled, failures included |
| `std::size_t prewarmTotal() const` | Models asked for |
| `const std::string& pendingPath() const` | Empty if none |
| `const SceneSwapResult& lastResult() const` | The most recent result, whatever its status |
| `void SetOnSwapComplete(OnSwapFn fn)` | Called with every result |
| `ObserverHandle AddObserver(ISceneSwapObserver* obs)` | Not owned. Must outlive the loader or be removed |
| `ObserverHandle AddObserver(std::function<void(Scene&)> willUnload, std::function<void(Scene&)> didLoad = {})` | Two callbacks. Cannot refuse a swap |
| `void RemoveObserver(ObserverHandle h)` | Removes either kind |
| `std::size_t observerCount() const` | Number registered |

| `ISceneSwapObserver` member | What it does |
|---|---|
| `bool AllowSceneSwap(const SceneSwapContext&, std::string& reason)` | Return false to refuse. Nothing has been torn down yet |
| `void OnSceneWillUnload(Scene&, const SceneSwapContext&)` | Old entities are still alive |
| `void OnSceneDidLoad(Scene&, const SceneSwapContext&)` | Transforms are current. Also runs after a failed load |

| Type | Values or fields |
|---|---|
| `SceneSwapOrigin` | `Host`: the tool asked. `Game`: content asked |
| `SceneSwapContext` | `path`, `origin` |
| `SceneSwapResult` | `status`, `path`, `message`, `report`, and `ok()` |

| `SceneSwapStatus` value | Meaning |
|---|---|
| `Ok` | Loaded |
| `Refused` | An observer said no |
| `Invalid` | The file failed validation at request time |
| `LoadFailed` | It failed after teardown |
| `Superseded` | A newer request replaced it |

```cpp
loader.AddObserver(
    [&](MyCoreEngine::Scene&) { enemies.clear(); },
    [&](MyCoreEngine::Scene& s) { FindEnemies(s, enemies); });  // your function
app.LoadScene("Exported/level2.json");
```

## Prefabs

Entity trees in their own files. `Instantiate` with models needs the renderer's context.

**Header:** `Engine/src/core/Prefab.h`

| `PrefabSystem` member | What it does |
|---|---|
| `static void RegisterPrefabComponent()` | Registers `PrefabInstance` for reflection. Call it at startup if scenes contain instances. `CaptureFromEntity`, `Load` and `Instantiate` call it for you |
| `static PrefabAsset CaptureFromEntity(const entt::registry& reg, entt::entity root)` | Copies reflected data, model paths, `ScriptComponent` property maps, and `AnimatorComponent` graphs of a tree |
| `static bool Save(const PrefabAsset& prefab, const std::string& path)` | Writes JSON. Creates missing folders |
| `static bool Load(const std::string& path, PrefabAsset& out, std::string* err = nullptr)` | Reads JSON from disk or mounted `VirtualFileSystem::Global()`. The path is not sandboxed |
| `static entt::entity Instantiate(Scene& scene, AssetManager* assets, const std::string& prefabPath, const glm::vec3* worldPos = nullptr, const ReflectedComponentMap* rootOverrides = nullptr, int maxDepth = 8)` | Spawns the tree, restores script values and animator graphs, generates `AABB` bounds for loaded models, and returns its root (or `entt::null`) |
| `static ReflectedComponentMap ComputeNodeOverrides(const entt::registry& reg, entt::entity instanceEntity, const PrefabAsset& prefab)` | Fields that differ from the file |
| `static bool RevertNode(entt::registry& reg, AssetManager* assets, entt::entity instanceEntity, const PrefabAsset& prefab, bool preserveRootPosition = true)` | Puts one entity back to the file's reflected values, script values, animator graph, and model `AABB` |
| `static bool ApplyToPrefab(const entt::registry& reg, entt::entity instanceRoot, const std::string& prefabPath)` | Captures the instance over the file |
| `static std::string SuggestPrefabPath(const entt::registry& reg, entt::entity root, const std::string& targetDir = "Exported/Prefabs")` | Returns a sanitized, collision-free `<targetDir>/<EntityName>.prefab` path |
| `static bool SaveAsPrefab(entt::registry& reg, entt::entity root, const std::string& path, bool linkInstance = true)` | Captures `root` (and its subtree), saves to `path`, and optionally links `PrefabInstance` on `root` and its non-nested descendants |

| `PrefabInstance` field | Default | Meaning |
|---|---|---|
| `prefabPath` | | File it came from |
| `nodeId` | `"root"` | Which node |
| `isRoot` | true | Top of the instance |

| `PrefabAsset` member | Meaning |
|---|---|
| `version` | File version. `kVersion` is 1. A newer number is not refused |
| `name` | Display name |
| `nodes` | Parents come before children |
| `const PrefabNode* FindNode(const std::string& nodeId) const` | Null if unknown |

| `PrefabNode` field | Default | Meaning |
|---|---|---|
| `nodeId` | | Path inside the tree |
| `parentIndex` | -1 | Index into `nodes` |
| `hasModelComponent` | false | |
| `modelPath` | | Model file |
| `nestedPrefabPath` | | Set if the node is another prefab |
| `components` | | Reflected values, or overrides for a nested prefab |
| `hasScriptProps` | false | True when `scriptProps` carries authored `[SerializeField]` maps (or nested overrides) |
| `scriptProps` | empty | Preserved `floatProps`, `boolProps`, `intProps`, `vec3Props`, `colorProps`, `stringProps` |
| `hasAnimatorGraph` | false | True when `animatorGraph` carries authored states, transitions, or parameters (or nested overrides) |
| `animatorGraph` | empty | Preserved `states`, `transitions`, `floatParams`, and `boolParams` |

Loaded models receive `AABB` bounds automatically during `Instantiate` and `RevertNode`, so both the OpenGL and Vulkan renderers draw them immediately.

## Subsystem runtime

A priority-ordered subsystem host. **The editor and the player do not use it.** Only its unit test does.

### IWorldSubsystem

**Header:** `Engine/src/core/WorldSubsystem.h`

| Member | When it runs |
|---|---|
| `const char* Name() const` | Pure virtual |
| `int Priority() const` | Lower runs first. Default `kDefault` |
| `void OnSceneLoad(Scene&)` | After a load |
| `void OnSceneUnload(Scene&)` | Before an unload, in reverse order |
| `void OnPlayStart(Scene&)` | Play begins, or a scene loads during play |
| `void OnPlayStop(Scene&)` | Play ends, in reverse order |
| `void OnFixedUpdate(Scene&, float fixedDt)` | Each fixed step while playing |
| `void OnUpdate(Scene&, float dt)` | Each frame while playing |

| `SubsystemPriority` constant | Value |
|---|---|
| `kPhysics` | 100 |
| `kScripting` | 200 |
| `kAudio` | 300 |
| `kUI` | 400 |
| `kDefault` | 500 |

### SceneRuntime

**Header:** `Engine/src/core/SceneRuntime.h`

| Member | What it does |
|---|---|
| `void AddSubsystem(std::unique_ptr<IWorldSubsystem> sys)` | Takes ownership and inserts by priority |
| `IWorldSubsystem* Find(const char* name) const` | Null if unknown |
| `std::size_t Count() const` | Number of subsystems |
| `void NotifySceneLoad(Scene& scene)` | Load hooks, then start hooks if playing |
| `void NotifySceneUnload(Scene& scene)` | Stop hooks if playing, then unload hooks |
| `void StartPlay(Scene& scene)` | Does nothing if already playing |
| `void StopPlay(Scene& scene)` | Does nothing if not playing |
| `bool IsPlaying() const` | Current state |
| `void FixedUpdate(Scene& scene, float fixedDt)` | Only while playing |
| `void Update(Scene& scene, float dt)` | Only while playing |
| `void AttachToApplication(Application& app, Scene& scene)` | Adds hooks and an observer. There is no detach, so the runtime must outlive the application's loop |
| `static std::unique_ptr<IWorldSubsystem> MakePhysicsAdapter(PhysicsWorld& world)` | Wraps a physics world |
| `static std::unique_ptr<IWorldSubsystem> MakeScriptAdapter(ScriptWorld& world)` | Wraps a script world |
| `static std::unique_ptr<IWorldSubsystem> MakeAudioAdapter(AudioWorld& world, std::function<const ::Camera&()> listenerCamFn)` | Wraps an audio world |
| `static std::unique_ptr<IWorldSubsystem> MakeUIAdapter(UIWorld& world)` | Only clears the UI on unload |
