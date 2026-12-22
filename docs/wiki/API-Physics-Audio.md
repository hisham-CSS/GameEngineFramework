# API: physics and audio

Verified: 2026-12-21 @ 5a3a55d

Components, worlds, backend interfaces and install functions for physics and audio, all in namespace `MyCoreEngine`. For behaviour and backend differences, read [Physics-and-Audio](Physics-and-Audio.md).

Use both worlds from the thread that runs the application loop. Both own their backend; neither owns entities.

## Physics components

Plain data. An entity needs a `RigidBody` and one collider. Changes take effect at the next `PhysicsWorld::Build`, because a body is created once.

**Header:** `Engine/src/physics/PhysicsComponents.h`

| RigidBody field | Default | Meaning |
|---|---|---|
| `type` | `Dynamic` | See `BodyType` |
| `mass` | `1` | Kilograms. For dynamic bodies |
| `friction` | `0.5` | Surface friction |
| `restitution` | `0` | Bounciness |
| `linearDamping` | `0.05` | Slows movement |
| `angularDamping` | `0.05` | Slows rotation |
| `isTrigger` | `false` | Reports contacts without blocking. Ignored by the Simple backend |
| `initialLinearVelocity` | zero | Velocity at `Build` |

| Collider | Fields and defaults |
|---|---|
| `BoxCollider` | Half extents of 0.5 on each axis |
| `SphereCollider` | Radius 0.5 |
| `CapsuleCollider` | Radius 0.5, half height 0.5 without the caps. Upright |
| `PlaneCollider` | Faces up. Offset only |

| Collider field | Meaning |
|---|---|
| `halfExtents` | Half the box size, before entity scale |
| `radius` | Before entity scale |
| `halfHeight` | Half the length of the capsule's straight part |
| `offset` | Shape centre relative to the entity. On moving bodies keep it zero, see [Physics-and-Audio](Physics-and-Audio.md#limits-and-gotchas) |

## PhysicsWorld

Turns components into bodies, steps the simulation and copies poses back.

**Header:** `Engine/src/physics/PhysicsWorld.h`

### Setup and stepping

| Member | Does |
|---|---|
| `SetBackend(const std::string& name, const PhysicsSettings& settings = {})` | Clears the world and starts another backend. False if that fails |
| `BackendName()` | Active backend, or empty |
| `Backend()` | The backend, or `nullptr`. Owned by the world |
| `HasBackend()` | True when one is active |
| `Build(entt::registry& reg)` | Creates a body for each `RigidBody` with a collider |
| `Clear()` | Removes all bodies |
| `Rebuild(entt::registry& reg)` | `Clear`, then `Build` |
| `IsBuilt()` | True after `Build` |
| `Step(entt::registry& reg, float fixedDt)` | One tick. Does nothing before `Build` |

### Collision events

| Member | Does |
|---|---|
| `CollisionCallback` | `void(const CollisionEvent&)` |
| `ListenerHandle` | Identifies a listener |
| `OnCollision(CollisionCallback cb)` | Adds a listener. Called at the end of `Step` |
| `RemoveCollisionListener(ListenerHandle h)` | Removes it |
| `ClearCollisionListeners()` | Removes all, including the one `InstallScripting` added |
| `BackendReportsContacts()` | False if the active backend sends no contacts |

| CollisionEvent field | Default | Meaning |
|---|---|---|
| `phase` | `Begin` | See `ContactPhase` |
| `a`, `b` | null | The two entities |
| `isTrigger` | `false` | One of them is a trigger |
| `point` | zero | World position |
| `normal` | zero | Contact normal |
| `impulse` | `0` | Strength. Backends compute it differently |

### Queries and forces

| Member | Does |
|---|---|
| `Raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, RayHit& out)` | Nearest hit |
| `EntityFromHit(const RayHit& hit)` | The entity that was hit, or null |
| `ApplyImpulse(entt::entity e, const glm::vec3& impulse)` | False if the entity has no body |
| `SetLinearVelocity(entt::entity e, const glm::vec3& v)` | False if the entity has no body |
| `SetGravity(const glm::vec3& g)` | Changes gravity |
| `Gravity()` | Current gravity |
| `BodyCount()` | Bodies in the backend |
| `SkippedEntities()` | Entities with a `RigidBody` that got no body |
| `BodyFor(entt::entity e)` | The backend id. Invalid if there is none |

```c++
const auto handle = physics.OnCollision([](const PhysicsWorld::CollisionEvent& e) {
    if (e.phase == ContactPhase::Begin && !e.isTrigger)
        CSE_LOG_INFO("Game", "impact");
});
physics.ApplyImpulse(ball, glm::vec3(0.f, 5.f, 0.f));
physics.RemoveCollisionListener(handle);
```

## InstallPhysics

**Header:** `Engine/src/physics/PhysicsInstall.h`

| Symbol | Does |
|---|---|
| `InstallPhysics(Application& app, Scene& scene, PhysicsWorld& world, const std::string& backendName = {}, const PhysicsSettings& settings = {})` | Starts a backend, falling back to the default and then to Simple, and steps it every fixed tick. Returns the tick handle |

`world` and `scene` must outlive the run loop. Call `Build` yourself for the first scene. Later scene loads rebuild automatically if gameplay is enabled.

## Physics types

**Header:** `Engine/src/physics/PhysicsTypes.h`

| Type | Meaning |
|---|---|
| `BodyId` | A backend body. `value` is `kInvalid` when empty; test with `valid()` |
| `BodyType` | `Static`, `Kinematic` or `Dynamic` |
| `ShapeType` | `Box`, `Sphere`, `Capsule` or `Plane` |
| `ContactPhase` | `Begin` or `End` |

| ShapeDesc field | Default |
|---|---|
| `type` | `Box` |
| `halfExtents` | `0.5` each |
| `radius` | `0.5` |
| `halfHeight` | `0.5` |
| `offset` | zero |

| MaterialDesc field | Default |
|---|---|
| `friction` | `0.5` |
| `restitution` | `0` |

| BodyDesc field | Default | Meaning |
|---|---|---|
| `type` | `Dynamic` | Motion type |
| `shape` | box | A `ShapeDesc` |
| `material` | - | A `MaterialDesc` |
| `position`, `rotation` | origin, none | World pose |
| `linearVelocity`, `angularVelocity` | zero | Jolt ignores the angular one at creation |
| `mass` | `1` | For dynamic bodies |
| `linearDamping`, `angularDamping` | `0.05` | Damping |
| `isTrigger` | `false` | Sensor |
| `userData` | `0` | `PhysicsWorld` stores the entity here |

| BodyState field | Meaning |
|---|---|
| `position`, `rotation` | World pose |
| `linearVelocity`, `angularVelocity` | Current velocities |

| RayHit field | Default | Meaning |
|---|---|---|
| `hit` | `false` | Something was hit |
| `body` | invalid | The body |
| `point`, `normal` | zero | World space |
| `distance` | `0` | From the origin |
| `userData` | `0` | The body's `userData` |

| ContactEvent field | Meaning |
|---|---|
| `phase` | Begin or end |
| `a`, `b` | The bodies |
| `userDataA`, `userDataB` | Their `userData` |
| `isTrigger` | One is a trigger |
| `point`, `normal`, `impulse` | Contact details |

| PhysicsSettings field | Default | Meaning |
|---|---|---|
| `gravity` | `(0, -9.81, 0)` | World gravity |
| `maxBodies` | `8192` | Capacity. Only Jolt reads the three capacities |
| `maxBodyPairs` | `8192` | Capacity |
| `maxContactConstraints` | `4096` | Capacity |
| `workerThreads` | `0` | Extra solver threads. 0 simulates on the calling thread, which keeps results repeatable |

## IPhysicsBackend

What a physics library adapter implements. Gameplay should use `PhysicsWorld`.

**Header:** `Engine/src/physics/IPhysicsBackend.h`

| Method | Contract |
|---|---|
| `name()` | Registry name |
| `initialize(const PhysicsSettings& settings)` | False means the backend cannot run |
| `shutdown()` | Frees everything |
| `createBody(const BodyDesc& desc)` | Invalid `BodyId` on failure |
| `destroyBody(BodyId id)`, `destroyAllBodies()` | Remove bodies |
| `bodyCount()` | Live bodies |
| `step(float fixedDt)` | Advances and collects contacts |
| `getBodyState(BodyId id, BodyState& out)` | False for an unknown id |
| `setBodyTransform(BodyId id, const glm::vec3& position, const glm::quat& rotation)` | Moves a body |
| `setLinearVelocity`, `setAngularVelocity`, `applyImpulse` | Change motion |
| `wakeBody(BodyId id)` | Wakes a sleeping body |
| `raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, RayHit& out)` | Nearest hit |
| `contactEvents()` | Contacts of the last step. Default is empty |
| `supportsContactEvents()` | Default `false` |
| `setGravity(const glm::vec3& g)`, `gravity()` | Gravity |
| `supportsShape(ShapeType)` | Default `true` |
| `supportsTriggers()` | Default `true` |

## PhysicsBackendRegistry

**Header:** `Engine/src/physics/PhysicsBackendRegistry.h`

| Symbol | Does |
|---|---|
| `Factory` | Returns a new `IPhysicsBackend` |
| `Register`, `Create`, `IsRegistered`, `Available`, `Clear` | Same rules as [ScriptBackendRegistry](API-Scripting.md#scriptbackendregistry) |
| `RegisterBuiltinPhysicsBackends()` | Simple, then Jolt and PhysX if compiled in |
| `DefaultPhysicsBackendName()` | Jolt, else PhysX, else Simple |

## Audio components

**Header:** `Engine/src/audio/AudioComponents.h`

| AudioSourceComponent field | Default | Meaning |
|---|---|---|
| `clip` | empty | Path to a sound file |
| `volume` | `1` | Read when the sound starts |
| `pitch` | `1` | Read when the sound starts |
| `loop` | `false` | Repeat |
| `spatial` | `true` | Follows the entity in 3D. Off means equally loud everywhere |
| `playOnStart` | `true` | Play from `AudioWorld::Start`. Nothing plays the source if this is off |
| `minDistance` | `1` | Full volume up to here |
| `maxDistance` | `100` | Silent from here |

| Symbol | Meaning |
|---|---|
| `AudioListenerComponent` | Empty tag. The first entity that has it is the listener |

## AudioWorld

**Header:** `Engine/src/audio/AudioWorld.h`

| Member | Does |
|---|---|
| `SetBackend(const std::string& name, const AudioSettings& settings = {})` | False if it failed and the silent backend is used instead |
| `BackendName()` | Active backend |
| `Backend()` | The backend. Owned by the world |
| `HasBackend()` | True when one is active |
| `SetMasterVolume(float v)` | Volume of everything |
| `Start(entt::registry& reg)` | Stops all sounds, then plays each source with `playOnStart` |
| `Clear()` | Stops all sounds |
| `Update(entt::registry& reg, const Camera& fallbackListener)` | Once per frame. Moves sounds and the listener |
| `PlayOneShot(const std::string& clip, const glm::vec3& worldPos, float volume = 1.0f)` | Plays a 3D sound once. Returns its id, or 0 on failure |

```c++
if (audio.PlayOneShot("Exported/Audio/hit.wav", hitPoint, 0.8f) == 0)
    CSE_LOG_WARN("Game", "sound did not play");
```

## InstallAudio

**Header:** `Engine/src/audio/AudioInstall.h`

| Symbol | Does |
|---|---|
| `InstallAudio(Application& app, Scene& scene, AudioWorld& world, const std::string& backendName = {}, const AudioSettings& settings = {}, const Camera* listenerCamera = nullptr)` | Starts a backend and updates it every frame. Returns the update handle |

`world`, `scene` and `listenerCamera` must outlive the run loop. Call `Start` yourself for the first scene.

## Audio types

**Header:** `Engine/src/audio/AudioTypes.h`

| Symbol | Meaning |
|---|---|
| `SoundId` | 32-bit id of a playing sound. 0 means none |
| `kMinAudibleDistance` | `0.01`. Smallest usable `minDistance` |
| `AudioSettings` | Has `masterVolume`, default `1` |

| SoundParams field | Default |
|---|---|
| `spatial` | `false` |
| `loop` | `false` |
| `volume` | `1` |
| `pitch` | `1` |
| `position` | origin |
| `minDistance` | `1` |
| `maxDistance` | `100` |

## IAudioBackend

**Header:** `Engine/src/audio/IAudioBackend.h`

| Method | Contract |
|---|---|
| `name()` | Registry name |
| `initialize(const AudioSettings& settings)` | False if no device could be opened |
| `shutdown()` | Frees everything |
| `play(const std::string& path, const SoundParams& params)` | 0 on failure |
| `stop(SoundId id)`, `stopAll()` | Stop sounds |
| `isPlaying(SoundId id)` | False once finished |
| `setPosition(SoundId id, const glm::vec3& worldPos)` | Moves a spatial sound |
| `setVolume(SoundId id, float volume)`, `setPitch(SoundId id, float pitch)` | Change a playing sound. `AudioWorld` does not call these |
| `setListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up)` | Places the listener |
| `setMasterVolume(float volume)` | Volume of everything |
| `update()` | Frees finished sounds. Called every frame |

## AudioBackendRegistry

**Header:** `Engine/src/audio/AudioBackendRegistry.h`

| Symbol | Does |
|---|---|
| `Factory` | Returns a new `IAudioBackend` |
| `Register`, `Create`, `IsRegistered`, `Available`, `Clear` | Same rules as [ScriptBackendRegistry](API-Scripting.md#scriptbackendregistry) |
| `RegisterBuiltinAudioBackends()` | Null and Miniaudio |
| `DefaultAudioBackendName()` | `"Miniaudio"` |

## Related pages

- [Physics-and-Audio](Physics-and-Audio.md)
- [API-Scripting](API-Scripting.md)
- [API-Scene](API-Scene.md)
