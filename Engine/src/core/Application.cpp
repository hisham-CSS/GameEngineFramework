#include <glad/glad.h>

#include "Application.h"
#include "FrameGate.h"
#include "GLInit.h"
#include "Scene.h"
#include "Shader.h"
#include "WindowIcon.h"
#include "../assets/VFS.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace MyCoreEngine
{
	namespace {
		std::vector<std::string>& startupArgsStorage() {
			static std::vector<std::string> args;
			return args;
		}

		std::filesystem::path currentExecutableDirectory(const std::vector<std::string>& args) {
			namespace fs = std::filesystem;
			std::error_code ec;
#ifdef _WIN32
			std::wstring buf(32768, L'\0');
			const DWORD len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
			if (len > 0 && len < buf.size()) {
				buf.resize(len);
				return fs::path(buf).parent_path();
			}
#elif defined(__linux__)
			char buf[4096] = {};
			const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
			if (len > 0) {
				buf[len] = '\0';
				return fs::path(buf).parent_path();
			}
#elif defined(__APPLE__)
			uint32_t size = 0;
			_NSGetExecutablePath(nullptr, &size);
			if (size > 0) {
				std::string buf(size, '\0');
				if (_NSGetExecutablePath(buf.data(), &size) == 0) {
					return fs::weakly_canonical(fs::path(buf.c_str()), ec).parent_path();
				}
			}
#endif
			if (!args.empty() && !args[0].empty()) {
				fs::path p = fs::absolute(fs::path(args[0]), ec);
				if (!ec && p.has_parent_path()) return p.parent_path();
			}
			return {};
		}
	}

	void Application::SetStartupCommandLine(int argc, char** argv)
	{
		auto& args = startupArgsStorage();
		args.clear();
		args.reserve(argc > 0 ? static_cast<size_t>(argc) : 0);
		for (int i = 0; i < argc; ++i) {
			args.emplace_back(argv && argv[i] ? argv[i] : "");
		}
	}

	const std::vector<std::string>& Application::StartupCommandLine()
	{
		return startupArgsStorage();
	}

	std::string Application::ResolveWorkingDirectoryPath(
		const std::vector<std::string>& args,
		const std::string& currentDir,
		const std::string& exeDir)
	{
		namespace fs = std::filesystem;
		std::error_code ec;

		// 1. Explicit --project <dir> or --project=<dir>
		std::string projectArg;
		for (std::size_t i = 1; i < args.size(); ++i) {
			const std::string& a = args[i];
			if (a == "--project" && i + 1 < args.size()) {
				projectArg = args[i + 1];
				break;
			}
			constexpr const char* kPrefix = "--project=";
			if (a.rfind(kPrefix, 0) == 0) {
				projectArg = a.substr(10);
				break;
			}
		}
		if (!projectArg.empty()) {
			fs::path projPath(projectArg);
			if (projPath.is_relative() && !currentDir.empty()) {
				projPath = fs::path(currentDir) / projPath;
			}
			if (fs::is_directory(projPath, ec)) {
				const fs::path canon = fs::weakly_canonical(projPath, ec);
				return (ec ? projPath : canon).string();
			}
		}

		auto hasRuntimeContent = [&](const fs::path& dir) -> bool {
			return fs::is_directory(dir / "Exported", ec) ||
			       fs::is_regular_file(dir / "game.pak", ec);
		};

		// 2. Keep current working directory when Exported/ or game.pak is already here.
		if (!currentDir.empty()) {
			if (hasRuntimeContent(fs::path(currentDir))) {
				return {};
			}
		}

		// 3. Fallback to the executable's directory when it ships Exported/ or game.pak.
		if (!exeDir.empty()) {
			if (hasRuntimeContent(fs::path(exeDir))) {
				const fs::path canon = fs::weakly_canonical(fs::path(exeDir), ec);
				return (ec ? fs::path(exeDir) : canon).string();
			}
		}

		return {};
	}

	std::string Application::ResolveStartupWorkingDirectory(int argc, char** argv)
	{
		namespace fs = std::filesystem;
		std::vector<std::string> args;
		args.reserve(argc > 0 ? static_cast<size_t>(argc) : 0);
		for (int i = 0; i < argc; ++i) {
			args.emplace_back(argv && argv[i] ? argv[i] : "");
		}
		std::error_code ec;
		const fs::path curDir = fs::current_path(ec);
		const fs::path exeDir = currentExecutableDirectory(args);
		const std::string target = ResolveWorkingDirectoryPath(
			args,
			ec ? std::string() : curDir.string(),
			exeDir.string());
		if (!target.empty()) {
			fs::current_path(fs::path(target), ec);
			if (!ec) {
				std::cout << "[INFO][Core] Working directory set to: " << target << std::endl;
				return target;
			}
		}
		return curDir.string();
	}

	std::string Application::CurrentExecutableDirectory()
	{
		return currentExecutableDirectory(startupArgsStorage()).string();
	}

	std::string Application::ResolveAssetPath(const std::string& relativePath,
	                                          const std::string& projectDir,
	                                          const std::string& engineDir)
	{
		namespace fs = std::filesystem;
		if (relativePath.empty()) return relativePath;
		const fs::path rel(relativePath);
		if (rel.is_absolute()) return relativePath;

		std::error_code ec;
		// 1. Project directory (or current working directory) always wins so a
		//    game project can override any engine shader, font, or layout.
		if (projectDir.empty()) {
			if (fs::exists(rel, ec)) return relativePath;
		} else {
			const fs::path projCand = fs::path(projectDir) / rel;
			if (fs::exists(projCand, ec)) return projCand.string();
		}

		// 2. Fallback to the running Engine install directory.
		const fs::path engBase = engineDir.empty()
			? currentExecutableDirectory(startupArgsStorage())
			: fs::path(engineDir);
		if (!engBase.empty()) {
			const fs::path engCand = engBase / rel;
			if (fs::exists(engCand, ec)) return engCand.string();
		}

		// 3. Fallback to mounted runtime VFS (.pak archives) — materializes to
		//    a private temp file for APIs that require a disk path.
		std::string vfsDiskPath;
		if (VirtualFileSystem::Global().ResolveToDiskPath(relativePath, vfsDiskPath)) {
			return vfsDiskPath;
		}
		return relativePath;
	}

	Application::Application(int width, int height, const char* title, bool noClientApi)
		: window_(width, height, title, noClientApi)
		, input_(std::make_unique<InputMap>())
	{
		bindDefaultInput_();
	}

	Application::~Application() = default;

	void Application::bindDefaultInput_()
	{
		// Delegated so the default set is testable without a window; apps can
		// rebind or clear any of it via input().
		BindDefaultActions(*input_);
	}

	void Application::installInput(std::unique_ptr<InputMap> map)
	{
		if (!map) return;
		input_ = std::move(map);
		bindDefaultInput_();
	}

	void Application::InitGL()
	{
		if (!EnsureGLADLoaded()) {
			throw std::runtime_error("Failed to initialize GLAD");
		}
		glfwSwapInterval(vsync_ ? 1 : 0);

		int w = 0, h = 0;
		window_.getFramebufferSize(w, h);
		renderer_.Setup(w, h);

		glfwSetWindowUserPointer(window_.getGLFWwindow(), this);
		glfwSetScrollCallback(window_.getGLFWwindow(), &Application::ScrollThunk_);

		// Window-manager icon, staged with the other runtime assets. On
		// Windows the exe's icon resource already covers this; on Linux this
		// call is the only mechanism. Best-effort: missing file = no icon.
		TrySetWindowIconFromFile(window_.getGLFWwindow(), "Exported/Icon/icon.png");
		// (no framebuffer-size callback: RenderFrame tracks its output size
		// every frame and resizes the HDR pipeline itself)

		if (!readyFired_ && onReady_) {
			onReady_(); // apps init ImGui / create GL objects here
			readyFired_ = true;
		}
	}

	void Application::InitVulkanWindow()
	{
		glfwSetWindowUserPointer(window_.getGLFWwindow(), this);
		glfwSetScrollCallback(window_.getGLFWwindow(), &Application::ScrollThunk_);
		TrySetWindowIconFromFile(window_.getGLFWwindow(), "Exported/Icon/icon.png");

		if (!readyFired_ && onReady_) {
			onReady_();
			readyFired_ = true;
		}
	}

	void Application::setVSync(bool on)
	{
		vsync_ = on;
		// context is current on the main thread for the app's lifetime (OpenGL only)
		if (!window_.isVulkanWindow()) {
			glfwSwapInterval(on ? 1 : 0);
		}
	}

	void Application::updateDeltaTime_()
	{
		float currentFrame = static_cast<float>(glfwGetTime());
		// Clamp so a stall (debugger break, window drag, load hitch) doesn't
		// produce a giant step that teleports the camera / future physics.
		deltaTime_ = glm::clamp(currentFrame - lastFrame_, 0.0f, 0.1f);
		lastFrame_ = currentFrame;
	}

	void Application::RunLoop(Scene& scene, Shader& shader)
	{
		runLoopImpl_(scene, &shader, {});
	}

	void Application::RunLoopVulkan(Scene& scene, const std::function<void(float)>& onRenderAndPresent)
	{
		runLoopImpl_(scene, nullptr, onRenderAndPresent);
	}

	void Application::runLoopImpl_(Scene& scene, Shader* glShader,
	                               const std::function<void(float)>& customRender)
	{
		while (!window_.shouldClose()) {
			updateDeltaTime_();

			bool capK = false, capM = false;
			bool typing = false;
			if (captureFn_) {
				const UICapture caps = captureFn_();
				capK = caps.keyboard; capM = caps.mouse; typing = caps.textInput;
			}

			// Poll every frame so edge states stay coherent; only APPLY the
			// default camera/quit behavior when the UI isn't capturing keys.
			input_->update(window_.getGLFWwindow());
			// Polling stays unconditional so edge state remains coherent, but
			// a press made while a TEXT WIDGET has focus must not reach
			// gameplay: "Jump" is bound to Space, so typing a space into the
			// entity-name or script-path field during Play would otherwise
			// launch the player.
			//
			// Deliberately NOT capK -- see UICapture. capK is also set when
			// the host simply is not pointing at its 3D viewport, which is
			// true whenever the Game panel has focus, so clearing on it threw
			// away every press at exactly the moment the game deserved one.
			if (typing) input_->clearPressLatches();
			if (!capK) {
				if (input_->wasPressed("Quit")) {
					glfwSetWindowShouldClose(window_.getGLFWwindow(), true);
				}
				const float move = camera_.MovementSpeed * deltaTime_;
				camera_.Position += camera_.Front * (input_->axis("MoveForward") * move);
				camera_.Position += camera_.Right * (input_->axis("MoveRight") * move);

				const float lookX = input_->axis("LookX");
				const float lookY = input_->axis("LookY");
				if (lookX != 0.f || lookY != 0.f) {
					// ~120 deg/s at full stick deflection (sensitivity 0.1 applies inside)
					const float padLook = 1200.f * deltaTime_;
					camera_.ProcessMouseMovement(lookX * padLook, lookY * padLook);
				}
			}
			if (!capM && internalCameraInput_) handleMouseLook_();

			// Finalize completed background work (asset decodes and the
			// like) on the main thread with the GL context current. The
			// budget keeps a burst of finished jobs from hitching a frame.
			jobs_.pumpCompletions(2.0f);

			// THE SWAP POINT, and the only one. Input has been polled, GL
			// finalises are done, no subsystem is mid-tick, no view is held and
			// no render pass is bound — and UpdateTransforms, the camera
			// director and RenderFrame have not run yet, so nothing downstream
			// has cached a handle into the scene about to be replaced.
			bool swappedThisFrame = false;
			if (sceneLoader_) swappedThisFrame = sceneLoader_->DrainPendingSwap();
			if (swappedThisFrame) {
				// A fresh scene is RENDERED once before it is SIMULATED. The
				// first frame after a swap would otherwise integrate against a
				// dt accumulated while the old scene was still up — which for a
				// slow load is an arbitrarily large step, and physics resolving
				// that with brand-new bodies is how things end up inside walls.
				fixedStep_.reset();
				// A pause menu's "Quit to menu" must not deliver a frozen main
				// menu, and a scene loaded while the editor was time-scaled
				// must not open in slow motion.
				paused_ = false;
				timeScale_ = 1.0f;

				// The director holds handles into the registry that was just
				// replaced, plus the last OUTPUT pose it rendered.
				// Scene::ResetToDefaults calls registry.clear(), so every one
				// of those handles is dead -- the new scene's first frame
				// would see want != active_ with lastOutputValid_ still true
				// and blend the opening shot from the PREVIOUS level's final
				// on-screen pose, sliding the camera through the new geometry.
				director_.reset();

				// A swap replaces the WHOLE caster set, which the dirty-caster
				// flow cannot express: the departed casters have no Transform
				// left to mark dirty, and the arrivals' dirty flags were
				// already consumed by SceneLoader's own UpdateTransforms. So
				// the UpdateTransforms below clears dirtyCasters_ and refills
				// nothing, and the new scene renders against the departed
				// scene's depth maps -- the menu's geometry casting shadows
				// on the level's ground until the camera happens to drift a
				// slice centre past its movement margin.
				renderer_.forceCSMUpdate();
			}

			// Game update: fixed steps (simulation) then per-frame variable step.
			// Camera/editor input above deliberately ignores pause/time scale.
			// Skipped entirely while gameplay is gated off (editor edit mode).
			int   fixedSteps = 0;
			bool  hasFixedConsumers = false;
			float gameDt = 0.f;
			// Scoped to the gameplay hooks ONLY: the editor's fly-camera block
			// above has already run off the same map, so the Scene view keeps
			// working while the game receives nothing.
			//
			// Both decisions -- the gameplay dt and the suppression -- come from
			// one pure function so a live rollback session can override them
			// in one place and a test can hold the rule without this window
			// (core/FrameGate.h; DETERMINISM.md T3, N5).
			const FrameGate gate = GateFrame(deltaTime_, paused_, timeScale_, gameplayInput_, sessionLive_);
			input_->setSuppressed(gate.suppressGameplayInput);
			if (gameplayEnabled_ && !swappedThisFrame) {
				gameDt = gate.gameDt;
				hasFixedConsumers = fixedUpdate_ || !fixedSubscribers_.empty();
				if (hasFixedConsumers) {
					// One accumulator drives BOTH the primary gameplay slot
					// and every subscriber (physics), so they always see the
					// same step count and never drift apart.
					fixedSteps = fixedStep_.advance(gameDt, [this](float fixedDt) {
						// Each tick is its own consumption phase: every
						// consumer within it observes the same input edges.
						input_->beginInputPhase();
						if (fixedUpdate_) fixedUpdate_(fixedDt);
						for (auto& s : fixedSubscribers_) {
							if (s.fn) s.fn(fixedDt);
						}
					});
				}
				if (gameDt > 0.f) {
					input_->beginInputPhase(); // variable-rate phase
					if (update_) update_(gameDt);
					for (auto& s : updateSubscribers_) {
						if (s.fn) s.fn(gameDt);
					}
				}
			}

			// A press latch exists for exactly one situation: a frame that
			// SHOULD have run a fixed tick but ran none, so a fixed-tick
			// consumer has not had its chance to see the press yet. In every
			// other case the latch is dropped, which keeps a press from being
			// replayed later.
			//
			// gameDt > 0 is part of "should have": while paused (or at
			// timeScale 0) NO tick is ever owed, so a latch would sit
			// indefinitely and fire the moment the user resumes -- a jump
			// from a keypress made minutes earlier, during the pause.
			// Edit mode is the same case via gameplayEnabled_.
			input_->setSuppressed(false); // editor/UI reads are never suppressed

			const bool awaitingTick = gameplayEnabled_ && !gate.suppressGameplayInput
			                       && hasFixedConsumers
			                       && gameDt > 0.f && fixedSteps == 0;
			// gameplayInput_ is part of "should have" for the same reason as
			// pause: with input off, nothing will ever consume the latch, so
			// holding it would fire a jump the moment the Game view regains
			// focus -- from a key pressed while the user was in the Scene view.
			if (!awaitingTick) input_->clearPressLatches();

			scene.UpdateTransforms();
			// Step Animation State Machines (smooth TRS interpolation, crossfade, 1D blend trees)
			// for both OpenGL and Vulkan RT. Honors gameDt (pause/timeScale) during Play Mode,
			// and ticks previewInEditMode entities at deltaTime_ in Edit Mode.
			AnimatorSystem::UpdateRegistry(scene.registry, gameplayEnabled_ ? gameDt : deltaTime_, gameplayEnabled_);

			// After UpdateTransforms so the camera entities' world matrices
			// are current — the view tracks gameplay with no frame lag. The
			// director picks the highest-priority enabled camera and blends
			// on switches. When no camera is usable the fly cam takes over —
			// restore its default lens first: the director wrote the LAST
			// scene camera's clip planes into camera_, and e.g. near=2/
			// far=60 would corrupt the fallback view for the whole session.
			if (renderFromSceneCamera_) {
				if (!director_.Update(scene.registry, deltaTime_, camera_)) {
					camera_.NearClip = Camera::NEAR_DEFAULT;
					camera_.FarClip = Camera::FAR_DEFAULT;
				}
			}

			// per-frame CPU breakdown: attribute a slow frame to 3D
			// submission vs editor UI vs present/vsync without guessing
			using perfClock_ = std::chrono::steady_clock;
			const auto tRender0_ = perfClock_::now();

			int fbw = 0, fbh = 0;
			window_.getFramebufferSize(fbw, fbh);
			if (customRender) {
				customRender(deltaTime_);
				const auto tRender1_ = perfClock_::now();
				using ms_ = std::chrono::duration<float, std::milli>;
				sceneRenderMs_ = 0.0f;
				uiMs_ = ms_(tRender1_ - tRender0_).count();
				swapMs_ = 0.0f;
				window_.pollEvents();
				continue;
			}
			if (sceneTarget_ && sceneTarget_->fbo() && sceneTarget_->width() > 0) {
				if (!skipDefaultSceneRender_ && glShader) {
					// scene -> offscreen target (editor viewport)...
					renderer_.RenderFrame(scene, *glShader, camera_,
						sceneTarget_->width(), sceneTarget_->height(), deltaTime_,
						sceneTarget_->fbo());
				}
				// ...UI -> window backbuffer
				glBindFramebuffer(GL_FRAMEBUFFER, 0);
				glViewport(0, 0, fbw, fbh);
				glClearColor(0.06f, 0.06f, 0.07f, 1.0f);
				glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
			}
			else if (fbw > 0 && fbh > 0 && glShader) {
				renderer_.RenderFrame(scene, *glShader, camera_, fbw, fbh, deltaTime_);
			}

			const auto tRender1_ = perfClock_::now();

			// Editor UI (after 3D draw)
			if (uiDraw_) uiDraw_(deltaTime_);

			const auto tUi1_ = perfClock_::now();
			window_.swapBuffers();
			const auto tSwap1_ = perfClock_::now();

			using ms_ = std::chrono::duration<float, std::milli>;
			sceneRenderMs_ = ms_(tRender1_ - tRender0_).count();
			uiMs_ = ms_(tUi1_ - tRender1_).count();
			swapMs_ = ms_(tSwap1_ - tUi1_).count();

			window_.pollEvents();
		}

		// Drain the pool BEFORE RunLoop returns: callers destroy their
		// locals (Scene, AssetManager, Shader) right after this, and the
		// derived app's members go next — a worker still decoding against
		// them would be a quit-during-load use-after-free. Finishing here
		// also runs every completion while the GL context and app state
		// are fully alive, so shutdown is deterministic.
		//
		// LOOPED because completions may chain-submit (the AssetManager's
		// decode queue launches the next load from a completion): after
		// waitIdle every finished job's completion is visible, so a pump
		// that runs ZERO completions proves nothing was submitted since —
		// the pool is quiescent. A single pass would return with workers
		// still running chained decodes.
		do {
			jobs_.waitIdle();
		} while (jobs_.pumpCompletions(1e6f) > 0);
	}

	void Application::handleMouseLook_()
	{
		GLFWwindow* win = window_.getGLFWwindow();
		if (!win) return;

		const int rmb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT);

		if (rmb == GLFW_PRESS) {
			if (!rotating_) {
				rotating_ = true;
				firstMouse_ = true;
				glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
			}

			double xpos, ypos;
			glfwGetCursorPos(win, &xpos, &ypos);

			if (firstMouse_) {
				lastX_ = xpos; lastY_ = ypos;
				firstMouse_ = false;
				return;
			}

			// Note: yaw increases with +x, pitch increases with -y
			float xoffset = static_cast<float>(xpos - lastX_);
			float yoffset = static_cast<float>(lastY_ - ypos);

			lastX_ = xpos; lastY_ = ypos;

			camera_.ProcessMouseMovement(xoffset, yoffset, true);
		}
		else {
			if (rotating_) {
				rotating_ = false;
				glfwSetInputMode(win, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
			}
			firstMouse_ = true; // reset when not rotating
		}
	}

	void Application::ScrollThunk_(GLFWwindow* w, double xoff, double yoff)
	{
		if (auto* self = static_cast<Application*>(glfwGetWindowUserPointer(w))) {
			// ACCUMULATED, not assigned: GLFW delivers one callback per scroll
			// event and a fast trackpad flick produces several inside a single
			// frame, so assignment would keep only the last — the faster you
			// flick, the less it would move.
			//
			// The x is negated to reach the engine's "positive means the content
			// moves that way" convention. GLFW's header specifies no direction
			// for xoffset at all, which is why this one sign has a manual verify
			// step rather than a claim.
			self->scrollAccum_ += glm::vec2(float(-xoff), float(yoff));
			// the editor zooms via ImGui wheel input instead (viewport-aware)
			if (self->internalCameraInput_) {
				self->camera_.ProcessMouseScroll(static_cast<float>(yoff));
			}
		}
	}
}
