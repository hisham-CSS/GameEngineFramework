# Core services

Verified: 2026-12-21 @ 5a3a55d

These are the small systems every host and game relies on: logging, background jobs, input, cameras, the path sandbox, project settings, and the two seams through which a title plugs into the hosts. `Application` owns most of them.

## Who owns what

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    App["Application"] --> Win["Window"]
    App --> In["InputMap"]
    App --> Cam["Camera"]
    App --> Dir["CameraDirector"]
    App --> Jobs["JobSystem"]
    App --> Clock["FixedTimestep"]
    App --> Ren["Renderer"]
    App -. "pointer, host owns it" .-> SL["SceneLoader"]
    Host["Editor or Player"] --> SL
    Host --> Modes["GameModeRegistry"]
    Host --> PSet["ProjectSettings"]
    Proc["Whole process"] --> Log["LogSystem"]
    Proc --> CR["ComponentRegistry"]
```

`LogSystem` and `ComponentRegistry` are singletons. Everything else has a clear owner and is passed by reference.

## Where the code is

| File | What it holds |
|---|---|
| `Engine/src/core/Log.h` | `LogSystem` and the `CSE_LOG_*` macros |
| `Engine/src/core/JobSystem.h` | Worker pool with main-thread completions |
| `Engine/src/core/InputMap.h` | Named actions and axes |
| `Engine/src/core/Camera.h` | View and projection |
| `Engine/src/core/CameraDirector.h` | Which camera entity is live, and blends |
| `Engine/src/core/PathSandbox.h` | Checks that a content path stays inside the project |
| `Engine/src/core/ProjectSettings.h` | `project.json` |
| `Engine/src/core/GameMode.h` | Modes a title adds to the hosts |
| `Engine/src/core/TitleFrontEnd.h` | The scene a title boots into |

## Logging

`LogSystem` keeps the latest entries in a ring of 4096, writes them to standard output or standard error, and calls any registered sinks.

```mermaid
sequenceDiagram
    participant C as Any thread
    participant L as LogSystem
    participant S as Sinks
    participant P as Console panel
    C->>L: CSE_LOG_WARN
    Note over L: under the lock: number it, store it, copy the sink list
    L->>L: write one line to stdout or stderr
    L->>S: call each sink on the calling thread
    P->>L: Snapshot, once per frame
```

```cpp
CSE_LOG_INFO("Doors", "opened " + name);
CSE_LOG_ENTITY(MyCoreEngine::LogLevel::Error, "Doors", entity, "no hinge");
```

The entity form lets the editor's Console panel select the entity.

- Warnings and above go to standard error.
- `Fatal` is only a level. It does not stop the program.
- A sink may run on a worker thread. An exception from a sink is swallowed.
- **Not everything goes through it.** Much of the engine, including the scene serializer and the scene loader, still prints with `std::cerr`. Those lines appear in the terminal but not in the Console panel. Use the macros in new code.

## Background jobs

A job has two halves. The work runs on a worker thread. The completion runs later on the main thread, where touching the scene and the GL context is safe.

```mermaid
sequenceDiagram
    participant M as Main thread
    participant Q as JobSystem
    participant W as Worker
    M->>Q: submit work and completion
    W->>Q: take the next job
    W->>W: run the work, no GL and no registry
    W->>Q: queue the completion
    M->>Q: pumpCompletions, once per frame
    Q-->>M: run completions until the budget is spent
```

```cpp
auto text = std::make_shared<std::string>();
app.jobs().submit(
    [text] { *text = ReadWholeFile("Exported/notes.txt"); },  // your function
    [text] { CSE_LOG_INFO("Notes", *text); });
```

- The pool has a third of the hardware threads, at least 1 and at most 4.
- The budget is 2 ms per frame, but at least one completion always runs.
- An exception in the work is logged and the completion still runs. Pass a success flag if the completion needs to know.
- The destructor drops queued jobs and never runs waiting completions.
- Under `RunLoopVulkan` there is no GL context during a completion.

## Input

Game code asks about names, not keys. `InputMap` binds keyboard keys, mouse buttons and gamepad controls to actions and axes.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    K["Keyboard"] --> A["Action, for example Jump"]
    M["Mouse buttons"] --> A
    P["Gamepad 1"] --> A
    P --> X["Axis, for example MoveRight"]
    K --> X
    A --> Lvl["isDown: level"]
    A --> Edge["wasPressed: this frame only"]
    A --> Lat["consumePressed:<br/>latched until served"]
    X --> Val["axis: -1 to 1"]
```

Pick the right query:

| Where you read | Use | Why |
|---|---|---|
| Variable update | `wasPressed` | One edge per rendered frame |
| Fixed update | `consumePressed` | A frame may run no fixed tick, or several. The latch delivers the press exactly once |
| Either | `isDown`, `axis` | Current level |

Everyone who calls `consumePressed` in the same phase gets the same answer. A phase is one fixed step or one variable update. The loop starts phases for you.

`BindDefaultActions` sets these up:

| Name | Kind | Bound to |
|---|---|---|
| `MoveForward` | Axis | W and S, Up and Down, left stick |
| `MoveRight` | Axis | D and A, Right and Left, left stick |
| `LookX`, `LookY` | Axis | Right stick |
| `Jump` | Action | Space, pad A |
| `Quit` | Action | Escape, pad Back |
| `UIConfirm`, `UIBack` | Action | Pad A, pad B |
| `UIPagePrev`, `UIPageNext` | Action | Pad shoulder buttons |
| `UINavUp`, `UINavDown`, `UINavLeft`, `UINavRight` | Action | D-pad and WASD |
| `UINavX`, `UINavY` | Axis | Left stick |

- An unknown name reads as released or 0, with no warning.
- Only the first gamepad is read.
- The editor swaps in its own map so keys work in detached windows. `installInput` destroys the old map, so do not cache a pointer to it.
- The fighter has its own bindings on top of this. See [Fighter modes and presentation](Fighter-Modes-and-Presentation.md).

## Cameras

`Camera` is a plain object with a pose and a lens. `CameraDirector` chooses a camera entity and writes its pose into the application's `Camera`.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> NoCamera
    NoCamera --> Following: a usable camera exists
    Following --> Blending: target changed and<br/>blend time above zero
    Following --> Following: target changed and<br/>blend time is zero
    Blending --> Blending: target changed<br/>again, start from<br/>the current pose
    Blending --> Following: blend finished,<br/>or cut called
    Following --> NoCamera: no usable camera left
    Blending --> NoCamera: no usable camera left
```

- The enabled `CameraComponent` with the highest `priority` wins. Ties go to the lowest entity index.
- `setOverride` beats priority. An override that is not usable is ignored, not cleared.
- Blends are cuts by default. Set a time with `setDefaultBlendSeconds`.
- A blend between perspective and orthographic flips projection halfway.
- The director only runs when `setRenderFromSceneCamera(true)` is set. The player turns it on. The editor's Game view runs its own.
- `Camera::Zoom` is the vertical field of view in degrees.

## Path sandbox

`PathIsContained` answers one question: does this path, taken from content, stay inside the project? Ask it before opening any file named by a scene, a stylesheet, a script or a character file.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Path from content"] --> B{"Absolute, or has a<br/>drive or root?"}
    B -- yes --> X["Refuse"]
    B -- no --> C{"Contains a .. part?"}
    C -- yes --> X
    C -- no --> D["Resolve against the<br/>base, following links"]
    D --> E{"Still under the base?"}
    E -- no --> X
    E -- yes --> F["Accept and return<br/>the full path"]
```

An empty base means the current directory. The file does not have to exist. What counts as absolute depends on the platform. [MAINTENANCE.md](../MAINTENANCE.md) lists the tests that assume Windows.

Prefab files and the models they name do not go through this check. [ECS and scenes](ECS-and-Scene.md) has the details.

## Project settings

`ProjectSettings` is the run-time contract in `Exported/project.json`. A missing file means defaults and is not an error. A file with one wrong type changes nothing and returns false.

| Field | Default | Used for |
|---|---|---|
| `startupScene` | `Exported/scene.json` | What the player boots when nothing else decides |
| `masterVolume` | `1.0` | Clamped to 0 to 1 |
| `startupSceneFromBuild` | `false` | Marks a file written by a build |
| `scriptBackend` | empty | Which script backend to select |
| `renderBackend` | `OpenGL` | `Vulkan` asks for the native Vulkan player |
| `enableRayTracing` | `true` | Ray-traced reflections in the Vulkan renderer. The other ray-traced effects stay on |

The player picks its first scene like this:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A{"Scene named on the<br/>command line?"} -- yes --> B["Boot that scene"]
    A -- no --> C{"Title front end linked?"}
    C -- yes --> D["Boot the title's scene"]
    C -- no --> E["Boot startupScene<br/>from project.json"]
```

`startupSceneFromBuild` does not take part in this choice. The comments in `ProjectSettings.h` and `BuildPipeline.h` say it should put `startupScene` ahead of the title's front end, but `Player/src/PlayerMain.cpp` reads the flag only when it chooses the render backend. A bundle with a title linked boots the title's front end.

`Save` rewrites the whole file, so keys it does not know are lost.

## Title seams

The engine never includes a title's headers. A title defines two functions and sets two compile definitions. The hosts call the functions if the definitions are present.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    subgraph Title["Games/UntitledFighter"]
        FE["TitleFrontEndScene"]
        RM["RegisterTitleGameModes"]
    end
    FE -- "CSE_HOST_TITLE_FRONT_END" --> Player["Player"]
    RM -- "CSE_HOST_TITLE_MODES" --> Player
    RM -- "CSE_HOST_TITLE_MODES" --> Editor["Editor"]
    Player --> Reg["GameModeRegistry"]
    Editor --> Reg
```

An `IGameMode` is a self-contained experience, such as a training match. The registry keeps at most one active.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Idle
    Idle --> Active: Enter succeeds
    Idle --> Idle: Enter fails, Exit<br/>is still called
    Active --> Active: Enter another mode, the<br/>old one exits first
    Active --> Idle: Leave
    Active --> Idle: DrainExitRequest<br/>after requestExit
```

```cpp
class PracticeMode final : public MyCoreEngine::IGameMode {
public:
    const char* DisplayName() const override { return "Practice"; }
    bool Enter(const MyCoreEngine::GameModeContext& ctx, std::string& error) override {
        if (!ctx.scene) { error = "no scene"; return false; }
        return true;
    }
    void FixedTick(float dt) override { (void)dt; /* step the simulation */ }
};
```

- A mode cannot destroy itself. It calls `requestExit()` and the host drains the request at a safe point.
- `Exit` must be safe after a failed `Enter`.
- While `OwnsScreen()` is true, the hosts leave their own UI out and treat the keyboard as taken.

## Limits and gotchas

- In the native Vulkan player, mode drawing and `DrainExitRequest` are never reached. [Frame lifecycle](Frame-Lifecycle.md) explains why.
- `Window::getWidth` and `Window::getHeight` return the size at creation. Use `getFramebufferSize`.
- `EventBus` has no publisher. See [ECS and scenes](ECS-and-Scene.md).
- `LogSystem::ResetForTest` also turns console output off.

## Changing this system

| Change | Watch out for | Tests |
|---|---|---|
| Logging | Sinks run outside the lock on purpose, so a sink may log | `tests/test_log.cpp` |
| Jobs | Shutdown relies on `waitIdle` plus an empty pump | `tests/test_job_system.cpp` |
| Input | Suppression must not eat presses or create edges | `tests/test_input_map.cpp`, `tests/test_press_delivery.cpp` |
| Cameras | Ties break on entity index, not on the raw handle | `tests/test_camera_director.cpp`, `tests/test_ortho_camera.cpp` |
| Sandbox | It must refuse before any file is opened | `tests/test_scene_serializer.cpp` |
| Settings | An absent key must keep its default | `tests/test_scene_serializer.cpp` |
| Modes | The engine must not learn a title's name | `tests/test_fight_mode.cpp` |

## Related pages

- [Frame lifecycle](Frame-Lifecycle.md)
- [API: core](API-Core.md)
- [Build and export](Build-and-Export.md)
- [Writing gameplay](../manual/gameplay-scripting.md): input and hooks, step by step
