# ADR-027 — Source-free Hub & Engine binary distribution, standalone projects, and in-Hub updates

**Status.** Accepted 2026-12-24 · Approved by the author; builds on [ADR-008](ADR-008-editor-produces-the-player.md) (prebuilt runtime partial-reversal clause), [ADR-024](ADR-024-engine-v2-architecture.md) (§2.4 hardware export templates), and [ADR-026](ADR-026-csharp-lone-scripting-language.md) (C# as the lone authored scripting language).

## 1. Context

Today, running Cat Splat Engine requires cloning the repository and compiling C++ with CMake, MSVC/GCC, and vcpkg. Even after building locally, five concrete gaps prevent a layman user or game designer from installing only **Cat Splat Hub** and a **prebuilt Cat Splat Engine** and working like Unity:

1. **Title coupling in binary builds.** Root `CMakeLists.txt` unconditionally adds `Games/UntitledFighter` and links `UntitledFighterFrontEnd` into `Player`. Because `PlayerMain.cpp` ranks `TitleFrontEndScene()` ahead of `project.json` even when `startupSceneFromBuild` is set or the fighter scene does not exist (`EV2.2`), launching `Player` on any standalone project fails.
2. **Missing redistributable packaging & C# SDK staging.** CMake has no `install()` rules for `Editor`, `Launcher`, `AssetCooker`, or `Scripting/{CatSplat.SDK.*, CatSplat.Generators.dll}`, Linux binaries lack `$ORIGIN` RPATH and `libEngine.so` install rules (`EV2.4`), and `HardwareProfile` / `HubModel` exports do not strip `Scripting/` or unlicensed files listed in `Player/unshipped_assets.txt`.
3. **Hidden source-tree & CWD assumptions.** `Editor` resolves `AssetCooker` from CWD instead of its executable directory (breaking **Validate** under `--project <dir>`), bakes build-machine `CSE_BUILD_*` paths into binaries, has no engine-install fallback for shared shaders/fonts/layouts (forcing every project to duplicate engine shaders and preventing engine updates from upgrading shaders), and `CoreClrScriptBackend` lacks a fallback to `<exeDir>/Scripting/`.
4. **No standalone sample distribution.** Example projects (such as the Platformer demo) are baked into `Editor/src/Exported/` rather than distributable as standalone project archives users can import into Hub with one click.
5. **No versioned install manager or updater.** Testers cannot download new Engine versions or update Cat Splat Hub from inside Hub, causing version drift as engine development continues.

## 2. Decision

1. **Title-free, redistributable Engine & Hub binary builds (`CSE_TITLE=NONE`, `CSE_REDISTRIBUTABLE=ON`).**
   - Gate `Games/UntitledFighter` in root `CMakeLists.txt` behind `-DCSE_TITLE=UntitledFighter|NONE` (defaulting to `UntitledFighter` so in-repo development and CI continue verifying every fighter and combo-prover test). Redistributable Engine installs build with `-DCSE_TITLE=NONE -DCSE_REDISTRIBUTABLE=ON` so zero title code, zero build-machine paths, and zero unlicensed assets ship.
   - Stage `CatSplat.SDK.{dll,xml,runtimeconfig.json,deps.json}` and `CatSplat.Generators.dll` under `<engineInstall>/Scripting/` so isolated C# projects get full compilation and Roslyn LSP IntelliSense with zero engine source tree (requiring only the .NET 10 SDK).
   - Fix Linux `$ORIGIN` RPATH and shared-library install rules (`EV2.4`), fix `PlayerMain.cpp` boot order (`EV2.2`), and prevent Hub from overwriting a corrupt `hub.json` (`EV2.9`).
2. **Source-free standalone project structure with engine-install asset fallback.**
   - Introduce `Application::ResolveAssetPath(relativePath, projectDir, engineDir)` checking the project directory first and falling back to the running Engine Install's `Exported/` directory for default shaders, fonts, and layouts. Projects only need their own `Exported/project.json`, `Exported/scene.json`, `Exported/Scripts/*.cs`, and game assets; project files override engine defaults automatically, and game exports copy required engine fallback shaders/fonts into the self-contained bundle while stripping dev tools, `Scripting/`, and `unshipped_assets.txt`.
   - Resolve `AssetCooker` from `Application::CurrentExecutableDirectory()` and add `<exeDir>/Scripting/` fallback to `CoreClrScriptBackend`.
3. **GitHub Releases as the distribution and update channel (zero new `vcpkg.json` dependencies).**
   - Package three clean artifacts per release via `scripts/package_dist.py` and `.github/workflows/release.yml` (triggered by `v*` tags or manual `workflow_dispatch`):
     - `CatSplatHub-<version>-<platform>.{zip,tar.gz}` (Engine-DLL-free Hub + `hub_version.json`)
     - `CatSplatEngine-<version>-<platform>.{zip,tar.gz}` (title-free `Editor`, `Player`, `PlayerDebug`, `AssetCooker`, `Engine`, runtime libs, `Scripting/`, licence-clean starter `Exported/`, `engine_manifest.json`)
     - `CatSplatSample-Platformer-<version>.zip` (standalone downloadable sample project)
     - `SHA256SUMS.txt` and `release_manifest.json`
   - Hub queries GitHub Releases API for `hisham-CSS/GameEngineFramework` (with a configurable custom URL or local directory override for offline/local testing), verifies SHA-256 checksums using a self-contained C++ SHA-256 implementation, extracts using OS-native tools (`WinHTTP` + inbox `tar` on Windows; `curl` + `tar` on Linux — adding zero dependencies to `vcpkg.json`), manages versioned installs under `%LOCALAPPDATA%/CatSplatHub/Installs/` (`$XDG_DATA_HOME/CatSplatHub/installs/` on Linux), imports sample zips in one click, and supports Hub self-update via a detached swap-and-relaunch helper.

## 3. Trade-offs

- **No OS installer wizard (MSI/NSIS/DMG) yet.** Portable archives plus Hub-managed installs and in-Hub self-update cover Windows and Linux cleanly with zero external packaging toolchains; a native `.exe`/`.msi` installer can wrap `CatSplatHub-*.zip` later without changing the manifest or updater protocol.
- **System .NET 10 SDK required for authoring C# scripts.** CoreCLR and `dotnet build` remain system-installed (same as ADR-024/ADR-026); Hub checks `dotnet --list-sdks` and surfaces a clear status prompt when .NET 10 SDK is missing.
- **No `vcpkg.json` HTTP/archive libraries added.** Using OS-native HTTPS (`WinHTTP` / `curl`) and `tar` avoids expanding `vcpkg.json` and preserves CI build times; if richer HTTP/TLS control or delta patching is needed later, a dedicated ADR can admit `libcurl`/`libarchive`.

## 4. Reversal Conditions

- Moving off GitHub Releases to a self-hosted CDN or binary patch server only requires swapping the default catalog URL in `HubUpdater` (the `release_manifest.json` schema is host-agnostic).
- Separating `Games/UntitledFighter` into its own repository becomes a straightforward follow-up once the standalone project format and binary Engine Installs established here are verified in use.
