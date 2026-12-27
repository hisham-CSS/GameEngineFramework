#include "HardwareProfile.h"

#include "BuildSettings.h"
#include "ProjectSettings.h"
#include "../assets/AssetDatabase.h"
#include "../assets/VFS.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_set>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace MyCoreEngine {

    const char* TargetPlatformName(TargetPlatform p) {
        switch (p) {
        case TargetPlatform::WindowsX64:        return "win-x64";
        case TargetPlatform::LinuxX64Desktop:   return "linux-x64";
        case TargetPlatform::LinuxX64SteamDeck: return "linux-x64-steamdeck";
        case TargetPlatform::WebWasm:           return "web-wasm32";
        }
        return "win-x64";
    }

    const char* RayTracingTierName(RayTracingTier r) {
        switch (r) {
        case RayTracingTier::Disabled:               return "Disabled";
        case RayTracingTier::HybridRayQueryOptional: return "HybridRayQueryOptional";
        case RayTracingTier::HybridRayQueryRequired: return "HybridRayQueryRequired";
        }
        return "Disabled";
    }

    const char* ScriptingRuntimeModeName(ScriptingRuntimeMode m) {
        switch (m) {
        case ScriptingRuntimeMode::NativeCppOnly:     return "NativeCppOnly";
        case ScriptingRuntimeMode::WasmNetWasm:       return "WasmNetWasm";
        case ScriptingRuntimeMode::BrowserNativeWasm: return "BrowserNativeWasm";
        case ScriptingRuntimeMode::CSharpCoreClr:     return "CSharpCoreClr";
        }
        return "CSharpCoreClr";
    }

    const char* PackageFormatName(PackageFormat f) {
        switch (f) {
        case PackageFormat::Directory: return "Directory";
        case PackageFormat::Zip:       return "Zip";
        case PackageFormat::TarGz:     return "TarGz";
        case PackageFormat::AppImage:  return "AppImage";
        case PackageFormat::WebBundle: return "WebBundle";
        }
        return "Directory";
    }

    HardwareBuildProfile HardwareBuildProfile::PresetWindowsX64Vulkan() {
        HardwareBuildProfile p;
        p.id = "win-x64-vulkan";
        p.displayName = "Windows x64 Desktop (Vulkan 1.3 + Optional Hybrid RT)";
        p.platform = TargetPlatform::WindowsX64;
        p.graphicsAPI = GraphicsAPI::Vulkan;
        p.fallbackGraphicsAPI = GraphicsAPI::OpenGL;
        p.rayTracing = RayTracingTier::HybridRayQueryOptional;
        p.textureFormat = CookedTextureFormat::BC7;
        p.maxTextureDimension = 0;
        p.scriptingMode = ScriptingRuntimeMode::CSharpCoreClr;
        p.packageFormat = PackageFormat::Directory;
        p.defaultQuality = Scene::QualityLevel::High;
        return p;
    }

    HardwareBuildProfile HardwareBuildProfile::PresetWindowsX64OpenGL() {
        HardwareBuildProfile p;
        p.id = "win-x64-opengl";
        p.displayName = "Windows x64 Desktop (OpenGL 4.5 Compatibility)";
        p.platform = TargetPlatform::WindowsX64;
        p.graphicsAPI = GraphicsAPI::OpenGL;
        p.fallbackGraphicsAPI = GraphicsAPI::OpenGL;
        p.rayTracing = RayTracingTier::Disabled;
        p.textureFormat = CookedTextureFormat::BC7;
        p.maxTextureDimension = 0;
        p.scriptingMode = ScriptingRuntimeMode::CSharpCoreClr;
        p.packageFormat = PackageFormat::Directory;
        p.defaultQuality = Scene::QualityLevel::High;
        return p;
    }

    HardwareBuildProfile HardwareBuildProfile::PresetLinuxSteamDeckVulkan() {
        HardwareBuildProfile p;
        p.id = "linux-x64-steamdeck";
        p.displayName = "Linux x64 / Steam Deck Handheld (Vulkan 1.3)";
        p.platform = TargetPlatform::LinuxX64SteamDeck;
        p.graphicsAPI = GraphicsAPI::Vulkan;
        p.fallbackGraphicsAPI = GraphicsAPI::OpenGL;
        p.rayTracing = RayTracingTier::Disabled;
        p.textureFormat = CookedTextureFormat::BC7;
        p.maxTextureDimension = 1024;
        p.scriptingMode = ScriptingRuntimeMode::WasmNetWasm;
        p.packageFormat = PackageFormat::AppImage;
        p.defaultQuality = Scene::QualityLevel::Medium;
        return p;
    }

    HardwareBuildProfile HardwareBuildProfile::PresetWebWasmWebGPU() {
        HardwareBuildProfile p;
        p.id = "web-wasm32-webgpu";
        p.displayName = "Web Browser (Emscripten WASM + WebGPU)";
        p.platform = TargetPlatform::WebWasm;
        p.graphicsAPI = GraphicsAPI::WebGPU;
        p.fallbackGraphicsAPI = GraphicsAPI::Null;
        p.rayTracing = RayTracingTier::Disabled;
        p.textureFormat = CookedTextureFormat::BasisU;
        p.maxTextureDimension = 1024;
        p.scriptingMode = ScriptingRuntimeMode::BrowserNativeWasm;
        p.packageFormat = PackageFormat::WebBundle;
        p.defaultQuality = Scene::QualityLevel::Low;
        return p;
    }

    bool HardwareBuildProfile::Save(const HardwareBuildProfile& p, const std::string& path) {
        try {
            const fs::path dst(path);
            if (dst.has_parent_path()) {
                std::error_code ec;
                fs::create_directories(dst.parent_path(), ec);
            }
            json j;
            j["version"]             = kVersion;
            j["id"]                  = p.id;
            j["displayName"]         = p.displayName;
            j["platform"]            = static_cast<int>(p.platform);
            j["graphicsAPI"]         = static_cast<int>(p.graphicsAPI);
            j["fallbackGraphicsAPI"] = static_cast<int>(p.fallbackGraphicsAPI);
            j["rayTracing"]          = static_cast<int>(p.rayTracing);
            j["textureFormat"]       = static_cast<int>(p.textureFormat);
            j["maxTextureDimension"] = p.maxTextureDimension;
            j["scriptingMode"]       = static_cast<int>(p.scriptingMode);
            j["packageFormat"]       = static_cast<int>(p.packageFormat);
            j["defaultQuality"]      = static_cast<int>(p.defaultQuality);
            j["packAssetsIntoPak"]   = p.packAssetsIntoPak;
            j["stripEditor"]         = p.stripEditor;
            j["stripAssimp"]         = p.stripAssimp;
            j["templateDir"]         = p.templateDir;

            std::ofstream out(path);
            if (!out) return false;
            out << j.dump(2) << "\n";
            return static_cast<bool>(out);
        } catch (...) {
            return false;
        }
    }

    bool HardwareBuildProfile::Load(const std::string& path, HardwareBuildProfile& out, std::string* err) {
        try {
            std::ifstream in(path);
            if (!in) {
                if (err) *err = "cannot open profile file";
                return false;
            }
            json j = json::parse(in);
            if (!j.is_object()) {
                if (err) *err = "profile root is not a JSON object";
                return false;
            }
            HardwareBuildProfile p;
            p.id                  = j.value("id", p.id);
            p.displayName         = j.value("displayName", p.displayName);
            p.platform            = static_cast<TargetPlatform>(std::clamp(j.value("platform", 0), 0, 3));
            p.graphicsAPI         = static_cast<GraphicsAPI>(std::clamp(j.value("graphicsAPI", 2), 0, 4));
            p.fallbackGraphicsAPI = static_cast<GraphicsAPI>(std::clamp(j.value("fallbackGraphicsAPI", 1), 0, 4));
            p.rayTracing          = static_cast<RayTracingTier>(std::clamp(j.value("rayTracing", 0), 0, 2));
            p.textureFormat       = static_cast<CookedTextureFormat>(std::clamp(j.value("textureFormat", 1), 0, 4));
            p.maxTextureDimension = std::max(0, j.value("maxTextureDimension", 0));
            const int rawScriptMode = std::clamp(j.value("scriptingMode", 4), 0, 4);
            // Legacy value 3 was Lua (removed in ADR-026); upgrade to CSharpCoreClr.
            p.scriptingMode = (rawScriptMode == 3)
                ? ScriptingRuntimeMode::CSharpCoreClr
                : static_cast<ScriptingRuntimeMode>(rawScriptMode);
            p.packageFormat       = static_cast<PackageFormat>(std::clamp(j.value("packageFormat", 0), 0, 4));
            p.defaultQuality      = static_cast<Scene::QualityLevel>(std::clamp(j.value("defaultQuality", 2), 0, 3));
            p.packAssetsIntoPak   = j.value("packAssetsIntoPak", true);
            p.stripEditor         = j.value("stripEditor", true);
            p.stripAssimp         = j.value("stripAssimp", true);
            p.templateDir         = j.value("templateDir", std::string());
            out = std::move(p);
            return true;
        } catch (const std::exception& ex) {
            if (err) *err = ex.what();
            return false;
        }
    }

    bool ValidateExportTemplate(const HardwareBuildProfile& profile,
                                std::vector<std::string>& missingFiles) {
        missingFiles.clear();
        std::error_code ec;
        if (profile.templateDir.empty() || !fs::is_directory(profile.templateDir, ec)) {
            missingFiles.push_back("<templateDir missing: " + profile.templateDir + ">");
            return false;
        }

        std::vector<std::string> required;
        switch (profile.platform) {
        case TargetPlatform::WindowsX64:
            required = { "Player.exe", "Engine.dll" };
            break;
        case TargetPlatform::LinuxX64Desktop:
        case TargetPlatform::LinuxX64SteamDeck:
            required = { "Player", "libEngine.so" };
            break;
        case TargetPlatform::WebWasm:
            required = { "index.html", "Player.js", "Player.wasm" };
            break;
        }

        for (const auto& req : required) {
            if (!fs::is_regular_file(fs::path(profile.templateDir) / req, ec)) {
                missingFiles.push_back(req);
            }
        }
        return missingFiles.empty();
    }

    namespace {
        std::string toLowerCopy(std::string s) {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        }

        bool isDevOnlyTemplateEntry(const fs::path& relPath, bool hasShippingPlayer, bool stripEditor) {
            if (relPath.empty()) return true;
            const std::string topDir = toLowerCopy(relPath.begin()->string());
            // Never copy the engine's own staged demo Exported/, Layouts/, or
            // dev-time Scripting/ (Roslyn generators, XML docs, SDK copy) into a
            // shipped game bundle.
            if (topDir == "exported" || topDir == "layouts" || topDir == "scripting") return true;

            const std::string name = toLowerCopy(relPath.filename().string());
            const std::string ext  = toLowerCopy(relPath.extension().string());

            if (ext == ".pdb" || ext == ".lib" || ext == ".exp" || ext == ".ilk" || ext == ".ini" ||
                name == "engine_manifest.json" || name == "hub_version.json") {
                return true;
            }
            if (stripEditor) {
                if (name == "editor.exe" || name == "editor" ||
                    name == "launcher.exe" || name == "launcher" ||
                    name == "assetcooker.exe" || name == "assetcooker") {
                    return true;
                }
            }
            if (hasShippingPlayer && (name == "playerdebug.exe" || name == "playerdebug")) {
                return true;
            }
            return false;
        }

        bool isBuiltinEngineRuntimeAsset(const fs::path& relUnderExported) {
            const std::string relNorm = toLowerCopy(relUnderExported.generic_string());
            static const char* kBuiltins[] = {
                "shaders/vertex.glsl",
                "shaders/frag.glsl",
                "shaders/prepass_frag.glsl",
                "shaders/shadow_depth_vert.glsl",
                "shaders/shadow_depth_frag.glsl",
                "shaders/tonemap_vert.glsl",
                "shaders/tonemap_frag.glsl",
                "shaders/bloom_bright_frag.glsl",
                "shaders/bloom_blur_frag.glsl",
                "shaders/bloom_composite_frag.glsl",
                "shaders/brdf_lut_frag.glsl",
                "shaders/colorgrade_frag.glsl",
                "shaders/cube_capture_vert.glsl",
                "shaders/equirect_to_cube_frag.glsl",
                "shaders/fxaa_frag.glsl",
                "shaders/irradiance_conv_frag.glsl",
                "shaders/outline_frag.glsl",
                "shaders/prefilter_frag.glsl",
                "shaders/procedural_sky_frag.glsl",
                "shaders/skybox_vert.glsl",
                "shaders/skybox_frag.glsl",
                "shaders/vignette_frag.glsl",
                "shaders/sprite2d_vert.glsl",
                "shaders/sprite2d_frag.glsl",
                "shaders/sprite2d_box_vert.glsl",
                "shaders/sprite2d_box_frag.glsl",
                "shaders/sprite2d_vk.slang",
                "shaders/pbr_v2.slang",
                "shaders/rt_scene_v2.slang",
                "shaders/rt_shadows_v2.slang",
                "shaders/rt_temporal_denoise.slang",
                "fonts/roboto.ttf",
                "fonts/license-roboto.txt",
                "icon/icon.png",
            };
            for (const char* b : kBuiltins) {
                if (relNorm == b) return true;
            }
            return false;
        }

        bool isExcludedAssetSidecar(const fs::path& relUnderExported) {
            const std::string name = toLowerCopy(relUnderExported.filename().string());
            const std::string ext  = toLowerCopy(relUnderExported.extension().string());
            if (ext == ".import" || name == "build.json" || name == ".csebuild") {
                return true;
            }
            // ADR-019 D10 / EV2.3: never ship unlicenced assets listed in
            // Player/unshipped_assets.txt.
            const std::string relNorm = toLowerCopy(relUnderExported.generic_string());
            static const char* kUnshipped[] = {
                "model/backpack.obj",
                "model/backpack.mtl",
                "model/ao.jpg",
                "model/diffuse.jpg",
                "model/normal.png",
                "model/roughness.jpg",
                "model/specular.jpg",
                "model/source_attribution.txt",
            };
            for (const char* u : kUnshipped) {
                if (relNorm == u) return true;
            }
            return false;
        }

        bool looksLikeSceneJson(const fs::path& filePath) {
            if (toLowerCopy(filePath.extension().string()) != ".json") return false;
            std::error_code ec;
            if (fs::file_size(filePath, ec) > 32ull * 1024ull * 1024ull) return false;
            std::ifstream in(filePath);
            if (!in.is_open()) return false;
            try {
                const json j = json::parse(in);
                return j.is_object() && j.contains("entities") && j["entities"].is_array();
            } catch (...) {
                return false;
            }
        }

        std::string scriptBackendNameForMode(ScriptingRuntimeMode mode, const std::string& fallback) {
            switch (mode) {
            case ScriptingRuntimeMode::CSharpCoreClr:     return "CSharp";
            case ScriptingRuntimeMode::WasmNetWasm:       return "Wasm";
            case ScriptingRuntimeMode::BrowserNativeWasm: return "Wasm";
            case ScriptingRuntimeMode::NativeCppOnly:     return fallback;
            }
            return fallback;
        }

        std::string renderBackendNameForApi(GraphicsAPI api) {
            switch (api) {
            case GraphicsAPI::Vulkan: return "Vulkan";
            case GraphicsAPI::OpenGL: return "OpenGL";
            case GraphicsAPI::WebGPU: return "WebGPU";
            case GraphicsAPI::DX12:   return "DX12";
            case GraphicsAPI::Null:   return "Null";
            }
            return "OpenGL";
        }

        std::string serializeProjectSettingsJson(const ProjectSettings& ps) {
            json root;
            root["startupScene"]          = ps.startupScene;
            root["masterVolume"]          = ps.masterVolume;
            root["startupSceneFromBuild"] = ps.startupSceneFromBuild;
            root["scriptBackend"]         = ps.scriptBackend;
            root["renderBackend"]         = ps.renderBackend;
            root["enableRayTracing"]      = ps.enableRayTracing;
            return root.dump(2) + "\n";
        }

        struct StagedExportAsset {
            std::string relPath; // normalized Exported/-relative path preserving source case
            fs::path    srcPath; // absolute or project/template source file on disk
            AssetGuid   guid;    // optional sidecar GUID (derived deterministically if invalid)
        };
    } // namespace

    HardwarePackageReport PackageHardwareBuild(const HardwareBuildProfile& profile,
                                               const std::string& cookedAssetsDir,
                                               const std::string& outputDir,
                                               const std::string& scriptWasmPath) {
        HardwarePackageReport rep;
        rep.outputDir = outputDir;

        std::vector<std::string> missing;
        if (!ValidateExportTemplate(profile, missing)) {
            for (const auto& m : missing) {
                rep.errors.push_back("Missing export template file: " + m);
            }
            return rep;
        }

        std::error_code ec;
        if (!fs::is_directory(cookedAssetsDir, ec)) {
            rep.errors.push_back("Cooked assets directory not found: " + cookedAssetsDir);
            return rep;
        }
        fs::create_directories(outputDir, ec);
        if (ec) {
            rep.errors.push_back("Failed creating output directory: " + outputDir);
            return rep;
        }

        // 1. Stamp the stripped runtime template into outputDir
        for (const auto& entry : fs::recursive_directory_iterator(profile.templateDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(entry.path(), profile.templateDir, ec);
            const fs::path dst = fs::path(outputDir) / rel;
            if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                rep.errors.push_back("Failed copying template file: " + rel.generic_string());
                return rep;
            }
            rep.templateFilesCopied++;
        }

        // 2. Pack licence-clean cooked assets (+ optional C# .wasm assembly) into game.pak or copy loose
        if (profile.packAssetsIntoPak) {
            AssetDatabase db;
            if (!db.Scan(cookedAssetsDir, /*writeMissingSidecars=*/false)) {
                rep.errors.push_back("Failed scanning cooked assets dir for packing");
                return rep;
            }
            PakWriter pak;
            for (const auto& rec : db.All()) {
                if (isExcludedAssetSidecar(fs::path(rec.relativePath))) {
                    rep.strippedDevFiles++;
                    continue;
                }
                const fs::path absPath = fs::path(cookedAssetsDir) / fs::path(rec.relativePath);
                if (!pak.AddFileFromDisk(rec.relativePath, absPath.string(), rec.guid)) {
                    rep.errors.push_back("Failed packing cooked asset: " + rec.relativePath);
                    return rep;
                }
            }
            if (!scriptWasmPath.empty()) {
                if (!pak.AddFileFromDisk("Scripts/game.wasm", scriptWasmPath)) {
                    rep.errors.push_back("Failed adding compiled script assembly: " + scriptWasmPath);
                    return rep;
                }
            }
            rep.pakPath = (fs::path(outputDir) / "game.pak").string();
            if (!pak.WriteToFile(rep.pakPath)) {
                rep.errors.push_back("Failed writing game.pak");
                return rep;
            }
            rep.pakEntries = pak.EntryCount();
        } else {
            const fs::path dstAssets = fs::path(outputDir) / "Exported";
            fs::create_directories(dstAssets, ec);
            for (const auto& entry : fs::recursive_directory_iterator(cookedAssetsDir, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const fs::path rel = fs::relative(entry.path(), cookedAssetsDir, ec);
                if (isExcludedAssetSidecar(rel)) {
                    rep.strippedDevFiles++;
                    continue;
                }
                const fs::path dst = dstAssets / rel;
                if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
                fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
            }
        }

        // 3. Emit hardware_manifest.json describing target runtime expectations
        rep.manifestPath = (fs::path(outputDir) / "hardware_manifest.json").string();
        json mf;
        mf["profileId"]      = profile.id;
        mf["platform"]       = TargetPlatformName(profile.platform);
        mf["graphicsAPI"]    = GraphicsAPIName(profile.graphicsAPI);
        mf["fallbackAPI"]    = GraphicsAPIName(profile.fallbackGraphicsAPI);
        mf["rayTracing"]     = RayTracingTierName(profile.rayTracing);
        mf["textureFormat"]  = CookedTextureFormatName(profile.textureFormat);
        mf["scriptingMode"]  = ScriptingRuntimeModeName(profile.scriptingMode);
        mf["packageFormat"]  = PackageFormatName(profile.packageFormat);
        mf["defaultQuality"] = static_cast<int>(profile.defaultQuality);
        mf["assetContainer"] = profile.packAssetsIntoPak ? "game.pak" : "Exported/";
        mf["stripAssimp"]    = profile.stripAssimp;
        mf["stripEditor"]    = profile.stripEditor;
        if (!scriptWasmPath.empty()) {
            mf["scriptModule"] = "Scripts/game.wasm";
        }
        std::ofstream mfOut(rep.manifestPath);
        if (!mfOut) {
            rep.errors.push_back("Failed writing hardware_manifest.json");
            return rep;
        }
        mfOut << mf.dump(2) << "\n";
        mfOut.close();

        rep.ok = !mfOut.fail();
        return rep;
    }

    HardwarePackageReport ExportHardwarePackage(const HardwareBuildProfile& profile,
                                                const HardwareExportRequest& request) {
        HardwarePackageReport rep;
        rep.outputDir = request.outputDir;

        std::error_code ec;
        if (request.projectDir.empty() || !fs::is_directory(request.projectDir, ec)) {
            rep.errors.push_back("Project directory not found: " + request.projectDir);
            return rep;
        }
        const fs::path srcExported = fs::path(request.projectDir) / "Exported";
        if (!fs::is_directory(srcExported, ec)) {
            rep.errors.push_back("Project is missing Exported/ asset directory: " + srcExported.string());
            return rep;
        }
        if (request.outputDir.empty()) {
            rep.errors.push_back("Output directory is empty.");
            return rep;
        }

        // Prevent exporting directly into the project's own Exported/ folder
        const fs::path canonOut = fs::weakly_canonical(fs::path(request.outputDir), ec);
        const fs::path canonSrc = fs::weakly_canonical(srcExported, ec);
        if (!ec && canonOut == canonSrc) {
            rep.errors.push_back("Output directory cannot be the project's Exported/ directory.");
            return rep;
        }

        // Validate target export template binaries
        std::vector<std::string> missing;
        bool hasShippingPlayer = false;
        if (!ValidateExportTemplate(profile, missing)) {
            // For Windows desktop dev trees where only PlayerDebug.exe is built,
            // allow PlayerDebug.exe as fallback with a clear warning.
            if (profile.platform == TargetPlatform::WindowsX64 &&
                missing.size() == 1 && missing[0] == "Player.exe" &&
                fs::is_regular_file(fs::path(profile.templateDir) / "PlayerDebug.exe", ec)) {
                rep.warnings.push_back("Player.exe not built in templateDir; falling back to PlayerDebug.exe.");
                missing.clear();
            } else {
                for (const auto& m : missing) {
                    rep.errors.push_back("Missing export template file for " +
                                         std::string(TargetPlatformName(profile.platform)) + ": " + m);
                }
                return rep;
            }
        } else {
            hasShippingPlayer = true;
        }

        fs::create_directories(request.outputDir, ec);
        if (ec) {
            rep.errors.push_back("Failed creating output directory: " + request.outputDir);
            return rep;
        }

        // 1. Copy stripped runtime binaries from templateDir (skipping Editor, Launcher, Cooker, PDBs, demo Exported/)
        for (const auto& entry : fs::recursive_directory_iterator(profile.templateDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(entry.path(), profile.templateDir, ec);
            if (isDevOnlyTemplateEntry(rel, hasShippingPlayer, profile.stripEditor)) {
                rep.strippedDevFiles++;
                continue;
            }
            const fs::path dst = fs::path(request.outputDir) / rel;
            if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                rep.errors.push_back("Failed copying runtime file: " + rel.generic_string());
                return rep;
            }
            rep.templateFilesCopied++;
            const auto sz = fs::file_size(dst, ec);
            if (!ec) rep.totalBytes += sz;
        }

        // Build normalized scene allowlist when provided
        std::unordered_set<std::string> allowedScenes;
        for (const std::string& s : request.includedScenes) {
            const std::string norm = BuildSettings::NormalizeScenePath(s);
            if (!norm.empty()) allowedScenes.insert(toLowerCopy(norm));
        }

        // 2. Collect ONE deterministic, licence-clean set of shippable assets
        //    used by BOTH loose Exported/ output and game.pak packing (EV2.3):
        //    - Built-in engine runtime fallbacks (Shaders, Fonts, Icon) from
        //      templateDir/Exported so minimal projects ship self-contained.
        //    - Project Exported/ overlaid on top (project overrides win),
        //      pruning .import, build.json, .csebuild, Player/unshipped_assets.txt,
        //      and excluded scenes.
        AssetDatabase projDb;
        projDb.Scan(srcExported.string(), /*writeMissingSidecars=*/false);

        std::map<std::string, StagedExportAsset> stagedAssets;
        const fs::path tmplExported = fs::path(profile.templateDir) / "Exported";
        for (const char* fallbackDir : { "Shaders", "Fonts", "Icon" }) {
            const fs::path fbSrc = tmplExported / fallbackDir;
            if (!fs::is_directory(fbSrc, ec)) continue;
            for (const auto& entry : fs::recursive_directory_iterator(fbSrc, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const fs::path rel = fs::relative(entry.path(), tmplExported, ec);
                if (!isBuiltinEngineRuntimeAsset(rel) || isExcludedAssetSidecar(rel)) continue;
                const std::string relNorm = VirtualFileSystem::NormalizePath(rel.generic_string());
                stagedAssets[toLowerCopy(relNorm)] = StagedExportAsset{ relNorm, entry.path(), AssetGuid{} };
            }
        }

        for (const auto& entry : fs::recursive_directory_iterator(srcExported, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(entry.path(), srcExported, ec);
            if (isExcludedAssetSidecar(rel)) {
                rep.strippedDevFiles++;
                continue;
            }
            const std::string relNorm = VirtualFileSystem::NormalizePath(rel.generic_string());
            const std::string relLow  = toLowerCopy(relNorm);
            if (relLow == "project.json") {
                continue; // rewritten below with target hardware profile settings
            }
            if (!allowedScenes.empty() && looksLikeSceneJson(entry.path())) {
                const std::string fullRel = toLowerCopy(
                    BuildSettings::NormalizeScenePath("Exported/" + relNorm));
                if (allowedScenes.find(fullRel) == allowedScenes.end()) {
                    rep.strippedDevFiles++;
                    continue;
                }
            }
            AssetGuid guid;
            if (const AssetRecord* rec = projDb.FindByPath(relNorm)) {
                guid = rec->guid;
            }
            stagedAssets[relLow] = StagedExportAsset{ relNorm, entry.path(), guid };
        }

        // 3. Build rewritten project.json with target hardware profile settings
        ProjectSettings ps;
        ps.Load((srcExported / "project.json").string());
        if (!request.startupScene.empty()) {
            ps.startupScene = BuildSettings::NormalizeScenePath(request.startupScene);
        } else if (!request.includedScenes.empty()) {
            ps.startupScene = BuildSettings::NormalizeScenePath(request.includedScenes.front());
        }
        ps.startupSceneFromBuild = true;
        ps.renderBackend         = renderBackendNameForApi(profile.graphicsAPI);
        ps.enableRayTracing      = (profile.rayTracing != RayTracingTier::Disabled);
        const std::string mappedScript = scriptBackendNameForMode(profile.scriptingMode, ps.scriptBackend);
        if (!mappedScript.empty()) ps.scriptBackend = mappedScript;
        const std::string projectJsonText = serializeProjectSettingsJson(ps);

        // 4. Write loose Exported/ ONLY when requested (or when pak is disabled).
        //    In pak-only mode (packAssetsIntoPak == true, includeLooseAssets == false),
        //    NO loose Exported/ folder is created on disk.
        const bool writeLoose = request.includeLooseAssets || !profile.packAssetsIntoPak;
        const fs::path dstExported = fs::path(request.outputDir) / "Exported";
        if (writeLoose) {
            fs::create_directories(dstExported, ec);
            for (const auto& [key, item] : stagedAssets) {
                const fs::path dst = dstExported / fs::path(item.relPath);
                if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
                fs::copy_file(item.srcPath, dst, fs::copy_options::overwrite_existing, ec);
                if (ec) {
                    rep.errors.push_back("Failed copying project asset: " + item.relPath);
                    return rep;
                }
                rep.assetFilesCopied++;
                const auto sz = fs::file_size(dst, ec);
                if (!ec) rep.totalBytes += sz;
            }
            if (!ps.Save((dstExported / "project.json").string())) {
                rep.errors.push_back("Failed writing bundle Exported/project.json");
                return rep;
            }
            const auto psSize = fs::file_size(dstExported / "project.json", ec);
            if (!ec) rep.totalBytes += psSize;
        }

        // 5. Optional game.pak archive (packs ALL staged assets + rewritten project.json + optional .wasm)
        if (profile.packAssetsIntoPak) {
            PakWriter pak;
            for (const auto& [key, item] : stagedAssets) {
                if (!pak.AddFileFromDisk(item.relPath, item.srcPath.string(), item.guid)) {
                    rep.errors.push_back("Failed packing asset into game.pak: " + item.relPath);
                    return rep;
                }
            }
            const std::vector<uint8_t> psBytes(projectJsonText.begin(), projectJsonText.end());
            pak.AddMemory("project.json", psBytes);

            if (!request.scriptWasmPath.empty() && fs::is_regular_file(request.scriptWasmPath, ec)) {
                if (!pak.AddFileFromDisk("Scripts/game.wasm", request.scriptWasmPath)) {
                    rep.errors.push_back("Failed packing script wasm: " + request.scriptWasmPath);
                    return rep;
                }
            }
            rep.pakPath = (fs::path(request.outputDir) / "game.pak").string();
            if (!pak.WriteToFile(rep.pakPath)) {
                rep.errors.push_back("Failed writing game.pak");
                return rep;
            }
            rep.pakEntries = pak.EntryCount();
            const auto sz = fs::file_size(rep.pakPath, ec);
            if (!ec) rep.totalBytes += sz;
        }

        // 6. Platform launch helper script
        if (request.writeLaunchScript) {
            const std::string flag = (profile.graphicsAPI == GraphicsAPI::Vulkan) ? "--vulkan" : "--opengl";
            if (profile.platform == TargetPlatform::WindowsX64) {
                const std::string exeName = hasShippingPlayer ? "Player.exe" : "PlayerDebug.exe";
                rep.launchScriptPath = (fs::path(request.outputDir) / "Play.bat").string();
                std::ofstream bat(rep.launchScriptPath);
                if (bat.is_open()) {
                    bat << "@echo off\r\n"
                        << "cd /d \"%~dp0\"\r\n"
                        << "start \"\" \"%~dp0" << exeName << "\" " << flag << "\r\n";
                }
            } else if (profile.platform == TargetPlatform::LinuxX64Desktop ||
                       profile.platform == TargetPlatform::LinuxX64SteamDeck) {
                rep.launchScriptPath = (fs::path(request.outputDir) / "play.sh").string();
                std::ofstream sh(rep.launchScriptPath);
                if (sh.is_open()) {
                    sh << "#!/usr/bin/env bash\n"
                       << "cd \"$(dirname \"$0\")\"\n"
                       << "exec ./Player " << flag << " \"$@\"\n";
                }
            }
        }

        // 7. Write hardware_manifest.json describing the packaged build
        rep.manifestPath = (fs::path(request.outputDir) / "hardware_manifest.json").string();
        {
            json mf;
            mf["profileId"]           = profile.id;
            mf["displayName"]         = profile.displayName;
            mf["platform"]            = TargetPlatformName(profile.platform);
            mf["graphicsAPI"]         = GraphicsAPIName(profile.graphicsAPI);
            mf["fallbackAPI"]         = GraphicsAPIName(profile.fallbackGraphicsAPI);
            mf["rayTracing"]          = RayTracingTierName(profile.rayTracing);
            mf["textureFormat"]       = CookedTextureFormatName(profile.textureFormat);
            mf["maxTextureDimension"] = profile.maxTextureDimension;
            mf["scriptingMode"]       = ScriptingRuntimeModeName(profile.scriptingMode);
            mf["packageFormat"]       = PackageFormatName(profile.packageFormat);
            mf["defaultQuality"]      = static_cast<int>(profile.defaultQuality);
            mf["assetContainer"]      = profile.packAssetsIntoPak
                ? (request.includeLooseAssets ? "Exported/ + game.pak" : "game.pak")
                : "Exported/";
            mf["stripEditor"]         = profile.stripEditor;
            mf["templateFiles"]       = rep.templateFilesCopied;
            mf["assetFiles"]          = rep.assetFilesCopied;
            mf["strippedDevFiles"]    = rep.strippedDevFiles;
            mf["hasCSharpAssembly"]   = (stagedAssets.find("scripts/bin/gamescripts.dll") != stagedAssets.end());

            std::ofstream mfOut(rep.manifestPath);
            if (!mfOut.is_open()) {
                rep.errors.push_back("Failed writing hardware_manifest.json");
                return rep;
            }
            mfOut << mf.dump(2) << "\n";
        }

        rep.ok = rep.errors.empty();
        return rep;
    }

} // namespace MyCoreEngine
