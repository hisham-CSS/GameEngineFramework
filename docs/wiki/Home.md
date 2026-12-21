# Cat Splat Engine

Verified: 2026-12-21 @ 5a3a55d

Cat Splat Engine is a C++17 game engine with an editor, a standalone player, a project launcher and C# scripting. It renders through OpenGL 3.3 or through a Vulkan 1.3 hardware ray tracer. Its first title, **Untitled Fighting Game**, is a deterministic rollback fighter whose characters are plain data files that a published combo prover can analyse.

This wiki explains how the engine works today and how to change it. It is written for people who have never opened the code.

![The editor running on Vulkan, with the sample platformer scene open](images/editor-vulkan.jpg)

## Pick a starting point

| You want to | Read |
|---|---|
| Build it and run it | [Getting started](../manual/getting-started.md), then [Build system and CI](Build-System-and-CI.md) |
| Understand the whole engine in ten minutes | [Architecture overview](Architecture-Overview.md) |
| Find where something lives | [Repository map](Repository-Map.md) |
| Write a game in C# | [C# scripting](CSharp-Scripting.md) and the [C# SDK reference](API-CSharp-SDK.md) |
| Look up a class | The API pages in the sidebar |
| Fix a bug or add a feature | [Contributing](Contributing.md), then [Recipes](Recipes.md) |
| Understand the fighting game | [Fighter overview](Fighter-Overview.md) |

## The engine in one picture

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    subgraph Tools["Programs you start"]
        Hub["Launcher<br/>(Cat Splat Hub)"]
        Editor["Editor"]
        Player["Player / PlayerDebug"]
        Cooker["AssetCooker"]
    end
    subgraph EngineLib["Engine shared library"]
        Core["Core<br/>loop, input, jobs, log"]
        Scene["ECS and scenes"]
        Render["Rendering<br/>OpenGL and Vulkan RT"]
        Sim["Physics, audio, animation"]
        Script["Scripting<br/>Lua, C#, WASM"]
        UI["UI toolkit and 2D"]
        Assets["Assets"]
    end
    subgraph Title["Games/UntitledFighter"]
        Modes["Game modes"]
        Kernel["Deterministic kernel"]
    end
    Net["Net<br/>rollback session"]

    Hub -->|starts| Editor
    Hub -->|starts| Player
    Editor -->|spawns| Cooker
    Editor --> EngineLib
    Player --> EngineLib
    Cooker --> EngineLib
    Editor --> Modes
    Player --> Modes
    Modes --> EngineLib
    Modes --> Kernel
    Modes --> Net
```

Two rules explain most of the structure:

1. **A title may depend on the engine. The engine may never depend on a title.** CMake checks this at configure time.
2. **Third-party libraries stay behind seams.** Jolt, PhysX, Lua, .NET, Wasmtime, NVRHI and GekkoNet are each reached through an interface the engine owns. See [Backend seams](Backend-Seams.md).

## What it looks like

| Sample platformer on OpenGL | The same scene on Vulkan |
|---|---|
| ![Platformer scene in the OpenGL player](images/platformer-opengl.jpg) | ![The same scene, ray traced](images/platformer-vulkan.jpg) |
| `PlayerDebug.exe Exported/scene.json --opengl` | `PlayerDebug.exe Exported/scene.json --vulkan` |

| Cat Splat Hub | The title's front end |
|---|---|
| ![The Hub launcher with project templates](images/hub.jpg) | ![The fighting game main menu](images/fighter-menu.jpg) |
| `Launcher.exe` | `PlayerDebug.exe` |

## Where each kind of fact lives

The repository keeps one home per fact, so that two copies cannot disagree.

| Question | Home |
|---|---|
| How does this system work? What is this function? | This wiki |
| How do I use the editor, UI markup, physics and so on, step by step? | [Manual](../manual/index.md) |
| What is done, in flight and next? | [Roadmap](../ROADMAP.md) |
| Why is it built this way? | [Architecture decisions](../ARCHITECTURE.md) and the [decision records](../adr/README.md) |
| What must the simulation never do? | [Determinism](../DETERMINISM.md) |
| How is code written here? | [Style guide](../STYLE.md) |
