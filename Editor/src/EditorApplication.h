#pragma once
#include "Engine.h"
#include "EditorImGuiLayer.h"
#include "UndoHistory.h"
#include "panels/SceneHierarchyPanel.h"
#include "panels/InspectorPanel.h"
#include "panels/AssetBrowserPanel.h"
// What ships, and the button that produces it. The panel edits the scene list
// in place and emits actions for everything that outlives a frame -- saving,
// preflight, starting and cancelling the build. See its header for the split.
#include "panels/BuildSettingsPanel.h"
#include "panels/ConsolePanel.h"
#include "panels/ProfilerPanel.h"
#include "panels/MaterialEditorPanel.h"
// The seam for panels this editor did NOT compile. The Combo Prover used to be
// included here and is now supplied by the fighting game through this registry
// -- see EditorPanel.h for why the editor must not know that game exists.
#include "EditorPanel.h"
#include "Subprocess.h"

#include <atomic>
#include <thread>

class EditorApplication : public MyCoreEngine::Application
{
public:
    explicit EditorApplication(bool nativeVulkan = false)
        : Application(1280, 720,
                      nativeVulkan ? "Cat Splat Engine [Vulkan 1.3]" : "Cat Splat Engine",
                      nativeVulkan)
        , nativeVulkanMode_(nativeVulkan) {}
    // Kill a hung cooker child, and ask a running build to stop. Both are child
    // processes this editor holds a handle to; leaving either running past
    // shutdown leaves an orphan compiler writing into the tree.
    ~EditorApplication() {
        cancelValidate_();
        cancelBuild_();
        if (csBuildThread_.joinable()) csBuildThread_.join();
        releaseRtInterop_(sceneRtInterop_);
        releaseRtInterop_(gameRtInterop_);
        // CRITICAL: shut down Vulkan ImGui and RHI UI resources BEFORE tearing
        // down the Vulkan swapchain/device!
        ui_.Shutdown();
        gameVkUiRenderer_.Shutdown();
        if (nativeVulkanMode_) {
            uiTextures_.Clear();
            uiFont_.Release();
        }
        vkRtRenderer_.Shutdown();
        gameVkRtRenderer_.Shutdown();
        if (rhiProbe_) {
            rhiProbe_->DestroySwapchain();
            rhiProbe_->Shutdown();
        }
    }

    void Initialize();

    void Run() override;

    // Scene viewport (god camera): renders the offscreen scene texture,
    // hosts the transform gizmo, and click-picks entities via ray-AABB.
    void DrawViewport(MyCoreEngine::Scene& scene);

    // Game viewport: what the game actually shows — rendered from the
    // scene's camera ENTITIES via a CameraDirector (priority selection +
    // blends, with a toolbar override picker) through a dedicated Renderer
    // (sharing the Scene view's renderer would thrash CSM cascades between
    // two frusta every frame). Skipped entirely while the panel is hidden.
    void DrawGameViewport(MyCoreEngine::Scene& scene, MyCoreEngine::Shader* shader,
                          float dt);

    void DrawInputPanel();

    // named layout save/load (Settings window; files in Layouts/*.ini)
    void DrawLayoutControls();

    void DrawTimeControls();

    // Main menu bar (File menu) + its New/Open/Save-As modals. Replaces the
    // old "Scene" settings tab; scene file operations belong under the title
    // bar, Unity-style, not buried in a tab.
    void DrawMainMenuBar(MyCoreEngine::Scene& scene);
    bool saveScene_(MyCoreEngine::Scene& scene);      // -> currentScenePath_
    void saveAll_(MyCoreEngine::Scene& scene);        // scene + editor layout
    void newScene_(MyCoreEngine::Scene& scene);       // reset + default content

    void DrawLightControls(MyCoreEngine::Scene& scene);

    void DrawIBLHDRControls(MyCoreEngine::Scene& scene);

    void DrawSunShadowControls(MyCoreEngine::Scene& scene);

    void DrawRenderingToggles(MyCoreEngine::Scene& scene);

    void DrawInformationPanel(const MyCoreEngine::Scene& scene, float dt);

    // Undo/redo buttons + clickable command history (P2-7)
    void DrawEditHistory(MyCoreEngine::Scene& scene);

private:
    void pickEntity_(MyCoreEngine::Scene& scene, float mouseU, float mouseV,
                     const glm::mat4& view, const glm::mat4& proj);
    void doUndo_(MyCoreEngine::Scene& scene);
    void doRedo_(MyCoreEngine::Scene& scene);

    // play-in-editor (P2-6): Play snapshots the registry and enables the
    // gameplay hooks; Stop disables them and restores the snapshot under
    // the original entity handles (selection + undo history stay valid).
    void startPlay_(MyCoreEngine::Scene& scene);
    void stopPlay_(MyCoreEngine::Scene& scene);

    // shared scene-load path (Scene panel button + asset browser): clears
    // undo/selection (stale handles) and forces a CSM rebuild (wholesale
    // scene replacement bypasses the departure-sphere dirty-caster flow —
    // old-scene shadows would stay baked in far cascades otherwise)
    bool loadSceneFromFile_(MyCoreEngine::Scene& scene, const std::string& path);
    // Minimal starting content (Main Camera + ground) used when no startup
    // scene exists and by New Scene. Never leaves the scene camera-less.
    void createDefaultScene_(MyCoreEngine::Scene& scene);
    bool setStartupScene_(const std::string& path); // updates buildSettingsStatus_
    // A quality tier OWNS the AA / LOD / cull / depth-prepass / bloom / cascade
    // settings, and both load paths re-apply the tier whenever it is not
    // Custom. So editing any of those individually while a tier is selected has
    // to demote to Custom -- otherwise the edit is saved to the file correctly
    // and then discarded by the re-apply on the next load, permanently.
    void demoteQualityToCustom_(MyCoreEngine::Scene& scene);
    // Write masterVolume_ back to project.json, preserving the other fields
    // (load-modify-save, like setStartupScene_).
    void saveMasterVolume_();
    void saveEngineV2Settings_();
    struct RtViewportInterop {
        unsigned int         interopTex = 0;
        unsigned int         interopMemObj = 0;
        uint64_t             importedVersion = 0;
        uint64_t             vkImGuiTex = 0;
        uint64_t             vkImGuiVersion = 0;
        unsigned int         displayTex = 0;
        uint32_t             displayW = 0;
        uint32_t             displayH = 0;
        uint32_t             lastW = 0;
        uint32_t             lastH = 0;
        std::vector<uint8_t> pixels;
    };

    void initRhiProbe_(const std::string& preferredBackend);
    void restartEditorProcess_();
    void releaseRtInterop_(RtViewportInterop& vp);
    bool ensureRtInteropTexture_(MyCoreEngine::VulkanRayTracingRenderer& rt, RtViewportInterop& vp);
    uint64_t renderVulkanRtViewport_(MyCoreEngine::Scene& scene,
                                     MyCoreEngine::VulkanRayTracingRenderer& rt,
                                     RtViewportInterop& vp,
                                     const MyCoreEngine::RTCameraParams& rtCam,
                                     float viewW, float viewH,
                                     bool& outDeviceLost);
    void handleVulkanDeviceLost_();
    MyCoreEngine::ScriptSettings makeEditorScriptSettings_() const;
    bool ensureScriptBackendForPath_(MyCoreEngine::Scene& scene, const std::string& scriptPath);
    void attachScriptToEntity_(MyCoreEngine::Scene& scene, entt::entity target, const std::string& scriptPath);
    void syncCSharpIdeWorkspace_(bool forceRewriteCsproj, bool runRestore);
    void startCSharpBuild_(bool restoreOnly = false);
    void pollCSharpBuild_(MyCoreEngine::Scene& scene);
    void pollCSharpFocusAutoRebuild_();
    void openCSharpProjectInIde_();
    void createCSharpBehaviour_(const std::string& className, bool openAfterCreate = true);
    // Shadow rebuilds must hit BOTH renderers — the Game view keeps its own
    // CSM state and would otherwise hold stale baked shadows.
    void forceAllCSMUpdate_() {
        if (nativeVulkanMode_) return;
        renderer().forceCSMUpdate();
        gameRenderer_.forceCSMUpdate();
    }
    // Async model ops (P4-3 phase 3): spawn/assign REQUEST the model and
    // return immediately; the entity appears (undo-recorded) when the
    // decode lands, at the position/target captured at request time.
    // Cache hits complete inline, same frame as before.
    void spawnModelEntity_(MyCoreEngine::Scene& scene, const std::string& path,
                           const glm::vec3& pos);
    void assignModelToEntity_(MyCoreEngine::Scene& scene, const std::string& path,
                              entt::entity target);
    void createPrefabFromEntity_(MyCoreEngine::Scene& scene, entt::entity root,
                                 const std::string& targetDir = "Exported/Prefabs");
    void instantiatePrefabEntity_(MyCoreEngine::Scene& scene, const std::string& prefabPath,
                                  const glm::vec3& pos);
    void applyPrefabInstance_(MyCoreEngine::Scene& scene, entt::entity entity);
    void revertPrefabInstance_(MyCoreEngine::Scene& scene, entt::entity entity);
    void pollPendingModelOps_(MyCoreEngine::Scene& scene);
    // spawn `AssetCooker validate` as a child process on a worker thread
    // (crash isolation: hostile assets take down the cooker, not us)
    void startValidate_();

    // ---- Build Settings ------------------------------------------------
    // Read Exported/build.json, seeding a one-entry list from the legacy
    // startupScene when there is no file yet. Called once at startup and again
    // by the panel's Reload.
    void loadBuildSettings_();
    // False on a refused or failed write, which is not the same as "nothing
    // happened": a Malformed standing refuses BEFORE opening the file, and a
    // stream that went bad partway leaves a truncated build list. Both are
    // reported; the caller decides whether that matters to its own status line.
    bool saveBuildSettings_();
    // Cheap-but-not-free: it stats the scene list and walks the staged asset
    // root, so it runs on request (the panel opening, an explicit Check, a save,
    // the end of a build) rather than per frame. BuildPipeline.h says so.
    void runBuildPreflight_();
    void startBuild_();
    void cancelBuild_();
    // Drain the running job's progress and log. Called EVERY FRAME a job exists,
    // deliberately outside `if (panels_.build)`: a build whose pipe stops being
    // drained fills the OS buffer and the child WEDGES, so closing the window
    // must not be able to stall a compile. See BuildSettingsPanel.h note 2.
    void pollBuild_();
    // What the pipeline needs to know about the tree this editor was built from.
    // A plain struct the host fills; see the definition for where the values
    // come from and why they are compile definitions here.
    MyCoreEngine::BuildEnvironment buildEnvironment_() const;
    // Empty when a build is possible at all. Non-empty means this editor was
    // configured without the definitions above, which is a "reconfigure with
    // CMake" problem rather than anything on the panel.
    std::string buildEnvironmentProblem_() const;

    void finishSpawn_(MyCoreEngine::Scene& scene,
                      const std::shared_ptr<MyCoreEngine::Model>& model,
                      const glm::vec3& pos);
    void finishAssign_(MyCoreEngine::Scene& scene,
                       const std::shared_ptr<MyCoreEngine::Model>& model,
                       entt::entity target);

    // Transient 3D preview actors + 3D viewport debug overlay emitted by title panels
    // (excluded from Scene Save, UndoHistory, and Play mode snapshots).
    void syncTitlePreview_(MyCoreEngine::Scene& scene, const editor::PreviewSceneRequest& preview);
    void clearTitlePreview_(MyCoreEngine::Scene& scene);
    void drawViewportOverlay_(const editor::ViewportOverlay& overlay,
                              const glm::mat4& view, const glm::mat4& proj,
                              float rectX, float rectY, float rectW, float rectH);

    EditorImGuiLayer ui_;                 // <-- persistent member
    SceneHierarchyPanel hierarchy_;
    InspectorPanel      inspector_;
    AssetBrowserPanel   assetBrowser_;
    BuildSettingsPanel  buildPanel_;
    ConsolePanel        console_;
    ProfilerPanel       profiler_;
    MaterialEditorPanel materialEditor_;
    // Panels supplied by whatever title this editor was built with, if any.
    // Populated once in Initialize() and empty in a title-free build. Declared
    // beside the built-in panels rather than off in some extension section,
    // because as far as the UI loop is concerned it is one more thing to draw.
    editor::PanelRegistry titlePanels_;
    std::vector<entt::entity> titlePreviewEntities_;
    std::vector<std::shared_ptr<MyCoreEngine::Material>> titlePreviewMaterials_;
    // Engine-side asset filesystem domain: cached tree of Exported/, all
    // disk walking + rescan throttling live here; the panel is a view.
    MyCoreEngine::AssetIndex assetIndex_;
    // Owned here because it needs the Scene and the AssetManager, neither of
    // which Application owns. Application only drains it, at the frame
    // boundary — see Application::RunLoop.
    std::unique_ptr<MyCoreEngine::SceneLoader> sceneLoader_;
    // The menu's host verbs, kept because the per-frame counter push needs them
    // and because the editor's refusals capture `this`.
    MyCoreEngine::MenuUIHooks menuHooks_;
    MyCoreEngine::UINavSynth  navSynth_;   // holds the auto-repeat clock

    // The modes this build ships, and which one the editor is IN.
    //
    // A MODE IS A PLAY-SESSION THING HERE. It is entered from the menu being
    // previewed in the Game view, that menu's verbs are refused while the editor
    // is stopped (MenuUIHooks::allowHostMutation, [this]{ return playing_; }),
    // and a mode's fixed tick is the play session's fixed tick — RunLoop skips
    // the gameplay hooks entirely while gameplayEnabled_ is off. So this is
    // never non-empty outside Play, and startPlay_/stopPlay_ are the two ends of
    // its life. See the discussion at menuHooks_.onEnterMode in Run().
    //
    // UNGUARDED, on purpose: GameModeRegistry is an Engine type and is always
    // available, so an editor built with no title is this editor with an empty
    // list rather than a second shape of editor. Only the REGISTRATION call is
    // guarded (Initialize()), which is the split PlayerMain makes too.
    //
    // A MEMBER for the same reason as everything above it: the fixed-tick hook,
    // the Game view's UI draw and the input capture provider all capture it by
    // reference and are invoked for the app's whole life. It also OWNS the
    // modes, and a mode's destructor must not run after the GL context is gone —
    // a derived member is destroyed before Application's window, so a member
    // here is the placement that is safe and a local in Run() would not be.
    MyCoreEngine::GameModeRegistry modes_;
    // Refuses GAME-originated swaps while stopped. The Game panel dispatches
    // the game's UI clicks even in edit mode, so without this a menu button in
    // a document being authored could replace the scene under the author.
    struct EditModeGate : MyCoreEngine::ISceneSwapObserver {
        const bool* playing = nullptr;
        bool AllowSceneSwap(const MyCoreEngine::SceneSwapContext& c,
                            std::string& reason) override {
            if (c.origin == MyCoreEngine::SceneSwapOrigin::Host) return true;
            if (playing && *playing) return true;
            reason = "the game asked to change scene while the editor is stopped";
            return false;
        }
    } editModeGate_;
    entt::entity        selected_ = entt::null;

    // async model requests awaiting their decode (spawn ops carry the
    // drop position captured at request time; assign ops carry the target
    // entity, revalidated at completion — it can die in the meantime).
    // Edit/play boundary: the poll is GATED off during play, so ops
    // requested in edit mode defer across a play session and land in the
    // restored edit scene (undo-recorded); ops requested DURING play are
    // tagged and dropped at Stop — their intent died with the session,
    // matching the old sync semantics where play spawns were discarded.
    struct PendingModelOp {
        MyCoreEngine::AssetManager::ModelRequestHandle req;
        glm::vec3 spawnPos{ 0.f };
        entt::entity assignTo = entt::null; // null = spawn op
        bool requestedDuringPlay = false;
    };
    std::vector<PendingModelOp> pendingModelOps_;

    // Which view the Inspector shows: an asset click hands it to the
    // asset view; a NEWLY selected entity (hierarchy, viewport pick,
    // spawn) reclaims it. The entity selection itself is never cleared by
    // asset clicks — "assign to selected" flows depend on it surviving.
    bool inspectorShowsAsset_ = false;

    // AssetCooker validation run: child process via CreateProcess (we hold
    // the process handle so shutdown can kill a hung cooker) with its
    // stdout piped; a dedicated reader thread drains the pipe (NOT a pool
    // worker — a blocked pipe read must never stall asset decodes or the
    // RunLoop exit drain). stderr stays on the editor console.
    struct ValidateRun {
        std::thread reader;
        editor::Subprocess proc;      // the child; killable, stdout piped
        std::atomic<bool> done{ false };
        std::string output;           // reader-owned until done
        // exit code is read via proc.wait() on the main thread after join
    };
    std::unique_ptr<ValidateRun> validateRun_;
    void cancelValidate_();           // kill + join (shutdown path)
    bool validateRunning_ = false;
    bool validateOpen_ = false;       // report window visibility
    std::string validateReport_;

    // startup-scene display cache + status line (Scene panel); set from
    // either the panel button or the asset browser context menu
    std::string startupSceneDisplay_;
    std::string buildSettingsStatus_;
    bool startupSceneLoaded_ = false;

    // ---- what ships ----------------------------------------------------
    // The ORDERED build list, owned here rather than in the panel because two
    // things edit it: the panel, and File > Set Current Scene as Player Startup,
    // which BuildSettings.h names as the menu item `SetStartupScene` becomes. A
    // copy inside the panel would mean those two disagreeing the moment the
    // panel was closed.
    MyCoreEngine::BuildSettings           buildSettings_;
    // How the last load went. KEPT, not discarded, because Malformed is the
    // state in which saving would overwrite somebody's list with defaults -- the
    // panel goes read-only on it and saveBuildSettings_ refuses on it.
    MyCoreEngine::BuildSettingsLoadResult buildLoad_;
    bool buildDirty_ = false;      // edits not yet written to build.json
    bool buildFocus_ = false;      // one-shot: File > Build Settings... pressed

    // The cached preflight. NOT re-run per frame: it stats the scene list and
    // walks the staged asset root (BuildPipeline.h). Stale means the settings
    // moved since; the panel shows that rather than presenting old answers as
    // current, and BuildJob::Start re-runs it anyway so a stale one can never
    // produce a wrong build.
    MyCoreEngine::BuildPreflight buildPreflight_;
    bool buildPreflightValid_ = false;
    bool buildPreflightStale_ = true;

    // The running build. ONE DEDICATED THREAD inside the job (BuildPipeline.h
    // explains why not the JobSystem: its pool is hardware_concurrency/3 clamped
    // to [1,4] and has no cancellation, and a build occupies a thread for
    // minutes). This side of it is main-thread only.
    std::unique_ptr<MyCoreEngine::BuildJob> buildJob_;
    MyCoreEngine::BuildProgress buildProgress_;
    // Survives the job, which is the point: BuildPipeline.h calls the report
    // "a value the panel keeps after the job is gone", and the panel that keeps
    // it has to be one that is still there when the window is reopened.
    MyCoreEngine::BuildReport   buildReport_;
    bool        buildHaveReport_ = false;
    std::string buildLog_;
    // A full compile is megabytes and every byte of it is copied into an ImGui
    // draw. The tail is what answers the question, so the head is dropped at a
    // line boundary once the buffer passes this.
    static constexpr std::size_t kMaxBuildLogBytes = 512u * 1024u;

    MyCoreEngine::RenderTarget sceneTarget_;
    MyCoreEngine::RenderTarget gameTarget_;   // Game panel's offscreen target
    MyCoreEngine::Renderer gameRenderer_;     // own CSM state for the game frustum
    Camera gameCamera_;                       // scratch, written by gameDirector_
    // The Game panel's own director (the Application one only runs when
    // renderFromSceneCamera is on — the player). Reset whenever entity
    // handles go stale (scene load / new scene) or after play-stop's bulk
    // restore (cut back to the edit-mode camera, don't blend).
    MyCoreEngine::CameraDirector gameDirector_;
    MyCoreEngine::Shader* sceneShader_ = nullptr; // Run()'s shader (outlives the loop)
    bool viewportHovered_ = false;
    bool viewportFocused_ = false; // Viewport is the focused ImGui window
    bool camLooking_ = false; // RMB look drag started over the viewport
    GLFWwindow* lookWindow_ = nullptr; // platform window holding the disabled cursor
    int  gizmoOp_ = 0; // 0 translate, 1 rotate, 2 scale

    UndoHistory undo_;
    bool gizmoWasUsing_ = false;   // edge-detects gizmo drag end for coalescing
    Transform gizmoBefore_{};      // selected entity's transform before the drag

    bool playing_ = false;                      // play-in-editor state
    // A game-initiated scene swap DURING play invalidates the whole Stop
    // contract: playSnapshot_ holds the scene you pressed Play in, but the
    // registry now holds a different one entirely. Restoring the snapshot over
    // it would resurrect the old entities into a file they do not belong to --
    // and currentScenePath_ has already followed the swap, so the next Ctrl+S
    // would write them straight over it. Stop reloads instead.
    bool playSwapped_ = false;
    std::string playReturnScene_;   // what to reload; captured at Play
    UndoHistory::SceneSnapshot playSnapshot_;   // edit-mode scene, restored on Stop

    // Physics: one active backend for the whole world. Bodies exist only for
    // the duration of a play session (built in startPlay_, cleared in
    // stopPlay_), so edit-mode poses are never disturbed by the solver.
    MyCoreEngine::PhysicsWorld physics_;
    std::string physicsStatus_; // last backend switch result, shown in Settings

    // Scripting: same lifecycle as physics. Instances are created on Play and
    // destroyed on Stop, so a script can never mutate the edit-mode scene the
    // author is looking at.
    MyCoreEngine::ScriptWorld scripts_;

    // Audio: same lifecycle as physics/scripting. Voices start on Play and stop
    // on Stop, so the edit-mode scene the author is looking at stays silent.
    MyCoreEngine::AudioWorld audio_;
    // Editor-side mirror of the master volume: AudioWorld only has a setter,
    // so the Settings slider reads from here. Persisted in project.json.
    float masterVolume_ = 1.0f;

    // "Use Sun Dir for Shading Light": drives scene.LightDir() from the sun
    // while on. Must persist across frames — as a function-local it could never
    // latch (see DrawSunShadowControls).
    bool syncShadingLightToSun_ = false;

    // In-game UI. Bound to the GAME renderer only: the Scene view is the
    // authoring camera and must stay free of game UI (same split Unity makes),
    // while the Game view has to show exactly what the Player ships. Outlives
    // RunLoop because the draw callback captures it by reference.
    // Drives every UIDocumentComponent in the scene, so the Game view previews
    // scene-declared UI exactly as the Player renders it — same code, same
    // assets, nothing installed by either executable. Outlives RunLoop because
    // the draw callback holds it by reference.
    MyCoreEngine::UIWorld uiWorld_;
    MyCoreEngine::Font    uiFont_;
    // Declared AFTER uiWorld_ is not required — the world only holds a pointer
    // — but it must outlive the GL context, which the host owns.
    MyCoreEngine::ui::UITextureCache uiTextures_;

    // Game panel focus. The Scene view stays navigable with the same keys while
    // playing, because gameplay only reads input while the game has it.
    //
    // TWO flags, because the panel holds two different UIs: the editor's own
    // toolbar widgets and, inside the image, the GAME's UI. `gameViewFocused_`
    // is "this panel is the focused one"; `gameSurfaceFocused_` is the narrower
    // "and the thing holding the keyboard inside it is the game". Only the
    // second may route keys to the game, or one Tab moves focus in two places
    // at once — ImGui's nav to the next toolbar widget, and the HUD's to its
    // next element.
    bool gameViewFocused_ = false;
    bool gameSurfaceFocused_ = false;

    // A MODE HAS THE SCREEN *AND* THE KEYBOARD. Both halves or neither, which is
    // exactly what IGameMode::OwnsScreen documents, ANDed with the editor's own
    // extra condition: this host's screen is a docked panel among live ImGui
    // shortcuts, so "the mode owns it" can only mean "while the Game SURFACE is
    // the thing holding focus". The Player has no such condition because it has
    // no second UI to lose focus to.
    //
    // gameSurfaceFocused_, not gameViewFocused_: clicking the camera picker or
    // the Blend field focuses the panel without handing the fight the keyboard,
    // and the narrow flag is the one every other gate in this file reads.
    //
    // Asked by the capture provider (whether RunLoop's Escape-quits and fly
    // camera stand down) and by the Game panel's toolbar (what it tells the
    // author about where input is going). One function, because two call sites
    // that answered it differently would be a fly camera and a fight both
    // acting on one W.
    bool modeHasTheKeyboard_() const {
        return modes_.activeOwnsScreen() && gameSurfaceFocused_;
    }

    // A text field in the PREVIEWED document is typing, and the keys really are
    // going there. The keyboard forward in DrawGameViewport is
    // `gameSurfaceFocused_ && !ui_.WantTextInput()` and is NOT gated on
    // playing_, so this is live in EDIT mode -- the only mode Ctrl+S / Ctrl+Z /
    // Ctrl+P are enabled in. ImGui's own WantTextInput cannot see it: the Game
    // view is an ImGui::Image, not an InputText, so typing a name into a game
    // text field and pressing Ctrl+Z undid the last SCENE edit instead of the
    // last character. Scoped to gameSurfaceFocused_ deliberately: a field that
    // merely still holds focus while the user works in an ImGui panel must not
    // deadlock the editor's shortcuts.
    //
    // ...AND NOT WHILE A MODE OWNS THE SCREEN. uiWorld_ is not updated at all
    // then (see the Game view's UI draw), so wantsTextInput() is frozen at
    // whatever the previewed menu believed on the way in. A name half-typed into
    // a title screen would otherwise keep Ctrl+P disabled for the whole fight —
    // and Ctrl+P is how you stop it.
    bool gameIsTyping_() const {
        return gameSurfaceFocused_ && !modes_.activeOwnsScreen() &&
               uiWorld_.wantsTextInput();
    }

    // Which aspect ratio the Game view's surface is locked to.
    //
    // The panel is dockable and resizable, so its shape is an accident of
    // whatever layout you happen to be using — and a HUD authored against a
    // 2.3:1 dock reads completely differently in a shipped 16:9 window. The
    // surface is letterboxed inside the panel instead, so what this panel shows
    // is a shape a build will actually have.
    //
    // Index into kGameAspects in the .cpp. Not persisted: it lives with the
    // session, like every other Game-view toggle.
    int gameAspect_ = 1;   // 16:9
    std::string bootStatus_;    // what happened at startup (loaded / defaulted)
    char        currentScenePath_[260] = "Exported/scene.json"; // File menu target

    // The Open / Save-As modals edit THIS, never currentScenePath_ directly.
    // ImGui::InputText writes back into its buffer every frame the value
    // changes -- EnterReturnsTrue is not set -- so binding it to the save
    // target meant typing a path retargeted Ctrl+S the instant the first
    // character landed, and Cancel left it retargeted. The next save then wrote
    // the scene that was open over a file the author had only typed the name
    // of. Committed only where an action actually succeeds.
    char        scenePathEdit_[260] = "";

    // Set when a save was asked for with no target -- an UNTITLED scene, which
    // is what New Scene now leaves behind. DrawMainMenuBar turns it into the
    // Save As modal on the next frame. Before this, New Scene kept the previous
    // file as the save target, so the very next Ctrl+S wrote a brand-new empty
    // scene over the level the author had just been editing.
    bool        pendingSaveAs_ = false;
    // Last save/load result, shown centred in the title bar INSTEAD of the
    // scene name. It decays back: a confirmation is worth reading once, but
    // leaving it up forever means the one label in the whole editor whose job
    // is to answer "which scene am I in" stops answering it. Every write goes
    // through setSceneStatus_ so a new call site cannot land a sticky one.
    std::string sceneStatus_;
    float       sceneStatusTtl_ = 0.f;  // seconds left; ticked in DrawMainMenuBar
    static constexpr float kSceneStatusSeconds = 30.f;
    void setSceneStatus_(std::string s) {
        sceneStatus_ = std::move(s);
        sceneStatusTtl_ = kSceneStatusSeconds;
    }

    // Panel visibility, toggled from the Window menu. All on by default;
    // hiding one skips its draw (and, for the Game view, its render).
    //
    // The BUILT-IN panels only. A title's panels keep their bools inside
    // titlePanels_, because this struct is reset wholesale by "Show All Panels"
    // and a registry entry has its own opinion about what its default is.
    struct PanelVis {
        bool scene = true, game = true, hierarchy = true, inspector = true,
             assets = true, console = true, information = true, edit = true, settings = true;
        // OFF by default, unlike every other built-in. Build Settings is a
        // task-specific tool you open when you are shipping, the same judgement
        // the panel registry lets a title panel make for itself
        // (IEditorPanel::VisibleByDefault). "Show All Panels" resets the whole
        // struct, so it correctly leaves this one hidden.
        bool build = false;
        bool profiler = false;
        bool materialEditor = false;
    } panels_;

    // layout .ini to load before the next frame (empty = none). Deferred
    // because settings must be (re)applied outside NewFrame/Render.
    std::string pendingLayoutLoad_;

    std::unique_ptr<MyCoreEngine::AssetManager> assets_;

    // Engine v2 runtime controls (ADR-024): live RHI capability probe (shown in
    // Profiler & Settings -> Engine v2) and persisted scripting / RHI preferences.
    bool                                       nativeVulkanMode_ = false;
    uint32_t                                   swapW_ = 0;
    uint32_t                                   swapH_ = 0;
    bool                                       swapVsync_ = false;
    float                                      lastVulkanSwapMs_ = 0.0f;
    std::unique_ptr<MyCoreEngine::IRHIBackend> rhiProbe_;
    MyCoreEngine::VulkanRayTracingRenderer     vkRtRenderer_;
    MyCoreEngine::VulkanRayTracingRenderer     gameVkRtRenderer_;
    MyCoreEngine::Renderer2D                   gameVkUiRenderer_;
    MyCoreEngine::UIDrawFn                     gameUiDraw_;
    bool                                       vulkanRtViewport_ = false;
    bool                                       gameVulkanRtViewport_ = false;
    bool                                       rtEnableTemporal_ = true;
    bool                                       rtEnableSpatial_ = true;
    bool                                       rtEnableRtao_ = true;
    bool                                       rtEnableSoftShadows_ = true;
    float                                      rtExposure_ = 1.0f;
    float                                      rtResScale_ = 0.75f;
    bool                                       renderBackendRestartPrompt_ = false;
    bool                                       rtInteropProbed_ = false;
    bool                                       rtInteropSupported_ = false;
    RtViewportInterop                          sceneRtInterop_;
    RtViewportInterop                          gameRtInterop_;
    std::string activeScriptBackend_;
    std::string activeRenderBackend_ = "Vulkan";
    bool        enableRayTracing_ = true;
    std::string engineV2Status_;

    // Background `dotnet build` / `dotnet restore` runner for C# game scripts (Settings -> Engine v2)
    std::thread       csBuildThread_;
    std::atomic<bool> csBuildRunning_{ false };
    std::atomic<bool> csBuildDone_{ false };
    std::atomic<bool> csBuildRestoreOnly_{ false };
    std::atomic<int>  csBuildExitCode_{ 0 };
    std::mutex        csBuildMutex_;
    std::string       csBuildOutput_;
    char              newCSharpNameBuf_[64] = "NewBehaviour";
    std::filesystem::path lastCreatedCSharpFile_;
    entt::entity      lastSyncedScriptEntity_ = entt::null;
    std::string       lastSyncedScriptPath_;

    // External IDE / Roslyn LSP workflow (EV2.17)
    int               externalIdePresetIdx_ = 0; // maps to editor::ExternalIdePreset
    char              customIdeCommandBuf_[256] = "";
    bool              autoRebuildCSharpOnFocus_ = true;
    bool              editorWindowFocusedLastFrame_ = true;
    uint64_t          lastCSharpFingerprint_ = 0;
};