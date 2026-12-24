# Backend seams

Verified: 2026-12-21 @ 5a3a55d

Every large third-party library in the engine sits behind an interface the engine owns. This page explains the pattern once, because physics, scripting, audio and the graphics API all use it.

## The pattern

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Caller["Engine code<br/>PhysicsWorld, ScriptWorld..."] --> IF["Interface<br/>IPhysicsBackend"]
    Caller --> Reg["Registry<br/>create by name"]
    Reg -->|"factory"| Impl["Concrete backend<br/>JoltPhysicsBackend"]
    Impl -.implements.-> IF
    Impl --> SDK["Third-party SDK"]
```

There are four parts:

1. **An interface** made only of engine types, for example `Engine/src/physics/IPhysicsBackend.h`.
2. **A registry** that maps a name to a factory, for example `PhysicsBackendRegistry`. Callers ask for `"Jolt"`, never for a class.
3. **A backend** whose header mentions no SDK type and whose `.cpp` is the only file that includes the SDK.
4. **A fallback with no dependencies**, so a build without any SDK still runs.

## The seams

| Seam | Interface | Registered names | Fallback | Default |
|---|---|---|---|---|
| Physics | `IPhysicsBackend` | `Simple`, `Jolt`, `PhysX` | `Simple` | `Jolt`, else `PhysX`, else `Simple` |
| Scripting | `IScriptBackend` | `Null`, `Lua`, `CSharp`, `Wasm` | `Null` | `Lua`, else `Null` |
| Audio | `IAudioBackend` | `Null`, `Miniaudio` | `Null` | `Miniaudio` |
| Graphics API | `IRHIBackend` | `Null`, `OpenGL`, `WebGPU`, `Vulkan` | `Null` | `Vulkan` when compiled in, else `WebGPU` |
| Shader compiler | `ShaderCompiler` | none, one implementation | reports "unavailable" | Slang when found |
| Rollback session | `ISession` in `Net/` | none, one implementation | none | GekkoNet |

Two of those defaults need care:

- `DefaultRHIBackendName()` returns `WebGPU` when Vulkan is not compiled in, because it checks that name before `OpenGL` and `WebGPU` is always registered. The hosts choose their renderer from flags and settings instead. See [RHI and render graph](RHI-and-RenderGraph.md).
- The default script backend is Lua, and a scene cannot mix languages: `ScriptWorld` runs one active backend at a time. See [Scripting overview](Scripting-Overview.md).

## Why each SDK gets its own static library

An imported CMake target passes its compile definitions to everything that links it. Jolt exports `_HAS_EXCEPTIONS=0`. When Jolt was linked straight into `Engine`, the whole engine was compiled without exception support and every `try` in it stopped working.

So each optional SDK is built as its own `STATIC` library — Jolt, PhysX and Lua through `cse_add_isolated_backend` in `Engine/CMakeLists.txt`, and NVRHI, Slang, CoreCLR and Wasmtime through matching `STATIC` targets:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Jolt["Jolt::Jolt<br/>defines _HAS_EXCEPTIONS=0"] -->|"PRIVATE"| JB["EnginePhysicsJolt<br/>one .cpp"]
    JB -->|"object code only"| Eng["Engine"]
    Def["CSE_WITH_JOLT"] --> JB
    Def --> Eng
```

`STATIC` matters. CMake records a static library's private dependencies as link-only, so `Engine` receives the code but not the definitions. An `OBJECT` library would not carry the link dependency.

## Compile-time switches

| CMake option | Backend library | Needs |
|---|---|---|
| `CSE_ENABLE_JOLT` | `EnginePhysicsJolt` | vcpkg `joltphysics` |
| `CSE_ENABLE_PHYSX` | `EnginePhysicsPhysX` | vcpkg `physx`, Windows only |
| `CSE_ENABLE_LUA` | `EngineScriptLua` | vcpkg `lua[cpp]` and `sol2` |
| `CSE_ENABLE_CORECLR` | `EngineScriptCoreClr` | .NET host headers, found in the installed SDK |
| `CSE_ENABLE_WASMTIME` | `EngineScriptWasm` | Wasmtime C API, downloaded at configure time |
| `CSE_ENABLE_NVRHI` | `EngineRHINvrhi` | the `ThirdParty/nvrhi` submodule and a Vulkan loader |
| `CSE_ENABLE_SLANG` | `EngineShaderSlang` | vcpkg `shader-slang` |

All default to `ON`. A missing dependency turns its backend off with a `STATUS` message rather than an error, so **read the configure output** when a backend is not where you expect it:

```
-- Physics: Jolt backend ENABLED
-- Scripting: .NET HostFXR headers not found - CoreCLR C# backend disabled
```

## Runtime selection

```mermaid
sequenceDiagram
    participant Host as Editor or Player
    participant Inst as InstallPhysics
    participant World as PhysicsWorld
    participant Reg as PhysicsBackendRegistry
    Host->>Inst: backend name, or empty for the default
    Inst->>Reg: RegisterBuiltinPhysicsBackends
    Inst->>World: SetBackend(wanted)
    World->>Reg: Create(name)
    alt unknown name, or initialize failed
        World-->>Inst: false
        Inst->>World: SetBackend(default name)
        opt that failed too
            Inst->>World: SetBackend("Simple")
        end
    end
    Inst-->>Host: fixed-tick handle
```

A wrong name therefore still gives you working physics, on a different backend from the one you asked for. The editor and the player call the same install helpers (`Engine/src/physics/PhysicsInstall.h`, `Engine/src/script/ScriptInstall.h`, `Engine/src/audio/AudioInstall.h`). That is what keeps "works in Play" and "works in the shipped game" the same claim.

## Adding a backend

[Recipes](Recipes.md#add-a-physics-backend) has the steps. The short version is one header, one `.cpp`, one `#ifdef` block in the registry and one block in `Engine/CMakeLists.txt`. Nothing that calls the seam changes.

## Related pages

- [Physics and audio](Physics-and-Audio.md), [Scripting overview](Scripting-Overview.md), [RHI and render graph](RHI-and-RenderGraph.md)
- [API: RHI](API-RHI.md), [API: Physics and audio](API-Physics-Audio.md), [API: Scripting](API-Scripting.md)
