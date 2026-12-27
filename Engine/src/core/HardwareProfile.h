#pragma once
// Hardware-targeted Build Profiles & Export Template packager.
//
// Separates engine runtime binaries ("Export Templates") from game projects so
// exporting a game for Windows x64, Linux x64 / Steam Deck, or Web (WebGPU +
// WASM) requires ZERO C++ compiler on the game developer's machine and never
// hits the Windows locked-Engine.dll problem. Projects with native C++ title
// modules (like Games/UntitledFighter) continue using BuildPipeline's CMake
// path automatically.

#include "Core.h"
#include "Scene.h"
#include "../assets/CookedAssets.h"
#include "../rhi/RHITypes.h"

#include <string>
#include <vector>

namespace MyCoreEngine {

    enum class TargetPlatform : uint8_t {
        WindowsX64 = 0,
        LinuxX64Desktop,
        LinuxX64SteamDeck,
        WebWasm
    };

    enum class RayTracingTier : uint8_t {
        Disabled = 0,
        HybridRayQueryOptional,
        HybridRayQueryRequired
    };

    enum class ScriptingRuntimeMode : uint8_t {
        NativeCppOnly = 0,
        WasmNetWasm = 1,
        BrowserNativeWasm = 2,
        // Value 3 was Lua before ADR-026 removed it; CSharpCoreClr keeps its
        // explicit wire value 4 so existing profile JSON files load unchanged.
        CSharpCoreClr = 4
    };

    enum class PackageFormat : uint8_t {
        Directory = 0,
        Zip,
        TarGz,
        AppImage,
        WebBundle
    };

    ENGINE_API const char* TargetPlatformName(TargetPlatform p);
    ENGINE_API const char* RayTracingTierName(RayTracingTier r);
    ENGINE_API const char* ScriptingRuntimeModeName(ScriptingRuntimeMode m);
    ENGINE_API const char* PackageFormatName(PackageFormat f);

    struct ENGINE_API HardwareBuildProfile {
        static constexpr int kVersion = 1;

        std::string          id = "win-x64-vulkan";
        std::string          displayName = "Windows x64 Desktop (Vulkan / Hybrid RT)";
        TargetPlatform       platform = TargetPlatform::WindowsX64;
        GraphicsAPI          graphicsAPI = GraphicsAPI::Vulkan;
        GraphicsAPI          fallbackGraphicsAPI = GraphicsAPI::OpenGL;
        RayTracingTier       rayTracing = RayTracingTier::HybridRayQueryOptional;
        CookedTextureFormat  textureFormat = CookedTextureFormat::BC7;
        int                  maxTextureDimension = 0; // 0 = honor per-asset .import
        ScriptingRuntimeMode scriptingMode = ScriptingRuntimeMode::CSharpCoreClr;
        PackageFormat        packageFormat = PackageFormat::Directory;
        Scene::QualityLevel  defaultQuality = Scene::QualityLevel::High;
        bool                 packAssetsIntoPak = true;
        bool                 stripEditor = true;
        bool                 stripAssimp = true;
        std::string          templateDir; // path to prebuilt Player runtime template

        // Built-in Tier 1 hardware presets.
        static HardwareBuildProfile PresetWindowsX64Vulkan();
        static HardwareBuildProfile PresetWindowsX64OpenGL();
        static HardwareBuildProfile PresetLinuxSteamDeckVulkan();
        static HardwareBuildProfile PresetWebWasmWebGPU();

        static bool Save(const HardwareBuildProfile& profile, const std::string& path);
        static bool Load(const std::string& path, HardwareBuildProfile& out, std::string* err = nullptr);
    };

    struct ENGINE_API HardwareExportRequest {
        std::string              projectDir;             // Project root containing Exported/
        std::string              outputDir;              // Destination standalone bundle folder
        std::string              startupScene;           // Override startup scene (empty = keep project.json)
        std::vector<std::string> includedScenes;         // Optional scene allowlist (empty = keep all scenes)
        std::string              scriptWasmPath;         // Optional compiled .wasm module to pack
        bool                     includeLooseAssets = true; // Also ship loose Exported/ beside game.pak (optional when packAssetsIntoPak is true)
        bool                     writeLaunchScript  = true; // Emit Play.bat / play.sh helper
    };

    struct ENGINE_API HardwarePackageReport {
        bool                     ok = false;
        std::string              outputDir;
        std::string              pakPath;
        std::string              manifestPath;
        std::string              launchScriptPath;
        int                      templateFilesCopied = 0;
        int                      assetFilesCopied    = 0;
        int                      strippedDevFiles    = 0;
        std::size_t              pakEntries          = 0;
        std::uint64_t            totalBytes          = 0;
        std::vector<std::string> warnings;
        std::vector<std::string> errors;
    };

    // Checks that `profile.templateDir` exists and contains the expected entry
    // binary for `profile.platform` (e.g. Player.exe, Player, index.html).
    ENGINE_API bool ValidateExportTemplate(const HardwareBuildProfile& profile,
                                           std::vector<std::string>& missingFiles);

    // Packages a cooked asset directory + optional compiled game .wasm assembly
    // + stripped Export Template into a hardware-ready bundle in `outputDir`.
    ENGINE_API HardwarePackageReport PackageHardwareBuild(const HardwareBuildProfile& profile,
                                                          const std::string& cookedAssetsDir,
                                                          const std::string& outputDir,
                                                          const std::string& scriptWasmPath = "");

    // Full standalone project exporter: strips Editor/Cooker/Launcher/PDB dev
    // artifacts from `profile.templateDir`, copies the project's Exported/
    // assets + compiled C# GameScripts.dll, prunes .import/build.json sidecars,
    // rewrites Exported/project.json for the target hardware profile, optionally
    // packs game.pak, and emits hardware_manifest.json + launch helper.
    ENGINE_API HardwarePackageReport ExportHardwarePackage(const HardwareBuildProfile& profile,
                                                           const HardwareExportRequest& request);

} // namespace MyCoreEngine
