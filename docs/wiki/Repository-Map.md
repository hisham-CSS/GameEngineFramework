# Repository map

Verified: 2026-12-21 @ 5a3a55d

Where everything lives, and which directory a change belongs in.

## Top level

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Root["repository root"] --> General["General purpose"]
    Root --> Titles["Titles"]
    Root --> Support["Support"]
    General --> Engine["Engine/"]
    General --> Editor["Editor/"]
    General --> Player["Player/"]
    General --> Launcher["Launcher/"]
    General --> Cooker["Cooker/"]
    General --> Net["Net/"]
    General --> Scripting["Scripting/"]
    Titles --> UF["Games/UntitledFighter/"]
    Support --> tests["tests/"]
    Support --> docs["docs/"]
    Support --> scripts["scripts/, tools/, cmake/"]
    Support --> TP["ThirdParty/, vcpkg-overlays/"]
```

| Directory | Contents | Language |
|---|---|---|
| `Engine/` | The engine shared library. Public surface is `Engine/include/Engine.h`. | C++ |
| `Editor/` | The editor application, plus `Editor/src/Exported/`, the engine's asset root. | C++, GLSL, Slang |
| `Player/` | One source file built into two executables, and the install rules for a shipped game. | C++ |
| `Launcher/` | Cat Splat Hub. `HubModel` is the UI-free half that tests use. | C++ |
| `Cooker/` | The `AssetCooker` command line. | C++ |
| `Net/` | `CseNet`: transports, handshake and the rollback session interface. | C++ |
| `Scripting/` | The C# SDK, its source generator, sample scripts and the WASM export template. | C# |
| `Games/UntitledFighter/` | The fighting game. | C++, JSON, Python |
| `tests/` | One file per test binary. | C++, Python |
| `docs/` | Living documents, decision records, the manual, this wiki, an archive. | Markdown |
| `cmake/` | Two staging scripts that copy assets and DLLs beside the executables. | CMake |
| `scripts/` | CI gates and the Linux build script. | Python, shell |
| `tools/` | Small generators for placeholder art. | Python |
| `resources/` | The application icon. | |
| `ThirdParty/` | `GekkoNet` and `nvrhi` as submodules, and the vendored `comboprover.hpp`. | |
| `vcpkg-overlays/` | A local copy of one vcpkg port whose upstream checksum changed. | |

`out/` holds builds and `Builds/` holds games the editor packaged. Git ignores both.

## Inside `Engine/src`

| Directory | Responsibility | Page |
|---|---|---|
| `Engine/src/core/` | Application loop, scene, serializer, renderer front, input, jobs, log, build pipeline | [Core services](Core-Services.md), [ECS and scenes](ECS-and-Scene.md) |
| `Engine/src/render/` | OpenGL render passes and image-based lighting | [Rendering](Rendering-OpenGL.md) |
| `Engine/src/render2d/` | Batched 2D drawing and fonts | [UI toolkit](UI-Toolkit.md) |
| `Engine/src/rhi/` | Graphics API interface, Vulkan ray tracer, Slang compiler | [RHI](RHI-and-RenderGraph.md), [Vulkan ray tracing](Vulkan-Ray-Tracing.md) |
| `Engine/src/anim/` | Skeletons, clips, the animation state machine | [Animation](Animation.md) |
| `Engine/src/assets/` | GUIDs, index, import settings, cooked formats, packed files | [Asset pipeline](Asset-Pipeline.md) |
| `Engine/src/physics/` | Physics seam and three backends | [Physics and audio](Physics-and-Audio.md) |
| `Engine/src/audio/` | Audio seam | [Physics and audio](Physics-and-Audio.md) |
| `Engine/src/script/` | Script seam, C ABI and four backends | [Scripting overview](Scripting-Overview.md) |
| `Engine/src/ui/` | In-game UI: markup, styles, layout, binding | [UI toolkit](UI-Toolkit.md) |

`Engine/src/core/` mixes several concerns. If you are looking for something and cannot find it, try there first.

## Inside the title

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Assets["Assets/<br/>character JSON, models, menu"] --> Data
    Kernel["Kernel/<br/>integers only"] --> Game["Game/<br/>session, replay, search"]
    Data["Data/<br/>load, validate, prove"] --> Game
    Game --> Presentation["Presentation/<br/>pose to scene"]
    Presentation --> Modes["Modes/<br/>training, versus, HUD"]
    Data --> EditorP["Editor/<br/>Combo Prover, Fighter Studio"]
    Game --> Catalogue["Catalogue/<br/>command line"]
    FrontEnd["FrontEnd/<br/>which scene boots"]
```

The arrows are link dependencies: the Game library links the Kernel and Data libraries. [Fighter overview](Fighter-Overview.md) explains why the split is where it is.

## The three copies of an asset

Editing the wrong copy is the most common false trail in this repository.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Src["Source<br/>Editor/src/Exported<br/>Games/UntitledFighter/Assets"]
    Src -->|"runtime_assets target"| Run["Beside the executables<br/>build/bin/CONFIG/Exported"]
    Src -->|"test staging"| Test["Beside the tests<br/>tests/Exported"]
    Ed["Editor saves"] --> Run
```

- **Edit the source copy.** Subdirectories are re-copied on every build.
- **Top-level `*.json` files are only copied when missing**, because the editor saves over them. An edit to the source `scene.json` does not reach a build that already has one. The build prints `[stage] KEEPING` when the two differ.
- The title's assets are layered over the engine's, and later files win.

## Where does my change go?

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Q1{"Does it mention a fighter,<br/>a hitbox or a move?"} -->|yes| Q2{"Can it change the<br/>outcome of a match?"}
    Q1 -->|no| Q3{"Does a shipped game need it?"}
    Q2 -->|yes| K["Kernel/, as an opt-in field<br/>read by Data/"]
    Q2 -->|no| P["Presentation/, Modes/<br/>or the title's Editor/"]
    Q3 -->|yes| E["Engine/"]
    Q3 -->|no| T["Editor/,<br/>Launcher/ or<br/>Cooker/"]
```
