# Animation

Verified: 2026-12-21 @ 5a3a55d

The animation system turns a glTF skeleton and its clips into one array of matrices per entity per frame, the skinning palette. Two independent front ends produce that palette. The **frame-indexed sampler** answers "what is the pose at integer frame *k*?" and is what the rollback fighter uses. The **Animator** is a state machine with crossfades and 1D blend trees, driven by seconds and parameters, and is what an ordinary 3D game uses. Both write the same `SkinnedPose` component, and both renderers read only that.

![The platformer demo under OpenGL: a skinned hero and a skinned patrolling enemy](images/platformer-opengl.jpg)

The default scene, `Editor/src/Exported/scene.json`, has two animated characters: the hero (8 joints, 4 clips) and the enemy (7 joints, 3 clips). They are the examples on this page.

## The whole system

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    file[".gltf / .glb"] --> decode["Model::Decode()<br/>worker thread"]
    decode --> skel["Skeleton"]
    decode --> clips["ClipSet<br/>60 Hz integer frames"]
    decode --> skin["SkinData<br/>4 joints per vertex"]

    subgraph frontends["Two ways to choose a pose"]
        fsm["AnimatorSystem<br/>seconds, states, blends"]
        sampler["SamplePalette()<br/>integer frame"]
    end
    skel --> fsm
    clips --> fsm
    skel --> sampler
    clips --> sampler
    script["C# script"] -- "parameters, triggers" --> fsm
    sim["Fighter GameState"] -- "clip and frame" --> sampler

    fsm --> pose["SkinnedPose<br/>palette + valid"]
    sampler --> pose
    pose --> gl["OpenGL<br/>uBones, vertex shader"]
    pose --> vk["Vulkan RT<br/>CPU skinning, BLAS rebuild"]
    skin --> gl
    skin --> vk
```

## Where the code is

| File | Role |
| --- | --- |
| `Engine/src/anim/Skeleton.h` | Joints, inverse bind matrices, per-vertex weights |
| `Engine/src/anim/ClipSet.h` | Clips: `frames * joints` local matrices |
| `Engine/src/anim/ClipSampler.cpp` | The integer-frame sampler |
| `Engine/src/anim/AnimationStateMachine.cpp` | Animator component, blending, transitions, system tick |
| `Engine/src/core/Model.cpp` | `buildSkeleton`, `buildClips`, `computePoseBounds`: the import half |
| `Engine/src/core/Components.h` | `SkinnedPose` |
| `Engine/src/core/Application.cpp` | Calls `AnimatorSystem::UpdateRegistry` once per frame |
| `Engine/src/render/SkinPalette.h` | The OpenGL uniform buffer that carries a palette |
| `Engine/src/rhi/VulkanRayTracingRenderer.cpp` | CPU skinning and acceleration structures |
| `Engine/src/script/ScriptWorld.cpp` | What a script's animation calls do |
| `Editor/src/panels/InspectorPanel.cpp` | The Animator section of the Inspector |

Signatures are in the [Animation API](API-Animation.md).

## The data: skeleton, clip, skin

```mermaid
classDiagram
    class Skeleton {
        joints : Joint[]
        Find(name) int
    }
    class Joint {
        name
        parent : int
        localBind : mat4
        inverseBind : mat4
    }
    class ClipSet {
        clips : Clip[]
        Find(name) Clip
    }
    class Clip {
        name
        frames : uint32
        joints : uint32
        local : mat4[]
    }
    class SkinData {
        joints : ivec4[]
        weights : vec4[]
    }
    class SkinnedPose {
        palette : mat4[]
        valid : bool
    }
    Skeleton "1" *-- "0..128" Joint
    ClipSet "1" *-- "many" Clip
    Clip ..> Skeleton : one matrix per joint per frame
    SkinData ..> Skeleton : indexes joints
    SkinnedPose ..> Skeleton : one matrix per joint
```

**Joints are ordered parent-first.** World matrices are then one forward pass over the array: `world[j] = world[parent] * local[j]`. A skinning palette entry is `world[j] * inverseBind[j]`.

**One skeleton per model.** Decode builds it from the glTF node tree, not from a mesh's bone list, so two meshes sharing a skin agree about joint indices. A rig over 128 joints (`kMaxSkeletonJoints`) is refused at import; the OpenGL palette is a fixed uniform block of that size.

**A clip is frames, not time.** There is no duration and there are no key times. Sample *k* is key *k*.

### The import rule that surprises people

Decode does not resample. Each joint channel must be either constant (one key) or keyed on every frame at exactly 60 Hz, starting at 0.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    ch["A joint's<br/>translation,<br/>rotation<br/>or scale channel"] --> one{"One key?"}
    one -- yes --> constant["Constant for the whole clip"]
    one -- no --> count{"Key count equals<br/>the clip's frame count N?"}
    count -- no --> refuse["Import refused"]
    count -- yes --> grid{"Key i within 0.001 frame<br/>of i / 60 s?"}
    grid -- no --> refuse
    grid -- yes --> ok["Frame i = key i"]
    refuse --> empty["The WHOLE model loads empty,<br/>reason in importError"]
```

So an animated glTF from the internet, authored at 30 fps or exported with key reduction, does not load at all: not even as a static mesh. Re-export it at 60 fps with sampling on and key optimisation off ([art pipeline](../manual/art-pipeline.md)). `AssetCooker validate` prints the clip, joint and key that failed.

`scripts/generate_platformer_assets.py` writes the two demo characters with the Python standard library alone and is a working example of a conforming file.

## Who writes a pose

Every writer replaces `SkinnedPose`; nothing merges two of them.

| Writer | When | For which entities |
| --- | --- | --- |
| `AnimatorSystem::UpdateRegistry` | Every frame of `Application::RunLoop` | Entities with a skinned `ModelComponent` and an enabled `AnimatorComponent` |
| `FightScene::Apply` in `Games/UntitledFighter/Modes/src/FightScene.cpp` | Every presented frame of a match | The two fighters, which have no Animator |
| Title preview in `Editor/src/EditorTitlePreview.cpp` | While a title panel shows actors in the editor viewport | Preview actors |
| Inspector, **Apply pose** | On click | The selected entity, as a debugging aid |

The fighter does not use the Animator on purpose. Its pose must be a pure function of simulation state so that a rollback rewinds the picture too. `SamplePalette` takes an integer frame, and overloads for floating-point frames are deleted, so `seconds * 60` does not compile. See [Fighter modes and presentation](Fighter-Modes-and-Presentation.md).

`SkinnedPose` is derived data. The scene serializer never saves it.

## One frame of the Animator

```mermaid
sequenceDiagram
    participant App as Application::RunLoop
    participant Game as Physics and scripts
    participant Anim as AnimatorSystem
    participant Reg as entt registry
    participant R as Renderer
    App->>Game: fixed ticks, then update(gameDt)
    Game->>Reg: SetAnimFloat, SetAnimTrigger, PlayAnimation
    App->>App: scene.UpdateTransforms()
    App->>Anim: UpdateRegistry(registry, dt, isPlayMode)
    loop each skinned entity with an enabled Animator
        Anim->>Anim: advance time, pick transition, blend
        Anim->>Reg: write SkinnedPose
    end
    App->>R: render
    R->>Reg: read SkinnedPose
```

Scripts run first, so a parameter set in `OnUpdate` affects the same frame's pose.

- In play mode `dt` is the scaled game delta. Pausing passes 0: the pose holds, but transitions are still evaluated.
- In edit mode `dt` is the real frame delta, and only entities with `previewInEditMode` (default on) advance.
- The tick is once per rendered frame, not per fixed step. It is not deterministic across machines. Do not drive gameplay from it.

### Inside `UpdateEntity`

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    start(["UpdateEntity"]) --> init{"Initialised?"}
    init -- no --> pick["Enter defaultState,<br/>else the first state,<br/>else a new state for<br/>the first clip"]
    init -- yes --> adv
    pick --> adv["Advance stateTime by<br/>dt * globalSpeed *<br/>state.speed"]
    adv --> fade["If crossfading:<br/>advance the old state<br/>and blendElapsed,<br/>finish at blendDuration"]
    fade --> scan["Scan transitions<br/>in list order"]
    scan --> hit{"First match?"}
    hit -- yes --> fire["Consume its triggers<br/>Play(toState, crossfade)"]
    hit -- no --> eval
    fire --> eval["Evaluate the<br/>current state's<br/>pose"]
    eval --> isblend{"Crossfading?"}
    isblend -- yes --> mix["Evaluate the old state too<br/>blend by elapsed / duration"]
    isblend -- no --> pal
    mix --> pal["ComposeSkinPalette<br/>write SkinnedPose"]
```

At most one transition fires per update, and list order is priority order.

## States and transitions

A **state** plays one clip, or a blend tree when it has `blendNodes`. A **transition** names a source state (`"*"` means any state), a target, a crossfade length and conditions. It fires when all of these hold:

1. The target exists and is not the current state.
2. The source is the current state or `"*"`.
3. If `hasExitTime`, the state's elapsed time divided by its duration has reached `exitTime`.
4. Every condition is true. A transition with no conditions and no exit time never fires.

| Condition | True when |
| --- | --- |
| `FloatGreater` | parameter `>` threshold (a missing parameter reads 0) |
| `FloatLess` | parameter `<` threshold |
| `BoolTrue`, `BoolFalse` | the bool has that value (missing reads false) |
| `Trigger` | the trigger is set. Firing the transition clears it |

This is the hero's machine exactly as `scene.json` authors it. The `"*"` transition is drawn from each state.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Locomotion
    Locomotion --> Jump : Grounded is<br/>false (0.10 s)
    Jump --> Locomotion : Grounded is<br/>true (0.12 s)
    Locomotion --> Celebrate : trigger<br/>Celebrate (0.12<br/>s)
    Jump --> Celebrate : trigger<br/>Celebrate (0.12<br/>s)
    Celebrate --> Locomotion : exit time 0.95 (0.15 s)
    note right of Locomotion
        1D blend tree on Speed
        0.0 idle, 1.0 run
    end note
```

And the enemy's, which shows two exit-time transitions split by a bool:

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Patrol
    Patrol --> Alert : trigger Alert (0.08 s)
    Chase --> Alert : trigger Alert (0.08 s)
    Alert --> Chase : exit time 0.85 and<br/>Chasing (0.10 s)
    Alert --> Patrol : exit time 0.85 and not<br/>Chasing (0.12 s)
    Patrol --> Chase : Chasing (0.12 s)
    Chase --> Patrol : not Chasing (0.18 s)
```

## Blending

All blending happens on decomposed joints (`LocalJointPose`: translation, rotation, scale), never on matrices. Translation and scale interpolate linearly, rotation by shortest-arc slerp. There are three levels, and each feeds the next:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    f0["clip frame k"] --> sub["Sub-frame<br/>SampleClipSmooth"]
    f1["clip frame k+1"] --> sub
    sub --> tree["Blend tree<br/>two neighbouring nodes"]
    other["other node's clip"] --> tree
    tree --> cross["Crossfade<br/>old state to new state"]
    old["old state's pose"] --> cross
    cross --> palette["ComposeSkinPalette"]
```

**Sub-frame.** `time * sampleRateHz` gives a fractional frame between two stored ones. A looping clip blends its last frame back into its first.

**1D blend tree.** Nodes are sorted by threshold. The parameter picks the enclosing pair and the weight between them; outside the range the end node plays alone. The two clips are phase-matched, so a 60-frame idle and a 24-frame run stay in step. The state's effective duration is the weighted mix of the two: at `Speed` 0.5 that is 0.7 s.

**Crossfade.** `BlendAlpha()` runs linearly from 0 to 1 over `crossfadeSeconds` while both states keep advancing.

## From pose to pixels

The two renderers use the same palette very differently.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    pose["SkinnedPose.palette"] --> glq["Scene builds a<br/>DrawItem per mesh"]
    glq --> ubo["SkinPaletteUBO::Upload<br/>std140 block<br/>uBones, 128 mat4"]
    ubo --> vs["vertex.glsl with<br/>SKINNED defined<br/>GPU skins position,<br/>normal, tangent"]
    vs --> passes["Colour, transparent<br/>and shadow passes"]

    pose --> hash{"Palette changed since<br/>last frame?"}
    hash -- no --> reuse["Reuse the entity's BLAS"]
    hash -- yes --> cpu["CPU skins every<br/>triangle corner"]
    cpu --> blas["Upload vertices<br/>rebuild the bottom-level AS"]
    blas --> tlas["Instance in the top-level AS"]
    reuse --> tlas
```

**OpenGL.** Joint indices and weights sit in their own vertex buffer at attributes 5 and 6. One `vertex.glsl` compiles twice, plain and with `#define SKINNED 1`. The palette is uploaded before each skinned draw. Posed items are never instanced and skip the depth prepass. A posed entity also marks its shadow cascades dirty every frame, because an animation in place leaves its `Transform` clean.

**Vulkan ray tracing.** Skinning runs on the CPU, over unindexed triangle corners, for every entity whose palette changed. The acceleration structure is then rebuilt in full, not refitted (`performUpdate=false` in `getOrUpdateSkinnedEntity`); the code comment says a refit left loose bounds under large limb rotations. Cost grows with triangle count times animated entities.

**Culling.** A skinned entity's `AABB` is not the rest mesh's. Decode sweeps every joint through every frame of every clip and stores one box, `poseBounds`, that `generateAABB` uses.

A pose that is missing, not `valid`, or (OpenGL only) the wrong length draws the rest pose through the static path.

## Using it

### In the editor

1. Give an entity a skinned model (**Model** section, or drag one from the Assets panel).
2. Click **+ Animator** in the Model section, or **Add Component > Animator**. Every clip becomes a state of the same name and the first becomes the default.
3. Under **States & Blend Trees**, **+ 1D Blend Tree** adds a `Locomotion` state on parameter `Speed` with the model's first two clips. **Sync Clips** adds states for clips that have none.
4. Under **Parameters**, drag a float or toggle a bool and watch the preview. **Trigger** fires the name in the text box.
5. The progress bar shows normalised time, or the blend in progress.

The Inspector **cannot edit transitions**, blend-node clip names, or a state's name or clip. Author those in the scene JSON:

```json
"animator": {
  "defaultState": "Locomotion",
  "states": [
    { "name": "Locomotion", "blendParam": "Speed", "speed": 1.0, "loop": true,
      "blendNodes": [ { "threshold": 0.0, "clipName": "idle" },
                      { "threshold": 1.0, "clipName": "run" } ] },
    { "name": "Jump", "clipName": "jump", "loop": true }
  ],
  "transitions": [
    { "fromState": "Locomotion", "toState": "Jump", "crossfadeSeconds": 0.1,
      "conditions": [ { "param": "Grounded", "op": 3 } ] }
  ],
  "floatParams": { "Speed": 0.0 },
  "boolParams": { "Grounded": true }
}
```

`op` is the numeric value of `AnimCompareOp`: 0 greater, 1 less, 2 true, 3 false, 4 trigger.

### From C#

```csharp
using CatSplat.SDK;

[ScriptComponent(DisplayName = "Runner")]
public sealed class Runner : EntityBehaviour
{
    public override void OnUpdate(float dt)
    {
        Self.SetAnimFloat("Speed", 1.0f);            // drives the blend tree
        Self.SetAnimBool("Grounded", true);          // drives transitions
        if (Input.WasActionPressed("Jump"))
            Self.PlayAnimation("Jump", 0.08f);       // bypass transitions, crossfade now
    }
}
```

`PlayAnimation` adds an `AnimatorComponent` if there is none. The `Set*` calls do not: they return false. These functions reach scripts through the C ABI that the CoreCLR backend uses; the Lua and WebAssembly backends do not expose them. See [C# scripting](CSharp-Scripting.md).

### From C++

```cpp
auto& anim = registry.get_or_emplace<MyCoreEngine::AnimatorComponent>(entity);
anim.SetFloat("Speed", 0.5f);
anim.Play("Jump", 0.1f);
```

## Limits and gotchas

- **`Play` restarts.** Calling it with the state that is already playing resets time to 0 with no crossfade. Calling it every frame pins the character on the first frame. Call it on an event, or use a parameter.
- **`Play` accepts any name.** An unknown name becomes a new looping state and `Play` returns true. If no clip has that name either, the character shows its rest pose. A typo is silent.
- **Triggers stay set** until a transition consumes them. A trigger raised when nothing listens fires later, when something does. C# has no call to clear one; C++ has `ResetTrigger`.
- **Exit time counts from entry.** A looping state's progress keeps growing past 1, so after the first pass an exit-time test is always true.
- **Changing a blend parameter shifts the phase.** `stateTime` never wraps, and phase is `stateTime / effectiveDuration`. When the parameter moves the effective duration moves too, so the longer the state has run, the further the phase jumps. With idle 1.0 s and run 0.4 s, 100 seconds in, moving `Speed` from 0.50 to 0.51 skips about a quarter of a cycle. Clips of equal length do not show it.
- **Interrupting a crossfade pops.** Only one previous state is kept. A new transition during a blend starts from the current target state's pose, not from the mix on screen.
- **Disabling freezes.** With `enabled` off, or after removing the component, the last `SkinnedPose` stays. The Model section's **Rest** button removes it.
- **Prefabs lose the state machine.** [Prefabs](ECS-and-Scene.md) store reflected fields, and only `enabled`, `playing`, `previewInEditMode`, `globalSpeed`, `sampleRateHz` and `defaultState` are reflected (`Engine/src/core/Reflection.cpp`). States, transitions and parameters are saved in scenes only.
- **Inspector edits inside the Animator are not undoable.** Adding and removing the component is.
- **`sampleRateHz` is playback speed.** Clips are always 60 Hz on disk; 30 plays them at half speed.
- **Not supported:** 2D blend trees, layers, masks, additive clips, root motion, animation events, morph targets and inverse kinematics.

## Changing this system

Two rules bind every change:

1. `Clip` and `ClipSampler` stay integer-framed and free of clocks. The fighter's rollback depends on it ([ADR-019](../adr/ADR-019-placeholders-through-blender.md)). Put time-based features in `Engine/src/anim/AnimationStateMachine.cpp`.
2. `SkinnedPose` stays the only thing a renderer reads. A new way to choose a pose is a new writer.

| To change | Touch | Tests |
| --- | --- | --- |
| Transition or blend logic | `Engine/src/anim/AnimationStateMachine.cpp` | `tests/test_animation_fsm.cpp` |
| A field of a state or transition | the header above, both animator blocks in `Engine/src/core/SceneSerializer.cpp`, the Inspector | `tests/test_animation_fsm.cpp` (serializer round trip) |
| A script function | `Engine/src/script/IScriptHost.h`, `Engine/src/script/ScriptCAbi.h` and `Engine/src/script/ScriptCAbi.cpp`, `Engine/src/script/ScriptWorld.cpp`, `Scripting/CatSplat.SDK/NativeHost.cs`, `Scripting/CatSplat.SDK/Ecs.cs`; bump the ABI version | `tests/test_animation_fsm.cpp`, `tests/test_csharp_coreclr.cpp` |
| Import of skeletons or clips | `Engine/src/core/Model.cpp` | `tests/test_model_decode.cpp`, `tests/test_shipped_clips.cpp` |
| The integer sampler | `Engine/src/anim/ClipSampler.cpp` | `tests/test_clip_sampler.cpp` |
| Joint cap | `kMaxSkeletonJoints` **and** the literal 128 in `Editor/src/Exported/Shaders/vertex.glsl` and `Editor/src/Exported/Shaders/shadow_depth_vert.glsl` | `tests/test_skinned_draw.cpp` (needs a GPU) |

## Related pages

- [Animation API](API-Animation.md)
- [Asset pipeline](Asset-Pipeline.md): how the glTF gets here
- [Frame lifecycle](Frame-Lifecycle.md): where the tick sits
- [OpenGL rendering](Rendering-OpenGL.md) and [Vulkan ray tracing](Vulkan-Ray-Tracing.md)
- [The art pipeline](../manual/art-pipeline.md): exporting clips from Blender
