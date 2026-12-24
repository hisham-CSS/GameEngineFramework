// Attaching scripts, C# IDE/LSP workspace synchronization, and building C# projects.
#include "EditorApplication.h"

#include "Engine.h"
#include "OsShell.h"

#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace {
    std::string editorSourceRootHint() {
#ifdef CSE_BUILD_SOURCE_DIR
        return CSE_BUILD_SOURCE_DIR;
#else
        return {};
#endif
    }
} // namespace

MyCoreEngine::ScriptSettings EditorApplication::makeEditorScriptSettings_() const
{
    MyCoreEngine::ScriptSettings ss;
    ss.scriptDirectory = "Exported/Scripts";
    ss.defaultAssemblyPath = MyCoreEngine::CSharpProject::ResolveDefaultAssemblyPath(
        "", MyCoreEngine::Application::CurrentExecutableDirectory(), editorSourceRootHint());
    return ss;
}

bool EditorApplication::ensureScriptBackendForPath_(MyCoreEngine::Scene& scene,
                                                    const std::string& scriptPath)
{
    if (scriptPath.empty()) return false;
    std::string ext = std::filesystem::path(scriptPath).extension().string();
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    std::string wanted;
    if (ext == ".cs" || ext == ".csscript") {
        wanted = "CSharp";
    } else if (ext == ".wasm" || ext == ".wat") {
        wanted = "Wasm";
    } else {
        return false;
    }

    if (scripts_.BackendName() == wanted) return false;
    if (!MyCoreEngine::ScriptBackendRegistry::IsRegistered(wanted)) return false;

    const MyCoreEngine::ScriptSettings ss = makeEditorScriptSettings_();
    if (!scripts_.SetBackend(wanted, ss)) return false;
    scripts_.SetScene(&scene, assets_.get());
    activeScriptBackend_ = wanted;
    saveEngineV2Settings_();
    engineV2Status_ = "Auto-switched scripting backend to " + wanted + " for " + scriptPath;
    CSE_LOG_INFO("Editor", engineV2Status_);
    return true;
}

void EditorApplication::attachScriptToEntity_(MyCoreEngine::Scene& scene,
                                              entt::entity target,
                                              const std::string& scriptPath)
{
    if (scriptPath.empty() || target == entt::null || !scene.registry.valid(target)) return;
    ensureScriptBackendForPath_(scene, scriptPath);
    undo_.record(scene.registry, target, "Attach script " + scriptPath, [&] {
        auto& s = scene.registry.get_or_emplace<MyCoreEngine::ScriptComponent>(target);
        s.path = scriptPath;
        s.enabled = true;
        if (!scene.registry.any_of<Transform>(target)) scene.registry.emplace<Transform>(target);
    });
    selected_ = target;
    inspectorShowsAsset_ = false;
    lastSyncedScriptEntity_ = target;
    lastSyncedScriptPath_ = scriptPath;
    scripts_.Rebuild(scene.registry);
    if (playing_) scripts_.Start(scene.registry);
}

void EditorApplication::syncCSharpIdeWorkspace_(bool forceRewriteCsproj, bool runRestore)
{
    const std::string sourceHint = editorSourceRootHint();
    const std::string exeDir = MyCoreEngine::Application::CurrentExecutableDirectory();

    MyCoreEngine::CSharpProjectLayout layout;
    std::string projErr;
    const bool ok = MyCoreEngine::CSharpProject::SyncIdeFiles(
        "", exeDir, sourceHint, layout, projErr, forceRewriteCsproj);

    const std::filesystem::path wsRoot = (!layout.isIsolatedProject && !sourceHint.empty())
        ? std::filesystem::path(sourceHint)
        : std::filesystem::path(layout.projectRoot);
    editor::SetIdeWorkspaceContext(wsRoot, layout.slnPath);
    lastCSharpFingerprint_ = MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(layout.scriptsDir);

    if (!ok) {
        if (forceRewriteCsproj || runRestore) {
            engineV2Status_ = "C# IDE file sync failed: " + projErr;
            CSE_LOG_ERROR("Editor", engineV2Status_);
        }
        return;
    }

    if (forceRewriteCsproj) {
        engineV2Status_ = "Regenerated C# IDE files (" +
            std::filesystem::path(layout.slnPath).filename().string() +
            ", CatSplat.SDK.props, .vscode/).";
        CSE_LOG_INFO("Editor", engineV2Status_);
    }

    if (runRestore && !csBuildRunning_.load()) {
        startCSharpBuild_(/*restoreOnly=*/true);
    }
}

void EditorApplication::openCSharpProjectInIde_()
{
    const std::string sourceHint = editorSourceRootHint();
    const std::string exeDir = MyCoreEngine::Application::CurrentExecutableDirectory();

    MyCoreEngine::CSharpProjectLayout layout;
    std::string projErr;
    MyCoreEngine::CSharpProject::SyncIdeFiles("", exeDir, sourceHint, layout, projErr, false);

    const std::filesystem::path wsRoot = (!layout.isIsolatedProject && !sourceHint.empty())
        ? std::filesystem::path(sourceHint)
        : std::filesystem::path(layout.projectRoot);
    editor::SetIdeWorkspaceContext(wsRoot, layout.slnPath);

    if (editor::OpenCSharpWorkspaceInExternalEditor(wsRoot, layout.slnPath)) {
        engineV2Status_ = "Opened C# workspace in external IDE.";
    } else {
        engineV2Status_ = "Could not launch external IDE — check External Script Editor in Settings.";
    }
}

void EditorApplication::startCSharpBuild_(bool restoreOnly)
{
    if (csBuildRunning_.load()) return;
    if (csBuildThread_.joinable()) csBuildThread_.join();

    const std::string sourceHint = editorSourceRootHint();
    const std::string exeDir = MyCoreEngine::Application::CurrentExecutableDirectory();
    MyCoreEngine::CSharpProjectLayout layout;
    std::string projErr;
    if (!MyCoreEngine::CSharpProject::EnsureProjectFile(
            "", exeDir, sourceHint, layout, projErr)) {
        engineV2Status_ = "C# project setup failed: " + projErr;
        CSE_LOG_ERROR("Editor", engineV2Status_);
        return;
    }

    const std::filesystem::path wsRoot = (!layout.isIsolatedProject && !sourceHint.empty())
        ? std::filesystem::path(sourceHint)
        : std::filesystem::path(layout.projectRoot);
    editor::SetIdeWorkspaceContext(wsRoot, layout.slnPath);
    lastCSharpFingerprint_ = MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(layout.scriptsDir);

    const std::filesystem::path csproj(layout.csprojPath);
    if (!std::filesystem::exists(csproj)) {
        engineV2Status_ = "C# project not found: " + csproj.string();
        CSE_LOG_ERROR("Editor", engineV2Status_);
        return;
    }

    csBuildRestoreOnly_.store(restoreOnly);
    csBuildRunning_.store(true);
    csBuildDone_.store(false);
    csBuildExitCode_.store(0);
    {
        std::lock_guard<std::mutex> lk(csBuildMutex_);
        csBuildOutput_.clear();
    }
    engineV2Status_ = restoreOnly ? "Restoring C# project packages..." : "Building C# scripts...";
    CSE_LOG_INFO("Editor", (restoreOnly ? "Running dotnet restore on " : "Running dotnet build on ") + csproj.string());

    const std::string csprojStr = csproj.string();
    csBuildThread_ = std::thread([this, csprojStr, restoreOnly]() {
        const std::vector<std::string> args = restoreOnly
            ? std::vector<std::string>{ "dotnet", "restore", csprojStr, "--nologo", "-v", "minimal" }
            : std::vector<std::string>{ "dotnet", "build", csprojStr, "-c", "Release" };
        editor::Subprocess proc = editor::Subprocess::SpawnProgram(args);
        std::string captured;
        int rc = -1;
        if (!proc.ok()) {
            captured = "Failed to launch dotnet: " + proc.error();
        } else {
            while (proc.readChunk(captured)) {}
            rc = proc.wait();
        }
        {
            std::lock_guard<std::mutex> lk(csBuildMutex_);
            csBuildOutput_ = std::move(captured);
        }
        csBuildExitCode_.store(rc);
        csBuildDone_.store(true);
        csBuildRunning_.store(false);
    });
}

void EditorApplication::pollCSharpBuild_(MyCoreEngine::Scene& scene)
{
    if (!csBuildDone_.exchange(false)) return;
    if (csBuildThread_.joinable()) csBuildThread_.join();

    const bool restoreOnly = csBuildRestoreOnly_.load();
    const int rc = csBuildExitCode_.load();
    std::string out;
    {
        std::lock_guard<std::mutex> lk(csBuildMutex_);
        out = csBuildOutput_;
    }

    if (restoreOnly) {
        if (rc == 0) {
            engineV2Status_ = "C# project files synced and restored cleanly (ready for IDE/LSP).";
            CSE_LOG_INFO("Editor", engineV2Status_);
        } else {
            engineV2Status_ = "C# restore failed (exit " + std::to_string(rc) + ") — see Console.";
            CSE_LOG_ERROR("Editor", engineV2Status_ + "\n" + out);
        }
        return;
    }

    if (rc == 0) {
        if (scripts_.BackendName() == "CSharp") {
            scripts_.SetBackend("CSharp", makeEditorScriptSettings_());
            scripts_.SetScene(&scene, assets_.get());
            scripts_.Rebuild(scene.registry);
            if (playing_) scripts_.Start(scene.registry);
        }
        const size_t nTypes = scripts_.AvailableScriptTypes().size();
        engineV2Status_ = "C# scripts built cleanly (0 errors, " + std::to_string(nTypes) + " script type(s) reflected).";
        CSE_LOG_INFO("Editor", engineV2Status_);
    } else {
        engineV2Status_ = "C# build failed (exit " + std::to_string(rc) + ") — see Console.";
        CSE_LOG_ERROR("Editor", engineV2Status_ + "\n" + out);
    }
}

void EditorApplication::pollCSharpFocusAutoRebuild_()
{
    GLFWwindow* win = GetNativeWindow();
    if (!win) return;
    const bool focused = (glfwGetWindowAttrib(win, GLFW_FOCUSED) != 0);
    const bool regainedFocus = (focused && !editorWindowFocusedLastFrame_);
    editorWindowFocusedLastFrame_ = focused;

    if (!regainedFocus) return;
    if (!autoRebuildCSharpOnFocus_ || playing_ || csBuildRunning_.load()) return;
    if (activeScriptBackend_ != "CSharp") return;

    const MyCoreEngine::CSharpProjectLayout layout = MyCoreEngine::CSharpProject::ResolveLayout(
        "", MyCoreEngine::Application::CurrentExecutableDirectory(), editorSourceRootHint());
    const uint64_t fp = MyCoreEngine::CSharpProject::ComputeScriptsFingerprint(layout.scriptsDir);
    if (fp != 0 && lastCSharpFingerprint_ != 0 && fp != lastCSharpFingerprint_) {
        lastCSharpFingerprint_ = fp;
        assetBrowser_.RefreshScriptTree();
        assetIndex_.forceRescan();
        CSE_LOG_INFO("Editor", "Detected C# script changes on focus return — rebuilding...");
        startCSharpBuild_(false);
    }
}

void EditorApplication::createCSharpBehaviour_(const std::string& rawName, bool openAfterCreate)
{
    // Strict C# identifier validation (prevents invalid code & path traversal)
    if (rawName.empty() || !(std::isalpha(static_cast<unsigned char>(rawName[0])) || rawName[0] == '_')) {
        engineV2Status_ = "Invalid C# class name (must start with a letter or '_').";
        return;
    }
    for (char c : rawName) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) {
            engineV2Status_ = "Invalid C# class name (use letters, digits, or '_').";
            return;
        }
    }

    const std::string sourceHint = editorSourceRootHint();
    const MyCoreEngine::CSharpProjectLayout layout = MyCoreEngine::CSharpProject::ResolveLayout(
        "", MyCoreEngine::Application::CurrentExecutableDirectory(), sourceHint);

    std::error_code ec;
    const std::filesystem::path runScriptsDir = std::filesystem::path("Exported") / "Scripts";
    const std::filesystem::path runCsFile     = runScriptsDir / (rawName + ".cs");

    if (layout.isIsolatedProject) {
        if (std::filesystem::exists(runCsFile, ec)) {
            lastCreatedCSharpFile_ = std::filesystem::absolute(runCsFile, ec);
            engineV2Status_ = "C# script already exists: " + runCsFile.filename().string();
            if (openAfterCreate) editor::OpenInExternalEditor(lastCreatedCSharpFile_);
            return;
        }
        std::filesystem::create_directories(runScriptsDir, ec);
        const std::string codeStr = MyCoreEngine::CSharpProject::StarterBehaviourSource(rawName, "GameScripts");
        {
            std::ofstream f(runCsFile);
            if (!f.is_open()) {
                engineV2Status_ = "Failed to write " + runCsFile.string();
                return;
            }
            f << codeStr;
        }
        lastCreatedCSharpFile_ = std::filesystem::absolute(runCsFile, ec);
        assetBrowser_.RefreshScriptTree();
        assetIndex_.forceRescan();
        syncCSharpIdeWorkspace_(false, false);
        if (openAfterCreate) {
            editor::OpenInExternalEditor(lastCreatedCSharpFile_);
        }
        engineV2Status_ = "Created Exported/Scripts/" + runCsFile.filename().string() + " — compiling C# scripts...";
        CSE_LOG_INFO("Editor", engineV2Status_);
        startCSharpBuild_(false);
        return;
    }

    const std::filesystem::path srcRoot = sourceHint.empty()
        ? std::filesystem::current_path(ec)
        : std::filesystem::path(sourceHint);
    const std::filesystem::path srcScriptsDir = srcRoot / "Editor" / "src" / "Exported" / "Scripts";
    const std::filesystem::path sampleDir     = srcRoot / "Scripting" / "CatSplat.SampleScripts";
    const std::filesystem::path srcCsFile     = srcScriptsDir / (rawName + ".cs");
    const std::filesystem::path sampleCsFile  = sampleDir / (rawName + ".cs");

    if (std::filesystem::exists(srcCsFile, ec)) {
        lastCreatedCSharpFile_ = srcCsFile;
        engineV2Status_ = "C# script already exists: " + srcCsFile.filename().string();
        if (openAfterCreate) editor::OpenInExternalEditor(srcCsFile);
        return;
    }
    if (std::filesystem::exists(sampleCsFile, ec)) {
        lastCreatedCSharpFile_ = sampleCsFile;
        engineV2Status_ = "C# script already exists in samples: " + sampleCsFile.filename().string();
        if (openAfterCreate) editor::OpenInExternalEditor(sampleCsFile);
        return;
    }

    std::filesystem::create_directories(srcScriptsDir, ec);
    std::filesystem::create_directories(runScriptsDir, ec);

    const std::string codeStr = MyCoreEngine::CSharpProject::StarterBehaviourSource(rawName, "SampleGame");

    {
        std::ofstream f(srcCsFile);
        if (!f.is_open()) {
            engineV2Status_ = "Failed to write " + srcCsFile.string();
            return;
        }
        f << codeStr;
    }
    // Mirror into runtime Exported/Scripts/ immediately so the Project View
    // shows the new .cs file without waiting for a CMake asset-staging pass.
    if (std::filesystem::weakly_canonical(srcCsFile, ec) !=
        std::filesystem::weakly_canonical(runCsFile, ec)) {
        std::ofstream rf(runCsFile);
        if (rf.is_open()) rf << codeStr;
    }

    lastCreatedCSharpFile_ = srcCsFile;
    assetBrowser_.RefreshScriptTree();
    assetIndex_.forceRescan();
    syncCSharpIdeWorkspace_(false, false);
    if (openAfterCreate) {
        editor::OpenInExternalEditor(srcCsFile);
    }
    engineV2Status_ = "Created Exported/Scripts/" + srcCsFile.filename().string() + " — compiling C# scripts...";
    CSE_LOG_INFO("Editor", engineV2Status_);
    startCSharpBuild_(false);
}
