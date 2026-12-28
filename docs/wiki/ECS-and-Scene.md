# ECS and scenes

Verified: 2026-12-21 @ 5a3a55d

A scene is an [EnTT](https://github.com/skypjack/entt) registry plus scene-wide render settings. This page covers the components, the transform hierarchy, reflection, saving and loading, scene swaps, prefabs, and which lifecycle classes the hosts really use.

For how-to material and full field notes, read [Entities and components](../manual/entities-and-components.md). For signatures, read [API: scene and ECS](API-Scene.md).

## The pieces

Data sits in the registry. Everything else reads or writes it.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    File["Scene file, JSON"] <--> Ser["SceneSerializer"]
    Pre["Prefab file, JSON"] <--> PS["PrefabSystem"]
    Ser <--> Reg["Scene::registry"]
    PS <--> Reg
    Loader["SceneLoader"] --> Ser
    Loader --> Obs["Swap observers"]
    CR["ComponentRegistry"] --> Ser
    CR --> PS
    CR --> Insp["Editor Inspector and undo"]
    CR --> Script["Script host"]
    Reg --> Phys["PhysicsWorld"]
    Reg --> SW["ScriptWorld"]
    Reg --> Aud["AudioWorld"]
    Reg --> Ren["Renderers"]
    Obs --> Phys
    Obs --> SW
    Obs --> Aud
```

## Where the code is

| File | What it holds |
|---|---|
| `Engine/src/core/Scene.h`, `Engine/src/core/Scene.cpp` | `Scene`, its settings, transforms, culling and draws |
| `Engine/src/core/Components.h` | Core components and bounding volumes |
| `Engine/src/core/Entity.h` | The small entity wrapper |
| `Engine/src/core/Reflection.h`, `Engine/src/core/Reflection.cpp` | `ComponentRegistry` and `ComponentBuilder` |
| `Engine/src/core/SceneSerializer.cpp` | The scene file format |
| `Engine/src/core/SceneLoader.cpp` | Deferred scene swaps |
| `Engine/src/core/Prefab.cpp` | `PrefabSystem` |
| `Engine/src/core/SceneRuntime.cpp`, `Engine/src/core/WorldSubsystem.h` | A subsystem host that neither the editor nor the player uses |

## Entities and components

`Scene::createEntity()` returns an entity with no components at all. You add what you need. There is no base class and no required component.

```cpp
MyCoreEngine::Entity e = scene.createEntity();
e.addComponent<Name>(Name{ "Lamp" });
Transform t;
t.position = { 0.f, 3.f, 0.f };
e.addComponent<Transform>(t);
e.addComponent<LightComponent>();
```

The core component types are in the global namespace, not in `MyCoreEngine`.

This table lists every component type the engine defines. "Reflected" means `ComponentRegistry` knows it. "Saved" means a scene file keeps it.

| Component | Purpose | Reflected | Saved |
|---|---|---|---|
| `Name` | Display name. Absent means unnamed | Yes | Yes |
| `Transform` | Local position, rotation, scale and the world matrix | Yes | Yes |
| `Parent` | Link to one parent | No | Yes, as an array index |
| `ModelComponent` | Shared pointer to a `Model`. Null is allowed | No | Yes, as a path |
| `MaterialOverrides` | Per-slot replacement materials | No | Yes |
| `AABB` | Model-space bounds for culling | No | No, rebuilt on load |
| `SkinnedPose` | This frame's joint matrices | No | No, derived |
| `NoShadow` | Tag: do not cast shadows | Yes | Yes |
| `CameraComponent` | Lens, priority, projection | Yes | Yes |
| `LightComponent` | Point or spot light | Yes | Yes |
| `AnimatorComponent` | Animation state machine | Yes, top-level fields only | Yes |
| `ScriptComponent` | Script path, enabled flag, property values | Yes, path and enabled only | Yes |
| `RigidBody` and four colliders | Physics description | Yes | Yes |
| `AudioSourceComponent`, `AudioListenerComponent` | Sound | Yes | Yes |
| `UIDocumentComponent` | In-game UI document | Yes, without scale fields | Yes |
| `PrefabInstance` | Link back to a prefab file | After the first `PrefabSystem` call | Yes, once reflected |

### What an entity needs to be seen

The two render paths ask for different things.

| Path | Needs |
|---|---|
| OpenGL (`Scene::RenderScene` and the shadow passes) | `ModelComponent`, `Transform` and `AABB` |
| Vulkan ray tracing | `ModelComponent` and `Transform` |

An entity without `AABB` is therefore visible in one renderer and missing in the other. The serializer and the editor add it for you. Your own code must add `generateAABB(*model)`.

## The transform hierarchy

`position`, `rotation` and `scale` are local when the entity has a valid parent with a `Transform`. `modelMatrix` is always the world matrix.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["UpdateTransforms"] --> B["Build a child list from<br/>every Parent link"]
    B --> C["Start at the roots"]
    C --> D{"dirty, or an<br/>ancestor changed?"}
    D -- yes --> E["world = parent world x local"]
    D -- no --> F["Keep the cached matrix"]
    E --> G["Visit children"]
    F --> G
    G --> D
    E --> H["Record moved shadow casters"]
```

- Rotation is Euler degrees applied Y, then X, then Z. Use `DecomposeTRS` to go from a matrix back to those angles.
- Set `dirty = true` after writing a `Transform`. Without it nothing moves.
- Use `SetParentKeepWorld` to reparent without a visible jump. It also refuses cycles.
- A `Parent` that points at a destroyed entity is treated as no parent.
- Entities inside a cycle are unreachable from any root, so they freeze.

## Reflection

`ComponentRegistry` describes components by name so that generic code can read and write them. Each entry holds fields with getters and setters, plus functions to test for, add and remove the component.

```mermaid
classDiagram
    class ComponentRegistry {
        +Register(meta)
        +Find(name)
        +GetFieldValue()
        +SetFieldValue()
        +CaptureEntity()
        +ApplyEntity()
    }
    class ComponentMeta {
        +name
        +category
        +removable
        +builtinHandled
        +fields
    }
    class FieldMeta {
        +name
        +type
        +minVal
        +maxVal
        +getter
        +setter
    }
    class ComponentBuilder~T~ {
        +Field()
        +EnumField()
        +Register()
    }
    ComponentRegistry "1" o-- "*" ComponentMeta
    ComponentMeta "1" o-- "*" FieldMeta
    ComponentBuilder~T~ ..> ComponentMeta : builds
```

Registering your own component gives it an Inspector section, undo, an entry in the Add Component menu, scene saving, prefab support and script access:

```cpp
struct Health { float current = 100.f; float max = 100.f; };

MyCoreEngine::ComponentBuilder<Health>("Health", "Health", "Gameplay")
    .Field("current", "Current", &Health::current, MyCoreEngine::FieldType::Float, 0.f, 1000.f)
    .Field("max", "Maximum", &Health::max, MyCoreEngine::FieldType::Float, 1.f, 1000.f)
    .Register();
```

Register before the first scene loads. A scene file that names an unknown component loads without it, and the next save loses the data.

**Built-in components are described twice.** The 15 built-in entries carry `builtinHandled = true`. That flag tells the Inspector, undo and the serializer to skip them, because those three still have hand-written code for each one. For built-ins, reflection serves prefabs and scripts. Adding a field to a built-in component means editing `Reflection.cpp`, the serializer, the Inspector and undo.

Limits worth knowing:

- `minVal` and `maxVal` only bound the Inspector widget. `SetFieldValue` does not clamp.
- `SetFieldValue` returns true even when the value has the wrong type and nothing was written.
- Pointers returned by `Find` and `All` are invalid after `Register` or `Unregister`.
- The registry has no locking. Use it from the main thread.

## Saving and loading

`SceneSerializer::Load` reads the file twice. The first pass runs against a throwaway scene, so a broken file is refused before your open scene is touched.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Load(path)"] --> B["Parse JSON and check version"]
    B --> C["Dry run into a scratch scene"]
    C --> D{"Did it succeed?"}
    D -- no --> E["Return false,<br/>scene untouched"]
    D -- yes --> F["Scene::ResetToDefaults"]
    F --> G["Read settings"]
    G --> H["Create entities, request<br/>models, rebuild AABB"]
    H --> I["Second pass: connect<br/>parents, skip cycles"]
    I --> J["Return true, report lists<br/>models that failed"]
```

A missing model does not fail the load. Pass a `SceneLoadReport` to find out: `complete()` is false when a model could not be loaded or its path was rejected.

One JSON key holds one component. Components without hand-written code go into a `reflected` object, keyed by component name. The full key table is in [the manual](../manual/entities-and-components.md#serialization).

Paths from a scene file pass through [the path sandbox](Core-Services.md) before anything is opened.

`Save` writes straight to the target path. It does not write a temporary file and rename it, so a crash during the write can damage the file.

## Swapping scenes at run time

`SceneLoader` queues a request and performs it at a safe point in the frame. [Frame lifecycle](Frame-Lifecycle.md) shows where. A request moves through these states:

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Idle
    Idle --> Pending: RequestSwap accepted
    Idle --> Prewarming: RequestSwapAsync<br/>with a job system
    Idle --> Idle: file invalid
    Prewarming --> Pending: models settled, or a<br/>newer RequestSwap
    Prewarming --> Prewarming: a newer RequestSwapAsync
    Pending --> Pending: a newer RequestSwap
    Pending --> Prewarming: a newer RequestSwapAsync
    Prewarming --> Idle: cancelled
    Pending --> Idle: cancelled
    Pending --> Idle: refused by an observer
    Pending --> Swapping: drained
    Swapping --> Idle: loaded or load failed
```

- `RequestSwap` loads everything inside one frame. `RequestSwapAsync` starts loading models first and keeps the old scene running until all of them have settled. A model that fails counts as settled.
- Without a job system, `RequestSwapAsync` behaves like `RequestSwap`.
- Observers run in the order they were added, both on the way out and on the way in. Teardown is not reversed.
- `OnSceneDidLoad` runs even if the load failed. Check `lastResult()` to tell.
- A new request replaces the old one only if its file validates. A bad path leaves the waiting swap alone.
- Asking for a swap from inside an observer queues it for the next drain.

`InstallPhysics`, `InstallScripting` and `InstallAudio` each add an observer. It clears that subsystem on unload, and rebuilds it on load if gameplay is enabled. That is why a host does not need to do either by hand.

The editor adds an observer that refuses swaps with origin `Game` while the game is not playing.

## Who drives the subsystems

`SceneRuntime` and `IWorldSubsystem` define a priority-ordered subsystem host with adapters for physics, scripting, audio and UI. **Neither the editor nor the player creates one.** Only `tests/test_scene_runtime.cpp` uses it. Both hosts use the install helpers and `Application` hooks.

| Job | What the hosts use | What `SceneRuntime` offers |
|---|---|---|
| Fixed tick | `Application::AddFixedUpdate` in install order | `FixedUpdate` in priority order |
| Scene change | `SceneLoader` observers | `NotifySceneLoad`, `NotifySceneUnload` |
| Play and Stop | `startPlay_` and `stopPlay_` in the editor | `StartPlay`, `StopPlay` |
| Teardown order | Same as install order | Reverse priority order |

If you add a subsystem today, follow the install-helper pattern. `Engine/src/physics/PhysicsInstall.h` is the shortest example.

## Prefabs

A prefab is an entity tree saved to its own JSON file. `PrefabSystem` can capture, save, load, instantiate, compare, revert and apply. In the Editor, create a `.prefab` by dragging any entity from **Scene Hierarchy** into **Assets** (onto the folder tree, a subfolder, or the contents pane), clicking **Save Prefab** / **Save as Prefab**, choosing **Edit > Create Prefab from Selected**, or pressing `Ctrl+Shift+P`; instantiate a `.prefab` by dragging it from **Assets** into the **Scene View** or double-clicking it, and use the Inspector's **Prefab** bar (`Apply`, `Revert`, `Save New Prefab`) on linked instances. At runtime, scripts call `World.InstantiatePrefab`.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    E["Entity tree"] -- CaptureFromEntity --> A["PrefabAsset"]
    A -- Save --> F["Prefab file"]
    F -- Load --> A
    F -- Instantiate --> N["New entities, each<br/>with PrefabInstance"]
    N -- ComputeNodeOverrides --> O["Changed fields only"]
    F -- RevertNode --> N
    N -- ApplyToPrefab --> F
```

```cpp
using MyCoreEngine::PrefabSystem;
auto asset = PrefabSystem::CaptureFromEntity(scene.registry, crate);
PrefabSystem::Save(asset, "Exported/Prefabs/crate.prefab");

const glm::vec3 where{ 0.f, 5.f, 0.f };
entt::entity copy = PrefabSystem::Instantiate(
    scene, &assets, "Exported/Prefabs/crate.prefab", &where);
```

Each node has an id built from its place in the tree. A node that is itself an instance of another prefab is stored as a reference plus the fields that differ on its root. A prefab that contains itself, or nesting deeper than 8 levels, makes `Instantiate` fail and return `entt::null`.

What prefabs keep and what they do not do yet:

- **Instances keep `AABB` bounds, Animator graphs, and script values.** `Instantiate` and `RevertNode` generate `AABB` bounds for every loaded `ModelComponent` (so OpenGL draws them without extra setup), preserve all six `ScriptComponent` property maps and full `AnimatorComponent` state/blend-tree/transition graphs + parameters (including sparse diffs on nested prefabs), and fall back to `VirtualFileSystem::Global()` when loading from `game.pak`.
- **Other non-reflected component payloads** — UI scale settings and per-entity material overrides — are still not captured by `PrefabSystem`.
- **Nothing starts on spawned entities.** `PhysicsWorld` and `ScriptWorld` discover entities in `Build`. An entity spawned later has no body and no running script until the next build.
- **Paths are not sandboxed** on this route, unlike scene files.
- **`PrefabInstance` is registered automatically by the Editor** (`EditorApplication::Initialize()`) and on the first `PrefabSystem` call; headless tools loading scenes with instances should still call `PrefabSystem::RegisterPrefabComponent()` first.
- Removing a component from a nested instance is not recorded as an override.

## Limits and gotchas

- A load clears the registry, so every entity handle you kept is invalid.
- Scene files have no stable entity ids. `parent` is an index into the `entities` array.
- `SkinnedPose` has two writers: `AnimatorSystem` and the fighter's presentation. Do not give one entity both.
- `Scene::UpdateTransforms` rebuilds the child lists on every call. Call it once per frame, not per entity.
- `Sphere::isOnFrustum` with a transform halves the scaled radius, so it can cull something still on screen. The renderer uses `AABB`, not `Sphere`.
- Components with the reflected `isTag` flag have no data pointer. `ComponentMeta::get` returns null for them.

## Changing this system

| Change | Files | Tests |
|---|---|---|
| Add a built-in component | Its header, `Reflection.cpp`, `SceneSerializer.cpp`, the Inspector, undo | `tests/test_scene_serializer.cpp`, `tests/test_reflection.cpp`, `tests/test_undo_history.cpp` |
| Add a title component | `ComponentBuilder` in your code | A round trip like the one in `tests/test_reflection.cpp` |
| Change the hierarchy | `Scene.cpp` | `tests/test_hierarchy.cpp` |
| Change swapping | `SceneLoader.cpp` | `tests/test_scene_loader.cpp` |
| Change prefabs | `Prefab.cpp` | `tests/test_prefab.cpp` |

Invariants to keep:

- A missing key means the component is absent, and a missing field means its default. Old scenes must still load.
- Never store a derived value or a native handle in a component. Undo and Stop restore components wholesale.
- Creation order is preserved across save and load, because camera ties are broken by entity index.

## Related pages

- [Frame lifecycle](Frame-Lifecycle.md)
- [Animation](Animation.md)
- [Physics and audio](Physics-and-Audio.md)
- [Scripting overview](Scripting-Overview.md)
- [API: scene and ECS](API-Scene.md)
