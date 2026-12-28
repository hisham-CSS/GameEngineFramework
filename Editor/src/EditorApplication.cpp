#include <glad/glad.h> // raw GL for the Game view's framebuffer restore

#include "EditorApplication.h"

#include "Engine.h"                 // Renderer/Scene/Shader headers aggregated or include individually
#include "EditorImGuiLayer.h"
#include "EditorTitleBar.h"         // borderless window + custom title-bar caption
#include "ImGuiInputMap.h"
#include "OsShell.h"
#include "panels/SceneHierarchyPanel.h"
#include "panels/InspectorPanel.h"

#include "imgui.h"
#include "imgui_internal.h"  // BeginViewportSideBar: stack the title + menu rows
#include "ImGuizmo.h"

#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <vector>


//for the future for any initalization things that are required
void EditorApplication::Initialize()
{
    // Load resources once during initialization:
    MyCoreEngine::SetImageFlipVerticallyOnLoad(true); // or false
    // Register PrefabInstance up front so scenes carrying prefab instances
    // never drop their prefab links on load before the first PrefabSystem call.
    MyCoreEngine::PrefabSystem::RegisterPrefabComponent();

#ifdef CSE_EDITOR_TITLE_PANELS
    // Panels supplied by the title this editor was built with. The macro is not
    // set in Editor/CMakeLists.txt -- it arrives as an INTERFACE compile
    // definition on the title's editor library, so this call exists exactly
    // when something is linked that defines it. See EditorPanel.h.
    //
    // Here rather than in Run(): the registry only allocates and stores, it
    // touches no GL and no ImGui context, and doing it before the window opens
    // means a title whose panel construction is expensive pays for it during
    // startup rather than in the first frame.
    editor::RegisterTitlePanels(titlePanels_);
#endif

#ifdef CSE_HOST_TITLE_MODES
    // The game modes this build ships (Engine/src/core/GameMode.h). Same seam
    // as the panels above and the same guard mechanism -- the macro is not set
    // in Editor/CMakeLists.txt, it rides in as an INTERFACE compile definition
    // on UntitledFighterModes, so LINKING THE LIBRARY IS TURNING THE HOOK ON.
    // An editor built with no title compiles this call out, keeps an empty
    // registry, and previews the menu it previewed before modes existed.
    //
    // DECLARED IN THE ENGINE PRECISELY SO THIS HOST CAN CALL IT. The Player has
    // been calling the identical function since the seam landed; that both hosts
    // enter modes through one registration function is what stops the editor's
    // preview and the shipped game from drifting into two lists.
    //
    // Here, beside the panels, for the reason written above them and for one
    // more: registration order is MENU order (GameMode.h), and the menu that
    // reads it is installed in Run(). Registering in the constructor-side pass
    // means the registry is finished before anything can look at it, whatever
    // order Run() ends up doing things in.
    //
    // Nothing here touches GL either: a mode is constructed once and only
    // allocates in Enter(), which is the point of the registry owning them for
    // the process rather than building one per visit.
    MyCoreEngine::RegisterTitleGameModes(modes_);
#endif

    // What ships. Read here, beside the two registrations above and for the same
    // reason: it touches no GL and no ImGui context, and doing it before the
    // window opens means the Build Settings panel's first draw shows the real
    // list rather than a default that flickers into the real one.
    //
    // The path is working-directory-relative, exactly like ProjectSettings --
    // which is the same directory this editor already stages Exported/ into.
    loadBuildSettings_();
}

void EditorApplication::Run() {
    using namespace MyCoreEngine;

    Scene scene;

    SetOnContextReady([this, &scene]() {
        if (nativeVulkanMode_) {
            MyCoreEngine::RegisterBuiltinRHIBackends();
            initRhiProbe_("Vulkan");
            int fbw = 1280, fbh = 720;
            window().getFramebufferSize(fbw, fbh);
            swapW_ = static_cast<uint32_t>(std::max(1, fbw));
            swapH_ = static_cast<uint32_t>(std::max(1, fbh));
            swapVsync_ = false;
            setVSync(false);
            if (!rhiProbe_ || !rhiProbe_->CreateSwapchain(GetNativeWindow(), swapW_, swapH_, swapVsync_)) {
                throw std::runtime_error("Native Vulkan swapchain creation failed");
            }
            RHIVulkanNativeInfo vkInfo{};
            if (!rhiProbe_->GetNativeVulkanInfo(vkInfo) || !ui_.InitVulkan(GetNativeWindow(), vkInfo)) {
                throw std::runtime_error("Native Vulkan ImGui initialization failed");
            }
            if (vkRtRenderer_.Initialize(rhiProbe_.get(), "Exported/Shaders/rt_scene_v2.slang")) {
                vulkanRtViewport_ = true;
            }
            if (gameVkRtRenderer_.Initialize(rhiProbe_.get(), "Exported/Shaders/rt_scene_v2.slang")) {
                gameVulkanRtViewport_ = true;
            }
            if (!gameVkUiRenderer_.InitRHI(rhiProbe_.get())) {
                CSE_LOG_WARN("Editor", "Vulkan Game View 2D UI overlay renderer failed to initialize");
            }
            CSE_LOG_INFO("Editor", "Booted Native Vulkan 1.3 Swapchain Editor (Zero OpenGL Context)");
        } else {
            // GL context + GLAD are ready here
            ui_.Init(GetNativeWindow());
        }

        // Strip the OS title bar and drive our own (drawn in DrawMainMenuBar).
        // Must run after ui_.Init so we subclass ON TOP of ImGui's GLFW
        // wndproc hook and chain to it. Native resize/snap/maximise survive;
        // on non-Windows this is a no-op and the OS title bar stays.
        EditorTitleBar::Install(GetNativeWindow());

        // Multi-viewport input routing: keyboard/mouse polls go through
        // ImGui (aggregated across detached OS windows), and the editor
        // drives camera look/zoom itself in DrawViewport — the engine's
        // raw main-window mouse-look can't see panels on other monitors.
        installInput(std::make_unique<ImGuiInputMap>());
        setInternalCameraInput(false);

        // Default Editor to uncapped FPS (VSync off) so developers can measure
        // real frame budgets (200+ FPS target) immediately; toggle VSync live
        // from the Profiler header or Settings -> Rendering.
        setVSync(false);
#ifdef CSE_BUILD_SOURCE_DIR
        assetBrowser_.SetSourceRoot(CSE_BUILD_SOURCE_DIR);
#endif

        if (!nativeVulkanMode_) {
            // scene renders offscreen; the Scene panel displays (and resizes) it
            sceneTarget_.Create(1280, 720);
            SetSceneRenderTarget(&sceneTarget_);

            // The EDITOR module keeps its own GLAD pointer table — the engine's
            // loader only fills the DLL's. Raw GL calls from editor code (the
            // Game view's framebuffer restore) segfault on null pointers
            // without this. (Same per-module lesson as the test exes.)
            gladLoadGLLoader((GLADloadproc)glfwGetProcAddress);

            // Game view: separate target + renderer keyed to the game camera's
            // frustum (rendered on demand in DrawGameViewport)
            gameTarget_.Create(1280, 720);
            gameRenderer_.Setup(gameTarget_.width(), gameTarget_.height());
        }

        // SAFE: capture 'this' (EditorApplication) whose lifetime spans the run loop
        SetUICaptureProvider([this] {
            // Camera keys act only when the user is actually IN the viewport:
            // focused, hovered, or mid-RMB-look. The old rule ("fly unless
            // typing") predates multi-viewports — with input aggregated
            // across detached OS windows, it moved the camera while
            // scrolling/keyboarding in panels on other monitors. Text editing
            // still blocks regardless (WantTextInput).
            const bool inViewport = viewportFocused_ || viewportHovered_ || camLooking_;
            MyCoreEngine::Application::UICapture caps;
            // The GAME's UI counts too, not just ImGui's. inViewport follows
            // HOVER of the Scene image, while the game UI keeps receiving input
            // as long as the Game surface holds focus -- so moving the cursor
            // from the Game panel across the Scene viewport used to make capK
            // false while a game TextField still had focus, and Escape then
            // reached the quit path and closed THE EDITOR, losing unsaved work.
            //
            // A GAME MODE IS THE SAME BUG ONE LAYER UP, and it is worse. A fight
            // is not a UI document, so uiWorld_.wantsKeyboard() is false for the
            // whole time one is on screen: with the Game surface focused and the
            // cursor merely resting over the Scene image, capK went false, the
            // fly camera took A/D/W (which are also Fight.Left/Right/Up) AND
            // RunLoop's "Quit" check ran -- and "Quit" is Escape and gamepad
            // BACK, which is exactly what a mode means by "leave". Pressing Back
            // in a fight would have closed the editor. IGameMode::OwnsScreen
            // documents the pairing; modeHasTheKeyboard_() is this host's half.
            // A MODE OWNS THE KEYBOARD FOR AS LONG AS IT OWNS THE SCREEN, and
            // NOT only while the Game surface holds focus. Two bugs made that
            // the safe reading, and the second is why it is not focus-gated.
            //
            // FIRST, THE STALE TERM. `uiWorld_.wantsKeyboard()` is
            // `document().focused() != nullptr`, and uiWorld_ is NOT UPDATED AT
            // ALL while a mode owns the screen -- exactly the staleness the
            // textInput line below already guards against, in the same function,
            // with the reason written next to it. It was left unguarded here.
            // And it is reliably TRUE on the way in: a <Button> is focusable by
            // default and click-to-focus fires on the press edge, so the very
            // press that enters the mode focuses TRAINING and freezes that
            // answer for the whole fight. capK was therefore true forever, the
            // fly camera never came back, and the toolbar tooltip told the
            // author to click the Scene view -- which did nothing. The label
            // added to explain the input rules was itself misdirecting the fix.
            //
            // SECOND, AND THE REASON THE FOCUS GATE IS GONE. Guarding the stale
            // term alone leaves capK = `!inViewport` when a mode is up and the
            // author has clicked away: cursor resting over the Scene image makes
            // it FALSE, RunLoop's "Quit" check runs, and "Quit" is Escape and
            // gamepad BACK -- which is what a mode means by "leave". Pressing
            // Back in a fight would close THE EDITOR with unsaved work. That is
            // verbatim the failure the paragraph above says was eliminated, and
            // a focus-gated claim re-opens it every time focus moves.
            //
            // So the claim follows OwnsScreen, which is the thing that is true
            // for exactly as long as the hazard exists. The cost is real and
            // small: the Scene view's fly camera cannot be flown while a fight
            // is running in the Game panel. Stop gives it back, and the tooltip
            // says so. modeHasTheKeyboard_() stays -- the TOOLBAR still wants
            // the narrower question, because "where is input going" and "may the
            // editor act on this key" are different questions and only the
            // second one is a safety property.
            caps.keyboard = modes_.activeOwnsScreen() || ui_.WantTextInput() ||
                            (!modes_.activeOwnsScreen() && uiWorld_.wantsKeyboard()) ||
                            !inViewport;
            // the viewport is an ImGui window too — camera controls
            // must keep working while the mouse is over it
            caps.mouse = ui_.WantCaptureMouse() && !viewportHovered_;
            // Reported separately because `keyboard` above is mostly about
            // WHERE the pointer is, not about typing. Gameplay input keys off
            // this narrow flag alone.
            // Same widening as above: a space typed into the GAME'''s text field
            // is content, and without this it also fires whatever gameplay
            // action is bound to Space (InputMap binds "Jump" there by default).
            //
            // The previewed document's half drops out entirely while a mode owns
            // the screen, and NOT because of focus -- uiWorld_ is not updated at
            // all then, so whatever a menu text field believed on the way in is
            // frozen there for the whole fight. RunLoop clears the press latches
            // every frame `typing` is true, which would eat the mode's input
            // silently. Same reasoning as PlayerMain's capture provider, same
            // line. (activeOwnsScreen() alone, without the focus AND: staleness
            // is a property of the world not ticking, not of who has focus.)
            caps.textInput = ui_.WantTextInput() ||
                             (!modes_.activeOwnsScreen() && uiWorld_.wantsTextInput());
            return caps;
        });
    });

    auto drawEditorUi = [this, &scene](float dt) {

        // ---- the active mode's way out -------------------------------------
        //
        // A mode asks to leave (its Escape, its Back button, a match ending) and
        // the host drains the request at a frame boundary. GameMode.h is
        // emphatic about WHERE: not in a variable-rate update subscriber, which
        // is skipped while paused, at timeScale 0 and on the frame of a scene
        // swap -- a mode that asked to leave in any of those states would stay up
        // forever with its own Escape apparently dead. The editor has all three
        // states and a fourth of its own (edit mode gates the hooks off outright).
        //
        // THIS callback is the editor's "runs every frame regardless". It is
        // Application::SetUIDraw, called unconditionally from RunLoop after the
        // 3D pass, and it is the same slot PlayerMain drains from -- with one
        // difference worth stating, because the obvious alternative is wrong: the
        // GAME renderer's UI draw (where the mode's Draw lands) does NOT run when
        // the Game panel is closed, collapsed or camera-less, so draining there
        // would tie a mode's ability to leave to a panel being visible.
        //
        // FIRST in the frame, so a mode that asked to leave never draws again:
        // DrawGameViewport is called from further down this same lambda.
        modes_.DrainExitRequest();

        // Apply a requested layout between frames: LoadIniSettingsFromDisk
        // re-applies settings to live windows through the settings handlers'
        // ApplyAll, which must run outside NewFrame/Render.
        if (!pendingLayoutLoad_.empty()) {
            ImGui::LoadIniSettingsFromDisk(pendingLayoutLoad_.c_str());
            pendingLayoutLoad_.clear();
        }

        ui_.BeginFrame();
        ImGuizmo::BeginFrame();
        // one dockspace over the whole window: every panel becomes dockable
        ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_PassthruCentralNode);

        // File menu under the title bar (scene new/open/save/save-all).
        DrawMainMenuBar(scene);

        // Inspector arbitration baseline: captured BEFORE any panel runs so
        // viewport picks/drops count as "newly selected this frame" too
        const entt::entity selAtFrameStart = selected_;

        if (panels_.scene) DrawViewport(scene);
        else {
            // Same hazard the Game panel's else-branch below guards, and the
            // same fix. These three are written ONLY inside DrawViewport, so
            // closing the Scene panel froze them at whatever they were: close
            // it while hovering and `inViewport` stays true forever, so the
            // capture provider keeps handing the fly camera every keystroke and
            // Esc, and the game's UI never gets a key again. Closing it
            // mid-right-drag latched camLooking_ the same way.
            viewportHovered_ = false;
            viewportFocused_ = false;
            camLooking_ = false;
        }

        //Information Panel (reads the SCENE view's render stats — draw it
        //before the Game view renders and overwrites them)
        if (panels_.information) DrawInformationPanel(scene, dt);

        //Game view: what the primary camera entity sees
        if (panels_.game) DrawGameViewport(scene, sceneShader_, dt);
        else {
            // The gate is only updated INSIDE the panel, so closing the Game
            // view while it had focus during Play left gameplay input enabled
            // forever: Scene-view keys then drove the fly camera AND the
            // running scripts at once, with the explanatory hint hidden along
            // with the panel. No panel means no game focus.
            gameViewFocused_ = false;
            setGameplayInputEnabled(false);
        }

        // Engine/render controls. These used to be bare CollapsingHeaders,
        // which ImGui collects into its implicit "Debug##Default" fallback
        // window — and the fallback window can never dock. A real named
        // window makes them a first-class dockable panel.
        if (panels_.settings) {
        ImGui::SetNextWindowSize(ImVec2(360, 540), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Settings", &panels_.settings)) {
            // Grouped into tabs so rendering options live in one place and
            // editor/workflow options in another, instead of one flat list of
            // headers mixing "save scene" with "shadow bias". Scene = the file
            // + world; Rendering = everything visual; Editor = the tool itself.
            if (ImGui::BeginTabBar("SettingsTabs")) {
                if (ImGui::BeginTabItem("Rendering")) {
                    // Quality preset (HDRP-lite tiers): applies a performance
                    // preset across the render settings below. Custom = leave the
                    // individual settings untouched.
                    {
                        const char* kQ[] = { "Low", "Medium", "High", "Custom" };
                        int q = static_cast<int>(scene.GetQualityLevel());
                        ImGui::SetNextItemWidth(160.f);
                        if (ImGui::Combo("Quality", &q, kQ, IM_ARRAYSIZE(kQ))) {
                            renderer().ApplyQualityTier(
                                static_cast<MyCoreEngine::Scene::QualityLevel>(q), scene);
                            forceAllCSMUpdate_(); // shadow cascades/res may have changed
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip(
                                "Low / Medium / High apply a performance preset\n"
                                "(geometry LOD, projected-size cull, shadows, bloom, AA).\n"
                                "Aesthetic post (outline/grade/vignette) is left as you set it.\n"
                                "Custom leaves everything untouched.");
                        ImGui::Separator();
                    }

                    // Lighting: the sun + its shadows and the scene's direct
                    // light, together -- editing one usually means the other.
                    if (ImGui::CollapsingHeader("Lighting", ImGuiTreeNodeFlags_DefaultOpen)) {
                        if (ImGui::TreeNodeEx("Sun & Shadows", ImGuiTreeNodeFlags_DefaultOpen)) {
                            DrawSunShadowControls(scene);
                            ImGui::TreePop();
                        }
                        if (ImGui::TreeNode("Direct Light")) {
                            DrawLightControls(scene);
                            ImGui::TreePop();
                        }
                    }
                    DrawIBLHDRControls(scene);   // "Environment"
                    DrawRenderingToggles(scene); // "Post & Toggles"
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Editor")) {
                    // What happened at startup: loaded the project's startup
                    // scene, or fell back to a generated default. This was
                    // computed and only ever printed to stdout, so a user with
                    // no terminal could not tell a loaded scene from a
                    // defaulted one — while four doc pages told them to read it
                    // here.
                    if (!bootStatus_.empty()) {
                        ImGui::TextDisabled("Startup");
                        ImGui::TextWrapped("%s", bootStatus_.c_str());
                        ImGui::Separator();
                    }
                    DrawTimeControls();
                    DrawInputPanel();
                    DrawLayoutControls();
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Audio")) {
                    // The active backend after fallback: "Null" here means the
                    // device failed to open (headless / no sound card), so
                    // everything runs but stays silent.
                    ImGui::TextDisabled("Backend: %s", audio_.BackendName().c_str());
                    ImGui::Spacing();
                    ImGui::SetNextItemWidth(200.f);
                    // AlwaysClamp: Ctrl+Click accepts a typed value, and a >1
                    // master gain blew out the whole mix and was written to
                    // project.json, then silently clamped back on next boot.
                    if (ImGui::SliderFloat("Master volume", &masterVolume_, 0.0f, 1.0f, "%.2f",
                                           ImGuiSliderFlags_AlwaysClamp)) {
                        audio_.SetMasterVolume(masterVolume_); // live while dragging
                    }
                    // Persist once the drag settles, not every frame: master
                    // volume ships in project.json and the player boots at it.
                    if (ImGui::IsItemDeactivatedAfterEdit()) saveMasterVolume_();
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("Scales the whole mix. Saved to project.json;\n"
                                          "the shipped player boots at this volume.\n"
                                          "Per-source volume is on the Audio Source component.");
                    ImGui::EndTabItem();
                }
                if (ImGui::BeginTabItem("Engine v2")) {
                    // ---- Scripting Runtime Selector (CSharp / Wasm / Null) ----
                    if (ImGui::CollapsingHeader("Scripting Runtime", ImGuiTreeNodeFlags_DefaultOpen)) {
                        const auto availScripts = MyCoreEngine::ScriptBackendRegistry::Available();
                        const std::string curScript = scripts_.BackendName();
                        ImGui::BeginDisabled(playing_);
                        if (ImGui::BeginCombo("Backend##script", curScript.c_str())) {
                            for (const auto& name : availScripts) {
                                const bool sel = (name == curScript);
                                if (ImGui::Selectable(name.c_str(), sel)) {
                                    const MyCoreEngine::ScriptSettings ss = makeEditorScriptSettings_();
                                    if (scripts_.SetBackend(name, ss)) {
                                        scripts_.SetScene(&scene, assets_.get());
                                        scripts_.Rebuild(scene.registry);
                                        activeScriptBackend_ = name;
                                        saveEngineV2Settings_();
                                        engineV2Status_ = "Switched scripting backend to " + name;
                                        CSE_LOG_INFO("Editor", engineV2Status_);
                                    } else {
                                        engineV2Status_ = "Failed to initialize script backend: " + name;
                                        CSE_LOG_ERROR("Editor", engineV2Status_);
                                    }
                                }
                                if (sel) ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::EndDisabled();
                        if (playing_) {
                            ImGui::TextDisabled("Stop Play mode to switch scripting backend.");
                        }
                        if (ImGui::Button("Hot-Reload Scripts")) {
                            scripts_.Rebuild(scene.registry);
                            if (playing_) scripts_.Start(scene.registry);
                            engineV2Status_ = "Reloaded " + std::to_string(scripts_.InstanceCount()) +
                                              " script(s) on " + scripts_.BackendName();
                            CSE_LOG_INFO("Editor", engineV2Status_);
                        }
                        ImGui::SameLine();
                        const bool csBusy = csBuildRunning_.load();
                        ImGui::BeginDisabled(csBusy);
                        if (ImGui::Button(csBusy ? "Building C#..." : "Rebuild C# Scripts")) {
                            startCSharpBuild_();
                        }
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                            ImGui::SetTooltip("Runs `dotnet build` on the active C# project in the background and hot-reloads scripts.");
                        }

                        ImGui::Spacing();
                        ImGui::SetNextItemWidth(160.f);
                        ImGui::InputText("##newcs", newCSharpNameBuf_, sizeof(newCSharpNameBuf_));
                        ImGui::SameLine();
                        if (ImGui::Button("Create C# Behaviour")) {
                            createCSharpBehaviour_(newCSharpNameBuf_, true);
                        }
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Generates a [ScriptComponent] EntityBehaviour .cs file, opens it in your external IDE, and starts a C# build.");
                        }
                        if (!lastCreatedCSharpFile_.empty()) {
                            if (ImGui::SmallButton("Open Last .cs")) {
                                editor::OpenInExternalEditor(lastCreatedCSharpFile_);
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Show in Explorer")) {
                                editor::RevealInFileExplorer(lastCreatedCSharpFile_);
                            }
                        }

                        ImGui::Separator();
                        ImGui::TextUnformatted("External Script Editor (Roslyn LSP / IntelliSense)");
                        static constexpr editor::ExternalIdePreset kIdePresets[] = {
                            editor::ExternalIdePreset::Auto,
                            editor::ExternalIdePreset::VSCode,
                            editor::ExternalIdePreset::Cursor,
                            editor::ExternalIdePreset::VisualStudio,
                            editor::ExternalIdePreset::Rider,
                            editor::ExternalIdePreset::Neovim,
                            editor::ExternalIdePreset::SystemDefault,
                            editor::ExternalIdePreset::Custom,
                        };
                        const auto curPreset = static_cast<editor::ExternalIdePreset>(externalIdePresetIdx_);
                        if (ImGui::BeginCombo("External IDE##cs_ide", editor::ExternalIdePresetName(curPreset))) {
                            for (int i = 0; i < static_cast<int>(sizeof(kIdePresets) / sizeof(kIdePresets[0])); ++i) {
                                const bool sel = (externalIdePresetIdx_ == i);
                                if (ImGui::Selectable(editor::ExternalIdePresetName(kIdePresets[i]), sel)) {
                                    externalIdePresetIdx_ = i;
                                    editor::ExternalIdeConfig cfg;
                                    cfg.preset = kIdePresets[i];
                                    cfg.customCommand = customIdeCommandBuf_;
                                    editor::SetExternalIdeConfig(cfg);
                                }
                                if (sel) ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                        if (curPreset == editor::ExternalIdePreset::Custom) {
                            if (ImGui::InputText("Command##cs_custom_ide", customIdeCommandBuf_, sizeof(customIdeCommandBuf_))) {
                                editor::ExternalIdeConfig cfg;
                                cfg.preset = editor::ExternalIdePreset::Custom;
                                cfg.customCommand = customIdeCommandBuf_;
                                editor::SetExternalIdeConfig(cfg);
                            }
                            if (ImGui::IsItemHovered()) {
                                ImGui::SetTooltip("Placeholders: {workspace}, {solution}, {file}, {line}");
                            }
                        }
                        ImGui::Checkbox("Auto-Rebuild C# on Focus", &autoRebuildCSharpOnFocus_);
                        if (ImGui::IsItemHovered()) {
                            ImGui::SetTooltip("Automatically runs dotnet build and hot-reloads scripts when returning to the Editor after editing .cs files.");
                        }
                        if (ImGui::SmallButton("Open C# Project in IDE")) {
                            openCSharpProjectInIde_();
                        }
                        ImGui::SameLine();
                        ImGui::BeginDisabled(csBusy);
                        if (ImGui::SmallButton("Regenerate C# Project Files")) {
                            syncCSharpIdeWorkspace_(/*forceRewriteCsproj=*/true, /*runRestore=*/true);
                        }
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                            ImGui::SetTooltip("Rewrites CatSplat.SDK.props, GameScripts.csproj, <Project>.sln, .vscode/*, and runs dotnet restore for Roslyn LSP IntelliSense.");
                        }
                    }

                    // ---- RHI Backend & Hardware Ray Tracing Probe ----
                    if (ImGui::CollapsingHeader("RHI & Hardware Ray Tracing", ImGuiTreeNodeFlags_DefaultOpen)) {
                        if (nativeVulkanMode_) {
                            ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.f),
                                               "Native Vulkan 1.3 Swapchain Active (Zero OpenGL Context)");
                        }
                        const auto availRhi = MyCoreEngine::RegisteredRHIBackends();
                        const std::string curRhi = activeRenderBackend_.empty()
                            ? (rhiProbe_ ? std::string(rhiProbe_->Name()) : std::string("Vulkan"))
                            : activeRenderBackend_;
                        if (ImGui::BeginCombo("RHI Backend", curRhi.c_str())) {
                            for (const auto& name : availRhi) {
                                const bool sel = (name == curRhi);
                                if (ImGui::Selectable(name.c_str(), sel)) {
                                    activeRenderBackend_ = name;
                                    if (!nativeVulkanMode_) {
                                        initRhiProbe_(name);
                                    }
                                    saveEngineV2Settings_();
                                    renderBackendRestartPrompt_ = true;
                                }
                                if (sel) ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }

                        if (renderBackendRestartPrompt_) {
                            ImGui::TextColored(ImVec4(1.f, 0.8f, 0.3f, 1.f),
                                               "Renderer changed to %s (saved to project.json). Restart recommended for a clean GPU context.",
                                               activeRenderBackend_.c_str());
                            if (ImGui::SmallButton("Restart Editor Now")) {
                                restartEditorProcess_();
                            }
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Dismiss")) {
                                renderBackendRestartPrompt_ = false;
                            }
                        }

                        if (ImGui::Checkbox("Enable Hardware Ray Tracing (RayQuery)", &enableRayTracing_)) {
                            saveEngineV2Settings_();
                        }

                        if (rhiProbe_ && rhiProbe_->IsInitialized()) {
                            const auto& c = rhiProbe_->Capabilities();
                            ImGui::Text("GPU: %s (%u MB VRAM)", c.deviceName.c_str(), c.vramBudgetMB);
                            ImGui::Text("RayQuery: %s | RT Pipeline: %s | Compute: %s",
                                        c.supportsRayQuery ? "YES" : "No",
                                        c.supportsRayTracingPipeline ? "YES" : "No",
                                        c.supportsCompute ? "YES" : "No");
                            if (rhiProbe_->IsDeviceLost()) {
                                ImGui::TextColored(ImVec4(1.f, 0.35f, 0.3f, 1.f), "GPU Device Lost (VK_ERROR_DEVICE_LOST / TDR)!");
                            }
                            if (!nativeVulkanMode_ && ImGui::SmallButton("Reinitialize RHI Device")) {
                                initRhiProbe_(activeRenderBackend_);
                            }
                            if (!nativeVulkanMode_) ImGui::SameLine();
                            if (ImGui::SmallButton("Restart Editor")) {
                                restartEditorProcess_();
                            }
                        } else {
                            ImGui::TextDisabled("No active RHI probe initialized.");
                            if (ImGui::SmallButton("Initialize RHI")) {
                                initRhiProbe_(activeRenderBackend_);
                            }
                        }
                        ImGui::TextDisabled("Slang Shader Compiler: %s",
                                            MyCoreEngine::ShaderCompiler::IsAvailable() ? "Enabled (SPIR-V / HLSL / GLSL)" : "Unavailable");
                    }

                    if (!engineV2Status_.empty()) {
                        ImGui::Separator();
                        ImGui::TextWrapped("%s", engineV2Status_.c_str());
                    }
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
            }
        }
        ImGui::End();
        }

        //asset browser (P2-5) + async model ops (P4-3 phase 3).
        // Drawn BEFORE hierarchy/inspector so an asset click can hand the
        // Inspector over this same frame; an entity click later in the
        // frame wins back (Unity-style: last selection wins).
        {
            // finished AssetCooker run: collect the report, free the child
            if (validateRun_ && validateRun_->done) {
                validateRun_->reader.join();
                const int rc = validateRun_->proc.wait(); // reap on the main thread
                validateReport_ = std::move(validateRun_->output);
                validateReport_ += "\n(exit code " + std::to_string(rc) +
                    (rc == 0 ? " - clean)" : rc == 1 ? " - errors found)" : ")");
                validateRun_.reset(); // Subprocess dtor closes the child handles
                validateRunning_ = false;
                validateOpen_ = true; // reopen even if closed mid-run
            }

            // A running build, drained EVERY FRAME and NOT gated on
            // panels_.build. Poll() is what moves the child's stdout out of the
            // pipe; stop calling it and the OS buffer fills and the compiler
            // BLOCKS ON A WRITE -- so closing the Build Settings window would
            // wedge a build that was working, with no error anywhere and a
            // Cancel button that is no longer being drawn. Same reason the
            // AssetCooker collection above sits outside `if (panels_.assets)`.
            pollBuild_();
            pollCSharpBuild_(scene);
            pollCSharpFocusAutoRebuild_();

            assetIndex_.tick(dt, &jobs()); // throttled; the walk runs on a worker
            // gated off during play: an edit-mode drop landing mid-play
            // would spawn into the play scene, record no undo (recording
            // disabled), and be silently destroyed by Stop's restore —
            // deferring applies it to the restored edit scene instead
            if (!playing_) pollPendingModelOps_(scene);
            // Panels the editor did not compile, supplied by the title (see
            // EditorPanel.h). A no-op in a title-free build.
            //
            // Drawn HERE, among the editor's own panels and after the asset
            // tick, rather than in a section of their own: a title panel is a
            // dockable ImGui window like any other and the ordering that
            // matters is the one below -- assets before hierarchy/inspector, so
            // an asset click can hand the Inspector over this same frame. A
            // title panel participates in no such arbitration and so has no
            // claim on a particular slot.
            {
                editor::PanelContext pctx;
                // The editor's asset root, so a panel that opens authored files
                // resolves them the same way every other editor path does
                // rather than hardcoding a guess of its own.
                pctx.contentRoot = "Exported";
                pctx.playing = playing_;
                pctx.deltaTime = dt;
                titlePanels_.DrawVisible(pctx);
                if (!playing_) {
                    syncTitlePreview_(scene, titlePanels_.preview());
                } else if (!titlePreviewEntities_.empty()) {
                    clearTitlePreview_(scene);
                }
            }

            // The asset SCAN tick above always runs; only the panel draw and
            // its action handling are gated by visibility.
            if (panels_.assets) {
                const AssetBrowserActions aba = assetBrowser_.Draw(
                    scene.registry, selected_, assetIndex_, playing_,
                    (int)pendingModelOps_.size(), validateRunning_, &panels_.assets);
                if (!aba.loadScene.empty() && !playing_) {
                    loadSceneFromFile_(scene, aba.loadScene);
                }
                if (!aba.setStartup.empty()) {
                    setStartupScene_(aba.setStartup);
                }
                if (!aba.spawnModel.empty()) {
                    spawnModelEntity_(scene, aba.spawnModel,
                                      camera().Position + camera().Front * 10.f);
                }
                if (!aba.assignModel.empty()) {
                    assignModelToEntity_(scene, aba.assignModel, selected_);
                }
                if (aba.validateRequested && !validateRunning_) startValidate_();
                if (!aba.createCSharpScript.empty()) {
                    createCSharpBehaviour_(aba.createCSharpScript, true);
                }
                if (aba.rebuildCSharp) {
                    startCSharpBuild_();
                }
                if (!aba.attachScript.empty() && !playing_) {
                    attachScriptToEntity_(scene, selected_, aba.attachScript);
                }
                if (!aba.spawnPrefab.empty() && !playing_) {
                    instantiatePrefabEntity_(scene, aba.spawnPrefab,
                                             camera().Position + camera().Front * 10.f);
                }
                if (aba.createPrefabEntity != entt::null && !playing_) {
                    createPrefabFromEntity_(scene, aba.createPrefabEntity, aba.createPrefabDir);
                }
                // hand the INSPECTOR to the asset view; the entity selection
                // itself survives — "Assign to Selected Entity" depends on it
                if (aba.assetClicked) inspectorShowsAsset_ = true;
            }

            // Build Settings. The DRAW is gated on visibility; pollBuild_()
            // above is not, so a build survives this window being closed.
            if (panels_.build) {
                BuildPanelInputs bin;
                bin.load            = buildLoad_;
                bin.dirty           = buildDirty_;
                bin.preflight       = buildPreflightValid_ ? &buildPreflight_ : nullptr;
                bin.preflightStale  = buildPreflightStale_;
                bin.building        = (buildJob_ != nullptr);
                bin.progress        = buildProgress_;
                bin.report          = buildHaveReport_ ? &buildReport_ : nullptr;
                bin.log             = &buildLog_;
                bin.currentScene    = currentScenePath_;
                bin.playing         = playing_;
                bin.environmentProblem = buildEnvironmentProblem_();
                bin.focus           = buildFocus_;
                buildFocus_ = false; // one-shot; the menu item sets it again

                const BuildSettingsActions bpa =
                    buildPanel_.Draw(buildSettings_, bin, &panels_.build);

                // A list edit invalidates the cached preflight but does NOT
                // trigger a new one: preflight stats the scene list and walks
                // the staged asset root, and running that per keystroke in the
                // output field is exactly the per-frame cost its header warns
                // against. It goes stale, the panel says so, and the next
                // explicit Check (or the Build itself) resolves it.
                if (bpa.settingsChanged) {
                    buildDirty_ = true;
                    buildPreflightStale_ = true;
                }
                if (bpa.reloadRequested)   loadBuildSettings_();
                // Save and Discard are the same write; they differ only in what
                // the author agreed to. saveBuildSettings_ refuses a Malformed
                // load, so Discard clears that standing FIRST -- otherwise the
                // confirmation the panel just collected would do nothing.
                if (bpa.discardRequested) {
                    buildLoad_ = MyCoreEngine::BuildSettingsLoadResult{};
                    buildLoad_.status = MyCoreEngine::BuildSettingsStatus::Ok;
                    saveBuildSettings_();
                }
                else if (bpa.saveRequested) {
                    saveBuildSettings_();
                }
                if (bpa.preflightRequested) runBuildPreflight_();
                if (bpa.buildRequested)     startBuild_();
                if (bpa.cancelRequested && buildJob_) buildJob_->RequestCancel();
                // Opening a scene from the build list goes down the SAME path as
                // the asset browser's double-click: it clears the undo history
                // and forces a CSM rebuild, and a second copy of that would be a
                // second place to forget one of them.
                if (!bpa.openScene.empty() && !playing_) {
                    loadSceneFromFile_(scene, bpa.openScene);
                }
            }
        }

        // validation report window (AssetCooker child-process output)
        if (validateOpen_) {
            ImGui::SetNextWindowSize(ImVec2(560, 320), ImGuiCond_FirstUseEver);
            if (ImGui::Begin("Asset Validation", &validateOpen_)) {
                if (validateRunning_) {
                    ImGui::TextDisabled("running AssetCooker validate...");
                }
                else {
                    ImGui::BeginChild("##valout", ImVec2(0, 0), 0,
                                      ImGuiWindowFlags_HorizontalScrollbar);
                    ImGui::TextUnformatted(validateReport_.c_str());
                    ImGui::EndChild();
                }
            }
            ImGui::End();
        }

		//scene hierarchy
        if (panels_.hierarchy) {
            bool casterSetChanged = false;
            entt::entity savePrefabEntity = entt::null;
            hierarchy_.Draw(scene.registry, selected_, undo_, &panels_.hierarchy,
                            &casterSetChanged, &savePrefabEntity, playing_);
            // A deleted entity leaves its shadow baked into the cascades: the
            // caster set changed but no transform dirtied, which is the only
            // thing the incremental CSM update watches.
            if (casterSetChanged) forceAllCSMUpdate_();
            if (savePrefabEntity != entt::null && !playing_) {
                createPrefabFromEntity_(scene, savePrefabEntity, "Exported/Prefabs");
            }
        }

		//inspector: an entity newly selected this frame (hierarchy click,
		// viewport pick, spawn landing) reclaims it from the asset view;
		// a highlighted asset that vanished from disk drops back too
        if (panels_.inspector) {
        if (selected_ != entt::null && selected_ != selAtFrameStart) {
            inspectorShowsAsset_ = false;
        }
        const MyCoreEngine::AssetIndex::Node* assetNode = nullptr;
        if (inspectorShowsAsset_) {
            if (!assetBrowser_.selectedAsset().empty()) {
                assetNode = assetIndex_.find(assetBrowser_.selectedAsset());
            }
            if (!assetNode) {
                assetBrowser_.clearAssetSelection();
                inspectorShowsAsset_ = false;
            }
        }
        if (assetNode) {
            inspector_.DrawAsset(assetNode, &panels_.inspector);
        }
        else {
            InspectorPrefabAction prefabAct;
            if (inspector_.Draw(scene.registry, selected_, undo_, assets_.get(), &scripts_,
                                &audio_, &panels_.inspector, &prefabAct, playing_)) {
                // caster set changed without a transform dirtying (model swap /
                // remove / shadow toggle): stale shadows stay baked otherwise
                forceAllCSMUpdate_();
            }
            if (!playing_ && selected_ != entt::null && scene.registry.valid(selected_)) {
                switch (prefabAct.kind) {
                case InspectorPrefabAction::Kind::SaveNew:
                    createPrefabFromEntity_(scene, selected_, "Exported/Prefabs");
                    break;
                case InspectorPrefabAction::Kind::Apply:
                    applyPrefabInstance_(scene, selected_);
                    break;
                case InspectorPrefabAction::Kind::Revert:
                    revertPrefabInstance_(scene, selected_);
                    break;
                default: break;
                }
            }
        }
        }

        // If a script was just dropped onto a Hierarchy row or Inspector (or
        // edited to a .cs / .wasm file), automatically switch to the
        // matching scripting runtime and compile/reflect it immediately.
        if (!playing_ && selected_ != entt::null && scene.registry.valid(selected_)) {
            if (const auto* sc = scene.registry.try_get<MyCoreEngine::ScriptComponent>(selected_)) {
                if (selected_ != lastSyncedScriptEntity_ || sc->path != lastSyncedScriptPath_) {
                    lastSyncedScriptEntity_ = selected_;
                    lastSyncedScriptPath_ = sc->path;
                    if (!sc->path.empty()) {
                        const bool switched = ensureScriptBackendForPath_(scene, sc->path);
                        bool loadedMatch = false;
                        for (const auto& st : scripts_.Statuses()) {
                            if (st.entity == selected_ && st.path == sc->path) {
                                loadedMatch = true;
                                break;
                            }
                        }
                        if (switched || !loadedMatch) {
                            scripts_.Rebuild(scene.registry);
                        }
                    }
                }
            } else if (selected_ == lastSyncedScriptEntity_) {
                lastSyncedScriptPath_.clear();
            }
        }

        // commit any edit whose widget stopped being submitted this frame
        // (deselect while a text field was focused, tab switch, collapse)
        undo_.tickFrame(scene.registry);

        //undo/redo history (P2-7)
        if (panels_.edit) DrawEditHistory(scene);

        if (panels_.console) {
            auto ca = console_.Draw(scene.registry, &panels_.console);
            if (ca.hasSelectEntity && scene.registry.valid(ca.selectEntity)) {
                selected_ = ca.selectEntity;
                inspectorShowsAsset_ = false;
            }
        }

        {
            ProfilerPanel::FrameSample fs;
            fs.totalMs = dt * 1000.0f;
            fs.sceneRenderMs = frameSceneRenderMs();
            fs.uiMs = frameUiMs();
            fs.swapMs = frameSwapMs();
            fs.stats = scene.GetRenderStats();
            if (vulkanRtViewport_ && vkRtRenderer_.IsInitialized()) {
                const bool gameRt = gameVulkanRtViewport_ && gameVkRtRenderer_.IsInitialized() && panels_.game;
                const float rtMs = vkRtRenderer_.LastGpuMs() + (gameRt ? gameVkRtRenderer_.LastGpuMs() : 0.f);
                fs.isVulkanRt     = true;
                fs.sceneRenderMs  = rtMs;
                fs.swapMs         = nativeVulkanMode_ ? lastVulkanSwapMs_ : frameSwapMs();
                fs.uiMs           = std::max(0.f, frameUiMs() - rtMs - (nativeVulkanMode_ ? lastVulkanSwapMs_ : 0.f));
                fs.rtDispatches   = 2u + (gameRt ? 2u : 0u);
                fs.rtInstances    = vkRtRenderer_.LastInstanceCount();
                fs.rtBindlessMaps = vkRtRenderer_.BindlessTextureCount();
                fs.rtSkinnedBlas  = vkRtRenderer_.SkinnedEntityCount();
                fs.rtWidth        = sceneRtInterop_.lastW;
                fs.rtHeight       = sceneRtInterop_.lastH;
                fs.stats.draws    = fs.rtDispatches + 1u;
                fs.stats.instances = fs.rtInstances;
                fs.stats.lightsActive = vkRtRenderer_.LastActiveLightCount();
            }
            profiler_.PushSample(fs);
        }
        if (panels_.profiler) {
            bool vs = vsyncEnabled();
            profiler_.Draw(rhiProbe_.get(), nullptr, &panels_.profiler, &vs);
            if (vs != vsyncEnabled()) setVSync(vs);
        }
        // Skip the redundant OpenGL Scene pass whenever Vulkan RT owns the Scene viewport.
        SetSkipDefaultSceneRender(vulkanRtViewport_ && vkRtRenderer_.IsInitialized());
        if (panels_.materialEditor) {
            materialEditor_.Draw(scene.registry, selected_, &panels_.materialEditor);
        }

        // Ctrl+Z / Ctrl+Y (+ Ctrl+Shift+Z). Not while typing in a text
        // field (ImGui's own text-edit undo owns Ctrl+Z there), not while
        // a drag is in flight (rewinding history mid-manipulation corrupts
        // it — ImGuizmo would stomp the undone transform from its
        // drag-start anchors and the release-time push would erase the
        // entry that was just undone), and not during play (play-mode
        // changes are discarded on Stop, not undone).
        ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && !io.WantTextInput && !gameIsTyping_() &&
            !ImGuizmo::IsUsing() && !undo_.editActive() &&
            ImGui::GetDragDropPayload() == nullptr &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
            // popup gate: starting play with a modal open would soft-lock it
            // (modal buttons inherit the play-mode disabled flag, modals
            // can't be Escape-closed, and the modal blocks clicking Stop)
            // the drag gates also protect Ctrl+P: toggling play mid-drag
            // would snapshot/restore around a half-applied manipulation and
            // leak play-pose transforms into the edit scene and history.
            // The drag-drop gate stops undo/redo from destroying an entity
            // whose handle is mid-flight in a hierarchy drag payload.
            if (!playing_) {
                if (ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
                    if (io.KeyShift) doRedo_(scene); else doUndo_(scene);
                }
                else if (ImGui::IsKeyPressed(ImGuiKey_Y, false)) {
                    doRedo_(scene);
                }
            }
            if (ImGui::IsKeyPressed(ImGuiKey_P, false)) {
                if (io.KeyShift) {
                    if (!playing_ && selected_ != entt::null && scene.registry.valid(selected_)) {
                        createPrefabFromEntity_(scene, selected_, "Exported/Prefabs");
                    }
                } else {
                    if (playing_) stopPlay_(scene); else startPlay_(scene);
                }
            }
        }

        if (nativeVulkanMode_) {
            const auto tSwap0 = std::chrono::steady_clock::now();
            void* cmdBuf = nullptr;
            void* fb = nullptr;
            uint32_t sw = 0, sh = 0;
            if (rhiProbe_ && rhiProbe_->BeginSwapchainFrame(cmdBuf, fb, sw, sh)) {
                ui_.EndFrameVulkan(cmdBuf);
                rhiProbe_->EndSwapchainFrame();
            } else {
                ImGui::EndFrame();
            }
            if (rhiProbe_ && rhiProbe_->IsInitialized() && !rhiProbe_->IsDeviceLost()) {
                rhiProbe_->EndFrame();
            }
            const auto tSwap1 = std::chrono::steady_clock::now();
            lastVulkanSwapMs_ = std::chrono::duration<float, std::milli>(tSwap1 - tSwap0).count();
        } else {
            ui_.EndFrame();
            if (rhiProbe_ && rhiProbe_->IsInitialized() && !rhiProbe_->IsDeviceLost()) {
                rhiProbe_->EndFrame();
            }
        }
    };
    SetUIDraw(drawEditorUi);

    // Edit mode by default: gameplay hooks (FixedUpdate/Update) only tick
    // between Play and Stop. The Player never touches this and always ticks.
    setGameplayEnabled(false);

    if (nativeVulkanMode_) {
        InitVulkanWindow();
    } else {
        // Make GL ready before creating any GL objects (Shaders, Models)
        InitGL();
    }
    assets_ = std::make_unique<AssetManager>();

    // Scene swapping goes through one place now. Created here because it needs
    // both the Scene and the AssetManager, and BEFORE the Install* calls below
    // so physics/scripts/audio can subscribe their own teardown to it.
    sceneLoader_ = std::make_unique<MyCoreEngine::SceneLoader>(scene, *assets_);
    // The Application's pool, so RequestSwapAsync can warm a scene's models on
    // workers instead of importing them inside the swap. Without this the async
    // request is simply the synchronous one.
    sceneLoader_->SetJobSystem(&jobs());
    setSceneLoader(sceneLoader_.get());
    editModeGate_.playing = &playing_;
    sceneLoader_->AddObserver(&editModeGate_);
    // The editor's own derived state. This used to live inside
    // loadSceneFromFile_, which is exactly why a GAME-initiated swap (a menu
    // button in the running game) would have left the editor holding stale
    // handles: there was no way to reach it except through the File menu.
    sceneLoader_->AddObserver(
        [this](MyCoreEngine::Scene&) {          // will unload
            selected_ = entt::null;   // every entity handle is about to die
            undo_.clear();            // ...including all of the history's
            gameDirector_.reset();    // ...and the Game view's camera handles
            pendingModelOps_.clear(); // in-flight ops were aimed at the old scene
            // A mode does not survive the scene it was entered from. It holds no
            // entity handle -- UntitledFighterMode never touches ctx_.scene at
            // all -- so this is not the stale-handle reset the four lines above
            // are. It is that a mode is entered from a MENU in a particular
            // scene, and a swap means the game went somewhere else; leaving it up
            // over the new scene would also leave its action names (Fight.*)
            // bound in the shared InputMap of a scene that never asked for them.
            //
            // HERE rather than at the call sites, for the reason the four lines
            // above are here: this observer is the only thing every swap goes
            // through, including the GAME-initiated ones the editor did not
            // start. Leave() is safe and idempotent with nothing active, so the
            // paths that already left (stopPlay_) pay nothing to pass through.
            modes_.Leave();
            // Play is now standing on a scene it did not start in, so Stop
            // cannot restore its snapshot over the top. Deliberately does NOT
            // clear playSnapshot_: it is the fallback if the reload fails.
            if (playing_) playSwapped_ = true;
        },
        [this](MyCoreEngine::Scene& s) {        // did load
            // Re-apply the quality tier: the perf toggles serialize, but the
            // CSM cascade/resolution half of a tier lives on the Renderer and
            // is not serialized, so a loaded High scene would get default
            // shadows without this.
            if (s.GetQualityLevel() != MyCoreEngine::Scene::QualityLevel::Custom)
                renderer().ApplyQualityTier(s.GetQualityLevel(), s);
            // Wholesale replacement bypasses the departure-sphere dirty-caster
            // flow: the old scene's shadows would stay baked into cascades the
            // new content never touches.
            forceAllCSMUpdate_();
            vkRtRenderer_.ResetTemporalHistory();
            gameVkRtRenderer_.ResetTemporalHistory();
            // Rebuild script reflection instances in Edit mode so [SerializeField]
            // values appear immediately in the Inspector without entering Play mode.
            if (!playing_) {
                scripts_.Rebuild(s.registry);
            }
        });
    // Report what a swap did, wherever it came from — including the ones the
    // editor did not initiate.
    sceneLoader_->SetOnSwapComplete([this](const MyCoreEngine::SceneSwapResult& r) {
        // The menu's log first: it touches only the shared data source, which
        // is safe even on the re-entrant path (RequestSwap reports Invalid and
        // Superseded synchronously, from inside a UI action).
        MyCoreEngine::MenuUIReportSwap(uiWorld_, r);
        switch (r.status) {
        case MyCoreEngine::SceneSwapStatus::Ok:
            // The File menu's target follows the scene that is actually open,
            // so a game-initiated swap doesn't leave Save pointing at the file
            // the author left three scenes ago.
            std::snprintf(currentScenePath_, sizeof(currentScenePath_), "%s",
                          r.path.c_str());
            setSceneStatus_(r.report.complete()
                ? "Loaded " + r.path
                : "Loaded " + r.path + " - " +
                      std::to_string(r.report.failedModels.size() +
                                     r.report.rejectedModels.size()) +
                      " model(s) missing (see log)");
            break;
        case MyCoreEngine::SceneSwapStatus::Superseded:
            break; // a request replaced before it ran is not news
        default:
            setSceneStatus_("Scene load FAILED: " + r.message);
            break;
        }
    });
    std::unique_ptr<Shader> shader;
    if (!nativeVulkanMode_) {
        shader = std::make_unique<Shader>("Exported/Shaders/vertex.glsl",
            "Exported/Shaders/frag.glsl");
        sceneShader_ = shader.get(); // the Game view renders with the same shader
        assert(glfwGetCurrentContext() != nullptr);
    } else {
        sceneShader_ = nullptr;
    }

    // Boot content comes from the SCENE FILE, never from code.
    //
    // This used to build a 20x20 backpack grid + Ground + Hero + Main Camera
    // here on every launch, which made the editor lie about what a scene
    // contains: your saved file was never what you saw at startup, so
    // authored components (physics especially) looked like they "didn't
    // save" — they saved fine, the hardcoded scene just replaced them before
    // you ever saw them. The editor now opens the same startup scene the
    // player ships with, so the two agree by construction.
    {
        MyCoreEngine::ProjectSettings settings;
        settings.Load(); // Exported/project.json
        masterVolume_ = settings.masterVolume; // mirror it (AudioWorld has no getter)
        activeScriptBackend_ = settings.scriptBackend;
        activeRenderBackend_ = settings.renderBackend.empty() ? "Vulkan" : settings.renderBackend;
        enableRayTracing_ = settings.enableRayTracing;

        if (!nativeVulkanMode_) {
            MyCoreEngine::RegisterBuiltinRHIBackends();
            initRhiProbe_(activeRenderBackend_);
        }
        // Allow launching directly into a specific scene (e.g. Editor.exe --vulkan Exported/vulkan_showcase.json)
        std::string cliScene;
        {
            const auto& args = Application::StartupCommandLine();
            for (std::size_t i = 1; i < args.size(); ++i) {
                const std::string& a = args[i];
                if (a == "--scene" && i + 1 < args.size()) { cliScene = args[i + 1]; break; }
                if (a == "--vulkan" || a == "--opengl") continue;
                if (a.rfind("--project=", 0) == 0) continue;
                if (a.size() >= 2 && a[0] == '-' && a[1] == '-') { ++i; continue; }
                cliScene = a;
                break;
            }
        }
        const std::string startup = !cliScene.empty()
            ? cliScene
            : (settings.startupScene.empty() ? std::string("Exported/scene.json") : settings.startupScene);

        MyCoreEngine::SceneSerializer bootSerializer(scene, *assets_);
        if (bootSerializer.Load(startup)) {
            std::snprintf(currentScenePath_, sizeof(currentScenePath_), "%s", startup.c_str());
            bootStatus_ = "Loaded startup scene: " + startup;
            renderer().setExposure(scene.PostFX().exposure);
            // Frame the Scene View fly camera on the scene's primary camera at startup
            // so opening scenes like Exported/vulkan_showcase.json lands on the intended view.
            scene.UpdateTransforms();
            for (auto [ce, cxf, ccomp] : scene.registry.view<Transform, CameraComponent>().each()) {
                if (!ccomp.enabled) continue;
                const glm::vec3 pos(cxf.modelMatrix[3]);
                const glm::vec3 fwd = glm::normalize(glm::vec3(cxf.modelMatrix * glm::vec4(0.f, 0.f, -1.f, 0.f)));
                camera().Position = pos;
                camera().Pitch = glm::clamp(glm::degrees(std::asin(glm::clamp(fwd.y, -1.f, 1.f))), -89.f, 89.f);
                camera().Yaw   = glm::degrees(std::atan2(fwd.z, fwd.x));
                camera().ProcessMouseMovement(0.f, 0.f);
                break;
            }
            // Same re-apply loadSceneFromFile_ does. The CSM half of a tier
            // lives on the Renderer and is deliberately not serialized, so
            // without this the boot path was the ONE entry into a file that
            // left default shadows: opening the editor and then pressing Load
            // Scene on the very same file visibly changed shadow quality, and
            // only the second state matched the shipped player.
            if (scene.GetQualityLevel() != MyCoreEngine::Scene::QualityLevel::Custom)
                renderer().ApplyQualityTier(scene.GetQualityLevel(), scene);
        }
        else {
            createDefaultScene_(scene);
            bootStatus_ = "No scene at '" + startup + "' — created a default scene";
        }
        std::cout << "EDITOR: " << bootStatus_ << std::endl;
    }

    // Demo gameplay (shared with the standalone player): spin entities named
    // "Hero". Only ticks between Play and Stop here — the gameplay gate is
    // off in edit mode.
    // Physics steps on the fixed tick as a SUBSCRIBER, so a game's own
    // gameplay hook (Application::SetFixedUpdate) still composes with it.
    // Bodies are built on Play (startPlay_) and destroyed on Stop, so edit
    // mode stays static.
    MyCoreEngine::InstallPhysics(*this, scene, physics_);

    // AFTER physics, so a script's OnFixedUpdate sees the poses the solver
    // just produced rather than last tick's.
    // Input is deliberately NOT bound here: installInput() can swap the map
    // (the editor uses an ImGui-routed one that aggregates across detached
    // viewports), which would leave a dangling pointer. startPlay_ binds
    // whatever map is current instead.
    {
        const MyCoreEngine::ScriptSettings ss = makeEditorScriptSettings_();
        MyCoreEngine::InstallScripting(*this, scene, scripts_, &physics_, nullptr,
                                       activeScriptBackend_, ss);
        if (activeScriptBackend_.empty()) {
            activeScriptBackend_ = scripts_.BackendName();
        }
        scripts_.SetScene(&scene, assets_.get());
        scripts_.Rebuild(scene.registry);

        // Sync C# IDE/LSP workspace files (.sln, CatSplat.SDK.props, .vscode/*)
        // and register the workspace context with OsShell so opening any script
        // launches external IDEs with full Roslyn IntelliSense.
        syncCSharpIdeWorkspace_(false, false);

        // If this project uses C# and already has .cs files but hasn't built its
        // GameScripts.dll yet (e.g. freshly created via Cat Splat Hub), kick off
        // a background build automatically so scripts reflect immediately.
        {
            std::error_code ec;
            if (activeScriptBackend_ == "CSharp" &&
                MyCoreEngine::CSharpProject::HasCSharpSourceFiles("") &&
                (ss.defaultAssemblyPath.empty() || !std::filesystem::exists(ss.defaultAssemblyPath, ec))) {
                startCSharpBuild_();
            }
        }

        // In-game UI on the GAME renderer only. The Scene view is the authoring
        // camera, so game UI would just be in the way there; the Game view is
        // the "what ships" preview and must show the same HUD the Player draws,
        // built from the same definition so the two cannot drift.
        // The UI comes from the SCENE: entities carrying a UIDocumentComponent,
        // whose .cxml and .cstyle hot-reload. Edit either while the editor runs and
        // the Game view updates in place, with no rebuild and without losing
        // the scene you were testing.
        // The atlas size is the unit `font-scale` multiplies, so it is a shared
        // constant rather than a literal here -- see Font.h.
        if (nativeVulkanMode_) {
            if (!uiFont_.LoadFromFileRHI(rhiProbe_.get(), "Exported/Fonts/Roboto.ttf",
                                         MyCoreEngine::kUIFontAtlasPixels)) {
                std::cout << "EDITOR: Vulkan UI font missing - drawing without text" << std::endl;
            }
            uiTextures_.SetRHIBackend(rhiProbe_.get());
        } else {
            if (!uiFont_.LoadFromFile("Exported/Fonts/Roboto.ttf",
                                      MyCoreEngine::kUIFontAtlasPixels)) {
                std::cout << "EDITOR: UI font missing - drawing without text" << std::endl;
            }
        }
        uiWorld_.SetFont(&uiFont_);
        uiWorld_.SetTextureCache(&uiTextures_);
        // ImGui's clipboard rather than GLFW's: it is already wired to the
        // platform backend and is what the rest of the editor uses.
        uiWorld_.SetClipboardHandlers(
            [](const std::string& t) { ImGui::SetClipboardText(t.c_str()); },
            [] { const char* t = ImGui::GetClipboardText(); return std::string(t ? t : ""); });
        // The two things a file cannot carry: a named action and a converter.
        MyCoreEngine::InstallDemoUIContent(uiWorld_);

        // ---- game modes ------------------------------------------------------
        //
        // WHAT A MODE IS TO THIS HOST, because the answer decides everything
        // below and half of it is a refusal.
        //
        // A mode is a thing the host is IN: it takes the fixed tick, the screen
        // and the keyboard (GameMode.h). The editor is a host that is also an
        // editor, so all three of those are things it already has other users
        // for, and the shape that falls out is:
        //
        //   A MODE LIVES INSIDE A PLAY SESSION. Play does not enter one directly.
        //   Play starts the session exactly as it always has; the MENU previewed
        //   in the Game view enters the mode, which is precisely how the shipped
        //   player does it and is the flow the author actually reported (Play,
        //   click TRAINING, "No game modes in this build."). Stop leaves it.
        //
        // That is not a preference, it is what the existing gates already say
        // three times over, and it is worth writing them down because each one
        // would have to be UNDONE to get the alternative:
        //
        //   1. The menu's verbs are refused while stopped. `allowHostMutation`
        //      below is [this]{ return playing_; } and MenuUIContent checks it
        //      before every verb including this one, so a mode simply cannot be
        //      entered from edit mode. That hook predates modes entirely.
        //   2. A MODE'S FIXED TICK IS THE PLAY SESSION'S FIXED TICK. RunLoop
        //      skips the gameplay hooks wholesale while gameplayEnabled_ is off,
        //      which is the editor's definition of edit mode, so a mode entered
        //      while stopped would sit on screen and never be ticked once.
        //   3. Its keys are the session's keys. setGameplayInputEnabled is
        //      `playing_ && gameSurfaceFocused_`, and the mode binds A/D/W --
        //      the fly camera's keys -- so a mode reading input outside a
        //      session would drive the fight and the editor camera together.
        //
        // THE ALTERNATIVE, AND WHAT IT WOULD COST. Letting a mode be entered in
        // edit mode means calling setGameplayEnabled(true) for it, and that flag
        // is not a mode switch: it is the ONE gate on the whole fixed pipeline,
        // shared with the physics and scripting subscribers. Turning it on would
        // start stepping the solver over the scene the author is editing, with no
        // Play pressed, no snapshot taken and therefore nothing to restore from
        // -- edit-mode poses mutated by a fight that has nothing to do with them.
        // The narrower version (a second gate that ticks the mode but not the
        // subscribers) is a change to Application's loop, not to this seam, and it
        // buys an entry point the shipped player does not have.
        //
        // DOES STOP ALWAYS LEAVE, OR ONLY WHEN PLAY ENTERED? The question does
        // not arise, and that is the point of answering the first one properly:
        // Play is the only door in, so "a mode is active" implies "Play entered
        // it". stopPlay_ therefore leaves unconditionally, and Leave() is
        // documented safe with nothing active, so the ordinary Stop that never
        // saw a mode pays one branch. A half-answer here -- Stop leaving only the
        // modes it remembers starting -- is exactly what produces a mode still
        // ticking over a stopped scene.
        //
        // AND THE SCENE UNDERNEATH KEEPS RUNNING, deliberately. A fight is not a
        // scene (FightSession owns a POD GameState and no entities), so the
        // loaded scene is not the fight's world -- it is whatever the session was
        // standing in when the menu button was pressed, and the mode paints an
        // opaque backdrop over it. The editor does NOT stop simulating it, for
        // three reasons: the Player does not either, and this panel exists to
        // preview what ships; the scene's ticks come from the same accumulator as
        // the mode's, so suppressing one without the other means unsubscribing
        // physics mid-session; and everything it mutates is play-session state,
        // which Stop discards wholesale (stopPlay_'s snapshot restore) -- so the
        // author's FILE is never touched by a fight running over it. What was
        // worth fixing is not the ticking but the silence about it, and the Game
        // panel's toolbar now names the mode that is up.
        //
        // What DOES stop is the scene's UI: uiWorld_ is not updated while a mode
        // owns the screen (see the Game view's UI draw), because Update is what
        // dispatches clicks and moves focus, and a live menu sitting under a
        // fight takes presses nobody can see. Same rule as the Player, same line.

        // Everything a mode is handed on entry, built in ONE place so that this
        // host cannot hand out two different contexts.
        //
        // A FACTORY rather than a stored struct, for the reason PlayerMain gives:
        // it is evaluated at ENTRY, and the font may not have finished baking when
        // this lambda is written. Everything it names is host-lifetime -- `scene`
        // is Run()'s local, which outlives RunLoop, and the rest are members.
        const auto modeContext = [this, &scene] {
            MyCoreEngine::GameModeContext ctx;
            ctx.app = this;
            ctx.scene = &scene;
            // May be null, which GameModeContext documents as allowed: the font
            // load above prints and carries on.
            ctx.font = uiFont_.IsValid() ? &uiFont_ : nullptr;
            // The editor's asset root -- the same "Exported" every other editor
            // path resolves against, and the same string the title PANELS are
            // handed (editor::PanelContext::contentRoot). A mode that opens
            // authored content joins onto this rather than guessing.
            ctx.contentRoot = "Exported";
            // The editor's asset cache, created once GL is up (M3.4b); the
            // lambda is evaluated at mode ENTRY, after that.
            ctx.assets = assets_.get();
            return ctx;
        };

        // The active mode's simulation step. SetFixedUpdate is the PRIMARY fixed
        // slot, reserved by Application.h for "a game's own hook", and the editor
        // has never used it -- physics is an AddFixedUpdate subscriber and is
        // unaffected by taking it. Same slot the Player uses, so a mode is ticked
        // at the same point in the loop in both hosts.
        //
        // GATED BY gameplayEnabled_ ALREADY, which is the editor's edit/play
        // switch: this lambda is simply not called in edit mode. That is why
        // there is no `if (playing_)` here -- a second copy of the gate that
        // could disagree with the first.
        SetFixedUpdate([this](float dt) {
            if (MyCoreEngine::IGameMode* m = modes_.active()) m->FixedTick(dt);
        });
        // Per-frame. A SUBSCRIBER rather than SetUpdate, because scripting
        // already occupies the subscriber list and the primary variable slot is
        // the matching reservation to the one above.
        //
        // This is where the mode reads its Escape (UntitledFighterMode::Update
        // reads "Quit"), so the request is MADE here and DRAINED from the
        // top-level UI draw -- which runs even on the frames this does not.
        AddUpdate([this](float dt) {
            if (MyCoreEngine::IGameMode* m = modes_.active()) m->Update(dt);
        });

        // The menu's verbs, with the editor's three refusals wired in. The Game
        // panel dispatches the running document's clicks even while STOPPED, so
        // without these a menu button in a document being AUTHORED would change
        // the master volume, retune the renderer, or close the editor.
        menuHooks_.app = this;
        menuHooks_.scene = &scene;
        menuHooks_.renderer = &gameRenderer_;   // the view the game is previewed in
        menuHooks_.audio = &audio_;
        menuHooks_.initialVolume = masterVolume_;
        menuHooks_.allowHostMutation = [this] { return playing_; };
        // Quit must not take the EDITOR down. Stopping the session is the
        // honest analogue of a game closing.
        menuHooks_.onQuit = [this, &scene] {
            if (playing_) stopPlay_(scene);
        };
        // The editor keeps its own mirror of a value AudioWorld cannot be asked
        // for, so it owns persistence or the two desync.
        menuHooks_.onMasterVolume = [this](float v) {
            masterVolume_ = v;
            saveMasterVolume_();
        };
        // A tier's CSM half lives on the Renderer and is not serialized, and the
        // editor has TWO renderers.
        menuHooks_.onQualityChanged = [this] { forceAllCSMUpdate_(); };
        // The modes, and the verb that enters one. THIS IS THE LINE THAT USED TO
        // SAY "a known gap": the menu previewed here showed the four authored
        // verbs and none of the mode verbs the shipped player shows, which was
        // the one place this editor did not preview exactly what ships. A title
        // front end loaded into the Game view drew its TRAINING button (it is
        // typed markup, not a bound slot), the click reached `menuEnterMode0`,
        // and the status line answered "No game modes in this build."
        //
        // TWO FIELDS, BOTH OR NOTHING. MenuUIContent publishes
        // `(h.modes && h.onEnterMode) ? h.modes->Count() : 0`, so setting one of
        // them leaves every `if="menuModeN"` slot false and the feature entirely
        // invisible -- no error, no empty button, nothing to notice, on a build
        // whose binary contains the mode. PlayerMain.cpp:451 records that exact
        // one-field miss costing a debugging session; this comment is here so it
        // costs nothing to repeat.
        //
        // `modes` is a pointer, and the flags are re-derived from it every frame
        // by MenuUIPublishCounters below -- so an empty registry (a title-free
        // editor) publishes four absent slots and the previewed menu is identical
        // to the one from before modes existed.
        menuHooks_.modes = &modes_;
        // THE HOST ENTERS, NOT THE MENU: GameModeContext carries this
        // executable's Font and its asset root, which MenuUIContent has no
        // business acquiring. The returned string is empty on success or a
        // message for the menu's own status line -- the same line a failed scene
        // load lands on, which is what the author will be looking at.
        menuHooks_.onEnterMode = [this, modeContext](int index) -> std::string {
            // THE EDITOR'S OWN RULE, STATED BY THE EDITOR. It is currently
            // unreachable -- MenuUIContent consults allowHostMutation first and
            // refuses every verb while stopped -- and it is written anyway,
            // because that hook belongs to the menu and this one belongs to this
            // host. The day a second entry point exists (a toolbar button, a
            // command palette) it will call THIS lambda and not that gate, and
            // "a mode ticks on the play session's fixed tick" is a fact about
            // the editor rather than about the menu.
            if (!playing_) {
                return "Press Play first - a mode runs on the play session's tick";
            }
            std::string error;
            if (!modes_.Enter(index, modeContext(), error)) {
                std::cerr << "[editor] game mode " << index << " refused: "
                          << error << std::endl;
                return error;
            }
            // The Game surface is what feeds a mode its keys
            // (setGameplayInputEnabled is `playing_ && gameSurfaceFocused_`), and
            // it is ALREADY focused on every real path in: the menu button was
            // clicked on that surface, which is what latched the flag. Said out
            // loud rather than assumed, because the toolbar's "Click the image to
            // give input to the game" is the recovery if it ever is not.
            std::cout << "EDITOR: entered game mode '"
                      << modes_.DisplayNameAt(index) << "'." << std::endl;
            return {};
        };
        MyCoreEngine::InstallMenuUIContent(uiWorld_, menuHooks_);
        gameUiDraw_ = [this, &scene](MyCoreEngine::Renderer2D& r2d,
                                     int w, int h, float dt) {
            // The Inspector reports what the scale settings resolve to, and this
            // is the only place that knows the real UI surface. FIRST, above the
            // mode branch below, because it is a fact about the SURFACE rather
            // than about what is drawn on it -- leaving it under the branch made
            // the Inspector report the size from before a fight started, for as
            // long as the fight was up.
            inspector_.SetUISurfaceSize(float(w), float(h));

            // ---- the active game mode, first -------------------------------
            //
            // w and h are gameTarget_'s, i.e. THE GAME VIEW'S LETTERBOXED
            // SURFACE, not the editor window's -- DrawGameViewport sizes the
            // target from the aspect-locked rect and RenderFrame passes those
            // through as the viewport UIPass hands us. That is the whole reason
            // the mode's Draw takes a width and a height instead of asking the
            // Application: this host has two surfaces and the fight belongs on
            // the small one. A HUD laid out against the main window's size would
            // be drawn at the wrong scale in the wrong place.
            //
            // The exit drain is NOT here. It lives in the editor's top-level UI
            // draw, which runs on frames this callback does not -- the Game panel
            // can be closed, collapsed or camera-less, and a mode must still be
            // able to leave. See the drain for the full argument.
            if (MyCoreEngine::IGameMode* mode = modes_.active()) {
                if (mode->OwnsScreen()) {
                    // THE SCENE'S UI DOCUMENTS DO NOT RUN. Not merely "are not
                    // drawn": uiWorld_.Update is what dispatches clicks and moves
                    // focus, so leaving it running would put a live menu
                    // underneath the fight, taking presses nobody can see -- and
                    // one of those presses is the button that enters this mode.
                    // The other half of the pairing is in the capture provider;
                    // both or neither.
                    //
                    // The 3D pass still ran and the mode paints over it. Same
                    // situation the Player is in and for the same reason: this
                    // callback is a pass at the END of RenderFrame, so skipping
                    // the world would mean skipping the call that gets us here.
                    //
                    // The repeat clock is reset for the same reason the else
                    // branch below resets it: nav is not polled while a mode is
                    // up, and a stick held on the way in must not deliver a
                    // burst of moves to the menu on the way out.
                    navSynth_.repeat.Reset();
                    mode->Draw(r2d, w, h, dt);
                    return;
                }
                // A mode layered OVER the running scene (OwnsScreen false) draws
                // after the documents do, at the bottom of this callback.
            }

            // Before Update, so the frame that draws the counters draws the
            // current ones. Pushed rather than polled -- see MenuUIContent.h.
            MyCoreEngine::MenuUIPublishCounters(uiWorld_, menuHooks_);
            // Nav, but ONLY while the Game surface has focus. The editor's own
            // panels are ImGui's and a pad must not drive both at once -- and
            // in edit mode the Game panel is a preview, not a game.
            //
            // ...and only while the SCENE VIEWPORT is not the thing under the
            // hand. gameSurfaceFocused_ is CLICK-LATCHED, not hover-tracked, so
            // it survives the cursor wandering off to the Scene view -- and the
            // fly camera's own gate (Application::RunLoop, !capK) opens exactly
            // there. Both would then act on one press: WASD and the left stick
            // are bound to MoveForward/MoveRight as well as to the nav actions.
            //
            // The visible symptom is worse than double movement. With nothing
            // focused in the game's UI, capK is false, so the first W flies the
            // camera AND hands focus to the HUD -- after which wantsKeyboard()
            // is true, capK is true, and the fly camera silently stops
            // responding with nothing on screen to say why.
            //
            // One condition rather than two that can both be true: whatever
            // makes the editor's camera eligible for the keys makes the game's
            // UI ineligible.
            const bool editorCameraHasTheKeys =
                viewportHovered_ || viewportFocused_ || camLooking_;
            if (playing_ && gameSurfaceFocused_ && !editorCameraHasTheKeys) {
                // WASD navigates the menu, but the SAME four keys type a
                // pilot name. The flag silences the key half of the nav
                // actions and leaves the pad half alone -- a pad types
                // nothing, so it has no reason to go quiet.
                uiWorld_.SetNav(navSynth_.Poll(input(), dt,
                                               !uiWorld_.wantsTextInput()));
            } else {
                navSynth_.repeat.Reset();
            }
            uiWorld_.Update(scene.registry, w, h, dt);
            uiWorld_.Draw(r2d);

            // A non-OwnsScreen mode: an overlay on the running scene, drawn last
            // so it sits on top of the scene's own HUD. No mode in this build
            // takes that branch, and it is written because the alternative --
            // an early return above that silently dropped such a mode's Draw --
            // is the kind of hole that is only found by the first mode to need it.
            if (MyCoreEngine::IGameMode* mode = modes_.active())
                mode->Draw(r2d, w, h, dt);
        };
        gameRenderer_.SetUIDraw(gameUiDraw_);

        // Audio: per-frame listener/source update installed for the app's life;
        // voices are populated by audio_.Start() on Play. Boots at the saved
        // master volume so the editor and shipped player agree.
        // Listen from the GAME camera, not app.camera(). The latter is the
        // Scene-view fly camera in the editor, so distance-attenuated sources
        // were mixed for wherever the author had flown to rather than for what
        // the shipped game hears — the same scene was quiet in the Player and
        // loud in Play. gameCamera_ is a member, so the pointer stays valid.
        MyCoreEngine::InstallAudio(*this, scene, audio_, {},
                                   MyCoreEngine::AudioSettings{ masterVolume_ },
                                   &gameCamera_);
    }

    if (nativeVulkanMode_) {
        RunLoopVulkan(scene, [this, &drawEditorUi](float dt) {
            int fbw = 0, fbh = 0;
            window().getFramebufferSize(fbw, fbh);
            if (fbw <= 0 || fbh <= 0) return; // minimized
            const uint32_t uw = static_cast<uint32_t>(fbw);
            const uint32_t uh = static_cast<uint32_t>(fbh);
            if (uw != swapW_ || uh != swapH_ || vsyncEnabled() != swapVsync_) {
                if (rhiProbe_ && rhiProbe_->ResizeSwapchain(uw, uh, vsyncEnabled())) {
                    swapW_ = uw;
                    swapH_ = uh;
                    swapVsync_ = vsyncEnabled();
                }
            }
            drawEditorUi(dt);
        });
    } else {
        RunLoop(scene, *shader);
    }

    // Leave whatever mode was live, HERE rather than leaving it to
    // ~GameModeRegistry. The registry is a member and would do it -- its
    // destructor calls Leave for exactly this reason -- but by then `scene`,
    // `sceneLoader_` and `shader`, all reachable from a GameModeContext, are
    // gone. A mode's Exit is allowed to touch what it was handed, and this is
    // the last moment that is true. Idempotent, so the ordinary case (Stop was
    // pressed, or a mode was never entered) costs one branch.
    modes_.Leave();
    gameUiDraw_ = {};
}

void EditorApplication::DrawViewport(MyCoreEngine::Scene& scene)
{
    using namespace MyCoreEngine;

    // End-of-look handling runs unconditionally (before any early-return):
    // the disabled cursor must be restored even if the viewport window
    // stops being drawn while RMB is still held.
    if (camLooking_ && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        if (lookWindow_) glfwSetInputMode(lookWindow_, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
        camLooking_ = false;
        lookWindow_ = nullptr;
    }

    ImGui::SetNextWindowSize(ImVec2(900, 560), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2, 2));
    // "Scene" = the editor god camera; the "Game" panel shows the primary
    // camera entity's view (renamed from "Viewport" — re-dock once)
    const bool open = ImGui::Begin("Scene", &panels_.scene,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    if (!open) {
        viewportHovered_ = false;
        viewportFocused_ = false;
        ImGui::End();
        return;
    }
    viewportFocused_ = ImGui::IsWindowFocused();

    // gizmo mode toolbar
    ImGui::RadioButton("Translate", &gizmoOp_, 0); ImGui::SameLine();
    ImGui::RadioButton("Rotate", &gizmoOp_, 1); ImGui::SameLine();
    ImGui::RadioButton("Scale", &gizmoOp_, 2);

    // play-in-editor controls (P2-6)
    ImGui::SameLine(0.f, 32.f);
    if (!playing_) {
        if (ImGui::Button("Play")) startPlay_(scene);
        ImGui::SameLine();
        ImGui::TextDisabled("(Ctrl+P)");
    }
    else {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.65f, 0.15f, 0.15f, 1.f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.80f, 0.20f, 0.20f, 1.f));
        if (ImGui::Button("Stop")) stopPlay_(scene);
        ImGui::PopStyleColor(2);
        ImGui::SameLine();
        // "entity changes": scene-level settings (lights, render toggles)
        // are outside the snapshot and stick — gameplay only mutates the
        // registry today
        ImGui::TextColored(ImVec4(1.f, 0.75f, 0.25f, 1.f),
                           "PLAYING%s — entity changes revert on Stop",
                           paused() ? " (paused)" : "");
    }

    // Live Vulkan 1.3 Hardware Ray Tracing viewport toggle (ADR-024 Phase 3.2)
    ImGui::SameLine(0.f, 24.f);
    const bool vkRegistered = ShaderCompiler::IsAvailable() &&
        [&]() {
            const auto b = RegisteredRHIBackends();
            return std::find(b.begin(), b.end(), "Vulkan") != b.end();
        }();
    ImGui::BeginDisabled(!vkRegistered);
    if (ImGui::Checkbox("Vulkan RT", &vulkanRtViewport_)) {
        if (vulkanRtViewport_) {
            if (!rhiProbe_ || !rhiProbe_->IsInitialized() || rhiProbe_->IsDeviceLost() ||
                rhiProbe_->API() != GraphicsAPI::Vulkan) {
                initRhiProbe_("Vulkan");
                vulkanRtViewport_ = true; // initRhiProbe_ resets the flag
            }
            if (!rhiProbe_ || !rhiProbe_->IsInitialized() ||
                !rhiProbe_->Capabilities().supportsRayQuery ||
                !vkRtRenderer_.Initialize(rhiProbe_.get(), "Exported/Shaders/rt_scene_v2.slang")) {
                vulkanRtViewport_ = false;
                engineV2Status_ = "Vulkan RT init failed: " + vkRtRenderer_.LastError();
                CSE_LOG_ERROR("Editor", engineV2Status_);
            }
        } else {
            // Release interop/Vulkan ImGui handles cleanly before leaving RT mode
            if (!nativeVulkanMode_) glFinish();
            releaseRtInterop_(sceneRtInterop_);
            sceneRtInterop_.lastW = sceneRtInterop_.lastH = 0;
        }
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip(vkRegistered
            ? "Toggle live Vulkan 1.3 Hardware Ray-Traced Scene Viewport (Bindless 4K PBR + Skinned BLAS Refit)."
            : "Requires Slang shader compiler and Vulkan 1.3 RayQuery-capable GPU.");
    }
    if (vulkanRtViewport_ && vkRtRenderer_.IsInitialized()) {
        ImGui::SameLine();
        const char* modeTag = nativeVulkanMode_
            ? " [Native VK]"
            : ((rtInteropSupported_ && sceneRtInterop_.interopTex != 0) ? " [Zero-Copy]" : "");
        ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.f),
                           "%.2f ms%s (%u inst)",
                           vkRtRenderer_.LastGpuMs(),
                           modeTag,
                           vkRtRenderer_.LastInstanceCount());
        ImGui::SameLine(0.f, 8.f);
        if (ImGui::SmallButton("RT Opts")) {
            ImGui::OpenPopup("##rt_opts_popup");
        }
        if (ImGui::BeginPopup("##rt_opts_popup")) {
            ImGui::TextDisabled("Vulkan 1.3 Bindless RE9 RT Pipeline");
            ImGui::Separator();
            ImGui::Checkbox("Temporal Denoiser", &rtEnableTemporal_);
            ImGui::Checkbox("Spatial Edge Filter", &rtEnableSpatial_);
            ImGui::Checkbox("Ray-Traced AO (RTAO)", &rtEnableRtao_);
            ImGui::Checkbox("Soft Area Sun Shadows", &rtEnableSoftShadows_);
            ImGui::Checkbox("2nd-Bounce Reflections", &enableRayTracing_);
            ImGui::SetNextItemWidth(168.f);
            if (ImGui::SliderFloat("Exposure", &scene.PostFX().exposure, 0.2f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
                renderer().setExposure(scene.PostFX().exposure);
            }
            ImGui::SetNextItemWidth(168.f);
            {
                static constexpr float kResScaleSteps[] = { 0.25f, 0.50f, 0.67f, 0.75f, 1.00f, 1.25f, 1.50f };
                static constexpr const char* kResScaleLabels[] = {
                    "25% (Ultra Perf)",
                    "50% (Performance)",
                    "67% (Balanced)",
                    "75% (Quality)",
                    "100% (Native)",
                    "125% (Supersample)",
                    "150% (Ultra Sharp)"
                };
                constexpr int kNumSteps = static_cast<int>(sizeof(kResScaleSteps) / sizeof(kResScaleSteps[0]));
                int stageIdx = 3; // default 75% (Quality)
                float bestDiff = 999.f;
                for (int i = 0; i < kNumSteps; ++i) {
                    const float d = std::fabs(rtResScale_ - kResScaleSteps[i]);
                    if (d < bestDiff) { bestDiff = d; stageIdx = i; }
                }
                if (ImGui::SliderInt("Res Scale", &stageIdx, 0, kNumSteps - 1,
                                     kResScaleLabels[stageIdx], ImGuiSliderFlags_AlwaysClamp)) {
                    rtResScale_ = kResScaleSteps[std::clamp(stageIdx, 0, kNumSteps - 1)];
                }
            }
            ImGui::Separator();
            ImGui::TextDisabled("RT Size: %ux%u | Path: %s | HDRI: %s",
                                sceneRtInterop_.lastW, sceneRtInterop_.lastH,
                                nativeVulkanMode_ ? "Native Vulkan"
                                : ((rtInteropSupported_ && sceneRtInterop_.interopTex != 0) ? "Zero-Copy Interop" : "Readback"),
                                vkRtRenderer_.HasHdrEnvironment() ? "Active" : "Procedural");
            ImGui::TextDisabled("Bindless 4K Maps: %u | Skinned BLAS: %u",
                                vkRtRenderer_.BindlessTextureCount(),
                                vkRtRenderer_.SkinnedEntityCount());
            ImGui::EndPopup();
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (!nativeVulkanMode_ && avail.x >= 8.f && avail.y >= 8.f) {
        sceneTarget_.Resize((int)avail.x, (int)avail.y); // takes effect next frame
    }
    const ImVec2 imagePos = ImGui::GetCursorScreenPos();
    const ImVec2 imageSize(avail.x > 1.f ? avail.x : 1.f, avail.y > 1.f ? avail.y : 1.f);

    bool drewVulkanRt = false;
    if (vulkanRtViewport_ && vkRtRenderer_.IsInitialized() &&
        rhiProbe_ && !rhiProbe_->IsDeviceLost() &&
        imageSize.x >= 16.f && imageSize.y >= 16.f) {
        RTCameraParams rtCam;
        const Camera& camRef = camera();
        rtCam.position              = camRef.Position;
        rtCam.forward               = camRef.Front;
        rtCam.right                 = camRef.Right;
        rtCam.up                    = camRef.Up;
        rtCam.fovDeg                = camRef.Zoom;
        rtCam.enableReflections     = enableRayTracing_;
        rtCam.enableRtao            = rtEnableRtao_;
        rtCam.enableSoftShadows     = rtEnableSoftShadows_;
        rtCam.enableTemporalDenoise = rtEnableTemporal_;
        rtCam.enableSpatialDenoise  = rtEnableSpatial_;
        rtCam.exposure              = 1.0f; // driven by unified scene.PostFX().exposure

        bool deviceLost = false;
        const uint64_t rtTexId = renderVulkanRtViewport_(
            scene, vkRtRenderer_, sceneRtInterop_, rtCam, imageSize.x, imageSize.y, deviceLost);
        if (rtTexId != 0) {
            ImGui::Image((ImTextureID)(uintptr_t)rtTexId, imageSize, ImVec2(0, 0), ImVec2(1, 1));
            drewVulkanRt = true;
        }
        if (deviceLost) {
            handleVulkanDeviceLost_();
        }
    }

    // Deliberately a NON-interactive item: an InvisibleButton here becomes
    // ImGui's active item on click, and ImGuizmo refuses to start a drag
    // while any item is active (gizmo hover works, dragging never engages).
    // Window-body drags are already prevented globally by
    // io.ConfigWindowsMoveFromTitleBarOnly.
    if (!drewVulkanRt) {
        if (sceneTarget_.colorTexture()) {
            // GL textures are bottom-up: flip V
            ImGui::Image((ImTextureID)(intptr_t)sceneTarget_.colorTexture(),
                imageSize, ImVec2(0, 1), ImVec2(1, 0));
        }
        else {
            ImGui::Dummy(imageSize);
        }
    }
    viewportHovered_ = ImGui::IsItemHovered();
    const bool viewportClicked = viewportHovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Left);

    // asset drops spawn a model or prefab where the drag lands (ray resolved
    // below, once this frame's view/proj are computed)
    bool assetDropped = false;
    bool prefabDropped = false;
    char droppedPath[260] = {};
    float dropU = 0.f, dropV = 0.f;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(AssetBrowserPanel::kAssetPayload)) {
            snprintf(droppedPath, sizeof(droppedPath), "%s", (const char*)pl->Data);
            const ImVec2 mouse = ImGui::GetMousePos();
            dropU = (mouse.x - imagePos.x) / imageSize.x;
            dropV = (mouse.y - imagePos.y) / imageSize.y;
            assetDropped = true;
        } else if (!playing_) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(AssetBrowserPanel::kPrefabPayload)) {
                snprintf(droppedPath, sizeof(droppedPath), "%s", (const char*)pl->Data);
                const ImVec2 mouse = ImGui::GetMousePos();
                dropU = (mouse.x - imagePos.x) / imageSize.x;
                dropV = (mouse.y - imagePos.y) / imageSize.y;
                prefabDropped = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    // Camera look/zoom via ImGui input: viewport-aware, so it keeps working
    // when this panel is a detached OS window on another monitor (the
    // engine's raw main-window polling is disabled — setInternalCameraInput).
    // Note: applied after this frame's scene render, so the image reflects a
    // look/zoom one frame later; gizmo/pick math below uses the CURRENT
    // camera and stays self-consistent (interaction is RMB/LMB-exclusive).
    if (viewportHovered_ && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        camLooking_ = true;
        // disabled-cursor look, same contract as the engine's fly-cam:
        // hidden cursor + unbounded virtual deltas, so a single drag can
        // turn 360 deg instead of pinning at the desktop edge. The cursor
        // mode goes on THIS panel's platform window (may be a detached one).
        lookWindow_ = (GLFWwindow*)ImGui::GetWindowViewport()->PlatformHandle;
        if (lookWindow_) glfwSetInputMode(lookWindow_, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    }
    if (camLooking_) {
        const ImVec2 d = ImGui::GetIO().MouseDelta;
        if (d.x != 0.f || d.y != 0.f) {
            camera().ProcessMouseMovement(d.x, -d.y); // yaw +x, pitch -y
        }
    }
    if (viewportHovered_) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0.f) camera().ProcessMouseScroll(wheel);
    }

    // camera matrices matching what the renderer used for this target
    const float aspect = (!nativeVulkanMode_ && sceneTarget_.height() > 0)
        ? float(sceneTarget_.width()) / float(sceneTarget_.height())
        : (imageSize.y > 1.f ? imageSize.x / imageSize.y : 1.f);
    Camera& cam = camera();
    const glm::mat4 view = cam.GetViewMatrix();
    const glm::mat4 proj = glm::perspective(glm::radians(cam.Zoom), aspect,
                                            cam.NearClip, cam.FarClip);

    if ((assetDropped && assets_) || prefabDropped) {
        // ray through the drop point; land on the ground plane (y=0) when
        // the ray points at it, else 10 units out
        const glm::mat4 invVP = glm::inverse(proj * view);
        glm::vec4 pn = invVP * glm::vec4(2.f * dropU - 1.f, 1.f - 2.f * dropV, -1.f, 1.f);
        glm::vec4 pf = invVP * glm::vec4(2.f * dropU - 1.f, 1.f - 2.f * dropV, 1.f, 1.f);
        pn /= pn.w;
        pf /= pf.w;
        const glm::vec3 origin(pn);
        const glm::vec3 dir = glm::normalize(glm::vec3(pf) - origin);
        glm::vec3 pos = origin + dir * 10.f;
        if (std::abs(dir.y) > 1e-4f) {
            const float t = -origin.y / dir.y;
            if (t > 0.f && t < 500.f) pos = origin + dir * t;
        }
        if (prefabDropped) {
            instantiatePrefabEntity_(scene, droppedPath, pos);
        } else {
            spawnModelEntity_(scene, droppedPath, pos);
        }
    }

    // transform gizmo on the selected entity
    bool gizmoActive = false;
    bool gizmoDrawn = false;
    if (selected_ != entt::null && scene.registry.valid(selected_)) {
        if (auto* t = scene.registry.try_get<Transform>(selected_)) {
            gizmoDrawn = true;
            ImGuizmo::SetOrthographic(false);
            ImGuizmo::SetDrawlist();
            ImGuizmo::SetRect(imagePos.x, imagePos.y, imageSize.x, imageSize.y);
            const ImGuizmo::OPERATION op = (gizmoOp_ == 1) ? ImGuizmo::ROTATE
                : (gizmoOp_ == 2) ? ImGuizmo::SCALE
                : ImGuizmo::TRANSLATE;

            // While idle, keep refreshing the pre-drag transform. IsUsing()
            // only flips true inside Manipulate on the frame a drag starts,
            // so this copy is guaranteed to hold the state from before the
            // drag's first applied delta — that's the undo point.
            if (!ImGuizmo::IsUsing()) gizmoBefore_ = *t;

            glm::mat4 m = t->modelMatrix;
            if (ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj),
                    op, ImGuizmo::LOCAL, glm::value_ptr(m))) {
                // the gizmo edits the WORLD matrix; a parented entity stores
                // LOCAL TRS, so convert through the parent's world first
                glm::mat4 local = m;
                if (auto* par = scene.registry.try_get<Parent>(selected_);
                    par && scene.registry.valid(par->value) &&
                    scene.registry.all_of<Transform>(par->value)) {
                    local = glm::inverse(
                        scene.registry.get<Transform>(par->value).modelMatrix) * m;
                }
                // engine decompose, NOT ImGuizmo's: its euler convention
                // differs from localMatrix's Y*X*Z rebuild, which visibly
                // re-oriented compound-rotated entities on any drag
                MyCoreEngine::DecomposeTRS(local, t->position, t->rotation, t->scale);
                t->dirty = true;
            }
            gizmoActive = ImGuizmo::IsOver() || ImGuizmo::IsUsing();

            // one history entry per drag, pushed on release
            const bool usingNow = ImGuizmo::IsUsing();
            if (gizmoWasUsing_ && !usingNow) {
                static const char* kGizmoLabels[3] = {
                    "Move (gizmo)", "Rotate (gizmo)", "Scale (gizmo)"
                };
                const int opIdx = (gizmoOp_ >= 0 && gizmoOp_ <= 2) ? gizmoOp_ : 0;
                undo_.recordTransformChange(scene.registry, selected_,
                                            gizmoBefore_, kGizmoLabels[opIdx]);
            }
            gizmoWasUsing_ = usingNow;
        }
    }
    if (!gizmoDrawn) gizmoWasUsing_ = false; // selection lost: no drag to close out

    // 3D world-space authoring overlays emitted by visible title panels
    // (wireframe + translucent boxes, rulers, and floating labels; works identically
    // on Native Vulkan 1.3 RT and OpenGL).
    if (!titlePanels_.overlay().Empty()) {
        drawViewportOverlay_(titlePanels_.overlay(), view, proj,
                             imagePos.x, imagePos.y, imageSize.x, imageSize.y);
    }

    // click-to-select (LMB press inside the viewport, not on the gizmo)
    if (viewportClicked && !gizmoActive) {
        const ImVec2 mouse = ImGui::GetMousePos();
        const float u = (mouse.x - imagePos.x) / imageSize.x;
        const float v = (mouse.y - imagePos.y) / imageSize.y;
        pickEntity_(scene, u, v, view, proj);
    }

    ImGui::End();
}

void EditorApplication::pickEntity_(MyCoreEngine::Scene& scene, float u, float v,
                                    const glm::mat4& view, const glm::mat4& proj)
{
    // viewport uv -> NDC (screen top = +1) -> world-space ray
    const glm::mat4 invVP = glm::inverse(proj * view);
    glm::vec4 pn = invVP * glm::vec4(2.f * u - 1.f, 1.f - 2.f * v, -1.f, 1.f);
    glm::vec4 pf = invVP * glm::vec4(2.f * u - 1.f, 1.f - 2.f * v, 1.f, 1.f);
    pn /= pn.w;
    pf /= pf.w;
    const glm::vec3 origin(pn);
    const glm::vec3 dir = glm::normalize(glm::vec3(pf) - origin);

    float bestT = FLT_MAX;
    entt::entity best = entt::null;
    auto entities = scene.registry.view<Transform, AABB>();
    for (auto e : entities) {
        const auto& t = entities.get<Transform>(e);
        const auto& b = entities.get<AABB>(e);

        // conservative world-space AABB of the transformed local box
        glm::vec3 mn(FLT_MAX), mx(-FLT_MAX);
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 corner(
                (c & 1) ? b.max.x : b.min.x,
                (c & 2) ? b.max.y : b.min.y,
                (c & 4) ? b.max.z : b.min.z);
            const glm::vec3 w = glm::vec3(t.modelMatrix * glm::vec4(corner, 1.f));
            mn = glm::min(mn, w);
            mx = glm::max(mx, w);
        }

        // ray/AABB slab test
        float t0 = 0.f, t1 = FLT_MAX;
        bool hit = true;
        for (int a = 0; a < 3 && hit; ++a) {
            if (std::abs(dir[a]) < 1e-8f) {
                if (origin[a] < mn[a] || origin[a] > mx[a]) hit = false;
            }
            else {
                float tA = (mn[a] - origin[a]) / dir[a];
                float tB = (mx[a] - origin[a]) / dir[a];
                if (tA > tB) std::swap(tA, tB);
                t0 = std::max(t0, tA);
                t1 = std::min(t1, tB);
                if (t0 > t1) hit = false;
            }
        }
        if (hit && t0 < bestT) {
            bestT = t0;
            best = e;
        }
    }
    selected_ = best; // entt::null on miss = deselect
}

void EditorApplication::DrawLayoutControls()
{
    if (!ImGui::CollapsingHeader("Layouts", ImGuiTreeNodeFlags_None)) return;
    namespace fs = std::filesystem;

    static char layoutName[64] = "MyLayout";
    ImGui::InputText("##layoutname", layoutName, sizeof(layoutName));
    ImGui::SameLine();
    if (ImGui::Button("Save Layout")) {
        // keep the filename filesystem-safe
        std::string safe;
        for (char c : std::string(layoutName)) {
            if (std::isalnum((unsigned char)c) || c == '-' || c == '_' || c == ' ')
                safe += c;
        }
        if (!safe.empty()) {
            std::error_code ec;
            fs::create_directories("Layouts", ec);
            ImGui::SaveIniSettingsToDisk(("Layouts/" + safe + ".ini").c_str());
        }
    }
    ImGui::TextDisabled("(docking + window positions; the session layout");
    ImGui::TextDisabled(" auto-saves to imgui.ini on top of named ones)");
    ImGui::Separator();

    std::vector<fs::path> layouts;
    std::error_code ec;
    if (fs::exists("Layouts", ec)) {
        for (const auto& entry : fs::directory_iterator("Layouts", ec)) {
            if (entry.path().extension() == ".ini") layouts.push_back(entry.path());
        }
    }
    if (layouts.empty()) ImGui::TextDisabled("(no saved layouts)");
    for (const auto& p : layouts) {
        const std::string stem = p.stem().string();
        ImGui::PushID(stem.c_str());
        if (ImGui::SmallButton("Load")) {
            pendingLayoutLoad_ = p.string(); // applied before the next frame
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Delete")) {
            fs::remove(p, ec);
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(stem.c_str());
        ImGui::PopID();
    }
}

void EditorApplication::DrawInputPanel()
{
    if (!ImGui::CollapsingHeader("Input", ImGuiTreeNodeFlags_None)) return;

    auto& in = input();
    ImGui::Text("Gamepad: %s", in.gamepadConnected() ? "connected" : "not connected");
    ImGui::Text("MoveForward: %+.2f", in.axis("MoveForward"));
    ImGui::Text("MoveRight:   %+.2f", in.axis("MoveRight"));
    ImGui::Text("Look X/Y:    %+.2f / %+.2f", in.axis("LookX"), in.axis("LookY"));
    ImGui::TextDisabled("Defaults: WASD/arrows + left stick move, right stick looks,");
    ImGui::TextDisabled("ESC / Back quits. Rebind via Application::input().");
}

void EditorApplication::DrawTimeControls()
{
    if (!ImGui::CollapsingHeader("Time", ImGuiTreeNodeFlags_None)) return;

    bool isPaused = paused();
    if (ImGui::Checkbox("Paused", &isPaused)) setPaused(isPaused);

    float scale = timeScale();
    if (ImGui::SliderFloat("Time Scale", &scale, 0.f, 4.f)) setTimeScale(scale);

    float hz = fixedTimestepHz();
    if (ImGui::SliderFloat("Fixed Tick (Hz)", &hz, 15.f, 240.f, "%.0f")) setFixedTimestepHz(hz);
}

bool EditorApplication::saveScene_(MyCoreEngine::Scene& scene)
{
    // Strip transient title-panel preview actors so they never leak into scene.json.
    clearTitlePreview_(scene);
    // No target: an untitled scene. Ask where, rather than writing to "" (which
    // just fails) or to whatever file happened to be open before.
    if (currentScenePath_[0] == '\0') {
        pendingSaveAs_ = true;
        setSceneStatus_("This scene has no file yet - choose one");
        return false;
    }
    MyCoreEngine::SceneSerializer serializer(scene, *assets_);
    const bool ok = serializer.Save(currentScenePath_);
    setSceneStatus_(ok ? (std::string("Saved ") + currentScenePath_)
                       : "Save FAILED (see console)");
    return ok;
}

void EditorApplication::saveAll_(MyCoreEngine::Scene& scene)
{
    // "Everything currently saveable": the scene, plus the editor layout, which
    // ImGui otherwise only persists on a clean shutdown. Startup-scene is a
    // deliberate build setting, not dirty state, so it stays its own action.
    const bool sceneOk = saveScene_(scene);
    if (const char* ini = ImGui::GetIO().IniFilename) ImGui::SaveIniSettingsToDisk(ini);
    setSceneStatus_(sceneOk ? "Saved all (scene + layout)"
                            : "Scene save FAILED (layout saved)");
}

void EditorApplication::newScene_(MyCoreEngine::Scene& scene)
{
    clearTitlePreview_(scene);
    scene.ResetToDefaults();
    // Seed the same minimal content the editor boots with when no scene file
    // exists. A truly EMPTY scene has no camera, and a camera-less scene makes
    // the Game view and the shipped player fall back to a debug fly-cam — the
    // exact trap that made a built game look like it ignored the scene's camera.
    createDefaultScene_(scene);
    selected_ = entt::null;   // every entity handle is gone
    undo_.clear();            // ...including all of the history's
    gameDirector_.reset();    // ...and the Game view's camera handles
    pendingModelOps_.clear(); // in-flight ops were aimed at the old scene
    physics_.Clear();         // bodies referred to the old entities
    scripts_.Clear();         // ...and so did every script instance
    audio_.Clear();           // ...and so did any voices
    // ...and a mode was entered from a menu in the scene that just went away.
    // This function replaces the scene BY HAND rather than through SceneLoader,
    // so it does not get the observer that handles every other swap -- which is
    // why it already repeats the four lines above it. Unreachable today (New
    // Scene is disabled while playing, and a mode only exists during play) and
    // written anyway, because the list this line belongs to is right here and a
    // second path that forgot one of them is how the observer came to exist.
    modes_.Leave();
    // wholesale caster removal bypasses the departure-sphere flow: the old
    // scene's shadows would stay baked otherwise
    forceAllCSMUpdate_();
    // UNTITLED. The new scene has never been saved anywhere, so it has no save
    // target -- keeping the old one made the next Ctrl+S overwrite the file the
    // author had just closed, with no prompt and nothing in the status bar to
    // suggest it had happened. Save and Ctrl+S now route to Save As instead.
    currentScenePath_[0] = '\0';
    setSceneStatus_("New scene (unsaved - use Save Scene As)");
}

void EditorApplication::DrawMainMenuBar(MyCoreEngine::Scene& scene)
{
    // Let the status line decay back to the scene name. Ticked here, ahead of
    // the side bar rather than inside it, so a collapsed or clipped title bar
    // cannot freeze a stale message on screen. ImGui's own frame time is the
    // clock: this function runs exactly once per frame and nothing else needs
    // to know about the timeout.
    if (sceneStatusTtl_ > 0.f) {
        sceneStatusTtl_ -= ImGui::GetIO().DeltaTime;
        if (sceneStatusTtl_ <= 0.f) sceneStatus_.clear();
    }

    // Scene file ops are disabled during Play: saving would persist transient
    // play state, and loading/newing gets overwritten by Stop's restore anyway.
    const bool canEdit = !playing_;
    bool openNew = false, openOpen = false, openSaveAs = false;

    GLFWwindow* win = GetNativeWindow();
    ImGuiViewport* vp = ImGui::GetMainViewport();
    const float rowH = ImGui::GetFrameHeight();

    // ======================= Row 1: custom title bar ========================
    // The window is borderless (EditorTitleBar stripped the OS caption), so we
    // draw our own top strip: the engine mark (left), the scene/document name
    // (centre, like a real title bar), and the window buttons (right). Two Up
    // side bars stack here -- this one on top, the menu row below -- and each
    // reserves work-area height so the dockspace sits under both. The empty
    // remainder is reported as the draggable caption, keeping native move /
    // Aero-snap / double-click-maximise.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (ImGui::BeginViewportSideBar("##CatSplatTitleBar", vp, ImGuiDir_Up, rowH,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
            ImGuiWindowFlags_NoSavedSettings)) {
        const ImVec2 barPos = ImGui::GetWindowPos();   // screen-space origin
        const float  barW   = ImGui::GetWindowWidth();
        const float  barH   = ImGui::GetWindowHeight();
        EditorTitleBar::SetBarHeight(barH);
        const float textY = (barH - ImGui::GetTextLineHeight()) * 0.5f;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        // Paint the strip in the menu-bar tone so both rows read as one slab
        // of chrome (the side bar's own bg is the lighter window colour).
        dl->AddRectFilled(barPos, ImVec2(barPos.x + barW, barPos.y + barH),
                          ImGui::GetColorU32(ImGuiCol_MenuBarBg));

        // Engine mark, far left, in the accent amber.
        ImGui::SetCursorPos(ImVec2(12.f, textY));
        ImGui::TextColored(ImVec4(0.945f, 0.631f, 0.251f, 1.f), "Cat Splat Engine");

        // Window buttons (minimise / maximise-restore / close), hard right,
        // drawn on the draw list so they don't depend on font glyphs.
        const float btnW = 46.f;
        const float btnsX = barW - btnW * 3.f;          // local X of first button
        const float btnsScreenX = barPos.x + btnsX;

        auto winBtn = [&](const char* id, int kind, bool danger, float lx) -> bool {
            ImGui::SetCursorPos(ImVec2(lx, 0.f));
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            ImGui::InvisibleButton(id, ImVec2(btnW, barH));
            const bool clk = ImGui::IsItemClicked();
            ImDrawList* d = ImGui::GetWindowDrawList();
            const ImVec2 p1(p0.x + btnW, p0.y + barH);
            if (ImGui::IsItemHovered())
                d->AddRectFilled(p0, p1, danger ? IM_COL32(200, 60, 55, 255)
                                                : ImGui::GetColorU32(ImGuiCol_ButtonHovered));
            const ImU32 fg = ImGui::GetColorU32(ImGuiCol_Text);
            const ImVec2 c((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f);
            const float r = 5.f;
            if (kind == 0) {                    // minimise: a low bar
                d->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y + r), fg, 1.5f);
            } else if (kind == 1) {             // maximise / restore
                if (glfwGetWindowAttrib(win, GLFW_MAXIMIZED)) {
                    // two offset squares == "restore"
                    d->AddRect(ImVec2(c.x - r + 2, c.y - r), ImVec2(c.x + r, c.y + r - 2), fg, 0.f, 0, 1.4f);
                    d->AddRectFilled(ImVec2(c.x - r, c.y - r + 2), ImVec2(c.x + r - 2, c.y + r),
                                     ImGui::GetColorU32(ImGuiCol_MenuBarBg));
                    d->AddRect(ImVec2(c.x - r, c.y - r + 2), ImVec2(c.x + r - 2, c.y + r), fg, 0.f, 0, 1.4f);
                } else {
                    d->AddRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), fg, 0.f, 0, 1.4f);
                }
            } else {                            // close: an X
                d->AddLine(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), fg, 1.5f);
                d->AddLine(ImVec2(c.x - r, c.y + r), ImVec2(c.x + r, c.y - r), fg, 1.5f);
            }
            return clk;
        };

        // Scene/document status, CENTRED like a real title bar: the last
        // save/load result, else the scene file name, with a play flag.
        const char* base = currentScenePath_;
        for (const char* p = currentScenePath_; *p; ++p)
            if (*p == '/' || *p == '\\') base = p + 1;
        char titleText[384];
        std::snprintf(titleText, sizeof(titleText), "%s%s",
                      playing_ ? "[PLAYING]  " : "",
                      sceneStatus_.empty() ? base : sceneStatus_.c_str());
        // Confine the title to the free span between the engine mark and the
        // window buttons, centred within it, and clip so a long scene path
        // elides at the edges instead of drawing over the mark or the buttons.
        const float titleW = ImGui::CalcTextSize(titleText).x;
        const float markW  = ImGui::CalcTextSize("Cat Splat Engine").x;
        const float freeL  = 12.f + markW + 16.f;   // just past the mark
        const float freeR  = btnsX - 16.f;          // just before the buttons
        if (freeR - freeL > 24.f) {                 // enough room to bother
            float sx = freeL + ((freeR - freeL) - titleW) * 0.5f;
            if (sx < freeL) sx = freeL;             // never start before the zone
            ImGui::PushClipRect(ImVec2(barPos.x + freeL, barPos.y),
                                ImVec2(barPos.x + freeR, barPos.y + barH), true);
            ImGui::SetCursorPos(ImVec2(sx, textY));
            ImGui::TextDisabled("%s", titleText);
            ImGui::PopClipRect();
        }

        if (winBtn("##min", 0, false, btnsX))         glfwIconifyWindow(win);
        if (winBtn("##max", 1, false, btnsX + btnW)) {
            if (glfwGetWindowAttrib(win, GLFW_MAXIMIZED)) glfwRestoreWindow(win);
            else                                          glfwMaximizeWindow(win);
        }
        if (winBtn("##close", 2, true, btnsX + btnW * 2)) glfwSetWindowShouldClose(win, 1);

        // The whole strip except the buttons is the drag caption -- but NOT
        // while a menu/modal popup is open, or clicking the strip would drag the
        // window out from under it instead of dismissing it. The buttons get
        // their own exclusion so their top/right edges click, not resize.
        const bool popupOpen = ImGui::IsPopupOpen(
            "", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        if (popupOpen)
            EditorTitleBar::SetDragRegion(0, 0, 0, 0);
        else
            EditorTitleBar::SetDragRegion(barPos.x, barPos.y, btnsScreenX, barPos.y + barH);
        EditorTitleBar::SetButtonsRegion(btnsScreenX, barPos.y,
                                         barPos.x + barW, barPos.y + barH);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    // ========================= Row 2: menu bar ==============================
    // File / Edit / Window on their own row directly under the title bar
    // (Unity-style). A second Up side bar whose window carries a real menu bar.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (ImGui::BeginViewportSideBar("##CatSplatMenuBar", vp, ImGuiDir_Up, rowH,
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_MenuBar)) {
        if (ImGui::BeginMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::MenuItem("New Scene", nullptr, false, canEdit))  openNew = true;
                if (ImGui::MenuItem("Open Scene...", nullptr, false, canEdit)) openOpen = true;
                ImGui::Separator();
                if (ImGui::MenuItem("Save Scene", "Ctrl+S", false, canEdit)) saveScene_(scene);
                if (ImGui::MenuItem("Save Scene As...", nullptr, false, canEdit)) openSaveAs = true;
                if (ImGui::MenuItem("Save All", "Ctrl+Shift+S", false, canEdit)) saveAll_(scene);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Save the scene AND the editor layout.");
                ImGui::Separator();
                if (ImGui::MenuItem("Set Current Scene as Player Startup", nullptr, false,
                                    canEdit && currentScenePath_[0] != '\0')) {
                    setStartupScene_(currentScenePath_);
                    setSceneStatus_(buildSettingsStatus_); // surface it in the bar
                }
                // UNDER FILE, next to the item above, because that is where a
                // Unity refugee looks and because the two are the same subject:
                // one of them sets index 0 of the list the other one edits.
                // It also has a Window checkbox, like every other panel -- the
                // bool is the same, so the two can never disagree about whether
                // the window is up. Choosing it while the window is already open
                // behind three others brings it forward rather than doing
                // nothing visible.
                if (ImGui::MenuItem("Build Settings...")) {
                    panels_.build = true;
                    buildFocus_ = true;
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Exit"))
                    glfwSetWindowShouldClose(GetNativeWindow(), 1);
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Edit")) {
                // Play-gated for the same reason the Ctrl+Z handler is, and the
                // File menu above: recording is OFF during a session, so every
                // entry in the history describes the PRE-PLAY registry.
                // Rewinding one from here applied a pre-play snapshot into the
                // LIVE registry -- destroying and create(hint)-resurrecting
                // entities under handles that PhysicsWorld::entityToBody_ and
                // ScriptWorld::instances_ still map to native bodies and script
                // instances. That is precisely why stopPlay_ Clear()s both
                // before its own restore.
                const bool canU = canEdit && undo_.canUndo();
                const bool canR = canEdit && undo_.canRedo();
                const auto& entries = undo_.entries();
                const size_t cur = undo_.cursor();
                // Show WHAT would be undone/redone, like a real editor -- the
                // history deque is [0, cursor) applied, so cursor-1 is the next
                // undo and cursor the next redo.
                std::string uL = "Undo", rL = "Redo";
                if (canU && cur >= 1 && cur - 1 < entries.size()) uL += "  " + entries[cur - 1].label;
                if (canR && cur < entries.size())                 rL += "  " + entries[cur].label;
                if (ImGui::MenuItem(uL.c_str(), "Ctrl+Z", false, canU)) doUndo_(scene);
                if (ImGui::MenuItem(rL.c_str(), "Ctrl+Y", false, canR)) doRedo_(scene);
                ImGui::Separator();
                if (ImGui::MenuItem("Clear History", nullptr, false,
                                    canEdit && (undo_.canUndo() || undo_.canRedo())))
                    undo_.clear();
                ImGui::Separator();
                const bool canSavePrefab = canEdit && selected_ != entt::null &&
                                           scene.registry.valid(selected_);
                if (ImGui::MenuItem("Create Prefab from Selected", "Ctrl+Shift+P", false, canSavePrefab)) {
                    createPrefabFromEntity_(scene, selected_, "Exported/Prefabs");
                }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Window")) {
                // Checkbox items bound straight to the visibility bools the UI
                // loop gates each panel on.
                ImGui::MenuItem("Scene View",  nullptr, &panels_.scene);
                ImGui::MenuItem("Game View",   nullptr, &panels_.game);
                ImGui::MenuItem("Hierarchy",   nullptr, &panels_.hierarchy);
                ImGui::MenuItem("Inspector",   nullptr, &panels_.inspector);
                ImGui::MenuItem("Assets",      nullptr, &panels_.assets);
                ImGui::MenuItem("Console",     nullptr, &panels_.console);
                ImGui::MenuItem("Profiler",    nullptr, &panels_.profiler);
                ImGui::MenuItem("Material Editor", nullptr, &panels_.materialEditor);
                ImGui::MenuItem("Information", nullptr, &panels_.information);
                ImGui::MenuItem("Edit History",nullptr, &panels_.edit);
                ImGui::MenuItem("Settings",    nullptr, &panels_.settings);
                ImGui::MenuItem("Build Settings", nullptr, &panels_.build);
                // Whatever the title registered, in its own section. Draws
                // nothing at all -- not even the separator -- when no title is
                // linked, so a general editor has no empty gap suggesting
                // something failed to load.
                titlePanels_.DrawMenuItems();
                ImGui::Separator();
                // Each half restores its OWN defaults. PanelVis{} turns the
                // built-ins back on; a registered panel that asked to start
                // hidden stays hidden, which is what its VisibleByDefault
                // means and is exactly the behaviour the Combo Prover had when
                // its bool lived in PanelVis and this reset left it false.
                if (ImGui::MenuItem("Show All Panels")) {
                    panels_ = PanelVis{};
                    titlePanels_.ResetToDefaults();
                }
                ImGui::TextDisabled("Layouts: Settings > Editor tab");
                ImGui::EndMenu();
            }
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    // Keyboard shortcuts. Gated on not-typing so Ctrl+S in a text field is a
    // normal keystroke, and on canEdit for the same reason as the menu items.
    ImGuiIO& io = ImGui::GetIO();
    if (canEdit && io.KeyCtrl && !io.WantTextInput && !gameIsTyping_() &&
        ImGui::IsKeyPressed(ImGuiKey_S, false)) {
        if (io.KeyShift) saveAll_(scene); else saveScene_(scene);
    }

    // A save with no target asked for this modal (see saveScene_).
    if (pendingSaveAs_) { openSaveAs = true; pendingSaveAs_ = false; }

    if (openNew)    ImGui::OpenPopup("New Scene?");
    // Seed the scratch buffer from the current target, so both modals open
    // showing where you are rather than an empty box. An untitled scene gets a
    // suggestion instead of nothing.
    if (openOpen || openSaveAs)
        std::snprintf(scenePathEdit_, sizeof(scenePathEdit_), "%s",
                      currentScenePath_[0] ? currentScenePath_ : "Exported/scene.json");
    if (openOpen)   ImGui::OpenPopup("Open Scene");
    if (openSaveAs) ImGui::OpenPopup("Save Scene As");

    // --- New Scene confirmation ---
    if (ImGui::BeginPopupModal("New Scene?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Replace the current scene with a new one?");
        ImGui::TextUnformatted("You get a Main Camera and a ground plane.");
        ImGui::TextUnformatted("Unsaved changes will be lost.");
        ImGui::Separator();
        if (ImGui::Button("New Scene", ImVec2(120, 0))) {
            newScene_(scene);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // --- Open Scene ---
    if (ImGui::BeginPopupModal("Open Scene", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Scene file to open:");
        ImGui::SetNextItemWidth(360.f);
        ImGui::InputText("##openpath", scenePathEdit_, sizeof(scenePathEdit_));
        ImGui::TextDisabled("Tip: double-clicking a .json in the Asset browser also loads it.");
        ImGui::Separator();
        if (ImGui::Button("Open", ImVec2(120, 0))) {
            // loadSceneFromFile_ moves currentScenePath_ itself once the swap
            // completes, so the save target follows a load that WORKED.
            loadSceneFromFile_(scene, scenePathEdit_); // reports via
                                                       // SetOnSwapComplete
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // --- Save Scene As ---
    if (ImGui::BeginPopupModal("Save Scene As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Save the scene to:");
        ImGui::SetNextItemWidth(360.f);
        ImGui::InputText("##savepath", scenePathEdit_, sizeof(scenePathEdit_));
        ImGui::Separator();
        if (ImGui::Button("Save", ImVec2(120, 0))) {
            // Commit HERE: Save As is exactly the gesture that retargets.
            std::snprintf(currentScenePath_, sizeof(currentScenePath_), "%s",
                          scenePathEdit_);
            saveScene_(scene);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

void EditorApplication::createDefaultScene_(MyCoreEngine::Scene& scene)
{
    using namespace MyCoreEngine;

    // Minimal, but deliberately NEVER camera-less: the Game view and the
    // shipped player both render through a CameraComponent, and a scene
    // without one silently falls back to a debug fly-cam — which reads as
    // "the build ignored my camera".
    {
        Entity cam = scene.createEntity();
        cam.addComponent<Name>(Name{ "Main Camera" });
        Transform t{};
        t.position = glm::vec3(0.f, 6.f, 30.f);
        t.rotation = glm::vec3(-11.f, 0.f, 0.f); // pitch down toward the origin
        cam.addComponent<Transform>(t);
        scene.registry.emplace<CameraComponent>(cam, CameraComponent{});
    }

    // A ground you can actually land on: visual plane + a static physics
    // plane, so dropping a RigidBody into a fresh scene just works.
    if (auto groundHandle = assets_->GetModel("Exported/Model/plane.obj")) {
        Entity ground = scene.createEntity();
        ground.addComponent<Name>(Name{ "Ground" });
        Transform t{};
        t.position = glm::vec3(0.f, -3.f, 0.f);
        t.scale = glm::vec3(300.f, 1.f, 300.f);
        ground.addComponent<Transform>(t);
        ground.addComponent<ModelComponent>(ModelComponent{ groundHandle });
        ground.addComponent<AABB>(generateAABB(*groundHandle));
        // registry directly: Entity::addComponent can't return a reference for
        // empty flag components (EnTT emplace returns void for them)
        scene.registry.emplace<NoShadow>(ground);
        scene.registry.emplace<RigidBody>(ground, RigidBody{ BodyType::Static });
        scene.registry.emplace<PlaneCollider>(ground, PlaneCollider{});
    }
}

bool EditorApplication::loadSceneFromFile_(MyCoreEngine::Scene& scene,
                                          const std::string& path)
{
    clearTitlePreview_(scene);
    // Everything this method used to do by hand — the selection/undo/director
    // resets, the CSM rebuild, the physics/script/audio clears — is now an
    // observer on the loader, subscribed where each of those things is created.
    // What is left is the one decision only the host makes: WHEN.
    //
    // Editor loads are drained IMMEDIATELY rather than at the frame boundary.
    // They come from a menu handler, not from game code holding a view into the
    // registry, and the caller wants the yes/no now for the status line. The
    // deferred path is for GAME-originated swaps, which the editor drains in
    // Application::RunLoop like any other host.
    if (!sceneLoader_) return false;
    if (!sceneLoader_->RequestSwap(path, MyCoreEngine::SceneSwapOrigin::Host))
        return false; // the file did not validate; nothing was touched
    sceneLoader_->DrainPendingSwap();
    return sceneLoader_->lastResult().status == MyCoreEngine::SceneSwapStatus::Ok;
}

bool EditorApplication::setStartupScene_(const std::string& path)
{
    // TWO FILES MOVE, AND BOTH HAVE TO, or the editor's two ways of saying "this
    // is where the game starts" disagree with each other.
    //
    // build.json is the one that decides. BuildSettings.h names this menu item
    // as the verb `SetStartupScene` becomes -- move the scene to index 0, adding
    // it first if it is not in the list -- and a Build writes `scenes[0]` over
    // project.json's startupScene on its way into the bundle. So a version of
    // this that wrote only project.json would let somebody press this item, see
    // it confirmed, and get a bundle that boots something else, because the
    // build never read the field they set.
    //
    // project.json is written TOO, and not just for symmetry: it is the file
    // that already exists in every project, the one a player run out of the
    // build tree reads (PlayerMain resolves it after a linked title's front
    // end), and the one whose masterVolume the load-modify-save preserves.
    // Nothing here sets `startupSceneFromBuild` -- that flag means "a build
    // wrote this", and this is a preference.
    //
    // NOTE THE VISIBLE SIDE EFFECT: choosing this for a scene already in the
    // build REORDERS the list, because index 0 is what boots. That is what the
    // item means now, and the status line below says how long the list is so it
    // is not silent.
    std::string listNote;
    if (buildLoad_.safeToSave()) {
        std::string why;
        if (buildSettings_.SetStartupScene(path, &why)) {
            buildPreflightStale_ = true;
            if (saveBuildSettings_()) {
                listNote = "; first of " +
                           std::to_string(buildSettings_.scenes.size()) +
                           " scene(s) in the build";
            }
            else {
                listNote = "; build.json write FAILED (see console)";
            }
        }
        else {
            // AddScene's own sentence, which names the reason (over the scene
            // limit, or a path the sandbox refuses). Surfaced rather than
            // swallowed: the build list is what actually decides.
            listNote = "; NOT added to the build (" + why + ")";
        }
    }
    else {
        listNote = "; build.json is unreadable, so the build list was left alone";
    }

    MyCoreEngine::ProjectSettings s;
    s.Load(); // preserves the fields the struct knows; Save rewrites the file
    s.startupScene = path;
    const bool ok = s.Save();
    if (ok) {
        startupSceneDisplay_ = path;
        startupSceneLoaded_ = true;
        buildSettingsStatus_ = "Saved to Exported/project.json" + listNote;
    }
    else {
        buildSettingsStatus_ = "Save FAILED (see console)" + listNote;
    }
    return ok;
}

void EditorApplication::demoteQualityToCustom_(MyCoreEngine::Scene& scene)
{
    // Only the label changes -- every individual setting keeps the value the
    // author just chose. Custom is precisely "don't fan a preset over these".
    scene.SetQualityLevel(MyCoreEngine::Scene::QualityLevel::Custom);
}

void EditorApplication::saveMasterVolume_()
{
    MyCoreEngine::ProjectSettings s;
    s.Load(); // preserve startupScene (and any future fields) before rewriting
    s.masterVolume = masterVolume_;
    s.Save();  // best-effort; a failed write just means it won't persist
}

void EditorApplication::saveEngineV2Settings_()
{
    MyCoreEngine::ProjectSettings s;
    s.Load();
    s.scriptBackend = activeScriptBackend_;
    s.renderBackend = activeRenderBackend_;
    s.enableRayTracing = enableRayTracing_;
    s.Save();
}

void EditorApplication::restartEditorProcess_()
{
    saveEngineV2Settings_();
    std::vector<std::string> relaunchArgs;
    const auto& cli = commandLine();
    for (std::size_t i = 1; i < cli.size(); ++i) {
        // Drop old renderer override flags so the newly saved project.json
        // renderBackend takes effect cleanly, while preserving --project <dir>.
        if (cli[i] == "--vulkan" || cli[i] == "--opengl") continue;
        relaunchArgs.push_back(cli[i]);
    }
    if (editor::RelaunchCurrentExecutable(relaunchArgs)) {
        glfwSetWindowShouldClose(GetNativeWindow(), 1);
        return;
    }
    engineV2Status_ = "Saved renderer setting — please close and relaunch Editor to apply.";
}

void EditorApplication::spawnModelEntity_(MyCoreEngine::Scene& scene,
                                          const std::string& path,
                                          const glm::vec3& pos)
{
    if (!assets_) return;
    auto req = assets_->RequestModel(jobs(), path);
    if (req->state == MyCoreEngine::AssetManager::LoadState::Live) {
        finishSpawn_(scene, req->model, pos); // cache hit: same frame as before
        return;
    }
    if (req->state == MyCoreEngine::AssetManager::LoadState::Failed) return;
    PendingModelOp op;
    op.req = std::move(req);
    op.spawnPos = pos;
    op.requestedDuringPlay = playing_;
    pendingModelOps_.push_back(std::move(op));
}

void EditorApplication::assignModelToEntity_(MyCoreEngine::Scene& scene,
                                             const std::string& path,
                                             entt::entity target)
{
    if (!assets_ || !scene.registry.valid(target)) return;
    auto req = assets_->RequestModel(jobs(), path);
    if (req->state == MyCoreEngine::AssetManager::LoadState::Live) {
        finishAssign_(scene, req->model, target);
        return;
    }
    if (req->state == MyCoreEngine::AssetManager::LoadState::Failed) return;
    PendingModelOp op;
    op.req = std::move(req);
    op.assignTo = target;
    op.requestedDuringPlay = playing_;
    pendingModelOps_.push_back(std::move(op));
}

void EditorApplication::createPrefabFromEntity_(MyCoreEngine::Scene& scene,
                                                entt::entity root,
                                                const std::string& targetDir)
{
    if (playing_ || !scene.registry.valid(root)) return;
    const std::string dir = targetDir.empty() ? std::string("Exported/Prefabs") : targetDir;
    const std::string path = MyCoreEngine::PrefabSystem::SuggestPrefabPath(scene.registry, root, dir);
    const std::string fname = std::filesystem::path(path).filename().string();

    bool saved = false;
    undo_.recordSubtree(scene.registry, root, "Save Prefab '" + fname + "'", [&] {
        saved = MyCoreEngine::PrefabSystem::SaveAsPrefab(
            scene.registry, root, path, /*linkInstance=*/true);
    });
    if (saved) {
        assetIndex_.forceRescan();
        CSE_LOG_INFO("Prefab", "Saved prefab: " + path);
        setSceneStatus_("Saved prefab: " + path);
    } else {
        CSE_LOG_ERROR("Prefab", "Failed to save prefab: " + path);
        setSceneStatus_("Failed to save prefab: " + path);
    }
}

void EditorApplication::instantiatePrefabEntity_(MyCoreEngine::Scene& scene,
                                                 const std::string& prefabPath,
                                                 const glm::vec3& pos)
{
    if (playing_ || prefabPath.empty()) return;
    const entt::entity root = MyCoreEngine::PrefabSystem::Instantiate(
        scene, assets_.get(), prefabPath, &pos);
    if (root == entt::null || !scene.registry.valid(root)) {
        CSE_LOG_ERROR("Prefab", "Failed to instantiate prefab: " + prefabPath);
        setSceneStatus_("Failed to instantiate prefab: " + prefabPath);
        return;
    }
    const std::string fname = std::filesystem::path(prefabPath).filename().string();
    undo_.recordCreateSubtree(scene.registry, root, "Instantiate '" + fname + "'");
    selected_ = root;
    inspectorShowsAsset_ = false;
    forceAllCSMUpdate_();
    CSE_LOG_INFO("Prefab", "Instantiated prefab: " + prefabPath);
    setSceneStatus_("Instantiated " + fname);
}

void EditorApplication::applyPrefabInstance_(MyCoreEngine::Scene& scene, entt::entity entity)
{
    if (playing_ || !scene.registry.valid(entity)) return;
    const auto* pi = scene.registry.try_get<MyCoreEngine::PrefabInstance>(entity);
    if (!pi || pi->prefabPath.empty()) return;

    // Walk up Parent links to find the root of this prefab instance if a child is selected.
    entt::entity prefabRoot = entity;
    while (prefabRoot != entt::null && scene.registry.valid(prefabRoot)) {
        const auto* curPi = scene.registry.try_get<MyCoreEngine::PrefabInstance>(prefabRoot);
        if (curPi && curPi->isRoot && curPi->prefabPath == pi->prefabPath) break;
        const auto* par = scene.registry.try_get<Parent>(prefabRoot);
        if (!par || !scene.registry.valid(par->value)) break;
        const auto* parPi = scene.registry.try_get<MyCoreEngine::PrefabInstance>(par->value);
        if (!parPi || parPi->prefabPath != pi->prefabPath) break;
        prefabRoot = par->value;
    }

    if (MyCoreEngine::PrefabSystem::ApplyToPrefab(scene.registry, prefabRoot, pi->prefabPath)) {
        assetIndex_.forceRescan();
        CSE_LOG_INFO("Prefab", "Applied prefab changes to: " + pi->prefabPath);
        setSceneStatus_("Applied changes to " + pi->prefabPath);
    } else {
        CSE_LOG_ERROR("Prefab", "Failed applying prefab changes to: " + pi->prefabPath);
        setSceneStatus_("Failed to apply prefab: " + pi->prefabPath);
    }
}

void EditorApplication::revertPrefabInstance_(MyCoreEngine::Scene& scene, entt::entity entity)
{
    if (playing_ || !scene.registry.valid(entity)) return;
    const auto* pi = scene.registry.try_get<MyCoreEngine::PrefabInstance>(entity);
    if (!pi || pi->prefabPath.empty()) return;

    MyCoreEngine::PrefabAsset asset;
    std::string err;
    if (!MyCoreEngine::PrefabSystem::Load(pi->prefabPath, asset, &err)) {
        CSE_LOG_ERROR("Prefab", "Failed loading prefab for revert '" + pi->prefabPath + "': " + err);
        setSceneStatus_("Revert failed: " + err);
        return;
    }
    const std::string fname = std::filesystem::path(pi->prefabPath).filename().string();
    bool ok = false;
    undo_.record(scene.registry, entity, "Revert '" + fname + "'", [&] {
        ok = MyCoreEngine::PrefabSystem::RevertNode(
            scene.registry, assets_.get(), entity, asset, /*preserveRootPosition=*/true);
    });
    if (ok) {
        scene.UpdateTransforms();
        forceAllCSMUpdate_();
        CSE_LOG_INFO("Prefab", "Reverted entity to: " + pi->prefabPath);
        setSceneStatus_("Reverted to " + fname);
    }
}

void EditorApplication::pollPendingModelOps_(MyCoreEngine::Scene& scene)
{
    using LoadState = MyCoreEngine::AssetManager::LoadState;
    for (size_t i = 0; i < pendingModelOps_.size(); ) {
        PendingModelOp& op = pendingModelOps_[i];
        if (op.req->state == LoadState::Queued || op.req->state == LoadState::Decoding) {
            ++i;
            continue;
        }
        // terminal: run it (or drop it) and remove from the list
        PendingModelOp done = std::move(op);
        pendingModelOps_.erase(pendingModelOps_.begin() + i);
        if (done.req->state == LoadState::Failed) {
            fprintf(stderr, "[Editor] model load failed: %s\n", done.req->path.c_str());
            continue;
        }
        if (done.assignTo == entt::null) {
            finishSpawn_(scene, done.req->model, done.spawnPos);
        }
        else if (scene.registry.valid(done.assignTo)) {
            // target may have died while decoding: only assign to the living
            finishAssign_(scene, done.req->model, done.assignTo);
        }
    }
}

void EditorApplication::finishSpawn_(MyCoreEngine::Scene& scene,
                                     const std::shared_ptr<MyCoreEngine::Model>& model,
                                     const glm::vec3& pos)
{
    if (!model || model->Meshes().empty()) return;
    MyCoreEngine::Entity e = scene.createEntity();
    const std::string stem = std::filesystem::path(model->SourcePath()).stem().string();
    e.addComponent<Name>(Name{ stem.empty() ? std::string("Entity") : stem });
    Transform t{};
    t.position = pos;
    e.addComponent<Transform>(t);
    e.addComponent<ModelComponent>(ModelComponent{ model });
    e.addComponent<AABB>(generateAABB(*model));
    undo_.recordCreate(scene.registry, e, "Spawn '" + stem + "'");
    selected_ = e;
    // no CSM force needed: the fresh Transform is dirty, so the normal
    // dirty-caster arrival flow picks the new caster up next frame
}

void EditorApplication::finishAssign_(MyCoreEngine::Scene& scene,
                                      const std::shared_ptr<MyCoreEngine::Model>& model,
                                      entt::entity target)
{
    if (!model || model->Meshes().empty()) return;
    auto& reg = scene.registry;
    undo_.record(reg, target, "Assign model", [&] {
        reg.emplace_or_replace<ModelComponent>(target, ModelComponent{ model });
        reg.emplace_or_replace<AABB>(target, generateAABB(*model));
        if (!reg.any_of<Transform>(target)) reg.emplace<Transform>(target);
    });
    // swapped caster without a transform dirty: rebuild both renderers' CSM
    forceAllCSMUpdate_();
}

void EditorApplication::startValidate_()
{
    if (validateRun_) return; // one run at a time (button is disabled anyway)
    validateRunning_ = true;
    validateOpen_ = true;
    validateReport_.clear();

    // Spawn the cooker as a child (Subprocess seam): resolve beside the Editor
    // executable first so Validate works when opened with `--project <dir>`
    // (where cwd is the game project, not the Engine install directory).
    const std::filesystem::path cookerPath = editor::ResolveSiblingToolPath(
        "AssetCooker", MyCoreEngine::Application::CurrentExecutableDirectory());
    editor::Subprocess sub = editor::Subprocess::SpawnProgram(
        { cookerPath.string(), "validate", "Exported" });
    if (!sub.ok()) {
        validateReport_ = "failed to launch AssetCooker (" + sub.error() + ")";
        validateRunning_ = false;
        return;
    }

    auto run = std::make_unique<ValidateRun>();
    run->proc = std::move(sub);
    ValidateRun* raw = run.get();
    // The reader ONLY drains stdout. Reaping (proc.wait) is left to the main
    // thread after it joins, so proc.kill() (cancel, main thread) and the reap
    // never run concurrently -- otherwise a kill could target a pid the reader
    // had already reaped, and the kernel could have recycled it.
    run->reader = std::thread([raw] {
        while (raw->proc.readChunk(raw->output)) { /* drain until EOF */ }
        raw->done = true;
    });
    validateRun_ = std::move(run);
}

void EditorApplication::cancelValidate_()
{
    if (!validateRun_) return;
    // a hung child would block the reader forever: kill it, which EOFs the
    // pipe and lets the reader thread finish
    if (!validateRun_->done) {
        validateRun_->proc.kill();
    }
    if (validateRun_->reader.joinable()) validateRun_->reader.join();
    validateRun_->proc.wait(); // reap on the main thread (no zombie left behind)
    validateRun_.reset();      // Subprocess dtor closes the child handles
    validateRunning_ = false;
}

void EditorApplication::startPlay_(MyCoreEngine::Scene& scene)
{
    if (playing_) return;
    clearTitlePreview_(scene);
    undo_.cancelEdit(); // a half-open drag must not commit against play state
    playSnapshot_ = UndoHistory::captureScene(scene.registry);
    // Where Stop has to get back to, captured BEFORE the session can move it.
    playReturnScene_ = currentScenePath_;
    playSwapped_ = false;
    undo_.setRecordingEnabled(false);
    resetGameClock(); // deterministic first tick for every session
    // Build native bodies from the CURRENT (edit-mode) poses: play starts
    // from exactly what the author sees. Bodies live only for the session —
    // Stop destroys them and restores the pre-play scene.
    physics_.Rebuild(scene.registry);

    // Scripts load and start from the same edit-mode state. Build compiles
    // (surfacing syntax errors immediately) and Start runs OnStart, in that
    // order, so a broken file is reported before anything is executed.
    scripts_.SetInput(&input());
    scripts_.Rebuild(scene.registry);
    scripts_.Start(scene.registry);
    audio_.Start(scene.registry); // play-on-start sources begin now

    setGameplayEnabled(true);
    playing_ = true;
}

void EditorApplication::stopPlay_(MyCoreEngine::Scene& scene)
{
    if (!playing_) return;
    // THE MODE GOES FIRST, and unconditionally. A mode lives inside a play
    // session (see the game-modes block in Run()), so Play is the only door in
    // and Stop is therefore always the right time to leave -- there is no such
    // thing as a mode this Stop did not start, and remembering which ones it did
    // is how a mode ends up still ticking over a stopped scene.
    //
    // BEFORE the gameplay gates below, so the mode's last frame is a frame it was
    // still being ticked in rather than one where FixedTick had already stopped
    // arriving. Exit() gives back what Enter took -- for the fighting game that
    // is its Fight.* action names, which live in the host's SHARED InputMap and
    // would otherwise sit on the J and A/D/W keys of an editor that has never
    // heard of them. Safe with nothing active, which is the common case.
    modes_.Leave();
    setGameplayEnabled(false);
    setGameplayInputEnabled(false); // no game to receive input once stopped
    // BEFORE anything below: the swap observers read playing_ (to arm
    // playSwapped_) and gameplayEnabled() (to decide whether to rebuild). Both
    // must already say "stopped" or the reload underneath would re-arm the flag
    // it is answering and build bodies edit mode does not want.
    playing_ = false;
    undo_.setRecordingEnabled(true);

    if (playSwapped_) {
        // The session changed scene. The snapshot describes a DIFFERENT file,
        // so restoring it here would put the pre-Play entities into whatever
        // scene the game ended on -- and currentScenePath_ points at that one,
        // which makes the next Ctrl+S an unrecoverable overwrite.
        //
        // Go back to the file Play started from instead. Host origin, so the
        // edit-mode gate lets it through.
        playSwapped_ = false;
        const bool back = loadSceneFromFile_(scene, playReturnScene_);
        if (back) {
            // The load's own observers did the selection/undo/CSM work.
            playSnapshot_.clear();
            pendingModelOps_.erase(
                std::remove_if(pendingModelOps_.begin(), pendingModelOps_.end(),
                               [](const PendingModelOp& op) { return op.requestedDuringPlay; }),
                pendingModelOps_.end());
            return;
        }
        // Renamed, deleted or corrupted while the game was running. Fall
        // through to the snapshot restore: those entities are the only copy of
        // the pre-Play scene that still exists, and dropping them because the
        // FILE went missing would turn a recoverable problem into data loss.
        // currentScenePath_ is corrected below so Save still cannot go astray.
        setSceneStatus_("Stop: could not reload '" + playReturnScene_ +
                        "' - restored the pre-Play scene in memory instead");
        std::cerr << "[editor] " << sceneStatus_ << "\n";
    }

    // Drop every native body BEFORE the restore: restoreScene() clears the
    // registry and resurrects entities via create(hint), so the entity->body
    // map would survive looking valid while pointing at freed bodies.
    physics_.Clear();
    // Same hazard as bodies: restoreScene() clears the registry and
    // resurrects entities via create(hint), so every entity->instance pair
    // would survive looking valid while pointing at a destroyed instance.
    // Clearing here also fires OnDestroy while the entities still exist.
    scripts_.Clear();
    audio_.Clear();   // stop all voices when leaving Play
    UndoHistory::restoreScene(scene.registry, assets_.get(), playSnapshot_);
    playSnapshot_.clear();
    // The restored entities came from playReturnScene_, so that is what Save
    // must target -- not whatever the game swapped to.
    if (!playReturnScene_.empty()) {
        std::snprintf(currentScenePath_, sizeof(currentScenePath_), "%s",
                      playReturnScene_.c_str());
    }
    // handles survive the restore, but the Game view must CUT back to the
    // edit-mode camera — blending from the play session's last pose would
    // look like gameplay continuing after Stop
    gameDirector_.cut();
    // ops REQUESTED during play die with the session (their entities would
    // have been discarded by the restore anyway); edit-requested ops that
    // deferred across play stay and land in the restored edit scene
    pendingModelOps_.erase(
        std::remove_if(pendingModelOps_.begin(), pendingModelOps_.end(),
                       [](const PendingModelOp& op) { return op.requestedDuringPlay; }),
        pendingModelOps_.end());
    // selection normally survives (same handles); it only drops if a
    // play-created entity was selected at Stop
    if (!scene.registry.valid(selected_)) selected_ = entt::null;
    // The restore rewrites transforms wholesale, so the dirty-caster flow
    // never sees the play-end poses as "departures" — far cascades would
    // keep shadows baked where things stood when Stop was pressed. A full
    // rebuild on a user action is imperceptible.
    forceAllCSMUpdate_();
    // Re-instantiate edit-mode script reflection (no OnStart/OnUpdate runs) so
    // [SerializeField] controls remain visible & editable immediately after Stop.
    scripts_.Rebuild(scene.registry);
}

void EditorApplication::doUndo_(MyCoreEngine::Scene& scene)
{
    // Belt and braces behind the menu/shortcut gates: every history entry
    // describes the pre-play registry, so applying one into a live play session
    // resurrects entities under handles physics and scripts still hold.
    if (playing_) return;
    undo_.undo(scene.registry, assets_.get());
    if (!scene.registry.valid(selected_)) selected_ = entt::null;
    // snapshot restores overwrite the live matrix, so the departure pose
    // never reaches the dirty-caster flow — rebuild shadows outright
    forceAllCSMUpdate_();
    scripts_.Rebuild(scene.registry);
}

void EditorApplication::doRedo_(MyCoreEngine::Scene& scene)
{
    if (playing_) return; // see doUndo_
    undo_.redo(scene.registry, assets_.get());
    if (!scene.registry.valid(selected_)) selected_ = entt::null;
    forceAllCSMUpdate_();
    scripts_.Rebuild(scene.registry);
}

void EditorApplication::DrawEditHistory(MyCoreEngine::Scene& scene)
{
    ImGui::SetNextWindowSize(ImVec2(280, 320), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Edit", &panels_.edit)) {
        if (playing_) {
            // play-mode changes are discarded by Stop, not undone; rewinding
            // history against play state would corrupt both
            ImGui::TextDisabled("(undo/redo disabled during play)");
            ImGui::End();
            return;
        }
        const bool canU = undo_.canUndo();
        const bool canR = undo_.canRedo();
        if (!canU) ImGui::BeginDisabled();
        if (ImGui::Button("Undo")) doUndo_(scene);
        if (!canU) ImGui::EndDisabled();
        ImGui::SameLine();
        if (!canR) ImGui::BeginDisabled();
        if (ImGui::Button("Redo")) doRedo_(scene);
        if (!canR) ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextDisabled("Ctrl+Z / Ctrl+Y");
        ImGui::Separator();

        const auto& entries = undo_.entries();
        if (entries.empty()) {
            ImGui::TextDisabled("(no edits yet)");
        }
        else {
            // clicking a row rewinds/replays history to just after that entry;
            // rows past the cursor are undone (dimmed)
            size_t target = entries.size() + 1; // sentinel: no click
            {
                const bool current = undo_.cursor() == 0;
                if (ImGui::Selectable("(initial state)", current)) target = 0;
            }
            for (size_t i = 0; i < entries.size(); ++i) {
                ImGui::PushID((int)i);
                const bool applied = i < undo_.cursor();
                if (!applied) ImGui::PushStyleVar(ImGuiStyleVar_Alpha,
                                                  ImGui::GetStyle().Alpha * 0.45f);
                const auto& ops = entries[i].ops;
                const uint32_t primary = ops.empty() ? 0u : (uint32_t)ops[0].entity;
                char row[192];
                if (ops.size() > 1) {
                    snprintf(row, sizeof(row), "%d. %s [e%u +%d]", (int)i + 1,
                             entries[i].label.c_str(), primary, (int)ops.size() - 1);
                }
                else {
                    snprintf(row, sizeof(row), "%d. %s [e%u]", (int)i + 1,
                             entries[i].label.c_str(), primary);
                }
                if (ImGui::Selectable(row, applied && i + 1 == undo_.cursor())) {
                    target = i + 1;
                }
                if (!applied) ImGui::PopStyleVar();
                ImGui::PopID();
            }
            if (target <= entries.size()) {
                undo_.jumpTo(scene.registry, assets_.get(), target);
                if (!scene.registry.valid(selected_)) selected_ = entt::null;
                forceAllCSMUpdate_(); // see doUndo_
                scripts_.Rebuild(scene.registry);
            }
        }
    }
    ImGui::End();
}

MyCoreEngine::Application* MyCoreEngine::CreateApplication()
{
    bool wantNativeVulkan = false;
#ifdef CSE_WITH_VULKAN_IMGUI
    bool cliOverride = false;
    for (const auto& arg : Application::StartupCommandLine()) {
        if (arg == "--vulkan") { wantNativeVulkan = true;  cliOverride = true; }
        if (arg == "--opengl") { wantNativeVulkan = false; cliOverride = true; }
    }
    if (!cliOverride) {
        ProjectSettings ps;
        ps.Load();
        if (ps.renderBackend == "Vulkan") {
            wantNativeVulkan = true;
        }
    }
    if (wantNativeVulkan) {
        RegisterBuiltinRHIBackends();
        const auto backends = RegisteredRHIBackends();
        const bool hasVk = std::find(backends.begin(), backends.end(), "Vulkan") != backends.end();
        if (!hasVk || !ShaderCompiler::IsAvailable()) {
            wantNativeVulkan = false;
        }
    }
#endif
    EditorApplication* app = new EditorApplication(wantNativeVulkan);
    app->Initialize();
    return app;
}

