#pragma once
#include "Core.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Window.h"
#include "InputMap.h"
#include "Camera.h"
#include "CameraDirector.h"
#include "FixedTimestep.h"
#include "JobSystem.h"
#include "SceneLoader.h"
#include "Renderer.h"
#include "RenderTarget.h"

namespace MyCoreEngine
{
	// Owns the application side of the engine: window, input, camera, timing,
	// and the main loop. The Renderer it owns only renders. Apps (Editor,
	// Player) subclass this, do their setup in Run(), then call RunLoop().
	class ENGINE_API Application
	{
	public:
		Application(int width, int height, const char* title, bool noClientApi = false);
		virtual ~Application();

		// Process-level command line populated by Main.h BEFORE CreateApplication()
		// so hosts can honor --vulkan / --opengl / --project before constructing Window().
		static void SetStartupCommandLine(int argc, char** argv);
		static const std::vector<std::string>& StartupCommandLine();

		// Pure working-directory resolver (testable without changing process cwd):
		//   1. `--project <dir>` (or `--project=<dir>`) if `<dir>` is an existing directory.
		//   2. Stay in `currentDir` if `<currentDir>/Exported` already exists.
		//   3. Fallback to `exeDir` if `<exeDir>/Exported` exists.
		// Returns the target directory string, or empty if cwd should not change.
		static std::string ResolveWorkingDirectoryPath(
			const std::vector<std::string>& args,
			const std::string& currentDir,
			const std::string& exeDir);

		// Applies ResolveWorkingDirectoryPath() to the process working directory
		// before CreateApplication() runs, so launching Editor.exe/Player.exe from
		// any directory (or via Cat Splat Hub with --project) finds Exported/.
		static std::string ResolveStartupWorkingDirectory(int argc, char** argv);

		// Returns the directory containing the currently running executable.
		static std::string CurrentExecutableDirectory();

		// Resolves a relative engine/game asset path (for example
		// "Exported/Shaders/vertex.glsl") by checking the active project
		// directory (cwd when `projectDir` is empty) first, then falling back
		// to the running Engine install directory (`CurrentExecutableDirectory()`
		// when `engineDir` is empty). Lets standalone projects omit copies of
		// built-in engine shaders, fonts, and layouts while allowing overrides.
		static std::string ResolveAssetPath(const std::string& relativePath,
		                                    const std::string& projectDir = {},
		                                    const std::string& engineDir = {});

		bool isVulkanWindow() const { return window_.isVulkanWindow(); }

		Application(const Application&) = delete;
		Application& operator=(const Application&) = delete;

		virtual void Run() = 0;

		// Command line captured by the entry point (Main.h): argv[0] is the
		// program, argv[1..] the arguments. Portable replacement for Windows'
		// __argc/__argv — the Player reads the first argument that does not
		// begin with `--` as an optional startup-scene override and leaves the
		// `--key value` pairs here for a title's game mode to read (the host
		// names no key), and it works the same on Linux where main() gets
		// argc/argv.
		void SetCommandLine(int argc, char** argv) {
			commandLine_.clear();
			commandLine_.reserve(argc > 0 ? static_cast<size_t>(argc) : 0);
			for (int i = 0; i < argc; ++i)
				commandLine_.emplace_back(argv && argv[i] ? argv[i] : "");
		}
		const std::vector<std::string>& commandLine() const { return commandLine_; }

		// Loads GLAD, sets up the renderer + window callbacks, applies vsync,
		// and fires the OnContextReady hook. Call once before RunLoop().
		void InitGL();

		// Initializes window callbacks, icon, and OnContextReady for a native
		// Vulkan (GLFW_NO_API) window without creating or loading OpenGL.
		void InitVulkanWindow();

		// The main loop: input -> fixed/variable game updates -> transforms ->
		// render -> UI -> present. Returns when the window closes.
		void RunLoop(Scene& scene, Shader& shader);

		// Main loop for native Vulkan swapchain hosts (no OpenGL context/Shader):
		// runs identical input, FrameGate, JobSystem, SceneLoader, and camera
		// updates, then invokes `onRenderAndPresent(deltaTime)`.
		void RunLoopVulkan(Scene& scene, const std::function<void(float /*dt*/)>& onRenderAndPresent);

		// --- subsystem access ---
		Renderer& renderer() { return renderer_; }
		InputMap& input() { return *input_; }
		Camera&   camera() { return camera_; }
		// The Cinemachine-style director that picks (and blends between)
		// scene camera entities when renderFromSceneCamera is on. Gameplay
		// code tunes it here: setDefaultBlendSeconds for smooth camera
		// takes, setOverride for scripted hard control. Camera switching
		// itself is data-driven — raise a CameraComponent's priority.
		CameraDirector& cameraDirector() { return director_; }
		// The engine thread pool (P4-3). Submit CPU work from anywhere;
		// completions run on the main thread each frame (RunLoop pumps
		// them with the GL context current — that's where uploads go).
		JobSystem& jobs() { return jobs_; }

		// ---- scene loading ----
		// The loader is owned by the HOST, because it needs a Scene and an
		// AssetManager and Application is handed both rather than owning them.
		// Application's job is the one thing only it can do: drain the pending
		// swap at a frame boundary.
		void setSceneLoader(SceneLoader* l) { sceneLoader_ = l; }
		SceneLoader* sceneLoader() const { return sceneLoader_; }

		// The game-facing call. DEFERRED — see SceneLoader: a UI handler runs
		// inside the render pass and cannot have the registry swapped under it,
		// so this records the request and the swap happens at the next frame
		// boundary. Returns false when the file will not load, in which case
		// nothing was touched at all.
		bool LoadScene(const std::string& path,
		               SceneSwapOrigin origin = SceneSwapOrigin::Game) {
			return sceneLoader_ && sceneLoader_->RequestSwap(path, origin);
		}

		// The same call, with the new scene's models warmed on worker threads
		// before anything is torn down. The CURRENT scene keeps running and
		// rendering while they load, which is what makes a loading screen
		// possible at all -- see SceneLoader::RequestSwapAsync.
		//
		// Prefer this for a scene a PLAYER waits on (a level, New Game). The
		// synchronous one is right for anything small enough that a hitch is
		// cheaper than a frame of loading UI.
		bool LoadSceneAsync(const std::string& path,
		                    SceneSwapOrigin origin = SceneSwapOrigin::Game) {
			return sceneLoader_ && sceneLoader_->RequestSwapAsync(path, origin);
		}
		Window&   window() { return window_; }
		GLFWwindow* GetNativeWindow() { return window_.getGLFWwindow(); }

		// Swap the input backend (e.g. the editor's ImGui-routed InputMap,
		// which aggregates input across detached multi-viewport windows).
		// Default fly-camera bindings are re-applied to the new map.
		void installInput(std::unique_ptr<InputMap> map);

		// When off, the engine's raw main-window mouse-look and scroll-zoom
		// are skipped — the app drives the camera itself (the editor does
		// this via ImGui input so it works across detached panels).
		void setInternalCameraInput(bool on) { internalCameraInput_ = on; }
		bool internalCameraInput() const { return internalCameraInput_; }

		// Skip the default OpenGL sceneTarget_ pass when an alternate viewport
		// renderer (such as VulkanRayTracingRenderer) owns the Scene viewport.
		void SetSkipDefaultSceneRender(bool skip) { skipDefaultSceneRender_ = skip; }
		bool SkipDefaultSceneRender() const { return skipDefaultSceneRender_; }

		// Wheel notches accumulated since the last call, and zeroed by it.
		// Positive means the CONTENT moves that way, which is the convention the
		// UI's wheel events use.
		//
		// It lives here rather than in the app because glfwSetScrollCallback has
		// single-slot REPLACE semantics and InitGL already owns that slot — a
		// second install in an app would silently kill the fly camera's zoom.
		glm::vec2 ConsumeScrollDelta() {
			const glm::vec2 d = scrollAccum_;
			scrollAccum_ = { 0.0f, 0.0f };
			return d;
		}

		// When on, each frame renders through the CameraDirector — the
		// highest-priority enabled camera ENTITY (CameraComponent +
		// Transform), with blending on switches — instead of the free-fly
		// camera. The player enables this so the game is seen through its
		// own cameras. Scenes without a camera fall back to the fly cam
		// automatically. The editor leaves this off: its Scene view is the
		// god camera and the Game panel runs its own director separately.
		void setRenderFromSceneCamera(bool on) { renderFromSceneCamera_ = on; }
		bool renderFromSceneCamera() const { return renderFromSceneCamera_; }

		// --- hooks (same contract as the old Renderer API) ---
		using UIDrawFn = std::function<void(float /*deltaTime*/)>;
		void SetUIDraw(UIDrawFn fn) { uiDraw_ = std::move(fn); }

		// What the UI is currently taking away from the engine.
		//
		// `keyboard` and `mouse` gate the built-in fly camera, and a host may
		// set them for reasons that have NOTHING to do with typing (the editor
		// sets keyboard whenever the Scene viewport is not focused). They are
		// therefore useless as a "the user is typing" signal -- reusing
		// `keyboard` for that dropped every gameplay keypress the moment the
		// Game panel took focus, i.e. exactly when the game should have had
		// input. `textInput` is the narrow signal: a text widget has focus, so
		// keystrokes are characters, not commands.
		struct UICapture {
			bool keyboard = false;
			bool mouse = false;
			bool textInput = false;
		};
		using UICaptureFn = std::function<UICapture()>;
		void SetUICaptureProvider(UICaptureFn fn) { captureFn_ = std::move(fn); }

		using OnContextReadyFn = std::function<void()>;
		void SetOnContextReady(OnContextReadyFn fn) { onReady_ = std::move(fn); }

		using UpdateFn = std::function<void(float /*dt*/)>;
		void SetUpdate(UpdateFn fn) { update_ = std::move(fn); }
		// The single "primary" fixed-update slot (gameplay). Overwrites.
		void SetFixedUpdate(UpdateFn fn) { fixedUpdate_ = std::move(fn); }

		// Additional fixed-tick subscribers, run AFTER the primary slot in
		// registration order. Physics needs this: SetFixedUpdate is already
		// owned by the game's gameplay hook, and silently replacing it would
		// delete the game. Ordering matches Unity's: gameplay applies forces
		// on the tick, then the simulation integrates them.
		using TickHandle = uint32_t;
		TickHandle AddFixedUpdate(UpdateFn fn) {
			const TickHandle h = ++nextTickHandle_;
			fixedSubscribers_.push_back({ h, std::move(fn) });
			return h;
		}
		void RemoveFixedUpdate(TickHandle h) {
			fixedSubscribers_.erase(
				std::remove_if(fixedSubscribers_.begin(), fixedSubscribers_.end(),
					[h](const FixedSubscriber& s) { return s.handle == h; }),
				fixedSubscribers_.end());
		}

		// Variable-rate equivalent of AddFixedUpdate, for the same reason:
		// SetUpdate is the game's single primary slot, and scripting taking it
		// would silently delete a game's own per-frame hook.
		//
		// It also exists so both hosts drive per-frame scripts at the SAME
		// point in the loop. The editor previously called ScriptWorld::Update
		// from its UI callback (which runs after the frame's input bookkeeping)
		// while the player called it from SetUpdate (which runs before) -- so
		// a script reading an input edge in OnUpdate behaved differently in
		// Play than in the shipped game. That divergence is precisely what
		// this engine tries hardest to avoid.
		TickHandle AddUpdate(UpdateFn fn) {
			const TickHandle h = ++nextTickHandle_;
			updateSubscribers_.push_back({ h, std::move(fn) });
			return h;
		}
		void RemoveUpdate(TickHandle h) {
			updateSubscribers_.erase(
				std::remove_if(updateSubscribers_.begin(), updateSubscribers_.end(),
					[h](const FixedSubscriber& s) { return s.handle == h; }),
				updateSubscribers_.end());
		}

		// --- gameplay gating (play-in-editor) ---
		// When disabled, the fixed/variable game-update hooks don't tick.
		// The Player leaves this on (default); the editor enables it only
		// while in play mode, so gameplay never mutates the edit-mode scene.
		void setGameplayEnabled(bool on) { gameplayEnabled_ = on; }
		bool gameplayEnabled() const { return gameplayEnabled_; }

		// Whether gameplay hooks currently RECEIVE input. Distinct from
		// gameplayEnabled: the game still simulates, it just reads nothing.
		//
		// The Player leaves this on. The editor follows Game-view focus, so
		// keys typed while the Scene view is focused drive the editor's fly
		// camera instead of the game -- without this, one Space press both
		// jumped the player and did whatever the editor wanted, and there was
		// no way to look around a running scene without playing it.
		void setGameplayInputEnabled(bool on) { gameplayInput_ = on; }
		bool gameplayInputEnabled() const { return gameplayInput_; }

		// --- time control ---
		// Drop any accumulated partial fixed step (play-in-editor calls this
		// on Play so every session's first tick lands at the same time).
		void  resetGameClock() { fixedStep_.reset(); }
		void  setFixedTimestepHz(float hz) { fixedStep_.setStep(1.f / std::max(1.f, hz)); }
		float fixedTimestepHz() const { return 1.f / fixedStep_.step(); }
		float fixedAlpha() const { return fixedStep_.alpha(); }
		void  setTimeScale(float s) { timeScale_ = std::max(0.f, s); }
		float timeScale() const { return timeScale_; }
		void  setPaused(bool p) { paused_ = p; }
		bool  paused() const { return paused_; }

		// A live rollback session (ROADMAP M2.4; DETERMINISM.md T3, N5). While
		// set, pause and time scale do not touch the gameplay dt and the pad is
		// never suppressed for the gameplay hooks -- the session owns both; see
		// core/FrameGate.h for the rule and why. The mode that owns the session
		// sets it on attach and clears it on detach and on Exit.
		void setSessionLive(bool on) { sessionLive_ = on; }
		bool sessionLive() const { return sessionLive_; }

		// --- presentation ---
		void setVSync(bool on);
		bool vsyncEnabled() const { return vsync_; }

		// --- per-frame CPU breakdown (last frame, milliseconds) ---
		// Decomposes the frame so a slow editor frame can be attributed
		// without guessing: sceneRender = 3D submission (GL calls are async,
		// so GPU work usually lands in swap), ui = the whole editor UI
		// callback (panels + ImGui render), swap = SwapBuffers, which absorbs
		// the GPU wait AND any vsync block.
		float frameSceneRenderMs() const { return sceneRenderMs_; }
		float frameUiMs()          const { return uiMs_; }
		float frameSwapMs()        const { return swapMs_; }

		// Route the 3D scene into an offscreen target (the editor's Viewport
		// panel). Null = render straight to the window backbuffer (player).
		// The UI callback always draws to the window backbuffer.
		void SetSceneRenderTarget(RenderTarget* target) { sceneTarget_ = target; }

	private:
		std::vector<std::string> commandLine_; // set by SetCommandLine (Main.h)

		void updateDeltaTime_();
		void handleMouseLook_();
		void bindDefaultInput_();
		void runLoopImpl_(Scene& scene, Shader* glShader,
		                  const std::function<void(float /*dt*/)>& customRender);

		static void ScrollThunk_(GLFWwindow* w, double xoff, double yoff);

		// Destruction order matters: window_ is declared first so the GL
		// context outlives renderer_'s resource teardown.
		Window   window_;
		std::unique_ptr<InputMap> input_;
		Camera   camera_{ glm::vec3(0.0f, 0.0f, 3.0f) };
		CameraDirector director_;
		JobSystem jobs_; // constructed on the main thread (captures its id)
		// NON-OWNING: the host owns it (it needs a Scene and an AssetManager).
		// Null is a perfectly good state — a host that never switches scenes
		// simply does not set one, and LoadScene then answers false.
		SceneLoader* sceneLoader_ = nullptr;
		Renderer renderer_;
		bool     internalCameraInput_ = true;
		glm::vec2 scrollAccum_{ 0.0f };

		// timing
		float    deltaTime_ = 0.0f;
		float    lastFrame_ = 0.0f;
		// per-frame CPU breakdown (see frameSceneRenderMs/frameUiMs/frameSwapMs)
		float    sceneRenderMs_ = 0.0f;
		float    uiMs_ = 0.0f;
		float    swapMs_ = 0.0f;
		FixedTimestep fixedStep_{ 1.f / 60.f };
		float    timeScale_ = 1.0f;
		bool     paused_ = false;
		bool     gameplayEnabled_ = true;
		bool     gameplayInput_ = true; // Player default; editor follows Game-view focus
		bool     sessionLive_ = false;  // a mode's rollback session owns time and the pad (FrameGate.h)
		bool     renderFromSceneCamera_ = false;
		bool     vsync_ = true;
		bool     skipDefaultSceneRender_ = false;

		// hooks
		UIDrawFn       uiDraw_{};
		UICaptureFn    captureFn_{};
		OnContextReadyFn onReady_{};
		bool           readyFired_ = false;
		UpdateFn       update_{};
		UpdateFn       fixedUpdate_{};
		struct FixedSubscriber { TickHandle handle; UpdateFn fn; };
		std::vector<FixedSubscriber> fixedSubscribers_;
		std::vector<FixedSubscriber> updateSubscribers_; // variable rate
		TickHandle     nextTickHandle_ = 0;

		// mouse-look state
		bool   rotating_ = false;
		bool   firstMouse_ = true;
		double lastX_ = 0.0;
		double lastY_ = 0.0;

		RenderTarget* sceneTarget_ = nullptr; // non-owning
	};

	//defined in other projects
	Application* CreateApplication();
}
