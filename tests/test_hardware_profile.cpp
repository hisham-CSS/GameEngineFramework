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

    // Legacy profile JSON written before ADR-026 removed Lua (scriptingMode == 3)
    // must upgrade cleanly to CSharpCoreClr rather than landing on a dead mode.
    {
        const std::string legacyPath = (dir.path / "legacy_lua.profile.json").string();
        std::ofstream f(legacyPath);
        f << R"({"version":1,"id":"legacy","scriptingMode":3})";
        f.close();
        HardwareBuildProfile legacyLoaded;
        ASSERT_TRUE(HardwareBuildProfile::Load(legacyPath, legacyLoaded));
        EXPECT_EQ(legacyLoaded.scriptingMode, ScriptingRuntimeMode::CSharpCoreClr)
            << "legacy scriptingMode 3 (removed Lua) did not upgrade to CSharpCoreClr";
    }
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

TEST(HardwareProfile, ExportHardwarePackageStripsDevFilesAndPackagesCSharpGame) {
    TempDir dir("cse_test_hw_export_full");
    const fs::path tmplDir = dir.path / "engine_bin";
    const fs::path projDir = dir.path / "my_game";
    const fs::path outDir  = dir.path / "dist" / "win-x64-vulkan";

    // Simulate a realistic local Engine binary directory containing dev + runtime files
    fs::create_directories(tmplDir / "Exported" / "Shaders");
    { std::ofstream f(tmplDir / "Player.exe", std::ios::binary); f << "MZ_PLAYER"; }
    { std::ofstream f(tmplDir / "PlayerDebug.exe", std::ios::binary); f << "MZ_PLAYER_DBG"; }
    { std::ofstream f(tmplDir / "Editor.exe", std::ios::binary); f << "MZ_EDITOR"; }
    { std::ofstream f(tmplDir / "Launcher.exe", std::ios::binary); f << "MZ_HUB"; }
    { std::ofstream f(tmplDir / "AssetCooker.exe", std::ios::binary); f << "MZ_COOKER"; }
    { std::ofstream f(tmplDir / "Engine.dll", std::ios::binary); f << "MZ_ENGINE"; }
    { std::ofstream f(tmplDir / "slang.dll", std::ios::binary); f << "MZ_SLANG"; }
    { std::ofstream f(tmplDir / "Engine.pdb", std::ios::binary); f << "PDB_DEBUG"; }
    { std::ofstream f(tmplDir / "Exported" / "Shaders" / "demo_only.slang"); f << "// demo"; }

    // Simulate an isolated project with scenes, .import sidecar, build.json, and compiled GameScripts.dll
    fs::create_directories(projDir / "Exported" / "Scripts" / "bin");
    fs::create_directories(projDir / "Exported" / "Shaders");
    { std::ofstream f(projDir / "Exported" / "main.json"); f << R"({"version":1,"entities":[]})"; }
    { std::ofstream f(projDir / "Exported" / "scratch_unused.json"); f << R"({"version":1,"entities":[]})"; }
    { std::ofstream f(projDir / "Exported" / "build.json"); f << R"({"version":1})"; }
    { std::ofstream f(projDir / "Exported" / "Shaders" / "rt_scene_v2.slang"); f << "// rt"; }
    { std::ofstream f(projDir / "Exported" / "Shaders" / "rt_scene_v2.slang.import"); f << "meta"; }
    { std::ofstream f(projDir / "Exported" / "Scripts" / "bin" / "GameScripts.dll", std::ios::binary); f << "MZ_GAME_CS"; }
    { std::ofstream f(projDir / "Exported" / "Scripts" / "bin" / "CatSplat.SDK.dll", std::ios::binary); f << "MZ_SDK"; }

    auto prof = HardwareBuildProfile::PresetWindowsX64Vulkan();
    prof.templateDir       = tmplDir.string();
    prof.packAssetsIntoPak = true;

    HardwareExportRequest req;
    req.projectDir         = projDir.string();
    req.outputDir          = outDir.string();
    req.includedScenes     = { "Exported/main.json" };
    req.startupScene       = "Exported/main.json";
    req.includeLooseAssets = true;
    req.writeLaunchScript  = true;

    const HardwarePackageReport rep = ExportHardwarePackage(prof, req);
    ASSERT_TRUE(rep.ok) << (rep.errors.empty() ? "" : rep.errors[0]);
    EXPECT_EQ(rep.templateFilesCopied, 3); // Player.exe, Engine.dll, slang.dll
    EXPECT_GE(rep.strippedDevFiles, 8);    // Editor, Launcher, Cooker, PlayerDebug, PDB, demo Exported, .import, build.json, unused scene

    // Runtime binaries present, dev binaries stripped
    EXPECT_TRUE(fs::is_regular_file(outDir / "Player.exe"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Engine.dll"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "slang.dll"));
    EXPECT_FALSE(fs::exists(outDir / "Editor.exe"));
    EXPECT_FALSE(fs::exists(outDir / "Launcher.exe"));
    EXPECT_FALSE(fs::exists(outDir / "AssetCooker.exe"));
    EXPECT_FALSE(fs::exists(outDir / "PlayerDebug.exe"));
    EXPECT_FALSE(fs::exists(outDir / "Engine.pdb"));
    EXPECT_FALSE(fs::exists(outDir / "Exported" / "Shaders" / "demo_only.slang"));

    // Project assets + compiled C# scripts shipped, sidecars & excluded scenes pruned
    EXPECT_TRUE(fs::is_regular_file(outDir / "Exported" / "main.json"));
    EXPECT_FALSE(fs::exists(outDir / "Exported" / "scratch_unused.json"));
    EXPECT_FALSE(fs::exists(outDir / "Exported" / "build.json"));
    EXPECT_FALSE(fs::exists(outDir / "Exported" / "Shaders" / "rt_scene_v2.slang.import"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Exported" / "Scripts" / "bin" / "GameScripts.dll"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "Play.bat"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "hardware_manifest.json"));
    EXPECT_TRUE(fs::is_regular_file(outDir / "game.pak"));

    // Bundle project.json honors hardware profile + build manifest flag
    ProjectSettings ps;
    ASSERT_TRUE(ps.Load((outDir / "Exported" / "project.json").string()));
    EXPECT_TRUE(ps.startupSceneFromBuild);
    EXPECT_EQ(ps.startupScene, "Exported/main.json");
    EXPECT_EQ(ps.renderBackend, "Vulkan");
    EXPECT_EQ(ps.scriptBackend, "CSharp");
    EXPECT_TRUE(ps.enableRayTracing);

    // Packed game.pak mounts cleanly in VFS
    VirtualFileSystem vfs;
    ASSERT_TRUE(vfs.MountPak(rep.pakPath));
    EXPECT_TRUE(vfs.Exists("main.json"));
    EXPECT_TRUE(vfs.Exists("Scripts/bin/GameScripts.dll"));
}

TEST(HardwareProfile, ExportSteamDeckAndWebTemplates) {
    TempDir dir("cse_test_hw_crossplat");
    const fs::path projDir = dir.path / "proj";
    fs::create_directories(projDir / "Exported");
    { std::ofstream f(projDir / "Exported" / "scene.json"); f << R"({"version":1,"entities":[]})"; }

    // Linux / Steam Deck template
    const fs::path deckTmpl = dir.path / "tmpl_deck";
    fs::create_directories(deckTmpl);
    { std::ofstream f(deckTmpl / "Player"); f << "ELF_PLAYER"; }
    { std::ofstream f(deckTmpl / "libEngine.so"); f << "ELF_ENGINE"; }
    { std::ofstream f(deckTmpl / "Editor"); f << "ELF_EDITOR"; }

    auto deck = HardwareBuildProfile::PresetLinuxSteamDeckVulkan();
    deck.templateDir = deckTmpl.string();
    HardwareExportRequest deckReq;
    deckReq.projectDir = projDir.string();
    deckReq.outputDir  = (dir.path / "out_deck").string();

    const HardwarePackageReport deckRep = ExportHardwarePackage(deck, deckReq);
    ASSERT_TRUE(deckRep.ok) << (deckRep.errors.empty() ? "" : deckRep.errors[0]);
    EXPECT_TRUE(fs::is_regular_file(dir.path / "out_deck" / "Player"));
    EXPECT_TRUE(fs::is_regular_file(dir.path / "out_deck" / "libEngine.so"));
    EXPECT_TRUE(fs::is_regular_file(dir.path / "out_deck" / "play.sh"));
    EXPECT_FALSE(fs::exists(dir.path / "out_deck" / "Editor"));

    // Web/WASM template missing files fails with clear diagnostics
    auto web = HardwareBuildProfile::PresetWebWasmWebGPU();
    web.templateDir = deckTmpl.string(); // wrong platform template
    HardwareExportRequest webReq;
    webReq.projectDir = projDir.string();
    webReq.outputDir  = (dir.path / "out_web").string();
    const HardwarePackageReport webRep = ExportHardwarePackage(web, webReq);
    EXPECT_FALSE(webRep.ok);
    EXPECT_FALSE(webRep.errors.empty());
}

TEST(HardwareProfile, ExportStripsScriptingAndUnshippedAssetsAndCopiesFallbackRuntimeAssets) {
    TempDir dir("cse_test_hw_export_hygiene");
    const fs::path tmplDir = dir.path / "engine_install";
    const fs::path projDir = dir.path / "minimal_game";
    const fs::path outDir  = dir.path / "exported_game";

    // Engine install template carries Player, Engine, Scripting/ SDK, and fallback Shaders/Fonts.
    fs::create_directories(tmplDir / "Scripting");
    fs::create_directories(tmplDir / "Exported" / "Shaders");
    fs::create_directories(tmplDir / "Exported" / "Fonts");
    { std::ofstream f(tmplDir / "Player.exe"); f << "PLAYER"; }
    { std::ofstream f(tmplDir / "Engine.dll"); f << "ENGINE"; }
    { std::ofstream f(tmplDir / "Scripting" / "CatSplat.SDK.dll"); f << "SDK"; }
    { std::ofstream f(tmplDir / "Scripting" / "CatSplat.SDK.xml"); f << "<doc/>"; }
    { std::ofstream f(tmplDir / "Scripting" / "CatSplat.Generators.dll"); f << "GEN"; }
    { std::ofstream f(tmplDir / "Exported" / "Shaders" / "vertex.glsl"); f << "// engine vert"; }
    { std::ofstream f(tmplDir / "Exported" / "Shaders" / "frag.glsl"); f << "// engine frag"; }
    { std::ofstream f(tmplDir / "Exported" / "Fonts" / "Roboto.ttf"); f << "FONT"; }

    // Minimal standalone project has NO copied shaders/fonts, one custom shader override,
    // and an unshipped unlicensed backpack asset that must never land in the bundle.
    fs::create_directories(projDir / "Exported" / "Shaders");
    fs::create_directories(projDir / "Exported" / "Model");
    { std::ofstream f(projDir / "Exported" / "scene.json"); f << R"({"version":1,"entities":[]})"; }
    { std::ofstream f(projDir / "Exported" / "Shaders" / "frag.glsl"); f << "// custom game frag"; }
    { std::ofstream f(projDir / "Exported" / "Model" / "backpack.obj"); f << "o backpack\n"; }

    auto profile = HardwareBuildProfile::PresetWindowsX64Vulkan();
    profile.templateDir = tmplDir.string();
    profile.packAssetsIntoPak = false;

    HardwareExportRequest req;
    req.projectDir = projDir.string();
    req.outputDir  = outDir.string();

    const HardwarePackageReport rep = ExportHardwarePackage(profile, req);
    ASSERT_TRUE(rep.ok) << (rep.errors.empty() ? "" : rep.errors[0]);

    // Scripting/ (Generators, XML docs, SDK copy) must NOT leak into exported game bundles.
    EXPECT_FALSE(fs::exists(outDir / "Scripting" / "CatSplat.Generators.dll"))
        << "ExportHardwarePackage leaked Scripting/CatSplat.Generators.dll into game bundle";
    EXPECT_FALSE(fs::exists(outDir / "Scripting" / "CatSplat.SDK.xml"))
        << "ExportHardwarePackage leaked Scripting/CatSplat.SDK.xml into game bundle";

    // Unlicensed unshipped assets (backpack.*) must be stripped.
    EXPECT_FALSE(fs::exists(outDir / "Exported" / "Model" / "backpack.obj"))
        << "ExportHardwarePackage shipped unlicensed Model/backpack.obj";

    // Missing engine fallback shaders/fonts must be copied from templateDir/Exported/,
    // while project overrides win.
    EXPECT_TRUE(fs::is_regular_file(outDir / "Exported" / "Shaders" / "vertex.glsl"))
        << "ExportHardwarePackage did not copy fallback Exported/Shaders/vertex.glsl from engine install";
    EXPECT_TRUE(fs::is_regular_file(outDir / "Exported" / "Fonts" / "Roboto.ttf"))
        << "ExportHardwarePackage did not copy fallback Exported/Fonts/Roboto.ttf from engine install";
    {
        std::ifstream in(outDir / "Exported" / "Shaders" / "frag.glsl");
        const std::string frag((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(frag.find("custom game frag"), std::string::npos)
            << "Project shader override was clobbered by engine fallback";
    }
}

TEST(HardwareProfile, PakOnlyExportIsCompleteLicenceCleanAndMountsInRuntimeVfs) {
    // EV2.3: With packAssetsIntoPak = true and includeLooseAssets = false,
    // ExportHardwarePackage must pack EVERY shippable asset (fallback engine
    // shaders/fonts including sprite2d_vk.slang, included scenes, project UI,
    // C# assemblies, rewritten project.json), strip dev sidecars and unshipped
    // unlicensed files, emit NO loose Exported/ directory, and boot cleanly
    // through VirtualFileSystem::Global() without loose files on disk.
    TempDir dir("cse_test_hw_pak_only");
    const fs::path tmplDir = dir.path / "engine_install";
    const fs::path projDir = dir.path / "pak_game";
    const fs::path outDir  = dir.path / "dist_pak_only";

    fs::create_directories(tmplDir / "Scripting");
    fs::create_directories(tmplDir / "Exported" / "Shaders");
    fs::create_directories(tmplDir / "Exported" / "Fonts");
    { std::ofstream f(tmplDir / "Player.exe", std::ios::binary); f << "PLAYER"; }
    { std::ofstream f(tmplDir / "Engine.dll", std::ios::binary); f << "ENGINE"; }
    { std::ofstream f(tmplDir / "Scripting" / "CatSplat.Generators.dll", std::ios::binary); f << "GEN"; }
    { std::ofstream f(tmplDir / "Exported" / "Shaders" / "vertex.glsl"); f << "// engine vert"; }
    { std::ofstream f(tmplDir / "Exported" / "Shaders" / "sprite2d_vk.slang"); f << "// engine vk ui"; }
    { std::ofstream f(tmplDir / "Exported" / "Shaders" / "frag.glsl"); f << "// engine frag"; }
    { std::ofstream f(tmplDir / "Exported" / "Fonts" / "Roboto.ttf", std::ios::binary); f << "TTF_DATA"; }

    fs::create_directories(projDir / "Exported" / "Shaders");
    fs::create_directories(projDir / "Exported" / "UI");
    fs::create_directories(projDir / "Exported" / "Model");
    fs::create_directories(projDir / "Exported" / "Materials");
    fs::create_directories(projDir / "Exported" / "Scripts" / "bin");
    {
        std::ofstream f(projDir / "Exported" / "main.json");
        f << R"({"version":1,"entities":[{"name":"PakHero","transform":{"position":[1,2,3]}}]})";
    }
    { std::ofstream f(projDir / "Exported" / "unused_scene.json"); f << R"({"version":1,"entities":[]})"; }
    { std::ofstream f(projDir / "Exported" / "build.json"); f << R"({"version":1})"; }
    { std::ofstream f(projDir / "Exported" / "main.json.import"); f << "guid=1234"; }
    { std::ofstream f(projDir / "Exported" / "Shaders" / "frag.glsl"); f << "// custom game frag"; }
    { std::ofstream f(projDir / "Exported" / "UI" / "menu.cxml"); f << "<Element name=\"root\"><Label name=\"title\" text=\"PAK OK\"/></Element>"; }
    { std::ofstream f(projDir / "Exported" / "UI" / "menu.cstyle"); f << "#title { color: #ff0000; }"; }
    {
        std::ofstream f(projDir / "Exported" / "Model" / "crate.obj");
        f << "mtllib crate.mtl\n"
          << "o Crate\n"
          << "v 0 0 0\nv 1 0 0\nv 0 1 0\n"
          << "usemtl CrateMat\n"
          << "f 1 2 3\n";
    }
    {
        std::ofstream f(projDir / "Exported" / "Model" / "crate.mtl");
        f << "newmtl CrateMat\nKd 0.8 0.4 0.2\n";
    }
    {
        MaterialAsset crateMat;
        crateMat.name = "PakCrateMat";
        crateMat.metallic = 0.75f;
        ASSERT_TRUE(MaterialAsset::Save(crateMat, (projDir / "Exported" / "Materials" / "crate.mat").string()));
    }
    { std::ofstream f(projDir / "Exported" / "Model" / "backpack.obj"); f << "o unlicensed\n"; }
    { std::ofstream f(projDir / "Exported" / "Model" / "diffuse.jpg", std::ios::binary); f << "JPG"; }
    { std::ofstream f(projDir / "Exported" / "Scripts" / "bin" / "GameScripts.dll", std::ios::binary); f << "MZ_CS_GAME"; }
    { std::ofstream f(projDir / "Exported" / "Scripts" / "bin" / "CatSplat.SDK.dll", std::ios::binary); f << "MZ_CS_SDK"; }

    auto prof = HardwareBuildProfile::PresetWindowsX64Vulkan();
    prof.templateDir       = tmplDir.string();
    prof.packAssetsIntoPak = true;

    HardwareExportRequest req;
    req.projectDir         = projDir.string();
    req.outputDir          = outDir.string();
    req.includedScenes     = { "Exported/main.json" };
    req.startupScene       = "Exported/main.json";
    req.includeLooseAssets = false; // PAK-ONLY!
    req.writeLaunchScript  = true;

    const HardwarePackageReport rep = ExportHardwarePackage(prof, req);
    ASSERT_TRUE(rep.ok) << (rep.errors.empty() ? "" : rep.errors[0]);
    EXPECT_TRUE(fs::is_regular_file(outDir / "game.pak"));
    // Pure pak-only bundle must NOT leave a stray loose Exported/ folder behind.
    EXPECT_FALSE(fs::exists(outDir / "Exported"))
        << "Pak-only export created a stray loose Exported/ directory";
    // Must pack project.json + main.json + 3 shaders + font + 2 UI + crate.obj/mtl/mat + 2 C# DLLs = 13 entries.
    EXPECT_GE(rep.pakEntries, 12u) << "Pak-only export packed too few entries (regression to project.json-only)";

    // hardware_manifest.json must report pak-only container AND detect packed GameScripts.dll.
    {
        std::ifstream mfIn(rep.manifestPath);
        ASSERT_TRUE(mfIn.is_open());
        const std::string mfText((std::istreambuf_iterator<char>(mfIn)), std::istreambuf_iterator<char>());
        EXPECT_NE(mfText.find("\"assetContainer\": \"game.pak\""), std::string::npos);
        EXPECT_NE(mfText.find("\"hasCSharpAssembly\": true"), std::string::npos);
    }

    // Verify Application::ResolveWorkingDirectoryPath recognizes a pak-only directory.
    const std::string resolvedWd = Application::ResolveWorkingDirectoryPath(
        { (outDir / "Player.exe").string() },
        (dir.path / "unrelated_cwd").string(),
        outDir.string());
    EXPECT_EQ(fs::weakly_canonical(fs::path(resolvedWd)), fs::weakly_canonical(outDir));

    // Switch cwd to outDir (which has ONLY game.pak, NO loose Exported/) and mount in Global VFS!
    const fs::path prevCwd = fs::current_path();
    struct RestoreGuard {
        fs::path prev;
        ~RestoreGuard() {
            VirtualFileSystem::Global().ClearMounts();
            std::error_code ec;
            fs::current_path(prev, ec);
        }
    } restore{ prevCwd };

    fs::current_path(outDir);
    ASSERT_TRUE(VirtualFileSystem::Global().MountDefaultGamePak(outDir.string()));
    EXPECT_TRUE(VirtualFileSystem::Global().HasMountedPak());
    EXPECT_EQ(VirtualFileSystem::Global().MountedPakEntryCount(), rep.pakEntries);

    // 1. Licence & dev hygiene inside game.pak
    EXPECT_FALSE(VirtualFileSystem::Global().Exists("Exported/Model/backpack.obj"));
    EXPECT_FALSE(VirtualFileSystem::Global().Exists("Exported/Model/diffuse.jpg"));
    EXPECT_FALSE(VirtualFileSystem::Global().Exists("Exported/unused_scene.json"));
    EXPECT_FALSE(VirtualFileSystem::Global().Exists("Exported/build.json"));
    EXPECT_FALSE(VirtualFileSystem::Global().Exists("Exported/main.json.import"));

    // 2. ProjectSettings loads directly from game.pak
    ProjectSettings ps;
    ASSERT_TRUE(ps.Load("Exported/project.json"));
    EXPECT_TRUE(ps.startupSceneFromBuild);
    EXPECT_EQ(ps.startupScene, "Exported/main.json");
    EXPECT_EQ(ps.renderBackend, "Vulkan");

    // 3. SceneSerializer loads the packed scene directly from game.pak
    Scene scene;
    AssetManager assets;
    SceneSerializer ser(scene, assets);
    ASSERT_TRUE(ser.Load("Exported/main.json")) << "SceneSerializer failed to load scene from game.pak";
    bool foundHero = false;
    for (auto [e, nm] : scene.registry.view<Name>().each()) {
        if (nm.value == "PakHero") foundHero = true;
    }
    EXPECT_TRUE(foundHero) << "Packed scene entity missing after VFS load";

    // 4. Shaders (engine fallbacks + project override) & font exist and resolve through VFS
    std::string fragText, vkUiText;
    ASSERT_TRUE(VirtualFileSystem::Global().ReadText("Exported/Shaders/frag.glsl", fragText));
    EXPECT_NE(fragText.find("custom game frag"), std::string::npos);
    ASSERT_TRUE(VirtualFileSystem::Global().ReadText("Exported/Shaders/sprite2d_vk.slang", vkUiText));
    EXPECT_NE(vkUiText.find("engine vk ui"), std::string::npos);
    EXPECT_TRUE(VirtualFileSystem::Global().Exists("Exported/Shaders/vertex.glsl"));
    EXPECT_TRUE(VirtualFileSystem::Global().Exists("Exported/Fonts/Roboto.ttf"));

    const std::string resolvedSlang = Application::ResolveAssetPath(
        "Exported/Shaders/sprite2d_vk.slang", outDir.string(), outDir.string());
    EXPECT_TRUE(fs::is_regular_file(resolvedSlang))
        << "ResolveAssetPath did not materialize shader from mounted game.pak";

    // 5. UI markup & stylesheet load directly from game.pak (no loose Exported/UI/)
    ui::UIDocument uiDoc;
    std::vector<std::string> uiErrors;
    ASSERT_TRUE(ui::UIMarkup::LoadFileInto(uiDoc, "Exported/UI/menu.cxml", uiErrors))
        << (uiErrors.empty() ? "" : uiErrors[0]);
    ui::UIStyleSheet sheet;
    ASSERT_TRUE(sheet.LoadFromFile("Exported/UI/menu.cstyle"));

    // 6. Model::Decode (Assimp + companion .mtl) and MaterialAsset::Load read directly from game.pak
    const ModelCPUData decodedCrate = Model::Decode("Exported/Model/crate.obj");
    ASSERT_TRUE(decodedCrate.valid) << "Model::Decode failed to load OBJ+MTL from mounted game.pak";
    EXPECT_FALSE(decodedCrate.meshes.empty());
    MaterialAsset loadedMat;
    ASSERT_TRUE(MaterialAsset::Load("Exported/Materials/crate.mat", loadedMat));
    EXPECT_EQ(loadedMat.name, "PakCrateMat");
    EXPECT_FLOAT_EQ(loadedMat.metallic, 0.75f);

    // 7. C# assembly resolves & materializes from game.pak with companion SDK DLL
    const std::string resolvedDll = CSharpProject::ResolveDefaultAssemblyPath(
        outDir.string(), outDir.string());
    ASSERT_FALSE(resolvedDll.empty()) << "CSharpProject did not resolve GameScripts.dll from game.pak";
    EXPECT_TRUE(fs::is_regular_file(resolvedDll));
    EXPECT_TRUE(fs::is_regular_file(fs::path(resolvedDll).parent_path() / "CatSplat.SDK.dll"));

    // 8. Loose file override placed on disk outranks game.pak when mounted together
    fs::create_directories(outDir / "Exported" / "Shaders");
    { std::ofstream f(outDir / "Exported" / "Shaders" / "frag.glsl"); f << "// loose hotfix frag"; }
    VirtualFileSystem::Global().ClearMounts();
    ASSERT_TRUE(VirtualFileSystem::Global().MountDefaultGamePak(outDir.string()));
    std::string hotfixText;
    ASSERT_TRUE(VirtualFileSystem::Global().ReadText("Exported/Shaders/frag.glsl", hotfixText));
    EXPECT_NE(hotfixText.find("loose hotfix frag"), std::string::npos);
}

TEST(HardwareProfile, PackageHardwareBuildStripsUnshippedAssetsFromPak) {
    TempDir dir("cse_test_hw_pkg_licence");
    const fs::path tmplDir   = dir.path / "template_win";
    const fs::path cookedDir = dir.path / "cooked";
    const fs::path outDir    = dir.path / "out_game";

    fs::create_directories(tmplDir);
    fs::create_directories(cookedDir / "Model");
    fs::create_directories(cookedDir / "Scenes");
    { std::ofstream f(tmplDir / "Player.exe", std::ios::binary); f << "MZ_PLAYER"; }
    { std::ofstream f(tmplDir / "Engine.dll", std::ios::binary); f << "MZ_ENGINE"; }
    { std::ofstream f(cookedDir / "Scenes" / "level1.json"); f << R"({"version":1,"entities":[]})"; }
    // Every single entry in Player/unshipped_assets.txt plus dev sidecars must be stripped.
    static const char* kAllUnshipped[] = {
        "backpack.obj", "backpack.mtl", "ao.jpg", "diffuse.jpg",
        "normal.png", "roughness.jpg", "specular.jpg", "source_attribution.txt"
    };
    for (const char* name : kAllUnshipped) {
        std::ofstream f(cookedDir / "Model" / name, std::ios::binary);
        f << "UNLICENSED";
    }
    { std::ofstream f(cookedDir / "build.json"); f << R"({"version":1})"; }

    auto prof = HardwareBuildProfile::PresetWindowsX64Vulkan();
    prof.templateDir = tmplDir.string();
    prof.packAssetsIntoPak = true;

    const HardwarePackageReport rep = PackageHardwareBuild(prof, cookedDir.string(), outDir.string());
    ASSERT_TRUE(rep.ok) << (rep.errors.empty() ? "" : rep.errors[0]);
    EXPECT_EQ(rep.pakEntries, 1u); // ONLY Scenes/level1.json (all 8 unshipped files + build.json stripped!)

    VirtualFileSystem vfs;
    ASSERT_TRUE(vfs.MountPak(rep.pakPath));
    EXPECT_TRUE(vfs.Exists("Scenes/level1.json"));
    for (const char* name : kAllUnshipped) {
        EXPECT_FALSE(vfs.Exists(std::string("Model/") + name)) << "Leaked unshipped file: " << name;
    }
    EXPECT_FALSE(vfs.Exists("build.json"));
}
