# Physics and audio

Verified: 2026-12-21 @ 5a3a55d

Physics and audio are two small systems with the same shape: plain-data components on entities, a *World* class that turns them into live objects, and an interface that hides the library doing the work. Physics has three backends (Jolt, PhysX and a built-in simple one). Audio has two (miniaudio and a silent one).

For step-by-step use of physics, read the [physics manual page](../manual/physics.md). Audio has no manual page, so its usage is here.

## The whole system

Neither World owns entities. They read components from the scene's registry and keep their own map from entity to backend object.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    APP["Application run loop"]
    REG["Scene registry"]
    subgraph Physics
        PC["RigidBody + a collider"]
        PW["PhysicsWorld"]
        PB["Jolt, PhysX or Simple"]
    end
    subgraph Audio
        AC["AudioSourceComponent<br/>AudioListenerComponent"]
        AW["AudioWorld"]
        AB["Miniaudio or Null"]
    end
    SW["ScriptWorld"]

    APP -->|"every fixed tick"| PW
    APP -->|"every frame"| AW
    REG --- PC
    REG --- AC
    PC --> PW
    PW -->|"IPhysicsBackend"| PB
    PW -->|"poses"| REG
    PW -->|"collision events"| SW
    AC --> AW
    AW -->|"IAudioBackend"| AB
```

The fighting game uses neither for its simulation. Its hit detection is integer code in its own kernel; see [Fighter-Kernel](Fighter-Kernel.md).

## Where the code is

| File | Role |
|---|---|
| `Engine/src/physics/PhysicsComponents.h` | `RigidBody` and the four collider components |
| `Engine/src/physics/PhysicsWorld.h`, `Engine/src/physics/PhysicsWorld.cpp` | Builds bodies, steps, writes poses back, dispatches contacts |
| `Engine/src/physics/IPhysicsBackend.h`, `Engine/src/physics/PhysicsTypes.h` | The physics seam and its data types |
| `Engine/src/physics/backends/` | Simple, Jolt and PhysX |
| `Engine/src/audio/AudioComponents.h` | Source and listener components |
| `Engine/src/audio/AudioWorld.h`, `Engine/src/audio/AudioWorld.cpp` | Starts sources, follows entities, picks the listener |
| `Engine/src/audio/IAudioBackend.h`, `Engine/src/audio/AudioTypes.h` | The audio seam and its data types |
| `Engine/src/audio/backends/` | Null and Miniaudio |
| `Engine/src/physics/PhysicsInstall.h`, `Engine/src/audio/AudioInstall.h` | One call each to wire a World into an `Application` |

## The physics tick

Physics runs only in fixed ticks. A tick has four phases, and the order matters: animation or gameplay moves kinematic bodies first, then the simulation answers.

```mermaid
sequenceDiagram
    participant G as Gameplay
    participant W as PhysicsWorld
    participant B as Backend
    participant R as Registry
    participant L as Listeners
    G->>R: move kinematic entities
    G->>W: ApplyImpulse, SetLinearVelocity
    Note over W: Step(registry, fixedDt)
    W->>R: read kinematic transforms
    W->>B: setBodyTransform
    W->>B: step
    W->>B: getBodyState for dynamic bodies
    W->>R: write Transform, mark dirty
    W->>B: contactEvents
    W->>L: CollisionEvent for each contact
```

Contacts are delivered last, after every pose is written, so a listener sees a consistent world. Scripts hear about contacts through one of these listeners and get their `OnFixedUpdate` afterwards.

Who owns an entity's `Transform` depends on the body type:

| Body type | Who writes the transform |
|---|---|
| `Static` | You, before `Build`. Later changes are ignored until a rebuild |
| `Kinematic` | You, at any time. Each step pushes it into the simulation |
| `Dynamic` | The simulation. Your writes are replaced on the next step |

## Bodies are built once

`Build` walks every entity with a `RigidBody`, looks for a collider, scales the shape by the entity's scale and creates a body. Entities without a collider are listed in `SkippedEntities()` instead of getting a guessed shape.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Empty
    Empty --> Ready: SetBackend
    Ready --> Built: Build
    Built --> Built: Step
    Built --> Ready: Clear
    Built --> Built: Rebuild
    Ready --> Ready: SetBackend
    Built --> Ready: SetBackend
```

The editor builds on Play and clears on Stop. The player builds after loading the scene. Nothing adds a body later: an entity spawned during play has no body until the next `Rebuild`, and a destroyed entity's body stays behind.

## Raycasts

`Raycast` returns the nearest hit. `EntityFromHit` turns it back into an entity:

```c++
RayHit hit;
if (physics.Raycast(origin, glm::vec3(0.f, -1.f, 0.f), 10.f, hit)) {
    const entt::entity e = physics.EntityFromHit(hit);
    const glm::vec3 where = hit.point;
}
```

There are no layers and no way to ignore a body. A ray that starts inside a character's collider can hit that character; start it outside.

## Physics backends compared

`DefaultPhysicsBackendName()` returns Jolt if it was compiled in, otherwise PhysX, otherwise Simple. Simple has no dependencies and is always present.

| | Simple | Jolt | PhysX |
|---|---|---|---|
| Purpose | Tests, and a fallback | The default | An alternative |
| Dynamic against static | Rests on planes and boxes only | Full | Full |
| Dynamic against dynamic | None | Full | Full |
| Rotation | Ignored; boxes are axis-aligned | Yes | Yes |
| Triggers | No | Yes | Yes |
| Contact events | Yes | Yes | Yes |
| Plane | Infinite | A 2000 x 0.2 x 2000 box, top at the plane height | Infinite |
| Contact impulse | Vertical speed times mass | An estimate | From the solver |
| `mass` of 0 or less | Treated as 1 | Computed from the shape | Computed from the shape |

A trigger that works under Jolt is a solid object under Simple. Use `supportsTriggers()` and `supportsShape()` if you need to know.

## How audio works

`AudioWorld::Start` plays every source that has `playOnStart` set. After that, `Update` runs once per frame: it moves spatial sounds to their entity, sets the listener, and stops sounds whose entity is gone.

```mermaid
sequenceDiagram
    participant H as Host
    participant W as AudioWorld
    participant B as Backend
    H->>W: Start(registry)
    loop sources with playOnStart
        W->>B: play(clip, params)
        B-->>W: SoundId, 0 on failure
    end
    loop every frame while game time advances
        W->>B: setPosition for each spatial source
        W->>B: setListener
        W->>B: update, frees finished sounds
    end
    H->>W: Clear
    W->>B: stopAll
```

The listener is chosen in this order:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    A{"Entity with<br/>AudioListenerComponent?"} -->|"yes"| B["That entity's<br/>position and facing"]
    A -->|"no"| C{"listenerCamera given<br/>to InstallAudio?"}
    C -->|"yes"| D["That camera"]
    C -->|"no"| E["app.camera()"]
```

### Using audio

In the editor, add an **Audio Source** component, set the clip path, and press Play. In code:

```c++
AudioWorld audio;                      // must outlive the run loop
InstallAudio(app, scene, audio);       // default backend, app camera as listener

AudioSourceComponent src;
src.clip = "Exported/Audio/hum.wav";
src.loop = true;
src.maxDistance = 30.f;
scene.registry.emplace<AudioSourceComponent>(entity, src);
audio.Start(scene.registry);

audio.PlayOneShot("Exported/Audio/hit.wav", glm::vec3(0.f, 1.f, 0.f), 0.8f);
```

The clip paths are examples. Miniaudio plays the file formats its built-in decoders accept (WAV, MP3 and FLAC). Volume falls off linearly from `minDistance` to silence at `maxDistance`. If no audio device is available, `SetBackend` falls back to the Null backend, so a machine without sound still runs.

## Limits and gotchas

Physics:

- **Collider `offset` misplaces a moving body under Jolt and PhysX.** `createBody` adds the offset to the body position and `getBodyState` returns that position unchanged, so a dynamic entity shifts by the offset on the first step. A kinematic one loses its offset instead. Keep offsets at zero on moving bodies, or put the collider's centre at the entity origin.
- **One collider per entity.** Compound shapes are not supported.
- **The backend picked in the editor's Settings panel is not saved.** The player always uses the default.
- **A plane ignores rotation**, and under Jolt it ends 1000 units from its centre.
- PhysX sends no end-of-contact event when one of the two bodies is removed.

Audio:

- **A source with `playOnStart` off never plays.** No engine code or script call starts it. Use `PlayOneShot` from C++.
- **A source added during play stays silent** until `Start` runs again.
- **Changing `volume` or `pitch` on a playing source does nothing.** Only its position is followed.
- **3D positions lag one frame**, because audio updates before world matrices are recomputed.
- **Pausing the game does not pause sound.** Updates stop, but the audio thread keeps playing.
- Whole files are decoded in memory. There is no streaming, mixing buses or occlusion.
- Scripts have no audio functions.

## Changing this system

**To add a backend,** implement the interface in a new file under `backends/`, register it in the matching registry `.cpp`, and link its SDK through `cse_add_isolated_backend` in `Engine/CMakeLists.txt`. No SDK header may appear in a header outside `backends/`. See [Backend-Seams](Backend-Seams.md#adding-a-backend).

| Test file | Covers |
|---|---|
| `tests/test_physics.cpp` | `PhysicsConformance` runs the same cases against every registered backend; `PhysicsWorldTest` covers components and events |
| `tests/test_audio.cpp` | `AudioWorld` rules and backend selection |

Keep these invariants:

- `PhysicsWorld::Step` must set `Transform::dirty` when it writes a pose, or the renderer keeps the old position.
- Install with `AddFixedUpdate` and `AddUpdate`, never the primary `SetFixedUpdate` slot, which belongs to the game.
- Install physics before scripting. That order is what makes collisions arrive before `OnFixedUpdate`.

## Related pages

- [API-Physics-Audio](API-Physics-Audio.md)
- [Scripting-Overview](Scripting-Overview.md)
- [Frame-Lifecycle](Frame-Lifecycle.md)
- [ECS-and-Scene](ECS-and-Scene.md)
