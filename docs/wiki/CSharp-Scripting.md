# C# scripting

Verified: 2026-12-21 @ 5a3a55d

C# scripts are classes that derive from `EntityBehaviour`. The engine hosts the .NET runtime inside its own process, loads your compiled assembly into it, and calls your overrides. The first half of this page is for script authors; the second half explains what happens underneath.

## The whole system

A script travels from source file to running object through a build step and three pieces of runtime.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    CS["Exported/Scripts/*.cs"] --> DB["dotnet build"]
    GEN["Roslyn generator<br/>CatSplat.Generators"] --> DB
    SDK["CatSplat.SDK.dll"] --> DB
    DB --> DLL["GameScripts.dll"]
    DLL --> ALC["Collectible load context"]
    subgraph Process["Engine process"]
        SW["ScriptWorld"] --> BE["CoreClrScriptBackend<br/>C++"]
        BE <-->|"function pointers"| RB["RuntimeBridge<br/>C#"]
        RB --> ALC
        ALC --> EB["your EntityBehaviour"]
    end
```

## Write a script

You need the .NET 10 SDK installed. In the editor, create a C# script from the Asset Browser; the editor writes a starter class, opens it and starts a build. Or put a `.cs` file in the project's `Exported/Scripts` folder yourself and press **Rebuild C# Scripts**.

This script moves a character with the default input actions, jumps when something is below it, and changes animation state:

```csharp
using System.Numerics;
using CatSplat.SDK;

namespace GameScripts;

[ScriptComponent(DisplayName = "Simple Mover")]
public sealed class SimpleMover : EntityBehaviour
{
    [SerializeField(DisplayName = "Speed", Min = 0f, Max = 20f)]
    public float Speed = 5f;

    [SerializeField(DisplayName = "Jump Impulse", Min = 0f, Max = 20f)]
    public float JumpImpulse = 6f;

    public override void OnFixedUpdate(float fixedDt)
    {
        float forward = Input.GetAxis("MoveForward");
        float right = Input.GetAxis("MoveRight");

        Vector3 v = Self.Velocity;
        v.X = right * Speed;
        v.Z = -forward * Speed;
        Self.Velocity = v;
        Self.SetAnimFloat("Speed", new Vector2(right, forward).Length() * Speed);

        // Start below the collider: a ray can hit the body it starts in.
        Vector3 feet = Self.Position - new Vector3(0f, 1.05f, 0f);
        bool grounded = Physics.Raycast(feet, -Vector3.UnitY, 0.2f, out _);
        if (grounded && Input.WasActionPressed("Jump"))
            Self.AddImpulse(new Vector3(0f, JumpImpulse, 0f));
    }

    public override void OnCollision(CollisionInfo hit)
    {
        if (hit.IsBegin && !hit.IsTrigger)
            Self.Log($"hit something with impulse {hit.Impulse:0.0}");
    }
}
```

1. Give an entity a `RigidBody` (Dynamic) and a collider.
2. Select it and attach `SimpleMover.cs` from the Asset Browser. This also switches the project to the C# backend. The component stores `SimpleMover.cs`; the backend uses the file name as the **class name**, so the two must match.
3. Press Play. Edit `Speed` in the Inspector while it runs.

The feet offset above suits a collider about one unit from centre to bottom; adjust it to yours. `SetAnimFloat` does nothing unless the entity has an animator with that parameter. See [Animation](Animation.md).

More examples: `Scripting/CatSplat.SampleScripts/SpinnerBehaviour.cs`, `Editor/src/Exported/Scripts/PlatformerHeroController.cs`, `Editor/src/Exported/Scripts/PlatformerEnemyAI.cs` and `Editor/src/Exported/Scripts/StarCrystalSpin.cs`.

## Lifecycle

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Constructed: world is built
    Constructed --> Configured: saved field<br/>values applied
    Configured --> Running: OnStart
    Running --> Running: OnUpdate,<br/>OnFixedUpdate,<br/>OnCollision
    Running --> Disabled: an exception is caught
    Running --> [*]: OnDestroy
    Disabled --> [*]: OnDestroy
    Configured --> [*]: OnDestroy
```

| Override | Called |
|---|---|
| `OnStart()` | Once, before the first other callback. `Self` and `World` are valid from here |
| `OnUpdate(float dt)` | Once per rendered frame while game time advances |
| `OnFixedUpdate(float fixedDt)` | Every fixed tick, after the physics step |
| `OnCollision(CollisionInfo)` | When a contact begins or ends, on both entities, before `OnFixedUpdate` of that tick |
| `OnDestroy()` | When the instance is discarded |

Two warnings about the edges of this lifecycle:

- **Do not use `Self` or `World` in a constructor or field initialiser.** They are assigned after the constructor returns, and `Self` refers to the real entity only once a callback runs.
- **`OnDestroy` can run without `OnStart`.** The editor builds instances in edit mode to show their fields and discards them on every rebuild. Write `OnDestroy` so it is safe on an object that never started, and never let it throw: an exception there, or in a constructor, is not caught and ends the process.

Exceptions in the other four callbacks are caught. The message is logged, without a stack trace, and the instance is disabled until the next rebuild.

## Serialized fields

Mark a **public instance field** with `[SerializeField]` and it appears in the Inspector. Edits are stored on the `ScriptComponent`, saved in the scene file, and applied before `OnStart`.

| Type | Editor control uses |
|---|---|
| `float`, `int` | `Min` and `Max` when given |
| `bool` | - |
| `string` | Values over 2047 bytes are cut when read back |
| `System.Numerics.Vector3` | - |
| `CatSplat.SDK.Color` | - |

Private, static, read-only and inherited fields are ignored, and so are other types. The Roslyn generator reports compile-time and live IDE warnings (`CSE001`–`CSE003`) whenever a `[SerializeField]` attribute is ignored.

## Reaching the engine

| You want | Use |
|---|---|
| Move this entity | `Self.Position`, `Self.EulerDegrees`, `Self.Scale` (local to the parent) |
| Push a dynamic body | `Self.AddImpulse`, `Self.AddForce`, `Self.Velocity`, or the static `Physics` class |
| Read input | `Input.IsActionDown`, `Input.WasActionPressed`, `Input.GetAxis` |
| Find or create entities | `World.FindByName`, `World.CreateEntity`, `World.InstantiatePrefab` |
| Change a component value | `Self.SetFloat("LightComponent", "intensity", 55f)` |
| Play an animation | `Self.PlayAnimation("Run")`, `Self.SetAnimFloat`, `Self.SetAnimBool`, `Self.SetAnimTrigger` |

`FindByName` never returns `null`. Check `IsValid` on the result. Component and field names are the ones registered with the engine's `ComponentRegistry`; only float fields can be read or written. The complete list is in [API-CSharp-SDK](API-CSharp-SDK.md).

Setting `Position` on a Dynamic body has no lasting effect, because the simulation writes its own pose back each tick. Use velocity or impulses, or make the body Kinematic.

## How a class is found: the source generator

`Scripting/CatSplat.Generators/ScriptRegistryGenerator.cs` runs inside the C# compiler. It finds every public, non-abstract class that derives from `EntityBehaviour` and writes a registration method. This replaces reflection: field access is a compiled lambda, not a lookup at run time.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Public, non-abstract class"] --> B{"Derives from<br/>EntityBehaviour?"}
    B -->|"no"| X["ignored"]
    B -->|"yes"| C["Register factory under<br/>short name and full name"]
    C --> D["For each<br/>SerializeField<br/>field"]
    D --> E{"Supported type?"}
    E -->|"no"| Y["skipped silently"]
    E -->|"yes"| F["Emit typed get and<br/>set lambdas"]
    F --> G["ScriptRegistry.RegisterAll()<br/>runs as a module initializer"]
```

The generated code for the mover has this form (shortened):

```csharp
namespace CatSplat.Generated;

public static class ScriptRegistry
{
    [ModuleInitializer]
    public static void RegisterAll()
    {
        RuntimeBridge.RegisterFactory("SimpleMover", static () => new GameScripts.SimpleMover());
        RuntimeBridge.RegisterFactory("GameScripts.SimpleMover", static () => new GameScripts.SimpleMover());
        // RegisterBehaviourInfo and one Register...Field call per serialized field
    }
}
```

`[ScriptComponent]` is optional; it only supplies the display name. Because the short name is registered too, two classes with the same name in different namespaces collide (`CSE006` warning), and the last one registered wins. A class must be `public` (`CSE004` warning) and needs a public constructor without parameters (`CSE005` error).

### Roslyn IDE diagnostics

`CatSplat.Generators` emits live squiggles in every Roslyn-backed IDE and LSP (Visual Studio, Rider, VS Code C# Dev Kit, `roslyn.nvim`, `csharp-ls`) as well as during `dotnet build`:

| ID | Severity | Meaning |
|---|---|---|
| `CSE001` | Warning | `[SerializeField]` on a non-public field |
| `CSE002` | Warning | `[SerializeField]` on a `static` or `readonly` field |
| `CSE003` | Warning | `[SerializeField]` on an unsupported field type |
| `CSE004` | Warning | Non-public `EntityBehaviour` subclass (not registered) |
| `CSE005` | Error | Public `EntityBehaviour` missing a public parameterless constructor |
| `CSE006` | Warning | Duplicate `EntityBehaviour` short class name across namespaces |

## How the project is built

Each isolated game project gets a Unity-style C# workspace synced by `CSharpProject::SyncIdeFiles` (used by both the Editor and Cat Splat Hub via `Engine/src/script/CSharpIdeTemplates.h`):

- **`<ProjectName>.sln`** — Visual Studio / Rider / VS Code C# Dev Kit / Roslyn LSP solution pointing at `GameScripts.csproj`.
- **`GameScripts.csproj`** — clean SDK-style `net10.0` project (created once and never overwritten unless you press **Regenerate C# Project Files**, so your `<PackageReference>` additions survive). Imports `CatSplat.SDK.props`, excludes `Exported/Scripts/bin/**` and `obj/**`, and enables `<EmitCompilerGeneratedFiles>true</EmitCompilerGeneratedFiles>`.
- **`CatSplat.SDK.props`** — regenerated on every sync with XML-escaped paths to `CatSplat.SDK` and `CatSplat.Generators`, so moving or upgrading the engine auto-heals IntelliSense without clobbering `GameScripts.csproj`.
- **`.vscode/settings.json`, `.vscode/extensions.json`, `.editorconfig`** — seeded non-destructively when absent so VS Code / Cursor automatically loads the solution and recommends C# Dev Kit (`ms-dotnettools.csdevkit`).
- **`CatSplat.SDK.xml`** — generated alongside `CatSplat.SDK.dll` (`<GenerateDocumentationFile>true</GenerateDocumentationFile>`) so hover popups and signature help document every `EntityBehaviour`, `Entity`, `World`, `Input`, and `Physics` member and its runtime gotchas.

Inside **Settings > Engine v2**, you can choose your **External Script Editor** (`Auto`, `VS Code`, `Cursor`, `Visual Studio`, `Rider`, `Neovim`, `System Default`, or `Custom Command`), open the whole solution with **Open C# Project in IDE**, re-sync and restore packages with **Regenerate C# Project Files**, and keep **Auto-Rebuild C# on Focus** enabled so saving a `.cs` file in your IDE and switching back to the Editor automatically rebuilds and hot-reloads scripts.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    R["Project root"] --> Q{"Engine repo demo workspace?"}
    Q -->|"no"| I["GameScripts.csproj +<br/>CatSplat.SDK.props + .sln"]
    I --> IO["Exported/Scripts/bin/GameScripts.dll"]
    Q -->|"yes"| S["Scripting/CatSplat.Scripting.sln<br/>CatSplat.SampleScripts.csproj"]
    S --> SO["CatSplat.SampleScripts.dll"]
    F["CSharpProject::FindSdk"] --> B{"SDK DLLs found?"}
    B -->|"yes"| BR["Reference the DLLs"]
    B -->|"no"| PR["Reference the SDK projects"]
    BR --> I
    PR --> I
```

Working inside the engine repository is a special case. The demo project's scripts compile through `Scripting/CatSplat.SampleScripts/CatSplat.SampleScripts.csproj`, linked inside `Scripting/CatSplat.Scripting.sln` alongside `CatSplat.SDK` and `CatSplat.Generators`. Opening a demo script from the Editor resolves to `Editor/src/Exported/Scripts/` (never the staged build copy). A script that does not compile there breaks the sample assembly, and the C# tests with it.

The editor runs `dotnet build <project> -c Release` on a background thread. When it succeeds, scripts reload only if C# is the active backend. It does this when you press a rebuild button, when you create a script, when returning focus to the Editor after editing `.cs` files (when **Auto-Rebuild C# on Focus** is on), and at startup if the project uses C# and has scripts but no assembly. Build output appears in the editor's console.

## How the runtime starts

`CoreClrScriptBackend` starts .NET the first time the C# backend is selected. The runtime cannot be stopped and started again, so it is one object per process, shared by every `ScriptWorld`.

```mermaid
sequenceDiagram
    participant B as CoreClrScriptBackend
    participant X as hostfxr
    participant R as RuntimeBridge
    B->>B: find newest hostfxr in the dotnet folder
    B->>B: copy CatSplat.SDK files to a temp folder
    B->>X: initialize_for_runtime_config
    B->>X: load_assembly_and_get_function_pointer
    X-->>B: pointers to RuntimeBridge methods
    B->>R: NativeInitialize(host table)
    R->>R: check AbiVersion is 3
    B->>R: NativeLoadAssembly(GameScripts.dll)
    R->>R: load bytes, run module initializer
```

**Why the SDK is copied first.** .NET locks an assembly it loads from disk. Without the copy, rebuilding `CatSplat.SDK.dll` while the editor is open would fail. The copy goes to a folder named `catsplat_clr_<process id>` in the system temp directory. If copying fails, the originals are used.

**Where .NET is looked for.** `DOTNET_ROOT` first, then the default install folder of the platform: `Program Files/dotnet` on Windows, `/usr/share/dotnet` or `/usr/local/share/dotnet` on Linux. For any other location, such as a per-user install, set `DOTNET_ROOT`.

The backend object is created even when .NET cannot start. In that case each script fails to load, and its error names the missing piece, for example a `hostfxr` that was not found. The host falls back to `Null` only when the C# backend was not compiled in.

## Hot reload

Your assembly is loaded from bytes in memory into a *collectible* load context, so the file is never locked and the old version can be dropped.

```mermaid
sequenceDiagram
    participant U as You
    participant E as Editor
    participant D as dotnet build
    participant W as ScriptWorld
    participant R as RuntimeBridge
    U->>E: Rebuild C# Scripts
    E->>D: start on background thread
    D-->>E: exit code and output
    alt build succeeded
        E->>W: SetBackend, SetScene, Rebuild
        W->>R: destroy old instances
        W->>R: load the changed assembly
        R->>R: load new context, then unload old one
        W->>R: create instances, apply saved fields
        opt playing
            E->>W: Start
        end
    else build failed
        E->>E: show errors, keep old scripts running
    end
```

What to expect:

- Serialized field values survive. Private fields, timers and static state do not.
- `OnStart` runs again if you reload during Play.
- Changes to the **SDK itself** need an editor restart. `CatSplat.SDK` is loaded once and shared by all contexts.
- **Renaming or removing a script class or a serialized field needs a restart too.** The registration tables are not cleared on reload. Old names stay listed, and an accessor left over from a removed field casts to a type that no longer matches, which can end the process.

## Shipping

The exported player runs C# through the same CoreCLR backend as the editor. The machine it runs on needs a .NET 10 runtime, because the engine does not bundle one. `CatSplat.SDK.dll` and its `runtimeconfig.json` must be beside the game assembly. See [Build-and-Export](Build-and-Export.md).

## Limits and gotchas

- **Nothing stops an endless loop.** `instructionLimit` applies to WebAssembly (Wasmtime fuel) only. A C# script that never returns hangs the editor.
- **No sandbox.** A C# script can read files and open sockets like any program.
- **Type and field lists travel through fixed buffers.** All type names together must fit in 32 KB of JSON, and one instance's fields in 16 KB. Past that the list comes back empty.
- **Not in the SDK although the C table has them:** set or get parent, remove component, and bool component fields.
- `ISystem` and `IComponent` are declared in the SDK, but nothing discovers or calls them.
- `World.Wrap(id)` gives you an `Entity` for any id. It does not check it.

The limits shared by all languages (spawned entities, force, parenting) are listed in [Scripting-Overview](Scripting-Overview.md#limits-and-gotchas).

## Changing this system

| To change | Edit |
|---|---|
| Something scripts can call | See the layer diagram in [Scripting-Overview](Scripting-Overview.md#changing-this-system) |
| Supported `[SerializeField]` types | The generator, `RuntimeBridge.cs`, `IScriptBackend.h`, `CoreClrScriptBackend.cpp`, `ScriptWorld.cpp`, `ScriptComponent.h`, the scene serializer and the Inspector |
| The generated project and IDE files | `Engine/src/script/CSharpIdeTemplates.h` (shared by `CSharpProject.cpp` and `Launcher/src/HubModel.cpp`) |
| Runtime startup | `Engine/src/script/backends/CoreClrScriptBackend.cpp` |

Keep these invariants:

- Field order in `NativeHost.cs` matches `ScriptCAbi.h` exactly. The compiler cannot check it.
- A `[UnmanagedCallersOnly]` method must not let an exception out. That ends the process.
- User code runs only in the collectible context. Static references from `RuntimeBridge` to user types keep an old context alive.

Tests: `tests/test_csharp_coreclr.cpp`, `tests/test_per_project_csharp.cpp`, `tests/test_csharp_ide_lsp.cpp`, `tests/test_script_host_v2.cpp` and the C# cases in `tests/test_animation_fsm.cpp`. Build `Scripting/CatSplat.Scripting.sln` in Release first, or `test_csharp_coreclr.cpp` skips.

## Related pages

- [API-CSharp-SDK](API-CSharp-SDK.md)
- [Scripting-Overview](Scripting-Overview.md)
- [Hub-Launcher](Hub-Launcher.md)
- [Editor](Editor.md)
