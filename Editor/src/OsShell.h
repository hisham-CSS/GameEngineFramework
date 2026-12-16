#pragma once
// Cross-platform OS shell helpers for the Editor: opening scripts/assets in
// the user's external code editor and revealing files/folders in File Explorer.
// Zero <windows.h> leaks into editor headers.

#include <filesystem>
#include <string>

namespace editor {

    // Opens a file in its OS-associated editor (Visual Studio, VS Code, Rider,
    // etc.). Falls back to Notepad on Windows if the extension is unassociated.
    bool OpenInExternalEditor(const std::filesystem::path& path);

    // Opens the system File Explorer / Finder / file manager at `path`.
    // When `path` is a regular file, selects/highlights that exact file.
    bool RevealInFileExplorer(const std::filesystem::path& path);

    // If `path` is a `.csscript` descriptor referencing a C# class in
    // `<sourceRoot>/Scripting/CatSplat.SampleScripts/<ClassName>.cs`, returns
    // that `.cs` source file path; otherwise returns `path`.
    std::filesystem::path ResolveScriptSourcePath(const std::filesystem::path& path,
                                                  const std::filesystem::path& sourceRoot = {});

    // Spawns a fresh detached instance of the currently running Editor executable
    // (used when switching graphics backends requires a clean GPU context).
    bool RelaunchCurrentExecutable();

} // namespace editor
