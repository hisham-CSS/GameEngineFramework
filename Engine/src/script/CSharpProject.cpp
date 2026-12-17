#include "CSharpProject.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace MyCoreEngine {

    namespace fs = std::filesystem;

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

        std::string xmlEscape(const std::string& s) {
            std::string out;
            out.reserve(s.size());
            for (char c : s) {
                switch (c) {
                case '&':  out += "&amp;";  break;
                case '<':  out += "&lt;";   break;
                case '>':  out += "&gt;";   break;
                case '"':  out += "&quot;"; break;
                case '\'': out += "&apos;"; break;
                default:   out.push_back(c); break;
                }
            }
            return out;
        }

        void probeSdkRoot(const fs::path& root, CSharpSdkPaths& out) {
            std::error_code ec;
            if (root.empty() || !fs::is_directory(root, ec)) return;

            // 1. Prebuilt staged SDK DLLs beside binaries (e.g. <binDir>/Scripting/...)
            if (out.sdkDll.empty()) {
                for (const fs::path& cand : {
                         root / "Scripting" / "CatSplat.SDK.dll",
                         root / "CatSplat.SDK.dll",
                         root / "Scripting" / "CatSplat.SDK" / "bin" / "Release" / "net10.0" / "CatSplat.SDK.dll",
                         root / "Scripting" / "CatSplat.SDK" / "bin" / "Debug" / "net10.0" / "CatSplat.SDK.dll" }) {
                    if (fs::is_regular_file(cand, ec)) {
                        const fs::path c = fs::weakly_canonical(cand, ec);
                        out.sdkDll = (ec ? cand : c).string();
                        break;
                    }
                }
            }
            if (out.generatorsDll.empty()) {
                for (const fs::path& cand : {
                         root / "Scripting" / "CatSplat.Generators.dll",
                         root / "CatSplat.Generators.dll",
                         root / "Scripting" / "CatSplat.Generators" / "bin" / "Release" / "netstandard2.0" / "CatSplat.Generators.dll",
                         root / "Scripting" / "CatSplat.Generators" / "bin" / "Debug" / "netstandard2.0" / "CatSplat.Generators.dll" }) {
                    if (fs::is_regular_file(cand, ec)) {
                        const fs::path c = fs::weakly_canonical(cand, ec);
                        out.generatorsDll = (ec ? cand : c).string();
                        break;
                    }
                }
            }

            // 2. Source-tree .csproj files
            if (out.sdkProject.empty()) {
                const fs::path p = root / "Scripting" / "CatSplat.SDK" / "CatSplat.SDK.csproj";
                if (fs::is_regular_file(p, ec)) {
                    const fs::path c = fs::weakly_canonical(p, ec);
                    out.sdkProject = (ec ? p : c).string();
                }
            }
            if (out.generatorsProject.empty()) {
                const fs::path p = root / "Scripting" / "CatSplat.Generators" / "CatSplat.Generators.csproj";
                if (fs::is_regular_file(p, ec)) {
                    const fs::path c = fs::weakly_canonical(p, ec);
                    out.generatorsProject = (ec ? p : c).string();
                }
            }
        }
    } // namespace

    CSharpSdkPaths CSharpProject::FindSdk(const std::string& engineBinDir,
                                          const std::string& sourceRootHint) {
        CSharpSdkPaths out;
        if (!engineBinDir.empty()) {
            probeSdkRoot(fs::path(engineBinDir), out);
        }
        if (!sourceRootHint.empty()) {
            probeSdkRoot(fs::path(sourceRootHint), out);
        }

        // Walk upward from engineBinDir (and cwd as fallback) up to 7 levels so
        // tools launched from out/build/<preset>/build/bin/<Config> find Scripting/.
        std::error_code ec;
        auto walkUp = [&](fs::path cur) {
            for (int depth = 0; depth < 7 && !cur.empty(); ++depth) {
                probeSdkRoot(cur, out);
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
        return out;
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
            fs::path sampleDir;
            if (!sourceRootHint.empty()) {
                sampleDir = fs::path(sourceRootHint) / "Scripting" / "CatSplat.SampleScripts";
            } else {
                const CSharpSdkPaths sdk = FindSdk(engineBinDir, sourceRootHint);
                if (!sdk.sdkProject.empty()) {
                    sampleDir = fs::path(sdk.sdkProject).parent_path().parent_path() / "CatSplat.SampleScripts";
                }
            }
            const fs::path sampleCsproj = sampleDir / "CatSplat.SampleScripts.csproj";
            if (!sampleDir.empty() && fs::is_regular_file(sampleCsproj, ec)) {
                const fs::path releaseDll = sampleDir / "bin" / "Release" / "net10.0" / "CatSplat.SampleScripts.dll";
                const fs::path debugDll   = sampleDir / "bin" / "Debug" / "net10.0" / "CatSplat.SampleScripts.dll";
                layout.csprojPath        = sampleCsproj.string();
                layout.assemblyPath      = (fs::exists(releaseDll, ec) || !fs::exists(debugDll, ec))
                    ? releaseDll.string()
                    : debugDll.string();
                layout.isIsolatedProject = false;
                return layout;
            }
        }

        // Default: isolated per-project layout (works for every Hub project and shipped bundle).
        layout.csprojPath        = (root / "GameScripts.csproj").string();
        layout.assemblyPath      = (root / "Exported" / "Scripts" / "bin" / "GameScripts.dll").string();
        layout.isIsolatedProject = true;
        return layout;
    }

    std::string CSharpProject::GenerateCsprojXml(const std::string& assemblyName,
                                                 const CSharpSdkPaths& sdk,
                                                 const std::string& targetFramework) {
        const std::string safeName = assemblyName.empty() ? "GameScripts" : assemblyName;
        const std::string tfm      = targetFramework.empty() ? "net10.0" : targetFramework;

        std::ostringstream xml;
        xml << "<Project Sdk=\"Microsoft.NET.Sdk\">\n"
            << "  <PropertyGroup>\n"
            << "    <TargetFramework>" << xmlEscape(tfm) << "</TargetFramework>\n"
            << "    <AssemblyName>" << xmlEscape(safeName) << "</AssemblyName>\n"
            << "    <RootNamespace>" << xmlEscape(safeName) << "</RootNamespace>\n"
            << "    <ImplicitUsings>enable</ImplicitUsings>\n"
            << "    <Nullable>enable</Nullable>\n"
            << "    <IsAotCompatible>true</IsAotCompatible>\n"
            << "    <EnableDynamicLoading>true</EnableDynamicLoading>\n"
            << "    <GenerateRuntimeConfigurationFiles>true</GenerateRuntimeConfigurationFiles>\n"
            << "    <CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>\n"
            << "    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>\n"
            << "    <OutputPath>Exported/Scripts/bin/</OutputPath>\n"
            << "    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>\n"
            << "    <BaseIntermediateOutputPath>obj/GameScripts/</BaseIntermediateOutputPath>\n"
            << "  </PropertyGroup>\n\n"
            << "  <ItemGroup>\n"
            << "    <Compile Include=\"Exported/Scripts/**/*.cs\" />\n"
            << "  </ItemGroup>\n\n"
            << "  <ItemGroup>\n";

        if (sdk.hasBinaryRefs()) {
            xml << "    <Reference Include=\"CatSplat.SDK\">\n"
                << "      <HintPath>" << xmlEscape(sdk.sdkDll) << "</HintPath>\n"
                << "      <Private>true</Private>\n"
                << "    </Reference>\n"
                << "    <Analyzer Include=\"" << xmlEscape(sdk.generatorsDll) << "\" />\n";
        } else if (sdk.hasProjectRefs()) {
            xml << "    <ProjectReference Include=\"" << xmlEscape(sdk.sdkProject) << "\" />\n"
                << "    <ProjectReference Include=\"" << xmlEscape(sdk.generatorsProject) << "\"\n"
                << "                      OutputItemType=\"Analyzer\"\n"
                << "                      ReferenceOutputAssembly=\"false\" />\n";
        }

        xml << "  </ItemGroup>\n"
            << "</Project>\n";
        return xml.str();
    }

    bool CSharpProject::EnsureProjectFile(const std::string& projectRoot,
                                          const std::string& engineBinDir,
                                          const std::string& sourceRootHint,
                                          CSharpProjectLayout& outLayout,
                                          std::string& outError) {
        outLayout = ResolveLayout(projectRoot, engineBinDir, sourceRootHint);
        if (!outLayout.isIsolatedProject) {
            return true; // Repo demo workspace already has CatSplat.SampleScripts.csproj
        }

        std::error_code ec;
        fs::create_directories(fs::path(outLayout.scriptsDir), ec);
        if (fs::is_regular_file(outLayout.csprojPath, ec)) {
            return true;
        }

        const CSharpSdkPaths sdk = FindSdk(engineBinDir, sourceRootHint);
        if (!sdk.isValid()) {
            outError = "Could not locate CatSplat.SDK and CatSplat.Generators to generate GameScripts.csproj.";
            return false;
        }

        std::ofstream out(outLayout.csprojPath);
        if (!out.is_open()) {
            outError = "Failed to write " + outLayout.csprojPath;
            return false;
        }
        out << GenerateCsprojXml("GameScripts", sdk);
        if (!out.good()) {
            outError = "I/O error writing " + outLayout.csprojPath;
            return false;
        }
        return true;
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
        const CSharpProjectLayout layout = ResolveLayout(projectRoot, engineBinDir, sourceRootHint);
        return layout.assemblyPath;
    }

    bool CSharpProject::HasCSharpSourceFiles(const std::string& projectRoot) {
        std::error_code ec;
        const fs::path scriptsDir = (projectRoot.empty() ? fs::current_path(ec) : fs::path(projectRoot))
            / "Exported" / "Scripts";
        if (!fs::is_directory(scriptsDir, ec)) return false;
        for (const auto& entry : fs::recursive_directory_iterator(scriptsDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext == ".cs") return true;
        }
        return false;
    }

    std::string CSharpProject::StarterBehaviourSource(const std::string& className,
                                                      const std::string& namespaceName) {
        const std::string cls = className.empty() ? "StarterBehaviour" : className;
        const std::string ns  = namespaceName.empty() ? "GameScripts" : namespaceName;
        std::ostringstream code;
        code << "using System.Numerics;\n"
             << "using CatSplat.SDK;\n\n"
             << "namespace " << ns << ";\n\n"
             << "[ScriptComponent(DisplayName = \"" << cls << "\")]\n"
             << "public sealed class " << cls << " : EntityBehaviour\n"
             << "{\n"
             << "    [SerializeField(DisplayName = \"Speed\", Min = -180f, Max = 180f)]\n"
             << "    public float Speed = 35.0f;\n\n"
             << "    public override void OnStart()\n"
             << "    {\n"
             << "        Self.Log(\"" << cls << " started!\");\n"
             << "    }\n\n"
             << "    public override void OnUpdate(float dt)\n"
             << "    {\n"
             << "        var rot = Self.EulerDegrees;\n"
             << "        rot.Y += Speed * dt;\n"
             << "        Self.EulerDegrees = rot;\n"
             << "    }\n"
             << "}\n";
        return code.str();
    }

} // namespace MyCoreEngine
