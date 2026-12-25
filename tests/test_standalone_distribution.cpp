#include <gtest/gtest.h>

#include "Engine.h"
#include "HubModel.h"
#include "OsShell.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

    namespace fs = std::filesystem;

    struct ScopedTempDir {
        fs::path path;
        explicit ScopedTempDir(const char* prefix) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / (std::string(prefix) + "_" + std::to_string(stamp));
            fs::create_directories(path);
        }
        ~ScopedTempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    void writeText(const fs::path& p, const std::string& body) {
        std::error_code ec;
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(out.is_open()) << "Failed to write " << p.string();
        out << body;
    }

    std::string readText(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    }

} // namespace

// EV2.2: One boot order, and a standalone project without the fighter can boot.
TEST(StandaloneDistribution, PlayerBootOrderHonorsCliBuildManifestAndMissingTitle) {
    using MyCoreEngine::ProjectSettings;

    ProjectSettings ps;
    ps.startupScene = "Exported/my_level.json";
    ps.startupSceneFromBuild = false;
    const std::string titleFe = "Exported/UntitledFighter/menu.json";

    // 1. Explicit CLI scene beats everything, even with a linked title & build flag.
    ps.startupSceneFromBuild = true;
    EXPECT_EQ(ProjectSettings::ResolveBootScenePath("Exported/debug.json", titleFe, ps, true),
              "Exported/debug.json");

    // 2. Build manifest (startupSceneFromBuild=true) beats a linked title front end.
    EXPECT_EQ(ProjectSettings::ResolveBootScenePath("", titleFe, ps, true),
              "Exported/my_level.json")
        << "startupSceneFromBuild=true must outrank TitleFrontEndScene()";

    // 3. When startupSceneFromBuild=false and titleFrontEnd exists, title wins (dev/title default).
    ps.startupSceneFromBuild = false;
    EXPECT_EQ(ProjectSettings::ResolveBootScenePath("", titleFe, ps, true),
              titleFe);

    // 4. When titleFrontEnd does NOT exist on disk (e.g. Hub standalone project without fighter),
    //    must fall back to project.json's startupScene instead of failing to load menu.json!
    EXPECT_EQ(ProjectSettings::ResolveBootScenePath("", titleFe, ps, false),
              "Exported/my_level.json")
        << "Missing title front end must fall back to project.json startupScene";

    // 5. Title-free build (CSE_TITLE=NONE -> empty titleFrontEnd) always boots project.json.
    EXPECT_EQ(ProjectSettings::ResolveBootScenePath("", "", ps, false),
              "Exported/my_level.json");
}

// ADR-027: Engine-install asset fallback search path lets standalone game projects
// omit copies of engine shaders/fonts/layouts while keeping project overrides first.
TEST(StandaloneDistribution, AssetPathPrefersProjectAndFallsBackToEngineInstall) {
    ScopedTempDir tmp("cse_asset_fallback");
    const fs::path engineDir  = tmp.path / "EngineInstall";
    const fs::path projectDir = tmp.path / "MyGame";

    writeText(engineDir  / "Exported" / "Shaders" / "vertex.glsl", "// engine vert");
    writeText(engineDir  / "Exported" / "Shaders" / "frag.glsl",   "// engine frag");
    writeText(engineDir  / "Exported" / "Fonts"   / "Roboto.ttf",  "FONT");
    writeText(projectDir / "Exported" / "Shaders" / "frag.glsl",   "// custom game frag");

    // Project override wins over engine default.
    const std::string frag = MyCoreEngine::Application::ResolveAssetPath(
        "Exported/Shaders/frag.glsl", projectDir.string(), engineDir.string());
    EXPECT_EQ(fs::weakly_canonical(frag),
              fs::weakly_canonical(projectDir / "Exported" / "Shaders" / "frag.glsl"));

    // Missing project shader falls back to Engine install Exported/.
    const std::string vert = MyCoreEngine::Application::ResolveAssetPath(
        "Exported/Shaders/vertex.glsl", projectDir.string(), engineDir.string());
    EXPECT_EQ(fs::weakly_canonical(vert),
              fs::weakly_canonical(engineDir / "Exported" / "Shaders" / "vertex.glsl"))
        << "ResolveAssetPath did not fall back to engine install directory";

    // Missing project font falls back to Engine install Exported/.
    const std::string font = MyCoreEngine::Application::ResolveAssetPath(
        "Exported/Fonts/Roboto.ttf", projectDir.string(), engineDir.string());
    EXPECT_EQ(fs::weakly_canonical(font),
              fs::weakly_canonical(engineDir / "Exported" / "Fonts" / "Roboto.ttf"));

    // Missing in both returns the original relative path unchanged.
    EXPECT_EQ(MyCoreEngine::Application::ResolveAssetPath(
                  "Exported/Shaders/does_not_exist.glsl", projectDir.string(), engineDir.string()),
              "Exported/Shaders/does_not_exist.glsl");
}

// ADR-027: Sibling engine tools (AssetCooker) must resolve from the Engine executable
// directory even when the Editor was launched with `--project <dir>` (cwd != exeDir).
TEST(StandaloneDistribution, SiblingToolResolvesBesideExeDirUnderStandaloneProject) {
    ScopedTempDir tmp("cse_sibling_tool");
    const fs::path engineDir  = tmp.path / "EngineInstall";
    const fs::path projectDir = tmp.path / "StandaloneProject";
    fs::create_directories(projectDir);

#ifdef _WIN32
    const fs::path expectedCooker = engineDir / "AssetCooker.exe";
#else
    const fs::path expectedCooker = engineDir / "AssetCooker";
#endif
    writeText(expectedCooker, "COOKER");

    const fs::path resolved = editor::ResolveSiblingToolPath("AssetCooker", engineDir, projectDir);
    EXPECT_EQ(fs::weakly_canonical(resolved), fs::weakly_canonical(expectedCooker))
        << "AssetCooker did not resolve from exeDir when cwd is a standalone project";
}

// EV2.9: Hub must never overwrite a hub.json it could not parse.
TEST(StandaloneDistribution, HubModelRefusesToOverwriteMalformedHubJson) {
    ScopedTempDir tmp("cse_hub_corrupt");
    const fs::path cfgPath = tmp.path / "hub.json";
    const std::string brokenJson = "{ \"projects\": [ { \"name\": \"Important\" INVALID";
    writeText(cfgPath, brokenJson);

    hub::HubModel model;
    EXPECT_FALSE(model.Load(cfgPath));
    EXPECT_EQ(model.lastLoadStatus(), hub::HubLoadStatus::Malformed);
    EXPECT_FALSE(model.safeToSave());
    EXPECT_FALSE(model.lastLoadError().empty());

    // Save() must refuse while Malformed, leaving the original file byte-for-byte intact.
    EXPECT_FALSE(model.Save(cfgPath))
        << "HubModel::Save must refuse when Load() saw a malformed hub.json";
    EXPECT_EQ(readText(cfgPath), brokenJson)
        << "Malformed hub.json was overwritten on disk!";

    // Missing hub.json is NOT malformed — safeToSave() is true.
    hub::HubModel fresh;
    const fs::path freshPath = tmp.path / "fresh_hub.json";
    EXPECT_TRUE(fresh.Load(freshPath));
    EXPECT_EQ(fresh.lastLoadStatus(), hub::HubLoadStatus::Missing);
    EXPECT_TRUE(fresh.safeToSave());
    EXPECT_TRUE(fresh.Save(freshPath));
    EXPECT_TRUE(fs::is_regular_file(freshPath));
}
