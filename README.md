# Cat Splat Engine

Verified: 2026-12-21 @ 5a3a55d

A C++17 **game engine, editor and runtime** with C# scripting, on a CMake + vcpkg build.
It ships an **Engine** shared library, a dockable ImGui **Editor**, a standalone **Player**,
a headless **AssetCooker**, and **Cat Splat Hub**, a launcher that creates and opens projects.

![The editor running on Vulkan with the sample platformer open](docs/wiki/images/editor-vulkan.jpg)

There are two renderers over one scene, chosen with `--opengl` or `--vulkan`. The OpenGL 3.3
one is a chain of raster passes: cascaded shadows, PBR and image-based lighting, sorted
transparency, bloom, tonemapping and post effects, with toon shading and quality tiers. The
Vulkan 1.3 one ray traces the same scene and needs a GPU with ray queries.

On top sits the game layer: an EnTT ECS, versioned scene files, prefabs, an animation state
machine, physics (Jolt, PhysX or built-in), scripting (C#, Lua or WebAssembly) and audio, each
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
not EnTT, not Lua — enforced at configure time rather than by convention, because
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
- **Jolt** and **PhysX** — physics backends (PhysX is Windows-only) · **Lua** + **sol2** — scripting
- **Vulkan headers and loader**, **Slang** — the ray tracing renderer and its shader compiler
- **miniaudio** — audio backend · **yoga** — flexbox layout for the in-game UI · **pugixml** — `.cxml` parsing

Three things come from elsewhere. **GoogleTest** and the **Wasmtime** C API are downloaded by
CMake, so the first configure needs network access. **NVRHI** is a submodule. The **.NET 10
SDK** must be installed for C# scripting.

The physics, scripting and Vulkan backends are optional libraries. Each is left out if its
dependency is absent, so a minimal build still runs.

## Building the Project

### Prerequisites

- **CMake** 3.21+, **Ninja**
- **vcpkg** (manifest mode)
- A **C++17 compiler** — MSVC 2022 (Windows) or gcc ≥ 11 / clang ≥ 14 (Linux)
- **`CSE_VCPKG_ROOT`** set to your vcpkg checkout. The committed CMake presets read it — this
  is **per machine** (it is not, and can't be, stored in the repo).

### Windows

Set `CSE_VCPKG_ROOT` once (then restart the shell / Visual Studio so it's picked up):

```bash
setx CSE_VCPKG_ROOT C:\path\to\vcpkg
```

Then build with the committed presets:

```bash
git clone --recursive https://github.com/hisham-CSS/GameEngineFramework
cd GameEngineFramework
cmake --preset x64-relwithdebinfo
cmake --build --preset x64-relwithdebinfo
```

**`--recursive` matters.** `ThirdParty/GekkoNet` and `ThirdParty/nvrhi` are pinned submodules.
Without GekkoNet, configure stops with a message telling you to run
`git submodule update --init --recursive` — which is the fix if you already cloned.

Visual Studio users can open the folder directly and pick a preset from the configuration
dropdown — `CMakePresets.json` provides `x64-debug` / `x64-release` / `x64-relwithdebinfo`
(tests off) plus `x64-relwithdebinfo-tests`. Without setting `CSE_VCPKG_ROOT` first, configure
fails with `Could not find toolchain file`. (To skip the variable, pass the toolchain by hand
instead: `cmake -B build -S . -G Ninja -DCMAKE_TOOLCHAIN_FILE=[vcpkg]/scripts/buildsystems/vcpkg.cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo`.)

### Linux

See **[docs/manual/getting-started.md](docs/manual/getting-started.md#building-on-linux)** — in short, install the GLFW X11 dev
packages, export `VCPKG_ROOT`, and run:

```bash
scripts/linux-build.sh
```

### Running

Executables share one output directory, so a scene saved in the Editor is immediately
runnable in the Player. `<build>` is your configure output dir — `out/build/<preset>` for a
preset build (e.g. `out/build/x64-relwithdebinfo`), or `build` for the manual/Linux commands
above:

- `<build>/build/bin/<Config>/Launcher.exe` — Cat Splat Hub
- `<build>/build/bin/<Config>/Editor.exe [--project <dir>] [--vulkan | --opengl]`
- `<build>/build/bin/<Config>/Player.exe [scene.json] [--vulkan | --opengl] [--key value ...]` (with no scene it boots the linked title's menu; the `--key value` pairs are a linked title's — the fighter's Versus lobby reads `--slot`, `--port` and `--peer`)
- `<build>/build/bin/<Config>/AssetCooker.exe validate Exported`

Tests: `ctest --preset x64-relwithdebinfo-tests` (or `ctest --test-dir <build>`, or run the
`test_*` executables directly).

### Shipping a build

**The editor produces the player**: *File > Build Settings > Build*, in the same
configuration you authored in. It is the only entry point, and it refuses a build
whose scene list is empty, whose startup scene fails validation, or whose
configuration is not the one this tree was generated for
([ADR-008](docs/adr/ADR-008-editor-produces-the-player.md)). There is no `cpack`
and no `package` target; both existed, both skipped those checks, and `cpack` on a
tree the editor had never saved in shipped the wrong content and exited 0.

A headless release job is one line, because it is what the Build action runs:

```bash
cmake --install out/build/x64-release --config Release --prefix dist/
```

## Contributing

Contributions are welcome. [Contributing](docs/wiki/Contributing.md) covers the change loop, the
checks a pull request has to pass, and [recipes](docs/wiki/Recipes.md) for common changes.

## License

MIT — see [LICENSE.txt](LICENSE.txt).
