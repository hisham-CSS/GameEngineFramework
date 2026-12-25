#pragma once
// Cross-platform OS shell and External Script Editor helpers for the Editor:
// workspace-aware C# IDE launching (VS Code, Cursor, Visual Studio, Rider,
// Neovim, or custom), revealing files/folders in File Explorer, and source-path
// resolution. Zero <windows.h> leaks into editor headers.

#include <filesystem>
#include <string>
#include <vector>

namespace editor {

    enum class ExternalIdePreset {
        Auto = 0,
        VSCode,
        Cursor,
        VisualStudio,
        Rider,
        Neovim,
        SystemDefault,
        Custom,
    };

    const char* ExternalIdePresetName(ExternalIdePreset preset);

    struct ExternalIdeConfig {
        ExternalIdePreset preset = ExternalIdePreset::Auto;
        // Command template for ExternalIdePreset::Custom. Supports placeholders:
        // {workspace}, {solution}, {file}, {line}.
        std::string customCommand;
    };

    struct ExternalIdeCommand {
        std::string           executable;
        std::vector<std::string> args;
        std::filesystem::path workingDir;
        bool                  useSystemDefault = false;
    };

    // Sets/reads the process-wide External Script Editor preference and C#
    // workspace/solution context used when opening scripts from the Editor.
    void SetExternalIdeConfig(const ExternalIdeConfig& cfg);
    ExternalIdeConfig GetExternalIdeConfig();
    void SetIdeWorkspaceContext(const std::filesystem::path& workspaceRoot,
                                const std::filesystem::path& solutionPath);

    // Pure helper that builds the command line to launch an external IDE with
    // full workspace/solution context (so Roslyn LSP / IntelliSense resolves
    // CatSplat.SDK and CatSplat.Generators instead of Miscellaneous Files mode).
    ExternalIdeCommand BuildExternalEditorCommand(const ExternalIdeConfig& config,
                                                  const std::filesystem::path& workspaceRoot,
                                                  const std::filesystem::path& solutionPath,
                                                  const std::filesystem::path& filePath,
                                                  int line = 1);

    // Opens a file in the configured External Script Editor (with workspace and
    // solution context for C#/code files) or its OS-associated application.
    // Falls back cleanly to OS default / Notepad when the configured IDE is absent.
    bool OpenInExternalEditor(const std::filesystem::path& path, int line = 1);

    // Opens the C# solution / workspace root directly in the configured IDE.
    bool OpenCSharpWorkspaceInExternalEditor(const std::filesystem::path& workspaceRoot,
                                             const std::filesystem::path& solutionPath);

    // Opens the system File Explorer / Finder / file manager at `path`.
    // When `path` is a regular file, selects/highlights that exact file.
    bool RevealInFileExplorer(const std::filesystem::path& path);

    // Resolves a script component path, `.cs` filename, bare behaviour class name,
    // or `.csscript` descriptor to its editable `.cs` source file.
    // In the repo demo workspace (no `<cwd>/GameScripts.csproj`), prefers the
    // real source tree (`<sourceRoot>/Editor/src/Exported/Scripts/`) over the
    // staged build copy (`<cwd>/Exported/Scripts/`).
    std::filesystem::path ResolveScriptSourcePath(const std::filesystem::path& path,
                                                  const std::filesystem::path& sourceRoot = {});

    // Resolves a sibling engine tool binary (for example "AssetCooker") beside
    // `exeDir` first, falling back to `fallbackDir` (cwd when empty). Appends
    // `.exe` on Windows when absent. Keeps tools working when the Editor runs
    // with `--project <dir>` (where cwd != engine install directory).
    std::filesystem::path ResolveSiblingToolPath(const std::string& toolName,
                                                 const std::filesystem::path& exeDir = {},
                                                 const std::filesystem::path& fallbackDir = {});

    // Spawns a fresh detached instance of the currently running Editor executable
    // preserving optional command-line arguments (excluding argv[0]), used when
    // switching graphics backends requires a clean GPU context.
    bool RelaunchCurrentExecutable(const std::vector<std::string>& args = {});

} // namespace editor
