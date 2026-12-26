#pragma once

#include "HubModel.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace hub {

    struct SemVer {
        int major = 0;
        int minor = 0;
        int patch = 0;
        std::string prerelease;
        bool valid = false;
    };

    // Parses semantic version strings such as "2.0.0", "v2.1.0-beta.2", or
    // "2.1.0+sha.abc1234" (strips optional leading 'v' and '+build' metadata).
    SemVer ParseSemVer(const std::string& raw);

    // SemVer 2.0.0 precedence comparison: returns < 0 if a < b, 0 if equal, > 0 if a > b.
    // Stable releases outrank prereleases of the same major.minor.patch.
    int CompareSemVer(const SemVer& a, const SemVer& b);

    // True iff both strings parse as valid SemVer and candidate > current.
    bool IsNewerVersion(const std::string& current, const std::string& candidate);

    // Self-contained FIPS 180-4 SHA-256 (lowercase 64-char hex, zero external deps).
    std::string Sha256Hex(const void* data, std::size_t size);
    std::string Sha256Hex(const std::string& text);
    bool Sha256FileHex(const std::filesystem::path& filePath,
                       std::string& outHex,
                       std::string& outError);

    enum class ReleaseAssetKind {
        Unknown = 0,
        Engine,
        Hub,
        Sample,
    };

    struct ReleaseAsset {
        ReleaseAssetKind kind = ReleaseAssetKind::Unknown;
        std::string      platform;    // "win-x64", "linux-x64", or "any"
        std::string      sampleId;    // e.g. "platformer" for Sample assets
        std::string      displayName;
        std::string      filename;
        std::string      url;         // HTTPS URL or local file path
        std::string      sha256;      // Optional lowercase 64-hex digest
        std::uint64_t    sizeBytes = 0;
    };

    struct ReleaseInfo {
        std::string               version;
        std::string               tag;
        std::string               channel;
        std::string               commit;
        std::string               publishedAt;
        bool                      prerelease = false;
        std::string               sha256SumsUrl;
        std::vector<ReleaseAsset> assets;
    };

    struct ReleaseCatalog {
        std::vector<ReleaseInfo> releases;
    };

    // Returns "win-x64" on Windows and "linux-x64" on Linux.
    const char* CurrentPlatformId();

    // Default GitHub Releases API endpoint for Cat Splat Engine & Hub.
    const char* DefaultGitHubReleasesApiUrl();

    // Parses a single release_manifest.json document (produced by scripts/package_dist.py).
    bool ParseReleaseManifestJson(const std::string& jsonText,
                                  ReleaseInfo& outRelease,
                                  std::string& outError);

    // Parses GitHub Releases API JSON (either an array of releases or a single release object),
    // or falls back to ParseReleaseManifestJson when the JSON carries schemaVersion + assets[].
    bool ParseGitHubReleasesJson(const std::string& jsonText,
                                 ReleaseCatalog& outCatalog,
                                 std::string& outError);

    // Parses standard "<64-hex>  <filename>" SHA256SUMS.txt content into filename -> lowercase hex.
    std::map<std::string, std::string> ParseSha256SumsText(const std::string& sumsText);

    // Populates ReleaseAsset::sha256 entries matching filenames in sumsText.
    void ApplySha256Sums(ReleaseInfo& release, const std::string& sumsText);

    // Loads a local release folder containing release_manifest.json (rewriting
    // archive URLs to local file paths when the files sit beside the manifest).
    bool LoadLocalReleaseDirectory(const std::filesystem::path& dir,
                                   ReleaseCatalog& outCatalog,
                                   std::string& outError);

    // Selects the matching asset for the requested kind, platform, and optional sampleId.
    const ReleaseAsset* FindReleaseAsset(const ReleaseInfo& release,
                                         ReleaseAssetKind kind,
                                         const std::string& platform,
                                         const std::string& sampleId = {});

    // Hub-managed Engine Installs root:
    //   Windows: %LOCALAPPDATA%/CatSplatHub/Installs
    //   Linux:   $XDG_DATA_HOME/CatSplatHub/installs (or ~/.local/share/CatSplatHub/installs)
    std::filesystem::path DefaultManagedInstallsDirectory();

    // Persistent cache directory for downloaded sample project archives so a
    // sample template (e.g. Platformer) is downloaded once and reused across
    // multiple independent projects without re-downloading.
    //   Windows: %LOCALAPPDATA%/CatSplatHub/Samples
    //   Linux:   $XDG_DATA_HOME/CatSplatHub/samples (or ~/.local/share/CatSplatHub/samples)
    std::filesystem::path DefaultSampleCacheDirectory();

    struct CachedSampleInfo {
        std::string   id;
        std::string   name;
        std::string   version;
        std::string   filename;
        std::string   archivePath;
        std::string   sha256;
        std::uint64_t sizeBytes = 0;
    };

    // Computes the sanitized cache path <sampleCacheDir>/<filename>.
    std::filesystem::path SampleCacheArchivePath(const std::filesystem::path& sampleCacheDir,
                                                 const std::string& filename);

    // Checks whether `filename` already exists in `sampleCacheDir` and (when
    // `expectedSha256` is non-empty) matches its SHA-256 digest. Returns true and
    // sets `outArchivePath` on a valid cache hit so callers can skip downloading.
    bool FindCachedSampleArchive(const std::filesystem::path& sampleCacheDir,
                                 const std::string& filename,
                                 const std::string& expectedSha256,
                                 std::filesystem::path& outArchivePath);

    // Atomically stores a downloaded or imported sample archive in `sampleCacheDir`
    // for future reuse across separate projects.
    bool StoreSampleArchiveInCache(const std::filesystem::path& sourceArchivePath,
                                   const std::filesystem::path& sampleCacheDir,
                                   const std::string& filename,
                                   std::filesystem::path& outCachedPath,
                                   std::string& outError);

    // Lists all cached sample archives available on disk for offline/instant reuse.
    std::vector<CachedSampleInfo> ListCachedSamples(const std::filesystem::path& sampleCacheDir);

    // Installs an extracted Engine staging folder into <managedInstallsRoot>/<version>,
    // registers it in `model` with managedByHub = true, and returns its install id.
    bool InstallStagedEngineDirectory(const std::filesystem::path& stagedDir,
                                      const std::filesystem::path& managedInstallsRoot,
                                      const std::string& version,
                                      HubModel& model,
                                      std::string& outInstallId,
                                      std::string& outError);

    // Deletes a Hub-managed Engine Install folder from disk and unregisters it from `model`.
    // Refuses to delete installs where managedByHub == false so local dev builds stay safe.
    bool UninstallManagedInstall(HubModel& model,
                                 const std::string& installId,
                                 std::string& outError);

    // Copies an extracted standalone sample folder into <parentProjectsDir>/<projectName>,
    // registers it in `model`, optionally overrides the sample's renderer ("Vulkan" or
    // "OpenGL", syncing Exported/project.json), and generates C# IDE/Roslyn workspace files
    // pointing at the selected (or default) Engine Install's Scripting/ SDK.
    bool ImportSampleProjectDirectory(const std::filesystem::path& stagedSampleDir,
                                      const std::filesystem::path& parentProjectsDir,
                                      const std::string& projectName,
                                      const std::string& installId,
                                      HubModel& model,
                                      std::string& outError,
                                      const std::string& renderBackend = {});

    struct DotnetSdkStatus {
        bool        found    = false;
        bool        hasNet10 = false;
        std::string highestVersion;
        std::string rawOutput;
    };

    // Pure parser for `dotnet --list-sdks` stdout.
    DotnetSdkStatus ParseDotnetListSdks(const std::string& outputText);

    struct HubSelfUpdatePlan {
        std::uint64_t         waitPid = 0;
        std::filesystem::path payloadDir;
        std::filesystem::path targetHubDir;
        std::filesystem::path relaunchExePath;
        std::filesystem::path cleanupDir;
        std::filesystem::path logFilePath;
    };

    // Resolves the staging root to remove after a Hub self-update: when
    // `stagedHubDir` is `<temp>/CatSplatHub_selfupdate_<stamp>/extracted`,
    // returns the parent `CatSplatHub_selfupdate_<stamp>` folder so the
    // downloaded archive is cleaned up too; otherwise returns `stagedHubDir`.
    std::filesystem::path ResolveHubSelfUpdateCleanupDir(const std::filesystem::path& stagedHubDir);

    // Builds the Windows batch script (strict CRLF, flat labels, CSV PID wait,
    // bounded xcopy retry loop, relaunch, staging cleanup, and self-delete).
    std::string BuildWindowsSelfUpdateScript(const HubSelfUpdatePlan& plan);

    // Builds the POSIX /bin/sh self-update script (strict LF, single-quote safe).
    std::string BuildPosixSelfUpdateScript(const HubSelfUpdatePlan& plan);

} // namespace hub
