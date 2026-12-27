# API: Build and export

Verified: 2026-12-21 @ 5a3a55d

Reference for the types that describe a build, run it, and package a prebuilt player. Everything is in namespace `MyCoreEngine`. For how the parts work together, read [Build and export](Build-and-Export.md).

Unless a table says otherwise, functions run on the calling thread, need no graphics context and report failure through their return value.

## BuildProfile

The kind of player to build. Each value maps to an existing CMake configuration and target.

**Header:** `Engine/src/core/BuildSettings.h`

| Symbol | Meaning |
|---|---|
| `Debug` | `Debug` configuration, `PlayerDebug` target |
| `Development` | `RelWithDebInfo` configuration, `PlayerDebug` target. The default |
| `Shipping` | `Release` configuration, `PlayerShipping` target |

| Function | Returns |
|---|---|
| `const char* BuildProfileToken(BuildProfile p)` | The spelling used in `build.json` |
| `const char* BuildProfileDisplayName(BuildProfile p)` | A label for the UI |
| `bool ParseBuildProfile(const std::string& token, BuildProfile& out)` | False for an unknown token. `out` is then unchanged |
| `const char* BuildProfileCMakeConfig(BuildProfile p)` | The CMake configuration name |
| `const char* BuildProfileCMakeTarget(BuildProfile p)` | The CMake target name |
| `std::string BuildPlayerExecutableName(BuildProfile p)` | The file name, with `.exe` on Windows |

## BuildSettings

The ordered scene list, output folder and profile stored in `Exported/build.json`.

**Header:** `Engine/src/core/BuildSettings.h`

| Field | Default | Meaning |
|---|---|---|
| `scenes` | empty | Scenes in the bundle. Index 0 is written as the startup scene |
| `outputDirectory` | `"Builds"` | Relative path. The build resolves it under `BuildEnvironment::outputRoot` |
| `profile` | `BuildProfile::Development` | Which player to build |

| Constant | Value |
|---|---|
| `kVersion` | 1 |
| `kMaxScenes` | 256 |
| `kMaxPathLength` | 1024 |
| `kMaxFileBytes` | 1 MiB |

| Method | Behaviour |
|---|---|
| `static const char* DefaultPath()` | `"Exported/build.json"` |
| `BuildSettingsLoadResult Load(const std::string& path)` | All or nothing. On any problem the object is unchanged |
| `bool Save(const std::string& path) const` | False if the file cannot be written completely |
| `bool ApplyTo(ProjectSettings& out) const` | Sets `startupScene` to index 0 and `startupSceneFromBuild` to true. False, with no change, for an empty list |
| `bool SeedFromProjectSettings(const ProjectSettings& legacy)` | Adds the project's startup scene to an empty list. False if the list has entries or the scene is refused |
| `static std::string NormalizeScenePath(const std::string& path)` | The one spelling used for comparison |
| `bool AddScene(const std::string& path, std::string* whyNot, const std::string& baseDir)` | Appends. Refuses empty, absolute, escaping, duplicate or too long paths, and explains in `whyNot` |
| `bool RemoveSceneAt(std::size_t index)` | False if out of range |
| `bool MoveScene(std::size_t from, std::size_t to)` | `to` is the index after the item has been removed |
| `bool SetStartupScene(const std::string& path, std::string* whyNot, const std::string& baseDir)` | Moves the scene to index 0, or adds it there |
| `int IndexOf(const std::string& path) const` | -1 when absent |
| `bool Contains(const std::string& path) const` | Compares normalised paths |
| `const std::string& StartupScene() const` | Index 0, or an empty string |
| `void Clear()` | Empties the scene list only |

```cpp
MyCoreEngine::BuildSettings settings;
const auto loaded = settings.Load();
std::string why;
if (settings.SetStartupScene("Exported/UntitledFighter/menu.json", &why)) {
    settings.profile = MyCoreEngine::BuildProfile::Shipping;
    if (loaded.safeToSave()) settings.Save();
}
```

## BuildSettingsLoadResult

What happened when `build.json` was read.

**Header:** `Engine/src/core/BuildSettings.h`

| `BuildSettingsStatus` value | Meaning |
|---|---|
| `Ok` | Loaded |
| `Missing` | No file. Defaults stand, and saving is safe |
| `Malformed` | The file exists but was refused. Saving would destroy it |

| Member | Meaning |
|---|---|
| `status` | One of the values above. Defaults to `Missing` |
| `message` | Reason, with the offending index where there is one |
| `bool ok() const` | True only for `Ok` |
| `bool safeToSave() const` | False only for `Malformed` |

## IBuildProcess

A child process the pipeline can read, wait for and kill. The engine does not start processes, so the host implements this.

**Header:** `Engine/src/core/BuildPipeline.h`

| Method | Contract |
|---|---|
| `bool ReadChunk(std::string& out)` | Blocks, then appends output. False at end of stream |
| `int Wait()` | Blocks until exit and returns the exit code |
| `void Kill()` | Must be safe to call from another thread while `ReadChunk` blocks, and must make it return |

| Alias | Meaning |
|---|---|
| `BuildProcessLauncher` | `std::function` taking an argument vector and an error string, returning a `std::unique_ptr<IBuildProcess>`. Null means failure |

## BuildEnvironment

What the host knows about the build tree.

**Header:** `Engine/src/core/BuildPipeline.h`

| Field | Default | Meaning |
|---|---|---|
| `sourceDir` | empty | Engine source tree |
| `binaryDir` | empty | CMake build tree |
| `exeDir` | empty | Folder of the running editor. Its `Exported/` is what gets shipped |
| `outputRoot` | empty | Root for the output folder. Empty means `sourceDir` |
| `cmakeCommand` | `"cmake"` | Program to run |
| `multiConfigGenerator` | false | True for generators that hold several configurations |
| `configuredBuildType` | empty | The one configuration of a single-configuration tree |
| `titleFrontEndScene` | empty | When set, preflight requires it at index 0. The editor always leaves it empty |
| `launchProcess` | empty | The `BuildProcessLauncher` |

## PreflightBuild

Checks whether a build can work. Creates nothing on disk.

**Header:** `Engine/src/core/BuildPipeline.h`

| Function | Behaviour |
|---|---|
| `BuildPreflight PreflightBuild(const BuildSettings& settings, const BuildEnvironment& env)` | Reads the file system and parses every listed scene. Do not call it every frame |

| `BuildPreflight` field | Meaning |
|---|---|
| `ok` | True when `errors` is empty |
| `errors` | Reasons the build is refused |
| `warnings` | Things worth reading that do not stop it |
| `cmakeConfig` | Configuration that will be built |
| `cmakeTarget` | Target that will be built |
| `playerExecutable` | File name expected in the bundle |
| `resolvedExeDir` | Output folder of that configuration |
| `resolvedOutputDir` | Absolute path of the bundle |
| `scenesExcluded` | Scenes found on disk that are not in the list |

## BuildJob

One build on one worker thread. Call every method from the main thread.

**Header:** `Engine/src/core/BuildPipeline.h`

| Method | Behaviour |
|---|---|
| `static std::unique_ptr<BuildJob> Start(BuildSettings settings, BuildEnvironment env)` | Runs preflight on the calling thread. On refusal it returns a job that is already finished |
| `BuildProgress Poll(std::string* appendLog)` | Never blocks. Moves new log text into `appendLog` |
| `void RequestCancel()` | Kills the child and asks the thread to stop. Returns at once |
| `bool finished() const` | True once `report()` is final |
| `const BuildReport& report() const` | Read it only after `finished()` |
| `~BuildJob()` | Cancels and joins, so it can block briefly |

```cpp
auto job = MyCoreEngine::BuildJob::Start(settings, env);
// once per frame
std::string log;
const MyCoreEngine::BuildProgress p = job->Poll(&log);
if (p.finished && !job->report().ok()) {
    for (const std::string& e : job->report().errors) std::cerr << e << "\n";
}
```

### Phases and results

**Header:** `Engine/src/core/BuildPipeline.h`

| `BuildPhase` value | What is happening |
|---|---|
| `Idle` | Created, thread not running |
| `Preflight` | Checking. Nothing created |
| `Compiling` | `cmake --build` |
| `Assembling` | `cmake --install`, prune, manifest |
| `Validating` | Checking the finished bundle |
| `Finished` | The report is final |

| `BuildResult` value | What is on disk |
|---|---|
| `NotFinished` | Unknown |
| `Succeeded` | A checked bundle |
| `FailedPreflight` | Nothing was created |
| `FailedCompile` | Nothing was created. `exitCode` is CMake's |
| `FailedAssemble` | Partial output was removed |
| `FailedValidation` | The bundle was kept for inspection. Do not ship it |
| `Cancelled` | Partial output was removed |

| Function | Returns |
|---|---|
| `const char* BuildPhaseName(BuildPhase p)` | Display name |
| `const char* BuildResultName(BuildResult r)` | Display name |

| `BuildProgress` field | Default | Meaning |
|---|---|---|
| `phase` | `Idle` | Current phase |
| `fraction` | -1 | 0 to 1, or negative when the amount of work is unknown |
| `status` | empty | One line for the UI |
| `finished` | false | Same as `BuildJob::finished()` |

| `BuildReport` field | Meaning |
|---|---|
| `result` | One of the results above |
| `message` | One-sentence summary |
| `errors` | Details of a failure |
| `exitCode` | Exit code of the child that failed |
| `outputDirectory` | Where the bundle is |
| `failedIn` | Phase that failed |
| `filesCopied` | Files in the bundle |
| `bytesCopied` | Size of the bundle |
| `scenesIncluded` | Scenes shipped |
| `scenesExcluded` | Scenes removed |
| `warnings` | Includes "assets were not checked" when the cooker is missing |
| `seconds` | Duration |
| `bool ok() const` | True only for `Succeeded` |

## MissingRuntimeLibraries

Compares the libraries in a bundle with those staged beside the engine.

**Header:** `Engine/src/core/BuildPipeline.h`

| Function | Returns |
|---|---|
| `std::vector<std::string> MissingRuntimeLibraries(const std::string& bundleDir, const std::string& stagedDir)` | File names present in the staged folder and absent from the bundle |

## Hardware profile enums

**Header:** `Engine/src/core/HardwareProfile.h`

| `TargetPlatform` value | Required template files |
|---|---|
| `WindowsX64` | `Player.exe`, `Engine.dll` |
| `LinuxX64Desktop` | `Player`, `libEngine.so` |
| `LinuxX64SteamDeck` | `Player`, `libEngine.so` |
| `WebWasm` | `index.html`, `Player.js`, `Player.wasm`. No build in this repository makes these |

| `RayTracingTier` value | Effect on export |
|---|---|
| `Disabled` | `enableRayTracing` is false |
| `HybridRayQueryOptional` | `enableRayTracing` is true |
| `HybridRayQueryRequired` | Same as optional. Nothing enforces the requirement |

| `ScriptingRuntimeMode` value | `scriptBackend` written |
|---|---|
| `NativeCppOnly` | The project's own value |
| `WasmNetWasm` | `Wasm` |
| `BrowserNativeWasm` | `Wasm` |
| `CSharpCoreClr` | `CSharp` |

Legacy profile files saved with raw integer `3` (the removed Lua mode) load as `CSharpCoreClr`.

| `PackageFormat` value | Effect |
|---|---|
| `Directory` | A plain folder |
| `Zip` | Recorded only. The output is still a folder |
| `TarGz` | Recorded only |
| `AppImage` | Recorded only |
| `WebBundle` | Recorded only |

| Function | Returns |
|---|---|
| `const char* TargetPlatformName(TargetPlatform p)` | Display name |
| `const char* RayTracingTierName(RayTracingTier r)` | Display name |
| `const char* ScriptingRuntimeModeName(ScriptingRuntimeMode m)` | Display name |
| `const char* PackageFormatName(PackageFormat f)` | Display name |

## HardwareBuildProfile

A named export target.

**Header:** `Engine/src/core/HardwareProfile.h`

| Field | Default | Used by the exporter for |
|---|---|---|
| `id` | `"win-x64-vulkan"` | Manifest. The panel also uses it as the folder name |
| `displayName` | a Windows Vulkan label | Manifest |
| `platform` | `WindowsX64` | Template check and launch script |
| `graphicsAPI` | `Vulkan` | `renderBackend` and the script's flag |
| `fallbackGraphicsAPI` | `OpenGL` | Manifest only |
| `rayTracing` | `HybridRayQueryOptional` | `enableRayTracing` |
| `textureFormat` | `BC7` | Manifest only |
| `maxTextureDimension` | 0 | Manifest only |
| `scriptingMode` | `CSharpCoreClr` | `scriptBackend` |
| `packageFormat` | `Directory` | Manifest only |
| `defaultQuality` | `High` | Manifest only |
| `packAssetsIntoPak` | true | Writes `game.pak` |
| `stripEditor` | true | Leaves out editor, Hub and cooker |
| `stripAssimp` | true | Nothing is removed. `PackageHardwareBuild` records it |
| `templateDir` | empty | Folder holding the prebuilt player |

| Function | Behaviour |
|---|---|
| `static HardwareBuildProfile PresetWindowsX64Vulkan()` | Id `win-x64-vulkan` |
| `static HardwareBuildProfile PresetWindowsX64OpenGL()` | Id `win-x64-opengl`, ray tracing off |
| `static HardwareBuildProfile PresetLinuxSteamDeckVulkan()` | Id `linux-x64-steamdeck`, Wasm scripts, ray tracing off |
| `static HardwareBuildProfile PresetWebWasmWebGPU()` | Id `web-wasm32-webgpu`, Wasm scripts |
| `static bool Save(const HardwareBuildProfile& profile, const std::string& path)` | Writes JSON and creates parent folders. Never throws |
| `static bool Load(const std::string& path, HardwareBuildProfile& out, std::string* err)` | Clamps enum numbers to their range. `out` is unchanged on failure |

No host saves or loads profile files. The editor always starts from the four presets.

## Exporting a package

**Header:** `Engine/src/core/HardwareProfile.h`

| Function | Behaviour |
|---|---|
| `bool ValidateExportTemplate(const HardwareBuildProfile& profile, std::vector<std::string>& missingFiles)` | True when every required file is in `templateDir` |
| `HardwarePackageReport ExportHardwarePackage(const HardwareBuildProfile& profile, const HardwareExportRequest& request)` | What the editor's **Export Build** calls. Synchronous. Accepts `PlayerDebug.exe` in place of a missing `Player.exe`, with a warning |
| `HardwarePackageReport PackageHardwareBuild(const HardwareBuildProfile& profile, const std::string& cookedAssetsDir, const std::string& outputDir, const std::string& scriptWasmPath)` | Copies the whole template and packs a cooked folder. Only tests call it |

| `HardwareExportRequest` field | Default | Meaning |
|---|---|---|
| `projectDir` | empty | Folder that contains `Exported/` |
| `outputDir` | empty | Destination. Created, never emptied |
| `startupScene` | empty | Empty means the first included scene, then the project's own |
| `includedScenes` | empty | Allow list. Empty keeps every scene |
| `scriptWasmPath` | empty | Added to `game.pak` as `Scripts/game.wasm` |
| `includeLooseAssets` | true | Also copy loose `Exported/`. Optional when `packAssetsIntoPak` is true; `Player` mounts `game.pak` directly |
| `writeLaunchScript` | true | Write `Play.bat` or `play.sh` |

| `HardwarePackageReport` field | Meaning |
|---|---|
| `ok` | True when `errors` is empty. Not a promise that the player starts |
| `outputDir` | Destination |
| `pakPath` | Path of `game.pak`, or empty |
| `manifestPath` | Path of `hardware_manifest.json` |
| `launchScriptPath` | Path of the script, or empty |
| `templateFilesCopied` | Runtime files copied |
| `assetFilesCopied` | Project files copied |
| `strippedDevFiles` | Files skipped on purpose |
| `pakEntries` | Files inside `game.pak` |
| `totalBytes` | Bytes written |
| `warnings` | Problems that did not stop the export |
| `errors` | Reasons for failure |

```cpp
auto profile = MyCoreEngine::HardwareBuildProfile::PresetWindowsX64OpenGL();
profile.templateDir = MyCoreEngine::Application::CurrentExecutableDirectory();
profile.packAssetsIntoPak = false;

MyCoreEngine::HardwareExportRequest request;
request.projectDir = "C:/Projects/MyGame";
request.outputDir = "C:/Projects/MyGame/Builds/win-x64-opengl";
request.startupScene = "Exported/scene.json";

const auto report = MyCoreEngine::ExportHardwarePackage(profile, request);
for (const std::string& e : report.errors) std::cerr << e << "\n";
```

## Related pages

- [Build and export](Build-and-Export.md)
- [Core API](API-Core.md) for `ProjectSettings`
- [Editor extension API](API-Editor.md)
