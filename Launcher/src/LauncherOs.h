#pragma once

#include "HubModel.h"

#include <filesystem>
#include <string>

namespace hub {

    // Returns the directory containing the running Launcher executable.
    std::filesystem::path CurrentExecutableDirectory();

    // Opens a native OS folder-picker dialog. Returns true if the user selected
    // a folder and populates `outDir`; returns false on cancel or unsupported OS.
    bool BrowseForFolder(const std::string& title, std::filesystem::path& outDir);

    // Launches an independent child process (Editor.exe or Player.exe) with
    // explicit working directory and command-line arguments.
    bool LaunchDetachedProcess(const LaunchCommand& cmd, std::string& outError);

    // Opens the system File Explorer / Finder / file manager at `path`.
    bool RevealInExplorer(const std::filesystem::path& path);

} // namespace hub
