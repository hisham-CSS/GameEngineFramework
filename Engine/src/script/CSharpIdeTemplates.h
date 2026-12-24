#pragma once
// Shared, stdlib-only C# IDE / MSBuild / Roslyn LSP workspace file generators.
// Included by both Engine/src/script/CSharpProject.cpp and Launcher/src/HubModel.cpp
// so Editor, Player, and Hub emit byte-for-byte identical XML-escaped .csproj,
// auto-refreshed CatSplat.SDK.props, .sln, .vscode/*, and .editorconfig files
// without making Launcher link Engine.dll.

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace MyCoreEngine::detail::csharp_ide {

    struct SdkPaths {
        std::string sdkDll;
        std::string generatorsDll;
        std::string sdkProject;
        std::string generatorsProject;

        bool hasBinaryRefs()  const { return !sdkDll.empty() && !generatorsDll.empty(); }
        bool hasProjectRefs() const { return !sdkProject.empty() && !generatorsProject.empty(); }
        bool isValid()        const { return hasBinaryRefs() || hasProjectRefs(); }
    };

    inline std::string XmlEscape(const std::string& s) {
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

    inline std::string JsonEscape(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:   out.push_back(c); break;
            }
        }
        return out;
    }

    inline std::string SanitizeSolutionName(const std::string& raw) {
        std::string out;
        out.reserve(raw.size());
        for (unsigned char c : raw) {
            if (std::isalnum(c) || c == '_' || c == '-' || c == '.' || c == ' ') {
                out.push_back(static_cast<char>(c));
            }
        }
        while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
        while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
        return out.empty() ? std::string("GameScripts") : out;
    }

    inline uint64_t Fnv1a64(uint64_t hash, const void* data, std::size_t len) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < len; ++i) {
            hash ^= static_cast<uint64_t>(bytes[i]);
            hash *= 1099511628211ULL;
        }
        return hash;
    }

    inline std::string DeterministicProjectGuid(const std::string& seed) {
        const std::string s = seed.empty() ? std::string("GameScripts") : seed;
        uint64_t hi = Fnv1a64(14695981039346656037ULL, s.data(), s.size());
        const std::string s2 = "CatSplat.Project.Guid:" + s;
        uint64_t lo = Fnv1a64(14695981039346656037ULL, s2.data(), s2.size());

        // Set UUID v4 version / RFC 4122 variant bits for maximum tool compatibility.
        hi = (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000004000ULL;
        lo = (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;

        std::ostringstream oss;
        oss << '{' << std::uppercase << std::hex << std::setfill('0')
            << std::setw(8) << static_cast<uint32_t>(hi >> 32) << '-'
            << std::setw(4) << static_cast<uint16_t>((hi >> 16) & 0xFFFFu) << '-'
            << std::setw(4) << static_cast<uint16_t>(hi & 0xFFFFu) << '-'
            << std::setw(4) << static_cast<uint16_t>(lo >> 48) << '-'
            << std::setw(12) << (lo & 0x0000FFFFFFFFFFFFULL)
            << '}';
        return oss.str();
    }

    inline void ProbeSdkRoot(const std::filesystem::path& root, SdkPaths& out) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (root.empty() || !fs::is_directory(root, ec)) return;

        if (out.sdkDll.empty()) {
            for (const fs::path& cand : {
                     root / "Scripting" / "CatSplat.SDK.dll",
                     root / "CatSplat.SDK.dll",
                     root / "Scripting" / "CatSplat.SDK" / "bin" / "Release" / "net10.0" / "CatSplat.SDK.dll",
                     root / "Scripting" / "CatSplat.SDK" / "bin" / "x64" / "Release" / "net10.0" / "CatSplat.SDK.dll",
                     root / "Scripting" / "CatSplat.SDK" / "bin" / "Debug" / "net10.0" / "CatSplat.SDK.dll",
                     root / "Scripting" / "CatSplat.SDK" / "bin" / "x64" / "Debug" / "net10.0" / "CatSplat.SDK.dll" }) {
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
                     root / "Scripting" / "CatSplat.Generators" / "bin" / "x64" / "Release" / "netstandard2.0" / "CatSplat.Generators.dll",
                     root / "Scripting" / "CatSplat.Generators" / "bin" / "Debug" / "netstandard2.0" / "CatSplat.Generators.dll",
                     root / "Scripting" / "CatSplat.Generators" / "bin" / "x64" / "Debug" / "netstandard2.0" / "CatSplat.Generators.dll" }) {
                if (fs::is_regular_file(cand, ec)) {
                    const fs::path c = fs::weakly_canonical(cand, ec);
                    out.generatorsDll = (ec ? cand : c).string();
                    break;
                }
            }
        }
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

    inline void EmitSdkItemsXml(std::ostringstream& xml, const SdkPaths& sdk, const char* itemGroupAttrs) {
        xml << "  <ItemGroup" << (itemGroupAttrs ? itemGroupAttrs : "") << ">\n";
        if (sdk.hasBinaryRefs()) {
            xml << "    <Reference Include=\"CatSplat.SDK\">\n"
                << "      <HintPath>" << XmlEscape(sdk.sdkDll) << "</HintPath>\n"
                << "      <Private>true</Private>\n"
                << "    </Reference>\n"
                << "    <Analyzer Include=\"" << XmlEscape(sdk.generatorsDll) << "\" />\n";
        } else if (sdk.hasProjectRefs()) {
            xml << "    <ProjectReference Include=\"" << XmlEscape(sdk.sdkProject) << "\" />\n"
                << "    <ProjectReference Include=\"" << XmlEscape(sdk.generatorsProject) << "\"\n"
                << "                      OutputItemType=\"Analyzer\"\n"
                << "                      ReferenceOutputAssembly=\"false\" />\n";
        }
        xml << "  </ItemGroup>\n";
    }

    // Regenerated on every IDE sync so moving or upgrading the engine repairs
    // absolute SDK and Roslyn analyzer paths without touching user edits in
    // GameScripts.csproj (such as NuGet <PackageReference> items).
    inline std::string GenerateSdkPropsXml(const SdkPaths& sdk) {
        std::ostringstream xml;
        xml << "<!-- Auto-generated by Cat Splat Engine. Do not hand-edit; add custom packages to GameScripts.csproj. -->\n"
            << "<Project>\n";
        EmitSdkItemsXml(xml, sdk, "");
        xml << "</Project>\n";
        return xml.str();
    }

    // Clean SDK-style .csproj compatible with Visual Studio, Rider, VS Code C# Dev Kit,
    // roslyn.nvim, and csharp-ls design-time builds.
    // Deliberately does NOT override BaseIntermediateOutputPath inside <Project Sdk=...>,
    // which would evaluate after Sdk.props binds MSBuildProjectExtensionsPath (MSB3539).
    inline std::string GenerateCsprojXml(const std::string& assemblyName,
                                         const SdkPaths& sdk,
                                         const std::string& targetFramework = "net10.0") {
        const std::string safeName = assemblyName.empty() ? "GameScripts" : assemblyName;
        const std::string tfm      = targetFramework.empty() ? "net10.0" : targetFramework;

        std::ostringstream xml;
        xml << "<Project Sdk=\"Microsoft.NET.Sdk\">\n"
            << "  <PropertyGroup>\n"
            << "    <TargetFramework>" << XmlEscape(tfm) << "</TargetFramework>\n"
            << "    <AssemblyName>" << XmlEscape(safeName) << "</AssemblyName>\n"
            << "    <RootNamespace>" << XmlEscape(safeName) << "</RootNamespace>\n"
            << "    <ImplicitUsings>enable</ImplicitUsings>\n"
            << "    <Nullable>enable</Nullable>\n"
            << "    <IsAotCompatible>true</IsAotCompatible>\n"
            << "    <EnableDynamicLoading>true</EnableDynamicLoading>\n"
            << "    <GenerateRuntimeConfigurationFiles>true</GenerateRuntimeConfigurationFiles>\n"
            << "    <CopyLocalLockFileAssemblies>true</CopyLocalLockFileAssemblies>\n"
            << "    <EmitCompilerGeneratedFiles>true</EmitCompilerGeneratedFiles>\n"
            << "    <EnableDefaultCompileItems>false</EnableDefaultCompileItems>\n"
            << "    <OutputPath>Exported/Scripts/bin/</OutputPath>\n"
            << "    <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>\n"
            << "  </PropertyGroup>\n\n"
            << "  <ItemGroup>\n"
            << "    <Compile Include=\"Exported/Scripts/**/*.cs\" Exclude=\"Exported/Scripts/bin/**;Exported/Scripts/obj/**\" />\n"
            << "  </ItemGroup>\n\n"
            << "  <Import Project=\"CatSplat.SDK.props\" Condition=\"Exists('CatSplat.SDK.props')\" />\n\n";
        EmitSdkItemsXml(xml, sdk, " Condition=\"!Exists('CatSplat.SDK.props')\"");
        xml << "</Project>\n";
        return xml.str();
    }

    inline std::string GenerateSolutionText(const std::string& projectName,
                                            const std::string& csprojRelPath = "GameScripts.csproj") {
        const std::string safeName = SanitizeSolutionName(projectName);
        const std::string relProj  = csprojRelPath.empty() ? std::string("GameScripts.csproj") : csprojRelPath;
        const std::string projGuid = DeterministicProjectGuid(safeName + "|" + relProj);

        std::ostringstream sln;
        sln << "\n"
            << "Microsoft Visual Studio Solution File, Format Version 12.00\n"
            << "# Visual Studio Version 17\n"
            << "VisualStudioVersion = 17.0.31903.59\n"
            << "MinimumVisualStudioVersion = 10.0.40219.1\n"
            << "Project(\"{FAE04EC0-301F-11D3-BF4B-00C04F79EFBC}\") = \"" << safeName
            << "\", \"" << relProj << "\", \"" << projGuid << "\"\n"
            << "EndProject\n"
            << "Global\n"
            << "\tGlobalSection(SolutionConfigurationPlatforms) = preSolution\n"
            << "\t\tDebug|Any CPU = Debug|Any CPU\n"
            << "\t\tRelease|Any CPU = Release|Any CPU\n"
            << "\tEndGlobalSection\n"
            << "\tGlobalSection(ProjectConfigurationPlatforms) = postSolution\n"
            << "\t\t" << projGuid << ".Debug|Any CPU.ActiveCfg = Debug|Any CPU\n"
            << "\t\t" << projGuid << ".Debug|Any CPU.Build.0 = Debug|Any CPU\n"
            << "\t\t" << projGuid << ".Release|Any CPU.ActiveCfg = Release|Any CPU\n"
            << "\t\t" << projGuid << ".Release|Any CPU.Build.0 = Release|Any CPU\n"
            << "\tEndGlobalSection\n"
            << "\tGlobalSection(SolutionProperties) = preSolution\n"
            << "\t\tHideSolutionNode = FALSE\n"
            << "\tEndGlobalSection\n"
            << "EndGlobal\n";
        return sln.str();
    }

    inline std::string GenerateVsCodeSettingsJson(const std::string& slnFileName) {
        const std::string escSln = JsonEscape(slnFileName);
        std::ostringstream out;
        out << "{\n"
            << "  \"dotnet.defaultSolution\": \"" << escSln << "\",\n"
            << "  \"omnisharp.defaultLaunchSolution\": \"" << escSln << "\",\n"
            << "  \"files.exclude\": {\n"
            << "    \"**/obj\": true,\n"
            << "    \"**/bin\": true,\n"
            << "    \"Exported/Scripts/bin\": true,\n"
            << "    \"Builds\": true\n"
            << "  },\n"
            << "  \"search.exclude\": {\n"
            << "    \"**/obj\": true,\n"
            << "    \"**/bin\": true,\n"
            << "    \"Builds\": true\n"
            << "  }\n"
            << "}\n";
        return out.str();
    }

    inline std::string GenerateVsCodeExtensionsJson() {
        return "{\n"
               "  \"recommendations\": [\n"
               "    \"ms-dotnettools.csdevkit\",\n"
               "    \"ms-dotnettools.csharp\"\n"
               "  ]\n"
               "}\n";
    }

    inline std::string GenerateEditorConfigText() {
        return "root = true\n\n"
               "[*]\n"
               "charset = utf-8\n"
               "indent_style = space\n"
               "indent_size = 4\n"
               "insert_final_newline = true\n"
               "trim_trailing_whitespace = true\n\n"
               "[*.cs]\n"
               "csharp_style_namespace_declarations = file_scoped:suggestion\n"
               "csharp_prefer_braces = true:silent\n";
    }

    inline std::string StarterBehaviourSource(const std::string& className,
                                              const std::string& namespaceName = "GameScripts") {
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

    inline bool WriteFileText(const std::filesystem::path& path, const std::string& content, std::string& outError) {
        std::error_code ec;
        if (path.has_parent_path()) {
            std::filesystem::create_directories(path.parent_path(), ec);
        }
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) {
            outError = "Failed to write " + path.string();
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out.good()) {
            outError = "I/O error writing " + path.string();
            return false;
        }
        return true;
    }

    inline bool WriteIdeWorkspaceFiles(const std::filesystem::path& projectRoot,
                                       const std::string& solutionStem,
                                       const SdkPaths& sdk,
                                       bool forceRewriteCsproj,
                                       std::string& outError) {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::create_directories(projectRoot / "Exported" / "Scripts", ec);

        if (!sdk.isValid()) {
            outError = "Could not locate CatSplat.SDK and CatSplat.Generators to generate C# IDE files.";
            return false;
        }

        // 1. Always refresh CatSplat.SDK.props so engine moves/upgrades heal IntelliSense automatically.
        if (!WriteFileText(projectRoot / "CatSplat.SDK.props", GenerateSdkPropsXml(sdk), outError)) {
            return false;
        }

        // 2. Create GameScripts.csproj if absent or explicitly forced (preserves user <PackageReference>s).
        const fs::path csprojPath = projectRoot / "GameScripts.csproj";
        if (forceRewriteCsproj || !fs::is_regular_file(csprojPath, ec)) {
            if (!WriteFileText(csprojPath, GenerateCsprojXml("GameScripts", sdk), outError)) {
                return false;
            }
        }

        // 3. Always refresh <ProjectName>.sln so Visual Studio, Rider, and Roslyn LSPs open cleanly.
        const std::string safeStem = SanitizeSolutionName(
            solutionStem.empty() ? projectRoot.filename().string() : solutionStem);
        const std::string slnFileName = safeStem + ".sln";
        if (!WriteFileText(projectRoot / slnFileName,
                           GenerateSolutionText("GameScripts", "GameScripts.csproj"),
                           outError)) {
            return false;
        }

        // 4. Non-destructively seed .vscode/* and .editorconfig if missing.
        const fs::path vscodeSettings = projectRoot / ".vscode" / "settings.json";
        if (!fs::is_regular_file(vscodeSettings, ec)) {
            WriteFileText(vscodeSettings, GenerateVsCodeSettingsJson(slnFileName), outError);
        }
        const fs::path vscodeExt = projectRoot / ".vscode" / "extensions.json";
        if (!fs::is_regular_file(vscodeExt, ec)) {
            WriteFileText(vscodeExt, GenerateVsCodeExtensionsJson(), outError);
        }
        const fs::path editorConfig = projectRoot / ".editorconfig";
        if (!fs::is_regular_file(editorConfig, ec)) {
            WriteFileText(editorConfig, GenerateEditorConfigText(), outError);
        }
        outError.clear();
        return true;
    }

    inline uint64_t ComputeScriptsFingerprint(const std::filesystem::path& scriptsDir) {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (scriptsDir.empty() || !fs::is_directory(scriptsDir, ec)) return 0;

        struct EntrySig {
            std::string rel;
            uint64_t    size = 0;
            int64_t     mtime = 0;
        };
        std::vector<EntrySig> items;

        for (fs::recursive_directory_iterator it(scriptsDir, fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec; it.increment(ec)) {
            const fs::path p = it->path();
            if (it->is_directory(ec)) {
                std::string name = p.filename().string();
                std::transform(name.begin(), name.end(), name.begin(),
                               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                if (name == "bin" || name == "obj") {
                    it.disable_recursion_pending();
                }
                continue;
            }
            if (!it->is_regular_file(ec)) continue;
            std::string ext = p.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (ext != ".cs") continue;

            EntrySig sig;
            sig.rel = fs::relative(p, scriptsDir, ec).generic_string();
            sig.size = static_cast<uint64_t>(it->file_size(ec));
            const auto wt = it->last_write_time(ec);
            sig.mtime = ec ? 0 : static_cast<int64_t>(wt.time_since_epoch().count());
            items.push_back(std::move(sig));
        }

        if (items.empty()) return 0;
        std::sort(items.begin(), items.end(),
                  [](const EntrySig& a, const EntrySig& b) { return a.rel < b.rel; });

        uint64_t h = 14695981039346656037ULL;
        for (const auto& s : items) {
            h = Fnv1a64(h, s.rel.data(), s.rel.size());
            const char sep = '\0';
            h = Fnv1a64(h, &sep, 1);
            h = Fnv1a64(h, &s.size, sizeof(s.size));
            h = Fnv1a64(h, &s.mtime, sizeof(s.mtime));
        }
        return h == 0 ? 1ULL : h;
    }

} // namespace MyCoreEngine::detail::csharp_ide
