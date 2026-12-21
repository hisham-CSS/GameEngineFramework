# Animation API

Verified: 2026-12-21 @ 5a3a55d

Reference for skeletons, clips, the integer-frame sampler and the Animator state machine. [Animation](Animation.md) explains how they fit together. Everything is in namespace `MyCoreEngine` unless noted, is included by `Engine/include/Engine.h`, and is CPU-only: no function here needs a GL context.

Clip and skeleton data is immutable once a `Model` is loaded, so sampling is safe from any thread. Anything that takes a registry or a component is main-thread only.

## Skeleton

The joints of one model, parents before children.

**Header:** `Engine/src/anim/Skeleton.h`

| Symbol | Description |
| --- | --- |
| `constexpr int kMaxSkeletonJoints` | 128. Import refuses a larger rig; the OpenGL palette block is this size |
| `constexpr int kMaxJointInfluences` | 4. Joints that may affect one vertex |
| `std::vector<Joint> joints` | The array a `Clip`, `SkinData` and palette all index |
| `bool Skeleton::Empty() const` | True for an unskinned model |
| `int Skeleton::Find(const std::string& name) const` | Index of the named joint, or -1. Linear search |
| `bool Skeleton::ParentsPrecedeChildren() const` | Checks the ordering every sampler relies on. Decode guarantees it; ask when you build a skeleton by hand |

### Skeleton::Joint

| Field | Default | Description |
| --- | --- | --- |
| `std::string name` | empty | The glTF node name |
| `int parent` | -1 | Index of the parent joint, -1 for a root |
| `glm::mat4 localBind` | identity | Rest transform relative to the parent |
| `glm::mat4 inverseBind` | identity | Mesh space to joint space at bind time |

### SkinData

Per-vertex binding, parallel to a mesh's vertices. Empty for an unskinned mesh.

| Symbol | Description |
| --- | --- |
| `std::vector<glm::ivec4> joints` | Joint indices |
| `std::vector<glm::vec4> weights` | Weights. Decode normalises each to sum to 1; a vertex no joint claims stays all zero |
| `bool SkinData::Empty() const` | True when there is no skin |

## Clip and ClipSet

Animation as frames on the 60 Hz grid.

**Header:** `Engine/src/anim/ClipSet.h`

| Symbol | Description |
| --- | --- |
| `std::string Clip::name` | The glTF animation name |
| `std::uint32_t Clip::frames` | Frame count N. A static assertion keeps this an integer |
| `std::uint32_t Clip::joints` | Joint count, for indexing |
| `std::vector<glm::mat4> Clip::local` | `frames * joints` local matrices, frame-major |
| `const glm::mat4& Clip::LocalAt(std::uint32_t frame, std::uint32_t joint) const` | One local matrix. **Unchecked**: out of range is undefined behaviour |
| `std::vector<Clip> ClipSet::clips` | In file order |
| `bool ClipSet::Empty() const` | True when the model has no animation |
| `const Clip* ClipSet::Find(const std::string& name) const` | The clip, or null. The pointer lives as long as the set |

## Integer-frame sampler

A pure function from (skeleton, clip, frame) to matrices. Same input, same bytes, in any order.

**Header:** `Engine/src/anim/ClipSampler.h`

| Function | Description |
| --- | --- |
| `void SampleWorld(const Skeleton& skeleton, const Clip& clip, std::uint32_t frame, glm::mat4* out)` | Model-space joint transforms, before the inverse bind. For bounds and debug drawing |
| `void SamplePalette(const Skeleton& skeleton, const Clip& clip, std::uint32_t frame, glm::mat4* out)` | Skinning palette: world times inverse bind |
| `void RestPalette(const Skeleton& skeleton, glm::mat4* out)` | Palette of the bind pose |

- `out` must hold `skeleton.joints.size()` matrices. The caller owns it; nothing is allocated.
- A frame past the end holds the last frame. It does not wrap.
- A clip with no frames, or whose joint count does not match, yields the bind pose.
- Floating-point frames do not compile. The overloads are deleted.

```cpp
const auto& skel  = model->GetSkeleton();
const auto* punch = model->GetClips().Find("stand_lp");
if (punch) {
    SkinnedPose pose;
    pose.palette.resize(skel.joints.size());
    MyCoreEngine::SamplePalette(skel, *punch, 3u, pose.palette.data());
    pose.valid = true;
    registry.emplace_or_replace<SkinnedPose>(entity, std::move(pose));
}
```

## SkinnedPose

The component both renderers read. It is in the global namespace.

**Header:** `Engine/src/core/Components.h`

| Field | Default | Description |
| --- | --- | --- |
| `std::vector<glm::mat4> SkinnedPose::palette` | empty | One matrix per joint |
| `bool SkinnedPose::valid` | false | When false the entity draws at rest |

Derived every frame, never serialized.

## Pose helpers

The time-based building blocks under the Animator. Use them directly to write a custom blend.

**Header:** `Engine/src/anim/AnimationStateMachine.h`

| Symbol | Description |
| --- | --- |
| `struct LocalJointPose` | One joint as `translation`, `rotation`, `scale`. Defaults to identity |
| `glm::vec3 translation` | Default 0 |
| `glm::quat rotation` | Default identity |
| `glm::vec3 scale` | Default 1 |
| `std::vector<LocalJointPose> LocalPose::joints` | A whole pose, in skeleton order |
| `LocalJointPose DecomposeTRS(const glm::mat4& m)` | Splits a matrix. A mirrored matrix gets a negative X scale. Shear is lost |
| `glm::mat4 ComposeTRS(const LocalJointPose& j)` | T * R * S |
| `void SampleRestPose(const Skeleton& skel, LocalPose& outPose)` | The bind pose |
| `void SampleClipSmooth(const Skeleton& skel, const Clip& clip, float timeSec, float sampleRateHz, bool loop, LocalPose& outPose)` | Pose at a continuous time, interpolated between neighbouring frames. Falls back to rest on a joint-count mismatch. A rate of 0.001 or less means 60 |
| `void BlendLocalPoses(const LocalPose& a, const LocalPose& b, float weight, LocalPose& outPose)` | 0 gives `a`, 1 gives `b`; the weight is clamped. The result has the smaller joint count |
| `void ComposeSkinPalette(const Skeleton& skel, const LocalPose& localPose, std::vector<glm::mat4>& outPalette)` | Resizes and fills a palette. Joints missing from the pose use their bind transform |

```cpp
using namespace MyCoreEngine;
LocalPose idle, wave, mixed;
SampleClipSmooth(skel, *idleClip, t, 60.0f, true, idle);
SampleClipSmooth(skel, *waveClip, t, 60.0f, true, wave);
BlendLocalPoses(idle, wave, 0.3f, mixed);
ComposeSkinPalette(skel, mixed, pose.palette);
pose.valid = true;
```

## AnimState

One node of the state machine.

**Header:** `Engine/src/anim/AnimationStateMachine.h`

| Field | Default | Description |
| --- | --- | --- |
| `std::string AnimState::name` | empty | How transitions and `Play` refer to it |
| `std::string AnimState::clipName` | empty | Clip to play when there are no blend nodes. If not found, a clip with the state's own name is tried, then the rest pose |
| `std::string AnimState::blendParam` | empty | Float parameter that drives the blend tree |
| `std::vector<AnimBlendNode> AnimState::blendNodes` | empty | Non-empty makes this a 1D blend tree. Any order; sorted when evaluated |
| `float AnimState::speed` | 1 | Multiplies this state's clock |
| `bool AnimState::loop` | true | When false the last frame holds |
| `bool AnimState::IsBlendTree() const` | | True when `blendNodes` is not empty |
| `float AnimBlendNode::threshold` | 0 | Parameter value at which this node has full weight |
| `std::string AnimBlendNode::clipName` | empty | Clip for this node |

## AnimTransition and AnimCondition

**Header:** `Engine/src/anim/AnimationStateMachine.h`

| Field | Default | Description |
| --- | --- | --- |
| `std::string AnimTransition::fromState` | empty | Exact state name, or `*` for any |
| `std::string AnimTransition::toState` | empty | Must name an existing state other than the current one |
| `float AnimTransition::crossfadeSeconds` | 0.15 | 0 cuts |
| `bool AnimTransition::hasExitTime` | false | Also require `exitTime` |
| `float AnimTransition::exitTime` | 0.9 | Fraction of the state's duration since entry |
| `std::vector<AnimCondition> AnimTransition::conditions` | empty | All must hold. Empty with no exit time never fires |
| `std::string AnimCondition::param` | empty | Parameter or trigger name |
| `AnimCompareOp AnimCondition::op` | `FloatGreater` | Test to apply |
| `float AnimCondition::threshold` | 0 | For the two float tests |

### AnimCompareOp

The numbers are what scene JSON stores.

| Value | Number | True when |
| --- | --- | --- |
| `FloatGreater` | 0 | float `>` threshold |
| `FloatLess` | 1 | float `<` threshold |
| `BoolTrue` | 2 | bool is true |
| `BoolFalse` | 3 | bool is false or missing |
| `Trigger` | 4 | trigger is set; cleared when the transition fires |

## AnimatorComponent

The state machine on an entity. Add it beside a `ModelComponent` whose model is skinned; the engine ticks it.

**Header:** `Engine/src/anim/AnimationStateMachine.h`

### Authored fields

| Field | Default | Description |
| --- | --- | --- |
| `bool enabled` | true | Off skips the entity and leaves its last pose |
| `bool playing` | true | Off freezes time. Transitions still run |
| `bool previewInEditMode` | true | Tick outside play mode |
| `float sampleRateHz` | 60 | Clip frames played per second |
| `float globalSpeed` | 1 | Multiplies every state's speed. Zero or negative freezes |
| `std::string defaultState` | empty | Entered on the first tick |
| `std::vector<AnimState> states` | empty | If empty on the first tick, the model's first clip becomes one |
| `std::vector<AnimTransition> transitions` | empty | In priority order |
| `std::unordered_map<std::string, float> floatParams` | empty | Saved with the scene: the authored default and the live value are the same storage |
| `std::unordered_map<std::string, bool> boolParams` | empty | As above |

### Runtime fields

Not serialized. Treat as read-only.

| Field | Default | Description |
| --- | --- | --- |
| `std::unordered_set<std::string> triggers` | empty | Triggers waiting to be consumed |
| `std::string currentState` | empty | Also the target during a crossfade |
| `float stateTime` | 0 | Seconds in the state, scaled by speed. Never wraps |
| `std::string prevState` | empty | State being faded out |
| `float prevStateTime` | 0 | Its clock |
| `float blendElapsed` | 0 | Seconds into the crossfade |
| `float blendDuration` | 0 | Length of the crossfade |
| `bool initialized` | false | Set by the first tick or first `Play` |

### Methods

| Method | Description |
| --- | --- |
| `void SetFloat(const std::string& name, float value)` | Creates the parameter if needed |
| `float GetFloat(const std::string& name, float fallback = 0.0f) const` | Value, or `fallback` |
| `void SetBool(const std::string& name, bool value)` | Creates the parameter if needed |
| `bool GetBool(const std::string& name, bool fallback = false) const` | Value, or `fallback` |
| `void SetTrigger(const std::string& name)` | Stays set until consumed or reset |
| `void ResetTrigger(const std::string& name)` | Clears a trigger |
| `const AnimState* FindState(const std::string& name) const` | State, or null. Invalidated when `states` changes, which `Play` can cause |
| `bool Play(const std::string& stateOrClipName, float crossfadeSeconds = 0.15f)` | Goes there now. An unknown name is added as a looping state. Replaying the current state restarts it without a fade. False only for an empty name |
| `bool IsBlending() const` | A crossfade is in progress |
| `float BlendAlpha() const` | 0 to 1 through the crossfade; 1 when not blending |
| `float StateDurationSeconds(const AnimState& state, const ClipSet& clips) const` | Clip length, or the weighted length of a blend tree at the current parameter. Ignores speed. 0 when the clip is missing |
| `float NormalizedTime(const ClipSet& clips) const` | Position in the current state, 0 to 1. Wraps when looping |
| `void ResetRuntime()` | Clears every runtime field. The next tick enters the default state. Parameters are kept |

```cpp
using namespace MyCoreEngine;

AnimatorComponent anim;
AnimState loco;
loco.name       = "Locomotion";
loco.blendParam = "Speed";
loco.blendNodes = { { 0.0f, "idle" }, { 1.0f, "run" } };
AnimState jump;
jump.name = jump.clipName = "jump";
anim.states       = { loco, jump };
anim.defaultState = "Locomotion";

AnimTransition t;
t.fromState  = "Locomotion";
t.toState    = "jump";
t.conditions = { { "Grounded", AnimCompareOp::BoolFalse, 0.0f } };
anim.transitions.push_back(t);
anim.SetBool("Grounded", true);

registry.emplace<AnimatorComponent>(entity, std::move(anim));
```

## AnimatorSystem

Steps Animators and writes `SkinnedPose`. `Application::RunLoop` calls it; you need it only in a test or a custom loop.

**Header:** `Engine/src/anim/AnimationStateMachine.h`

| Function | Description |
| --- | --- |
| `static void AnimatorSystem::UpdateRegistry(entt::registry& reg, float dt, bool isPlayMode)` | Ticks every entity with an enabled Animator and a skinned model, adding `SkinnedPose` where missing. Outside play mode, only those with `previewInEditMode` |
| `static void AnimatorSystem::UpdateEntity(const Skeleton& skel, const ClipSet& clips, AnimatorComponent& anim, SkinnedPose& outPose, float dt)` | One Animator, no registry. `dt` of 0 or less still evaluates the pose and transitions. An empty skeleton sets `valid` to false |

## C# entity functions

Methods of the SDK's `Entity`. All are safe to call on a dead entity, where they return false or the fallback.

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

| Method | Description |
| --- | --- |
| `bool PlayAnimation(string stateOrClip, float crossfadeSeconds = 0.15f)` | `AnimatorComponent::Play`. Adds the component if missing. A negative fade counts as 0 |
| `bool SetAnimFloat(string param, float value)` | False when the entity has no Animator |
| `float GetAnimFloat(string param, float fallback = 0f)` | The value, or `fallback` |
| `bool SetAnimBool(string param, bool value)` | False when the entity has no Animator |
| `bool SetAnimTrigger(string param)` | False when the entity has no Animator |

There is no C# call to read a bool, clear a trigger, or ask which state is playing.
