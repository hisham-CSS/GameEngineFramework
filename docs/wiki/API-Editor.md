# API: Editor extension

Verified: 2026-12-21 @ 5a3a55d

Reference for the classes that make up the editor and the Hub. The part meant for outside use is the [panel extension seam](#panel-extension-seam). The rest is internal to the `Editor` and `Launcher` executables and is documented for contributors. For the design, read [Editor](Editor.md).

Everything here runs on the main thread unless a table says otherwise. Drawing functions must be called between ImGui's new frame and its render.

## Panel extension seam

What a title implements to add a window to the editor. The header includes no ImGui, engine or title type.

**Header:** `Editor/src/EditorPanel.h`

| `IEditorPanel` method | Contract |
|---|---|
| `const char* MenuLabel() const` | Label in the Window menu. Must be unique, because `SetVisible` finds panels by it |
| `void Draw(const PanelContext& ctx, bool* pOpen)` | Called each frame while visible. The panel opens its own window and passes `pOpen` to it |
| `bool VisibleByDefault() const` | Defaults to false |

| `PanelRegistry` method | Behaviour |
|---|---|
| `void Add(std::unique_ptr<IEditorPanel> panel)` | Takes ownership. Null is ignored. Order of calls is draw and menu order |
| `bool empty() const` | True when no title registered anything |
| `int count() const` | Number of panels |
| `void DrawMenuItems()` | Draws a separator and one toggle per panel |
| `void DrawVisible(const PanelContext& ctx)` | Clears the overlay and preview, draws visible panels, then handles an open request |
| `const ViewportOverlay& overlay() const` | What panels drew this frame |
| `const PreviewSceneRequest& preview() const` | What panels asked to preview this frame |
| `bool SetVisible(const char* menuLabel, bool visible)` | False when no panel has that label |
| `void ResetToDefaults()` | Restores default visibility and clears both requests |

| Function | Behaviour |
|---|---|
| `void RegisterTitlePanels(PanelRegistry& registry)` | Defined by the title. Declared only when `CSE_EDITOR_TITLE_PANELS` is defined |

| `PanelContext` field | Default | Meaning |
|---|---|---|
| `contentRoot` | `"Exported"` | Where content files are |
| `playing` | false | Whether Play is on |
| `deltaTime` | 0 | Seconds since the last frame |
| `overlay` | null | Filled in by the registry, so a drawn panel can use it |
| `preview` | null | Same |
| `openPanelRequest` | null | Write another panel's label here to open it |

```cpp
class HitboxPanel final : public editor::IEditorPanel {
public:
    const char* MenuLabel() const override { return "Hitboxes"; }
    void Draw(const editor::PanelContext& ctx, bool* pOpen) override {
        if (ImGui::Begin("Hitboxes", pOpen) && ctx.overlay) {
            editor::WireBox3D box;
            box.max[0] = box.max[1] = box.max[2] = 1.0f;
            box.label = "jab";
            ctx.overlay->boxes.push_back(box);
        }
        ImGui::End();
    }
};

namespace editor {
void RegisterTitlePanels(PanelRegistry& registry) {
    registry.Add(std::make_unique<HitboxPanel>());
}
}
```

The library that defines `RegisterTitlePanels` sets `CSE_EDITOR_TITLE_PANELS` as an `INTERFACE` or `PUBLIC` definition, and the root `CMakeLists.txt` links it to `Editor`.

### Overlay types

World-space shapes drawn over the Scene view. Rebuild them every frame.

**Header:** `Editor/src/EditorPanel.h`

| `ViewportOverlay` member | Meaning |
|---|---|
| `boxes` | List of `WireBox3D` |
| `lines` | List of `Line3D` |
| `labels` | List of `Label3D` |
| `void Clear()` | Empties all three |
| `bool Empty() const` | True when all three are empty |

| `WireBox3D` field | Default |
|---|---|
| `min` | zero |
| `max` | zero |
| `color` | opaque white |
| `fillAlpha` | 0.16 |
| `thickness` | 2 |
| `label` | empty |

| `Line3D` field | Default |
|---|---|
| `a` | zero |
| `b` | zero |
| `color` | opaque white |
| `thickness` | 1.5 |

| `Label3D` field | Default |
|---|---|
| `pos` | zero |
| `color` | opaque white |
| `text` | empty |

### Preview types

Models the editor should show while a panel is open. The editor makes real entities for them and removes them before saving, loading or playing.

**Header:** `Editor/src/EditorPanel.h`

| `PreviewSceneRequest` member | Meaning |
|---|---|
| `actors` | List of `PreviewActorDesc` |
| `camera` | A `PreviewCameraRequest` |
| `void Clear()` | Resets both |
| `bool Active() const` | True when there is at least one actor |

| `PreviewActorDesc` field | Default | Meaning |
|---|---|---|
| `name` | empty | Entity name |
| `modelPath` | empty | Model to load |
| `clipName` | empty | Animation clip |
| `frameIndex` | 0 | Frame of that clip |
| `position` | zero | World position |
| `rotationDeg` | zero | Euler degrees |
| `scale` | 1, 1, 1 | |
| `overrideMaterial` | false | Use the material fields below |
| `toonShading` | false | |
| `baseColor` | white | |
| `metallic` | 0.15 | |
| `roughness` | 0.42 | |
| `emissive` | zero | |
| `castsShadow` | true | |

| `PreviewCameraRequest` field | Default | Meaning |
|---|---|---|
| `focusRequested` | false | Move the Scene camera this frame |
| `position` | zero | Camera position |
| `target` | zero | Point to look at |
| `farClip` | 2500 | Far plane |

## EditorApplication

The editor itself, derived from `MyCoreEngine::Application`. Almost all of it is private. The entry point in `Editor/src/EditorMain.cpp` creates one and calls `Run`.

**Header:** `Editor/src/EditorApplication.h`

| Method | Behaviour |
|---|---|
| `void Initialize()` | Registers title panels and game modes and loads `build.json` |
| `void Run()` | Creates the scene and worlds and runs until the window closes. Throws if a native Vulkan swapchain cannot be made |
| `~EditorApplication()` | Stops the validator and any build, waits for a C# build, then shuts down graphics |

## UndoHistory

Snapshot-based undo for entities, and the snapshot used by Play and Stop.

**Header:** `Editor/src/UndoHistory.h`

| Editing | Behaviour |
|---|---|
| `void beginEdit(entt::registry& reg, entt::entity e, std::string label)` | Captures the state before a drag. A repeat with the same entity and label is ignored |
| `void touchEdit(const std::string& label)` | Say each frame that the widget is still there |
| `void endEdit(entt::registry& reg)` | Captures the state after. No entry if nothing changed |
| `void endEditIf(entt::registry& reg, const std::string& label)` | Ends only the edit with that label |
| `void cancelEdit()` | Drops the open edit |
| `void cancelEditIf(const std::string& label)` | Drops it only when the label matches |
| `bool editActive() const` | True while an edit is open |
| `void tickFrame(entt::registry& reg)` | Call once per frame after all panels. Commits an edit nobody touched |
| `void record(entt::registry& reg, entt::entity e, std::string label, const std::function<void()>& mutate)` | Snapshot, run `mutate`, snapshot, push. Use it for instant changes |
| `void recordCreate(entt::registry& reg, entt::entity e, std::string label)` | Call after creating the entity |
| `void recordDelete(entt::registry& reg, entt::entity e, std::string label)` | Call before destroying it. Includes the subtree |
| `void recordTransformChange(entt::registry& reg, entt::entity e, const Transform& before, std::string label)` | For a gizmo that already moved the entity |

| History | Behaviour |
|---|---|
| `static constexpr size_t kMaxEntries` | 100. The oldest entry is dropped |
| `void setRecordingEnabled(bool on)` | Off during Play. `record` still runs its change |
| `bool recordingEnabled() const` | |
| `bool canUndo() const` | |
| `bool canRedo() const` | |
| `void undo(entt::registry& reg, MyCoreEngine::AssetManager* assets)` | `assets` reloads models by path |
| `void redo(entt::registry& reg, MyCoreEngine::AssetManager* assets)` | |
| `void jumpTo(entt::registry& reg, MyCoreEngine::AssetManager* assets, size_t target)` | Undo or redo until `target` entries are applied |
| `const std::deque<Entry>& entries() const` | Each `Entry` has a `label` and a list of `SubOp` |
| `size_t cursor() const` | Entries before it are applied |
| `void clear()` | Call when the scene is replaced |

| Snapshots | Behaviour |
|---|---|
| `static EntitySnapshot capture(entt::registry& reg, entt::entity e)` | One entity |
| `static void apply(entt::registry& reg, MyCoreEngine::AssetManager* assets, entt::entity e, const EntitySnapshot& snap)` | Makes the entity match, removing tracked components it lacks |
| `static SceneSnapshot captureScene(entt::registry& reg)` | Every entity |
| `static void restoreScene(entt::registry& reg, MyCoreEngine::AssetManager* assets, const SceneSnapshot& snap)` | Clears the registry and recreates entities under the same handles |

| Nested type | Contents |
|---|---|
| `SubOp` | An `entity`, and optional `before` and `after` snapshots. An empty side means the entity did not exist |
| `Entry` | A `label` and its `ops` |
| `SceneSnapshot` | Pairs of entity and `EntitySnapshot` |

After `undo`, `redo` or `restoreScene`, the caller must force a shadow rebuild and re-check any stored entity handle.

```cpp
undo.record(registry, entity, "Toggle light", [&] {
    registry.get<LightComponent>(entity).enabled = false;
});
```

### EntitySnapshot

The components undo and Play can restore. Each has a `has...` flag and a copy.

**Header:** `Editor/src/UndoHistory.h`

| Member | Restores |
|---|---|
| `name` | `Name` |
| `transform` | `Transform` |
| `modelPath` | `ModelComponent`, reloaded by path |
| `aabb` | `AABB` |
| `overrides` | `MaterialOverrides`, deep copied |
| `noShadow` | `NoShadow` tag |
| `parent` | `Parent` link |
| `camera` | `CameraComponent` |
| `light` | `LightComponent` |
| `script` | `ScriptComponent` |
| `rigidBody` | `RigidBody` |
| `boxCollider` | `BoxCollider` |
| `sphereCollider` | `SphereCollider` |
| `capsuleCollider` | `CapsuleCollider` |
| `planeCollider` | `PlaneCollider` |
| `audioSource` | `AudioSourceComponent` |
| `hasAudioListener` | `AudioListenerComponent` tag |
| `uiDocument` | `UIDocumentComponent` |
| `animator` | `AnimatorComponent` |
| `extraReflected` | Every other component in `ComponentRegistry` |

## Subprocess

A child process whose standard output is read through a pipe. Standard error goes to the parent's console.

**Header:** `Editor/src/Subprocess.h`

| Method | Behaviour |
|---|---|
| `static Subprocess Spawn(const std::vector<std::string>& argv)` | Starts a program that sits in the working folder, such as `AssetCooker` |
| `static Subprocess SpawnProgram(const std::vector<std::string>& argv)` | Starts a program by path or through the system search, such as `cmake` or `dotnet` |
| `bool ok() const` | Whether it started |
| `const std::string& error() const` | Why it did not |
| `bool readChunk(std::string& out)` | Blocks, then appends. False at end of stream. Use a worker thread |
| `int wait()` | Blocks and returns the exit code |
| `void kill()` | Ends the child. Safe from another thread to unblock `readChunk` |
| `~Subprocess()` | Closes handles only. It does not stop the child |

The class can be moved but not copied.

```cpp
auto proc = editor::Subprocess::SpawnProgram({ "dotnet", "--version" });
std::string output;
if (proc.ok()) {
    while (proc.readChunk(output)) {}
    const int code = proc.wait();
}
```

## OsShell

Free functions in namespace `editor`.

**Header:** `Editor/src/OsShell.h`

| Function | Behaviour |
|---|---|
| `bool OpenInExternalEditor(const std::filesystem::path& path, int line = 1)` | Opens code files in the configured External Script Editor with workspace/solution context, or falls back to the OS default application |
| `bool OpenCSharpWorkspaceInExternalEditor(const std::filesystem::path& workspaceRoot, const std::filesystem::path& solutionPath)` | Opens the project's C# solution or workspace root in the configured external IDE |
| `bool RevealInFileExplorer(const std::filesystem::path& path)` | Selects the file on Windows and macOS. Opens its folder on Linux |
| `std::filesystem::path ResolveScriptSourcePath(const std::filesystem::path& path, const std::filesystem::path& sourceRoot)` | Maps a runtime script, class name, or `.csscript` to the editable `.cs` source file. Prefers the repo source tree in the demo workspace |
| `std::filesystem::path ResolveSiblingToolPath(const std::string& toolName, const std::filesystem::path& exeDir, const std::filesystem::path& fallbackDir)` | Resolves a sibling engine tool (such as `AssetCooker`) beside the executable first, then `fallbackDir` / cwd |
| `bool RelaunchCurrentExecutable(const std::vector<std::string>& args)` | Starts a detached instance of the current executable preserving `args` (Windows and Linux) |
| `const char* ExternalIdePresetName(ExternalIdePreset preset)` | Display label for an external IDE preset |
| `void SetExternalIdeConfig(const ExternalIdeConfig& cfg)` | Updates the process-wide External Script Editor preference |
| `ExternalIdeConfig GetExternalIdeConfig()` | Reads the current External Script Editor preference |
| `void SetIdeWorkspaceContext(const std::filesystem::path& workspaceRoot, const std::filesystem::path& solutionPath)` | Sets the active C# workspace and `.sln` context for script launches |
| `ExternalIdeCommand BuildExternalEditorCommand(const ExternalIdeConfig& config, const std::filesystem::path& workspaceRoot, const std::filesystem::path& solutionPath, const std::filesystem::path& filePath, int line = 1)` | Pure command builder for VS Code, Cursor, Visual Studio, Rider, Neovim, System Default, and Custom templates |

## ImGuiInputMap

An `InputMap` that reads keys and mouse buttons through ImGui, so input works while a panel is in a detached OS window. Install it with `Application::installInput`.

**Header:** `Editor/src/ImGuiInputMap.h`

| Override | Behaviour |
|---|---|
| `bool pollKey(GLFWwindow* window, int glfwKey) const` | Translates the GLFW key. Keys with no ImGui equivalent read as up |
| `bool pollMouseButton(GLFWwindow* window, int glfwButton) const` | Buttons 0 to 4 |

## EditorImGuiLayer

Owns the ImGui context, theme and platform back ends. Initialise it once, in one of two modes.

**Header:** `Editor/src/EditorImGuiLayer.h`

| Method | Behaviour |
|---|---|
| `void Init(GLFWwindow* window)` | OpenGL mode with detachable windows. Needs a current GL context |
| `bool InitVulkan(GLFWwindow* window, const MyCoreEngine::RHIVulkanNativeInfo& vkInfo)` | Vulkan mode, without detachable windows. False if a handle is missing or ImGui's Vulkan back end was not compiled in |
| `bool IsVulkan() const` | Which mode is active |
| `void BeginFrame()` | Starts the ImGui frame |
| `void EndFrame()` | Renders in GL mode. Does nothing in Vulkan mode |
| `void EndFrameVulkan(void* vkCommandBuffer)` | Records draw commands into an open render pass |
| `void Shutdown()` | Call before the Vulkan device is destroyed |
| `uint64_t RegisterVulkanTexture(void* vkImageView)` | Returns an id for `ImGui::Image`, or 0. The pool holds 128 |
| `void UnregisterVulkanTexture(uint64_t texId)` | Waits for the device to be idle first |
| `bool WantCaptureKeyboard() const` | ImGui wants the keyboard |
| `bool WantTextInput() const` | A text field is being edited |
| `bool WantCaptureMouse() const` | ImGui wants the mouse |

Both init functions copy the shipped default layout to `imgui.ini` when there is none.

## EditorTitleBar

Replaces the OS title bar with one the editor draws. Windows only. Elsewhere each call does nothing.

**Header:** `Editor/src/EditorTitleBar.h`

| Function | Behaviour |
|---|---|
| `bool Install(GLFWwindow* window)` | Call after `EditorImGuiLayer` is initialised, so its window hook sits on top |
| `void SetDragRegion(float x0, float y0, float x1, float y1)` | The area that moves the window |
| `void SetBarHeight(float px)` | Height of the bar |
| `void SetButtonsRegion(float x0, float y0, float x1, float y1)` | The area of the window buttons, which must stay clickable |

## AssetBrowserPanel

The Assets window. It returns what the user asked for and changes nothing itself, except for files it creates on request.

**Headers:** `Editor/src/panels/AssetBrowserPanel.h`

| Member | Behaviour |
|---|---|
| `AssetBrowserActions Draw(entt::registry& reg, entt::entity selected, MyCoreEngine::AssetIndex& index, bool playing, int loadingCount, bool validating, bool* pOpen)` | Draws the window and returns this frame's requests |
| `static constexpr const char* kAssetPayload` | Drag type for a model, `CSE_ASSET_MODEL`. The data is a path |
| `static constexpr const char* kScriptPayload` | Drag type for a script, `CSE_ASSET_SCRIPT` |
| `const std::string& selectedAsset() const` | Path of the clicked asset |
| `void clearAssetSelection()` | |
| `void SetSourceRoot(const std::filesystem::path& root)` | Where script sources are looked up |
| `void RefreshScriptTree()` | Re-reads the script folders on the next draw |

| `AssetBrowserActions` field | Request |
|---|---|
| `loadScene` | Open this scene |
| `setStartup` | Make this the startup scene |
| `spawnModel` | Add this model to the scene |
| `assignModel` | Put this model on the selected entity |
| `attachScript` | Put this script on the selected entity |
| `createCSharpScript` | Create a behaviour with this name |
| `assetClicked` | Show the asset in the Inspector |
| `validateRequested` | Run the asset validator |
| `rebuildCSharp` | Build the C# scripts |

## BuildSettingsPanel

The Build Settings window. It edits a `BuildSettings` in place and returns requests. The one exception is **Export Build**, which calls `ExportHardwarePackage` directly.

**Header:** `Editor/src/panels/BuildSettingsPanel.h`

| Method | Behaviour |
|---|---|
| `BuildSettingsActions Draw(MyCoreEngine::BuildSettings& settings, const BuildPanelInputs& in, bool* pOpen)` | Re-checks the disk when the window appears, not every frame |

| `BuildPanelInputs` field | Meaning |
|---|---|
| `load` | Result of loading `build.json` |
| `dirty` | Unsaved changes |
| `preflight` | Last preflight, or null |
| `preflightStale` | The settings changed since |
| `building` | A build is running |
| `progress` | Its progress |
| `report` | Last report, or null |
| `log` | Build output, or null |
| `currentScene` | For **Add Current** |
| `playing` | Disables exporting |
| `environmentProblem` | Why this editor cannot build, or empty |
| `focus` | Bring the window to the front |

| `BuildSettingsActions` field | Request |
|---|---|
| `settingsChanged` | Mark dirty |
| `saveRequested` | Save |
| `reloadRequested` | Load again from disk |
| `discardRequested` | Overwrite a malformed file. The user confirmed it |
| `preflightRequested` | Run preflight |
| `buildRequested` | Start a build |
| `cancelRequested` | Cancel it |
| `openScene` | Open this scene |

## ConsolePanel

**Header:** `Editor/src/panels/ConsolePanel.h`

| Member | Behaviour |
|---|---|
| `Actions Draw(entt::registry& reg, bool* pOpen)` | Shows `LogSystem` entries |
| `hasSelectEntity` | In `Actions`: the user clicked an entry with an entity |
| `selectEntity` | In `Actions`: that entity. Check it is still valid |

## InspectorPanel

**Header:** `Editor/src/panels/InspectorPanel.h`

| Method | Behaviour |
|---|---|
| `bool Draw(entt::registry& reg, entt::entity selected, UndoHistory& undo, MyCoreEngine::AssetManager* assets, MyCoreEngine::ScriptWorld* scripts, MyCoreEngine::AudioWorld* audio, bool* pOpen)` | True when the set of shadow casters changed. The caller must then rebuild shadows |
| `void DrawAsset(const void* indexNode, bool* pOpen)` | Asset view. `indexNode` must point to an `AssetIndex::Node` |
| `void SetUISurfaceSize(float w, float h)` | Game view size, used to explain UI scaling |

## MaterialEditorPanel

**Header:** `Editor/src/panels/MaterialEditorPanel.h`

| Method | Behaviour |
|---|---|
| `bool Draw(entt::registry& reg, entt::entity selected, bool* pOpen)` | True when a material was applied. Applying is not recorded for undo |
| `void LoadFromPath(const std::string& path)` | Loads a `.mat` file |
| `void LoadFromMaterial(const MyCoreEngine::Material& mat, const std::string& label)` | Copies a live material into the editor |

## ProfilerPanel

**Header:** `Editor/src/panels/ProfilerPanel.h`

| Method | Behaviour |
|---|---|
| `void PushSample(const FrameSample& sample)` | Call once per frame, also while hidden |
| `void Draw(const MyCoreEngine::IRHIBackend* rhi, const MyCoreEngine::RenderGraph* graph, bool* pOpen, bool* pVsync)` | Every pointer may be null. The pass table needs `graph` |

| `FrameSample` field | Meaning |
|---|---|
| `totalMs` | Whole frame |
| `sceneRenderMs` | Scene submission, or GPU time for ray tracing |
| `uiMs` | Editor UI |
| `swapMs` | Present and wait |
| `stats` | Counters from the renderer |
| `isVulkanRt` | Switches the labels and enables the fields below |
| `rtDispatches` | Compute dispatches |
| `rtInstances` | Instances in the scene structure |
| `rtBindlessMaps` | Textures bound |
| `rtSkinnedBlas` | Skinned entities |
| `rtWidth` | Trace width |
| `rtHeight` | Trace height |

## SceneHierarchyPanel

**Header:** `Editor/src/panels/SceneHierarchyPanel.h`

| Method | Behaviour |
|---|---|
| `bool Draw(entt::registry& reg, entt::entity& selected, UndoHistory& undo, bool* pOpen, bool* outCasterSetChanged)` | Can change `selected`. Sets `outCasterSetChanged` when a delete means shadows must be rebuilt |

## Hub model

The data and logic of the Hub, in namespace `hub`. It has no UI and links neither ImGui nor the engine. For behaviour, read [Hub launcher](Hub-Launcher.md).

**Header:** `Launcher/src/HubModel.h`

| `HubModel` method | Behaviour |
|---|---|
| `static std::filesystem::path DefaultConfigPath()` | Where `hub.json` lives for this user |
| `static std::filesystem::path DefaultProjectsDirectory()` | Suggested parent for new projects |
| `static std::string CurrentTimestampIso()` | Text for `lastOpenedIso` |
| `bool Load(const std::filesystem::path& configPath)` | True for a missing file. False on a parse error, setting `lastLoadStatus()` to `Malformed` with the lists unchanged |
| `bool Save(const std::filesystem::path& configPath) const` | Refuses and returns false when `safeToSave()` is false (malformed `hub.json`) or the file cannot be written |
| `HubLoadStatus lastLoadStatus() const` | Result of the last `Load()` (`Ok`, `Missing`, or `Malformed`) |
| `bool safeToSave() const` | False when the last `Load()` encountered a malformed `hub.json` |
| `const std::string& lastLoadError() const` | Parse error text from the last failed `Load()`, or empty |
| `int DiscoverLocalInstalls(const std::filesystem::path& launcherExeDir, const std::filesystem::path& repoRootHint, const std::filesystem::path& managedInstallsRoot)` | Scans known folders plus optional Hub-managed installs root. Returns the total number of installs, not only new ones |
| `bool AddCustomInstall(const std::filesystem::path& dirOrExe, std::string& outError)` | Needs an editor executable in the folder |
| `bool AddManagedInstall(const std::filesystem::path& binDir, std::string& outInstallId, std::string& outError)` | Registers a Hub-managed Engine install (`managedByHub = true`) and returns its id |
| `bool RemoveInstall(const std::string& id)` | Picks a new default if needed |
| `bool SetDefaultInstall(const std::string& id)` | False for an unknown id |
| `const EngineInstall* FindInstall(const std::string& id) const` | Null when absent. The pointer is invalid after any change to the list |
| `const EngineInstall* DefaultInstall() const` | The marked one, else the first, else null |
| `bool AddExistingProject(const std::filesystem::path& projectDir, std::string& outError)` | Accepts any folder. A known folder is refreshed, not added twice |
| `bool RemoveProject(std::size_t index)` | Removes the list entry only |
| `bool SetProjectInstall(std::size_t projectIndex, const std::string& installId, std::string& outError)` | Assigns an Engine install (or empty for default) and refreshes `CatSplat.SDK.props` for C# projects |
| `bool CreateProjectFromTemplate(const std::filesystem::path& parentDir, const std::string& projectName, ProjectTemplate tmpl, const std::string& renderBackend, const std::string& scriptBackend, const std::string& installId, std::string& outError)` | Creates the files and puts the project at index 0. Empty back ends mean the template's defaults |
| `bool SyncProjectSettingsToDisk(std::size_t projectIndex, std::string& outError)` | Writes renderer and script choices into `project.json` and keeps its other keys |
| `void RefreshProjectStatus()` | Re-reads each project from disk |
| `std::size_t MarkProjectOpened(std::size_t projectIndex)` | Moves it to index 0 and returns 0 |
| `bool BuildLaunchCommand(std::size_t projectIndex, bool launchPlayer, LaunchCommand& outCmd, std::string& outError) const` | Builds the command and starts nothing |
| `ExportSummary ExportProjectPackage(std::size_t projectIndex, ExportTargetPreset preset, const std::filesystem::path& outputDir, const std::filesystem::path& customTemplateDir) const` | Synchronous copy. An empty template folder means the project's install |
| `installs()` | The install list |
| `projects()` | The project list |
| `const std::string& updateSourceUrl() const`, `void setUpdateSourceUrl(std::string url)` | Persisted custom release catalog URL or local release folder (empty = GitHub Releases) |
| `bool includePrereleases() const`, `void setIncludePrereleases(bool on)` | Whether prerelease builds are shown in Hub updates |

```cpp
hub::HubModel model;
model.Load(hub::HubModel::DefaultConfigPath());
model.DiscoverLocalInstalls(hub::CurrentExecutableDirectory());

std::string error;
if (model.CreateProjectFromTemplate(hub::HubModel::DefaultProjectsDirectory(), "MyGame",
                                    hub::ProjectTemplate::Blank, "", "", "", error)) {
    hub::LaunchCommand cmd;
    if (model.BuildLaunchCommand(0, /*launchPlayer=*/false, cmd, error))
        hub::LaunchDetachedProcess(cmd, error);
}
```

### Hub data types

**Header:** `Launcher/src/HubModel.h`

| `ProjectTemplate` value | Id |
|---|---|
| `Vulkan3DPBR` | `vulkan-3d-pbr` |
| `Fighting2D` | `fighting-2d` |
| `Blank` | `blank` |

| Template function | Returns |
|---|---|
| `const char* TemplateId(ProjectTemplate tmpl)` | The id above |
| `const char* TemplateDisplayName(ProjectTemplate tmpl)` | Card title |
| `const char* TemplateDescription(ProjectTemplate tmpl)` | Card text |
| `const char* TemplateDefaultRenderer(ProjectTemplate tmpl)` | `Vulkan`, or `OpenGL` for the fighting template |
| `const char* TemplateDefaultScripts(ProjectTemplate tmpl)` | `CSharp` |

| `EngineInstall` field | Default | Meaning |
|---|---|---|
| `id` | empty | Stable key made from `engine_manifest.json` or the preset and configuration |
| `name` | empty | Label |
| `version` | `"2.0"` | Version from `engine_manifest.json` when present, else local build label |
| `channel` | `"local"` | Release channel (`"local"`, `"stable"`, `"prerelease"`) |
| `binDir` | empty | Folder |
| `editorExe` | empty | Path |
| `playerExe` | empty | Path, or empty when no player was built |
| `hasVulkan` | false | Guess from files |
| `hasCSharp` | false | True when `<binDir>/Scripting/CatSplat.SDK.dll` + `CatSplat.Generators.dll` (or legacy SDK files) are present |
| `hasStagedAssets` | false | `Exported/` is present |
| `isDefault` | false | |
| `autoDetected` | false | Found by a scan |
| `managedByHub` | false | Installed and managed by Cat Splat Hub |

| `HubProject` field | Default | Meaning |
|---|---|---|
| `name` | empty | Label |
| `path` | empty | Folder |
| `templateName` | `"Existing Project"` | Label |
| `renderBackend` | `"Vulkan"` | Copy of `project.json` |
| `scriptBackend` | `"CSharp"` | Copy of `project.json` |
| `enableRayTracing` | true | Copy of `project.json` |
| `installId` | empty | Empty means the default install |
| `lastOpenedIso` | empty | |
| `missingOnDisk` | false | Not saved |

| `LaunchCommand` field | Meaning |
|---|---|
| `executable` | Program |
| `args` | Arguments, without the program |
| `workingDir` | Working folder |

| `ExportTargetPreset` value | Id |
|---|---|
| `WindowsX64Vulkan` | `win-x64-vulkan` |
| `WindowsX64OpenGL` | `win-x64-opengl` |
| `LinuxSteamDeckVulkan` | `linux-x64-steamdeck` |
| `WebWasmWebGPU` | `web-wasm32-webgpu` |

| Preset function | Returns |
|---|---|
| `const char* ExportPresetId(ExportTargetPreset preset)` | The id above |
| `const char* ExportPresetDisplayName(ExportTargetPreset preset)` | Label |

| `ExportSummary` field | Meaning |
|---|---|
| `ok` | The copy finished. Not a promise that the player starts |
| `outputDir` | Destination |
| `manifestPath` | `hardware_manifest.json` |
| `runtimeFiles` | Files from the template |
| `assetFiles` | Files from the project |
| `strippedFiles` | Files skipped |
| `totalBytes` | Bytes copied |
| `error` | Reason for failure |

## Hub updater and release catalog

Pure, UI-free release catalog, SemVer, SHA-256, managed-install, sample-import, and .NET SDK detection helpers in namespace `hub`. Zero new third-party dependencies ([ADR-027](../adr/ADR-027-standalone-hub-engine-distribution.md)).

**Header:** `Launcher/src/HubUpdater.h`

| Function | Behaviour |
|---|---|
| `SemVer ParseSemVer(const std::string& raw)` | Parses SemVer 2.0.0 strings (`2.1.0`, `v2.1.0-beta.2+meta`) |
| `int CompareSemVer(const SemVer& a, const SemVer& b)` | Precedence comparison (`< 0`, `0`, `> 0`); stable outranks prerelease |
| `bool IsNewerVersion(const std::string& current, const std::string& candidate)` | True iff both parse as SemVer and `candidate > current` |
| `std::string Sha256Hex(const void* data, std::size_t size)` | Self-contained FIPS 180-4 SHA-256 returning lowercase 64-char hex |
| `std::string Sha256Hex(const std::string& text)` | String overload of `Sha256Hex` |
| `bool Sha256FileHex(const std::filesystem::path& filePath, std::string& outHex, std::string& outError)` | Streams a file through SHA-256 |
| `const char* CurrentPlatformId()` | `"win-x64"` on Windows, `"linux-x64"` on Linux |
| `const char* DefaultGitHubReleasesApiUrl()` | Official GitHub Releases API endpoint for `hisham-CSS/GameEngineFramework` |
| `bool ParseReleaseManifestJson(const std::string& jsonText, ReleaseInfo& outRelease, std::string& outError)` | Parses `release_manifest.json` emitted by `scripts/package_dist.py` |
| `bool ParseGitHubReleasesJson(const std::string& jsonText, ReleaseCatalog& outCatalog, std::string& outError)` | Parses GitHub Releases API JSON or falls back to `release_manifest.json` |
| `std::map<std::string, std::string> ParseSha256SumsText(const std::string& sumsText)` | Parses `<hex>  <filename>` checksum lines |
| `void ApplySha256Sums(ReleaseInfo& release, const std::string& sumsText)` | Populates `ReleaseAsset::sha256` from `SHA256SUMS.txt` |
| `bool LoadLocalReleaseDirectory(const std::filesystem::path& dir, ReleaseCatalog& outCatalog, std::string& outError)` | Loads a local folder containing `release_manifest.json` and resolves local archive paths |
| `const ReleaseAsset* FindReleaseAsset(const ReleaseInfo& release, ReleaseAssetKind kind, const std::string& platform, const std::string& sampleId)` | Selects the matching `Engine`, `Hub`, or `Sample` asset |
| `std::filesystem::path DefaultManagedInstallsDirectory()` | `%LOCALAPPDATA%/CatSplatHub/Installs` on Windows; `$XDG_DATA_HOME/CatSplatHub/installs` on Linux |
| `std::filesystem::path DefaultSampleCacheDirectory()` | Persistent sample archive cache (`%LOCALAPPDATA%/CatSplatHub/Samples` on Windows; `$XDG_DATA_HOME/CatSplatHub/samples` on Linux) |
| `std::filesystem::path SampleCacheArchivePath(const std::filesystem::path& sampleCacheDir, const std::string& filename)` | Sanitized archive path inside `sampleCacheDir` |
| `bool FindCachedSampleArchive(const std::filesystem::path& sampleCacheDir, const std::string& filename, const std::string& expectedSha256, std::filesystem::path& outArchivePath)` | Returns true on a SHA-256-verified cache hit so downloaded sample templates are reused without re-downloading |
| `bool StoreSampleArchiveInCache(const std::filesystem::path& sourceArchivePath, const std::filesystem::path& sampleCacheDir, const std::string& filename, std::filesystem::path& outCachedPath, std::string& outError)` | Atomically saves a verified sample archive into the local cache for offline/instant reuse |
| `std::vector<CachedSampleInfo> ListCachedSamples(const std::filesystem::path& sampleCacheDir)` | Lists all cached sample `.zip` archives on disk (newest SemVer first) |
| `bool InstallStagedEngineDirectory(const std::filesystem::path& stagedDir, const std::filesystem::path& managedInstallsRoot, const std::string& version, HubModel& model, std::string& outInstallId, std::string& outError)` | Installs an extracted Engine folder into `<managedInstallsRoot>/<version>` and registers `managedByHub = true` |
| `bool UninstallManagedInstall(HubModel& model, const std::string& installId, std::string& outError)` | Deletes a Hub-managed install from disk and unregisters it; refuses non-managed local builds |
| `bool ImportSampleProjectDirectory(const std::filesystem::path& stagedSampleDir, const std::filesystem::path& parentProjectsDir, const std::string& projectName, const std::string& installId, HubModel& model, std::string& outError, const std::string& renderBackend)` | Copies an extracted sample project, applies optional `"Vulkan"`/`"OpenGL"` renderer choice, registers it, and generates C# IDE / Roslyn files |
| `DotnetSdkStatus ParseDotnetListSdks(const std::string& outputText)` | Parses `dotnet --list-sdks` stdout and sets `hasNet10` when SDK >= 10.0 is present |
| `std::filesystem::path ResolveHubSelfUpdateCleanupDir(const std::filesystem::path& stagedHubDir)` | Returns the parent `CatSplatHub_selfupdate_*` staging folder when `stagedHubDir` is its `extracted` child, otherwise `stagedHubDir` |
| `std::string BuildWindowsSelfUpdateScript(const HubSelfUpdatePlan& plan)` | Generates the strict-CRLF Windows self-update batch script (CSV PID wait, bounded `xcopy` retry loop, relaunch, cleanup, and self-delete) |
| `std::string BuildPosixSelfUpdateScript(const HubSelfUpdatePlan& plan)` | Generates the strict-LF POSIX `/bin/sh` self-update script with single-quote path escaping |

| Type | Fields |
|---|---|
| `SemVer` | `major`, `minor`, `patch`, `prerelease`, `valid` |
| `ReleaseAssetKind` | `Unknown`, `Engine`, `Hub`, `Sample` |
| `ReleaseAsset` | `kind`, `platform`, `sampleId`, `displayName`, `filename`, `url`, `sha256`, `sizeBytes` |
| `ReleaseInfo` | `version`, `tag`, `channel`, `commit`, `publishedAt`, `prerelease`, `sha256SumsUrl`, `assets` |
| `ReleaseCatalog` | `releases` |
| `CachedSampleInfo` | `id`, `name`, `version`, `filename`, `archivePath`, `sha256`, `sizeBytes` |
| `DotnetSdkStatus` | `found`, `hasNet10`, `highestVersion`, `rawOutput` |
| `HubSelfUpdatePlan` | `waitPid`, `payloadDir`, `targetHubDir`, `relaunchExePath`, `cleanupDir`, `logFilePath` |

## Hub OS functions

**Header:** `Launcher/src/LauncherOs.h`

| Function | Behaviour |
|---|---|
| `std::filesystem::path CurrentExecutableDirectory()` | Falls back to the working folder |
| `std::filesystem::path CurrentExecutablePath()` | Full path to the running `Launcher` executable |
| `bool BrowseForFolder(const std::string& title, std::filesystem::path& outDir)` | Modal and blocking. Always false outside Windows |
| `bool BrowseForArchiveFile(const std::string& title, std::filesystem::path& outFile)` | File picker for `.zip`/`.tar.gz` sample archives (Windows; false elsewhere) |
| `bool LaunchDetachedProcess(const LaunchCommand& cmd, std::string& outError)` | True means the process was created. On Linux it is also true when the program then fails to start |
| `bool RevealInExplorer(const std::filesystem::path& path)` | False if the path does not exist |
| `bool OpenUrlInBrowser(const std::string& url)` | Opens an HTTPS URL in the user's default browser |
| `bool HttpGetText(const std::string& url, std::string& outBody, std::string& outError)` | Fetches text via WinHTTP (Windows), `curl` (Linux), or local file path |
| `bool DownloadFile(const std::string& url, const std::filesystem::path& dstPath, const DownloadProgressCallback& onProgress, std::string& outError)` | Streams an archive to disk with progress callbacks (`DownloadProgressCallback`) |
| `bool ExtractArchive(const std::string& archivePath, const std::filesystem::path& destDir, std::string& outError)` | Extracts `.zip` or `.tar.gz` using inbox `tar` (Windows) or `tar`/`unzip`/`python3` (Linux) |
| `DotnetSdkStatus DetectDotnetSdk()` | Runs `dotnet --list-sdks` without flashing a console |
| `bool LaunchHubSelfUpdatePlan(const HubSelfUpdatePlan& plan, std::string& outError)` | Writes and launches a detached OS self-update script for `plan` (using `CREATE_NO_WINDOW \| CREATE_NEW_PROCESS_GROUP` on Windows) |
| `bool LaunchHubSelfUpdateAndExit(const std::filesystem::path& stagedHubDir, const std::filesystem::path& currentHubDir, const std::filesystem::path& currentExePath, std::string& outError)` | Resolves the staged payload and invokes `LaunchHubSelfUpdatePlan` for the current Hub PID |

## Related pages

- [Editor](Editor.md)
- [Hub launcher](Hub-Launcher.md)
- [Build API](API-Build.md)
- [Fighter Studio](Fighter-Studio.md)
