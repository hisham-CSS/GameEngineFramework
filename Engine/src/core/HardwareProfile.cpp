#include "HardwareProfile.h"

#include "../assets/VFS.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>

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
        case ScriptingRuntimeMode::Lua:               return "Lua";
        }
        return "WasmNetWasm";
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
        p.scriptingMode = ScriptingRuntimeMode::WasmNetWasm;
        p.packageFormat = PackageFormat::Zip;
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
            p.scriptingMode       = static_cast<ScriptingRuntimeMode>(std::clamp(j.value("scriptingMode", 1), 0, 3));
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

        // 2. Pack cooked assets (+ optional C# .wasm assembly) into game.pak or copy loose
        if (profile.packAssetsIntoPak) {
            PakWriter pak;
            if (!pak.AddDirectory(cookedAssetsDir)) {
                rep.errors.push_back("Failed scanning cooked assets dir for packing");
                return rep;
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

} // namespace MyCoreEngine
