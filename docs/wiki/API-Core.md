# API: core

Verified: 2026-12-21 @ 5a3a55d

Reference for the application, its loop, and the core services. Include `Engine.h` to get all of it except `Main.h`. Everything is in namespace `MyCoreEngine` unless a section says otherwise. For how the parts work together, read [Frame lifecycle](Frame-Lifecycle.md) and [Core services](Core-Services.md).

Unless a section says otherwise, call these functions from the main thread.

## Application

Base class of every host. It owns the window, input, camera, jobs, renderer and main loop.

**Header:** `Engine/src/core/Application.h`

### Startup

| Member | What it does |
|---|---|
| `Application(int width, int height, const char* title, bool noClientApi = false)` | Creates the window. Pass `true` for a Vulkan window with no GL context. Throws `std::runtime_error` if GLFW fails |
| `void Run()` | Pure virtual. Do your setup here, then call a loop |
| `void InitGL()` | Loads OpenGL, sets up the renderer and fires `OnContextReady`. Call once, before creating any GL object. Throws if GLAD fails |
| `void InitVulkanWindow()` | The same role for a Vulkan window. No GL and no renderer setup |
| `void RunLoop(Scene& scene, Shader& shader)` | Runs the OpenGL loop until the window closes, then drains all jobs |
| `void RunLoopVulkan(Scene& scene, const std::function<void(float)>& onRenderAndPresent)` | The same loop, but your callback renders and presents |
| `Application* CreateApplication()` | Free function. You define it. `main()` calls it and deletes the result |

### Command line and working directory

| Member | What it does |
|---|---|
| `static void SetStartupCommandLine(int argc, char** argv)` | Stores the arguments before the application exists |
| `static const std::vector<std::string>& StartupCommandLine()` | Reads them back, for example to choose a window type |
| `void SetCommandLine(int argc, char** argv)` | Stores the arguments on the instance |
| `const std::vector<std::string>& commandLine() const` | Arguments, program name first |
| `static std::string ResolveWorkingDirectoryPath(const std::vector<std::string>& args, const std::string& currentDir, const std::string& exeDir)` | Decides which directory holds `Exported`. Returns an empty string to stay put |
| `static std::string ResolveStartupWorkingDirectory(int argc, char** argv)` | Applies that decision to the process |
| `static std::string CurrentExecutableDirectory()` | Directory of the running program |

### Owned objects

| Member | What it does |
|---|---|
| `Renderer& renderer()` | The OpenGL renderer. Not set up under a Vulkan window |
| `InputMap& input()` | The current map. `installInput` replaces it, so do not keep the reference |
| `Camera& camera()` | The camera the loop renders with |
| `CameraDirector& cameraDirector()` | Used only while `renderFromSceneCamera()` is true |
| `JobSystem& jobs()` | The worker pool |
| `Window& window()` | The window |
| `GLFWwindow* GetNativeWindow()` | The raw GLFW handle |
| `bool isVulkanWindow() const` | True if created without a client API |
| `void installInput(std::unique_ptr<InputMap> map)` | Takes ownership of a new map and applies the default bindings to it |

### Scene changes

| Member | What it does |
|---|---|
| `void setSceneLoader(SceneLoader* l)` | Gives the loop a loader to drain. Not owned |
| `SceneLoader* sceneLoader() const` | The loader, or null |
| `bool LoadScene(const std::string& path, SceneSwapOrigin origin = SceneSwapOrigin::Game)` | Queues a swap for the next frame. False if there is no loader or the file is invalid |
| `bool LoadSceneAsync(const std::string& path, SceneSwapOrigin origin = SceneSwapOrigin::Game)` | The same, but loads the models first while the old scene keeps running |

### Hooks

| Member | What it does |
|---|---|
| `void SetOnContextReady(OnContextReadyFn fn)` | Runs once at the end of `InitGL` or `InitVulkanWindow` |
| `void SetFixedUpdate(UpdateFn fn)` | The game's own fixed hook. Replaces the previous one |
| `TickHandle AddFixedUpdate(UpdateFn fn)` | Adds a fixed subscriber that runs after the primary hook |
| `void RemoveFixedUpdate(TickHandle h)` | Removes it |
| `void SetUpdate(UpdateFn fn)` | The game's own per-frame hook. Replaces the previous one |
| `TickHandle AddUpdate(UpdateFn fn)` | Adds a per-frame subscriber |
| `void RemoveUpdate(TickHandle h)` | Removes it |
| `void SetUIDraw(UIDrawFn fn)` | Runs after the 3D scene, on the backbuffer. OpenGL loop only |
| `void SetUICaptureProvider(UICaptureFn fn)` | Asked once at the top of every frame |

Do not add or remove subscribers from inside a subscriber. The loop is iterating the list.

| Type | What it is |
|---|---|
| `UpdateFn` | `std::function<void(float)>` |
| `UIDrawFn` | `std::function<void(float)>` |
| `OnContextReadyFn` | `std::function<void()>` |
| `UICaptureFn` | `std::function<UICapture()>` |
| `TickHandle` | `uint32_t`. Zero is never issued |
| `UICapture` | Flags `keyboard`, `mouse` and `textInput`, all false by default |

### Time and gates

| Member | What it does |
|---|---|
| `void setGameplayEnabled(bool on)` | Off: no update hook runs. On by default |
| `bool gameplayEnabled() const` | Current state |
| `void setGameplayInputEnabled(bool on)` | Off: hooks run but read neutral input. On by default |
| `bool gameplayInputEnabled() const` | Current state |
| `void setPaused(bool p)` | Game time becomes zero |
| `bool paused() const` | Current state |
| `void setTimeScale(float s)` | Multiplies game time. Negative values become 0 |
| `float timeScale() const` | Current scale |
| `void setSessionLive(bool on)` | Tells the loop that a rollback session owns time. See [DETERMINISM.md](../DETERMINISM.md) |
| `bool sessionLive() const` | Current state |
| `void setFixedTimestepHz(float hz)` | Fixed rate. At least 1. Default 60 |
| `float fixedTimestepHz() const` | Current rate |
| `float fixedAlpha() const` | Fraction of a step left in the accumulator, for interpolation |
| `void resetGameClock()` | Drops the partial step |

### Rendering and timing

| Member | What it does |
|---|---|
| `void setRenderFromSceneCamera(bool on)` | Lets the director drive `camera()`. Off by default |
| `bool renderFromSceneCamera() const` | Current state |
| `void setInternalCameraInput(bool on)` | Built-in right-mouse look. On by default |
| `bool internalCameraInput() const` | Current state |
| `glm::vec2 ConsumeScrollDelta()` | Scroll since the last call, then resets to zero |
| `void SetSceneRenderTarget(RenderTarget* target)` | Draws the scene off screen. Null means the window. Not owned |
| `void SetSkipDefaultSceneRender(bool skip)` | Leaves the scene target undrawn, for a host that fills it another way |
| `bool SkipDefaultSceneRender() const` | Current state |
| `void setVSync(bool on)` | Sets the GL swap interval. Under Vulkan it only stores the flag |
| `bool vsyncEnabled() const` | Current state. True by default |
| `float frameSceneRenderMs() const` | CPU time of the scene draw. 0 under Vulkan |
| `float frameUiMs() const` | CPU time of the UI draw. Under Vulkan, the whole callback |
| `float frameSwapMs() const` | Time in the buffer swap. 0 under Vulkan |

### Example

```cpp
#include "Engine.h"

class Demo : public MyCoreEngine::Application {
public:
    Demo() : Application(1280, 720, "Demo") {}
    void Run() override {
        using namespace MyCoreEngine;
        InitGL();
        AssetManager assets;
        Shader shader("Exported/Shaders/vertex.glsl", "Exported/Shaders/frag.glsl");
        if (!shader.isValid()) return;
        Scene scene;
        SceneSerializer(scene, assets).Load("Exported/scene.json");
        setRenderFromSceneCamera(true);
        SetFixedUpdate([](float dt) { (void)dt; /* game step */ });
        RunLoop(scene, shader);
    }
};
MyCoreEngine::Application* MyCoreEngine::CreateApplication() { return new Demo(); }

#define MYCE_DEFINE_ENTRY
#include "../src/core/Main.h"
```

## Entry point

`Main.h` defines `main()`, but only if you define the macro first. Do that in exactly one source file.

**Header:** `Engine/src/core/Main.h`

| Symbol | What it does |
|---|---|
| `MYCE_DEFINE_ENTRY` | Define it before the include to emit `main()` |
| `int main(int argc, char** argv)` | Stores the arguments, picks the working directory, creates the application, runs it, deletes it |

## Export macro

**Header:** `Engine/src/core/Core.h`

| Symbol | What it does |
|---|---|
| `ENGINE_API` | Marks a class or function that crosses the engine's library boundary |
| `ENGINE_DLL_EXPORTS` | On Windows, makes `ENGINE_API` export. The `Engine` target sets it for itself and its consumers |
| `ENGINE_DLL_IMPORTS` | On Windows, makes `ENGINE_API` import |
| `ENGINE_SHARED` | On other platforms, makes `ENGINE_API` visible |

## Window

Owns the GLFW window. Creating one initialises GLFW and destroying it terminates GLFW, so use one per process.

**Header:** `Engine/src/core/Window.h`

| Member | What it does |
|---|---|
| `Window(int width, int height, const std::string& title, bool noClientApi = false)` | Opens an OpenGL 3.3 core window, or one with no client API. Throws on failure |
| `GLFWwindow* getGLFWwindow() const` | The raw handle |
| `bool isVulkanWindow() const` | True if created with no client API |
| `int getWidth() const` | Width given at creation. Not updated on resize |
| `int getHeight() const` | Height given at creation. Not updated on resize |
| `void getFramebufferSize(int& width, int& height) const` | Current size in pixels |
| `float getAspectRatio() const` | From the current framebuffer size |
| `void pollEvents()` | Processes window events |
| `void swapBuffers()` | Presents. Does nothing for a Vulkan window |
| `bool shouldClose() const` | True once a close was requested |

## Frame gate

One pure function that decides how much game time a frame gets.

**Header:** `Engine/src/core/FrameGate.h`

| Symbol | What it does |
|---|---|
| `FrameGate GateFrame(float dt, bool paused, float timeScale, bool gameplayInput, bool sessionLive)` | Applies pause, scale and focus. A live session gets raw time and is never suppressed |
| `FrameGate::gameDt` | Seconds of game time for this frame |
| `FrameGate::suppressGameplayInput` | True if hooks must read neutral input |

## FixedTimestep

An accumulator that turns uneven frames into even steps. Header-only, with no engine dependency.

**Header:** `Engine/src/core/FixedTimestep.h`

| Member | What it does |
|---|---|
| `FixedTimestep(float stepSeconds = 1.f / 60.f)` | Steps shorter than 0.0001 s are raised to that |
| `void setStep(float stepSeconds)` | Changes the step |
| `float step() const` | Current step in seconds |
| `int advance(float dt, Fn&& fn, int maxSteps = 8)` | Calls `fn(step)` for each whole step and returns the count. Drops the backlog if the cap is reached |
| `float alpha() const` | Leftover time as a fraction of a step |
| `void reset()` | Empties the accumulator |

```cpp
MyCoreEngine::FixedTimestep clock(1.f / 30.f);
const int steps = clock.advance(frameSeconds, [&](float dt) { tick(dt); });
```

## Camera

A pose and a lens. These names are in the global namespace.

**Header:** `Engine/src/core/Camera.h`

| Member | What it does |
|---|---|
| `Camera(glm::vec3 position, glm::vec3 up, float yaw, float pitch)` | All arguments have defaults |
| `Camera(float posX, float posY, float posZ, float upX, float upY, float upZ, float yaw, float pitch)` | The same from scalars |
| `glm::mat4 GetViewMatrix() const` | World to view |
| `glm::mat4 GetProjectionMatrix(float aspect) const` | Uses the camera's own clip planes |
| `glm::mat4 ProjectionFor(float aspect, float zNear, float zFar) const` | The same lens with other clip planes. Shadow slices use it |
| `void ProcessKeyboard(Camera_Movement direction, float deltaTime)` | Moves at `MovementSpeed` |
| `void ProcessMouseMovement(float xoffset, float yoffset, bool constrainPitch = true)` | Turns. Pitch is limited to 89 degrees if constrained |
| `void ProcessMouseScroll(float yoffset)` | Changes `Zoom`, kept between 1 and 45 |

| Field | Default | Meaning |
|---|---|---|
| `Position` | zero | World position |
| `Front` | 0, 0, -1 | View direction |
| `Up` | computed | Camera up |
| `Right` | computed | Camera right |
| `WorldUp` | 0, 1, 0 | Reference up |
| `Yaw` | `-90` | Degrees |
| `Pitch` | `0` | Degrees |
| `MovementSpeed` | `20` | Units per second |
| `MouseSensitivity` | `0.1` | Degrees per pixel |
| `Zoom` | `45` | Vertical field of view in degrees |
| `NearClip` | `0.1` | Near plane |
| `FarClip` | `1000` | Far plane |
| `Projection` | `Perspective` | See below |
| `OrthoHalfHeight` | `10` | Half the visible height in orthographic mode |

The defaults also exist as constants: `YAW_DEFAULT`, `PITCH_DEFAULT`, `SPEED_DEFAULT`, `SENSITIVITY_DEFAULT`, `ZOOM_DEFAULT`, `NEAR_DEFAULT` and `FAR_DEFAULT`.

| Enum | Values |
|---|---|
| `CameraProjection` | `Perspective` = 0, `Orthographic` = 1 |
| `Camera_Movement` | `FORWARD`, `BACKWARD`, `LEFT`, `RIGHT` |

## CameraDirector

Picks a camera entity, blends between cameras, and writes the result into a `Camera`.

**Header:** `Engine/src/core/CameraDirector.h`

| Member | What it does |
|---|---|
| `static entt::entity SelectCamera(entt::registry& reg)` | Highest-priority enabled camera that has a `Transform`. Null if none |
| `void setOverride(entt::entity e)` | Forces a camera. Pass `entt::null` to clear. Ignored while the entity is unusable |
| `entt::entity overrideCamera() const` | Current override |
| `void setDefaultBlendSeconds(float s)` | Blend time for the next change. 0, the default, means a cut |
| `float defaultBlendSeconds() const` | Current value |
| `bool Update(entt::registry& reg, float dt, Camera& cam)` | Selects, blends and writes. False if there is no camera, and `cam` is left alone. Call after transforms are current |
| `entt::entity activeCamera() const` | Entity followed now |
| `bool blending() const` | True during a blend |
| `void cut()` | Ends the blend and makes the next change a cut |
| `void reset()` | Forgets the active camera, the override and the blend. Use after replacing a scene |

```cpp
app.cameraDirector().setDefaultBlendSeconds(0.5f);
app.cameraDirector().setOverride(cutsceneCam);
```

## InputMap

Named actions and axes over keyboard, mouse and the first gamepad.

**Header:** `Engine/src/core/InputMap.h`

| Binding | What it does |
|---|---|
| `void bindKey(const std::string& action, int glfwKey)` | Adds a key. An action may have many |
| `void bindMouseButton(const std::string& action, int glfwMouseButton)` | Adds a mouse button |
| `void bindGamepadButton(const std::string& action, int glfwGamepadButton)` | Adds a pad button |
| `void clearAction(const std::string& action)` | Removes the action |
| `void bindAxisKeys(const std::string& axis, int positiveKey, int negativeKey)` | Adds a key pair |
| `void bindGamepadAxis(const std::string& axis, int glfwGamepadAxis, bool inverted = false)` | Adds a stick or trigger |
| `void clearAxis(const std::string& axis)` | Removes the axis |
| `void setGamepadDeadzone(float dz)` | Kept between 0 and 0.95. Default 0.15 |
| `float gamepadDeadzone() const` | Current value |
| `void BindDefaultActions(InputMap& map)` | Free function. Adds the engine's default names |

| Query | What it does |
|---|---|
| `bool isDown(const std::string& action, std::uint8_t sources = Src_Any) const` | Held now |
| `bool wasPressed(const std::string& action, std::uint8_t sources = Src_Any) const` | Went down this frame |
| `bool wasReleased(const std::string& action, std::uint8_t sources = Src_Any) const` | Went up this frame |
| `float axis(const std::string& axis) const` | From -1 to 1 |
| `bool consumePressed(const std::string& action)` | True once per press for a fixed tick. All readers in one phase agree |
| `bool hasAction(const std::string& action) const` | The name is bound |
| `bool hasAxis(const std::string& axis) const` | The name is bound |
| `bool gamepadConnected() const` | As of the last `update` |

The loop calls these. A test or a custom loop calls them itself.

| Driver | What it does |
|---|---|
| `void update(GLFWwindow* window)` | Polls devices. Once per frame |
| `void beginInputPhase()` | Starts a phase for `consumePressed` |
| `void clearPressLatches()` | Forgets presses nobody consumed |
| `void setSuppressed(bool on)` | Every query reads neutral. Polling continues |
| `bool suppressed() const` | Current state |

| Override point | What it does |
|---|---|
| `bool pollKey(GLFWwindow* window, int key) const` | Protected virtual. The editor overrides it |
| `bool pollMouseButton(GLFWwindow* window, int button) const` | Protected virtual |
| `bool pollGamepad(GLFWgamepadstate& out) const` | Protected virtual. Tests override it to fake a pad |

| `InputSource` value | Number |
|---|---|
| `Src_Key` | 1 |
| `Src_Mouse` | 2 |
| `Src_Pad` | 4 |
| `Src_KeyboardMouse` | Keyboard and mouse |
| `Src_Any` | All three |

```cpp
input().bindKey("Dash", GLFW_KEY_LEFT_SHIFT);
AddFixedUpdate([this](float) {
    if (input().consumePressed("Dash")) StartDash();  // your function
});
```

## JobSystem

A worker pool whose completions run on the main thread. The thread that constructs it counts as the main thread.

**Header:** `Engine/src/core/JobSystem.h`

| Member | What it does |
|---|---|
| `JobSystem(unsigned workerCount = 0)` | 0 picks a third of the hardware threads, from 1 to 4 |
| `~JobSystem()` | Finishes running jobs. Drops queued jobs and waiting completions |
| `void submit(Job work, Completion onComplete = {})` | Any thread. `work` runs on a worker and must not touch GL or the registry |
| `int pumpCompletions(float budgetMs = 2.0f)` | Main thread. Runs at least one completion if any is waiting. Returns the count |
| `void waitIdle()` | Blocks until no job is queued or running. Does not run completions |
| `unsigned workerCount() const` | Number of workers |
| `std::size_t pendingJobs() const` | Queued and running jobs |
| `std::size_t pendingCompletions() const` | Completions waiting for a pump |
| `bool isMainThread() const` | True on the constructing thread |
| `Job` | `std::function<void()>` |
| `Completion` | `std::function<void()>` |

## Log

A process-wide log. Safe to call from any thread.

**Header:** `Engine/src/core/Log.h`

| Macro | What it does |
|---|---|
| `CSE_LOG_TRACE(cat, msg)` | Logs at trace level |
| `CSE_LOG_DEBUG(cat, msg)` | Logs at debug level |
| `CSE_LOG_INFO(cat, msg)` | Logs at info level |
| `CSE_LOG_WARN(cat, msg)` | Logs at warning level |
| `CSE_LOG_ERROR(cat, msg)` | Logs at error level |
| `CSE_LOG_FATAL(cat, msg)` | Logs at fatal level. Does not stop the program |
| `CSE_LOG_ENTITY(lvl, cat, ent, msg)` | Logs with an entity attached |

| `LogSystem` member | What it does |
|---|---|
| `static LogSystem& Instance()` | The one instance |
| `void Log(LogLevel level, const char* category, const std::string& message, uint32_t entityId = LogEntry::kNoEntity)` | What the macros call. An empty category becomes `Engine` |
| `void SetMinLevel(LogLevel level)` | Drops anything lower. Default `Trace` |
| `LogLevel MinLevel() const` | Current minimum |
| `void SetStdioEnabled(bool enabled)` | Console output. On by default |
| `bool StdioEnabled() const` | Current state |
| `void SetCapacity(std::size_t maxEntries)` | Ring size, at least 1 |
| `std::size_t Capacity() const` | Current ring size |
| `kDefaultCapacity` | 4096 |
| `uint64_t AddSink(LogSinkFn fn)` | Adds a callback. Runs on the logging thread, outside the lock |
| `void RemoveSink(uint64_t sinkId)` | Removes it |
| `std::vector<LogEntry> Snapshot(uint64_t sinceSeq = 0) const` | Copies entries newer than `sinceSeq` |
| `uint64_t LatestSeq() const` | Newest sequence number |
| `void Clear()` | Empties the ring |
| `std::size_t Size() const` | Entries held |
| `std::size_t CountByLevel(LogLevel level) const` | Entries held at one level |
| `void ResetForTest()` | Clears everything, and turns console output off |
| `LogSinkFn` | `std::function<void(const LogEntry&)>` |
| `const char* LogLevelName(LogLevel level)` | Free function. Upper-case name |

| `LogLevel` value | Number |
|---|---|
| `Trace` | 0 |
| `Debug` | 1 |
| `Info` | 2 |
| `Warn` | 3 |
| `Error` | 4 |
| `Fatal` | 5 |

| `LogEntry` field | Meaning |
|---|---|
| `seq` | Rises by one per entry |
| `timestampSec` | Seconds since the log started |
| `level` | A `LogLevel` |
| `category` | Short subsystem name |
| `message` | The text |
| `entityId` | Entity number, or `kNoEntity` |

```cpp
const auto id = MyCoreEngine::LogSystem::Instance().AddSink(
    [](const MyCoreEngine::LogEntry& e) { WriteToFile(e.message); });  // your function
```

## ProjectSettings

The contents of `Exported/project.json`.

**Header:** `Engine/src/core/ProjectSettings.h`

| Member | Default | What it is |
|---|---|---|
| `startupScene` | `"Exported/scene.json"` | Scene to boot |
| `masterVolume` | `1.0` | Clamped to 0 to 1 on load |
| `startupSceneFromBuild` | `false` | Set by a build. The player uses it only to choose a render backend |
| `scriptBackend` | `""` | Script backend name. Empty means the default |
| `renderBackend` | `"OpenGL"` | `"OpenGL"` or `"Vulkan"` |
| `enableRayTracing` | `true` | Ray-traced reflections in the Vulkan renderer |

| Function | What it does |
|---|---|
| `static const char* DefaultPath()` | `Exported/project.json` |
| `bool Load(const std::string& path = DefaultPath())` | A missing file returns true and keeps the defaults. A bad file returns false and changes nothing |
| `bool Save(const std::string& path = DefaultPath()) const` | Rewrites the whole file. Unknown keys are lost |

## PathSandbox

**Header:** `Engine/src/core/PathSandbox.h`

| Function | What it does |
|---|---|
| `bool PathIsContained(const std::string& baseDir, const std::string& rel, std::filesystem::path& outFull)` | True if `rel` stays under `baseDir`. Refuses absolute paths, roots and `..`. An empty base is the current directory. The file need not exist |

```cpp
std::filesystem::path full;
if (!MyCoreEngine::PathIsContained("", pathFromContent, full)) return false;
```

## Game modes

The seam through which a title adds playable modes to the editor and the player.

**Header:** `Engine/src/core/GameMode.h`

| `IGameMode` member | What it does |
|---|---|
| `const char* DisplayName() const` | Pure virtual. Shown in menus |
| `bool Enter(const GameModeContext& ctx, std::string& error)` | Pure virtual. Return false and fill `error` to refuse |
| `void Exit()` | Release everything. Must be safe after a failed `Enter` |
| `void FixedTick(float dt)` | One fixed step |
| `void Update(float dt)` | Once per frame while game time runs |
| `void Draw(Renderer2D& r2d, int widthPx, int heightPx, float dt)` | 2D drawing over the scene. Not reached in the native Vulkan player |
| `bool OwnsScreen() const` | True by default. Hosts hide their own UI |
| `void requestExit()` | Protected. Asks the host to leave the mode |
| `bool wantsExit() const` | True after `requestExit` |
| `void clearExitRequest()` | Resets that flag |

| `GameModeContext` field | Meaning |
|---|---|
| `app` | The host application |
| `scene` | The open scene |
| `font` | A loaded UI font |
| `contentRoot` | `"Exported"` by default |
| `assets` | The asset manager. May be null |

The context's pointers are not owned. They stay valid while the mode is active.

| `GameModeRegistry` member | What it does |
|---|---|
| `void Add(std::unique_ptr<IGameMode> mode)` | Takes ownership. Null is ignored |
| `int Count() const` | Number of modes |
| `const char* DisplayNameAt(int index) const` | Empty string if out of range |
| `bool Enter(int index, const GameModeContext& ctx, std::string& error)` | Leaves the current mode first, even if it is the same one. On failure nothing is active |
| `void Leave()` | Exits the active mode |
| `IGameMode* active() const` | Active mode or null |
| `int activeIndex() const` | -1 if none |
| `bool activeOwnsScreen() const` | False if none is active |
| `bool DrainExitRequest()` | Leaves if the mode asked to. Call from a safe point, not from inside the mode |
| `void RegisterTitleGameModes(GameModeRegistry& registry)` | Free function the title defines. Declared only with `CSE_HOST_TITLE_MODES` |

## Title front end

**Header:** `Engine/src/core/TitleFrontEnd.h`

| Function | What it does |
|---|---|
| `std::string TitleFrontEndScene()` | Defined by the title. Scene path relative to the content root, or empty for none. Declared only with `CSE_HOST_TITLE_FRONT_END` |

## Events

Plain event structs and a singleton to pass them around. The engine itself neither publishes nor subscribes, so nothing arrives unless your code publishes it. Main thread only.

**Headers:** `Engine/src/core/Event.h`, `Engine/src/core/EventBus.h`

| Event | Fields |
|---|---|
| `WindowResizeEvent` | `width`, `height` |
| `MouseMoveEvent` | `x`, `y` |
| `MouseScrollEvent` | `yoffset` |
| `KeyEvent` | `key`, `action`, `mods` |

| `EventBus` member | What it does |
|---|---|
| `static EventBus& Get()` | The instance |
| `int subscribe(const WindowResizeListener& f)` | Returns an id. Overloads exist for all four events |
| `void unsubscribeResize(int id)` | Removes a resize listener |
| `void unsubscribeMouseMove(int id)` | Removes a move listener |
| `void unsubscribeMouseScroll(int id)` | Removes a scroll listener |
| `void unsubscribeKey(int id)` | Removes a key listener |
| `void publish(const WindowResizeEvent& e)` | Calls listeners at once. Overloads exist for all four events |
| `WindowResizeListener` | Callback type for resize |
| `MouseMoveListener` | Callback type for mouse move |
| `MouseScrollListener` | Callback type for scroll |
| `KeyListener` | Callback type for keys |

A lambda is ambiguous between the `subscribe` overloads if its parameter is `auto`. Name the event type.
