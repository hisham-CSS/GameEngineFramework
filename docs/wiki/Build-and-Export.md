# Build and export

Verified: 2026-12-21 @ 5a3a55d

This page covers two things: how the shipped player starts, and how a bundle containing it is made. There are three ways to make one, and they do not give the same result. Read [which one to use](#three-ways-to-make-a-bundle) and the [target table](#which-targets-run) before you ship.

For the scene file format and the staging rules, see [Scenes and shipping](../manual/scenes-and-shipping.md).

## The whole picture

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    Src["Editor/src/Exported and<br/>Games/UntitledFighter/Assets"] -->|"runtime_assets target"| Bin["Build folder<br/>build/bin/Config"]
    Bin --> Ed["Editor"]
    Ed -->|"Build (CMake)"| BP["BuildPipeline<br/>compile, install, check"]
    Ed -->|"Export Build"| HP["ExportHardwarePackage<br/>copy prebuilt player"]
    Hub["Hub"] -->|"Export"| HE["ExportProjectPackage<br/>copy prebuilt player"]
    BP --> B1["Bundle"]
    HP --> B1
    HE --> B1
    B1 --> P["Player reads<br/>Exported/project.json"]
```

## Where the code is

| File | Role |
|---|---|
| `Player/src/PlayerMain.cpp` | The player: picks a renderer and a scene, then runs |
| `Player/CMakeLists.txt` | Player targets and the install rules that assemble a bundle |
| `Player/unshipped_assets.txt` | Files the install rules must leave out |
| `Engine/src/core/BuildSettings.h` | `Exported/build.json`: scene list, output folder, profile |
| `Engine/src/core/BuildPipeline.h` | Preflight, compile, assemble and validate |
| `Engine/src/core/HardwareProfile.h` | Target profiles and the copy-based exporter |
| `Engine/src/core/ProjectSettings.h` | `Exported/project.json` |
| `Editor/src/panels/BuildSettingsPanel.h` | The Build Settings window |
| `Launcher/src/HubModel.h` | The Hub's own exporter |
| `cmake/stage_runtime_assets.cmake` | Copies source assets beside the executables |
| `cmake/stage_csharp_sdk.cmake` | Stages `CatSplat.SDK.*` and `CatSplat.Generators.dll` under `Scripting/` |
| `scripts/package_dist.py` | Packages redistributable Hub, Engine, Platformer sample, and manifests ([ADR-027](../adr/ADR-027-standalone-hub-engine-distribution.md)) |
| `.github/workflows/release.yml` | Automated Windows + Linux x64 GitHub Release workflow |

## How the player starts

Two targets build from one source file:

| Target | Output | Console | Built for |
|---|---|---|---|
| `PlayerDebug` | `PlayerDebug` | yes | Debug and Development bundles |
| `PlayerShipping` | `Player` | no, errors open a message box on Windows | Shipping bundles |

### Command line

| Argument | Effect |
|---|---|
| `--project <dir>` or `--project=<dir>` | Sets the working directory, so every `Exported/` path resolves there |
| `--vulkan`, `--opengl` | Choose the renderer, ahead of `project.json` |
| `<scene.json>` | The first argument without `--` is the scene to open |
| any other `--key value` | Skipped as a pair and left for a title to read |

Without `--project`, the working directory stays where it is if it contains `Exported/`. Otherwise it becomes the executable's folder, if that has one.

### Which renderer

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A{"--vulkan or --opengl?"} -->|"yes"| W["Use that"]
    A -->|"no"| B{"renderBackend is Vulkan?"}
    B -->|"no"| GL["OpenGL"]
    B -->|"yes"| C{"title front end linked?"}
    C -->|"no"| V["Vulkan wanted"]
    C -->|"yes"| D{"startupSceneFromBuild<br/>is true?"}
    D -->|"yes"| V
    D -->|"no"| GL
    W -->|"Vulkan"| V
    W -->|"OpenGL"| GL
    V --> E{"backend registered<br/>and Slang available?"}
    E -->|"no"| GL
    E -->|"yes"| N["Native Vulkan"]
    N --> F{"device and<br/>swapchain<br/>created?"}
    F -->|"no"| X["Error and exit"]
```

Any other `renderBackend` value, such as `WebGPU`, gives OpenGL.

### Which scene

`ProjectSettings::ResolveBootScenePath` (tested in `tests/test_standalone_distribution.cpp`) decides the boot scene in this order:

1. An explicit scene path on the command line.
2. `startupScene` from `Exported/project.json` when `startupSceneFromBuild` is `true`.
3. The linked title's front-end scene (`TitleFrontEndScene()`), **only if** a title is linked (`-DCSE_TITLE=UntitledFighter`) and that scene file exists on disk.
4. `startupScene` from `Exported/project.json`, falling back to `Exported/scene.json`.

A redistributable title-free engine (`-DCSE_TITLE=NONE`) links no title front end, so standalone projects always boot directly into `startupScene`. If the chosen scene does not load, the player reports it and exits.

## Three ways to make a bundle

| | Build (CMake) | Export Build | Hub Export |
|---|---|---|---|
| Where | Build Settings, under **Advanced: Rebuild C++ Player from Source (CMake)** | Build Settings, **Target & Export** | A project card in the [Hub](Hub-Launcher.md) |
| Code | `BuildJob` | `ExportHardwarePackage` | `HubModel::ExportProjectPackage` |
| Compiles C++ | yes | no | no |
| Needs the source tree | yes | no | no |
| Scene list applied | yes | yes | no, all scenes |
| Honours `unshipped_assets.txt` | yes | yes | yes |
| Checks the result | yes | no | no |
| Cleans the output folder | yes, if it owns it | no | no |
| Runs in the background | yes | no, the editor waits | no, the Hub waits |

Use **Build** to ship a game from this repository. Use **Export** for a project folder that has no C++ of its own.

None of them cooks assets. The bundle carries the same model and texture files the editor uses. Cooking is a separate command, described in [Asset pipeline](Asset-Pipeline.md).

## Build settings

`Exported/build.json` holds what a build contains. Scene order matters: index 0 is the startup scene written to the bundle.

```json
{
  "version": 1,
  "scenes": ["Exported/UntitledFighter/menu.json", "Exported/scene.json"],
  "outputDirectory": "Builds",
  "profile": "Shipping"
}
```

| Profile | CMake configuration | Target |
|---|---|---|
| Debug | `Debug` | `PlayerDebug` |
| Development | `RelWithDebInfo` | `PlayerDebug` |
| Shipping | `Release` | `PlayerShipping` |

Loading is all or nothing. A file with one bad entry changes nothing in memory and reports `Malformed`. The editor then refuses to save over it until you discard it, so a typo never costs you the list. A missing file is normal: the editor seeds the list with the project's startup scene.

`outputDirectory` is relative, but to different places. **Build** resolves it against the engine source tree. **Export Build** resolves it against the project folder and adds the profile id, for example `Builds/win-x64-vulkan`.

## The build pipeline

`BuildJob` runs on one worker thread. The editor polls it once a frame.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Preflight
    Preflight --> Finished: FailedPreflight
    Preflight --> Compiling
    Compiling --> Finished: FailedCompile
    Compiling --> Assembling
    Assembling --> Finished: FailedAssemble,<br/>output removed
    Assembling --> Validating
    Validating --> Finished: FailedValidation,<br/>output kept
    Validating --> Finished: Succeeded
    Compiling --> Finished: Cancelled
    Assembling --> Finished: Cancelled,<br/>output removed
    Validating --> Finished: Cancelled,<br/>output removed
    Finished --> [*]
```

1. **Preflight** creates nothing. It checks the build tree, the configuration, the install rule for the player, that every scene parses, and that the output folder is safe. With a single-configuration generator such as Ninja, the profile must match the tree you are running from. The error names the preset to use.
2. **Compiling** runs `cmake --build` for one target.
3. **Assembling** empties the output folder, writes the marker file `.csebuild`, runs `cmake --install`, removes scenes that are not in the list, and writes `project.json`.
4. **Validating** checks that the executable and the DLLs arrived, that each scene loads, that the first scene has an enabled camera, and runs `AssetCooker validate` on the result.

The marker protects your files. A folder that is not empty and has no `.csebuild` is refused, so a build can never empty a folder it did not make.

Validation loads scenes. It does not start the player, and it does not know about the title's front end.

### What the thread boundary looks like

```mermaid
sequenceDiagram
    participant E as Editor, main thread
    participant J as BuildJob thread
    participant C as cmake
    E->>J: Start(settings, environment)
    loop every frame
        E->>J: Poll(appendLog)
        J-->>E: phase, fraction, new log text
    end
    J->>C: launch through BuildEnvironment.launchProcess
    C-->>J: output chunks
    opt user cancels
        E->>J: RequestCancel()
        J->>C: Kill
    end
    E->>J: report() once finished
```

The engine cannot start a process itself. The host passes a launcher function, and the editor's is built on `editor::Subprocess`.

## Exporting with a hardware profile

`ExportHardwarePackage` copies a prebuilt player folder, called the template, and lays the project's `Exported/` over it. The panel uses the folder of the running editor as the template.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Check project, output<br/>and template files"] --> B["Copy the template<br/>minus editor, Hub, cooker,<br/>symbols and Exported/"]
    B --> C["Copy project Exported/<br/>minus sidecars and<br/>unlisted scenes"]
    C --> D["Rewrite project.json"]
    D --> E["Write game.pak<br/>if asked"]
    E --> F["Write Play.bat or play.sh"]
    F --> G["Write hardware_manifest.json"]
```

A profile is mostly a label today. These fields change the output:

| Field | Effect |
|---|---|
| `platform` | Which template files are required and which launch script is written |
| `graphicsAPI` | `renderBackend` in `project.json` and the flag in the launch script |
| `rayTracing` | `enableRayTracing`, which the player uses for second-bounce reflections |
| `scriptingMode` | `scriptBackend` in `project.json`, replacing the project's choice |
| `packAssetsIntoPak` | Writes `game.pak` |
| `stripEditor` | Leaves out the editor, Hub and cooker executables |

These are only recorded in the manifest: `textureFormat`, `maxTextureDimension`, `defaultQuality`, `fallbackGraphicsAPI` and `packageFormat`. The output is always a plain folder. No zip, tarball or AppImage is made. `stripAssimp` removes nothing.

**`Player` mounts `game.pak` at startup.** `CreateApplication()` calls `VirtualFileSystem::Global().MountDefaultGamePak()` before loading `ProjectSettings`, mounting `game.pak` under `"Exported"` at priority 0 and any loose `Exported/` directory at priority 10. Unticking **Loose Exported/** while **Pack game.pak** is enabled produces a complete, licence-clean pak-only bundle with no stray `Exported/` folder; keeping **Loose Exported/** ticked ships both and lets loose files override packed entries.

## Which targets run

This table comes from reading the code paths. The packages themselves were not started for this page.

| Target | Can a package be made? | Will it run? |
|---|---|---|
| Windows, OpenGL | yes, by all three routes | Yes, if the title's front end scene is in the bundle |
| Windows, Vulkan | yes, by both exporters, or by Build when `renderBackend` is Vulkan | Renders the 3D ray-traced scene, in-game UI documents, menus, and `IGameMode` overlays via `Renderer2D::InitRHI` |
| Linux, Steam Deck | only from a folder that holds a Linux `Player` and `libEngine.so` | Not established. Engine and player land in different folders in the build tree, so the template must be assembled by hand. `play.sh` is written without the executable bit |
| Web | no | No. The template needs `Player.js` and `Player.wasm`, and no build in this repository makes them |

The **Build** route is Windows only. The install rule in `Player/CMakeLists.txt` looks for `*.dll` files and stops with an error when it finds none.

C# scripts need the .NET runtime installed on the player's machine. `CoreClrScriptBackend` looks for `hostfxr` there, and no exporter bundles it. The Steam Deck and Web profiles set the script backend to `Wasm`, so C# scripts do not run in them.

### Making a bundle that boots

A bundle fails at startup when the title's front end is linked but its scene was removed as unlisted. Preflight cannot warn about it, because the editor does not know the title's front end. Do one of these:

- **Shipping the fighting game:** put `Exported/UntitledFighter/menu.json` first in the build list. Both OpenGL and Vulkan targets now render the menu, HUD, and fight mode overlays.
- **Shipping another project:** start the player with the scene as an argument, for example by adding `Exported/scene.json` to the last line of `Play.bat`. Or build a player without linking `UntitledFighterFrontEnd`.

## What a Windows bundle contains

```
Builds/
  Player.exe  or  PlayerDebug.exe
  Engine.dll, and the third-party DLLs
  Exported/
    project.json       startupScene and renderer for this bundle
    Shaders/ Model/ UI/ Fonts/ ...
    <listed scenes>.json
  .csebuild               Build only
  Play.bat                exporters only
  hardware_manifest.json  exporters only
  game.pak                Export Build, optional; mounted by Player at boot
```

The CMake route fills `Exported/` twice: first from the source tree, then from the runtime folder where the editor saves. The second layer wins, so your saved scenes ship. Run the build from the configuration you authored in.

## Limits and gotchas

- **Dropping a scene does not drop its art.** Models and textures of an unlisted scene still ship.
- **Old exports are not cleaned.** Both exporters overwrite files but never delete. Remove the output folder first.
- **Exporting the default workspace nests old output.** Its project folder is also the template folder, so an existing `Builds/` inside it is copied as if it were part of the runtime. Export to a folder outside the build output.
- **C# sources ship.** `.cs` files under `Exported/Scripts/` are copied like any asset.
- **Unlicenced assets and dev files are stripped.** Both exporters exclude `Player/unshipped_assets.txt`, `Scripting/`, `engine_manifest.json`, and `hub_version.json`, and bundle missing built-in engine `Shaders/` and `Fonts/` from the engine install so minimal standalone projects ship self-contained.
- **A Development export carries `PlayerDebug`** when the template has no `Player`. The report shows a warning.

## Redistributable Hub, Engine, and Sample Releases

For end users who do not build the C++ engine from source ([ADR-027](../adr/ADR-027-standalone-hub-engine-distribution.md)), configure with `-DCSE_TITLE=NONE -DCSE_REDISTRIBUTABLE=ON -DCSE_ENGINE_VERSION=<ver> -DENABLE_TESTS=OFF` and package with `scripts/package_dist.py`:

```bash
python scripts/package_dist.py --self-test
python scripts/package_dist.py all \
  --bin-dir out/build/dist-win-x64/build/bin/Release \
  --out-dir dist \
  --version 2.0.0 \
  --platform win-x64
```

This produces and validates:

- `CatSplatEngine-<ver>-<platform>.{zip,tar.gz}` — title-free `Editor`, `Player`, `PlayerDebug`, `AssetCooker`, `Engine` + runtime libraries, `Scripting/` (`CatSplat.SDK.*`, `CatSplat.Generators.dll`), licence-clean starter `Exported/`, and `engine_manifest.json`.
- `CatSplatHub-<ver>-<platform>.{zip,tar.gz}` — lightweight `Launcher` executable with only UI runtime libs (no `Engine` shared library, Assimp, Slang, or PhysX), fallback font, and `hub_version.json`.
- `CatSplatSample-Platformer-<ver>.zip` — standalone 3D Platformer sample project relying on engine-install shader/font fallback.
- `release_manifest.json` and `SHA256SUMS.txt` — consumed by Cat Splat Hub's updater.

`.github/workflows/release.yml` runs this pipeline for Windows x64 and Linux x64 automatically on `v*` tags or manual `workflow_dispatch`.

## Changing this system

| To change | Touch | Tests |
|---|---|---|
| The build list format | `BuildSettings`, and raise `kVersion` if old editors must refuse it | `tests/test_build_settings.cpp` |
| What the installed bundle contains | `Player/CMakeLists.txt` only | none runs an install |
| A pipeline phase or result | `BuildPhase`, `BuildResult`, their name functions, `BuildSettingsPanel` | `tests/test_bundle_validate.cpp`, for the missing-DLL check only |
| An export target | `HardwareBuildProfile` preset, `ValidateExportTemplate`, the Hub's copy | `tests/test_hardware_profile.cpp`, `tests/test_hub_launcher.cpp` |
| Scene choice at boot | `Player/src/PlayerMain.cpp` | none starts the player |

Invariants:

- The install rules are the only place that decides what a CMake bundle contains. The pipeline prunes and checks, it does not copy engine files itself.
- A failed or cancelled build leaves no runnable-looking output, except `FailedValidation`, which is kept for inspection.
- A build never writes into a folder without its marker.
- [ADR-008](../adr/ADR-008-editor-produces-the-player.md) explains why the editor produces the player and why there is no `package` target.

## Related pages

- [Build API](API-Build.md)
- [Hub launcher](Hub-Launcher.md)
- [Editor](Editor.md)
- [Asset pipeline](Asset-Pipeline.md)
- [Build system and CI](Build-System-and-CI.md)
