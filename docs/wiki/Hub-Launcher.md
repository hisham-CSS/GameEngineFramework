# Hub launcher

Verified: 2026-12-21 @ 5a3a55d

Cat Splat Hub is a small desktop program that keeps a list of engine builds and a list of projects. It creates projects from templates, starts the editor or the player on them, and copies out standalone packages. Its executable is `Launcher`.

![The Hub with no projects yet](images/hub.jpg)

## The whole picture

The Hub does not link the engine. It finds a built editor on disk, writes plain JSON, and starts processes. This keeps it small, but it also means it repeats some engine logic.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    UI["LauncherMain.cpp<br/>ImGui on OpenGL 3.3"] --> Model["HubModel<br/>no UI, no OS calls"]
    UI --> Os["LauncherOs<br/>dialogs and processes"]
    Model --> Reg["hub.json<br/>installs and projects"]
    Model --> Proj["Project folder<br/>Exported/project.json"]
    Model -->|"reads"| Inst["Engine install<br/>folder with Editor.exe"]
    Os -->|"starts"| Ed["Editor or Player"]
    Ed -->|"--project"| Proj
```

## Where the code is

| File | Role |
|---|---|
| `Launcher/src/HubModel.h`, `Launcher/src/HubModel.cpp` | Installs, projects, templates, launch commands, export, Engine install assignment |
| `Launcher/src/HubUpdater.h`, `Launcher/src/HubUpdater.cpp` | SemVer, FIPS 180-4 SHA-256, GitHub Releases / `release_manifest.json` parser, managed installs, sample import, `.NET 10 SDK` check |
| `Launcher/src/LauncherMain.cpp` | The window, tabs, modals, async download progress bar, Hub update banner |
| `Launcher/src/LauncherOs.h`, `Launcher/src/LauncherOs.cpp` | Dialogs, detached processes, WinHTTP/`curl` transport, `tar` extraction, detached Hub self-updater |
| `Launcher/CMakeLists.txt` | `LauncherModel` static library and the `Launcher` executable |
| `tests/test_hub_launcher.cpp`, `tests/test_hub_updater.cpp` | Tests for the model, working-directory resolution, catalog/SHA-256, managed installs, sample import, SDK refresh, and OS self-update swap |

## Installs and In-Hub Updates

An install is any folder that contains the editor executable. Cat Splat Hub supports both **Hub-managed prebuilt installs** downloaded from GitHub Releases (or a local release folder / custom manifest URL) and **local developer builds** ([ADR-027](../adr/ADR-027-standalone-hub-engine-distribution.md)):

At startup, and on **Rescan Local Builds**, the Hub looks in these places:

1. Its own folder, and the `RelWithDebInfo`, `Release` and `Debug` folders beside it.
2. Its managed installs directory (`%LOCALAPPDATA%/CatSplatHub/Installs` on Windows; `$XDG_DATA_HOME/CatSplatHub/installs` on Linux), marking discovered versions as `Hub-Managed`.
3. `out/build/<preset>/build/bin/<Config>` and `build/bin/<Config>` under the source tree when built in non-redistributable developer mode.

From the **Installs** tab:

- **Check Releases** queries GitHub Releases for `hisham-CSS/GameEngineFramework` (or any custom manifest URL / local directory produced by `scripts/package_dist.py`), verifies downloaded archives against `SHA256SUMS.txt` / `release_manifest.json`, extracts with OS-native tools, and installs into the managed installs directory.
- **Uninstall** removes a `Hub-Managed` Engine version from disk and the registry; local developer builds only offer **Remove** so source build trees are never deleted by mistake.
- When a newer Cat Splat Hub release is found, a top banner offers **Update Hub & Restart**, which verifies the Hub archive's SHA-256 and launches a detached PID-waiting swap-and-relaunch script (retrying brief file locks, cleaning up the staging archive folder, and logging failures to `%TEMP%/CatSplatHub_update.log`).
- The sidebar checks `dotnet --list-sdks` at startup and displays a **.NET 10 SDK** status pill with a quick download link when missing.

From the **Projects** tab:

- **Import Sample** downloads a standalone sample archive (such as `CatSplatSample-Platformer-<ver>.zip`) once, caches it under `%LOCALAPPDATA%/CatSplatHub/Samples` (`$XDG_DATA_HOME/CatSplatHub/samples` on Linux) so future projects reuse the verified local copy offline without re-downloading, lets you choose **Vulkan** or **OpenGL** as its renderer (and switch renderers at any time afterward), registers it in Hub, and generates `.sln`, `GameScripts.csproj`, and `CatSplat.SDK.props` automatically against the chosen Engine install.
- Switching a project's **Install** dropdown calls `HubModel::SetProjectInstall`, which refreshes `CatSplat.SDK.props` immediately so Roslyn LSP IntelliSense and `dotnet build` follow the newly selected Engine version.

A folder is described by what files it holds:

| Field | How it is decided |
|---|---|
| Player | `Player` if present, else `PlayerDebug` |
| Vulkan | the Slang library or `Exported/Shaders/rt_scene_v2.slang` is present |
| C# | `<install>/Scripting/CatSplat.SDK.dll` + `<install>/Scripting/CatSplat.Generators.dll`, or legacy SDK files / `Exported/Scripts` |

These are hints for the badges in the UI. They do not prove that Vulkan or .NET works on the machine.

The default install is the one you marked. If none is marked, it is the Hub's own folder when that is an install, then the first `RelWithDebInfo`, then the first `Release`, then the first entry.

## The registry file

The lists live in one JSON file:

| System | Path |
|---|---|
| Windows | `%APPDATA%/CatSplatHub/hub.json` |
| Linux | `$XDG_CONFIG_HOME/CatSplatHub/hub.json`, or the same under `~/.config` |

```mermaid
erDiagram
    HUB_JSON ||--o{ INSTALL : installs
    HUB_JSON ||--o{ PROJECT : projects
    INSTALL |o--o{ PROJECT : "installId"
    INSTALL {
        string id
        string name
        string binDir
        string editorExe
        string playerExe
        bool isDefault
        bool autoDetected
    }
    PROJECT {
        string name
        string path
        string templateName
        string renderBackend
        string scriptBackend
        bool enableRayTracing
        string installId
        string lastOpenedIso
    }
```

`Exported/project.json` inside the project is the truth for the renderer and script settings. The registry keeps a copy, and `RefreshProjectStatus` overwrites that copy from disk. Changing a combo box in the Hub writes the project file at once.

A project with an empty or unknown `installId` uses the default install. Removing a project from the list never deletes files.

## Creating a project

| Template | Id | Renderer | Scripts | Scene |
|---|---|---|---|---|
| 3D Vulkan PBR + Ray Tracing | `vulkan-3d-pbr` | Vulkan | CSharp | Clean blank starter scene (Ground plane, Main Camera, PBR/IBL lighting) |
| 2D / Fighting Game | `fighting-2d` | OpenGL | CSharp | Side-view camera and two fighter anchors |
| Blank Project | `blank` | Vulkan | CSharp | Clean blank starter scene (Ground plane and Main Camera; works on Vulkan or OpenGL) |

The renderer and script choices are defaults. The dialog lets you change both.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Create Project"] --> B{"valid name and<br/>empty target folder?"}
    B -->|"no"| X["show the error"]
    B -->|"yes"| C["Make Exported/ and<br/>its folders"]
    C --> D["Copy shaders,<br/>fonts, UI, env,<br/>layouts and basic models<br/>from the install"]
    D --> E["Write project.json"]
    E --> F["Write or copy scene.json"]
    F --> G{"scripts are CSharp?"}
    G -->|"yes"| H["StarterBehaviour.cs +<br/>C# IDE workspace files"]
    G -->|"no"| I["Register the project"]
    H --> I
    I --> J["Optionally open the editor"]
```

The result on disk:

```
MyGame/
  MyGame.sln                only for C#, and only if the SDK was found
  GameScripts.csproj        imports CatSplat.SDK.props; user packages survive re-sync
  CatSplat.SDK.props        auto-refreshed SDK and Roslyn analyzer paths
  .editorconfig             seeded when missing
  .vscode/                  settings.json and extensions.json (seeded when missing)
  Exported/
    project.json
    scene.json
    Shaders/ Fonts/ Icon/ Layouts/ Env/ UI/ Model/ Materials/ Scripts/
```

Things to know:

- **Shaders are copied, not shared.** A project keeps the shaders of the install it was created from. After you rebuild the engine with changed shaders, an old project still has the old ones.
- `CatSplat.SDK.props` holds the engine install's SDK and Roslyn generator paths (generated through `Engine/src/script/CSharpIdeTemplates.h`, shared with `CSharpProject`). Moving or upgrading the engine tree auto-heals the paths the next time you open the project in the Editor or press **Regenerate C# Project Files**, without overwriting `GameScripts.csproj`.
- The fighting template is only a scene. It does not contain the deterministic fighter from `Games/UntitledFighter/`.

## Launching

```mermaid
sequenceDiagram
    participant H as Hub
    participant M as HubModel
    participant P as Editor or Player
    H->>M: BuildLaunchCommand(index, launchPlayer)
    M-->>H: exe, --project path, --vulkan or --opengl, cwd
    H->>P: LaunchDetachedProcess
    H->>M: MarkProjectOpened, then save hub.json
    P->>P: --project sets the working directory
    P->>P: every Exported/ path is now the project's
```

The Hub starts the process and forgets it. It does not know when the editor closes or whether it failed. On Windows the process is started with its own console, so the editor and `PlayerDebug` open a console window.

The sidebar also starts the editor on the install's own `Exported/`, either on its startup scene or on `Exported/vulkan_showcase.json`.

## Exporting

**Export** on a project card calls `HubModel::ExportProjectPackage`. It copies a runtime folder and the project's `Exported/` into an output folder, rewrites `project.json`, and writes `Play.bat` or `play.sh` and `hardware_manifest.json`. The default output is `Builds/<preset id>` inside the project.

This is a second implementation of what `ExportHardwarePackage` does in the engine. They differ:

| | Hub | Editor |
|---|---|---|
| Scenes | all | only the build list, when it is not empty |
| `game.pak` | never | optional |
| Script backend | the project's | forced by the target profile |
| `scriptWasmPath` | no | yes |

See [Build and export](Build-and-Export.md) for what each target really produces.

## Limits and gotchas

- **A standalone Hub project boots cleanly in Player even when the engine build links a title.** `ProjectSettings::ResolveBootScenePath` honours `startupSceneFromBuild` and checks whether a linked title's front-end scene exists on disk before falling back to `project.json`'s `startupScene`.
- **A damaged `hub.json` is preserved, never overwritten.** `HubModel::Load` marks `HubLoadStatus::Malformed` and `Save()` refuses until the file is fixed, while the Hub surfaces the parse error in its status bar.
- **Exports strip `Scripting/` and unlicensed assets (`Player/unshipped_assets.txt`)** and automatically bundle fallback `Shaders/` and `Fonts/` from the engine install so minimal standalone projects ship self-contained.
- **The folder picker exists only on Windows.** Elsewhere `BrowseForFolder` returns false, and you type the path in a dialog.
- **Exports are not cleaned first.** Files from an earlier export stay in the output folder.
- The Hub has no lock on `hub.json`. Two Hub windows overwrite each other's changes.

## Changing this system

- Put logic in `HubModel`, not in `LauncherMain.cpp`. The model has no UI and is what the tests cover.
- A new template needs an enum value, five `Template...` functions, a scene in `buildTemplateSceneJson`, and a card in both template lists in `LauncherMain.cpp`.
- If you change `ProjectSettings` in the engine, update the JSON the Hub writes in `CreateProjectFromTemplate`, `SyncProjectSettingsToDisk` and `ExportProjectPackage`. Nothing checks that they agree.
- If you change export rules, change `ExportHardwarePackage` too, or the two exporters drift further apart.
- `tests/test_hub_launcher.cpp` covers discovery, all three templates, export, and how `--project` is resolved. Its packages are made of stand-in files, so it does not prove that a bundle starts.

## Related pages

- [Editor extension API](API-Editor.md#hub-model) for `HubModel`
- [Build and export](Build-and-Export.md)
- [C# scripting](CSharp-Scripting.md)
- [Editor](Editor.md)
