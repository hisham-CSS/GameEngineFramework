#include "CSharpProject.h"
#include "CSharpIdeTemplates.h"
#include "../assets/VFS.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace MyCoreEngine {

    namespace fs = std::filesystem;
    namespace ide = detail::csharp_ide;

    namespace {
        std::string normalizePathKey(const fs::path& p) {
            std::error_code ec;
            fs::path canon = fs::weakly_canonical(p, ec);
            std::string s = (ec ? p : canon).generic_string();
            while (s.size() > 1 && s.back() == '/') s.pop_back();
#ifdef _WIN32
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
#endif
            return s;
        }

        ide::SdkPaths toDetailSdk(const CSharpSdkPaths& sdk) {
            ide::SdkPaths d;
            d.sdkDll            = sdk.sdkDll;
            d.generatorsDll     = sdk.generatorsDll;
            d.sdkProject        = sdk.sdkProject;
            d.generatorsProject = sdk.generatorsProject;
            return d;
        }

        CSharpSdkPaths fromDetailSdk(const ide::SdkPaths& d) {
            CSharpSdkPaths sdk;
            sdk.sdkDll            = d.sdkDll;
            sdk.generatorsDll     = d.generatorsDll;
            sdk.sdkProject        = d.sdkProject;
            sdk.generatorsProject = d.generatorsProject;
            return sdk;
        }
    } // namespace

    CSharpSdkPaths CSharpProject::FindSdk(const std::string& engineBinDir,
                                          const std::string& sourceRootHint) {
        ide::SdkPaths out;
        if (!engineBinDir.empty()) {
            ide::ProbeSdkRoot(fs::path(engineBinDir), out);
        }
        if (!sourceRootHint.empty()) {
            ide::ProbeSdkRoot(fs::path(sourceRootHint), out);
        }

        // Walk upward from engineBinDir (and cwd as fallback) up to 7 levels so
        // tools launched from out/build/<preset>/build/bin/<Config> find Scripting/.
        std::error_code ec;
        auto walkUp = [&](fs::path cur) {
            for (int depth = 0; depth < 7 && !cur.empty(); ++depth) {
                ide::ProbeSdkRoot(cur, out);
                if (out.hasBinaryRefs() && out.hasProjectRefs()) break;
                const fs::path parent = cur.parent_path();
                if (parent == cur) break;
                cur = parent;
            }
        };
        if (!engineBinDir.empty()) {
            walkUp(fs::weakly_canonical(fs::path(engineBinDir), ec));
        }
        if (!out.isValid()) {
            walkUp(fs::current_path(ec));
        }
        return fromDetailSdk(out);
    }

    bool CSharpProject::IsRepoDemoWorkspace(const std::string& projectRoot,
                                            const std::string& engineBinDir,
                                            const std::string& sourceRootHint) {
        if (projectRoot.empty()) return false;
        std::error_code ec;
        const fs::path root(projectRoot);
        // An explicit GameScripts.csproj always opts into isolated per-project compilation.
        if (fs::is_regular_file(root / "GameScripts.csproj", ec)) {
            return false;
        }
        const std::string rootKey = normalizePathKey(root);
        if (!engineBinDir.empty() && rootKey == normalizePathKey(fs::path(engineBinDir))) {
            return true;
        }
        if (!sourceRootHint.empty()) {
            const fs::path src(sourceRootHint);
            if (rootKey == normalizePathKey(src) ||
                rootKey == normalizePathKey(src / "Editor" / "src")) {
                return true;
            }
        }
        return false;
    }

    CSharpProjectLayout CSharpProject::ResolveLayout(const std::string& projectRoot,
                                                     const std::string& engineBinDir,
                                                     const std::string& sourceRootHint) {
        std::error_code ec;
        const fs::path rawRoot = projectRoot.empty() ? fs::current_path(ec) : fs::path(projectRoot);
        const fs::path canon   = fs::weakly_canonical(rawRoot, ec);
        const fs::path root    = ec ? rawRoot : canon;

        CSharpProjectLayout layout;
        layout.projectRoot = root.string();
        layout.scriptsDir  = (root / "Exported" / "Scripts").string();

        // Check if this is the repo's own staged demo workspace and SampleScripts exists.
        if (IsRepoDemoWorkspace(layout.projectRoot, engineBinDir, sourceRootHint)) {
            fs::path scriptingDir;
            fs::path repoSrcRoot;
            if (!sourceRootHint.empty()) {
                repoSrcRoot  = fs::path(sourceRootHint);
                scriptingDir = repoSrcRoot / "Scripting";
            } else {
                const CSharpSdkPaths sdk = FindSdk(engineBinDir, sourceRootHint);
                if (!sdk.sdkProject.empty()) {
                    scriptingDir = fs::path(sdk.sdkProject).parent_path().parent_path();
                    repoSrcRoot  = scriptingDir.parent_path();
                }
            }
            const fs::path sampleDir    = scriptingDir / "CatSplat.SampleScripts";
            const fs::path sampleCsproj = sampleDir / "CatSplat.SampleScripts.csproj";
            if (!sampleDir.empty() && fs::is_regular_file(sampleCsproj, ec)) {
                const fs::path releaseDll    = sampleDir / "bin" / "Release" / "net10.0" / "CatSplat.SampleScripts.dll";
                const fs::path releaseX64Dll = sampleDir / "bin" / "x64" / "Release" / "net10.0" / "CatSplat.SampleScripts.dll";
                const fs::path debugDll      = sampleDir / "bin" / "Debug" / "net10.0" / "CatSplat.SampleScripts.dll";
                const fs::path slnFile       = scriptingDir / "CatSplat.Scripting.sln";
                const fs::path repoScripts   = repoSrcRoot / "Editor" / "src" / "Exported" / "Scripts";

                layout.csprojPath = sampleCsproj.string();
                if (fs::is_regular_file(slnFile, ec)) {
                    layout.slnPath = slnFile.string();
                }
                if (fs::is_directory(repoScripts, ec)) {
                    layout.scriptsDir = repoScripts.string();
                }
                if (fs::exists(releaseDll, ec)) {
                    layout.assemblyPath = releaseDll.string();
                } else if (fs::exists(releaseX64Dll, ec)) {
                    layout.assemblyPath = releaseX64Dll.string();
                } else if (fs::exists(debugDll, ec)) {
                    layout.assemblyPath = debugDll.string();
                } else {
                    layout.assemblyPath = releaseDll.string();
                }
                layout.isIsolatedProject = false;
                return layout;
            }
        }

        // Default: isolated per-project layout (works for every Hub project and shipped bundle).
        const std::string slnStem = ide::SanitizeSolutionName(root.filename().string());
        layout.csprojPath        = (root / "GameScripts.csproj").string();
        layout.slnPath           = (root / (slnStem + ".sln")).string();
        layout.sdkPropsPath      = (root / "CatSplat.SDK.props").string();
        layout.assemblyPath      = (root / "Exported" / "Scripts" / "bin" / "GameScripts.dll").string();
        layout.isIsolatedProject = true;
        return layout;
    }

    std::string CSharpProject::GenerateCsprojXml(const std::string& assemblyName,
                                                 const CSharpSdkPaths& sdk,
                                                 const std::string& targetFramework) {
        return ide::GenerateCsprojXml(assemblyName, toDetailSdk(sdk), targetFramework);
    }

    std::string CSharpProject::GenerateSdkPropsXml(const CSharpSdkPaths& sdk) {
        return ide::GenerateSdkPropsXml(toDetailSdk(sdk));
    }

    std::string CSharpProject::GenerateSolutionText(const std::string& projectName,
                                                    const std::string& csprojRelPath) {
        return ide::GenerateSolutionText(projectName, csprojRelPath);
    }

    bool CSharpProject::SyncIdeFiles(const std::string& projectRoot,
                                     const std::string& engineBinDir,
                                     const std::string& sourceRootHint,
                                     CSharpProjectLayout& outLayout,
                                     std::string& outError,
                                     bool forceRewriteCsproj) {
        outLayout = ResolveLayout(projectRoot, engineBinDir, sourceRootHint);
        if (!outLayout.isIsolatedProject) {
            return true; // Repo demo workspace uses Scripting/CatSplat.Scripting.sln
        }

        const CSharpSdkPaths sdk = FindSdk(engineBinDir, sourceRootHint);
        const fs::path root(outLayout.projectRoot);
        const std::string slnStem = fs::path(outLayout.slnPath).stem().string();
        return ide::WriteIdeWorkspaceFiles(
            root, slnStem, toDetailSdk(sdk), forceRewriteCsproj, outError);
    }

    bool CSharpProject::EnsureProjectFile(const std::string& projectRoot,
                                          const std::string& engineBinDir,
                                          const std::string& sourceRootHint,
                                          CSharpProjectLayout& outLayout,
                                          std::string& outError) {
        return SyncIdeFiles(projectRoot, engineBinDir, sourceRootHint,
                            outLayout, outError, /*forceRewriteCsproj=*/false);
    }

    std::string CSharpProject::ResolveDefaultAssemblyPath(const std::string& projectRoot,
                                                          const std::string& engineBinDir,
                                                          const std::string& sourceRootHint) {
        std::error_code ec;
        const fs::path root = projectRoot.empty() ? fs::current_path(ec) : fs::path(projectRoot);
        const fs::path localDll = root / "Exported" / "Scripts" / "bin" / "GameScripts.dll";
        if (fs::is_regular_file(localDll, ec)) {
            const fs::path canon = fs::weakly_canonical(localDll, ec);
            return (ec ? localDll : canon).string();
        }
        // Pak-only shipped bundles: materialize Exported/Scripts/bin so
        // GameScripts.dll and its companion CatSplat.SDK.dll / deps sit together
        // on disk for CoreCLR.
        if (VirtualFileSystem::Global().Exists("Exported/Scripts/bin/GameScripts.dll")) {
            std::string matDir;
            if (VirtualFileSystem::Global().MaterializeDirectory("Exported/Scripts/bin", matDir)) {
                const fs::path matDll = fs::path(matDir) / "GameScripts.dll";
                if (fs::is_regular_file(matDll, ec)) {
                    return matDll.string();
                }
            }
        }
        const CSharpProjectLayout layout = ResolveLayout(projectRoot, engineBinDir, sourceRootHint);
        return layout.assemblyPath;
    }

    bool CSharpProject::HasCSharpSourceFiles(const std::string& projectRoot) {
        std::error_code ec;
        const fs::path scriptsDir = (projectRoot.empty() ? fs::current_path(ec) : fs::path(projectRoot))
            / "Exported" / "Scripts";
        return ide::ComputeScriptsFingerprint(scriptsDir) != 0;
    }

    uint64_t CSharpProject::ComputeScriptsFingerprint(const std::string& scriptsDir) {
        return ide::ComputeScriptsFingerprint(fs::path(scriptsDir));
    }

    std::string CSharpProject::StarterBehaviourSource(const std::string& className,
                                                      const std::string& namespaceName) {
        return ide::StarterBehaviourSource(className, namespaceName);
    }

} // namespace MyCoreEngine
