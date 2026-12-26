#pragma once

#include "HubModel.h"
#include "HubUpdater.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace hub {

    using DownloadProgressCallback =
        std::function<void(std::uint64_t bytesReceived, std::uint64_t totalBytes)>;

    // Returns the directory containing the running Launcher executable.
    std::filesystem::path CurrentExecutableDirectory();

    // Returns the full path to the running Launcher executable.
    std::filesystem::path CurrentExecutablePath();

    // Opens a native OS folder-picker dialog. Returns true if the user selected
    // a folder and populates `outDir`; returns false on cancel or unsupported OS.
    bool BrowseForFolder(const std::string& title, std::filesystem::path& outDir);

    // Opens a native OS file-picker dialog for selecting an archive (e.g. .zip).
    bool BrowseForArchiveFile(const std::string& title, std::filesystem::path& outFile);

    // Launches an independent child process (Editor.exe or Player.exe) with
    // explicit working directory and command-line arguments.
    bool LaunchDetachedProcess(const LaunchCommand& cmd, std::string& outError);

    // Opens the system File Explorer / Finder / file manager at `path`.
    bool RevealInExplorer(const std::filesystem::path& path);

    // Opens an HTTPS URL in the user's default web browser.
    bool OpenUrlInBrowser(const std::string& url);

    // Fetches text from an HTTPS/HTTP URL, file:// URI, or local file path
    // using OS-native transport (WinHTTP on Windows, curl on Linux — zero vcpkg deps).
    bool HttpGetText(const std::string& url,
                     std::string& outBody,
                     std::string& outError);

    // Downloads a file from an HTTPS/HTTP URL, file:// URI, or local file path
    // directly to `dstPath`, reporting progress periodically when `onProgress` is set.
    bool DownloadFile(const std::string& url,
                      const std::filesystem::path& dstPath,
                      const DownloadProgressCallback& onProgress,
                      std::string& outError);

    // Extracts a .zip or .tar.gz archive into `destDir` using OS-native tools
    // (inbox tar.exe on Windows; tar / unzip / python3 zipfile on Linux).
    bool ExtractArchive(const std::filesystem::path& archivePath,
                        const std::filesystem::path& destDir,
                        std::string& outError);

    // Runs `dotnet --list-sdks` without flashing a console and parses .NET 10 availability.
    DotnetSdkStatus DetectDotnetSdk();

    // Launches a detached OS helper script executing `plan` (used by
    // LaunchHubSelfUpdateAndExit and directly tested in test_hub_updater).
    bool LaunchHubSelfUpdatePlan(const HubSelfUpdatePlan& plan,
                                 std::string& outError);

    // Launches a detached OS helper script that waits for the current Hub PID to exit,
    // swaps files from `stagedHubDir` into `currentHubDir`, and relaunches `currentExePath`.
    bool LaunchHubSelfUpdateAndExit(const std::filesystem::path& stagedHubDir,
                                    const std::filesystem::path& currentHubDir,
                                    const std::filesystem::path& currentExePath,
                                    std::string& outError);

} // namespace hub
