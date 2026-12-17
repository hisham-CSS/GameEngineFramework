#pragma once
#include "../core/Core.h"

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

    // Resolved C# build layout for a project directory.
    struct ENGINE_API CSharpProjectLayout {
        std::string projectRoot;
        std::string csprojPath;
        std::string scriptsDir;
        std::string assemblyPath;
        bool        isIsolatedProject = true;
    };

    // Single source of truth for per-project C# .csproj generation, SDK
    // discovery, and compiled assembly resolution across Editor, Player, and Hub.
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

        // Ensures an isolated project has a valid `<projectRoot>/GameScripts.csproj`
        // (creating it if missing, or keeping an existing user-edited file).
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

        // Generates a clean starter C# EntityBehaviour class using valid CatSplat.SDK API.
        static std::string StarterBehaviourSource(const std::string& className,
                                                  const std::string& namespaceName = "GameScripts");
    };

} // namespace MyCoreEngine
