# Scripting overview

Verified: 2026-12-21 @ 5a3a55d

A script gives one entity its own behaviour. An entity carries a `ScriptComponent` with a file path, a `ScriptWorld` turns those components into running instances, and a backend (Lua, C#, WebAssembly or a do-nothing one) executes them. Scripts are for presentation, tools and ordinary games on the engine; the fighting game's simulation never runs them.

To write C# scripts, start with [CSharp-Scripting](CSharp-Scripting.md). To write Lua, use the [gameplay scripting manual page](../manual/gameplay-scripting.md). This page explains the machinery both sit on.

## The whole system

Everything above the backend line is language-neutral. Everything a script does to the engine goes back through one interface, `IScriptHost`.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    subgraph Hosts["Host applications"]
        ED["Editor"]
        PL["Player"]
    end
    INST["InstallScripting()"]
    SW["ScriptWorld<br/>instances, order, errors"]
    SC["ScriptComponent<br/>path, enabled,<br/>property values"]
    REG["ScriptBackendRegistry"]
    subgraph Backends["One active backend per world"]
        NUL["Null"]
        LUA["Lua 5.4 + sol2"]
        CLR["CSharp (CoreCLR)"]
        WAS["Wasm (Wasmtime)"]
    end
    HOST["IScriptHost<br/>implemented by<br/>ScriptWorld::EngineHost"]
    ENG["Registry, physics, input,<br/>prefabs, animator, log"]

    ED --> INST
    PL --> INST
    INST --> SW
    SC --> SW
    REG -->|"creates"| Backends
    SW -->|"loadScript,<br/>callUpdate, ..."| Backends
    Backends -->|"setPosition,<br/>raycast, ..."| HOST
    HOST --> ENG
```

The seam follows the same shape as physics, audio and rendering. See [Backend-Seams](Backend-Seams.md) for the general pattern.

## Where the code is

| File | Role |
|---|---|
| `Engine/src/script/ScriptComponent.h` | The data on an entity: path, enabled flag, saved property values |
| `Engine/src/script/ScriptWorld.h`, `Engine/src/script/ScriptWorld.cpp` | Lifecycle, call order, error handling, and the engine side of `IScriptHost` |
| `Engine/src/script/IScriptBackend.h` | What a language runtime must implement |
| `Engine/src/script/IScriptHost.h` | What a script may ask of the engine |
| `Engine/src/script/ScriptCAbi.h` | The same host surface as a flat table of C function pointers |
| `Engine/src/script/ScriptBackendRegistry.h` | Name to factory lookup |
| `Engine/src/script/ScriptInstall.h` | Wires a `ScriptWorld` into an `Application` |
| `Engine/src/script/CSharpProject.h` | Finds the C# SDK and lays out a project's `.csproj` |
| `Engine/src/script/backends/` | The four backends |
| `Scripting/` | The C# SDK, source generator, samples and WebAssembly template |
| `Editor/src/Exported/Scripts/` | Script files of the demo project |

## Life of a script instance

`Build` creates instances; `Start` runs them. The two are separate so the editor can build in edit mode, read a C# script's serialized fields for the Inspector, and never run gameplay.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Loaded: Build, script loads
    [*] --> Failed: Build, load error
    Loaded --> Started: Start, or first tick<br/>while enabled
    Started --> Started: OnUpdate,<br/>OnFixedUpdate,<br/>OnCollision
    Loaded --> Failed: OnStart error
    Started --> Failed: any callback error
    Failed --> [*]: Clear
    Loaded --> [*]: Clear
    Started --> [*]: Clear, OnDestroy
```

Rules worth knowing:

- **Order is by entity index.** `Build` sorts the instances, so `OnStart` and `OnUpdate` run in the same order every session. `OnDestroy` does not: `Clear` walks an unordered map.
- **A failed script stops.** The first error marks the instance failed, logs once, and it is not called again until the next `Build`. One broken script cannot flood the log or take the others down.
- **`enabled` gates callbacks, not loading.** A disabled script is still loaded. If you enable it in the middle of play, `OnStart` runs just before its first callback.
- **Saved property values are applied before `OnStart`.** Values edited in the Inspector live in `ScriptComponent` and are pushed into the instance during `Build`.

## What Build does

```mermaid
sequenceDiagram
    participant H as Host
    participant W as ScriptWorld
    participant B as Backend
    H->>W: Rebuild(registry)
    W->>B: callDestroy for started instances
    W->>B: destroyAllScripts
    W->>B: onReload
    loop every ScriptComponent
        W->>W: resolve path to source text
        alt file read, or backend accepts bare paths
            W->>B: loadScript(name, source)
            B-->>W: ScriptId, or a ScriptError
            W->>B: set saved property values
        else file missing
            W->>W: mark failed
        end
    end
    W->>W: sort by entity index
    H->>W: Start(registry)
    W->>B: callStart, in order
```

By default a path is read from `ScriptSettings::scriptDirectory`, and paths that climb out of that directory are refused. A test or a tool can replace this with `SetSourceResolver`. The C# backend accepts a path that is not a readable file, because it identifies a class rather than source text.

## How a file reaches a backend

A `ScriptWorld` has **one** active backend. It does not pick one per file. The editor chooses the backend from the file extension at the moment you attach a script; the player only reads the saved setting.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Attach a script<br/>in the Editor"] --> X{"Extension?"}
    X -->|".cs or .csscript"| C["CSharp"]
    X -->|".lua"| L["Lua"]
    X -->|".wasm or .wat"| W["Wasm"]
    X -->|"anything else"| K["keep current backend"]
    C --> S["Save scriptBackend in<br/>project settings"]
    L --> S
    W --> S
    S --> P["Player reads project.json"]
    P --> Q{"scriptBackend set?"}
    Q -->|"yes"| R["Use it"]
    Q -->|"no"| D["DefaultScriptBackendName()<br/>Lua, or Null without Lua"]
    R --> F{"Compiled into this build?"}
    F -->|"no"| D
```

The consequence: a scene that mixes `.lua` and `.cs` scripts runs only one kind. The others load through the wrong backend and fail with an error on their instance.

## What each backend supports

| | Null | Lua | CSharp | Wasm |
|---|---|---|---|---|
| Runs code | No, counts calls | Yes | Yes | Yes |
| Built when | Always | `CSE_ENABLE_LUA` and sol2 found | `CSE_ENABLE_CORECLR` and `hostfxr.h` found | `CSE_ENABLE_WASMTIME` on Windows or Linux x64 |
| Needs at run time | Nothing | Nothing | A .NET 10 runtime and the SDK files | The Wasmtime library |
| Host access | None | Direct calls to `IScriptHost` | C ABI table, version 3 | 8 imported functions |
| Transform | - | Full | Full | Set position and rotation, read X and yaw |
| Physics | - | Impulse, set velocity, raycast | Also force and reading velocity | None |
| Input | - | Down, pressed, axis | Also released | None |
| Create, destroy, prefabs, components | - | None | Yes | Add a component and set a float only |
| Animation | - | None | Yes | None |
| `OnCollision` | Counted | Yes | Yes | Never called |
| Inspector fields | - | None | Yes | None |
| Runaway code stopped by | - | Instruction count and wall-clock deadline | **Nothing** | Fuel per call |
| Memory cap | - | `memoryLimitBytes` | None | None |

A dependency that is missing at configure time disables its backend with a CMake status message; the build still succeeds. `ScriptBackendRegistry::Available()` tells you what this build has.

Lua scripts run in a sandbox: no `io`, `os`, `package`, `debug`, or loading of further code. C# scripts are ordinary .NET code with full access to the machine.

## Talking back to the engine

Scripts never see the ECS registry. They hold an opaque 64-bit entity id and call the host. `EngineHost`, a class private to `ScriptWorld.cpp`, checks the id on every call and then does the work.

```mermaid
classDiagram
    class IScriptHost {
        <<interface>>
        +getPosition()
        +applyImpulse()
        +raycast()
        +isActionDown()
        +instantiatePrefab()
        +playAnimation()
    }
    class EngineHost {
        registry, physics, input
        scene, assets
    }
    class CseScriptHostVTable {
        abiVersion = 3
        userData
        C function pointers
    }
    class LuaScriptBackend
    class CoreClrScriptBackend
    class WasmScriptBackend
    IScriptHost <|.. EngineHost
    LuaScriptBackend --> IScriptHost
    WasmScriptBackend --> IScriptHost
    CoreClrScriptBackend --> CseScriptHostVTable
    CseScriptHostVTable --> IScriptHost : userData
```

`MakeScriptHostCAbi` wraps any `IScriptHost` in a `CseScriptHostVTable`. A flat table exists because managed code cannot call a C++ virtual method safely, while it can call a C function pointer. The C# struct in `Scripting/CatSplat.SDK/NativeHost.cs` mirrors the table field by field, and the version number is compared when the runtime starts.

## Where scripts run in a frame

Physics is installed before scripting, so within one fixed tick scripts see the result of the physics step.

```mermaid
sequenceDiagram
    participant A as Application
    participant P as PhysicsWorld
    participant S as ScriptWorld
    loop each fixed tick
        A->>A: SetFixedUpdate callback
        A->>P: Step
        P->>S: contacts, OnCollision
        A->>S: OnFixedUpdate
    end
    opt game time advanced
        A->>A: SetUpdate callback
        A->>S: OnUpdate
    end
    A->>A: UpdateTransforms, animation, render
```

The full frame is described in [Frame-Lifecycle](Frame-Lifecycle.md).

## Reloading

There is no file watcher. A reload is always `ScriptWorld::Rebuild`, started by a button, a finished C# build, or a scene load.

- **Lua and Wasm:** `Rebuild` reads the file again. Use "Hot-Reload Scripts" in the Settings panel or "Reload" in the Inspector. It works during Play.
- **C#:** the source must be compiled first. "Rebuild C# Scripts" runs `dotnet build` on a background thread, then rebuilds the world with the new assembly. [CSharp-Scripting](CSharp-Scripting.md#hot-reload) has the sequence.

In both cases instances are new. Values saved in `ScriptComponent` come back; everything else a script kept in memory is lost, and `OnStart` runs again.

## Installing it yourself

This is the order the player uses. Physics must be installed first, and `SetScene` is your job: without it, prefab spawning from scripts returns an invalid entity.

```c++
scene.UpdateTransforms();
InstallPhysics(app, scene, physics);
physics.Build(scene.registry);

ScriptSettings settings;
settings.scriptDirectory = "Exported/Scripts";
InstallScripting(app, scene, scripts, &physics, &app.input(), "Lua", settings);
scripts.SetScene(&scene, &assets);
scripts.Build(scene.registry);
scripts.Start(scene.registry);
```

`physics` and `scripts` must outlive the run loop, because the tick callbacks capture them by reference.

## Limits and gotchas

- **One script per entity**, one backend per world.
- **Entities created by a script get no script of their own and no physics body** until the next `Build`. `InstantiatePrefab` on a prefab with a script or rigid body shows the model, but nothing drives it.
- **`destroyEntity` removes only the entity.** Its children stay. Its physics body also stays in the simulation as an invisible collider until the world is rebuilt.
- **`applyForce` assumes 60 Hz.** It applies `force / 60` as an impulse, whatever the real fixed rate is and whichever callback you call it from.
- **`setParent` does not mark the transform dirty.** The world position updates only once something else changes the entity's transform.
- **Read "pressed" from either tick, "released" only from `OnUpdate`.** Pressed is latched until a tick sees it. Released lasts one rendered frame, which may contain no fixed tick.
- **Scripts have no audio API** and can read or write only float component fields by name (the C host vtable declares bool getters/setters, but no language SDK exposes them yet; strings and vectors are not exposed).
- **`DrainMessages` does not drain.** It returns the message list; call `ClearMessages` to empty it.
- `supportsHotReload` and `supportsInstructionLimit` are informational. No engine code branches on them.
- `Scripting/CatSplat.WasmExport` is a template. No CMake target, CI job or export step builds it, and choosing a WebAssembly scripting mode in an export profile does not compile C# to `.wasm`.

## Changing this system

**To add something scripts can do,** extend every layer it should reach: `IScriptHost`, then `EngineHost` in `ScriptWorld.cpp`, then each language. For C# that means the C table and thunk in `ScriptCAbi.h` and `ScriptCAbi.cpp`, the mirrored field in `NativeHost.cs` **in the same position**, and a method in `Ecs.cs`. Raise `CSE_SCRIPT_ABI_VERSION` and `ExpectedAbiVersion` together.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    I["IScriptHost.h"] --> E["ScriptWorld.cpp<br/>EngineHost"]
    I --> C["ScriptCAbi.h and .cpp"]
    C --> N["NativeHost.cs<br/>same field order"]
    N --> S["Ecs.cs"]
    I --> L["LuaScriptBackend.cpp"]
    I --> W["WasmScriptBackend.cpp"]
```

**To add a language,** implement `IScriptBackend`, register it in `ScriptBackendRegistry.cpp`, and give it its own static library in `Engine/CMakeLists.txt` so its SDK headers stay out of the engine.

| Test file | Covers |
|---|---|
| `tests/test_scripting.cpp` | Registry, `ScriptWorld` lifecycle, Lua API and sandbox |
| `tests/test_script_host_v2.cpp` | The C ABI table and the entity, property and animation calls |
| `tests/test_csharp_coreclr.cpp` | The C# backend; skips when the backend or sample assembly is missing |
| `tests/test_per_project_csharp.cpp` | Project generation, compiling, and live reload |
| `tests/test_wasm_scripting.cpp` | The Wasm backend |

Do not call scripts from the fighting game's simulation. The rule and its reasons are in [DETERMINISM](../DETERMINISM.md).

## Related pages

- [CSharp-Scripting](CSharp-Scripting.md)
- [API-Scripting](API-Scripting.md) and [API-CSharp-SDK](API-CSharp-SDK.md)
- [Physics-and-Audio](Physics-and-Audio.md)
- [Editor](Editor.md)
- [Backend-Seams](Backend-Seams.md)
