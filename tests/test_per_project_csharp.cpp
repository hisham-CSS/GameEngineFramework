#include <gtest/gtest.h>

#include "Engine.h"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

    namespace fs = std::filesystem;

    struct ScopedTempDir {
        fs::path path;
        ScopedTempDir() {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("cse_per_proj_cs_" + std::to_string(stamp));
            fs::create_directories(path);
        }
        ~ScopedTempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    bool hasDotnetSdk() {
#ifdef _WIN32
        return std::system("dotnet --version > nul 2>&1") == 0;
#else
        return std::system("dotnet --version > /dev/null 2>&1") == 0;
#endif
    }

    int runDotnetBuild(const fs::path& csprojPath) {
        std::string cmd = "dotnet build \"" + csprojPath.string() + "\" -c Release --nologo -v minimal";
#ifdef _WIN32
        cmd += " > nul 2>&1";
#else
        cmd += " > /dev/null 2>&1";
#endif
        return std::system(cmd.c_str());
    }

} // namespace

TEST(PerProjectCSharp, ResolveLayoutAndGenerateCsprojXml) {
    ScopedTempDir tmp;
    const fs::path projDir = tmp.path / "MyStandaloneGame";
    fs::create_directories(projDir / "Exported" / "Scripts");

    const std::string repoRoot = CSE_REPO_ROOT;
    const auto sdk = MyCoreEngine::CSharpProject::FindSdk("", repoRoot);
    ASSERT_TRUE(sdk.isValid()) << "Expected CatSplat.SDK and CatSplat.Generators in repo root: " << repoRoot;

    MyCoreEngine::CSharpProjectLayout layout;
    std::string err;
    ASSERT_TRUE(MyCoreEngine::CSharpProject::EnsureProjectFile(
        projDir.string(), "", repoRoot, layout, err)) << err;

    EXPECT_TRUE(layout.isIsolatedProject);
    EXPECT_TRUE(fs::is_regular_file(layout.csprojPath));
    EXPECT_EQ(fs::path(layout.csprojPath).filename(), "GameScripts.csproj");
    EXPECT_EQ(fs::path(layout.assemblyPath).filename(), "GameScripts.dll");

    // Verify the generated .csproj includes Exported/Scripts/**/*.cs and outputs into Exported/Scripts/bin/
    std::ifstream in(layout.csprojPath);
    ASSERT_TRUE(in.is_open());
    const std::string xml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    EXPECT_NE(xml.find("Exported/Scripts/**/*.cs"), std::string::npos);
    EXPECT_NE(xml.find("Exported/Scripts/bin/"), std::string::npos);
    EXPECT_NE(xml.find("CatSplat.SDK"), std::string::npos);
    EXPECT_NE(xml.find("CatSplat.Generators"), std::string::npos);
}

TEST(PerProjectCSharp, IsolatedProjectCompilesLoadsReflectsAndHotReloadsLive) {
    MyCoreEngine::RegisterBuiltinScriptBackends();
    if (!MyCoreEngine::ScriptBackendRegistry::IsRegistered("CSharp")) {
        GTEST_SKIP() << "CoreCLR C# backend not enabled in this build";
    }
    if (!hasDotnetSdk()) {
        GTEST_SKIP() << "dotnet SDK not available on PATH";
    }

    ScopedTempDir tmp;
    const fs::path projDir = tmp.path / "IsolatedGame";
    const fs::path scriptsDir = projDir / "Exported" / "Scripts";
    fs::create_directories(scriptsDir);

    // 1. Write a custom C# script inside this isolated project (completely outside the repo)
    const fs::path csFile = scriptsDir / "SpinProbeBehaviour.cs";
    {
        std::ofstream out(csFile);
        ASSERT_TRUE(out.is_open());
        out << MyCoreEngine::CSharpProject::StarterBehaviourSource("SpinProbeBehaviour", "IsolatedGame");
    }
    EXPECT_TRUE(MyCoreEngine::CSharpProject::HasCSharpSourceFiles(projDir.string()));

    // 2. Generate GameScripts.csproj and compile with `dotnet build`
    const std::string repoRoot = CSE_REPO_ROOT;
    MyCoreEngine::CSharpProjectLayout layout;
    std::string err;
    ASSERT_TRUE(MyCoreEngine::CSharpProject::EnsureProjectFile(
        projDir.string(), "", repoRoot, layout, err)) << err;

    ASSERT_EQ(runDotnetBuild(layout.csprojPath), 0)
        << "Isolated project dotnet build failed for " << layout.csprojPath;

    const std::string resolvedDll = MyCoreEngine::CSharpProject::ResolveDefaultAssemblyPath(
        projDir.string(), "", repoRoot);
    ASSERT_TRUE(fs::is_regular_file(resolvedDll))
        << "Expected compiled project assembly at " << resolvedDll;

    // 3. Boot CoreCLR ScriptWorld against the isolated project's GameScripts.dll
    MyCoreEngine::ScriptSettings ss;
    ss.scriptDirectory     = scriptsDir.string();
    ss.defaultAssemblyPath = resolvedDll;

    MyCoreEngine::ScriptWorld world;
    ASSERT_TRUE(world.SetBackend("CSharp", ss));

    // Verify Roslyn-generated type registry reflects SpinProbeBehaviour before Play
    const auto typesV1 = world.AvailableScriptTypes();
    bool foundSpin = false;
    for (const auto& t : typesV1) {
        if (t.shortName == "SpinProbeBehaviour") foundSpin = true;
    }
    EXPECT_TRUE(foundSpin) << "Expected SpinProbeBehaviour in AvailableScriptTypes()";

    entt::registry reg;
    const entt::entity e = reg.create();
    auto& tf = reg.emplace<Transform>(e);
    tf.rotation = glm::vec3(0.0f, 0.0f, 0.0f);
    auto& sc = reg.emplace<MyCoreEngine::ScriptComponent>(e);
    sc.path = "SpinProbeBehaviour.cs";

    world.Build(reg);
    world.Start(reg);

    // Verify [SerializeField] Speed (default 35.0f) is exposed and drives OnUpdate
    const auto fields = world.GetEntityScriptFields(e);
    bool foundSpeed = false;
    for (const auto& f : fields) {
        if (f.name == "Speed" && f.type == "float") foundSpeed = true;
    }
    EXPECT_TRUE(foundSpeed);

    float speedVal = 0.0f;
    ASSERT_TRUE(world.GetEntityScriptFloat(e, "Speed", speedVal));
    EXPECT_NEAR(speedVal, 35.0f, 0.01f);

    world.Update(reg, 1.0f);
    EXPECT_NEAR(reg.get<Transform>(e).rotation.y, 35.0f, 0.05f);

    // 4. Add a SECOND C# script and rebuild WHILE CoreCLR is live in-process
    //    (verifies shadow-copying prevents Windows DLL file-locking errors!)
    {
        std::ofstream out(scriptsDir / "SecondProbeBehaviour.cs");
        ASSERT_TRUE(out.is_open());
        out << MyCoreEngine::CSharpProject::StarterBehaviourSource("SecondProbeBehaviour", "IsolatedGame");
    }
    ASSERT_EQ(runDotnetBuild(layout.csprojPath), 0)
        << "Live hot-reload dotnet build failed while CoreCLR was loaded!";

    world.Rebuild(reg);
    const auto typesV2 = world.AvailableScriptTypes();
    bool foundSecond = false;
    for (const auto& t : typesV2) {
        if (t.shortName == "SecondProbeBehaviour") foundSecond = true;
    }
    EXPECT_TRUE(foundSecond) << "Expected hot-reloaded SecondProbeBehaviour in AvailableScriptTypes()";

    world.Clear();
}
