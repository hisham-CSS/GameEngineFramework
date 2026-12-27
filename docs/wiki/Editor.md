# Editor

Verified: 2026-12-21 @ 5a3a55d

The editor is the authoring tool for scenes, scripts and builds. It is a Dear ImGui application derived from `MyCoreEngine::Application`, the same base class the shipped player uses. It can run its window on OpenGL or on a native Vulkan swapchain, and it can play the game inside itself.

This page explains how the editor is put together. For how to use each panel, read the [editor manual](../manual/editor.md).

![The editor on the Vulkan renderer](images/editor-vulkan.jpg)

## The whole picture

`EditorApplication` owns the scene tools, the worlds that Play drives, and every panel. A title adds its own panels and game modes through two registration functions, so the editor source never names a game.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    Main["EditorMain.cpp<br/>entry point"] --> App["EditorApplication"]
    App --> UI["EditorImGuiLayer<br/>ImGui on GL or Vulkan"]
    App --> Panels["Built-in panels<br/>Editor/src/panels"]
    App --> Undo["UndoHistory"]
    App --> Worlds["PhysicsWorld, ScriptWorld,<br/>AudioWorld, UIWorld"]
    App --> RHI["RHI device and two<br/>VulkanRayTracingRenderer"]
    App --> Kids["Child processes<br/>dotnet, cmake, AssetCooker"]
    App --> TP["PanelRegistry"]
    App --> GM["GameModeRegistry"]
    Title["Title library under Games/"] -->|"RegisterTitlePanels"| TP
    Title -->|"RegisterTitleGameModes"| GM
```

## Where the code is

| File | Role |
|---|---|
| `Editor/src/EditorMain.cpp` | Entry point and discrete-GPU export symbols |
| `Editor/src/EditorApplication.h` | The class. The next seven files implement it |
| `Editor/src/EditorApplication.cpp` | Startup, the frame, Scene view, menus, scene files, Play, undo, model spawning, asset validation |
| `Editor/src/EditorGameView.cpp` | Game view |
| `Editor/src/EditorSettingsPanels.cpp` | Rendering sections of Settings, and the Information panel |
| `Editor/src/EditorVulkanViewport.cpp` | Device choice, ray traced viewports, OpenGL interop, device loss |
| `Editor/src/EditorScripting.cpp` | Attaching scripts, creating and building C# |
| `Editor/src/EditorBuild.cpp` | Build Settings actions |
| `Editor/src/EditorTitlePreview.cpp` | Preview entities and overlay a title panel asks for |
| `Editor/src/EditorImGuiLayer.h` | ImGui context, theme, and the OpenGL and Vulkan back ends |
| `Editor/src/EditorTitleBar.h` | Custom title bar on Windows, no-op elsewhere |
| `Editor/src/EditorPanel.h` | The seam a title uses to add panels |
| `Editor/src/UndoHistory.h` | Entity snapshots, undo, redo, and the Play snapshot |
| `Editor/src/Subprocess.h` | Child process with a stdout pipe |
| `Editor/src/OsShell.h` | Open in external editor, reveal in file manager, relaunch |
| `Editor/src/ImGuiInputMap.h` | Input polling through ImGui, so detached windows work |
| `Editor/src/panels/` | One class per built-in panel |

## Startup

The renderer is chosen before the window exists, because a GLFW window is created either with an OpenGL context or without one.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Main.h: store arguments"] --> B["Resolve the<br/>working directory<br/>--project, cwd,<br/>or exe folder"]
    B --> C{"--vulkan or --opengl given?"}
    C -->|"yes"| D["Use that"]
    C -->|"no"| E["Read renderBackend<br/>from project.json"]
    D --> F{"Vulkan wanted,<br/>backend registered<br/>and Slang available?"}
    E --> F
    F -->|"yes"| G["Window without a GL context<br/>native Vulkan mode"]
    F -->|"no"| H["OpenGL window"]
    G --> I["Run: device, UI,<br/>scene, worlds"]
    H --> I
```

Two details matter:

- Vulkan is considered only when the build found the Vulkan SDK (`CSE_WITH_VULKAN_IMGUI`, set in `Editor/CMakeLists.txt`). Otherwise the flag is ignored.
- The fallback to OpenGL covers a missing backend or a missing Slang compiler. It does not cover a device or swapchain that fails later. `Run()` then throws `std::runtime_error`, nothing catches it, and the process terminates.

The first scene is, in order: `--scene <path>`, the first argument that is not a flag, `startupScene` from `Exported/project.json`, then `Exported/scene.json`. If it does not load, `createDefaultScene_` builds a camera and a ground plane. The result is shown in **Settings > Editor**.

If the active script backend is C#, the project has `.cs` files and no built assembly, a background `dotnet build` starts by itself.

## One editor frame

`Application::RunLoop` ticks the game and calls one large UI lambda, `drawEditorUi` in `EditorApplication::Run`. The order inside that lambda is deliberate.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Drain a mode's exit request"] --> B["Apply a pending layout file"]
    B --> C["ImGui and ImGuizmo begin"]
    C --> D["Dockspace and menu bar"]
    D --> E["Scene view"]
    E --> F["Information, then Game view"]
    F --> G["Settings"]
    G --> H["Poll jobs: validate, build,<br/>C# build, model loads"]
    H --> I["Title panels and<br/>preview actors"]
    I --> J["Assets, Build Settings,<br/>Hierarchy, Inspector"]
    J --> K["Undo tick, Edit history,<br/>Console, Profiler,<br/>Material Editor"]
    K --> L["Shortcuts, then present"]
```

- **Information is drawn before the Game view** because both renders write the same render statistics. The panel must read the Scene view's numbers.
- **Assets come before the Hierarchy and Inspector** so that a click on an asset takes over the Inspector in the same frame, and an entity click later in the frame takes it back.
- **Jobs are polled whether or not their panel is open.** Closing Build Settings does not stall a build.

In OpenGL mode the engine renders the Scene view into an offscreen target before this lambda runs. The Game view renders from inside the lambda.

## Panels

| Window title | Window menu label | Open by default | Class or function |
|---|---|---|---|
| Scene | Scene View | yes | `DrawViewport` |
| Game | Game View | yes | `DrawGameViewport` |
| Scene Hierarchy | Hierarchy | yes | `SceneHierarchyPanel` |
| Inspector | Inspector | yes | `InspectorPanel` |
| Assets | Assets | yes | `AssetBrowserPanel` |
| Console | Console | yes | `ConsolePanel` |
| Settings | Settings | yes | in `EditorApplication::Run` |
| Information | Information | yes | `DrawInformationPanel` |
| Edit | Edit History | yes | `DrawEditHistory` |
| Build Settings | Build Settings | no | `BuildSettingsPanel` |
| Profiler | Profiler | no | `ProfilerPanel` |
| Material Editor | Material Editor | no | `MaterialEditorPanel` |
| Asset Validation | none, opens on demand | no | in `EditorApplication::Run` |

What the less obvious ones do:

- **Settings** has four tabs: Rendering, Editor, Audio and Engine v2. The last one holds the script backend, C# build buttons, External Script Editor / Roslyn LSP controls, the RHI backend and the ray tracing switch.
- **Assets** shows two trees: the asset index over `Exported/`, and a Scripting tree. It has icon and list views, a search box, and creates C# files and folders. Double-clicking a text or script file opens it in your external editor.
- **Inspector** draws hand-written sections for engine components, then a generic section for every component in `ComponentRegistry` that is not marked `builtinHandled`. See [ECS and scenes](ECS-and-Scene.md).
- **Console** shows `LogSystem` entries. Trace is hidden by default. Clicking an entry that carries an entity selects that entity.
- **Profiler** keeps 120 frames. It can also list render graph passes, but the editor passes a null graph, so that table never appears here.
- **Material Editor** loads and saves `.mat` files and applies the material to the selected entity as an override.

Built-in panels are plain classes. There is no registry for them: `EditorApplication` holds each one as a member and calls its `Draw`. A panel that needs the editor to act returns a small struct, for example `AssetBrowserActions`, instead of calling back.

## Adding panels from a title

A title registers panels through `editor::RegisterTitlePanels`. The title's library sets `CSE_EDITOR_TITLE_PANELS` on whoever links it, so the call compiles only when a title is present.

```mermaid
sequenceDiagram
    participant E as EditorApplication
    participant R as PanelRegistry
    participant P as Title panel
    E->>R: RegisterTitlePanels(registry)
    Note over R: owns the panels, in registration order
    loop every frame
        E->>R: DrawVisible(context)
        R->>R: clear overlay and preview requests
        R->>P: Draw(context, open flag)
        P-->>R: boxes, lines, labels, preview actors
        R-->>E: overlay() and preview()
        E->>E: sync preview entities, draw overlay next frame
    end
```

A panel does not touch the scene. It fills two request objects:

- `ViewportOverlay`: wire boxes, lines and labels in world space, drawn over the Scene view.
- `PreviewSceneRequest`: models to show posed on a given clip and frame. The editor creates real entities for them and removes them before a save, a load, a new scene, or Play.

In this repository the title registers two panels, **Fighter Authoring Studio** and **Combo Prover**, in `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp`. Both start hidden. See [Fighter Studio](Fighter-Studio.md).

The full types are in [Editor extension API](API-Editor.md#panel-extension-seam).

## Edit, Play and Pause

There is no pause state. Play is one flag, `playing_`. Pause is `Application::setPaused`, which freezes game time and can be set in either state.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Edit
    Edit --> Playing: startPlay_
    Playing --> Edit: stopPlay_, same scene<br/>restore the snapshot
    Playing --> Swapped: the game loads<br/>another scene
    Swapped --> Edit: stopPlay_<br/>reload the original file
```

`startPlay_` does the following in order: clear preview actors, cancel an open edit, snapshot the registry, remember the scene path, turn undo recording off, reset the game clock, build physics bodies, compile and start scripts, start audio, enable gameplay.

`stopPlay_` leaves the active game mode first. It then disables gameplay and turns recording back on. If the game changed scene, the original file is reloaded, because the snapshot describes a scene that is no longer there. If that reload fails, the snapshot is restored instead. Otherwise physics, scripts and audio are cleared before the restore, because the restore recreates every entity.

Limits of the snapshot:

- It holds entities only. Lights in the scene settings, post effects and rendering toggles changed during Play stay changed.
- `EntitySnapshot` is a fixed list plus any component in `ComponentRegistry`. A component in neither place is lost on Stop.

Input reaches the game only while Play is on **and** the Game image has keyboard focus. Click the image to give it focus.

## Undo and redo

`UndoHistory` stores the state of an entity before and after each change, not the operation. The same `EntitySnapshot` type serves the Play snapshot.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    W["Widget drag starts"] --> B["beginEdit: capture before"]
    B --> T["touchEdit each frame"]
    T --> C["endEdit: capture after"]
    T -->|"widget disappeared"| K["tickFrame commits it"]
    C --> D{"anything changed?"}
    K --> D
    D -->|"yes"| E["push entry, drop redo tail"]
    D -->|"no"| X["discard"]
    I["Instant change"] --> R["record(mutate)"] --> D
```

- One drag makes one entry. The history keeps 100 entries.
- Deleting an entity records its whole subtree.
- After any undo or redo the editor rebuilds shadow cascades on both renderers and rebuilds script instances.
- Undo is refused during Play.

Two editing paths skip the history: the Animator section of the Inspector writes its fields directly, and **Apply to Selected Entity** in the Material Editor changes the entity's `MaterialOverrides` without a record. Adding or removing the Animator component is recorded.

## Scene view and Game view

| | Scene | Game |
|---|---|---|
| Camera | Free-fly editor camera | The scene's cameras, picked by `CameraDirector` |
| GL renderer | `renderer()` of the application | A second `Renderer`, `gameRenderer_` |
| Ray tracer | `vkRtRenderer_` | `gameVkRtRenderer_` |
| Extras | Gizmo, picking, model drop, title overlay | Aspect lock, camera override, UI input, mode exit button |
| In-game UI | never | only when drawn by OpenGL |

Two renderers exist because shadow cascades are cached per camera. One renderer switching between two cameras would rebuild them every frame. The Game renderer copies sun, exposure and shadow settings from the Scene renderer each frame.

## OpenGL and Vulkan viewports

Each view has a **Vulkan RT** checkbox. What happens when it is ticked depends on the window's own renderer.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["renderVulkanRtViewport_"] --> B{"native Vulkan window?"}
    B -->|"yes"| C["Ray trace to a GPU image<br/>show it through an<br/>ImGui descriptor"]
    B -->|"no, OpenGL window"| D{"Win32 shared memory<br/>interop available?"}
    D -->|"yes"| E["Vulkan writes an image<br/>that GL reads, no copy"]
    D -->|"no"| F["Read pixels back to the CPU<br/>and upload to a GL texture"]
```

- In native Vulkan mode there is no OpenGL context. If the box is not ticked, the view has nothing to show, because the raster renderer is OpenGL only.
- The shared memory path is Windows only. The readback path caps the image at 1280x720.
- Resolution scale runs from 25% to 150% and defaults to 75%.
- If the GPU device is lost, `handleVulkanDeviceLost_` shuts ray tracing down and unticks both views. In an OpenGL window the raster view returns. In a native Vulkan window there is nothing to return to, so restart the editor.

### Changing the renderer

**Settings > Engine v2 > RHI Backend** writes `renderBackend` to `Exported/project.json` and asks for a restart. **Restart Editor** starts a new detached process preserving `--project <dir>` (dropping stale `--vulkan`/`--opengl` flags) and closes this one on Windows and Linux. On other systems the status line asks you to relaunch by hand.

## C# scripts in the editor

```mermaid
sequenceDiagram
    participant U as User
    participant E as Editor main thread
    participant T as Build thread
    participant S as ScriptWorld
    U->>E: Create C# Behaviour or Rebuild
    E->>E: ensure GameScripts.csproj exists
    E->>T: start dotnet build
    T-->>E: exit code and output, stored
    E->>E: pollCSharpBuild_ each frame
    alt success and CSharp is active
        E->>S: SetBackend, Rebuild
        opt playing
            E->>S: Start
        end
    else failure
        E->>E: output goes to the Console
    end
```

- Inside a Hub project, new scripts go to `Exported/Scripts/` and the editor syncs `<ProjectName>.sln`, `CatSplat.SDK.props`, `GameScripts.csproj`, `.vscode/*`, and `.editorconfig`. Inside the engine repository they go to `Editor/src/Exported/Scripts/` (mirrored to the runtime folder) and IDE actions target `Scripting/CatSplat.Scripting.sln`.
- Opening a `.cs` file launches your configured **External Script Editor** with full workspace/solution context so Roslyn LSP IntelliSense resolves `CatSplat.SDK` and `CatSplat.Generators`.
- With **Auto-Rebuild C# on Focus** enabled, returning to the editor window after modifying `.cs` files automatically runs `dotnet build` and hot-reloads scripts.
- Selecting an entity, or dropping a script on it, switches the script backend to match the file type and saves that choice in `project.json`.
- Only one C# build or restore runs at a time. A request made while one is running is dropped, so press **Build C#** again.

The runtime side is in [C# scripting](CSharp-Scripting.md).

## Limits and gotchas

- **Mixed OpenGL Editor + Vulkan RT Game View.** In native Vulkan (`Editor --vulkan`), the Game view composites `UIWorld` HUDs and active game modes directly onto the Vulkan RT texture via `Renderer2D::InitRHI`. When running the **OpenGL** Editor with the Game view's **Vulkan RT** checkbox ticked, HUDs pause while the RT image replaces `gameRenderer_.RenderFrame` (modes that own the screen switch back to OpenGL); run `Editor --vulkan` or untick Vulkan RT to see HUDs.
- **Panels detach into their own OS windows only in OpenGL mode.** `InitVulkan` does not enable multi-viewports.
- **A native Vulkan window cannot rebuild its device in place.** `initRhiProbe_` creates a device but not a swapchain. **Initialize RHI**, or ticking **Vulkan RT** after a device loss, therefore leaves the window without one. Restart instead.
- **Closing the editor waits for a running `dotnet build`.** The destructor joins the thread without stopping the child.
- **Save Scene As moves the current path before the write succeeds.** A failed write leaves the editor pointing at the new path.
- **The custom title bar is Windows only.** Elsewhere the OS title bar stays.
- `Enable Hardware Ray Tracing (RayQuery)` controls second-bounce reflections. It does not turn the ray tracer itself on or off.

## Changing this system

| To change | Touch | Check |
|---|---|---|
| A built-in panel | its class in `Editor/src/panels/`, `PanelVis` and the Window menu in `EditorApplication` | Show All Panels also resets it |
| A title panel | the title's `Editor/` library only | the boundary check in the root `CMakeLists.txt` |
| A component's fields | reflect it, or add an Inspector section and an `EntitySnapshot` member | `tests/test_undo_history.cpp` |
| Play or Stop | `startPlay_`, `stopPlay_` | the `SceneSnapshot` tests |
| Overlay and preview requests | `Editor/src/EditorPanel.h` | `tests/test_fighter_studio.cpp` |

Invariants to keep:

- `Editor/` never names or links a title's internals. The root `CMakeLists.txt` fails the configure step if it does.
- Anything that replaces entities wholesale must force a shadow rebuild on both renderers through `forceAllCSMUpdate_()`.
- A handle that outlives one frame must be checked with `registry.valid` before use. Undo can destroy the entity.
- Long work runs in a child process or a thread and is collected on the main thread.

`EditorApplication` itself has no automated test. Test logic by putting it in a class that does not need a window.

## Related pages

- [Editor extension API](API-Editor.md)
- [Editor manual](../manual/editor.md)
- [Build and export](Build-and-Export.md)
- [Hub launcher](Hub-Launcher.md)
- [Vulkan ray tracing](Vulkan-Ray-Tracing.md)
- [Frame lifecycle](Frame-Lifecycle.md)
