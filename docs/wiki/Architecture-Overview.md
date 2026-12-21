# Architecture overview

Verified: 2026-12-21 @ 5a3a55d

This page is the map. It shows the programs, the libraries they link, the path data takes through a running game, and the rules that keep the parts separate. Each section links to the page with the detail.

## Programs and processes

Five executables come out of the build, plus one test binary per test file.

| Target | Output | Role |
|---|---|---|
| `Launcher` | `Launcher.exe` | Cat Splat Hub: creates and lists projects, starts the editor or player with the right flags. Does not link `Engine`. |
| `Editor` | `Editor.exe` | The authoring tool. |
| `PlayerDebug` | `PlayerDebug.exe` | The game with a console window. |
| `PlayerShipping` | `Player.exe` | The same source, no console, defines `MYCE_SHIPPING=1`. |
| `AssetCooker` | `AssetCooker.exe` | Headless asset work. Never creates a GL context. |

They run as separate processes and talk through command lines, files and standard output. There is no shared memory or socket between them.

```mermaid
sequenceDiagram
    actor Dev as Developer
    participant Hub as Launcher
    participant Ed as Editor
    participant Cook as AssetCooker
    participant Net as dotnet
    participant CM as cmake
    participant Pl as Player bundle
    Dev->>Hub: open a project
    Hub->>Ed: start with --project and a renderer flag
    Ed->>Net: build the project's C# scripts
    Net-->>Ed: exit code and compiler output
    Ed->>Cook: validate assets
    Cook-->>Ed: OK, WARN, ERR and DONE lines
    Dev->>Ed: Build
    Ed->>CM: build and install a player
    CM-->>Pl: a folder that runs on its own
```

## Library layers

An arrow means "links". Everything points down or sideways, never up from the engine into a title.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    Editor["Editor"] --> Engine
    Editor --> UFE["UntitledFighterEditor"]
    Editor --> UFM["UntitledFighterModes"]
    Player["PlayerDebug, PlayerShipping"] --> Engine
    Player --> UFM
    Player --> UFF["UntitledFighterFrontEnd"]
    Cooker["AssetCooker"] --> Engine
    Launcher["Launcher"] --> LM["LauncherModel"]

    UFF --> Engine
    UFM --> Engine
    UFM --> Pres["UntitledFighterPresentation"]
    UFM --> CseNet
    UFM --> CseGame
    Pres --> CseGame
    UFE --> CseData
    CseGame --> CseData
    CseGame --> CseKernel["CseKernel<br/>links nothing"]
    CseData --> CP["ComboProver<br/>header only"]
    CseNet["CseNet"] --> Gekko["GekkoNet"]

    Engine["Engine<br/>shared library"] --> Backends["Isolated backend libraries"]
```

`CseKernel` links nothing at all, and its own `CMakeLists.txt` stops the configure step if that changes. That is what makes the simulation's results identical on every machine: it cannot reach anything that behaves differently.

### Inside `Engine`

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    subgraph Core["core/"]
        App["Application"]
        Rend["Renderer"]
        Scn["Scene"]
        Mode["GameModeRegistry"]
    end
    App --> Rend
    App --> Loader["SceneLoader"]
    App --> Jobs["JobSystem"]
    App --> Input["InputMap"]
    App --> Dir["CameraDirector"]
    Loader --> Ser["SceneSerializer"]
    Ser --> Scn
    Ser --> AM["AssetManager"]
    Rend --> Pipe["render/ passes"]
    Pipe --> Scn
    Rend --> R2D["render2d/"]
    UIW["ui/ UIWorld"] --> R2D
    PW["physics/ PhysicsWorld"] --> Scn
    SW["script/ ScriptWorld"] --> Scn
    AW["audio/ AudioWorld"] --> Scn
    VK["rhi/<br/>VulkanRayTracingRenderer"] --> Scn
```

`Application` owns the window, input, clock and main loop. `Renderer` only renders. The four "worlds" (physics, script, audio, UI) each walk the scene's registry and drive one subsystem.

## Two rendering paths

This is the part of the engine that most often surprises a newcomer. OpenGL and Vulkan are not two backends of one renderer. They are two renderers that read the same scene.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    Scene["Scene<br/>transforms, models,<br/>lights, materials"]
    Scene --> GL["Renderer<br/>raster pass chain in GLSL"]
    Scene --> VK["VulkanRayTracingRenderer<br/>ray tracing in Slang"]
    GL --> GLWin["OpenGL window"]
    VK --> VKWin["Vulkan swapchain window"]
    VK --> Interop["shared texture"]
    Interop --> GLEd["OpenGL editor viewport"]
```

`--opengl` and `--vulkan` choose the path at start-up. **The in-game UI and the title's game modes draw only through the OpenGL `Renderer`.** On Vulkan the scene appears but menus, HUD and modes do not, and nothing is logged. Run the fighting game with `--opengl`.

 A change to how something looks usually has to be made in both. [Rendering (OpenGL)](Rendering-OpenGL.md) covers the first, [Vulkan ray tracing](Vulkan-Ray-Tracing.md) the second, and [RHI and render graph](RHI-and-RenderGraph.md) the layer underneath the Vulkan path.

## From a file to a pixel

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    SJ["scene.json"] --> SS["SceneSerializer"]
    SS --> REG["EnTT registry"]
    MODEL["model and texture files"] --> AM["AssetManager"]
    AM --> REG
    CS["C#, Lua or WASM script"] --> SW["ScriptWorld"]
    SW -->|writes transforms<br/>and velocities| REG
    PH["PhysicsWorld"] <-->|bodies and transforms| REG
    REG --> UT["Scene::UpdateTransforms"]
    UT --> CULL["cull and batch"]
    CULL --> DRAW["OpenGL passes or Vulkan RT"]
    CXML[".cxml and .cstyle"] --> UIW["UIWorld"]
    UIW --> DRAW
```

The registry is the meeting point. Systems do not call each other. They read and write components, and the order in which they run is set by the main loop, described in [Frame lifecycle](Frame-Lifecycle.md).

## The fighting game keeps its state outside the registry

For the title, the registry is output only. The authoritative match state is a fixed-size block of integers called `GameState`, advanced by one pure function. The registry is redrawn from it.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Pad["pads, network, replay"] --> Sess["FightSession or ISession"]
    Sess -->|"inputs for one tick"| Simf["Simulate"]
    Simf --> GS["GameState"]
    GS -->|"copied to roll back"| Sess
    GS --> PS["PoseSelect and FightScene"]
    PS -->|"one way"| REG["EnTT registry"]
    REG --> Draw["renderer"]
```

Nothing on the right-hand side is ever read back into the simulation. That is why the engine can use floats, threads and a GPU freely without risking a desync. The reasoning is decision D1 in [Architecture](../ARCHITECTURE.md), and the rules are in [Determinism](../DETERMINISM.md).

## The rules, and what enforces them

| Rule | Enforced by |
|---|---|
| The engine never links a title's internals | `FATAL_ERROR` in the root `CMakeLists.txt` |
| The kernel links nothing | `FATAL_ERROR` in `Games/UntitledFighter/Kernel/CMakeLists.txt` |
| `gekkonet.h` reaches one source file | `PRIVATE` link plus a check in `Net/CMakeLists.txt` |
| No fast-math flag in any build file | `scripts/check_determinism_flags.py`, in CI |
| Documentation paths and links resolve | `scripts/check_docs.py`, in CI |
| Every public header is in the API reference, and every documented name exists | `scripts/wiki.py check`, in CI |

## Related pages

- [Repository map](Repository-Map.md)
- [Backend seams](Backend-Seams.md)
- [Fighter overview](Fighter-Overview.md)
