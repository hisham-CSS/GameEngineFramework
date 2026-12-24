# Engine Architecture

Verified: 2026-12-21 @ 5a3a55d

Cat Splat Engine is a C++17 engine built as a shared library (`Engine.dll`) with several thin executables linked against it. `ProjectSettings::renderBackend` defaults to OpenGL 3.3 in code, while the checked-in `Editor/src/Exported/project.json` selects the Vulkan ray tracing renderer (`--opengl` and `--vulkan` override at launch). This page explains what those executables are, how the engine splits responsibilities between `Application` and `Renderer`, exactly what happens in one frame, how the render passes are chained, where EnTT fits, and how the DLL boundary is drawn.

Read this before you write your own `Application` subclass or add a render pass. The wiki has the wider picture: [Architecture overview](../wiki/Architecture-Overview.md) for the library layers, [Frame lifecycle](../wiki/Frame-Lifecycle.md) for both render loops, and [API: core](../wiki/API-Core.md) for signatures.

---

## The executables

Everything is declared in the top-level `CMakeLists.txt`. It adds eight subdirectories in dependency order — `ThirdParty`, `Net`, `Games/UntitledFighter`, `Engine`, `Editor`, `Launcher`, `Player`, `Cooker` (plus `tests` when `ENABLE_TESTS` is on) — of which four produce programs. The `Player` directory builds **two** executables from one source file, so there are five programs in total.

`Games/UntitledFighter` is a **title**, not part of the engine: a title may depend on the engine and never the reverse, and the root file enforces that direction with a configure-time boundary check over every general-purpose target. Delete that one `add_subdirectory` line and what is left is a general engine. See [The Fighting-Game Core](fighting-core.md).

| Target | Output | Subsystem | Purpose |
|---|---|---|---|
| `Editor` | `Editor.exe` | console | The authoring tool. Links `Engine` plus `imgui` and `imguizmo`. Renders the scene into an offscreen target shown in its Scene panel. |
| `PlayerDebug` | `PlayerDebug.exe` | console | The standalone game, with a terminal attached so `std::cout` logs are visible during development. |
| `PlayerShipping` | `Player.exe` | `WIN32` (no console) | The same source as `PlayerDebug`, built with `MYCE_SHIPPING=1` and `OUTPUT_NAME "Player"`. This is what gets packaged. |
| `Launcher` | `Launcher.exe` | console | Cat Splat Hub: manages projects and engine installs, and starts the other programs. Does not link `Engine`. See [Hub launcher](../wiki/Hub-Launcher.md). |
| `AssetCooker` | `AssetCooker.exe` | console | Headless asset work. Links `Engine` but **never initializes GL** — every operation is CPU-only. Spawned by the editor as a child process. |

All five targets write into the same `build/bin/<Config>` directory, so those that link the engine share one `Engine.dll` and one `Exported/` asset folder. That is deliberate: a scene saved from the editor is immediately runnable by the player with no copy step.

### Editor and cooker are coupled

`CMakeLists.txt` declares `add_dependencies(Editor AssetCooker)`. The editor spawns `AssetCooker.exe` at runtime (the Validate button), so building the editor must refresh the cooker too — otherwise a dev-loop build ships a new editor next to a stale or missing cooker.

### The player is built twice on purpose

`PlayerShipping` uses the Windows subsystem so no console window appears. Because the engine's entry point is a plain `main()` (see `Engine/src/core/Main.h`), MSVC needs `/ENTRY:mainCRTStartup` to link — that link option is set in `Player/CMakeLists.txt`.

**Gotcha:** a shipping player has no console, so a startup failure would be a silent instant exit. `Player/src/PlayerMain.cpp` routes fatal messages through a `MessageBoxA` when `MYCE_SHIPPING` is defined. If you add new startup failure paths, use the same `fatal()` helper.

### The AssetCooker protocol

`Cooker/src/CookerMain.cpp` documents a line-oriented stdout protocol the editor parses:

```
OK   <path>            per file with no findings (verbose mode only)
WARN <path>: <reason>
ERR  <path>: <reason>
DONE models=<n> textures=<n> warnings=<n> errors=<n>
```

Exit code `0` = clean (warnings allowed), `1` = errors found, `2` = bad usage. Those lines belong to `AssetCooker validate <assetRoot>`. Two more commands, `cook <assetRoot> <outDir> [--profile desktop|handheld|web]` and `pack <cookedDir> <out.pak>`, print their own `DONE` line. See [Asset pipeline](../wiki/Asset-Pipeline.md).

**Important:** validation *fails closed*. A typo'd root or wrong working directory reports `ERR` and exits `2` rather than scanning zero assets and claiming success.

---

## Application vs Renderer

The single most important structural rule in this engine:

- **`Application`** (`Engine/src/core/Application.h`) owns the window, input, camera, camera director, job system, timing, and the main loop.
- **`Renderer`** (`Engine/src/core/Renderer.h`) *only renders*. It owns the render-pass pipeline, the HDR targets, and render settings (sun, shadows, IBL, exposure). It has no window, no input, no clock of its own.

The header comments state this explicitly:

```c++
// Owns the application side of the engine: window, input, camera, timing,
// and the main loop. The Renderer it owns only renders. Apps (Editor,
// Player) subclass this, do their setup in Run(), then call RunLoop().
class ENGINE_API Application
```

```c++
// Render-only: owns the render-pass pipeline, HDR targets, and render
// settings (sun, shadows, IBL, exposure). The window, input, camera,
// timing, and main loop live in Application.
class ENGINE_API Renderer
```

An app subclasses `Application`, implements the pure virtual `Run()`, does its setup there, and calls `RunLoop()`.

A Vulkan app passes `noClientApi = true` to the `Application` constructor, calls `InitVulkanWindow()` instead of `InitGL()`, and calls `RunLoopVulkan(scene, callback)`. The callback renders and presents. No GL context exists in that mode, and `renderer()` is never set up.

### Writing an app

```c++
#include "Engine.h"

class MyApplication : public MyCoreEngine::Application {
public:
    MyApplication() : Application(1280, 720, "My Game") {}

    void Run() override {
        using namespace MyCoreEngine;

        InitGL();   // loads GLAD, sets up the renderer, fires OnContextReady

        AssetManager assets;
        Shader shader("Exported/Shaders/vertex.glsl", "Exported/Shaders/frag.glsl");
        if (!shader.isValid()) return;

        Scene scene;
        SceneSerializer serializer(scene, assets);
        serializer.Load("Exported/scene.json");

        scene.UpdateTransforms();
        setRenderFromSceneCamera(true);

        RunLoop(scene, shader);   // returns when the window closes
    }
};

MyCoreEngine::Application* MyCoreEngine::CreateApplication() {
    return new MyApplication();
}

#define MYCE_DEFINE_ENTRY
#include "../src/core/Main.h"
```

`Main.h` only emits `main()` when `MYCE_DEFINE_ENTRY` is defined before including it — exactly one translation unit in your program should do that. Before it creates the application, `main()` picks the working directory with `Application::ResolveStartupWorkingDirectory`: `--project <dir>` first, then the current directory if it holds `Exported`, then the executable's directory if that does.

### Application setup order

`InitGL()` must be called once before `RunLoop()`. It:

1. Loads GLAD via `EnsureGLADLoaded()` (throws `std::runtime_error` on failure).
2. Applies the current vsync setting.
3. Calls `renderer_.Setup(w, h)` with the framebuffer size.
4. Installs the window user pointer and the scroll callback.
5. Sets the window-manager icon from the staged `Exported/Icon/icon.png` (`TrySetWindowIconFromFile`, best-effort — a missing or undecodable file just means no icon). On Windows the exe's own resource (`resources/app.rc`, named `GLFW_ICON`) already covers this; on Linux this call is the only mechanism.
6. Fires the `OnContextReady` hook (apps init ImGui / create GL objects here), guarded by `readyFired_` so it fires at most once.

**Important:** create no `Shader`, `Model`, or other GL object before `InitGL()` returns. The editor asserts `glfwGetCurrentContext() != nullptr` right after it.

**Gotcha:** there is deliberately *no* framebuffer-size callback. `Renderer::RenderFrame` tracks its own output size every frame and resizes the HDR pipeline itself.

### Application hooks

| Setter | Signature | When it runs |
|---|---|---|
| `SetOnContextReady(fn)` | `void()` | Once, at the end of `InitGL()` or `InitVulkanWindow()` |
| `SetFixedUpdate(fn)` | `void(float dt)` | Once per fixed step. **Overwrites** the previous one |
| `AddFixedUpdate(fn)` → `TickHandle` | `void(float dt)` | After the primary slot, in registration order |
| `RemoveFixedUpdate(handle)` | — | Removes a subscriber |
| `SetUpdate(fn)` | `void(float dt)` | Once per frame, variable step. **Overwrites** the previous one |
| `AddUpdate(fn)` → `TickHandle` | `void(float dt)` | After the primary variable slot, in registration order (scripting and audio use this, so the editor and the player tick per-frame scripts at the same point in the loop) |
| `RemoveUpdate(handle)` | — | Removes a variable-rate subscriber |
| `SetUIDraw(fn)` | `void(float deltaTime)` | Every frame, after the 3D render. `RunLoop` only: `RunLoopVulkan` never calls it |
| `SetUICaptureProvider(fn)` | `Application::UICapture()` | Every frame, at the top of the loop, before input is applied. Returns a struct of `{keyboard, mouse, textInput}` — `keyboard` gates the built-in fly camera's keys and the `Quit` action, `mouse` gates its mouse-look (when `internalCameraInput_` is on), while `textInput` is the narrow "a text widget has focus" signal that clears press latches so gameplay keys don't fire while typing |

**Important:** use `AddFixedUpdate`, not `SetFixedUpdate`, for engine subsystems. The header spells out why:

> Physics needs this: `SetFixedUpdate` is already owned by the game's gameplay hook, and silently replacing it would delete the game. Ordering matches Unity's: gameplay applies forces on the tick, then the simulation integrates them.

### Presentation and gating knobs

```c++
void  setGameplayEnabled(bool on);        // false = fixed/variable hooks don't tick
void  setGameplayInputEnabled(bool on);   // false = hooks still tick, but read nothing
void  setRenderFromSceneCamera(bool on);  // render through CameraDirector, not the fly cam
void  setInternalCameraInput(bool on);    // false = app drives the camera itself
void  setVSync(bool on);
void  resetGameClock();                   // drop the accumulated partial fixed step
void  setFixedTimestepHz(float hz);
void  setTimeScale(float s);
void  setPaused(bool p);
void  SetSceneRenderTarget(RenderTarget* target); // null = straight to backbuffer
```

The Player leaves `gameplayEnabled` on (it defaults to `true`); the editor calls `setGameplayEnabled(false)` at startup and flips it on only between Play and Stop, so gameplay never mutates the edit-mode scene.

The two gating knobs are independent axes. `gameplayInput` (also `true` by default, also left alone by the Player) decides whether the ticking hooks *see* anything: while it is off, `InputMap::isDown`/`wasPressed`/`wasReleased` return `false` and `axis()` returns `0`, so the game simulates but reads nothing. Suppression is scoped to the gameplay block alone — it is switched on immediately before the fixed/variable hooks and off immediately after (`input_->setSuppressed(gate.suppressGameplayInput)`), so the editor's fly-camera and UI reads, which happen outside that window, keep working. The editor drives this knob from Game-**surface** focus, not panel focus — `setGameplayInputEnabled(playing_ && gameSurfaceFocused_)` — and forces it off at startup, when the Game panel is hidden or collapsed, and on Stop. That is what lets you fly the Scene view around a scene that is still playing, and keeps a Space typed into the `Blend` field from also jumping the player.

`SetSceneRenderTarget` is how the editor gets the 3D scene into its Scene panel. **The UI callback always draws to the window backbuffer**, regardless of this setting.

---

## The frame: `Application::RunLoop`

This is the exact per-frame order in `Engine/src/core/Application.cpp`. `RunLoop` and `RunLoopVulkan` share one implementation, `runLoopImpl_`, and differ only from the render step on. Anything that depends on ordering — camera lag, physics/gameplay interleaving, transform staleness — is decided here.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["updateDeltaTime_<br/>(clamped to 0.1s)"] --> B["UI capture query"]
    B --> C["input_->update()"]
    C --> D["default camera / Quit<br/>(if not captured)"]
    D --> E["handleMouseLook_ (if not<br/>captured and internal input<br/>on)"]
    E --> F["jobs_.pumpCompletions(2.0f)"]
    F --> F2["sceneLoader_->DrainPendingSwap()"]
    F2 --> G{"gameplayEnabled_<br/>and not swapped?"}
    G -- yes --> H["fixedStep_.advance:<br/>fixedUpdate_ then<br/>subscribers"]
    H --> I["update_(gameDt) +<br/>updateSubscribers_"]
    G -- no --> P
    I --> P["press-latch test (ALWAYS<br/>runs): clearPressLatches<br/>unless a tick is owed"]
    P --> J["scene.UpdateTransforms()"]
    J --> J2["AnimatorSystem::UpdateRegistry"]
    J2 --> K["director_.Update (if<br/>renderFromSceneCamera_)"]
    K --> V{"RunLoopVulkan?"}
    V -- yes --> VR["host callback<br/>renders and presents"]
    VR --> O
    V -- no --> L["renderer_.RenderFrame --<br/>timed as sceneRenderMs_"]
    L --> M["uiDraw_(deltaTime_) --<br/>timed as uiMs_"]
    M --> N["window_.swapBuffers() --<br/>timed as swapMs_"]
    N --> O["window_.pollEvents()"]
    O --> A
```

Step by step:

1. **`updateDeltaTime_()`** — `deltaTime_` is `glm::clamp(now - last, 0.0f, 0.1f)`. The clamp stops a stall (debugger break, window drag, load hitch) producing a giant step that teleports the camera.
2. **UI capture query** — if a `UICaptureProvider` is installed, `captureFn_()` returns a `UICapture` (`Engine/src/core/Application.h`) carrying **three** flags — `keyboard`, `mouse`, `textInput` — unpacked into the locals `capK`, `capM` and `typing`. `capK`/`capM` gate the built-in fly camera and Quit (steps 4 and 5). `typing` is the narrow "a text widget has focus" signal: immediately after `input_->update()` it runs `input_->clearPressLatches()`, so a space typed into the Inspector's Name field or a script-path field cannot also fire the game's `Jump`. It is deliberately **not** `capK` — the editor sets `keyboard` whenever the Scene viewport is not focused, which is true the entire time the Game panel has focus, so clearing on `capK` threw away every press at exactly the moment the game deserved one.
3. **`input_->update(window)`** — polled *every* frame so edge states stay coherent. Only the *application* of the default camera/Quit behaviour is skipped when the UI captures keys.
4. **Default camera + Quit** — when `!capK`: `Quit` closes the window, `MoveForward`/`MoveRight` axes move `camera_`, and gamepad `LookX`/`LookY` feed `ProcessMouseMovement`.
5. **`handleMouseLook_()`** — when `!capM && internalCameraInput_`. Right mouse button held = cursor disabled + mouse-look.
6. **`jobs_.pumpCompletions(2.0f)`** — finalizes completed background work (asset decodes) on the main thread, with the GL context current in `RunLoop`. `RunLoopVulkan` has no context. The 2 ms budget keeps a burst of finished jobs from hitching a frame.
6b. **`sceneLoader_->DrainPendingSwap()`** — the scene swap point, and the only one. A `LoadScene` request made anywhere in the previous frame is serviced here: input has been polled, GL finalises are done, no subsystem is mid-tick, and `UpdateTransforms`, the camera director and `RenderFrame` have not run yet, so nothing downstream is holding a handle into the scene about to be replaced. When a swap happens the frame is marked, `fixedStep_.reset()` drops the accumulated `dt` (which was accumulated while the *old* scene was up — for a slow load, an arbitrarily large step for brand-new physics bodies to resolve), and `paused_`/`timeScale_` return to their defaults so a scene entered from a paused or slowed-down one does not open frozen. The camera director is reset and a shadow update is forced. See [Changing scene at runtime](scenes-and-shipping.md#changing-scene-at-runtime).

7. **Game update**, only when `gameplayEnabled_` **and no swap happened this frame** — a fresh scene is rendered once before it is simulated:
   - `gameDt` comes from `GateFrame(deltaTime_, paused_, timeScale_, gameplayInput_, sessionLive_)` (`Engine/src/core/FrameGate.h`): `paused_ ? 0 : deltaTime_ * timeScale_`, or the raw `deltaTime_` while a mode's rollback session is live ([DETERMINISM.md](../DETERMINISM.md) T3)
   - `fixedStep_.advance(gameDt, ...)` runs `fixedUpdate_` then every `fixedSubscribers_` entry per step. **One accumulator drives both**, so gameplay and physics always see the same step count and can never drift apart.
   - `update_(gameDt)` runs once, only if `gameDt > 0.f`, inside its own `input_->beginInputPhase()` (the variable-rate consumption phase), and is followed by every `updateSubscribers_` entry registered with `AddUpdate`, in registration order. Both hosts install scripting and audio there, so `ScriptWorld::Update` and the audio tick run at the *same* point in the loop in the editor and in the shipped player.
   - The whole block is bracketed by `input_->setSuppressed(gate.suppressGameplayInput)` / `setSuppressed(false)` — `!gameplayInput_`, or never while a session is live (N5) — scoped to the gameplay hooks only — the fly-camera block above has already read the same map, so the editor's Scene view keeps flying while the running game reads neutral (every query returns released/0 and `consumePressed` neither reports nor consumes; polling continues underneath, so unsuppressing produces no spurious edge). The editor drives this with `setGameplayInputEnabled(playing_ && gameSurfaceFocused_)` — panel focus is not enough, the game *surface* must have it.

7b. **Press-latch bookkeeping** — immediately after the block, a press latch survives only when a fixed tick was owed but none ran (`gameplayEnabled_ && !gate.suppressGameplayInput && hasFixedConsumers && gameDt > 0.f && fixedSteps == 0`); otherwise `input_->clearPressLatches()` drops it, so a key pressed while paused, in edit mode, or with the Game view unfocused can never fire later. This runs on **every** frame, including the ones that skip the gameplay block entirely — which is exactly the case the latch has to be cleared for, and why the diagram routes both branches of the decision through it.

8. **`scene.UpdateTransforms()`** — unconditional. Runs even in edit mode.
8b. **`AnimatorSystem::UpdateRegistry(...)`** — advances every `AnimatorComponent` and writes its `SkinnedPose`. It gets `gameDt` while gameplay is enabled. In edit mode it gets the raw `deltaTime_`, and only animators with `previewInEditMode` advance. See [Animation](../wiki/Animation.md).
9. **Camera director** — only when `renderFromSceneCamera_`. Placed *after* `UpdateTransforms` so camera entities' world matrices are current and the view tracks gameplay with **no frame lag**.
10. **`renderer_.RenderFrame(...)`** — `RunLoop` only; under `RunLoopVulkan` the host callback replaces steps 10 to 12. Draws into `sceneTarget_->fbo()` if a render target is set (then the backbuffer is cleared for the UI; `SetSkipDefaultSceneRender(true)` skips the draw but not the clear), otherwise straight to the window framebuffer.
11. **`uiDraw_(deltaTime_)`** — the UI callback, after the 3D draw.
12. **`window_.swapBuffers()`**.
13. **`window_.pollEvents()`** — note this happens at the *end* of the iteration, after the swap.

**Gotcha (camera fallback):** when `renderFromSceneCamera_` is on and `director_.Update(...)` returns `false` (no usable camera), `RunLoop` restores `camera_.NearClip = Camera::NEAR_DEFAULT` and `camera_.FarClip = Camera::FAR_DEFAULT`. The director writes the last scene camera's clip planes into `camera_`, and something like near=2 / far=60 would otherwise corrupt the free-fly fallback view for the rest of the session.

**Gotcha (camera input ignores pause):** camera and editor input above the game-update block deliberately ignore `paused_` and `timeScale_`. Pausing the game does not freeze the fly camera.

**Gotcha (spiral of death):** `FixedTimestep::advance` (`Engine/src/core/FixedTimestep.h`) caps at `maxSteps = 8` per call and **drops the remaining backlog** when the cap is hit. Long hitches lose simulated time rather than compounding.

### Shutdown

When the window closes, both loops drain the job pool before returning:

```c++
do {
    jobs_.waitIdle();
} while (jobs_.pumpCompletions(1e6f) > 0);
```

**Important:** the loop is not defensive padding. Callers destroy their locals (`Scene`, `AssetManager`, `Shader`) immediately after `RunLoop` returns, and completions can chain-submit — the `AssetManager`'s decode queue launches the next load from a completion. A single pass would return with workers still running chained decodes against soon-to-be-destroyed objects. A pump that runs *zero* completions proves the pool is quiescent.

---

## The render pass pipeline

This is the OpenGL path. The Vulkan path does not use these passes: see [Vulkan ray tracing](../wiki/Vulkan-Ray-Tracing.md).

`Renderer` owns a `RenderPipeline` (`Engine/src/render/RenderPipeline.h`), a `std::vector<std::unique_ptr<IRenderPass>>` executed in insertion order. Every pass implements `IRenderPass` (`Engine/src/render/IRenderPass.h`):

```c++
struct IRenderPass {
    virtual ~IRenderPass() = default;
    virtual const char* name() const = 0;
    virtual void setup(PassContext&) {}
    virtual void resize(PassContext&, int /*w*/, int /*h*/) {}
    virtual bool execute(PassContext&, MyCoreEngine::Scene&, Camera&, const FrameParams&) = 0;
    virtual bool wantsLdrSlot(const PassContext&, const MyCoreEngine::Scene&) const { return false; }
};
```

The order is fixed by construction order:

| # | Pass | Class | Writes to | Produces / consumes |
|---|---|---|---|---|
| 1 | ShadowCSM | `ShadowCSMPass` | its own shadow FBO / depth textures | **Publishes** `PassContext::csm` (a `CSMSnapshot`) |
| 2 | ForwardOpaque | `ForwardOpaquePass` | `ctx.hdrFBO` (RGBA16F) | **Consumes** `ctx.csm` and `ctx.ibl`; optional depth prepass |
| 3 | Skybox | `SkyboxPass` | `ctx.hdrFBO` | Draws the environment cube behind the scene (`LEQUAL`) |
| 4 | Transparent | `TransparentPass` | `ctx.hdrFBO` | Sorted back-to-front alpha-blend/cutout, depth-primed |
| 5 | Bloom *(opt)* | `BloomPass` | `ctx.hdrFBO` | Bright-pass + blur composited additively into HDR |
| 6 | Tonemap | `TonemapPass` | `ctx.defaultFBO` or the LDR chain | ACES tonemap + gamma of `ctx.hdrColorTex`. The scene's `toneMapper` and fog settings are not read here, only by the Vulkan path |
| 7–10 | Outline / ColorGrade / Vignette / FXAA *(opt)* | resp. passes | LDR ping-pong → `ctx.defaultFBO` | Gamma-space post effects; the last resolves to the output |
| 11 | UI | `UIPass` | `ctx.defaultFBO` | Screen-space 2D/UI overlay, painted on the finished frame via the per-`Renderer` `SetUIDraw` hook (`void(Renderer2D&, int w, int h, float dt)` — *not* `Application::SetUIDraw` above, which is `void(float dt)`). Added unconditionally, but self-skips when no hook is installed. Never a ping-pong stage and absent from `countLdrPostPasses_`, so UI is never bloomed, graded, vignetted or anti-aliased. Per-`Renderer` is what lets the editor show game UI in the Game view while keeping the Scene view clean. |

`ShadowCSMPass` is added in `Renderer::Setup`; the rest are created lazily on
the first `RenderFrame` (the forward/transparent passes need the `Shader&` that
`RenderFrame` receives). Ordering is purely insertion order. The optional passes
self-skip when their effect is off; the LDR post passes route through a
ping-pong buffer pair (see **[Post-processing](post-processing.md)**).
`pipeline_.setup(ctx)` is idempotent and re-run after each add.

`PassContext` is the shared blackboard: GL target IDs, the fullscreen quad VAO, the tonemap shader, `sunDir`, `exposure`, `splitBlend`, `csmDebug`, the receiver-side shadow bias/kernel values, and the `csm` / `ibl` snapshots. `FrameParams` is the immutable per-frame view: `view`, `proj`, `deltaTime`, `frameIndex`, `viewportW`, `viewportH`.

The final target is parameterised, which is what lets the editor draw into a panel:

```c++
void RenderFrame(Scene& scene, Shader& shader, Camera& camera,
                 int fbWidth, int fbHeight, float deltaTime,
                 unsigned targetFBO = 0);
```

`targetFBO` becomes `ctx.defaultFBO`, and `TonemapPass` binds it. `0` is the window backbuffer.

### HDR resize

`RenderFrame` compares `fbWidth`/`fbHeight` against `lastFbW_`/`lastFbH_` and calls `recreateHDR_` when they differ. That covers both a window resize in the player and a Viewport-panel resize in the editor.

**Gotcha:** `Renderer::Setup` seeds `lastFbW_`/`lastFbH_` with the size it just allocated. An earlier `lastFbW_ != 0` guard skipped the *first* differing frame, which permanently locked renderers whose first render size never changes again — the editor's Game view — to the Setup size.

### CSM defaults set in `Renderer::Setup`

| Setting | Value |
|---|---|
| Cascades | 4 |
| Base resolution | 2048 |
| Update policy | `ShadowCSMPass::UpdatePolicy::CameraOrSunMoved` |
| Cascade update budget | `0` (update **all** stale cascades) |
| Lambda | `0.7f` |
| Epsilons | `0.05f` metres, `0.5f` degrees |
| Enabled | `true` |

**Important:** the cascade update budget is `0` on purpose. Round-robin amortization (budget ≥ 1) leaves stale cascades whose light matrices no longer cover the current slice, so shadows pop while the camera moves. Opt back in via `Renderer::setCSMCascadeBudget` only if you have measured a win.

Everything else is reachable through the `Renderer` accessors (`setCSMMaxShadowDistance`, `setCSMLambda`, `setCascadeKernel`, `setShadowBiasConst`, `forceCSMUpdate`, `getCSMSnapshot`, …) — the editor panels drive these directly.

### Adding a pass

```c++
class MyPass final : public IRenderPass {
public:
    const char* name() const override { return "MyPass"; }
    bool execute(PassContext& ctx, MyCoreEngine::Scene& scene,
                 Camera& cam, const FrameParams& fp) override {
        glBindFramebuffer(GL_FRAMEBUFFER, ctx.hdrFBO);
        glViewport(0, 0, fp.viewportW, fp.viewportH);
        // ... draw ...
        return true;
    }
};
```

`RenderPipeline::add<T>` static-asserts that `T` derives from `IRenderPass` and returns a `T&`. Ordering is purely insertion order, so anything that must land before tonemapping has to be added before `TonemapPass`.

---

## Where the ECS fits

The engine uses **EnTT**. `MyCoreEngine::Scene` (`Engine/src/core/Scene.h`) exposes the registry as a public member:

```c++
class ENGINE_API Scene {
public:
    entt::registry registry;
    Entity createEntity();
    void UpdateTransforms();
    virtual void RenderScene(const Frustum& camFrustum, Shader& shader, Camera& camera,
                             int viewportHeightPx = 0);
    // ...
};
```

`MyCoreEngine::Entity` (`Engine/src/core/Entity.h`) is a thin handle — an `entt::entity` plus a `entt::registry*` — with `addComponent<T>`, `getComponent<T>`, `hasComponent<T>`, and an implicit conversion back to `entt::entity`. It stores no data of its own, so copying one is free and any number can point at the same entity.

```c++
MyCoreEngine::Entity e = scene.createEntity();
auto& t = e.addComponent<Transform>();
```

Systems are plain functions and classes over `scene.registry` rather than a registered system list. (`SceneRuntime` defines such a list, but neither host uses it. See [ECS and scenes](../wiki/ECS-and-Scene.md).) The engine ships several as exported helpers:

```c++
ENGINE_API bool IsSameOrDescendantOf(entt::registry& reg, entt::entity node,
                                     entt::entity ancestor);
ENGINE_API glm::mat4 ResolveWorldMatrix(entt::registry& reg, entt::entity e);
ENGINE_API entt::entity FindActiveCamera(entt::registry& reg);
ENGINE_API bool SyncCameraFromEntity(entt::registry& reg, entt::entity e, Camera& cam);
ENGINE_API void DecomposeTRS(const glm::mat4& m, glm::vec3& outPos,
                             glm::vec3& outRotDeg, glm::vec3& outScale);
ENGINE_API bool SetParentKeepWorld(entt::registry& reg, entt::entity child,
                                   entt::entity newParent);
```

The registry is touched from these places in a frame: your fixed/variable update hooks, `Scene::UpdateTransforms()`, `AnimatorSystem`, the camera director, and the render passes (which read it through `Scene::RenderScene` / `RenderShadowsCombined`).

**Gotcha:** `FindActiveCamera` picks the highest-priority *enabled* `CameraComponent` that also has a `Transform`, breaking ties by **lowest entity index**. It returns `entt::null` when the scene has none — callers must fall back to their own camera. It is stateless; for blending between cameras use `CameraDirector`, which runs the same selection internally.

**Gotcha:** use `DecomposeTRS`, never ImGuizmo's `DecomposeMatrixToComponents`, to fill a `Transform::rotation`. The header records why: ImGuizmo uses a different euler order and silently re-orients compound rotations. `DecomposeTRS` matches exactly what `Transform::localMatrix` rebuilds, so decompose → rebuild round-trips losslessly for shear-free matrices.

**Gotcha:** `Scene::ResetToDefaults()` destroys every entity and restores scene-level settings, but the caller owns the follow-up: stale entity handles (selection, undo history) must be cleared, and a shadow rebuild must be forced — wholesale caster removal bypasses dirty tracking.

### Transform ordering matters at load

From `Player/src/PlayerMain.cpp`: a freshly loaded scene has dirty `Transform`s whose cached world matrices are still identity. Physics bodies are built from world poses, so `scene.UpdateTransforms()` runs *before* `physics_.Build(scene.registry)`. Building first put a ground plane authored at y=-3 and scaled 300× at the origin as a 1×1 box, and everything fell straight past it. `PhysicsWorld::Build` is now robust to this on its own — for any `Transform` still marked dirty it falls back to `ResolveWorldMatrix`, which rebuilds the world matrix from the local TRS chain instead of trusting the cache — but the ordering remains the honest way to express the dependency.

---

## The DLL boundary and `ENGINE_API`

`Engine` is built with `add_library(Engine SHARED ...)`. The export macro lives in `Engine/src/core/Core.h`:

```c++
#if defined(_WIN32) || defined(_WIN64)
#if defined(ENGINE_DLL_EXPORTS)
#define ENGINE_API __declspec(dllexport)
#elif defined(ENGINE_DLL_IMPORTS)
#define ENGINE_API __declspec(dllimport)
#else
#define ENGINE_API
#endif
#else
#if defined(ENGINE_SHARED)
#define ENGINE_API __attribute__((visibility("default")))
#else
#define ENGINE_API
#endif
#endif
```

`Engine/CMakeLists.txt` sets `target_compile_definitions(Engine PUBLIC ENGINE_DLL_EXPORTS)`, so consumers inherit it too. Any class or free function that crosses the boundary carries `ENGINE_API`: `Application`, `Renderer`, `Scene`, `Entity`, `ShadowCSMPass`, `ForwardOpaquePass`, `TonemapPass`, and the exported scene helper functions.

Consumers include a single umbrella header:

```c++
#include "Engine.h"
```

`Engine/include/Engine.h` pulls in the public surface: the application and core services, scenes, reflection and prefabs, the renderer, animation, assets, build settings and pipeline, the RHI, physics, scripting, audio, the 2D layer and the in-game UI. The header itself is the list. The wiki documents each part, starting from its [home page](../wiki/Home.md).

**Important:** the concrete physics backends are deliberately *not* exported. `Engine.h` exposes `PhysicsTypes`, `PhysicsComponents`, `IPhysicsBackend`, `PhysicsBackendRegistry`, `PhysicsWorld`, and `PhysicsInstall` only — callers select a backend *by name* through the registry, so no consumer ever includes an SDK header.

### The SDK isolation rule

This is the one home for the `_HAS_EXCEPTIONS` landmine; the physics and
getting-started pages link here rather than keeping a copy.

`Engine/CMakeLists.txt` never links a physics SDK directly into `Engine`. Each backend goes into its own **STATIC** library via `cse_add_isolated_backend`, which links the SDK `PRIVATE`. The helper is shared with the scripting seam rather than physics-specific: the isolation problem is identical (Jolt exports `_HAS_EXCEPTIONS=0`, vcpkg's Lua exports `LUA_BUILD_AS_DLL`), so the fix is written once. Trailing arguments are the SDK targets to link, since a backend may need more than one — the Lua backend passes both `sol2` and `lua-cpp`.

**Important:** this isolation is load-bearing, not stylistic. Jolt's imported target propagates `_HAS_EXCEPTIONS=0` as an INTERFACE compile definition. Linking it straight into `Engine` rebuilt the entire engine without exception support, which turned the `std::filesystem` throw that `AssetIndex` relies on (non-codepage filenames) into a `0xC0000409` fast-fail and would have silently broken every other `try`/`catch` in the engine. `STATIC` (rather than `OBJECT`) is what makes CMake record the PRIVATE dep as `$<LINK_ONLY:...>`, so `Engine` inherits the SDK's `.lib` for linking but *not* its compile definitions or include directories.

Both backends are optional (`CSE_ENABLE_JOLT`, `CSE_ENABLE_PHYSX`, both `ON` by default) and use `find_package(... QUIET)`. A build with neither still works — the dependency-free `Simple` backend is always registered.

### Build outputs

`Engine.dll` lands in `build/bin/<Config>` next to the executables, with `.lib`/import libraries in `build/lib/<Config>`. `RelWithDebInfo` has explicit output directories set: without them that config falls back to each target's own binary dir, which scatters `Engine.dll` away from the exes.

### Runtime assets

A single `runtime_assets` custom target (defined in the root `CMakeLists.txt`) stages every root in `CSE_ASSET_ROOTS` — `Editor/src/Exported` and a linked title's asset root — into the shared output directory. `Editor`, `Launcher`, `PlayerDebug`, `PlayerShipping`, and `AssetCooker` all depend on it.

**Important:** it is one shared target for a reason. Concurrent copies into the same directory race under Ninja (intermittent sharing violations), and a blind `copy_directory` clobbered editor-saved scenes with the checked-in copy on every build. The staging script (`cmake/stage_runtime_assets.cmake`) overwrites static assets but only *seeds* authored `.json` files.

### Packaging

The install rules in `Player/CMakeLists.txt` assemble `Player.exe` + `Engine.dll` + the third-party DLLs + `Exported/`, and **the editor is the only thing that calls them** — *File > Build Settings > Build* ([ADR-008](../adr/ADR-008-editor-produces-the-player.md)). There is no `cpack` and no `package` target: both existed, both skipped every validation the Build action performs, and `cpack` on a tree the editor had never saved in shipped the source-tree defaults and exited 0. `X_VCPKG_APPLOCAL_DEPS_INSTALL` is **OFF**, because a dependency-graph walk cannot see `PhysXCommon_64.dll` — PhysX loads it at runtime — so the DLLs are copied as a directory instead. Details on the [scenes and shipping page](scenes-and-shipping.md#producing-a-bundle-the-editor-and-nothing-else).

**Gotcha:** `.import` sidecars are editor-only metadata (like Unity's `.meta`). They are excluded from the shipped bundle — the player never reads them.

**Gotcha:** the install step layers the *runtime* `build/bin/<Config>/Exported` on top of the source-tree defaults, resolving the config at install time via `install(CODE)`. If you install a configuration you have never run the editor in, CMake emits a warning and the package ships source-tree defaults instead of your saved scene. Run the editor in that configuration and save first.

---

## Attributing a slow frame

`Application` decomposes every frame into three CPU timers so a slow frame can be attributed without guessing. All three are the *last* frame's values, in milliseconds:

```c++
float frameSceneRenderMs() const;  // 3D submission (renderer_.RenderFrame)
float frameUiMs()          const;  // the whole UI callback
float frameSwapMs()        const;  // SwapBuffers
```

They are measured with `std::chrono::steady_clock` around exactly the three regions named in the `RunLoop` walkthrough above.

**How to read them** — this is the part that trips people up:

| Timer | Covers | Interpretation |
|---|---|---|
| `frameSceneRenderMs` | `Renderer::RenderFrame` | *Submission* cost, not GPU cost. GL calls are asynchronous, so this is usually small even when the GPU is the bottleneck. A large value means CPU-side draw-list building, culling, or state changes. |
| `frameUiMs` | the entire UI callback (panels + ImGui render) | A big number here means the editor's panels own the frame, **not** the renderer. |
| `frameSwapMs` | `SwapBuffers` | Absorbs the GPU wait *and* any vsync block. Always check `vsyncEnabled()` before concluding the GPU is slow — with vsync on, a large swap time may just be the frame waiting for the refresh. |

The editor surfaces all three under **Rendering Stats**, alongside `dt`, the `GL_RENDERER` string, and the scene's `RenderStats`.

Under `RunLoopVulkan` only `frameUiMs` is meaningful. It covers the whole callback, and the other two read 0.

**Gotcha:** check the GPU string first. On a hybrid laptop, silently running on the Intel iGPU is roughly 4–5× slower than the discrete GPU, and every timer will look bad for the wrong reason. Both `EditorMain.cpp` and `PlayerMain.cpp` export `NvOptimusEnablement` and `AmdPowerXpressRequestHighPerformance` to request the discrete GPU, but that is a request, not a guarantee.

For deeper per-frame draw accounting, `Scene::GetRenderStats()` returns a `RenderStats` with `draws`, `instancedDraws`, `instances`, `vaoBinds`, `textureBinds`, `culled`, `culledSmall`, `submitted`, `itemsBuilt`, `entitiesTotal`, `lodInstances[3]`, `lightsActive`, and `lightsCulled`.
