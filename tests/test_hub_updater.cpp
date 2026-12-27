#include <gtest/gtest.h>

#include "HubModel.h"
#include "HubUpdater.h"
#include "LauncherOs.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#else
#include <sys/stat.h>
#endif

namespace {

    namespace fs = std::filesystem;

    struct ScopedTempDir {
        fs::path path;
        explicit ScopedTempDir(const std::string& tag) {
            const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
            path = fs::temp_directory_path() / (tag + "_" + std::to_string(stamp));
            std::error_code ec;
            fs::remove_all(path, ec);
            fs::create_directories(path, ec);
        }
        ~ScopedTempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };

    void writeText(const fs::path& p, const std::string& text) {
        std::error_code ec;
        if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
        std::ofstream out(p, std::ios::binary);
        out << text;
    }

    std::string readText(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream oss;
        oss << in.rdbuf();
        return oss.str();
    }

    void makeFakeEngineDir(const fs::path& dir, const std::string& version, const std::string& channel = "stable") {
#ifdef _WIN32
        writeText(dir / "Editor.exe", "fake-editor-" + version);
        writeText(dir / "Player.exe", "fake-player-" + version);
        writeText(dir / "Engine.dll", "fake-engine-" + version);
#else
        writeText(dir / "Editor", "fake-editor-" + version);
        writeText(dir / "Player", "fake-player-" + version);
        writeText(dir / "libEngine.so", "fake-engine-" + version);
#endif
        writeText(dir / "Scripting" / "CatSplat.SDK.dll", "fake-sdk-" + version);
        writeText(dir / "Scripting" / "CatSplat.Generators.dll", "fake-gen-" + version);
        writeText(dir / "Exported" / "Shaders" / "vertex.glsl", "// shader " + version);
        writeText(dir / "engine_manifest.json",
                  "{\n"
                  "  \"schemaVersion\": 1,\n"
                  "  \"name\": \"Cat Splat Engine " + version + "\",\n"
                  "  \"version\": \"" + version + "\",\n"
                  "  \"channel\": \"" + channel + "\"\n"
                  "}\n");
    }

} // namespace

TEST(HubUpdater, SemVerParsingAndPrecedence) {
    const hub::SemVer v200 = hub::ParseSemVer("2.0.0");
    ASSERT_TRUE(v200.valid);
    EXPECT_EQ(v200.major, 2);
    EXPECT_EQ(v200.minor, 0);
    EXPECT_EQ(v200.patch, 0);
    EXPECT_TRUE(v200.prerelease.empty());

    const hub::SemVer v210Beta2 = hub::ParseSemVer("v2.1.0-beta.2+sha.abc123");
    ASSERT_TRUE(v210Beta2.valid);
    EXPECT_EQ(v210Beta2.major, 2);
    EXPECT_EQ(v210Beta2.minor, 1);
    EXPECT_EQ(v210Beta2.patch, 0);
    EXPECT_EQ(v210Beta2.prerelease, "beta.2");

    EXPECT_TRUE(hub::IsNewerVersion("2.0.0", "2.1.0"));
    EXPECT_TRUE(hub::IsNewerVersion("2.0.2", "2.0.3-dev.1"));
    EXPECT_FALSE(hub::IsNewerVersion("2.0.3-dev.1", "2.0.2"));
    EXPECT_TRUE(hub::IsNewerVersion("2.0.3-dev.1", "2.0.3"));
    EXPECT_TRUE(hub::IsNewerVersion("2.1.0-beta.2", "2.1.0-beta.10"));
    EXPECT_TRUE(hub::IsNewerVersion("2.1.0-beta.10", "2.1.0"));
    EXPECT_FALSE(hub::IsNewerVersion("2.1.0", "2.1.0"));
    EXPECT_FALSE(hub::IsNewerVersion("2.1.0", "2.1.0-rc.1"));
    EXPECT_FALSE(hub::IsNewerVersion("2.0.0", "not-a-version"));
}

TEST(HubUpdater, Sha256MatchesNistTestVectorsAndFiles) {
    // Official NIST FIPS 180-4 SHA-256 test vectors
    EXPECT_EQ(hub::Sha256Hex(""),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(hub::Sha256Hex("abc"),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(hub::Sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    ScopedTempDir tmp("cse_test_sha256");
    const fs::path f = tmp.path / "sample.bin";
    writeText(f, "abc");
    std::string hex, err;
    ASSERT_TRUE(hub::Sha256FileHex(f, hex, err)) << err;
    EXPECT_EQ(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(HubUpdater, ParseReleaseManifestAndSelectPlatformAssets) {
    const std::string manifestJson = R"JSON({
      "schemaVersion": 1,
      "version": "2.2.0",
      "tag": "v2.2.0",
      "channel": "stable",
      "commit": "deadbee",
      "publishedAt": "2026-12-25T10:00:00Z",
      "assets": [
        {
          "kind": "engine",
          "platform": "win-x64",
          "displayName": "Cat Splat Engine 2.2.0 (win-x64)",
          "filename": "CatSplatEngine-2.2.0-win-x64.zip",
          "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
          "sizeBytes": 123456,
          "url": "https://example.invalid/CatSplatEngine-2.2.0-win-x64.zip"
        },
        {
          "kind": "hub",
          "platform": "linux-x64",
          "displayName": "Cat Splat Hub 2.2.0 (linux-x64)",
          "filename": "CatSplatHub-2.2.0-linux-x64.tar.gz",
          "sha256": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
          "sizeBytes": 654321,
          "url": "https://example.invalid/CatSplatHub-2.2.0-linux-x64.tar.gz"
        },
        {
          "kind": "sample",
          "platform": "any",
          "sampleId": "platformer",
          "displayName": "Cat Splat Sample: Platformer (2.2.0)",
          "filename": "CatSplatSample-Platformer-2.2.0.zip",
          "sha256": "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc",
          "sizeBytes": 42000,
          "url": "https://example.invalid/CatSplatSample-Platformer-2.2.0.zip"
        }
      ]
    })JSON";

    hub::ReleaseInfo rel;
    std::string err;
    ASSERT_TRUE(hub::ParseReleaseManifestJson(manifestJson, rel, err)) << err;
    EXPECT_EQ(rel.version, "2.2.0");
    EXPECT_EQ(rel.channel, "stable");
    ASSERT_EQ(rel.assets.size(), 3u);

    const auto* winEng = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Engine, "win-x64");
    ASSERT_NE(winEng, nullptr);
    EXPECT_EQ(winEng->filename, "CatSplatEngine-2.2.0-win-x64.zip");

    const auto* linHub = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Hub, "linux-x64");
    ASSERT_NE(linHub, nullptr);
    EXPECT_EQ(linHub->filename, "CatSplatHub-2.2.0-linux-x64.tar.gz");

    const auto* sample = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Sample, "win-x64", "platformer");
    ASSERT_NE(sample, nullptr);
    EXPECT_EQ(sample->sampleId, "platformer");
}

TEST(HubUpdater, ParseGitHubReleasesJsonAndApplySha256Sums) {
    const std::string ghJson = R"JSON([
      {
        "tag_name": "v2.3.0-rc.1",
        "prerelease": true,
        "draft": false,
        "published_at": "2026-12-25T12:00:00Z",
        "assets": [
          {
            "name": "CatSplatEngine-2.3.0-rc.1-win-x64.zip",
            "size": 999999,
            "browser_download_url": "https://github.com/hisham-CSS/GameEngineFramework/releases/download/v2.3.0-rc.1/CatSplatEngine-2.3.0-rc.1-win-x64.zip"
          },
          {
            "name": "CatSplatHub-2.3.0-rc.1-win-x64.zip",
            "size": 800000,
            "browser_download_url": "https://github.com/hisham-CSS/GameEngineFramework/releases/download/v2.3.0-rc.1/CatSplatHub-2.3.0-rc.1-win-x64.zip"
          },
          {
            "name": "CatSplatSample-Platformer-2.3.0-rc.1.zip",
            "size": 3600000,
            "browser_download_url": "https://github.com/hisham-CSS/GameEngineFramework/releases/download/v2.3.0-rc.1/CatSplatSample-Platformer-2.3.0-rc.1.zip"
          },
          {
            "name": "SHA256SUMS.txt",
            "size": 300,
            "browser_download_url": "https://github.com/hisham-CSS/GameEngineFramework/releases/download/v2.3.0-rc.1/SHA256SUMS.txt"
          }
        ]
      }
    ])JSON";

    hub::ReleaseCatalog cat;
    std::string err;
    ASSERT_TRUE(hub::ParseGitHubReleasesJson(ghJson, cat, err)) << err;
    ASSERT_EQ(cat.releases.size(), 1u);
    auto& rel = cat.releases[0];
    EXPECT_EQ(rel.version, "2.3.0-rc.1");
    EXPECT_TRUE(rel.prerelease);
    EXPECT_EQ(rel.channel, "prerelease");
    EXPECT_FALSE(rel.sha256SumsUrl.empty());

    const std::string sums =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  CatSplatEngine-2.3.0-rc.1-win-x64.zip\n"
        "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210  CatSplatHub-2.3.0-rc.1-win-x64.zip\n";
    hub::ApplySha256Sums(rel, sums);

    const auto* eng = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Engine, "win-x64");
    ASSERT_NE(eng, nullptr);
    EXPECT_EQ(eng->sha256, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef");

    const auto* sample = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Sample, "linux-x64", "platformer");
    ASSERT_NE(sample, nullptr);
    EXPECT_EQ(sample->sampleId, "platformer");
}

TEST(HubUpdater, LocalMirrorInstallManagedEngineAndSafeUninstall) {
    ScopedTempDir tmp("cse_test_managed_install");
    const fs::path mirrorDir = tmp.path / "mirror";
    const fs::path stagedDir = tmp.path / "staged_2_1_0";
    const fs::path managedRoot = tmp.path / "Installs";
    const fs::path localDevDir = tmp.path / "local_dev_build";

    writeText(mirrorDir / "CatSplatEngine-2.1.0-win-x64.zip", "dummy-zip-payload");
    const std::string digest = hub::Sha256Hex("dummy-zip-payload");
    writeText(mirrorDir / "release_manifest.json",
              "{\n"
              "  \"schemaVersion\": 1,\n"
              "  \"version\": \"2.1.0\",\n"
              "  \"tag\": \"v2.1.0\",\n"
              "  \"channel\": \"stable\",\n"
              "  \"assets\": [\n"
              "    {\n"
              "      \"kind\": \"engine\",\n"
              "      \"platform\": \"win-x64\",\n"
              "      \"filename\": \"CatSplatEngine-2.1.0-win-x64.zip\",\n"
              "      \"sha256\": \"" + digest + "\",\n"
              "      \"sizeBytes\": 17,\n"
              "      \"url\": \"https://example.invalid/CatSplatEngine-2.1.0-win-x64.zip\"\n"
              "    }\n"
              "  ]\n"
              "}\n");

    hub::ReleaseCatalog cat;
    std::string err;
    ASSERT_TRUE(hub::LoadLocalReleaseDirectory(mirrorDir, cat, err)) << err;
    ASSERT_EQ(cat.releases.size(), 1u);
    const auto* winAsset = hub::FindReleaseAsset(cat.releases[0], hub::ReleaseAssetKind::Engine, "win-x64");
    ASSERT_NE(winAsset, nullptr);
    EXPECT_TRUE(fs::is_regular_file(winAsset->url));

    makeFakeEngineDir(stagedDir, "2.1.0");
    makeFakeEngineDir(localDevDir, "2.0.0", "local");

    hub::HubModel model;
    ASSERT_TRUE(model.AddCustomInstall(localDevDir, err)) << err;
    const std::string localId = model.installs().front().id;

    std::string managedId;
    ASSERT_TRUE(hub::InstallStagedEngineDirectory(stagedDir, managedRoot, "2.1.0", model, managedId, err)) << err;
    const auto* managed = model.FindInstall(managedId);
    ASSERT_NE(managed, nullptr);
    EXPECT_TRUE(managed->managedByHub);
    EXPECT_EQ(managed->version, "2.1.0");
    EXPECT_TRUE(fs::is_directory(managed->binDir));

    // A fresh HubModel scanning managedRoot auto-discovers the Hub-managed install!
    hub::HubModel freshModel;
    EXPECT_GE(freshModel.DiscoverLocalInstalls({}, {}, managedRoot), 1);
    ASSERT_FALSE(freshModel.installs().empty());
    EXPECT_TRUE(freshModel.installs().front().managedByHub);

    // Safety: UninstallManagedInstall MUST refuse to delete non-managed local dev builds!
    EXPECT_FALSE(hub::UninstallManagedInstall(model, localId, err));
    EXPECT_TRUE(fs::is_directory(localDevDir));

    // Uninstalling the Hub-managed install removes both folder and registry entry.
    const fs::path managedDir = managed->binDir;
    ASSERT_TRUE(hub::UninstallManagedInstall(model, managedId, err)) << err;
    EXPECT_FALSE(fs::exists(managedDir));
    EXPECT_EQ(model.FindInstall(managedId), nullptr);
}

TEST(HubUpdater, ImportSampleProjectAndSwitchEngineInstallRefreshesSdkProps) {
    ScopedTempDir tmp("cse_test_sample_import");
    const fs::path eng20 = tmp.path / "Engine_2.0.0";
    const fs::path eng21 = tmp.path / "Engine_2.1.0";
    const fs::path stagedSample = tmp.path / "staged_sample";
    const fs::path projectsDir = tmp.path / "Projects";

    makeFakeEngineDir(eng20, "2.0.0");
    makeFakeEngineDir(eng21, "2.1.0");

    writeText(stagedSample / "sample_manifest.json",
              "{\"schemaVersion\":1,\"id\":\"platformer\",\"name\":\"3D Platformer Demo\",\"version\":\"2.0.0\"}\n");
    writeText(stagedSample / "Exported" / "project.json",
              "{\"startupScene\":\"Exported/scene.json\",\"renderBackend\":\"Vulkan\",\"scriptBackend\":\"CSharp\",\"enableRayTracing\":true}\n");
    writeText(stagedSample / "Exported" / "scene.json", "{\"version\":1,\"entities\":[]}\n");
    writeText(stagedSample / "Exported" / "Scripts" / "PlatformerHeroController.cs",
              "namespace SampleGame { public class PlatformerHeroController {} }\n");

    hub::HubModel model;
    std::string err;
    ASSERT_TRUE(model.AddCustomInstall(eng20, err)) << err;
    ASSERT_TRUE(model.AddCustomInstall(eng21, err)) << err;
    const std::string id20 = model.installs()[0].id;
    const std::string id21 = model.installs()[1].id;

    ASSERT_TRUE(hub::ImportSampleProjectDirectory(stagedSample, projectsDir, "PlatformerDemo", id20, model, err, "OpenGL")) << err;
    ASSERT_EQ(model.projects().size(), 1u);
    const fs::path projPath = model.projects()[0].path;
    EXPECT_EQ(model.projects()[0].installId, id20);
    EXPECT_EQ(model.projects()[0].templateName, "3D Platformer Demo");
    EXPECT_EQ(model.projects()[0].renderBackend, "OpenGL");
    EXPECT_FALSE(model.projects()[0].enableRayTracing);
    const std::string projJsonText = readText(projPath / "Exported" / "project.json");
    EXPECT_NE(projJsonText.find("\"OpenGL\""), std::string::npos) << projJsonText;
    EXPECT_TRUE(fs::is_regular_file(projPath / "Exported" / "scene.json"));
    EXPECT_TRUE(fs::is_regular_file(projPath / "GameScripts.csproj"));
    EXPECT_TRUE(fs::is_regular_file(projPath / "PlatformerDemo.sln"));

    // Also verify importing the same sample with Vulkan sets Vulkan + RT
    ASSERT_TRUE(hub::ImportSampleProjectDirectory(stagedSample, projectsDir, "PlatformerVulkan", id20, model, err, "Vulkan")) << err;
    ASSERT_EQ(model.projects().size(), 2u);
    EXPECT_EQ(model.projects()[0].renderBackend, "Vulkan");
    EXPECT_TRUE(model.projects()[0].enableRayTracing);

    const std::string props20 = readText(projPath / "CatSplat.SDK.props");
    EXPECT_NE(props20.find("Engine_2.0.0"), std::string::npos) << props20;

    // Switching the OpenGL Platformer project (now index 1) to Engine 2.1.0 must
    // update installId AND refresh CatSplat.SDK.props!
    ASSERT_TRUE(model.SetProjectInstall(1, id21, err)) << err;
    EXPECT_EQ(model.projects()[1].installId, id21);
    const std::string props21 = readText(projPath / "CatSplat.SDK.props");
    EXPECT_NE(props21.find("Engine_2.1.0"), std::string::npos) << props21;
    EXPECT_EQ(props21.find("Engine_2.0.0"), std::string::npos) << props21;
}

TEST(HubUpdater, ParseDotnetListSdksDetectsNet10AndOlderSdks) {
    const auto ok10 = hub::ParseDotnetListSdks(
        "8.0.404 [C:\\Program Files\\dotnet\\sdk]\n"
        "10.0.103 [C:\\Program Files\\dotnet\\sdk]\n");
    EXPECT_TRUE(ok10.found);
    EXPECT_TRUE(ok10.hasNet10);
    EXPECT_EQ(ok10.highestVersion, "10.0.103");

    const auto only8 = hub::ParseDotnetListSdks("8.0.404 [/usr/share/dotnet/sdk]\n");
    EXPECT_TRUE(only8.found);
    EXPECT_FALSE(only8.hasNet10);
    EXPECT_EQ(only8.highestVersion, "8.0.404");

    const auto empty = hub::ParseDotnetListSdks("");
    EXPECT_FALSE(empty.found);
    EXPECT_FALSE(empty.hasNet10);
}

TEST(HubUpdater, SampleCacheReusesVerifiedArchiveAndRejectsCorruptedCopy) {
    ScopedTempDir tmp("cse_test_sample_cache");
    const fs::path cacheDir    = tmp.path / "SamplesCache";
    const fs::path downloadSrc = tmp.path / "downloaded.zip";
    const std::string filename = "CatSplatSample-Platformer-2.0.1.zip";

    writeText(downloadSrc, "synthetic-platformer-zip-payload-v201");
    const std::string expectedHash = hub::Sha256Hex("synthetic-platformer-zip-payload-v201");

    // 1. Fresh cache must miss.
    fs::path hitPath;
    EXPECT_FALSE(hub::FindCachedSampleArchive(cacheDir, filename, expectedHash, hitPath));

    // 2. Storing the downloaded archive persists it in cacheDir and enables offline listing.
    fs::path cachedPath;
    std::string err;
    ASSERT_TRUE(hub::StoreSampleArchiveInCache(downloadSrc, cacheDir, filename, cachedPath, err)) << err;
    EXPECT_TRUE(fs::is_regular_file(cachedPath));

    // 3. Subsequent lookups with matching SHA-256 (or empty hash) return a cache hit.
    ASSERT_TRUE(hub::FindCachedSampleArchive(cacheDir, filename, expectedHash, hitPath));
    EXPECT_EQ(fs::weakly_canonical(hitPath), fs::weakly_canonical(cachedPath));
    EXPECT_TRUE(hub::FindCachedSampleArchive(cacheDir, filename, "", hitPath));

    // 4. Offline listing discovers the cached sample with parsed id, name, version, and hash.
    const auto cachedList = hub::ListCachedSamples(cacheDir);
    ASSERT_EQ(cachedList.size(), 1u);
    EXPECT_EQ(cachedList[0].id, "platformer");
    EXPECT_EQ(cachedList[0].version, "2.0.1");
    EXPECT_EQ(cachedList[0].filename, filename);
    EXPECT_EQ(cachedList[0].sha256, expectedHash);

    // 5. A corrupted cached file MUST miss when expectedSha256 is verified so Hub re-downloads cleanly.
    writeText(cachedPath, "corrupted-bytes");
    EXPECT_FALSE(hub::FindCachedSampleArchive(cacheDir, filename, expectedHash, hitPath));
}

TEST(HubUpdater, SelfUpdateScriptsAreWellFormedAndEscapeSpecialPaths) {
    // Cleanup directory resolution removes the parent CatSplatHub_selfupdate_<stamp>
    // folder (including the downloaded .zip), but never deletes unrelated parent folders.
    const fs::path selfUpdateExtracted = fs::path("C:/Temp/CatSplatHub_selfupdate_12345/extracted");
    EXPECT_EQ(hub::ResolveHubSelfUpdateCleanupDir(selfUpdateExtracted),
              fs::path("C:/Temp/CatSplatHub_selfupdate_12345"));

    const fs::path unrelatedExtracted = fs::path("C:/Downloads/CustomStage/extracted");
    EXPECT_EQ(hub::ResolveHubSelfUpdateCleanupDir(unrelatedExtracted), unrelatedExtracted);

    hub::HubSelfUpdatePlan winPlan;
    winPlan.waitPid         = 42424;
    winPlan.payloadDir      = fs::path("C:\\Temp\\CatSplatHub_selfupdate_1\\extracted\\");
    winPlan.targetHubDir    = fs::path("C:\\Users\\Alice (Dev)!\\Downloads\\CatSplat Hub\\");
    winPlan.relaunchExePath = fs::path("C:\\Users\\Alice (Dev)!\\Downloads\\CatSplat Hub\\Launcher.exe");
    winPlan.cleanupDir      = fs::path("C:\\Temp\\CatSplatHub_selfupdate_1");
    winPlan.logFilePath     = fs::path("C:\\Temp\\CatSplatHub_update.log");

    const std::string winScript = hub::BuildWindowsSelfUpdateScript(winPlan);
    ASSERT_FALSE(winScript.empty());
    // Regression guard: text-mode ofstream + "\r\n" previously emitted "\r\r\n".
    EXPECT_EQ(winScript.find("\r\r"), std::string::npos) << "Windows script must not contain double CRs";
    EXPECT_NE(winScript.find("\r\n"), std::string::npos);
    // Locale-independent CSV PID wait and bounded retry copy loop.
    EXPECT_NE(winScript.find("tasklist /FI \"PID eq 42424\" /FO CSV /NH"), std::string::npos);
    EXPECT_NE(winScript.find("xcopy /E /Y /I /R /Q"), std::string::npos);
    // Trailing backslashes stripped so xcopy accepts the directory quotes cleanly.
    EXPECT_EQ(winScript.find("extracted\\\""), std::string::npos);
    EXPECT_EQ(winScript.find("CatSplat Hub\\\""), std::string::npos);
    // Clean relaunch with working directory, staging cleanup, and clean self-delete.
    EXPECT_NE(winScript.find("start \"\" /D \"C:\\Users\\Alice (Dev)!\\Downloads\\CatSplat Hub\""), std::string::npos);
    EXPECT_NE(winScript.find("rmdir /S /Q \"C:\\Temp\\CatSplatHub_selfupdate_1\""), std::string::npos);
    EXPECT_NE(winScript.find("del /F /Q \"%~f0\""), std::string::npos);
    EXPECT_NE(winScript.find("CatSplatHub_update.log"), std::string::npos);

    hub::HubSelfUpdatePlan posixPlan;
    posixPlan.waitPid         = 9876;
    posixPlan.payloadDir      = fs::path("/tmp/it's staged/extracted");
    posixPlan.targetHubDir    = fs::path("/home/alice/O'Brien Hub");
    posixPlan.relaunchExePath = fs::path("/home/alice/O'Brien Hub/Launcher");
    posixPlan.cleanupDir      = fs::path("/tmp/it's staged");

    const std::string posixScript = hub::BuildPosixSelfUpdateScript(posixPlan);
    ASSERT_FALSE(posixScript.empty());
    EXPECT_EQ(posixScript.find('\r'), std::string::npos);
    EXPECT_NE(posixScript.find("kill -0 9876"), std::string::npos);
    // Embedded single quotes must be POSIX-escaped as '\''.
    EXPECT_NE(posixScript.find("O'\\''Brien Hub"), std::string::npos);
    EXPECT_NE(posixScript.find("it'\\''s staged"), std::string::npos);
    EXPECT_NE(posixScript.find("rm -rf"), std::string::npos);
}

TEST(HubUpdater, LaunchHubSelfUpdatePlanSwapsFilesRetriesBriefLockAndCleansStaging) {
    // End-to-end OS execution test (proves Windows CreateProcessW flags do not
    // deadlock cmd.exe on `tasklist | find`, binary-written script runs cleanly
    // with spaces in paths, brief file locks are retried, relaunch executes the
    // new payload, and the staging parent directory + archive are cleaned up).
    ScopedTempDir tmp("cse hub selfupdate e2e");
    const fs::path stageRoot  = tmp.path / "CatSplatHub_selfupdate_99999";
    const fs::path payloadDir = stageRoot / "extracted";
    const fs::path targetDir  = tmp.path / "Cat Splat Hub Portable";
    const fs::path logPath    = tmp.path / "selfupdate_error.log";

#ifdef _WIN32
    constexpr const char* kBinName   = "Launcher.exe";
    const fs::path probeSrc          = payloadDir / "relaunch_probe.cmd";
    const fs::path probeTarget       = targetDir / "relaunch_probe.cmd";
    const fs::path relaunchMarker    = targetDir / "relaunch_ok.txt";
    writeText(probeSrc,
              "@echo off\r\n"
              "echo RELAUNCHED-V202> \"" + relaunchMarker.string() + "\"\r\n"
              "exit\r\n");
#else
    constexpr const char* kBinName   = "Launcher";
    const fs::path probeSrc          = payloadDir / "relaunch_probe.sh";
    const fs::path probeTarget       = targetDir / "relaunch_probe.sh";
    const fs::path relaunchMarker    = targetDir / "relaunch_ok.txt";
    writeText(probeSrc,
              "#!/bin/sh\n"
              "printf 'RELAUNCHED-V202' > '" + relaunchMarker.string() + "'\n");
    ::chmod(probeSrc.c_str(), 0700);
#endif

    writeText(stageRoot / "CatSplatHub-2.0.2.zip", "leftover-zip-payload");
    writeText(payloadDir / kBinName, "new-hub-binary-2.0.2");
    writeText(payloadDir / "hub_version.json", "{\"version\":\"2.0.2\"}\n");
    writeText(payloadDir / "Exported" / "Fonts" / "Roboto.ttf", "font-v2");

    writeText(targetDir / kBinName, "old-hub-binary-2.0.0");
    writeText(targetDir / "hub_version.json", "{\"version\":\"2.0.0\"}\n");

#ifdef _WIN32
    // Hold an exclusive lock on the target Launcher.exe for 450 ms to prove the
    // updater retries temporary AV / process-exit sharing violations cleanly.
    HANDLE hLock = ::CreateFileW(
        (targetDir / kBinName).c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0, // exclusive — forces xcopy to hit sharing violation until closed
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    ASSERT_NE(hLock, INVALID_HANDLE_VALUE);
    std::thread unlockThread([hLock]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        ::CloseHandle(hLock);
    });
#endif

    hub::HubSelfUpdatePlan plan;
    plan.waitPid         = 9999999; // exercises the full PID wait check without blocking forever
    plan.payloadDir      = payloadDir;
    plan.targetHubDir    = targetDir;
    plan.relaunchExePath = probeTarget;
    plan.cleanupDir      = hub::ResolveHubSelfUpdateCleanupDir(payloadDir);
    plan.logFilePath     = logPath;

    std::string err;
    const bool launched = hub::LaunchHubSelfUpdatePlan(plan, err);
#ifdef _WIN32
    if (!launched && unlockThread.joinable()) unlockThread.join();
#endif
    ASSERT_TRUE(launched) << err;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(12);
    bool updated = false;
    while (std::chrono::steady_clock::now() < deadline) {
        std::error_code ec;
        if (fs::is_regular_file(relaunchMarker, ec) &&
            !fs::exists(stageRoot, ec) &&
            readText(targetDir / "hub_version.json").find("2.0.2") != std::string::npos) {
            updated = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

#ifdef _WIN32
    if (unlockThread.joinable()) unlockThread.join();
#endif

    EXPECT_TRUE(updated)
        << "Self-update did not finish in time. hub_version="
        << readText(targetDir / "hub_version.json")
        << " markerExists=" << fs::exists(relaunchMarker)
        << " stageRootExists=" << fs::exists(stageRoot)
        << " log=" << (fs::exists(logPath) ? readText(logPath) : std::string("<none>"));
    EXPECT_EQ(readText(targetDir / kBinName), "new-hub-binary-2.0.2");
    EXPECT_EQ(readText(targetDir / "Exported" / "Fonts" / "Roboto.ttf"), "font-v2");
    EXPECT_NE(readText(relaunchMarker).find("RELAUNCHED-V202"), std::string::npos);
    EXPECT_FALSE(fs::exists(stageRoot));
    EXPECT_FALSE(fs::exists(logPath));
}

