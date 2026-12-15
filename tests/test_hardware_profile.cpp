#include <gtest/gtest.h>
#include "Engine.h"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace MyCoreEngine;

namespace {
    struct TempDir {
        fs::path path;
        explicit TempDir(const char* name) {
            path = fs::temp_directory_path() / name;
            std::error_code ec;
            fs::remove_all(path, ec);
            fs::create_directories(path, ec);
        }
        ~TempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };
}

TEST(HardwareProfile, Tier1PresetsRoundTripAndValidateTemplates) {
    TempDir dir("cse_test_hw_profiles");

    const auto win  = HardwareBuildProfile::PresetWindowsX64Vulkan();
    const auto deck = HardwareBuildProfile::PresetLinuxSteamDeckVulkan();
    const auto web  = HardwareBuildProfile::PresetWebWasmWebGPU();

    EXPECT_EQ(win.graphicsAPI, GraphicsAPI::Vulkan);
    EXPECT_EQ(win.rayTracing, RayTracingTier::HybridRayQueryOptional);
    EXPECT_EQ(deck.platform, TargetPlatform::LinuxX64SteamDeck);
    EXPECT_EQ(deck.maxTextureDimension, 1024);
    EXPECT_EQ(web.graphicsAPI, GraphicsAPI::WebGPU);
    EXPECT_EQ(web.scriptingMode, ScriptingRuntimeMode::BrowserNativeWasm);

    const std::string profPath = (dir.path / "deck.profile.json").string();
    ASSERT_TRUE(HardwareBuildProfile::Save(deck, profPath));
    HardwareBuildProfile loaded;
    ASSERT_TRUE(HardwareBuildProfile::Load(profPath, loaded));
    EXPECT_EQ(loaded.id, deck.id);
    EXPECT_EQ(loaded.platform, deck.platform);
    EXPECT_EQ(loaded.textureFormat, deck.textureFormat);
    EXPECT_EQ(loaded.maxTextureDimension, 1024);

    // Missing template fails preflight loudly
    std::vector<std::string> missing;
    EXPECT_FALSE(ValidateExportTemplate(win, missing));
    EXPECT_FALSE(missing.empty());
}

TEST(HardwareProfile, PackagesCookedAssetsAndWasmIntoTemplateBundle) {
    TempDir dir("cse_test_hw_package");
    const fs::path tmplDir   = dir.path / "template_win";
    const fs::path cookedDir = dir.path / "cooked";
    const fs::path outDir    = dir.path / "out_game";
    const fs::path wasmFile  = dir.path / "MyGame.wasm";

    fs::create_directories(tmplDir);
    fs::create_directories(cookedDir / "Scenes");
    { std::ofstream f(tmplDir / "Player.exe", std::ios::binary); f << "MZ_FAKE_PLAYER"; }
    { std::ofstream f(tmplDir / "Engine.dll", std::ios::binary); f << "MZ_FAKE_ENGINE"; }
    { std::ofstream f(cookedDir / "Scenes" / "level1.json"); f << "{\"version\":1,\"entities\":[]}\n"; }
    { std::ofstream f(wasmFile, std::ios::binary); f << "\0asm\x01\0\0\0"; }

    auto prof = HardwareBuildProfile::PresetWindowsX64Vulkan();
    prof.templateDir = tmplDir.string();

    const HardwarePackageReport rep = PackageHardwareBuild(prof, cookedDir.string(),
                                                           outDir.string(), wasmFile.string());
    ASSERT_TRUE(rep.ok) << (rep.errors.empty() ? "" : rep.errors[0]);
    EXPECT_EQ(rep.templateFilesCopied, 2);
    EXPECT_EQ(rep.pakEntries, 2u); // Scenes/level1.json + Scripts/game.wasm
    EXPECT_TRUE(fs::is_regular_file(outDir / "Player.exe"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Engine.dll"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "game.pak"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "hardware_manifest.json"));

    // Verify packaged game.pak mounts cleanly in VFS and contains both scene and C# .wasm
    VirtualFileSystem vfs;
    ASSERT_TRUE(vfs.MountPak(rep.pakPath));
    EXPECT_TRUE(vfs.Exists("Scenes/level1.json"));
    EXPECT_TRUE(vfs.Exists("Scripts/game.wasm"));
}

TEST(HardwareProfile, ProjectSettingsRoundTripEngineV2Fields) {
    TempDir dir("cse_test_proj_v2");
    const std::string p = (dir.path / "project.json").string();

    // Backward compatibility: older project.json without Engine v2 keys loads defaults
    {
        std::ofstream f(p);
        f << R"({"startupScene":"Exported/arena.json","masterVolume":0.75})";
    }
    ProjectSettings legacy;
    ASSERT_TRUE(legacy.Load(p));
    EXPECT_EQ(legacy.startupScene, "Exported/arena.json");
    EXPECT_FLOAT_EQ(legacy.masterVolume, 0.75f);
    EXPECT_TRUE(legacy.scriptBackend.empty());
    EXPECT_EQ(legacy.renderBackend, "OpenGL");
    EXPECT_TRUE(legacy.enableRayTracing);

    // Round-trip save/load of Engine v2 scripting + RHI + Ray Tracing settings
    legacy.scriptBackend = "CSharp";
    legacy.renderBackend = "Vulkan";
    legacy.enableRayTracing = false;
    ASSERT_TRUE(legacy.Save(p));

    ProjectSettings reloaded;
    ASSERT_TRUE(reloaded.Load(p));
    EXPECT_EQ(reloaded.startupScene, "Exported/arena.json");
    EXPECT_FLOAT_EQ(reloaded.masterVolume, 0.75f);
    EXPECT_EQ(reloaded.scriptBackend, "CSharp");
    EXPECT_EQ(reloaded.renderBackend, "Vulkan");
    EXPECT_FALSE(reloaded.enableRayTracing);
}
