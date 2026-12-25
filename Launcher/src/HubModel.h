#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hub {

    enum class ProjectTemplate {
        Vulkan3DPBR = 0,
        Fighting2D  = 1,
        Blank       = 2
    };

    const char* TemplateId(ProjectTemplate tmpl);
    const char* TemplateDisplayName(ProjectTemplate tmpl);
    const char* TemplateDescription(ProjectTemplate tmpl);
    const char* TemplateDefaultRenderer(ProjectTemplate tmpl);
    const char* TemplateDefaultScripts(ProjectTemplate tmpl);

    enum class HubLoadStatus {
        Ok = 0,
        Missing,
        Malformed,
    };

    struct EngineInstall {
        std::string id;
        std::string name;
        std::string version = "2.0";
        std::string channel = "local";
        std::string binDir;
        std::string editorExe;
        std::string playerExe;
        bool hasVulkan       = false;
        bool hasCSharp       = false;
        bool hasStagedAssets = false;
        bool isDefault       = false;
        bool autoDetected    = false;
        bool managedByHub    = false;
    };

    struct HubProject {
        std::string name;
        std::string path;
        std::string templateName  = "Existing Project";
        std::string renderBackend = "Vulkan";
        std::string scriptBackend = "CSharp";
        bool        enableRayTracing = true;
        std::string installId;
        std::string lastOpenedIso;
        bool        missingOnDisk = false;
    };

    struct LaunchCommand {
        std::string executable;
        std::vector<std::string> args;
        std::string workingDir;
    };

    enum class ExportTargetPreset {
        WindowsX64Vulkan = 0,
        WindowsX64OpenGL = 1,
        LinuxSteamDeckVulkan = 2,
        WebWasmWebGPU = 3
    };

    const char* ExportPresetId(ExportTargetPreset preset);
    const char* ExportPresetDisplayName(ExportTargetPreset preset);

    struct ExportSummary {
        bool          ok = false;
        std::string   outputDir;
        std::string   manifestPath;
        int           runtimeFiles  = 0;
        int           assetFiles    = 0;
        int           strippedFiles = 0;
        std::uint64_t totalBytes    = 0;
        std::string   error;
    };

    // Pure, UI-free data model for Cat Splat Hub: persists hub.json, discovers
    // local engine builds, creates isolated projects from templates, syncs
    // per-project Exported/project.json settings, and builds launch commands.
    class HubModel {
    public:
        static std::filesystem::path DefaultConfigPath();
        static std::filesystem::path DefaultProjectsDirectory();
        static std::string CurrentTimestampIso();

        bool Load(const std::filesystem::path& configPath);
        bool Save(const std::filesystem::path& configPath) const;

        // Result of the last Load() call (EV2.9). When Malformed, callers must
        // refuse to overwrite hub.json so the user's unreadable registry is
        // preserved for recovery instead of silently wiped.
        HubLoadStatus lastLoadStatus() const { return lastLoadStatus_; }
        bool safeToSave() const { return lastLoadStatus_ != HubLoadStatus::Malformed; }
        const std::string& lastLoadError() const { return lastLoadError_; }

        // Scans launcherExeDir, sibling build-config directories, optional
        // repoRootHint/out/build/*/build/bin/*, and optional managedInstallsRoot
        // subdirectories for Editor/Player binaries.
        // Returns the number of installs now known.
        int DiscoverLocalInstalls(const std::filesystem::path& launcherExeDir,
                                  const std::filesystem::path& repoRootHint = {},
                                  const std::filesystem::path& managedInstallsRoot = {});

        bool AddCustomInstall(const std::filesystem::path& dirOrExe, std::string& outError);
        bool AddManagedInstall(const std::filesystem::path& binDir,
                               std::string& outInstallId,
                               std::string& outError);
        bool RemoveInstall(const std::string& id);
        bool SetDefaultInstall(const std::string& id);

        const EngineInstall* FindInstall(const std::string& id) const;
        const EngineInstall* DefaultInstall() const;

        bool AddExistingProject(const std::filesystem::path& projectDir, std::string& outError);
        bool RemoveProject(std::size_t index);

        // Assigns `installId` (or empty string for Default Install) to the project
        // and refreshes CatSplat.SDK.props when the project uses C# scripts.
        bool SetProjectInstall(std::size_t projectIndex,
                               const std::string& installId,
                               std::string& outError);

        bool CreateProjectFromTemplate(const std::filesystem::path& parentDir,
                                       const std::string& projectName,
                                       ProjectTemplate tmpl,
                                       const std::string& renderBackend,
                                       const std::string& scriptBackend,
                                       const std::string& installId,
                                       std::string& outError);

        // Updates <project>/Exported/project.json with the project's current
        // renderBackend, scriptBackend, and enableRayTracing while preserving
        // other fields (startupScene, masterVolume, startupSceneFromBuild).
        bool SyncProjectSettingsToDisk(std::size_t projectIndex, std::string& outError);

        // Checks disk existence and reloads per-project Exported/project.json
        // preferences for every registered project.
        void RefreshProjectStatus();

        // Stamps lastOpenedIso and moves the project to the top of the list.
        // Returns the new index of the project (0 on success).
        std::size_t MarkProjectOpened(std::size_t projectIndex);

        bool BuildLaunchCommand(std::size_t projectIndex,
                                bool launchPlayer,
                                LaunchCommand& outCmd,
                                std::string& outError) const;

        // Packages a standalone, stripped runnable game bundle for the target
        // hardware preset using the project's Engine Install (or customTemplateDir).
        ExportSummary ExportProjectPackage(std::size_t projectIndex,
                                           ExportTargetPreset preset,
                                           const std::filesystem::path& outputDir,
                                           const std::filesystem::path& customTemplateDir = {}) const;

        const std::vector<EngineInstall>& installs() const { return installs_; }
        std::vector<EngineInstall>&       installs()       { return installs_; }

        const std::vector<HubProject>& projects() const { return projects_; }
        std::vector<HubProject>&       projects()       { return projects_; }

        // Persisted updater settings (empty updateSourceUrl uses DefaultGitHubReleasesApiUrl).
        const std::string& updateSourceUrl() const { return updateSourceUrl_; }
        void               setUpdateSourceUrl(std::string url) { updateSourceUrl_ = std::move(url); }
        bool               includePrereleases() const { return includePrereleases_; }
        void               setIncludePrereleases(bool on) { includePrereleases_ = on; }

    private:
        EngineInstall probeInstallDirectory_(const std::filesystem::path& binDir,
                                             bool autoDetected) const;
        bool upsertInstall_(EngineInstall inst);
        void ensureDefaultInstall_(const std::filesystem::path& preferredBinDir = {});

        std::vector<EngineInstall> installs_;
        std::vector<HubProject>    projects_;
        std::string                updateSourceUrl_;
        bool                       includePrereleases_ = false;
        HubLoadStatus              lastLoadStatus_ = HubLoadStatus::Missing;
        std::string                lastLoadError_;
    };

} // namespace hub
