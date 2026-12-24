#pragma once
#include "../core/Core.h"

#include <cstdint>
#include <string>

namespace MyCoreEngine {

    // Paths to the Cat Splat C# SDK and Roslyn source-generator analyzer.
    // Supports both prebuilt binary SDKs (staged beside installed Engine/Editor
    // binaries, fast zero-SDK-rebuild builds) and source-tree .csproj references.
    struct ENGINE_API CSharpSdkPaths {
        std::string sdkDll;
        std::string generatorsDll;
        std::string sdkProject;
        std::string generatorsProject;

        bool hasBinaryRefs()  const { return !sdkDll.empty() && !generatorsDll.empty(); }
        bool hasProjectRefs() const { return !sdkProject.empty() && !generatorsProject.empty(); }
        bool isValid()        const { return hasBinaryRefs() || hasProjectRefs(); }
    };

    // Resolved C# build and IDE layout for a project directory.
    struct ENGINE_API CSharpProjectLayout {
        std::string projectRoot;
        std::string csprojPath;
        std::string slnPath;
        std::string sdkPropsPath;
        std::string scriptsDir;
        std::string assemblyPath;
        bool        isIsolatedProject = true;
    };

    // Single source of truth for per-project C# .csproj / .sln / CatSplat.SDK.props
    // generation, SDK discovery, source change fingerprinting, and compiled
    // assembly resolution across Editor, Player, and Hub.
    class ENGINE_API CSharpProject {
    public:
        // Locates CatSplat.SDK and CatSplat.Generators starting from the running
        // binary directory and an optional repository source root hint.
        static CSharpSdkPaths FindSdk(const std::string& engineBinDir = "",
                                      const std::string& sourceRootHint = "");

        // Returns true when `projectRoot` is the engine repository's own staged
        // demo workspace (build/bin/<Config>) rather than an isolated game project.
        static bool IsRepoDemoWorkspace(const std::string& projectRoot,
                                        const std::string& engineBinDir = "",
                                        const std::string& sourceRootHint = "");

        // Resolves whether this project compiles via an isolated
        // `<projectRoot>/GameScripts.csproj` -> `Exported/Scripts/bin/GameScripts.dll`
        // or the repo demo workspace's `CatSplat.SampleScripts.csproj`.
        static CSharpProjectLayout ResolveLayout(const std::string& projectRoot,
                                                 const std::string& engineBinDir = "",
                                                 const std::string& sourceRootHint = "");

        // Generates the XML contents for an isolated project's GameScripts.csproj.
        static std::string GenerateCsprojXml(const std::string& assemblyName,
                                             const CSharpSdkPaths& sdk,
                                             const std::string& targetFramework = "net10.0");

        // Generates the XML contents for auto-refreshed CatSplat.SDK.props.
        static std::string GenerateSdkPropsXml(const CSharpSdkPaths& sdk);

        // Generates a Visual Studio / Rider / Roslyn LSP compatible .sln file.
        static std::string GenerateSolutionText(const std::string& projectName,
                                                const std::string& csprojRelPath = "GameScripts.csproj");

        // Syncs all C# IDE/LSP workspace files for `projectRoot`:
        // refreshes CatSplat.SDK.props and `<ProjectName>.sln`, creates
        // GameScripts.csproj if absent (or when `forceRewriteCsproj` is true),
        // and non-destructively seeds `.vscode/*` and `.editorconfig`.
        static bool SyncIdeFiles(const std::string& projectRoot,
                                 const std::string& engineBinDir,
                                 const std::string& sourceRootHint,
                                 CSharpProjectLayout& outLayout,
                                 std::string& outError,
                                 bool forceRewriteCsproj = false);

        // Ensures an isolated project has a valid `<projectRoot>/GameScripts.csproj`
        // and synced IDE workspace files (preserving an existing user-edited .csproj).
        static bool EnsureProjectFile(const std::string& projectRoot,
                                      const std::string& engineBinDir,
                                      const std::string& sourceRootHint,
                                      CSharpProjectLayout& outLayout,
                                      std::string& outError);

        // Resolves the default compiled C# assembly path for `projectRoot`,
        // prioritizing `<projectRoot>/Exported/Scripts/bin/GameScripts.dll` so
        // both Editor and standalone Player bundles load project scripts seamlessly.
        static std::string ResolveDefaultAssemblyPath(const std::string& projectRoot,
                                                      const std::string& engineBinDir = "",
                                                      const std::string& sourceRootHint = "");

        // Returns true if `<projectRoot>/Exported/Scripts` contains any `.cs` files.
        static bool HasCSharpSourceFiles(const std::string& projectRoot);

        // Computes a deterministic 64-bit fingerprint over sorted `.cs` relative
        // paths, file sizes, and modification times under `scriptsDir` (skipping
        // `bin/` and `obj/`). Returns 0 when no `.cs` files exist.
        static uint64_t ComputeScriptsFingerprint(const std::string& scriptsDir);

        // Generates a clean starter C# EntityBehaviour class using valid CatSplat.SDK API.
        static std::string StarterBehaviourSource(const std::string& className,
                                                  const std::string& namespaceName = "GameScripts");
    };

} // namespace MyCoreEngine
