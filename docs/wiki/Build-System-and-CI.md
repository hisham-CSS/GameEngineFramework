# Build system and CI

Verified: 2026-12-21 @ 5a3a55d

How the build is put together, what gets copied where, and what CI checks. For step-by-step setup, use [Getting started](../manual/getting-started.md).

## What you need

| Tool | Why | If it is missing |
|---|---|---|
| Visual Studio 2022, or gcc 11+ / clang 14+ | C++17 | No build |
| CMake 3.21+ and Ninja | The presets | No build |
| vcpkg, with `CSE_VCPKG_ROOT` pointing at it | Every C++ dependency | `Could not find toolchain file` |
| Submodules (`git submodule update --init --recursive`) | `GekkoNet`, `nvrhi` | Configure stops for GekkoNet. Without `nvrhi` the Vulkan backend is left out silently. |
| .NET 10 SDK | C# scripting | The C# backend is left out |
| Network access on first configure | GoogleTest and the Wasmtime C API are downloaded | Configure fails |
| A Vulkan 1.3 GPU with ray queries | Running the Vulkan path | OpenGL still works |

## Configure to run

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Preset["CMakePresets.json"] --> Conf["cmake --preset"]
    Vcpkg["vcpkg.json"] --> Conf
    Conf -->|"finds SDKs"| Gate{"Boundary checks"}
    Gate -->|"violation"| Stop["FATAL_ERROR"]
    Gate -->|"ok"| Build["cmake --build"]
    Build --> Exe["executables"]
    Build --> RA["runtime_assets<br/>copies Exported/"]
    Build --> RD["app_runtime_deps<br/>copies DLLs"]
    Exe --> Bin["build/bin/CONFIG"]
    RA --> Bin
    RD --> Bin
```

| Preset | Configuration | Tests |
|---|---|---|
| `x64-debug` | Debug | off |
| `x64-release` | Release | off |
| `x64-relwithdebinfo` | RelWithDebInfo | off |
| `x64-relwithdebinfo-tests` | RelWithDebInfo | on |

The presets are Windows only. On Linux use `scripts/linux-build.sh`, which reads `VCPKG_ROOT`.

Tests are off in the application presets because Visual Studio lists every executable target as a start-up item, and nothing can filter that list.

## One copier per directory

All the programs link into one `build/bin/<CONFIG>` folder. When each executable copied its own DLLs there, parallel links collided and CI failed at random. So there is exactly one target that copies assets (`runtime_assets`) and one that copies DLLs (`app_runtime_deps`). Tests have their own pair of steps for their own folder. If you need another file beside the executables, extend one of those. Do not add a `POST_BUILD` copy.

`cmake/stage_runtime_assets.cmake` explains the asset rules, and [Repository map](Repository-Map.md#the-three-copies-of-an-asset) shows the result.

## Composing a title into the hosts

The root `CMakeLists.txt` is the only file that knows a title exists. Linking a title's library also turns on the matching hook, because the library carries the macro as an interface definition.

| Hook the host declares | Macro | Library that defines it | Linked by |
|---|---|---|---|
| `editor::RegisterTitlePanels` | `CSE_EDITOR_TITLE_PANELS` | `UntitledFighterEditor` | `Editor` |
| `MyCoreEngine::RegisterTitleGameModes` | `CSE_HOST_TITLE_MODES` | `UntitledFighterModes` | `Editor`, both players |
| `MyCoreEngine::TitleFrontEndScene` | `CSE_HOST_TITLE_FRONT_END` | `UntitledFighterFrontEnd` | both players |

Remove `add_subdirectory(Games/UntitledFighter)` and a general engine is left.

## CI

`.github/workflows/ci.yml` runs on every pull request and on pushes to `master`. A push to any other branch runs nothing until it has a pull request.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TB
    PR["pull request or<br/>push to master"] --> A
    PR --> B
    PR --> C
    PR --> D
    subgraph A["Determinism · FP flag gate (seconds)"]
        A1["check_determinism_flags.py"] --> A2["check_docs.py"] --> A4["wiki.py check"] --> A3["check_clips.py"]
    end
    subgraph B["Windows · build + test"]
        B1["build everything with tests"] --> B2["dotnet build of the SDK"] --> B3["flag gate on generated files"] --> B4["ctest without perf and gl"] --> B5["Release build"]
    end
    subgraph C["Windows · GL tests"]
        C1["build tests"] --> C2["Mesa llvmpipe"] --> C3["ctest -L gl"]
    end
    subgraph D["Linux · compiles"]
        D1["gcc build"] --> D2["ctest without perf and gl"] --> D3["compare the golden hash"]
    end
```

All four jobs are required. Their names are what branch protection matches on, so renaming a job is a repository settings change too.

**What CI does not see.** The runners have no ray tracing GPU, so the four Vulkan tests skip there. Run them on your own machine when you touch `Engine/src/rhi/`. The `perf` test is excluded everywhere because a shared runner cannot measure it.

## The gates you can run in seconds

```bash
python scripts/check_determinism_flags.py
python scripts/check_docs.py
python scripts/wiki.py check
```

Each also has a self-test that proves it can fail: `--self-test` for the first two, `python scripts/wiki.py self-test` for the third.

## Related pages

- [Testing](Testing.md), [Contributing](Contributing.md)
- [Build and export](Build-and-Export.md) for shipping a game
- [Backend seams](Backend-Seams.md#compile-time-switches) for the CMake options
