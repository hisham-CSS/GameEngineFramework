# Frame lifecycle

Verified: 2026-12-21 @ 5a3a55d

Every host runs the same main loop. `Application` owns that loop and calls your code at fixed points inside it. This page gives the exact order, explains how time is gated, and shows where the OpenGL and Vulkan paths part ways.

## One loop, two endings

`Application::RunLoop` and `Application::RunLoopVulkan` are thin wrappers. Both call the private `runLoopImpl_`, so everything up to the camera step is shared code. Only drawing and presenting differ.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    T["1 Delta time,<br/>clamped to 0.1 s"] --> C["2 Ask the UI what<br/>it captures"]
    C --> I["3 Poll input, then fly<br/>camera and Quit"]
    I --> J["4 Pump job<br/>completions, 2 ms<br/>budget"]
    J --> S["5 Drain a pending scene swap"]
    S --> G{"6 Gameplay enabled<br/>and no swap?"}
    G -- yes --> F["Fixed steps, then<br/>variable update"]
    G -- no --> L
    F --> L["7 Press-latch bookkeeping"]
    L --> X["8 Scene::UpdateTransforms"]
    X --> A["9<br/>AnimatorSystem::UpdateRegistry"]
    A --> D["10<br/>CameraDirector,<br/>if enabled"]
    D --> B{"Which loop?"}
    B -- RunLoop --> GL["11 RenderFrame, UI<br/>draw, swap buffers"]
    B -- RunLoopVulkan --> VK["11 Host callback<br/>renders and presents"]
    GL --> P["12 Poll window events"]
    VK --> P
    P --> T
```

## Where the code is

| File | What it holds |
|---|---|
| `Engine/src/core/Application.cpp` | `runLoopImpl_`, startup, working-directory resolution |
| `Engine/src/core/Application.h` | Hooks, gates, clocks, timers |
| `Engine/src/core/FrameGate.h` | The one rule that turns real time into game time |
| `Engine/src/core/FixedTimestep.h` | The accumulator |
| `Engine/src/core/SceneLoader.cpp` | What happens inside step 5 |
| `Engine/src/core/Main.h` | `main()`, when a program asks for it |
| `Player/src/PlayerMain.cpp` | The player's wiring |
| `Editor/src/EditorApplication.cpp` | The editor's wiring |

## From process start to the first frame

`main()` is defined in `Main.h` and only exists in the translation unit that defines `MYCE_DEFINE_ENTRY` first. The host's `Run()` then does its own setup.

```mermaid
sequenceDiagram
    participant M as main
    participant A as Application
    participant H as Host Run
    participant L as Loop
    M->>A: SetStartupCommandLine
    M->>A: ResolveStartupWorkingDirectory
    M->>H: CreateApplication, then Run
    alt OpenGL window
        H->>A: InitGL
        A->>A: load GLAD, set vsync, Renderer Setup
    else Vulkan window
        H->>A: InitVulkanWindow
        Note over A: no GL context and no Renderer Setup
    end
    A-->>H: OnContextReady, at most once
    H->>H: load settings and scene, install subsystems
    H->>L: RunLoop or RunLoopVulkan
```

The working directory is chosen before the application object exists, in this order:

1. `--project <dir>` or `--project=<dir>`.
2. The current directory, if it contains `Exported`.
3. The directory of the executable, if that contains `Exported`.
4. Otherwise the current directory is left alone.

## What each step does

1. **Delta time.** Clamped to the range 0 to 0.1 seconds, so a breakpoint or a slow load cannot produce a giant step.
2. **UI capture.** The provider set with `SetUICaptureProvider` returns three flags: `keyboard`, `mouse` and `textInput`.
3. **Input.** The map is polled every frame. If `textInput` is set, pending presses are dropped. If the keyboard is free, `Quit`, `MoveForward`, `MoveRight`, `LookX` and `LookY` drive the window and the fly camera. If the mouse is free and internal camera input is on, holding the right button looks around.
4. **Jobs.** `JobSystem::pumpCompletions(2.0f)` runs finished work's completions on the main thread. This is where decoded models get uploaded.
5. **Scene swap.** The only place a scene is replaced while the loop runs on its own. See below.
6. **Gameplay.** See the next section.
7. **Latches.** A key press survives to the next frame only if a fixed tick was owed and none ran. In every other case it is cleared.
8. **Transforms.** World matrices are resolved from the roots down. This runs in edit mode too.
9. **Animators.** `AnimatorSystem::UpdateRegistry` advances every `AnimatorComponent` and writes its `SkinnedPose`. It gets game time while gameplay is on, and raw time in edit mode, where only animators with `previewInEditMode` advance. See [Animation](Animation.md).
10. **Camera.** With `setRenderFromSceneCamera(true)` the `CameraDirector` poses the application's camera. It uses raw time, so a blend continues while the game is paused.
11. **Draw and present.**
12. **Events.** `glfwPollEvents` runs last, so events reach step 3 of the next frame.

`Quit` only sets the window's close flag. The frame that sees it still finishes.

## Fixed steps and variable updates

All fixed-rate work shares one accumulator, so gameplay, physics and scripts always see the same number of steps. The default step is 1/60 second.

```mermaid
sequenceDiagram
    participant L as Loop
    participant S as FixedTimestep
    participant P as Primary fixed hook
    participant Q as Fixed subscribers
    participant U as Variable hooks
    L->>S: advance with gameDt
    loop while a whole step is available, at most 8
        S->>P: SetFixedUpdate callback
        S->>Q: AddFixedUpdate callbacks in order added
    end
    Note over S: backlog left after 8 steps is dropped
    opt gameDt above zero
        L->>U: SetUpdate callback, then AddUpdate callbacks
    end
```

Both hosts use the slots the same way:

| Slot | Editor and Player put here |
|---|---|
| `SetFixedUpdate` | The active game mode's `FixedTick` |
| `AddFixedUpdate`, first | `InstallPhysics`: the physics step |
| `AddFixedUpdate`, second | `InstallScripting`: script `FixedUpdate` |
| `AddUpdate` | Script update, audio update, and the game mode's `Update` |

The order inside `AddUpdate` differs. The player adds scripting, audio, then the mode. The editor adds the mode before it installs audio.

Use the `Add` functions for anything that is not the game itself. The `Set` functions replace whatever was there.

## Who decides how much game time passes

`GateFrame` is a pure function. It is the only place that turns pause, time scale and focus into game time.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    R["Raw delta time"] --> Q{"Session live?"}
    Q -- yes --> A["gameDt = raw time<br/>input never suppressed"]
    Q -- no --> P{"Paused?"}
    P -- yes --> Z["gameDt = 0"]
    P -- no --> M["gameDt = raw time<br/>x time scale"]
    Z --> S["input suppressed unless<br/>gameplay input is enabled"]
    M --> S
```

A live rollback session owns its own clock, so the host's pause, time scale and focus gates do not apply to it. The rules behind this are T3 and N5 in [DETERMINISM.md](../DETERMINISM.md). The fighter sets the flag from `Games/UntitledFighter/Modes/src/UntitledFighterMode.cpp`. See [Fighter session and netcode](Fighter-Session-and-Netcode.md).

Two gates sit outside `GateFrame` and still win over a live session: `setGameplayEnabled(false)` skips the block, and so does a frame that swapped scenes.

| Control | Effect | Player | Editor |
|---|---|---|---|
| `setGameplayEnabled` | Hooks run or do not run | On | On only between Play and Stop |
| `setGameplayInputEnabled` | Hooks run, but input reads neutral when off | On | Follows focus of the Game surface |
| `setPaused` | Game time is zero | Game decides | Game decides |
| `setTimeScale` | Scales game time | Game decides | Game decides |

## The scene swap boundary

`LoadScene` never replaces a scene while your code is on the stack. It validates the file, queues the path, and returns. Step 5 of the next pass does the work.

```mermaid
sequenceDiagram
    participant G as Game code
    participant L as SceneLoader
    participant O as Observers
    participant R as Loop
    G->>L: LoadScene
    L-->>G: true if the file validates
    Note over R: next frame, step 5
    R->>L: DrainPendingSwap
    L->>O: AllowSceneSwap, any observer may refuse
    L->>O: OnSceneWillUnload
    L->>L: load the file, update transforms
    L->>O: OnSceneDidLoad
    L-->>R: true
    R->>R: reset accumulator, pause, time scale, camera director
    R->>R: force a shadow update
    Note over R: no gameplay this frame, the new scene is drawn once first
```

The editor's own File > Open drains the swap at once from its menu handler, because no game code is holding a view into the registry at that point.

More about the loader is on [ECS and scenes](ECS-and-Scene.md).

## OpenGL and Vulkan compared

The Vulkan loop hands the frame to one callback. The engine does not present for you there.

| | `RunLoop` | `RunLoopVulkan` |
|---|---|---|
| Window | OpenGL 3.3 core context | No client API, so no GL context |
| Scene draw | `Renderer::RenderFrame` | Whatever the callback does |
| `SetSceneRenderTarget` | Honoured, then the backbuffer is cleared | Ignored |
| `SetSkipDefaultSceneRender` | Skips the draw into the scene target | Ignored |
| `Application::SetUIDraw` | Called after the scene | Never called (Editor draws ImGui inside its `RunLoopVulkan` callback) |
| `Renderer::SetUIDraw` | Called by the OpenGL `UIPass` | Host runs the same callback via `Renderer2D::InitRHI` onto the Vulkan output texture |
| Present | `glfwSwapBuffers` | The callback |
| `setVSync` | Sets the swap interval | Stores the flag only |
| `frameSceneRenderMs` | Time in `RenderFrame` | 0 |
| `frameUiMs` | Time in the UI callback | Time in the whole callback |
| `frameSwapMs` | Time in the buffer swap | 0 |

`SetSkipDefaultSceneRender` only matters when a scene render target is set. With no target, the scene is always drawn to the window.

The editor's callback calls its own `drawEditorUi`, which records the panels (including compositing in-game UI and active game modes onto the Vulkan Game View texture) and presents. The player's callback renders the 3D scene via `VulkanRayTracingRenderer`, composites in-game UI documents and active game modes onto `OutputTexture()` through `Renderer2D::InitRHI`, and presents it. See [Vulkan ray tracing](Vulkan-Ray-Tracing.md).

## Shutdown

When the window closes, the loop waits for the job pool and pumps completions until a pump runs none. Completions can submit more jobs, so one pass is not enough. Your scene, asset manager and shaders can be destroyed safely once the loop returns.

## Limits and gotchas

- **A Vulkan player does not fall back once it starts.** OpenGL is chosen up front if the backend or the shader compiler is missing. If device creation fails later, the player exits with an error.
- **Long hitches lose game time.** At most 8 fixed steps run per frame and the rest of the backlog is dropped.
- **`SetFixedUpdate` and `SetUpdate` overwrite silently.**
- **Create no GL object before `InitGL` returns**, and none at all under `RunLoopVulkan`.
- **No camera found?** The near and far planes go back to defaults, so the fly camera is not left with the last scene camera's clip planes.

## Changing this system

- Edit `runLoopImpl_`, never one wrapper. A step added to only one path will drift.
- Keep the swap before gameplay, and transforms after it. Physics write-back, camera follow and shadow dirty tracking all rely on that order.
- Any new rule about game time belongs in `GateFrame`, where `tests/test_frame_gate.cpp` can reach it without a window.
- Tests to run: `tests/test_frame_gate.cpp`, `tests/test_fixed_timestep.cpp`, `tests/test_press_delivery.cpp`, `tests/test_input_map.cpp`, `tests/test_scene_loader.cpp`, `tests/test_job_system.cpp`.
- `runLoopImpl_` itself needs a window, so no test asserts the full order. Read it again after a change.
- Update the diagram here and the one in [the architecture manual page](../manual/architecture.md).

## Related pages

- [Core services](Core-Services.md): input, jobs, camera and settings in detail
- [ECS and scenes](ECS-and-Scene.md): the scene and its loader
- [Rendering (OpenGL)](Rendering-OpenGL.md): what `RenderFrame` does
- [API: core](API-Core.md)
