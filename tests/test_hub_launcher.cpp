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
        "Vulkan", "Null", installId, err)) << err;

    ASSERT_EQ(model.projects().size(), 3u);

    // Verify staged files for Vulkan3DPBR project
    const fs::path vkProj = workspaceRoot / "VulkanShowcase";
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Shaders" / "rt_scene_v2.slang"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Model" / "plane.obj"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Model" / "backpack.obj"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "Scripts" / "StarterBehaviour.cs"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "scene.json"));
    EXPECT_TRUE(fs::is_regular_file(vkProj / "Exported" / "project.json"));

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
