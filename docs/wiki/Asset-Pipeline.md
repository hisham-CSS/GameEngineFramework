# Asset pipeline

Verified: 2026-12-21 @ 5a3a55d

How a file becomes something on screen, and what each stage between the two really does today. There are two paths. The **live path** stages source files next to the executables (or packs them into `game.pak`, which the `Player` mounts through `VirtualFileSystem::Global()`) and decodes them with Assimp and stb at load time; the editor, the Player and both exporters use it. The **cooked binary formats** (`.cmesh`, `.ctex`, `asset_manifest.json`) are implemented in the library and `AssetCooker`, while runtime `.pak` mounting and VFS loading are active in shipped `Player` builds.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    subgraph live["Live path: what runs"]
        src["Source assets<br/>Editor/src/Exported<br/>Games/UntitledFighter/Assets"]
        stage["runtime_assets target"]
        run["Exported/ or game.pak<br/>beside the exe"]
        index["AssetIndex<br/>what exists"]
        am["AssetManager"]
        decode["Model::Decode<br/>Assimp, stb, meshoptimizer"]
        model["Model<br/>GPU-ready"]
        src --> stage --> run
        run --> index
        run --> am --> decode --> model
    end
    subgraph cooked["Cooked & pak pipeline"]
        db["AssetDatabase<br/>GUIDs"]
        cook["CookAssetTree"]
        files[".cmesh .ctex<br/>asset_manifest.json"]
        pak["game.pak"]
        vfs["VirtualFileSystem::Global"]
        db --> cook --> files --> pak --> vfs
    end
    run -. "AssetCooker / Export" .-> db
    vfs -. "Player mount" .-> am
```

## What is really used

| Stage | Editor | Player | Exporters | AssetCooker |
| --- | --- | --- | --- | --- |
| Staged loose `Exported/` | yes | yes (overrides `game.pak` when present) | optional when `game.pak` is packed | input |
| `AssetIndex` | Assets panel | no | no | `validate` |
| `.import` sidecars | Inspector edits `maxDimension` | no | stripped | `validate` and `cook` read them |
| `AssetManager` | yes | yes | no | no |
| `Model::Decode` | yes | yes (loose or via VFS) | no | yes |
| `AssetDatabase` (GUIDs) | no | no | preserves GUIDs when packing `game.pak` | `cook`, `pack` |
| `.cmesh`, `.ctex` | no | no | no | written by `cook`; library readers support VFS |
| `.mat` | Material Editor panel | yes (loose or via VFS) | copied or packed into `game.pak` | copied as a file |
| `.pak` | no | **mounted at startup** (`MountDefaultGamePak`) | hardware export writes licence-clean `game.pak` | `pack` |
| `VirtualFileSystem` | no | yes (`VirtualFileSystem::Global()`) | no | tests |

Shipped bundles can run from loose `Exported/`, from `game.pak` alone, or from both together (loose files win at priority 10 over `game.pak` at priority 0). See [Build and export](Build-and-Export.md).

## Where the code is

| File | Role |
| --- | --- |
| `cmake/stage_runtime_assets.cmake` | Copies source trees into the runtime `Exported/` |
| `Engine/src/assets/AssetIndex.cpp` | Cached directory tree for the editor and validator |
| `Engine/src/assets/ImportSettings.cpp` | `.import` sidecars |
| `Engine/src/core/AssetManager.cpp` | Model cache, synchronous and asynchronous loads |
| `Engine/src/core/Model.cpp` | Decode (worker) and finalize (main thread) |
| `Engine/src/assets/AssetValidator.cpp` | The checks behind `validate` |
| `Engine/src/assets/AssetGuid.h`, `Engine/src/assets/AssetDatabase.cpp` | Asset identity |
| `Engine/src/assets/CookedAssets.cpp` | `.cmesh`, `.ctex`, `.mat`, tree cook |
| `Engine/src/assets/VFS.cpp` | `.pak` reader and writer, virtual file system |
| `Cooker/src/CookerMain.cpp` | The `AssetCooker` command line |

Signatures are in the [Assets API](API-Assets.md). Everyday usage of the live path is in the manual: [Assets](../manual/assets.md).

## Stage 1: source to runtime directory

The engine opens paths like `Exported/Model/cube.obj` relative to its working directory. The `runtime_assets` build target assembles that directory from one or more roots, in order.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    engine["Editor/src/Exported"] --> merge["stage_runtime_assets.cmake<br/>later root wins"]
    title["Games/UntitledFighter/Assets"] --> merge
    merge --> sub{"Subdirectory or<br/>top-level .json?"}
    sub -- subdirectory --> mirror["Mirrored every build<br/>files gone from every<br/>root are deleted"]
    sub -- "top-level .json" --> seed["Copied only if missing<br/>the editor writes these"]
    mirror --> out["build/bin/CONFIG/Exported"]
    seed --> out
```

- An override (one path in two roots) is allowed and printed as `[stage] OVERRIDE`.
- An edited source `scene.json` does **not** reach a build tree that already has one. The script prints `[stage] KEEPING`. Delete the staged copy and rebuild.
- `.import` files that exist only in the staged tree survive the mirror.

Source asset layout:

| Directory | Contents |
| --- | --- |
| `Editor/src/Exported/Model` | Demo models and textures |
| `Editor/src/Exported/Shaders` | GLSL and Slang sources, compiled at run time |
| `Editor/src/Exported/Scripts` | Demo C# scripts |
| `Editor/src/Exported/UI`, `Editor/src/Exported/Fonts`, `Editor/src/Exported/Env`, `Editor/src/Exported/Icon`, `Editor/src/Exported/Layouts` | UI documents, font, environment maps, icon, editor layout |
| `Editor/src/Exported/*.json` | Scenes and `project.json` |
| `Games/UntitledFighter/Assets/Characters` | Fighter data and its model |
| `Games/UntitledFighter/Assets/UntitledFighter` | Stage, menus, look, replays |

## Stage 2: finding files

`AssetIndex` keeps a cached tree of the root and rescans at most every 2 seconds. The editor passes a `JobSystem` so the disk walk runs on a worker. The tree classifies files by extension: `.obj`, `.gltf` and `.glb` are models; any `.json` other than `project.json` is a scene; `.slang` is `Other`, although the Assets panel labels it as a shader itself.

`AssetIndex` and `AssetDatabase` are separate and do not share a classifier. `AssetDatabase` calls `.fbx` a model and knows prefabs, scripts, audio and fonts. A file can therefore be a model to `cook` and unknown to `validate`.

## Stage 3: import settings

`foo.png` may have `foo.png.import` beside it, a small JSON file. This is the engine's equivalent of a `.meta` file.

| Field | Who honours it |
| --- | --- |
| `maxDimension` | `validate` warns, `cook` downscales. The live loader ignores it |
| `sRGB` | `cook` records it in the `.ctex` header. The live loader picks colour space by material slot |
| `guid` | `AssetDatabase::Scan` reads it |
| `textureFormat` | Nothing. It is loaded and saved only |

No tool assigns GUIDs: every caller of `Scan` outside the tests passes `writeMissingSidecars = false`. The repository contains no `.import` files.

## Stage 4: loading a model

Loading is split in two so that slow work can leave the main thread. **Decode** touches no OpenGL and produces a plain `ModelCPUData`. **Finalize** is the `Model(ModelCPUData&&)` constructor and must run with the GL context current.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    path["path"] --> assimp["Assimp ReadFile<br/>triangulate, join<br/>vertices, normals,<br/>tangents, validate, flip UVs"]
    assimp --> ok{"Complete scene?"}
    ok -- no --> bad["valid = false"]
    ok -- yes --> mats["Materials and texture slots<br/>stb decode to RGBA8"]
    mats --> skel["buildSkeleton<br/>at most 128 joints"]
    skel --> clips["buildClips<br/>60 Hz grid check"]
    clips --> err{"importError?"}
    err -- yes --> bad
    err -- no --> meshes["collectMeshes<br/>bake node<br/>transforms, skin<br/>weights,<br/>LOD indices"]
    meshes --> bounds["computePoseBounds"]
    bounds --> cpu["ModelCPUData, valid = true"]
    cpu --> fin["finalize_, main thread<br/>textures, materials,<br/>VAO, VBO, EBO"]
    bad --> fin
    fin --> m["Model<br/>no meshes on failure"]
```

A failed load never throws and never returns null. Test `model->Meshes().empty()`.

Textures inside a `.glb` or a data URI are decoded too and keyed as `model.glb#embedded:*0`. Their pixels also stay in a process-wide CPU map for the Vulkan renderer to upload from.

### Synchronous and asynchronous

`GetModel` does both halves inline and blocks. `RequestModel` returns a handle at once:

```mermaid
sequenceDiagram
    participant Main as Main thread
    participant AM as AssetManager
    participant W as JobSystem worker
    Main->>AM: RequestModel(jobs, path)
    alt already loaded
        AM-->>Main: handle, state Live
    else same path in flight
        AM-->>Main: the same handle
    else new
        AM->>AM: queue, at most 2 decodes at once
        AM->>W: submit Decode
        AM-->>Main: handle, state Queued or Decoding
        W->>W: Model::Decode
        Main->>Main: pumpCompletions(2 ms), once per frame
        Main->>AM: finalize on the main thread
        AM->>AM: cache model, start next queued load
        AM-->>Main: handle now Live or Failed
    end
```

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Queued : RequestModel, cache miss
    [*] --> Live : cached model has meshes
    [*] --> Failed : cached model is empty
    Queued --> Decoding : a slot is free
    Decoding --> Live : finalize produced meshes
    Decoding --> Failed : import failed
    Live --> [*]
    Failed --> [*]
```

| Caller | Style |
| --- | --- |
| Dropping, spawning or assigning a model in the editor | asynchronous |
| `SceneLoader::RequestSwapAsync` prewarming a scene's models | asynchronous |
| `SceneSerializer`, prefab instantiation, undo restore, Inspector **Load** | synchronous |
| The fighter's model | synchronous |

The cache holds weak references. A model is unloaded when its last user drops it. The OpenGL texture cache under it is a plain map that never evicts.

## Stage 5: validate, cook, pack

`AssetCooker` is a headless executable that links the engine and never creates a GL context. A malformed asset therefore crashes the tool, not the editor.

| Command | Does |
| --- | --- |
| `AssetCooker validate <assetRoot>` | Decodes every model in parallel, checks every texture, writes nothing |
| `AssetCooker cook <assetRoot> <outDir> [--profile desktop\|handheld\|web]` | Writes the cooked tree |
| `AssetCooker pack <cookedDir> <out.pak>` | Archives a directory |

### Protocol

Results go to stdout, one per line. Engine logs go to stderr. The `<path>: <reason>` shape is `validate`'s; an `ERR` line from `cook` is a free-text message.

```
WARN <path>: <reason>
ERR  <path>: <reason>
DONE models=<n> textures=<n> warnings=<n> errors=<n>                                     validate
DONE cooked_models=<n> cooked_textures=<n> copied=<n> errors=<n> profile=<name>          cook
DONE entries=<n> pak=<path>                                                              pack
```

| Exit code | Meaning |
| --- | --- |
| 0 | Success. Warnings do not fail |
| 1 | An asset or the output failed |
| 2 | Bad usage, or the input directory does not exist |

Exit 2 for a missing root matters: a mistyped path would otherwise check nothing and pass.

Only `validate` has callers: the Assets panel's **Validate** button and the bundle check in `Engine/src/core/BuildPipeline.cpp`. Nothing runs `cook` or `pack` for you.

### What cook writes

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    scan["AssetDatabase::Scan"] --> kind{"Kind"}
    kind -- Model --> m["Model::Decode<br/>hero.gltf.cmesh"]
    kind -- "Texture, not .hdr" --> t["stb decode, downscale<br/>tile.png.ctex"]
    kind -- "anything else" --> c["Copied unchanged"]
    m --> man["asset_manifest.json"]
    t --> man
    c --> man
```

Cooked names append to the full source name, so `a.png` and `a.jpg` cannot collide. Scenes are copied unchanged and still name the source `.gltf` or `.obj`.

| Profile | Format tag | Max texture side |
| --- | --- | --- |
| `desktop`, and any unknown name | BC7 | from `.import` only |
| `handheld` | BC7 | 1024, or `.import` if smaller |
| `web` | BasisU | 1024, or `.import` if smaller |

**No texture is compressed.** There is no block encoder in the code. Every `.ctex` holds RGBA8 pixels and the tag names a format it is not in. A loader that trusted the tag would read garbage.

## Binary formats

All integers and floats are native (little-endian on every supported platform). A string is a `u32` byte length followed by that many bytes, with no terminator. Every reader checks magic and version and refuses any other version.

### .cmesh, magic CSMS, version 1

A whole `ModelCPUData`: loading it needs neither Assimp nor meshoptimizer.

| Order | Field | Type |
| --- | --- | --- |
| 1 | magic, version | 4 bytes, `u32` |
| 2 | source path, directory | 2 strings |
| 3 | pose bounds min, max, valid | 2 x `vec3`, `u8` |
| 4 | texture count, then each texture | `u32` |
| 5 | material count, then each material | `u32` |
| 6 | mesh count, then each mesh | `u32` |
| 7 | joint count, then each joint | `u32` |
| 8 | clip count, then each clip | `u32` |

| Record | Contents, in order |
| --- | --- |
| Texture | key string, file string, width `i32`, height `i32`, flags `u8` (1 = sRGB, 2 = decoded), byte count `u32`, RGBA8 pixels |
| Material | name string; base colour `vec3`; metallic, roughness, AO `f32`; emissive `vec3`; alpha mode `u8`; opacity, alpha cutoff `f32`; double sided `u8`; shading model `u8`; toon bands `i32`; toon specular strength, specular size, rim `f32`; six texture indices `i32` (albedo, normal, metallic, roughness, AO, emissive), -1 for none |
| Mesh | material index `i32`; vertex count `u32` and vertices of 56 bytes; index count `u32` and `u32` indices; for each of 3 LOD levels a count `u32` and `u32` indices; skin count `u32`, then that many `ivec4` joints, then that many `vec4` weights |
| Vertex | position, normal `vec3`; UV `vec2`; tangent, bitangent `vec3` |
| Joint | name string, parent `i32`, local bind `mat4`, inverse bind `mat4` |
| Clip | name string, frames `u32`, joints `u32`, matrix count `u32`, `mat4` per frame per joint |

Vertices are a raw copy of the C++ `Vertex` struct. **Changing `Vertex` changes the format** without changing the version, so bump `kMeshVersion` yourself.

### .ctex, magic CSTX, version 1

| Offset | Field | Type |
| --- | --- | --- |
| 0 | magic | 4 bytes |
| 4 | version | `u32` |
| 8 | width | `u32` |
| 12 | height | `u32` |
| 16 | channels | `u8`, always 4 from the cooker |
| 17 | sRGB | `u8` |
| 18 | format tag | `u8`, a `CookedTextureFormat` |
| 19 | byte count | `u32` |
| 23 | pixels | RGBA8, one mip level |

Rows are stored top first. `Model::Decode` flips images as it loads them, so a future loader must account for the difference.

### .pak, magic CSPK, version 1

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    h["Header, 20 bytes<br/>magic, version,<br/>count, tocOffset"] --> p["Payloads<br/>back to back, uncompressed"]
    p --> toc["Table of contents<br/>one entry per file"]
    h -. "tocOffset" .-> toc
    toc -. "offset, size" .-> p
```

| Part | Fields |
| --- | --- |
| Header | magic 4 bytes, version `u32`, entry count `u32`, table offset `u64` |
| Table entry | path length `u32`, path bytes (at most 4096), GUID high `u64`, GUID low `u64`, payload offset `u64`, payload size `u64`, FNV-1a 64 of the payload `u64` |

The hash catches corruption, not tampering. Paths are relative to the packed directory: packing `Exported/` yields `Model/cube.obj`, **not** `Exported/Model/cube.obj`, which is the spelling the engine and scenes use.

### .mat, JSON

Not binary. A material's scalars, a shader path and six texture paths. The Material Editor panel loads, saves and applies it to an entity as a per-slot override. No scene, model or loader refers to a `.mat` file, and `shaderPath` is stored without effect. Applying texture paths changes Vulkan only: OpenGL draws from texture ids, which applying does not touch.

### asset_manifest.json

`profile`, `defaultTextureFormat`, and an `assets` array of `guid`, `source`, `cooked`, `kind`. Nothing reads it.

## The virtual file system

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    q["ReadBytes(path)"] --> norm["Normalise slashes<br/>reject .., drive<br/>letters, absolute paths"]
    norm --> loop["Mounts, highest<br/>priority first"]
    loop --> has{"Mount has the path?"}
    has -- no --> loop
    has -- "yes, directory" --> disk["Read the file"]
    has -- "yes, pak" --> check["Read and check the hash"]
    check -- "hash wrong" --> fail["false, no fallback"]
    check -- ok --> done["bytes"]
    disk --> done
```

A patch is a higher-priority mount. `Player` calls `VirtualFileSystem::Global().MountDefaultGamePak()` before loading `ProjectSettings`, mounting `game.pak` under `"Exported"` at priority 0 and any loose `Exported/` directory at priority 10. Direct-memory loaders (`ProjectSettings`, `SceneSerializer`, `Shader`, `ShaderCompiler`, `Font`, `UIMarkup`, `UIStyleSheet`, `UITextureCache`, `ScriptWorld`, `IBLBaker`, `VulkanRayTracingRenderer`, `MaterialAsset`, `CookedMeshIO`, `CookedTextureIO`) read straight from `VirtualFileSystem::Global()`, while disk-path APIs (`Model::Decode`, `CSharpProject`, `MiniaudioBackend`, `Application::ResolveAssetPath`) materialize pak entries into a private temporary cache cleaned up by `ClearMounts()`.

## Limits and gotchas

- **Paths are lowercased in the model cache.** On a case-sensitive file system, two models whose paths differ only by case share one cache entry.
- **`ReloadModel` keeps old textures.** The texture cache is keyed by path and never cleared, so a changed image needs a restart. Nothing in the repository calls `ReloadModel`.
- **GUIDs do not survive `AssetCooker cook`.** Cooking drops `.import` files, and `pack` then derives each GUID from the cooked path. `ExportHardwarePackage` preserves sidecar GUIDs directly from the project's `Exported/` tree when writing `game.pak`.
- **Changing Max Dimension erases the rest of a sidecar.** The Inspector saves a fresh `ImportSettings`, so `guid`, `textureFormat` and `sRGB` return to defaults.
- **Cooking is serial** and re-cooks everything. The `JobSystem` argument is unused.
- **Do not cook into a directory inside the asset root.** The next run would treat the output as input.
- **`.dds` and `.ktx2` fail to cook.** They classify as textures and stb cannot read them.
- **Corrupt cooked files can throw.** The readers check lengths before copying, but allocate from counts in the file first.

## Changing this system

| To change | Touch | Tests |
| --- | --- | --- |
| A new source format in the editor | `classify()` in `Engine/src/assets/AssetIndex.cpp` | `tests/test_asset_index.cpp` |
| Import behaviour | `Engine/src/core/Model.cpp` | `tests/test_model_decode.cpp` and its fixtures |
| Async loading | `Engine/src/core/AssetManager.cpp` | `tests/test_asset_manager_async.cpp` |
| A validation rule | `Engine/src/assets/AssetValidator.cpp` | `tests/test_asset_validator.cpp` |
| An import setting | `Engine/src/assets/ImportSettings.h` and `Engine/src/assets/ImportSettings.cpp`, Inspector | `tests/test_import_settings.cpp` |
| Cooked formats, paks, GUIDs | `Engine/src/assets/CookedAssets.cpp`, `Engine/src/assets/VFS.cpp` | `tests/test_cooked_assets.cpp` |
| Staging | `cmake/stage_runtime_assets.cmake` | no test of its own; the test build stages through the same script and `tests/test_stage_asset.cpp` reads the result |

`CookAssetTree` and the `cook` and `pack` commands have no test. The tests cover the readers and writers beneath them.

Invariants:

1. `Model::Decode` runs on workers: no OpenGL, no registry, no shared mutable state.
2. Only the main thread touches the texture cache, async handles and `Model` constructors.
3. `validate` fails closed and keeps its line format, because the editor and the build read it.
4. Bump a format's version constant whenever its bytes change.
5. Every committed model directory carries a `CREDITS.md` ([ADR-019](../adr/ADR-019-placeholders-through-blender.md)). `Player/unshipped_assets.txt` lists what must not ship; the CMake install, `ExportHardwarePackage`, `PackageHardwareBuild`, and `HubModel::ExportProjectPackage` all obey it.

## Related pages

- [Assets API](API-Assets.md)
- [Animation](Animation.md): skeletons and clips after decode
- [Build and export](Build-and-Export.md)
- [Assets manual](../manual/assets.md) and [Art pipeline manual](../manual/art-pipeline.md)
- [Staging rule](../manual/scenes-and-shipping.md#the-staging-rule)
