# Cat Splat Engine

Verified: 2026-12-26 @ 5928e67

A C++17 **game engine, editor and runtime** with C# scripting, on a CMake + vcpkg build.
It ships an **Engine** shared library, a dockable ImGui **Editor**, a standalone **Player**,
a headless **AssetCooker**, and **Cat Splat Hub**, a launcher that creates and opens projects.

![The editor running on Vulkan with the sample platformer open](docs/wiki/images/editor-vulkan.jpg)

There are two renderers over one scene, chosen with `--opengl` or `--vulkan`. The OpenGL 3.3
one is a chain of raster passes: cascaded shadows, PBR and image-based lighting, sorted
transparency, bloom, tonemapping and post effects, with toon shading and quality tiers. The
Vulkan 1.3 one ray traces the same scene and needs a GPU with ray queries.

On top sits the game layer: an EnTT ECS, versioned scene files, prefabs, an animation state
machine, physics (Jolt, PhysX or built-in), scripting (C# via CoreCLR, plus optional WebAssembly) and audio, each
third-party library behind a swappable seam. The editor has play-in-editor, undo and redo,
C# hot reload and an exporter.

Games get their own UI, not the editor's: a retained-mode toolkit with `.cxml` markup,
`.cstyle` stylesheets, flexbox layout, two-way data binding and hot reload.

## Where this is going

The engine's showcase is a **deterministic, rollback-netcode fighting game** —
SF6-like, data-driven, cross-platform — which doubles as the case study for a
combo-termination proof, and that target now drives the architecture. It has
already changed the engine's shape: a gameplay kernel
(`Games/UntitledFighter/Kernel/`) that is a fixed-size POD of integers advanced by
a pure function and snapshotted by `memcpy`, which **links nothing** — not Jolt,
not EnTT, not scripting — enforced at configure time rather than by convention, because
bit-identical cross-platform arithmetic is a property of what the kernel *cannot
reach*; a rollback session seam (`Net/`) over a vendored GekkoNet; and character
behaviour as data, in a schema the published combo prover reads **unmodified**, so
the thing analysed is the thing shipped with no export step.

**What is built, what is in flight and what is next is
[`docs/ROADMAP.md`](docs/ROADMAP.md), and only there.** This file deliberately
keeps no second copy — two lists of status disagree within a week, and the one
nobody edits is the one people read.

## Documentation

**Start with the [wiki](docs/wiki/Home.md).** It has the architecture diagrams, a page per
system and the API reference.

| | |
|---|---|
| **[Wiki](docs/wiki/Home.md)** | How every system works, with diagrams, and the C++ and C# API reference |
| **[Roadmap](docs/ROADMAP.md)** | What is done, in flight, next, and deliberately not scheduled. The only place status lives |
| **[North Star](docs/NORTHSTAR.md)** | What the engine is for, and the test that decides whether each of its four properties is done |
| **[Architecture](docs/ARCHITECTURE.md)** | Why it is shaped this way: decisions D1–D9, and a table of rejected ideas with the condition each comes back under |
| **[Determinism](docs/DETERMINISM.md)** | Every rule the simulation, the build and the authored data must obey — and, for each, what actually stops you breaking it |
| **[Maintenance](docs/MAINTENANCE.md)** | Working on the engine itself: the change loop, the documentation rule, and the invariants that keep biting |
| **[Style](docs/STYLE.md)** | How code is written here — comments, tests, diagnostics and API shape |
| **[Manual](docs/manual/index.md)** | How to *use* each subsystem: editor, components, physics, scripting, rendering, UI, assets, shipping a build |
| **[Decision records](docs/adr/README.md)** | Frozen the day each was accepted. ADR-001 leads with a half-negative result and records two instructions the original plan gave that would have fabricated an infinite combo |
| **[Archive](docs/archive/README.md)** | Superseded documents, kept verbatim. Nothing there is current |

New here? Read [Getting Started](docs/manual/getting-started.md), then the
[architecture overview](docs/wiki/Architecture-Overview.md). Changing the engine rather
than using it? Start with [Contributing](docs/wiki/Contributing.md).

## Project structure

| Directory | What it is |
|---|---|
| `Engine/` | The engine shared library |
| `Editor/`, `Player/`, `Launcher/`, `Cooker/` | The programs |
| `Scripting/` | The C# SDK, its source generator and samples |
| `Net/` | The rollback session seam. GekkoNet is private to it |
| `Games/UntitledFighter/` | The title. A title may depend on the engine, never the reverse |
| `ThirdParty/` | GekkoNet and NVRHI as pinned submodules, and `comboprover.hpp` |
| `tests/` | GoogleTest unit tests |
| `docs/` | Living documents, decision records, manual, wiki source and archive |

The [repository map](docs/wiki/Repository-Map.md) goes a level deeper.

## Dependencies

Resolved via the vcpkg manifest (`vcpkg.json`):

- **GLFW** — window and input · **GLAD** — GL 3.3 core loader · **GLM** — math · **STB** — image loading
- **Assimp** — model import · **meshoptimizer** — mesh optimization/LODs · **EnTT** — ECS
- **nlohmann-json** — scene serialization · **ImGui** (docking) + **ImGuizmo** — editor UI / gizmos
- **Jolt** and **PhysX** — physics backends (PhysX is Windows-only)
- **Vulkan headers and loader**, **Slang** — the ray tracing renderer and its shader compiler
- **miniaudio** — audio backend · **yoga** — flexbox layout for the in-game UI · **pugixml** — `.cxml` parsing

Three things come from elsewhere. **GoogleTest** and the **Wasmtime** C API are downloaded by
CMake, so the first configure needs network access. **NVRHI** is a submodule. The **.NET 10
SDK** must be installed for C# scripting.

The physics, scripting and Vulkan backends are optional libraries. Each is left out if its
dependency is absent, so a minimal build still runs.

## Using Prebuilt Binaries (No C++ Build Needed)

If you just want to create games or try sample projects without cloning or compiling the C++
engine:

1. Download **`CatSplatHub-<version>-<platform>.{zip,tar.gz}`** from
   [GitHub Releases](https://github.com/hisham-CSS/GameEngineFramework/releases), extract it,
   and run `Launcher.exe` (`./Launcher` on Linux).
2. Install the **[.NET 10 SDK](https://dotnet.microsoft.com/download/dotnet/10.0)** for C#
   scripting and Roslyn IntelliSense (Hub shows a green `.NET 10 Ready` pill once detected).
3. Inside Hub, open **Installs → Check Releases** to download & install a prebuilt Engine
   version, then use **+ New Project** (clean blank Vulkan or OpenGL project) or
   **Import Sample** (downloads and caches the 3D Platformer demo for reuse across projects).

## Building and Launching from Source

Use the steps below when developing the engine or **testing a pull request locally before
merging**.

### Prerequisites

- **CMake** 3.21+, **Ninja**
- **vcpkg** (manifest mode)
- A **C++17 compiler** — **Visual Studio 2022** with the C++ desktop workload (Windows) or
  gcc ≥ 11 / clang ≥ 14 (Linux)
- **.NET 10 SDK** (for C# CoreCLR scripting and Roslyn source generators)
- **`CSE_VCPKG_ROOT`** set to your vcpkg checkout (per machine — not stored in the repo):
  ```bat
  setx CSE_VCPKG_ROOT C:\path\to\vcpkg
  ```
  Restart your terminal / IDE after running `setx`.

### Windows (Quickest — Plain PowerShell or cmd)

Clone with **`--recursive`** (`ThirdParty/GekkoNet` and `ThirdParty/nvrhi` are pinned
submodules; if you already cloned without it, run `git submodule update --init --recursive`):

```powershell
git clone --recursive https://github.com/hisham-CSS/GameEngineFramework
cd GameEngineFramework
scripts\win-build.cmd
```

`scripts\win-build.cmd` works from any plain PowerShell or `cmd` window: it loads the
Visual Studio 2022 x64 compiler environment (`vcvars64.bat`), builds the C# SDK and Roslyn
generators, configures `CMakePresets.json`, and builds `Engine`, `Editor`, `Launcher` (Hub),
`Player`, and `AssetCooker`:

```powershell
scripts\win-build.cmd                              # x64-relwithdebinfo (everyday Editor/Hub build)
scripts\win-build.cmd x64-release                  # x64-release (optimized shipping build)
scripts\win-build.cmd x64-relwithdebinfo-tests --test  # build + run full CTest suite
```

**Manual CMake preset commands** require a **Visual Studio 2022 x64 Native Tools Command
Prompt** (plain PowerShell does not have `cl.exe` / MSVC headers on `PATH`):

```bat
dotnet build Scripting\CatSplat.SDK\CatSplat.SDK.csproj -c Release
dotnet build Scripting\CatSplat.Generators\CatSplat.Generators.csproj -c Release
cmake --preset x64-relwithdebinfo
cmake --build --preset x64-relwithdebinfo
```

### VS Code / Visual Studio

- **VS Code (CMake Tools):** Open the Command Palette (`Ctrl+Shift+P`) and run
  **`CMake: Select Configure Preset`** → **`x64 RelWithDebInfo`** (or `x64 RelWithDebInfo (Tests)`).
  Without a preset selected (and without `CSE_VCPKG_ROOT` in your environment), CMake cannot
  find vcpkg packages such as `nlohmann_json`. Root `CMakeLists.txt` also auto-detects
  `CSE_VCPKG_ROOT` / `VCPKG_ROOT` when invoked without `--preset`.
- **Visual Studio 2022:** Open the repository folder directly and select `x64 RelWithDebInfo`
  from the configuration dropdown (`CMakePresets.json` exposes `x64-debug`, `x64-release`,
  `x64-relwithdebinfo`, and `x64-relwithdebinfo-tests`).

### Linux

See **[docs/manual/getting-started.md](docs/manual/getting-started.md#building-on-linux)** — in short, install the GLFW X11 dev
packages, export `VCPKG_ROOT`, and run:

```bash
scripts/linux-build.sh
```

### Testing a Pull Request Locally

```powershell
gh pr checkout <PR_NUMBER>
scripts\win-build.cmd
.\out\build\x64-relwithdebinfo\build\bin\RelWithDebInfo\Launcher.exe
```

Or launch the Editor directly:

```powershell
.\out\build\x64-relwithdebinfo\build\bin\RelWithDebInfo\Editor.exe --vulkan
.\out\build\x64-relwithdebinfo\build\bin\RelWithDebInfo\Editor.exe --opengl
```

### Running Binaries

Executables share one output directory, so a scene saved in the Editor is immediately
runnable in the Player. `<build>` is `out/build/<preset>` for preset builds (e.g.
`out/build/x64-relwithdebinfo`), or `out/build/linux-<Config>` on Linux:

- `<build>/build/bin/<Config>/Launcher.exe` — **Cat Splat Hub** (projects, Engine installs, sample importer, updates)
- `<build>/build/bin/<Config>/Editor.exe [--project <dir>] [--vulkan | --opengl]`
- `<build>/build/bin/<Config>/Player.exe [--project <dir>] [scene.json] [--vulkan | --opengl] [--key value ...]`
- `<build>/build/bin/<Config>/AssetCooker.exe validate Exported`

Tests: `scripts\win-build.cmd x64-relwithdebinfo-tests --test` (or `ctest --preset x64-relwithdebinfo-tests`).

### Shipping a Game & Packaging Engine Releases

- **Shipping a game from the Editor or Hub:** Use *File > Build Settings > Build* in the Editor
  (for C++ title builds, [ADR-008](docs/adr/ADR-008-editor-produces-the-player.md)) or **Export**
  on any project card in Cat Splat Hub (for source-free projects). A headless CMake install is
  `cmake --install out/build/x64-release --config Release --prefix dist/`.
- **Packaging redistributable Hub, Engine, and sample releases:** Configure with
  `-DCSE_TITLE=NONE -DCSE_REDISTRIBUTABLE=ON` and run `scripts/package_dist.py` (automated for
  Windows + Linux x64 in `.github/workflows/release.yml`; see
  [ADR-027](docs/adr/ADR-027-standalone-hub-engine-distribution.md)).

## Contributing

Contributions are welcome. [Contributing](docs/wiki/Contributing.md) covers the change loop, the
checks a pull request has to pass, and [recipes](docs/wiki/Recipes.md) for common changes.

## License

MIT — see [LICENSE.txt](LICENSE.txt).
