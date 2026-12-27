# Assets API

Verified: 2026-12-21 @ 5a3a55d

Reference for finding, loading, validating, identifying, cooking and archiving assets. [Asset pipeline](Asset-Pipeline.md) shows how the parts connect and which of them the shipped applications use. Everything is in namespace `MyCoreEngine` and included by `Engine/include/Engine.h`.

| Area | Used by the running editor or Player |
| --- | --- |
| [AssetManager](#assetmanager), [Model decoding](#model-decoding) | yes, both |
| [AssetIndex](#assetindex), [ImportSettings](#importsettings), [MaterialAsset](#materialasset) | editor only |
| [Validation](#validation) | through the `AssetCooker` process |
| [AssetGuid](#assetguid), [AssetDatabase](#assetdatabase), [cooked files](#cookedmeshio-and-cookedtextureio) | `AssetCooker`, export packing and tests (`CookedMeshIO` / `CookedTextureIO` / `MaterialAsset` also read from `VirtualFileSystem::Global()`) |
| [paks](#pakwriter-and-pakreader), [VirtualFileSystem](#virtualfilesystem) | yes: `Player` mounts `game.pak` at startup and Engine loaders fall back to `VirtualFileSystem::Global()` |

## AssetManager

Loads models and shares them by path. The editor and the Player each own one and pass it to whatever loads scenes. Main thread only: loading creates GL objects.

**Header:** `Engine/src/core/AssetManager.h`

| Method | Description |
| --- | --- |
| `std::shared_ptr<Model> GetModel(const std::string& path, bool gamma = false)` | The cached model, or a blocking load. Never null. On failure the model has no meshes, and that empty model is cached while someone holds it. `gamma` has no effect |
| `ModelRequestHandle RequestModel(JobSystem& jobs, const std::string& path, bool gamma = false)` | Starts a background load and returns at once. A cached model comes back already settled; a path in flight returns the same handle. `jobs` must outlive the request |
| `std::size_t pendingRequests() const` | Queued plus decoding |
| `std::size_t inFlightDecodes() const` | Decoding now |
| `static constexpr std::size_t kMaxConcurrentDecodes` | 2. Bounds the decoded pixels held in memory |
| `std::shared_ptr<Model> ReloadModel(const std::string& path, bool gamma = false)` | Loads again and replaces the cache entry. Existing holders keep the old model. Textures already uploaded are reused, not re-read |
| `void GarbageCollect()` | Drops expired cache entries. Frees only map nodes; models free themselves |
| `void Clear()` | Forgets everything. Models still held stay alive; loads in flight finish but are not cached |

Paths are compared lowercased with forward slashes.

### ModelRequest

Poll it from the main loop. It changes only inside `JobSystem::pumpCompletions`, which `Application::RunLoop` calls once per frame.

| Symbol | Description |
| --- | --- |
| `LoadState ModelRequest::state` | See below |
| `std::shared_ptr<Model> ModelRequest::model` | Set once settled. Null only if memory ran out |
| `std::string ModelRequest::path` | As requested |
| `using ModelRequestHandle` | `std::shared_ptr<ModelRequest>` |
| `LoadState::Queued` | Waiting for a decode slot |
| `LoadState::Decoding` | On a worker, or waiting to be finalized |
| `LoadState::Live` | Ready to draw |
| `LoadState::Failed` | Settled with no meshes |

```cpp
using State = MyCoreEngine::AssetManager::LoadState;
auto req = assets.RequestModel(jobs, "Exported/Model/cube.obj");

// once per frame:
if (req->state == State::Live) {
    registry.emplace_or_replace<ModelComponent>(e, ModelComponent{ req->model });
    registry.emplace_or_replace<AABB>(e, generateAABB(*req->model));
} else if (req->state == State::Failed) {
    // report req->path
}
```

## Model decoding

The two halves of a load, for tools and custom loaders. Drawing and mesh members are covered by [Rendering API](API-Rendering.md).

**Header:** `Engine/src/core/Model.h`

| Symbol | Description |
| --- | --- |
| `static ModelCPUData Model::Decode(const std::string& path, bool gamma = false, const std::unordered_set<std::string>* skipDecodeKeys = nullptr)` | **Any thread, no GL.** Parses the file into plain data. Never throws for a bad file: check `valid`. Textures whose keys are in the skip set are recorded without pixels |
| `static std::unordered_set<std::string> Model::CachedTextureKeys()` | Main thread. Snapshot of uploaded textures, for the skip set |
| `explicit Model(ModelCPUData&& cpu)` | **Main thread, GL current.** Uploads. Invalid data gives an empty model |
| `explicit Model(const std::string& path, bool gamma = false)` | Both halves, blocking |
| `static bool Model::FindEmbeddedTextureRGBA(const std::string& virtualPath, int& outWidth, int& outHeight, std::vector<unsigned char>& outRgba)` | Any thread. Copies out an image that was embedded in a glTF, by its `#embedded:` path. False if unknown |

### ModelCPUData

| Field | Description |
| --- | --- |
| `bool ModelCPUData::valid` | The import succeeded |
| `std::string ModelCPUData::importError` | Reason, when the engine rather than Assimp refused: too many joints, or a clip off the 60 Hz grid. Otherwise empty |
| `std::vector<MeshData> meshes` | Vertices, indices, LOD indices, material index, skin |
| `std::vector<MaterialData> materials` | Scalars plus indices into `textures`, -1 for none |
| `std::vector<TextureData> textures` | RGBA8 pixels, bottom row first, one per (path, colour space) |
| `Skeleton skeleton` | See [Animation API](API-Animation.md#skeleton) |
| `ClipSet clips` | See [Animation API](API-Animation.md#clip-and-clipset) |
| `PoseBounds poseBounds` | Box containing every frame of every clip |
| `std::string sourcePath` | Normalised path |
| `std::string directory` | Where relative textures are looked up |

```cpp
MyCoreEngine::ModelCPUData cpu = MyCoreEngine::Model::Decode("Exported/Model/platformer_hero.gltf");
if (!cpu.valid)
    std::fprintf(stderr, "refused: %s\n", cpu.importError.c_str());
```

## AssetIndex

A cached tree of what exists on disk, for browsing. Main thread only.

**Header:** `Engine/src/assets/AssetIndex.h`

| Method | Description |
| --- | --- |
| `explicit AssetIndex(std::string root = "Exported")` | Does not scan. The first `tick` does |
| `void tick(float dt, JobSystem* jobs = nullptr)` | Call every frame. Rescans when the interval has passed. With `jobs` the walk runs on a worker and the result lands in a later completion pump; the index must outlive it |
| `void forceRescan()` | Rescan on the next `tick` |
| `void setRescanInterval(float seconds)` | Minimum 0.1 |
| `float rescanInterval() const` | Default 2 |
| `const Node& root() const` | The tree. A rescan that finds changes replaces it, so keep paths, not pointers |
| `std::uint64_t version() const` | Increases only when the tree changed |
| `const Node* find(const std::string& relPath) const` | Lookup by engine-style path, or null |

| Node field | Description |
| --- | --- |
| `std::string Node::name` | File name |
| `std::string Node::relPath` | Path including the root, `Exported/Model/cube.obj` |
| `Kind Node::kind` | See below |
| `std::vector<Node> Node::children` | Directories first, then files, each sorted |

| Kind | Files |
| --- | --- |
| `Kind::Directory` | Directories |
| `Kind::Model` | `.obj` `.gltf` `.glb` |
| `Kind::SceneJson` | `.json`, except `project.json`. Not checked for being a scene |
| `Kind::Texture` | `.png` `.jpg` `.jpeg` `.hdr` `.tga` `.bmp` |
| `Kind::Shader` | `.glsl` only |
| `Kind::Other` | Everything else |

`.import` files, names the active code page cannot represent, and anything 16 levels deep are left out. A missing root is an empty tree.

## ImportSettings

Per-asset settings in a JSON sidecar named `<asset>.import`.

**Header:** `Engine/src/assets/ImportSettings.h`

| Field | Default | Description |
| --- | --- | --- |
| `int maxDimension` | 0 | Largest texture side. 0 is unlimited. Checked by `validate`, applied by `cook` |
| `std::string guid` | empty | Identity, read by `AssetDatabase` |
| `std::string textureFormat` | `Auto` | Stored only. No code acts on it |
| `bool sRGB` | true | Written into the `.ctex` header by `cook` |

| Function | Description |
| --- | --- |
| `std::string ImportSettingsPathFor(const std::string& assetPath)` | Appends `.import` |
| `ImportSettings LoadImportSettings(const std::string& assetPath)` | Takes the **asset** path. Missing or malformed gives defaults |
| `bool SaveImportSettings(const std::string& assetPath, const ImportSettings& s)` | Overwrites the whole file. Load, modify, save, or you lose the other fields |

```cpp
auto s = MyCoreEngine::LoadImportSettings("Exported/Model/white.png");
s.maxDimension = 1024;
MyCoreEngine::SaveImportSettings("Exported/Model/white.png", s);
```

## Validation

What `AssetCooker validate` runs.

**Header:** `Engine/src/assets/AssetValidator.h`

| Symbol | Description |
| --- | --- |
| `AssetValidationReport ValidateAssetTree(const std::string& root, JobSystem& jobs)` | Blocks until every model has decoded. **Pass a pool of your own**: it pumps completions, which must not race the main loop's pump. A missing root reports nothing, so check it first |
| `int AssetValidationReport::modelsChecked` | Count |
| `int AssetValidationReport::texturesChecked` | Count |
| `std::vector<AssetValidationIssue> AssetValidationReport::issues` | Findings |
| `int AssetValidationReport::errorCount() const` | How many are `Err` |
| `Level AssetValidationIssue::level` | `Warn` or `Err` |
| `std::string AssetValidationIssue::path` | The asset, or a directory for a missing licence |
| `std::string AssetValidationIssue::message` | The reason |

The checks are listed in the [manual](../manual/assets.md#what-it-checks).

## AssetGuid

A 128-bit identity.

**Header:** `Engine/src/assets/AssetGuid.h`

| Symbol | Description |
| --- | --- |
| `uint64_t hi`, `uint64_t lo` | The value. Both zero is invalid |
| `constexpr bool IsValid() const` | Not all zero |
| `std::string ToString() const` | Lowercase `8-4-4-4-12` |
| `static bool Parse(const std::string& text, AssetGuid& out)` | 32 hex digits, dashes ignored. False for bad text or the zero GUID |
| `static AssetGuid Generate()` | Random, version 4. Thread-safe |
| `static AssetGuid FromDeterministicSeed(const std::string& seed)` | The same GUID for the same string. Changes if the path does |

`==`, `!=`, `<` and `std::hash` are defined, so it works as a map key.

## AssetDatabase

Maps GUIDs to paths and back for one directory tree. A snapshot: it does not watch the disk. Not thread-safe.

**Header:** `Engine/src/assets/AssetDatabase.h`

| Method | Description |
| --- | --- |
| `bool Scan(const std::string& rootDir, bool writeMissingSidecars = false)` | Replaces the contents. False if the directory is missing. With `true`, creates an `.import` file for every asset that lacks a GUID. With `false`, a missing GUID is derived from the path |
| `void Clear()` | Empties it |
| `const AssetRecord* FindByGuid(const AssetGuid& guid) const` | Record, or null. Valid until the next `Scan` or `Clear` |
| `const AssetRecord* FindByPath(const std::string& relativePath) const` | As above |
| `std::string ResolvePath(const AssetGuid& guid) const` | Path, or empty |
| `AssetGuid ResolveGuid(const std::string& relativePath) const` | GUID, or invalid |
| `bool NotifyMoved(const std::string& oldRelativePath, const std::string& newRelativePath, bool moveSidecarOnDisk = false)` | Records a move you made. Moves the sidecar if asked, never the asset. False if the old path is unknown or the new one is taken |
| `std::vector<AssetRecord> All() const` | Copy of every record, in path order after a scan |
| `std::size_t Count() const` | Number of assets |
| `const std::string& RootDir() const` | The scanned directory |
| `static std::string NormalizeRelativePath(const std::string& p)` | Forward slashes, no leading `./` or `/`. Case is kept |

If two sidecars carry the same GUID, usually because a file was copied with its sidecar, the second in path order gets a new random one. Without `writeMissingSidecars` that is not saved, so it differs on every scan.

### AssetRecord and AssetKind

| Symbol | Description |
| --- | --- |
| `AssetGuid AssetRecord::guid` | Identity |
| `std::string AssetRecord::relativePath` | Relative to the root and without it: `Model/cube.obj` |
| `AssetKind AssetRecord::kind` | From the extension |
| `uint64_t AssetRecord::sizeBytes` | File size at the scan |
| `AssetKind ClassifyAssetKind(const std::string& path)` | By extension, case-insensitive |
| `const char* AssetKindName(AssetKind kind)` | `"Model"` and so on |

| Kind | Extensions |
| --- | --- |
| `AssetKind::Model` | `.obj` `.fbx` `.gltf` `.glb` `.cmesh` |
| `AssetKind::Texture` | `.png` `.jpg` `.jpeg` `.tga` `.bmp` `.hdr` `.dds` `.ktx2` `.ctex` |
| `AssetKind::Shader` | `.glsl` `.vert` `.frag` `.slang` `.hlsl` `.spv` `.cshader` |
| `AssetKind::Material` | `.mat` |
| `AssetKind::Scene` | `.json`, all of them |
| `AssetKind::Prefab` | `.prefab` |
| `AssetKind::Script` | `.cs` `.wasm` |
| `AssetKind::Audio` | `.wav` `.ogg` `.mp3` `.flac` |
| `AssetKind::UI` | `.cxml` `.cstyle` |
| `AssetKind::Font` | `.ttf` `.otf` |
| `AssetKind::Other` | Everything else |

```cpp
MyCoreEngine::AssetDatabase db;
if (db.Scan("Exported", /*writeMissingSidecars=*/true)) {
    const auto id = db.ResolveGuid("Model/cube.obj");
    const std::string where = db.ResolvePath(id);
}
```

## MaterialAsset

A material saved as JSON (`.mat`). The Material Editor panel is its only user.

**Header:** `Engine/src/assets/CookedAssets.h`

| Method | Description |
| --- | --- |
| `void ApplyScalarsTo(Material& dst) const` | Copies the scalars, and every non-empty texture path. It does not load textures, so OpenGL keeps its old ones |
| `static MaterialAsset FromMaterial(const Material& src, const std::string& name = "Material")` | Captures a live material |
| `static bool Save(const MaterialAsset& mat, const std::string& path)` | Creates parent directories. Not atomic |
| `static bool Load(const std::string& path, MaterialAsset& out, std::string* err = nullptr)` | Missing fields take defaults. The file's `version` is not checked |

| Field | Default |
| --- | --- |
| `std::string name` | `Material` |
| `std::string shaderPath` | `Exported/Shaders/frag.glsl`. Stored, never used to pick a shader |
| `glm::vec3 baseColor` | 1, 1, 1 |
| `float metallic` | 0 |
| `float roughness` | 0.5 |
| `float ao` | 1 |
| `glm::vec3 emissive` | 0, 0, 0 |
| `AlphaMode alphaMode` | `Opaque` |
| `float opacity` | 1 |
| `float alphaCutoff` | 0.5 |
| `bool doubleSided` | false |
| `ShadingModel shadingModel` | `PBR` |
| `int toonBands` | 4 |
| `float toonSpecStrength` | 0.35 |
| `float toonSpecSize` | 0.5 |
| `float toonRimStrength` | 0.25 |
| `albedoMap`, `normalMap`, `metallicMap`, `roughnessMap`, `aoMap`, `emissiveMap` | empty paths |
| `static constexpr int kVersion` | 1 |

## CookedMeshIO and CookedTextureIO

Read and write `.cmesh` and `.ctex`. CPU only. The byte layouts are in [Asset pipeline](Asset-Pipeline.md#binary-formats).

**Header:** `Engine/src/assets/CookedAssets.h`

| Method | Description |
| --- | --- |
| `static bool CookedMeshIO::SaveToBytes(const ModelCPUData& data, std::vector<uint8_t>& out)` | False if `data.valid` is false |
| `static bool CookedMeshIO::Save(const ModelCPUData& data, const std::string& path)` | Writes a temporary file, then renames |
| `static bool CookedMeshIO::LoadFromBytes(const std::vector<uint8_t>& bytes, ModelCPUData& out)` | False on a wrong magic, version or length. `out` is untouched on failure |
| `static bool CookedMeshIO::Load(const std::string& path, ModelCPUData& out)` | From a file |
| `static bool CookedTextureIO::CookFromFile(const std::string& srcImagePath, const std::string& dstCtexPath, int maxDimension = 0, CookedTextureFormat targetFormat = CookedTextureFormat::RGBA8, bool srgb = true)` | Decodes, box-downscales, writes. `targetFormat` is only recorded: pixels stay RGBA8 |
| `static bool CookedTextureIO::SaveToBytes(const CookedTexture& tex, std::vector<uint8_t>& out)` | Does not check that sizes agree |
| `static bool CookedTextureIO::Save(const CookedTexture& tex, const std::string& path)` | Temporary file, then rename |
| `static bool CookedTextureIO::LoadFromBytes(const std::vector<uint8_t>& bytes, CookedTexture& out)` | False on a wrong magic, version or length |
| `static bool CookedTextureIO::Load(const std::string& path, CookedTexture& out)` | From a file |

`LoadFromBytes` output goes straight into `Model(ModelCPUData&&)`. Two things are lost on the way through a `.cmesh`: `TextureData::embedded` and the CPU copy that `FindEmbeddedTextureRGBA` serves.

| CookedTexture field | Default | Description |
| --- | --- | --- |
| `uint32_t width` | 0 | Pixels |
| `uint32_t height` | 0 | Pixels |
| `uint8_t channels` | 4 | |
| `bool srgb` | true | |
| `CookedTextureFormat targetFormat` | `RGBA8` | Label, not a description of `pixels` |
| `std::vector<uint8_t> pixels` | empty | RGBA8, top row first |

| CookedTextureFormat | Number |
| --- | --- |
| `RGBA8` | 0 |
| `BC7` | 1 |
| `BC5` | 2 |
| `ASTC_6x6` | 3 |
| `BasisU` | 4 |

```cpp
using namespace MyCoreEngine;
ModelCPUData cpu = Model::Decode("Exported/Model/cube.obj");
CookedMeshIO::Save(cpu, "Cooked/cube.cmesh");

ModelCPUData back;
if (CookedMeshIO::Load("Cooked/cube.cmesh", back)) {
    auto model = std::make_shared<Model>(std::move(back)); // main thread, GL current
}
```

## Cooking a tree

What `AssetCooker cook` runs.

**Header:** `Engine/src/assets/CookedAssets.h`

| Symbol | Description |
| --- | --- |
| `CookReport CookAssetTree(const std::string& assetRoot, const std::string& outDir, const CookProfile& profile, JobSystem& jobs)` | Cooks models and textures, copies the rest, writes `asset_manifest.json`. Serial: `jobs` is unused. A failed asset is counted and skipped |
| `const char* CookedTextureFormatName(CookedTextureFormat fmt)` | `"BC7"` and so on |
| `std::string CookProfile::name` | Default `desktop`. Recorded in the manifest |
| `CookedTextureFormat CookProfile::defaultTextureFormat` | Default `BC7`. The label for every texture |
| `int CookProfile::maxTextureDimension` | Default 0, meaning only per-asset limits. Otherwise the smaller limit wins |
| `int CookReport::modelsCooked` | Count |
| `int CookReport::texturesCooked` | Count |
| `int CookReport::filesCopied` | Count |
| `int CookReport::errors` | Count |
| `std::vector<std::string> CookReport::errorMessages` | One per error |

## PakWriter and PakReader

One indexed, uncompressed archive.

**Header:** `Engine/src/assets/VFS.h`

| PakWriter method | Description |
| --- | --- |
| `void AddMemory(const std::string& virtualPath, const std::vector<uint8_t>& bytes, const AssetGuid& guid = {})` | Adds or replaces an entry. **An unsafe path (`..`, a colon, empty) is dropped silently.** Without a GUID, one is derived from the path |
| `bool AddFileFromDisk(const std::string& virtualPath, const std::string& diskPath, const AssetGuid& guid = {})` | Reads the file now. False if unreadable |
| `bool AddDirectory(const std::string& diskDir, const std::string& mountPrefix = "")` | Every file except `.import`, under `mountPrefix` |
| `bool WriteToFile(const std::string& pakPath) const` | Temporary file, then rename |
| `std::size_t EntryCount() const` | Entries so far |

The writer keeps every payload in memory until it is destroyed.

| PakReader method | Description |
| --- | --- |
| `bool Open(const std::string& pakPath)` | Reads the table of contents. False on wrong magic, version or a truncated table |
| `void Close()` | Forgets the archive |
| `bool IsOpen() const` | An archive is open |
| `bool Exists(const std::string& virtualPath) const` | Case-sensitive |
| `bool ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out, bool verifyChecksum = true) const` | Reopens the file on each call. False if missing or the hash differs |
| `const PakEntry* FindByPath(const std::string& virtualPath) const` | Entry, or null |
| `const PakEntry* FindByGuid(const AssetGuid& guid) const` | Entry, or null |
| `const std::vector<PakEntry>& Entries() const` | In file order |

| PakEntry field | Description |
| --- | --- |
| `std::string PakEntry::path` | Virtual path |
| `AssetGuid PakEntry::guid` | Identity |
| `uint64_t PakEntry::offset` | Payload position in the file |
| `uint64_t PakEntry::size` | Payload bytes |
| `uint64_t PakEntry::fnv64` | FNV-1a of the payload |

## VirtualFileSystem

Thread-safe virtual file system reading a path from a priority-ordered stack of loose directories and `.pak` archives. Shipped `Player` executables call `VirtualFileSystem::Global().MountDefaultGamePak()` at boot so pak-only bundles run without a loose `Exported/` folder while loose files still override packed entries at higher priority.

Engine loaders (`ProjectSettings`, `SceneSerializer`, `Shader`, `ShaderCompiler`, `Font`, `UIMarkup`, `UIStyleSheet`, `UITextureCache`, `ScriptWorld`, `CSharpProject`, `Model::Decode`, `IBLBaker`, `VulkanRayTracingRenderer`, `MiniaudioBackend`, `MaterialAsset`, `CookedMeshIO`, `CookedTextureIO`, and `Application::ResolveAssetPath`) consult `VirtualFileSystem::Global()` as a fallback whenever a loose file is absent.

**Header:** `Engine/src/assets/VFS.h`

| Method | Description |
| --- | --- |
| `static VirtualFileSystem& Global()` | Process-wide runtime VFS instance |
| `bool MountDefaultGamePak(const std::string& baseDir = "")` | Mounts `<baseDir>/game.pak` (or cwd/executable dir when empty) under prefix `"Exported"` at priority 0, and mounts `<baseDir>/Exported` at priority 10 when present so loose files override the pak. True iff a `.pak` was mounted |
| `bool MountDirectory(const std::string& diskDir, int priority = 0, const std::string& mountPrefix = "")` | Mounts a loose directory, optionally scoped under `mountPrefix` (e.g. `"Exported"`). False if missing or prefix unsafe |
| `bool MountPak(const std::string& pakPath, int priority = 0, const std::string& mountPrefix = "")` | Mounts a `.pak` archive, optionally scoped under `mountPrefix`. False if unreadable or prefix unsafe |
| `void ClearMounts()` | Unmounts everything and removes any materialized temporary cache directory |
| `bool HasMountedPak() const` | True when at least one `.pak` archive is mounted |
| `std::size_t MountedPakEntryCount() const` | Total entry count across all mounted `.pak` archives |
| `std::vector<std::string> ListFiles(const std::string& virtualPrefix = "") const` | Sorted, deduplicated virtual paths matching `virtualPrefix` across all mounts |
| `bool Exists(const std::string& virtualPath) const` | In any mount |
| `bool ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out) const` | From the highest-priority mount that has it. Equal priorities: first mounted wins. A corrupt pak entry returns false without trying the next mount |
| `bool ReadText(const std::string& virtualPath, std::string& out) const` | Same, as a string |
| `bool ResolveToDiskPath(const std::string& virtualPath, std::string& outDiskPath) const` | Returns the loose disk path when backed by a directory mount, or materializes a pak entry into a private per-VFS temp cache directory for disk-path APIs (Assimp, miniaudio) |
| `bool MaterializeDirectory(const std::string& virtualDirPrefix, std::string& outDiskDir) const` | Extracts all files under `virtualDirPrefix` into the private per-VFS temp cache directory so companion files (`.mtl`/`.bin`/textures or `GameScripts.dll` + `CatSplat.SDK.dll`) sit beside each other on disk. Cleaned up by `ClearMounts()` and `~VirtualFileSystem()` |
| `bool ReadBytesByGuid(const AssetGuid& guid, std::vector<uint8_t>& out) const` | Paks only; directories have no GUIDs here |
| `static std::string NormalizePath(const std::string& path)` | Same as `AssetDatabase::NormalizeRelativePath` |

```cpp
using namespace MyCoreEngine;
PakWriter writer;
writer.AddDirectory("Cooked");
writer.WriteToFile("game.pak");

VirtualFileSystem vfs;
vfs.MountPak("game.pak", 0, "Exported");
vfs.MountDirectory("patch", 10, "Exported"); // loose files override the pak

std::string scene;
if (!vfs.ReadText("Exported/scene.json", scene)) { /* not found or corrupt */ }
```
