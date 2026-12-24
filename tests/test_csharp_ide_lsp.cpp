#include <gtest/gtest.h>

#include "Engine.h"
#include "OsShell.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

    namespace fs = std::filesystem;

    struct ScopedTempDir {
        fs::path path;
        ScopedTempDir() {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / ("cse_ide_lsp_" + std::to_string(stamp));
            fs::create_directories(path);
        }
        ~ScopedTempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    struct ScopedCwd {
        fs::path prev;
        explicit ScopedCwd(const fs::path& next) {
            std::error_code ec;
            prev = fs::current_path(ec);
            fs::current_path(next, ec);
        }
        ~ScopedCwd() {
            std::error_code ec;
            if (!prev.empty()) fs::current_path(prev, ec);
        }
    };

    std::string readText(const fs::path& p) {
        std::ifstream in(p);
        if (!in.is_open()) return {};
        return std::string((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
    }

    bool hasDotnetSdk() {
#ifdef _WIN32
        return std::system("dotnet --version > nul 2>&1") == 0;
#else
        return std::system("dotnet --version > /dev/null 2>&1") == 0;
#endif
    }

    int runCommandCapture(const std::string& cmd, std::string& outText) {
        outText.clear();
        const std::string full = cmd + " 2>&1";
#ifdef _WIN32
        FILE* pipe = _popen(full.c_str(), "r");
#else
        FILE* pipe = popen(full.c_str(), "r");
#endif
        if (!pipe) return -1;
        char buf[512];
        while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
            outText += buf;
        }
#ifdef _WIN32
        return _pclose(pipe);
#else
        return pclose(pipe);
#endif
    }

} // namespace

// 1. MSBuild / Roslyn design-time hygiene on generated GameScripts.csproj:
//    - Must NOT place <BaseIntermediateOutputPath> inside <Project Sdk="Microsoft.NET.Sdk">
//      (breaks MSBuildProjectExtensionsPath / NuGet / Roslyn LSP design-time builds).
//    - Must exclude Exported/Scripts/bin/** and Exported/Scripts/obj/** from <Compile>.
//    - Must emit compiler-generated files so IDEs can inspect CatSplatGeneratedRegistry.g.cs.
//    - Must import auto-refreshed CatSplat.SDK.props so user edits to GameScripts.csproj
//      survive engine path upgrades without breaking IntelliSense.
TEST(CSharpIdeLsp, GeneratedCsprojIsCleanForRoslynDesignTimeBuilds) {
    MyCoreEngine::CSharpSdkPaths sdk;
    sdk.sdkDll        = "C:/Engine & Tools/Scripting/CatSplat.SDK.dll";
    sdk.generatorsDll = "C:/Engine & Tools/Scripting/CatSplat.Generators.dll";

    const std::string xml = MyCoreEngine::CSharpProject::GenerateCsprojXml("GameScripts", sdk);
    EXPECT_EQ(xml.find("<BaseIntermediateOutputPath>"), std::string::npos)
        << "BaseIntermediateOutputPath inside <Project Sdk=...> breaks Roslyn/MSBuild design-time builds";
    EXPECT_NE(xml.find("Exclude=\"Exported/Scripts/bin/**;Exported/Scripts/obj/**\""), std::string::npos)
        << "Compile item must exclude bin/** and obj/** under Exported/Scripts";
    EXPECT_NE(xml.find("<EmitCompilerGeneratedFiles>true</EmitCompilerGeneratedFiles>"), std::string::npos)
        << "EmitCompilerGeneratedFiles should be enabled for IDE inspection";
    EXPECT_NE(xml.find("<Import Project=\"CatSplat.SDK.props\""), std::string::npos)
        << "GameScripts.csproj should import regenerated CatSplat.SDK.props";
    EXPECT_NE(xml.find("Engine &amp; Tools"), std::string::npos)
        << "Paths containing '&' must be XML-escaped";
}

// 2. Repo-level Scripting/CatSplat.Scripting.sln must exist and compile cleanly
//    so developers opening the repo get full Roslyn LSP IntelliSense across
//    CatSplat.SDK, CatSplat.Generators, and Editor/src/Exported/Scripts/*.cs.
TEST(CSharpIdeLsp, RepoScriptingSolutionExistsAndCompilesCleanly) {
    const fs::path sln = fs::path(CSE_REPO_ROOT) / "Scripting" / "CatSplat.Scripting.sln";
    ASSERT_TRUE(fs::is_regular_file(sln))
        << "Expected repo-level C# solution at " << sln.string();

    const std::string text = readText(sln);
    EXPECT_NE(text.find("CatSplat.SDK.csproj"), std::string::npos);
    EXPECT_NE(text.find("CatSplat.Generators.csproj"), std::string::npos);
    EXPECT_NE(text.find("CatSplat.SampleScripts.csproj"), std::string::npos);

    if (!hasDotnetSdk()) {
        GTEST_SKIP() << "dotnet SDK not available on PATH";
    }
    std::string out;
    const int rc = runCommandCapture(
        "dotnet build \"" + sln.string() + "\" -c Release --nologo -v minimal -p:Platform=\"Any CPU\"",
        out);
    EXPECT_EQ(rc, 0) << "dotnet build of CatSplat.Scripting.sln failed:\n" << out;
}

// 3. CatSplat.SDK must build with GenerateDocumentationFile=true and produce
//    CatSplat.SDK.xml carrying rich XML doc summaries for EntityBehaviour/Entity/World/Input/Physics.
TEST(CSharpIdeLsp, SdkProducesXmlDocumentationFileWithRichSummaries) {
    if (!hasDotnetSdk()) {
        GTEST_SKIP() << "dotnet SDK not available on PATH";
    }
    const fs::path sdkProj = fs::path(CSE_REPO_ROOT) / "Scripting" / "CatSplat.SDK" / "CatSplat.SDK.csproj";
    ASSERT_TRUE(fs::is_regular_file(sdkProj));

    ScopedTempDir tmp;
    const fs::path outDir = tmp.path / "sdk_out";
    std::string out;
    const int rc = runCommandCapture(
        "dotnet build \"" + sdkProj.string() + "\" -c Release -o \"" + outDir.string() +
        "\" --nologo -v minimal -p:Platform=\"Any CPU\"",
        out);
    ASSERT_EQ(rc, 0) << "CatSplat.SDK build failed:\n" << out;

    const fs::path xmlDoc = outDir / "CatSplat.SDK.xml";
    ASSERT_TRUE(fs::is_regular_file(xmlDoc))
        << "CatSplat.SDK.xml was not generated beside CatSplat.SDK.dll (missing GenerateDocumentationFile=true)";

    const std::string xml = readText(xmlDoc);
    EXPECT_NE(xml.find("T:CatSplat.SDK.EntityBehaviour"), std::string::npos);
    EXPECT_NE(xml.find("T:CatSplat.SDK.Entity"), std::string::npos);
    EXPECT_NE(xml.find("T:CatSplat.SDK.World"), std::string::npos);
    EXPECT_NE(xml.find("T:CatSplat.SDK.Input"), std::string::npos);
    EXPECT_NE(xml.find("T:CatSplat.SDK.Physics"), std::string::npos);
    EXPECT_NE(xml.find("M:CatSplat.SDK.Entity.AddForce"), std::string::npos);
    EXPECT_NE(xml.find("M:CatSplat.SDK.World.FindByName"), std::string::npos);
}

// 4. Roslyn source generator must emit live diagnostics CSE001-CSE006 for common
//    authoring mistakes instead of silently skipping scripts and fields.
TEST(CSharpIdeLsp, RoslynGeneratorEmitsDiagnosticsCSE001ThroughCSE006) {
    if (!hasDotnetSdk()) {
        GTEST_SKIP() << "dotnet SDK not available on PATH";
    }
    ScopedTempDir tmp;
    const fs::path projDir = tmp.path / "DiagProbe";
    const fs::path scriptsDir = projDir / "Exported" / "Scripts";
    fs::create_directories(scriptsDir);

    // Trigger CSE001 (non-public SerializeField), CSE002 (static/readonly SerializeField),
    // CSE003 (unsupported type SerializeField), CSE004 (internal EntityBehaviour),
    // CSE005 (missing public parameterless ctor), and CSE006 (duplicate short name).
    {
        std::ofstream f(scriptsDir / "DiagCases.cs");
        ASSERT_TRUE(f.is_open());
        f << "using System;\n"
          << "using CatSplat.SDK;\n\n"
          << "namespace FirstNs {\n"
          << "    public sealed class FieldWarnings : EntityBehaviour {\n"
          << "        [SerializeField] private float _hidden = 1f;\n"
          << "        [SerializeField] public static float StaticVal = 2f;\n"
          << "        [SerializeField] public readonly float ReadonlyVal = 3f;\n"
          << "        [SerializeField] public DateTime UnsupportedField;\n"
          << "    }\n\n"
          << "    internal sealed class HiddenBehaviour : EntityBehaviour { }\n\n"
          << "    public sealed class NoDefaultCtor : EntityBehaviour {\n"
          << "        public NoDefaultCtor(int x) { _ = x; }\n"
          << "    }\n\n"
          << "    public sealed class SharedName : EntityBehaviour { }\n"
          << "}\n\n"
          << "namespace SecondNs {\n"
          << "    public sealed class SharedName : EntityBehaviour { }\n"
          << "}\n";
    }

    const std::string repoRoot = CSE_REPO_ROOT;
    MyCoreEngine::CSharpProjectLayout layout;
    std::string err;
    ASSERT_TRUE(MyCoreEngine::CSharpProject::EnsureProjectFile(
        projDir.string(), "", repoRoot, layout, err)) << err;

    std::string out;
    const int rc = runCommandCapture(
        "dotnet build \"" + layout.csprojPath + "\" -c Release --nologo -v minimal -p:Platform=\"Any CPU\"",
        out);
    EXPECT_NE(rc, 0) << "Expected build error from CSE005 (missing parameterless ctor); output:\n" << out;
    EXPECT_NE(out.find("CSE001"), std::string::npos) << "Missing CSE001 (non-public SerializeField):\n" << out;
    EXPECT_NE(out.find("CSE002"), std::string::npos) << "Missing CSE002 (static/readonly SerializeField):\n" << out;
    EXPECT_NE(out.find("CSE003"), std::string::npos) << "Missing CSE003 (unsupported SerializeField type):\n" << out;
    EXPECT_NE(out.find("CSE004"), std::string::npos) << "Missing CSE004 (non-public EntityBehaviour):\n" << out;
    EXPECT_NE(out.find("CSE005"), std::string::npos) << "Missing CSE005 (missing parameterless ctor):\n" << out;
    EXPECT_NE(out.find("CSE006"), std::string::npos) << "Missing CSE006 (duplicate short class name):\n" << out;
}

// 5. Demo-workspace source resolution must prefer the real source tree
//    <sourceRoot>/Editor/src/Exported/Scripts/<file> over the staged copy in
//    <cwd>/Exported/Scripts/<file> (which CMake overwrites and SampleScripts never compiles).
TEST(CSharpIdeLsp, RepoDemoWorkspaceResolvesSourceTreeOverStagedCopy) {
    ScopedTempDir tmp;
    const fs::path fakeRepo = tmp.path / "Repo";
    const fs::path fakeBin  = tmp.path / "Repo" / "out" / "build" / "bin" / "RelWithDebInfo";
    const fs::path srcFile    = fakeRepo / "Editor" / "src" / "Exported" / "Scripts" / "Hero.cs";
    const fs::path stagedFile = fakeBin  / "Exported" / "Scripts" / "Hero.cs";
    fs::create_directories(srcFile.parent_path());
    fs::create_directories(stagedFile.parent_path());
    { std::ofstream(srcFile)    << "// real source"; }
    { std::ofstream(stagedFile) << "// staged copy"; }

    ScopedCwd cwd(fakeBin);
    const fs::path resolved = editor::ResolveScriptSourcePath(stagedFile, fakeRepo);
    EXPECT_EQ(fs::weakly_canonical(resolved), fs::weakly_canonical(srcFile))
        << "Demo workspace resolved to staged build copy instead of source tree file!";

    // Bare class name resolution in demo workspace also resolves to source tree.
    const fs::path resolvedBare = editor::ResolveScriptSourcePath("SampleGame.Hero", fakeRepo);
    EXPECT_EQ(fs::weakly_canonical(resolvedBare), fs::weakly_canonical(srcFile));
}

// 6. Isolated project (has GameScripts.csproj in cwd) resolves its OWN script
//    rather than the engine repo's source tree even when filenames collide.
TEST(CSharpIdeLsp, IsolatedProjectResolvesOwnScriptOverEngineRepo) {
    ScopedTempDir tmp;
    const fs::path fakeRepo = tmp.path / "Repo";
    const fs::path projDir  = tmp.path / "MyStandaloneGame";
    const fs::path repoFile = fakeRepo / "Editor" / "src" / "Exported" / "Scripts" / "Hero.cs";
    const fs::path projFile = projDir  / "Exported" / "Scripts" / "Hero.cs";
    fs::create_directories(repoFile.parent_path());
    fs::create_directories(projFile.parent_path());
    { std::ofstream(projDir / "GameScripts.csproj") << "<Project Sdk=\"Microsoft.NET.Sdk\" />"; }
    { std::ofstream(repoFile) << "// repo"; }
    { std::ofstream(projFile) << "// standalone"; }

    ScopedCwd cwd(projDir);
    const fs::path resolved = editor::ResolveScriptSourcePath("Hero.cs", fakeRepo);
    EXPECT_EQ(fs::weakly_canonical(resolved), fs::weakly_canonical(projFile))
        << "Isolated project must resolve its own Exported/Scripts/Hero.cs";
}

// 7. SyncIdeFiles refreshes CatSplat.SDK.props when the engine moves/upgrades
//    while preserving user edits to GameScripts.csproj and .vscode/settings.json,
//    and emits a .sln that builds cleanly with `dotnet build`.
TEST(CSharpIdeLsp, SyncIdeFilesRefreshesStaleSdkPathsPreservesUserEditsAndBuildsSln) {
    ScopedTempDir tmp;
    const fs::path projDir = tmp.path / "UpgradeableGame";
    const fs::path scriptsDir = projDir / "Exported" / "Scripts";
    fs::create_directories(scriptsDir);

    const fs::path sdkV1 = tmp.path / "EngineV1";
    const fs::path sdkV2 = tmp.path / "EngineV2";
    fs::create_directories(sdkV1 / "Scripting");
    fs::create_directories(sdkV2 / "Scripting");
    { std::ofstream(sdkV1 / "Scripting" / "CatSplat.SDK.dll") << "v1"; }
    { std::ofstream(sdkV1 / "Scripting" / "CatSplat.Generators.dll") << "v1"; }
    { std::ofstream(sdkV2 / "Scripting" / "CatSplat.SDK.dll") << "v2"; }
    { std::ofstream(sdkV2 / "Scripting" / "CatSplat.Generators.dll") << "v2"; }

    MyCoreEngine::CSharpProjectLayout layout;
    std::string err;
    ASSERT_TRUE(MyCoreEngine::CSharpProject::SyncIdeFiles(
        projDir.string(), sdkV1.string(), "", layout, err, false)) << err;
    ASSERT_TRUE(fs::is_regular_file(layout.sdkPropsPath));
    ASSERT_TRUE(fs::is_regular_file(layout.slnPath));
    ASSERT_TRUE(fs::is_regular_file(projDir / ".vscode" / "settings.json"));
    ASSERT_TRUE(fs::is_regular_file(projDir / ".vscode" / "extensions.json"));
    ASSERT_TRUE(fs::is_regular_file(projDir / ".editorconfig"));

    EXPECT_NE(readText(layout.sdkPropsPath).find("EngineV1"), std::string::npos);

    // Simulate user adding a NuGet PackageReference to GameScripts.csproj
    // and customizing .vscode/settings.json.
    {
        std::string userCsproj = readText(layout.csprojPath);
        const std::size_t closeTag = userCsproj.rfind("</Project>");
        ASSERT_NE(closeTag, std::string::npos);
        userCsproj.insert(closeTag, "  <!-- USER_CUSTOM_PACKAGE -->\n");
        std::ofstream out(layout.csprojPath);
        out << userCsproj;
    }
    {
        std::ofstream out(projDir / ".vscode" / "settings.json");
        out << "{ \"editor.tabSize\": 2 }\n";
    }

    // Re-sync against EngineV2: CatSplat.SDK.props MUST update to EngineV2,
    // while user edits to GameScripts.csproj and .vscode/settings.json MUST survive!
    ASSERT_TRUE(MyCoreEngine::CSharpProject::SyncIdeFiles(
        projDir.string(), sdkV2.string(), "", layout, err, false)) << err;
    const std::string refreshedProps = readText(layout.sdkPropsPath);
    EXPECT_NE(refreshedProps.find("EngineV2"), std::string::npos)
        << "SyncIdeFiles did not refresh CatSplat.SDK.props to new engine path";
    EXPECT_EQ(refreshedProps.find("EngineV1"), std::string::npos);
    EXPECT_NE(readText(layout.csprojPath).find("USER_CUSTOM_PACKAGE"), std::string::npos)
        << "SyncIdeFiles(forceRewriteCsproj=false) clobbered user edits in GameScripts.csproj";
    EXPECT_NE(readText(projDir / ".vscode" / "settings.json").find("editor.tabSize"), std::string::npos)
        << "SyncIdeFiles clobbered existing user .vscode/settings.json";

    // Now sync against the real repo SDK and verify `dotnet build <Project>.sln` compiles cleanly.
    if (hasDotnetSdk()) {
        {
            std::ofstream cs(scriptsDir / "CleanBehaviour.cs");
            cs << MyCoreEngine::CSharpProject::StarterBehaviourSource("CleanBehaviour", "GameScripts");
        }
        ASSERT_TRUE(MyCoreEngine::CSharpProject::SyncIdeFiles(
            projDir.string(), "", CSE_REPO_ROOT, layout, err, false)) << err;
        std::string out;
        const int rc = runCommandCapture(
            "dotnet build \"" + layout.slnPath + "\" -c Release --nologo -v minimal -p:Platform=\"Any CPU\"",
            out);
        EXPECT_EQ(rc, 0) << "Generated solution failed to build:\n" << out;
        EXPECT_EQ(out.find("MSB3539"), std::string::npos)
            << "Unexpected MSB3539 BaseIntermediateOutputPath warning:\n" << out;
    }
}

// 8. External Script Editor command builder produces workspace/solution-aware
//    launch commands for every supported IDE preset.
TEST(CSharpIdeLsp, ExternalEditorCommandBuilderPreservesWorkspaceAndSolutionContext) {
    const fs::path ws("/proj/MyGame");
    const fs::path sln("/proj/MyGame/MyGame.sln");
    const fs::path file("/proj/MyGame/Exported/Scripts/Hero.cs");

    {
        editor::ExternalIdeConfig cfg{ editor::ExternalIdePreset::VSCode, "" };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, file, 42);
        EXPECT_FALSE(cmd.useSystemDefault);
        EXPECT_EQ(cmd.executable, "code");
        ASSERT_EQ(cmd.args.size(), 3u);
        EXPECT_EQ(cmd.args[0], ws.string());
        EXPECT_EQ(cmd.args[1], "--goto");
        EXPECT_EQ(cmd.args[2], file.string() + ":42");
    }
    {
        editor::ExternalIdeConfig cfg{ editor::ExternalIdePreset::Cursor, "" };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, {}, 1);
        EXPECT_EQ(cmd.executable, "cursor");
        ASSERT_EQ(cmd.args.size(), 1u);
        EXPECT_EQ(cmd.args[0], ws.string());
    }
    {
        editor::ExternalIdeConfig cfg{ editor::ExternalIdePreset::VisualStudio, "" };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, file, 10);
        EXPECT_EQ(cmd.executable, "devenv");
        ASSERT_EQ(cmd.args.size(), 3u);
        EXPECT_EQ(cmd.args[0], sln.string());
        EXPECT_EQ(cmd.args[1], "/Edit");
        EXPECT_EQ(cmd.args[2], file.string());
    }
    {
        editor::ExternalIdeConfig cfg{ editor::ExternalIdePreset::Rider, "" };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, file, 17);
        EXPECT_EQ(cmd.executable, "rider");
        ASSERT_EQ(cmd.args.size(), 4u);
        EXPECT_EQ(cmd.args[0], sln.string());
        EXPECT_EQ(cmd.args[1], "--line");
        EXPECT_EQ(cmd.args[2], "17");
        EXPECT_EQ(cmd.args[3], file.string());
    }
    {
        editor::ExternalIdeConfig cfg{ editor::ExternalIdePreset::Neovim, "" };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, file, 9);
        EXPECT_EQ(cmd.executable, "nvim");
        ASSERT_EQ(cmd.args.size(), 2u);
        EXPECT_EQ(cmd.args[0], "+9");
        EXPECT_EQ(cmd.args[1], file.string());
        EXPECT_EQ(cmd.workingDir, ws);
    }
    {
        editor::ExternalIdeConfig cfg{
            editor::ExternalIdePreset::Custom,
            "\"my-ide\" --sln \"{solution}\" --open \"{file}:{line}\""
        };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, file, 7);
        EXPECT_EQ(cmd.executable, "my-ide");
        ASSERT_EQ(cmd.args.size(), 4u);
        EXPECT_EQ(cmd.args[0], "--sln");
        EXPECT_EQ(cmd.args[1], sln.string());
        EXPECT_EQ(cmd.args[2], "--open");
        EXPECT_EQ(cmd.args[3], file.string() + ":7");
    }
    {
        editor::ExternalIdeConfig cfg{ editor::ExternalIdePreset::SystemDefault, "" };
        const auto cmd = editor::BuildExternalEditorCommand(cfg, ws, sln, file, 1);
        EXPECT_TRUE(cmd.useSystemDefault);
    }
}

// 9. ComputeScriptsFingerprint detects added/edited/removed .cs files and
//    ignores build artifacts under bin/ and obj/.
TEST(CSharpIdeLsp, ScriptsFingerprintDetectsSourceChangesAndIgnoresBinObj) {
    ScopedTempDir tmp;
    const fs::path scriptsDir = tmp.path / "Exported" / "Scripts";
    fs::create_directories(scriptsDir / "bin");
    fs::create_directories(scriptsDir / "obj");

    // Empty dir -> fingerprint 0.
    EXPECT_EQ(MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(scriptsDir.string()), 0u);

    // Generated .cs inside bin/ or obj/ must be ignored.
    { std::ofstream(scriptsDir / "obj" / "Generated.cs") << "// ignored"; }
    EXPECT_EQ(MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(scriptsDir.string()), 0u);

    // Adding a real script produces a non-zero deterministic fingerprint.
    const fs::path hero = scriptsDir / "Hero.cs";
    { std::ofstream(hero) << "class Hero {}"; }
    const uint64_t fp1 = MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(scriptsDir.string());
    EXPECT_NE(fp1, 0u);
    EXPECT_EQ(MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(scriptsDir.string()), fp1);

    // Modifying content/size changes the fingerprint.
    { std::ofstream(hero) << "class Hero { public float Speed = 10f; }"; }
    const uint64_t fp2 = MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(scriptsDir.string());
    EXPECT_NE(fp2, fp1);

    // Deleting the script returns to 0.
    fs::remove(hero);
    EXPECT_EQ(MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(scriptsDir.string()), 0u);
}
