#include <gtest/gtest.h>

#include "Engine.h"
#include "HubModel.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

    namespace fs = std::filesystem;

    struct ScopedTempDir {
        fs::path path;
        ScopedTempDir() {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("cse_hub_test_" + std::to_string(stamp));
            fs::create_directories(path);
        }
        ~ScopedTempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    void writeDummyFile(const fs::path& p, const std::string& content = "stub") {
        fs::create_directories(p.parent_path());
        std::ofstream out(p);
        out << content;
    }

#ifdef _WIN32
    constexpr const char* kEditorBin = "Editor.exe";
    constexpr const char* kPlayerBin = "Player.exe";
    constexpr const char* kSlangBin  = "slang.dll";
    constexpr const char* kHostBin   = "nethost.dll";
#else
    constexpr const char* kEditorBin = "Editor";
    constexpr const char* kPlayerBin = "Player";
    constexpr const char* kSlangBin  = "libslang.so";
    constexpr const char* kHostBin   = "libnethost.so";
#endif

} // namespace

TEST(StartupWorkingDirectory, ExplicitProjectFlagWins) {
    ScopedTempDir tmp;
    const fs::path projDir = tmp.path / "MyGame";
    const fs::path curDir  = tmp.path / "repo_root";
    const fs::path exeDir  = tmp.path / "bin";
    fs::create_directories(projDir);
    fs::create_directories(curDir / "Exported");
    fs::create_directories(exeDir / "Exported");

    const std::vector<std::string> args = {
        (exeDir / kEditorBin).string(),
        "--project",
        projDir.string(),
        "--vulkan"
    };
    const std::string resolved = MyCoreEngine::Application::ResolveWorkingDirectoryPath(
        args, curDir.string(), exeDir.string());
    ASSERT_FALSE(resolved.empty());
    EXPECT_EQ(fs::weakly_canonical(fs::path(resolved)), fs::weakly_canonical(projDir));

    // Also verify --project=<dir> form
    const std::vector<std::string> eqArgs = {
        (exeDir / kEditorBin).string(),
        "--project=" + projDir.string()
    };
    const std::string eqResolved = MyCoreEngine::Application::ResolveWorkingDirectoryPath(
        eqArgs, curDir.string(), exeDir.string());
    EXPECT_EQ(fs::weakly_canonical(fs::path(eqResolved)), fs::weakly_canonical(projDir));
}

TEST(StartupWorkingDirectory, FallsBackToExeDirWhenCwdLacksExported) {
    ScopedTempDir tmp;
    const fs::path curDir = tmp.path / "repo_root";
    const fs::path exeDir = tmp.path / "out" / "build" / "RelWithDebInfo";
    fs::create_directories(curDir);
    fs::create_directories(exeDir / "Exported");

    const std::vector<std::string> args = {
        (exeDir / kEditorBin).string(),
        "--vulkan"
    };
    const std::string resolved = MyCoreEngine::Application::ResolveWorkingDirectoryPath(
        args, curDir.string(), exeDir.string());
    ASSERT_FALSE(resolved.empty());
    EXPECT_EQ(fs::weakly_canonical(fs::path(resolved)), fs::weakly_canonical(exeDir));
}

TEST(StartupWorkingDirectory, KeepsCwdWhenExportedAlreadyExists) {
    ScopedTempDir tmp;
    const fs::path curDir = tmp.path / "user_project";
    const fs::path exeDir = tmp.path / "bin";
    fs::create_directories(curDir / "Exported");
    fs::create_directories(exeDir / "Exported");

    const std::vector<std::string> args = {
        (exeDir / kEditorBin).string(),
        "--vulkan"
    };
    const std::string resolved = MyCoreEngine::Application::ResolveWorkingDirectoryPath(
        args, curDir.string(), exeDir.string());
    EXPECT_TRUE(resolved.empty());
}

TEST(HubModelTest, DiscoverLocalInstallsAndDetectCapabilities) {
    ScopedTempDir tmp;
    const fs::path repoRoot = tmp.path / "repo";
    const fs::path binDir   = repoRoot / "out" / "build" / "x64-relwithdebinfo-tests" / "build" / "bin" / "RelWithDebInfo";
    writeDummyFile(binDir / kEditorBin);
    writeDummyFile(binDir / kPlayerBin);
    writeDummyFile(binDir / kSlangBin);
    writeDummyFile(binDir / kHostBin);
    writeDummyFile(binDir / "Exported" / "Shaders" / "rt_scene_v2.slang", "// shader");

    hub::HubModel model;
    const int count = model.DiscoverLocalInstalls(binDir, repoRoot);
    ASSERT_EQ(count, 1);
    ASSERT_NE(model.DefaultInstall(), nullptr);

    const auto& inst = *model.DefaultInstall();
    EXPECT_TRUE(inst.isDefault);
    EXPECT_TRUE(inst.autoDetected);
    EXPECT_TRUE(inst.hasVulkan);
    EXPECT_TRUE(inst.hasCSharp);
    EXPECT_TRUE(inst.hasStagedAssets);
    EXPECT_FALSE(inst.playerExe.empty());
}

TEST(HubModelTest, CreateProjectsFromAllTemplatesStageAssetsAndSyncSettings) {
    ScopedTempDir tmp;
    const fs::path binDir = tmp.path / "engine" / "RelWithDebInfo";
    writeDummyFile(binDir / kEditorBin);
    writeDummyFile(binDir / kPlayerBin);
    writeDummyFile(binDir / kSlangBin);
    writeDummyFile(binDir / "Exported" / "Shaders" / "rt_scene_v2.slang", "// rt shader");
    writeDummyFile(binDir / "Exported" / "Fonts" / "JetBrainsMono-Regular.ttf", "font");
    writeDummyFile(binDir / "Exported" / "Model" / "plane.obj", "o plane\n");
    writeDummyFile(binDir / "Exported" / "Model" / "white.png", "png");
    writeDummyFile(binDir / "Exported" / "Model" / "backpack.obj", "o backpack\n");
    writeDummyFile(binDir / "Exported" / "Model" / "platformer_hero.gltf", "{}");
    writeDummyFile(binDir / "Exported" / "Model" / "platformer_enemy.gltf", "{}");
    writeDummyFile(binDir / "Exported" / "Scripts" / "PlatformerHeroController.cs", "class PlatformerHeroController {}");
    writeDummyFile(binDir / "Exported" / "Scripts" / "PlatformerEnemyAI.cs", "class PlatformerEnemyAI {}");
    writeDummyFile(binDir / "Exported" / "Scripts" / "StarCrystalSpin.cs", "class StarCrystalSpin {}");
    writeDummyFile(binDir / "Exported" / "scene.json",
                   "{\"version\":1,\"entities\":[{\"name\":\"PatrolEnemy\"}]}\n");

    hub::HubModel model;
    ASSERT_EQ(model.DiscoverLocalInstalls(binDir), 1);
    const std::string installId = model.DefaultInstall()->id;

    const fs::path workspaceRoot = tmp.path / "projects";
    std::string err;

    ASSERT_TRUE(model.CreateProjectFromTemplate(
        workspaceRoot, "VulkanShowcase", hub::ProjectTemplate::Vulkan3DPBR,
        "Vulkan", "CSharp", installId, err)) << err;
    ASSERT_TRUE(model.CreateProjectFromTemplate(
        workspaceRoot, "FighterArena", hub::ProjectTemplate::Fighting2D,
        "OpenGL", "CSharp", installId, err)) << err;
    ASSERT_TRUE(model.CreateProjectFromTemplate(
        workspaceRoot, "CleanSandbox", hub::ProjectTemplate::Blank,
        "OpenGL", "Null", installId, err)) << err;

    ASSERT_EQ(model.projects().size(), 3u);

    // Verify CleanSandbox (OpenGL Blank) also starts with a clean blank scene
    // and zero Platformer files.
    const fs::path glProj = workspaceRoot / "CleanSandbox";
    EXPECT_FALSE(fs::exists(glProj / "Exported" / "Model" / "platformer_hero.gltf"));
    EXPECT_FALSE(fs::exists(glProj / "Exported" / "Scripts" / "PlatformerHeroController.cs"));
    {
        std::ifstream in(glProj / "Exported" / "scene.json");
        ASSERT_TRUE(in.is_open());
        const nlohmann::json glScene = nlohmann::json::parse(in);
        ASSERT_TRUE(glScene.contains("entities"));
        EXPECT_EQ(glScene["entities"].size(), 2u);
    }

    // Verify staged files for Vulkan3DPBR project: must be a clean blank 3D PBR
    // starter project (never silently copying the Platformer demo or unlicensed backpack).
    const fs::path vkProj = workspaceRoot / "VulkanShowcase";
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Shaders" / "rt_scene_v2.slang"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Model" / "plane.obj"));
    EXPECT_FALSE(fs::exists(vkProj / "Exported" / "Model" / "backpack.obj"));
    EXPECT_FALSE(fs::exists(vkProj / "Exported" / "Model" / "platformer_hero.gltf"));
    EXPECT_FALSE(fs::exists(vkProj / "Exported" / "Model" / "platformer_enemy.gltf"));
    EXPECT_FALSE(fs::exists(vkProj / "Exported" / "Scripts" / "PlatformerHeroController.cs"));
    EXPECT_FALSE(fs::exists(vkProj / "Exported" / "Scripts" / "PlatformerEnemyAI.cs"));
    EXPECT_FALSE(fs::exists(vkProj / "Exported" / "Scripts" / "StarCrystalSpin.cs"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Scripts" / "StarterBehaviour.cs"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "scene.json"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "project.json"));

    {
        std::ifstream in(vkProj / "Exported" / "scene.json");
        ASSERT_TRUE(in.is_open());
        const nlohmann::json vkScene = nlohmann::json::parse(in);
        ASSERT_TRUE(vkScene.contains("entities"));
        EXPECT_EQ(vkScene["entities"].size(), 2u)
            << "Vulkan3DPBR template must start with a clean blank Ground + Main Camera scene";
    }

    // Verify Engine's ProjectSettings parses the generated project.json cleanly
    MyCoreEngine::ProjectSettings ps;
    ASSERT_TRUE(ps.Load((vkProj / "Exported" / "project.json").string()));
    EXPECT_EQ(ps.renderBackend, "Vulkan");
    EXPECT_EQ(ps.scriptBackend, "CSharp");
    EXPECT_TRUE(ps.enableRayTracing);
    EXPECT_EQ(ps.startupScene, "Exported/scene.json");

    // Verify Fighting2D scene has Stage Floor + Fighter_P1 + Fighter_P2 + Stage Camera
    {
        std::ifstream in(workspaceRoot / "FighterArena" / "Exported" / "scene.json");
        ASSERT_TRUE(in.is_open());
        const nlohmann::json scene = nlohmann::json::parse(in);
        ASSERT_TRUE(scene.contains("entities"));
        EXPECT_EQ(scene["entities"].size(), 4u);
    }

    // Verify SyncProjectSettingsToDisk updates Exported/project.json in place
    model.projects()[0].renderBackend = "OpenGL";
    model.projects()[0].scriptBackend = "Wasm";
    model.projects()[0].enableRayTracing = false;
    ASSERT_TRUE(model.SyncProjectSettingsToDisk(0, err)) << err;

    MyCoreEngine::ProjectSettings reloaded;
    ASSERT_TRUE(reloaded.Load((fs::path(model.projects()[0].path) / "Exported" / "project.json").string()));
    EXPECT_EQ(reloaded.renderBackend, "OpenGL");
    EXPECT_EQ(reloaded.scriptBackend, "Wasm");
    EXPECT_FALSE(reloaded.enableRayTracing);

    // Verify BuildLaunchCommand emits --project <path> and --opengl / --vulkan
    hub::LaunchCommand cmd;
    ASSERT_TRUE(model.BuildLaunchCommand(0, /*launchPlayer=*/false, cmd, err)) << err;
    EXPECT_EQ(fs::weakly_canonical(cmd.executable), fs::weakly_canonical(binDir / kEditorBin));
    EXPECT_EQ(fs::weakly_canonical(cmd.workingDir), fs::weakly_canonical(model.projects()[0].path));
    ASSERT_GE(cmd.args.size(), 3u);
    EXPECT_EQ(cmd.args[0], "--project");
    EXPECT_EQ(cmd.args[2], "--opengl");

    // Verify Player launch command
    hub::LaunchCommand playerCmd;
    ASSERT_TRUE(model.BuildLaunchCommand(0, /*launchPlayer=*/true, playerCmd, err)) << err;
    EXPECT_EQ(fs::weakly_canonical(playerCmd.executable), fs::weakly_canonical(binDir / kPlayerBin));

    // Verify Save -> Load persistence round-trip
    const fs::path hubJson = tmp.path / "config" / "hub.json";
    ASSERT_TRUE(model.Save(hubJson));

    hub::HubModel restored;
    ASSERT_TRUE(restored.Load(hubJson));
    ASSERT_EQ(restored.installs().size(), 1u);
    ASSERT_EQ(restored.projects().size(), 3u);
    EXPECT_EQ(restored.projects()[0].renderBackend, "OpenGL");
    EXPECT_EQ(restored.projects()[0].scriptBackend, "Wasm");
}

TEST(HubModelTest, ExportProjectPackageProducesStrippedRunnableBundle) {
    ScopedTempDir tmp;
    const fs::path binDir = tmp.path / "engine" / "RelWithDebInfo";
    writeDummyFile(binDir / kEditorBin, "EDITOR");
    writeDummyFile(binDir / kPlayerBin, "PLAYER");
    writeDummyFile(binDir / "Engine.dll", "ENGINE");
    writeDummyFile(binDir / "Engine.pdb", "PDB");
    writeDummyFile(binDir / "Launcher.exe", "HUB");
    writeDummyFile(binDir / "Exported" / "Shaders" / "rt_scene_v2.slang", "// shader");
    writeDummyFile(binDir / "Exported" / "Model" / "plane.obj", "o plane\n");

    hub::HubModel model;
    ASSERT_EQ(model.DiscoverLocalInstalls(binDir), 1);
    const std::string installId = model.DefaultInstall()->id;

    std::string err;
    ASSERT_TRUE(model.CreateProjectFromTemplate(
        tmp.path / "projects", "ExportDemo", hub::ProjectTemplate::Vulkan3DPBR,
        "Vulkan", "CSharp", installId, err)) << err;

    // Simulate a compiled GameScripts.dll inside the project
    const fs::path projPath(model.projects()[0].path);
    writeDummyFile(projPath / "Exported" / "Scripts" / "bin" / "GameScripts.dll", "CS_DLL");

    const fs::path exportOut = tmp.path / "dist" / "ExportDemo-Win64";
    const hub::ExportSummary sum = model.ExportProjectPackage(
        0, hub::ExportTargetPreset::WindowsX64Vulkan, exportOut);

#ifdef _WIN32
    ASSERT_TRUE(sum.ok) << sum.error;
    EXPECT_TRUE(fs::is_regular_file(exportOut / "Player.exe"));
    EXPECT_TRUE(fs::is_regular_file(exportOut / "Engine.dll"));
    EXPECT_TRUE(fs::is_regular_file(exportOut / "Play.bat"));
    EXPECT_TRUE(fs::is_regular_file(exportOut / "hardware_manifest.json"));
    EXPECT_TRUE(fs::is_regular_file(exportOut / "Exported" / "scene.json"));
    EXPECT_TRUE(fs::is_regular_file(exportOut / "Exported" / "Scripts" / "bin" / "GameScripts.dll"));
    EXPECT_FALSE(fs::exists(exportOut / "Editor.exe"));
    EXPECT_FALSE(fs::exists(exportOut / "Launcher.exe"));
    EXPECT_FALSE(fs::exists(exportOut / "Engine.pdb"));
#else
    (void)sum;
#endif
}

TEST(HubModelTest, CreateProjectGeneratesIdeWorkspaceAndEscapesXmlPaths) {
    ScopedTempDir tmp;
    // Deliberately include '&' in the engine path to catch unescaped XML attributes.
    const fs::path binDir = tmp.path / "Engine & SDK" / "RelWithDebInfo";
    writeDummyFile(binDir / kEditorBin, "EDITOR");
    writeDummyFile(binDir / kPlayerBin, "PLAYER");
    writeDummyFile(binDir / "Scripting" / "CatSplat.SDK.dll", "SDK");
    writeDummyFile(binDir / "Scripting" / "CatSplat.Generators.dll", "GEN");

    hub::HubModel model;
    ASSERT_EQ(model.DiscoverLocalInstalls(binDir), 1);
    const std::string installId = model.DefaultInstall()->id;

    std::string err;
    ASSERT_TRUE(model.CreateProjectFromTemplate(
        tmp.path / "projects", "MyIdeGame", hub::ProjectTemplate::Vulkan3DPBR,
        "Vulkan", "CSharp", installId, err)) << err;

    const fs::path projPath(model.projects()[0].path);
    EXPECT_TRUE(fs::is_regular_file(projPath / "GameScripts.csproj"))
        << "Expected GameScripts.csproj in new Hub project";
    EXPECT_TRUE(fs::is_regular_file(projPath / "CatSplat.SDK.props"))
        << "Expected auto-synced CatSplat.SDK.props in new Hub project";
    EXPECT_TRUE(fs::is_regular_file(projPath / "MyIdeGame.sln"))
        << "Expected <ProjectName>.sln in new Hub project";
    EXPECT_TRUE(fs::is_regular_file(projPath / ".vscode" / "settings.json"))
        << "Expected .vscode/settings.json for VS Code / Roslyn LSP";
    EXPECT_TRUE(fs::is_regular_file(projPath / ".vscode" / "extensions.json"))
        << "Expected .vscode/extensions.json recommending C# Dev Kit";
    EXPECT_TRUE(fs::is_regular_file(projPath / ".editorconfig"))
        << "Expected .editorconfig in new Hub project";

    auto readAll = [](const fs::path& p) {
        std::ifstream in(p);
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    };
    const std::string propsXml = readAll(projPath / "CatSplat.SDK.props");
    EXPECT_NE(propsXml.find("Engine &amp; SDK"), std::string::npos)
        << "CatSplat.SDK.props must XML-escape '&' in SDK paths";
    const std::string csprojXml = readAll(projPath / "GameScripts.csproj");
    EXPECT_EQ(csprojXml.find("<BaseIntermediateOutputPath>"), std::string::npos)
        << "Hub-generated GameScripts.csproj must not set BaseIntermediateOutputPath inside SDK project";
    EXPECT_NE(csprojXml.find("Engine &amp; SDK"), std::string::npos)
        << "Hub-generated GameScripts.csproj must XML-escape '&' in fallback paths";
}

TEST(HubModelTest, ProbeReadsEngineManifestAndScriptingSubdirAndExportStripsDevFiles) {
    ScopedTempDir tmp;
    const fs::path binDir = tmp.path / "CatSplatEngine-2.3.1";
    writeDummyFile(binDir / kEditorBin, "EDITOR");
    writeDummyFile(binDir / kPlayerBin, "PLAYER");
    writeDummyFile(binDir / "Engine.dll", "ENGINE");
    // Only Scripting/ subdir exists (no nethost.dll, no Exported/Scripts/)
    writeDummyFile(binDir / "Scripting" / "CatSplat.SDK.dll", "SDK");
    writeDummyFile(binDir / "Scripting" / "CatSplat.Generators.dll", "GEN");
    writeDummyFile(binDir / "Exported" / "Shaders" / "vertex.glsl", "// engine vert");
    writeDummyFile(binDir / "Exported" / "Fonts" / "Roboto.ttf", "FONT");
    writeDummyFile(binDir / "engine_manifest.json",
                   R"({"version":"2.3.1","name":"Cat Splat Engine 2.3.1","channel":"stable"})");

    hub::HubModel model;
    ASSERT_EQ(model.DiscoverLocalInstalls(binDir), 1);
    const auto* inst = model.DefaultInstall();
    ASSERT_NE(inst, nullptr);
    EXPECT_TRUE(inst->hasCSharp)
        << "HubModel failed to detect C# SDK under <binDir>/Scripting/";
    EXPECT_EQ(inst->version, "2.3.1")
        << "HubModel did not read version from engine_manifest.json";

    // Minimal project with unlicensed backpack.obj and no shaders of its own
    const fs::path projDir = tmp.path / "MinimalProj";
    writeDummyFile(projDir / "Exported" / "scene.json", R"({"version":1,"entities":[]})");
    writeDummyFile(projDir / "Exported" / "project.json", R"({"startupScene":"Exported/scene.json"})");
    writeDummyFile(projDir / "Exported" / "Model" / "backpack.obj", "o backpack\n");
    std::string err;
    ASSERT_TRUE(model.AddExistingProject(projDir, err)) << err;

    const fs::path exportOut = tmp.path / "ExportOut";
    const hub::ExportSummary sum = model.ExportProjectPackage(
        0, hub::ExportTargetPreset::WindowsX64Vulkan, exportOut);
#ifdef _WIN32
    ASSERT_TRUE(sum.ok) << sum.error;
    EXPECT_FALSE(fs::exists(exportOut / "Scripting" / "CatSplat.Generators.dll"))
        << "Hub export leaked Scripting/CatSplat.Generators.dll";
    EXPECT_FALSE(fs::exists(exportOut / "Exported" / "Model" / "backpack.obj"))
        << "Hub export shipped unlicensed Model/backpack.obj";
    EXPECT_TRUE(fs::is_regular_file(exportOut / "Exported" / "Shaders" / "vertex.glsl"))
        << "Hub export did not bundle fallback engine shader";
#else
    (void)sum;
#endif
}

TEST(HubModelTest, LocalSourceBuildManifestUpdatesVersionWhilePreservingPresetIds) {
    ScopedTempDir tmp;
    const fs::path repo = tmp.path / "repo";
    const fs::path relBin = repo / "out" / "build" / "x64-relwithdebinfo" / "build" / "bin" / "RelWithDebInfo";
    const fs::path dbgBin = repo / "out" / "build" / "x64-debug" / "build" / "bin" / "Debug";
    for (const fs::path& dir : { relBin, dbgBin }) {
        writeDummyFile(dir / kEditorBin, "EDITOR");
        writeDummyFile(dir / "engine_manifest.json",
                       R"({"schemaVersion":1,"version":"2.0.3-dev.2","channel":"local"})");
    }

    hub::HubModel model;
    ASSERT_EQ(model.DiscoverLocalInstalls({}, repo), 2);
    ASSERT_EQ(model.installs().size(), 2u);
    for (const auto& inst : model.installs()) {
        EXPECT_EQ(inst.version, "2.0.3-dev.2");
        EXPECT_EQ(inst.channel, "local");
        EXPECT_NE(inst.id.find("x64-"), std::string::npos) << inst.id;
    }
    EXPECT_NE(model.installs()[0].id, model.installs()[1].id);
}
