#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include "HubModel.h"
#include "HubUpdater.h"
#include "LauncherOs.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

    namespace fs = std::filesystem;

    // Cat Splat Hub Palette: deep charcoal surfaces, crisp subtle borders, warm amber CTA
    constexpr ImVec4 kBg        = ImVec4(0.082f, 0.090f, 0.110f, 1.00f);
    constexpr ImVec4 kSidebar   = ImVec4(0.062f, 0.069f, 0.086f, 1.00f);
    constexpr ImVec4 kCard      = ImVec4(0.114f, 0.126f, 0.154f, 1.00f);
    constexpr ImVec4 kCardHover = ImVec4(0.135f, 0.150f, 0.184f, 1.00f);
    constexpr ImVec4 kInputBg   = ImVec4(0.075f, 0.084f, 0.104f, 1.00f);
    constexpr ImVec4 kRaised    = ImVec4(0.165f, 0.184f, 0.224f, 1.00f);
    constexpr ImVec4 kBorder    = ImVec4(0.225f, 0.252f, 0.308f, 0.72f);
    constexpr ImVec4 kText      = ImVec4(0.925f, 0.938f, 0.960f, 1.00f);
    constexpr ImVec4 kMuted     = ImVec4(0.585f, 0.620f, 0.688f, 1.00f);
    constexpr ImVec4 kAccent    = ImVec4(0.955f, 0.635f, 0.245f, 1.00f);
    constexpr ImVec4 kAccentHov = ImVec4(0.990f, 0.715f, 0.345f, 1.00f);
    constexpr ImVec4 kAccentAct = ImVec4(0.840f, 0.525f, 0.175f, 1.00f);
    constexpr ImVec4 kGreen     = ImVec4(0.275f, 0.805f, 0.495f, 1.00f);
    constexpr ImVec4 kRed       = ImVec4(0.935f, 0.355f, 0.355f, 1.00f);
    constexpr ImVec4 kBlue      = ImVec4(0.390f, 0.680f, 0.980f, 1.00f);
    constexpr ImVec4 kPurple    = ImVec4(0.700f, 0.540f, 0.960f, 1.00f);

    struct HubFonts {
        ImFont* body    = nullptr;
        ImFont* bold    = nullptr;
        ImFont* heading = nullptr;
        ImFont* small   = nullptr;
    };

    ImVec4 mixColor(const ImVec4& a, const ImVec4& b, float t) {
        return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                      a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
    }

    ImU32 toU32(const ImVec4& c, float alphaOverride = -1.0f) {
        return ImGui::ColorConvertFloat4ToU32(
            ImVec4(c.x, c.y, c.z, alphaOverride >= 0.0f ? alphaOverride : c.w));
    }

    void ApplyHubTheme(ImGuiStyle& s, float dpiScale) {
        s.WindowRounding    = 0.0f;
        s.ChildRounding     = 8.0f;
        s.FrameRounding     = 6.0f;
        s.PopupRounding     = 8.0f;
        s.ScrollbarRounding = 6.0f;
        s.GrabRounding      = 5.0f;
        s.TabRounding       = 6.0f;
        s.WindowBorderSize  = 0.0f;
        s.ChildBorderSize   = 1.0f;
        s.FrameBorderSize   = 1.0f;
        s.PopupBorderSize   = 1.0f;
        s.WindowPadding     = ImVec2(18, 16);
        s.FramePadding      = ImVec2(12, 7);
        s.ItemSpacing       = ImVec2(10, 8);
        s.ItemInnerSpacing  = ImVec2(7, 5);
        s.ScrollbarSize     = 11.0f;

        if (dpiScale > 1.01f) {
            s.ScaleAllSizes(dpiScale);
        }

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text]                 = kText;
        c[ImGuiCol_TextDisabled]         = kMuted;
        c[ImGuiCol_WindowBg]             = kBg;
        c[ImGuiCol_ChildBg]              = kCard;
        c[ImGuiCol_PopupBg]              = ImVec4(0.100f, 0.112f, 0.138f, 1.00f);
        c[ImGuiCol_Border]               = kBorder;
        c[ImGuiCol_BorderShadow]         = ImVec4(0, 0, 0, 0);
        c[ImGuiCol_FrameBg]              = kInputBg;
        c[ImGuiCol_FrameBgHovered]       = mixColor(kInputBg, kAccent, 0.14f);
        c[ImGuiCol_FrameBgActive]        = mixColor(kInputBg, kAccent, 0.24f);
        c[ImGuiCol_TitleBg]              = kSidebar;
        c[ImGuiCol_TitleBgActive]        = kCard;
        c[ImGuiCol_ScrollbarBg]          = ImVec4(0, 0, 0, 0);
        c[ImGuiCol_ScrollbarGrab]        = kRaised;
        c[ImGuiCol_ScrollbarGrabHovered] = mixColor(kRaised, kAccent, 0.35f);
        c[ImGuiCol_ScrollbarGrabActive]  = kAccent;
        c[ImGuiCol_CheckMark]            = kAccent;
        c[ImGuiCol_Button]               = kRaised;
        c[ImGuiCol_ButtonHovered]        = mixColor(kRaised, kAccent, 0.28f);
        c[ImGuiCol_ButtonActive]         = mixColor(kRaised, kAccent, 0.48f);
        c[ImGuiCol_Header]               = mixColor(kCard, kAccent, 0.18f);
        c[ImGuiCol_HeaderHovered]        = mixColor(kCard, kAccent, 0.30f);
        c[ImGuiCol_HeaderActive]         = mixColor(kCard, kAccent, 0.42f);
        c[ImGuiCol_Separator]            = ImVec4(0.220f, 0.246f, 0.300f, 0.55f);
        c[ImGuiCol_ModalWindowDimBg]     = ImVec4(0.025f, 0.030f, 0.042f, 0.76f);
    }

    HubFonts LoadHubFonts(ImGuiIO& io, const fs::path& exeDir, float dpiScale) {
        HubFonts f;
        std::error_code ec;

        fs::path regularPath;
        fs::path boldPath;

#ifdef _WIN32
        const fs::path winSegoe     = "C:/Windows/Fonts/segoeui.ttf";
        const fs::path winSegoeBold = "C:/Windows/Fonts/segoeuib.ttf";
        if (fs::is_regular_file(winSegoe, ec)) {
            regularPath = winSegoe;
            boldPath    = fs::is_regular_file(winSegoeBold, ec) ? winSegoeBold : winSegoe;
        }
#endif
        if (regularPath.empty()) {
            const fs::path bundledRoboto = exeDir / "Exported" / "Fonts" / "Roboto.ttf";
            if (fs::is_regular_file(bundledRoboto, ec)) {
                regularPath = bundledRoboto;
                boldPath    = bundledRoboto;
            }
        }

        if (!regularPath.empty()) {
            ImFontConfig cfg;
            cfg.OversampleH = 3;
            cfg.OversampleV = 2;
            cfg.PixelSnapH  = true;

            const std::string regStr  = regularPath.string();
            const std::string boldStr = boldPath.string();

            f.body    = io.Fonts->AddFontFromFileTTF(regStr.c_str(),  std::round(16.5f * dpiScale), &cfg);
            f.bold    = io.Fonts->AddFontFromFileTTF(boldStr.c_str(), std::round(17.0f * dpiScale), &cfg);
            f.heading = io.Fonts->AddFontFromFileTTF(boldStr.c_str(), std::round(25.0f * dpiScale), &cfg);
            f.small   = io.Fonts->AddFontFromFileTTF(regStr.c_str(),  std::round(14.0f * dpiScale), &cfg);
        }
        return f;
    }

    bool AccentButton(const char* label, const HubFonts& fonts, const ImVec2& size = ImVec2(0, 0)) {
        ImGui::PushStyleColor(ImGuiCol_Button,        kAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kAccentHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,  kAccentAct);
        ImGui::PushStyleColor(ImGuiCol_Border,        kAccentHov);
        ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(0.07f, 0.07f, 0.09f, 1.0f));
        if (fonts.bold) ImGui::PushFont(fonts.bold);
        const bool pressed = ImGui::Button(label, size);
        if (fonts.bold) ImGui::PopFont();
        ImGui::PopStyleColor(5);
        return pressed;
    }

    bool SecondaryButton(const char* label, const ImVec2& size = ImVec2(0, 0)) {
        ImGui::PushStyleColor(ImGuiCol_Button,        kCard);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kRaised);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,  mixColor(kRaised, kAccent, 0.28f));
        ImGui::PushStyleColor(ImGuiCol_Border,        kBorder);
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return pressed;
    }

    void DrawPill(const char* text, const ImVec4& col, const HubFonts& fonts, float dpiScale) {
        if (fonts.small) ImGui::PushFont(fonts.small);
        const ImVec2 pad(9.0f * dpiScale, 3.0f * dpiScale);
        const ImVec2 sz  = ImGui::CalcTextSize(text);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 end(pos.x + sz.x + pad.x * 2.0f, pos.y + sz.y + pad.y * 2.0f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float r = 10.0f * dpiScale;
        dl->AddRectFilled(pos, end, toU32(col, 0.16f), r);
        dl->AddRect(pos, end, toU32(col, 0.52f), r);
        dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y), toU32(col, 1.0f), text);
        ImGui::Dummy(ImVec2(sz.x + pad.x * 2.0f, sz.y + pad.y * 2.0f));
        if (fonts.small) ImGui::PopFont();
    }

    bool FitsOnSameLine(float nextWidth, float spacing = -1.0f) {
        const float gap = (spacing >= 0.0f) ? spacing : ImGui::GetStyle().ItemSpacing.x;
        const float curRightScreen = ImGui::GetItemRectMax().x;
        const float winRightScreen = ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x;
        return (curRightScreen + gap + nextWidth) <= (winRightScreen + 1.0f);
    }

    void SameLineOrWrap(float nextWidth, float spacing = -1.0f) {
        if (FitsOnSameLine(nextWidth, spacing)) {
            ImGui::SameLine(0.0f, spacing);
        }
    }

    bool containsCaseInsensitive(const std::string& haystack, const std::string& needle) {
        if (needle.empty()) return true;
        auto toLower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
        std::string h = haystack;
        std::string n = needle;
        std::transform(h.begin(), h.end(), h.begin(), toLower);
        std::transform(n.begin(), n.end(), n.begin(), toLower);
        return h.find(n) != std::string::npos;
    }

    constexpr const char* kRenderers[] = {"Vulkan", "OpenGL"};
    constexpr const char* kScripts[]   = {"CSharp", "Wasm"};

    int rendererIndexFromName(const std::string& r) {
        return (r == "OpenGL") ? 1 : 0;
    }

    int scriptIndexFromName(const std::string& s) {
        if (s == "Wasm") return 1;
        return 0;
    }

    enum class HubTab {
        Projects = 0,
        Installs = 1
    };

    enum class AsyncTaskKind {
        None = 0,
        CheckUpdates,
        InstallEngine,
        ImportSample,
        UpdateHub
    };

    struct HubUiState {
        hub::HubModel model;
        HubFonts fonts;
        float dpiScale = 1.0f;

        fs::path configPath;
        fs::path exeDir;
        fs::path exePath;
        fs::path repoRoot;
        fs::path managedInstallsDir;
        fs::path sampleCacheDir;
        std::vector<hub::CachedSampleInfo> cachedSamples;

        HubTab activeTab = HubTab::Projects;
        char searchBuf[128] = {};

        std::string statusMessage;
        bool        statusIsError = false;

        // .NET 10 SDK detection + Release catalog / Updater state (EV2.20)
        hub::DotnetSdkStatus dotnetSdk;
        hub::ReleaseCatalog  catalog;
        bool                 catalogFetched = false;
        std::string          catalogError;
        char                 updateSourceBuf[512] = {};
        bool                 includePrereleases = false;
        bool                 requestExitForUpdate = false;

        // Available newer Hub release (populated after catalog fetch)
        bool                 hasHubUpdate = false;
        std::string          hubUpdateVersion;
        hub::ReleaseAsset    hubUpdateAsset;

        // Background async task state (keeps ImGui responsive during downloads)
        std::thread          worker;
        std::mutex           workerMutex;
        std::atomic<bool>    workerRunning{false};
        std::atomic<bool>    workerCompleted{false};
        AsyncTaskKind        workerKind = AsyncTaskKind::None;
        std::string          workerStage;
        float                workerProgress = -1.0f; // <0 = indeterminate
        bool                 workerOk = false;
        std::string          workerError;
        hub::ReleaseCatalog  workerCatalogResult;
        fs::path             workerStagedDir;
        std::string          workerVersion;
        fs::path             workerSampleParentDir;
        std::string          workerSampleProjectName;
        std::string          workerSampleInstallId;
        std::string          workerSampleRenderer;
        bool                 workerSampleLaunchAfter = false;

        ~HubUiState() {
            if (worker.joinable()) worker.join();
        }

        // New Project modal state
        bool openNewProjectModal = false;
        hub::ProjectTemplate newTemplate = hub::ProjectTemplate::Vulkan3DPBR;
        char newProjectName[128] = "MyCatSplatGame";
        char newProjectLocation[512] = {};
        int  newRendererIdx = 0;
        int  newScriptIdx   = 0;
        std::string newInstallId;
        bool launchAfterCreate = true;
        std::string newProjectError;

        // Import Sample Project modal state (EV2.20)
        bool openImportSampleModal = false;
        char sampleProjectName[128] = "PlatformerDemo";
        char sampleProjectLocation[512] = {};
        char sampleLocalArchive[512] = {};
        int  sampleCatalogIdx = 0;
        int  sampleRendererIdx = 0;
        std::string sampleInstallId;
        bool launchSampleAfterImport = true;
        std::string sampleImportError;

        // Add Existing Project modal
        bool openAddProjectModal = false;
        char existingProjectPath[512] = {};
        std::string existingProjectError;

        // Add Custom Install modal
        bool openAddInstallModal = false;
        char customInstallPath[512] = {};
        std::string customInstallError;

        // Export Standalone Package modal
        bool openExportModal = false;
        int  exportProjectIdx = -1;
        int  exportPresetIdx  = 0;
        char exportOutputDir[512]   = {};
        char exportTemplateDir[512] = {};
        bool exportHaveResult = false;
        hub::ExportSummary exportResult{};

        static std::string currentHubVersionString() {
#ifdef CSE_ENGINE_VERSION
            return CSE_ENGINE_VERSION;
#else
            return "2.0.0";
#endif
        }

        void setStatus(const std::string& msg, bool isErr = false) {
            statusMessage = msg;
            statusIsError = isErr;
        }

        void saveConfig() {
            model.Save(configPath);
        }

        void refreshCachedSamples() {
            cachedSamples = hub::ListCachedSamples(sampleCacheDir);
        }

        void joinWorkerIfIdle() {
            if (!workerRunning.load() && worker.joinable()) {
                worker.join();
            }
        }

        void setWorkerProgress(const std::string& stage, float frac) {
            std::lock_guard<std::mutex> lk(workerMutex);
            workerStage    = stage;
            workerProgress = frac;
        }

        void refreshHubUpdateBanner() {
            hasHubUpdate = false;
            hubUpdateVersion.clear();
            hubUpdateAsset = {};
            const std::string curVer  = currentHubVersionString();
            const std::string plat    = hub::CurrentPlatformId();
            for (const auto& rel : catalog.releases) {
                if (rel.prerelease && !includePrereleases) continue;
                const auto* hubAsset = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Hub, plat);
                if (!hubAsset) continue;
                if (hub::IsNewerVersion(curVer, rel.version)) {
                    hasHubUpdate     = true;
                    hubUpdateVersion = rel.version;
                    hubUpdateAsset   = *hubAsset;
                    return;
                }
            }
        }

        bool isVersionInstalled(const std::string& ver) const {
            for (const auto& inst : model.installs()) {
                if (inst.version == ver) return true;
            }
            return false;
        }

        void startCheckUpdates() {
            if (workerRunning.load()) {
                setStatus("Another background download or update task is already running.", true);
                return;
            }
            joinWorkerIfIdle();

            const std::string src = updateSourceBuf;
            model.setUpdateSourceUrl(src);
            model.setIncludePrereleases(includePrereleases);
            saveConfig();

            workerKind      = AsyncTaskKind::CheckUpdates;
            workerRunning   = true;
            workerCompleted = false;
            setWorkerProgress("Checking Cat Splat releases...", -1.0f);

            worker = std::thread([this, src]() {
                hub::ReleaseCatalog cat;
                std::string err;
                bool ok = false;

                std::error_code ec;
                if (!src.empty() && fs::is_directory(fs::path(src), ec)) {
                    ok = hub::LoadLocalReleaseDirectory(fs::path(src), cat, err);
                } else {
                    const std::string url = src.empty() ? hub::DefaultGitHubReleasesApiUrl() : src;
                    std::string body;
                    if (hub::HttpGetText(url, body, err)) {
                        ok = hub::ParseGitHubReleasesJson(body, cat, err);
                        if (ok) {
                            for (auto& rel : cat.releases) {
                                if (!rel.sha256SumsUrl.empty()) {
                                    std::string sumsBody, sumsErr;
                                    if (hub::HttpGetText(rel.sha256SumsUrl, sumsBody, sumsErr)) {
                                        hub::ApplySha256Sums(rel, sumsBody);
                                    }
                                }
                            }
                        }
                    }
                }

                {
                    std::lock_guard<std::mutex> lk(workerMutex);
                    workerOk            = ok;
                    workerError         = err;
                    workerCatalogResult = std::move(cat);
                }
                workerRunning   = false;
                workerCompleted = true;
            });
        }

        void startDownloadAndInstallEngine(const std::string& version, const hub::ReleaseAsset& asset) {
            if (workerRunning.load()) {
                setStatus("Another background download or update task is already running.", true);
                return;
            }
            joinWorkerIfIdle();

            workerKind      = AsyncTaskKind::InstallEngine;
            workerVersion   = version;
            workerRunning   = true;
            workerCompleted = false;
            setWorkerProgress("Downloading Engine " + version + "...", 0.0f);

            worker = std::thread([this, version, asset]() {
                std::error_code ec;
                const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
                const fs::path workDir = fs::temp_directory_path(ec) /
                                         ("CatSplatHub_eng_" + std::to_string(stamp));
                const fs::path archivePath = workDir / asset.filename;
                const fs::path extractDir  = workDir / "extracted";

                std::string err;
                bool ok = hub::DownloadFile(
                    asset.url, archivePath,
                    [&](std::uint64_t got, std::uint64_t total) {
                        const std::uint64_t denom = (total > 0) ? total : asset.sizeBytes;
                        const float frac = (denom > 0)
                            ? std::clamp(static_cast<float>(got) / static_cast<float>(denom), 0.0f, 1.0f)
                            : -1.0f;
                        char buf[128];
                        if (denom > 0) {
                            std::snprintf(buf, sizeof(buf), "Downloading Engine %s (%.1f / %.1f MB)...",
                                          version.c_str(),
                                          static_cast<double>(got) / (1024.0 * 1024.0),
                                          static_cast<double>(denom) / (1024.0 * 1024.0));
                        } else {
                            std::snprintf(buf, sizeof(buf), "Downloading Engine %s (%.1f MB)...",
                                          version.c_str(),
                                          static_cast<double>(got) / (1024.0 * 1024.0));
                        }
                        setWorkerProgress(buf, frac);
                    },
                    err);

                if (ok && !asset.sha256.empty()) {
                    setWorkerProgress("Verifying SHA-256 checksum...", -1.0f);
                    std::string actualHex;
                    if (!hub::Sha256FileHex(archivePath, actualHex, err)) {
                        ok = false;
                    } else if (actualHex != asset.sha256) {
                        ok  = false;
                        err = "SHA-256 mismatch for " + asset.filename + " (expected " +
                              asset.sha256.substr(0, 12) + "..., got " + actualHex.substr(0, 12) + "...).";
                    }
                }

                if (ok) {
                    setWorkerProgress("Extracting Engine " + version + "...", -1.0f);
                    ok = hub::ExtractArchive(archivePath, extractDir, err);
                }

                if (!ok) {
                    fs::remove_all(workDir, ec);
                }

                {
                    std::lock_guard<std::mutex> lk(workerMutex);
                    workerOk        = ok;
                    workerError     = err;
                    workerStagedDir = extractDir;
                }
                workerRunning   = false;
                workerCompleted = true;
            });
        }

        void startImportSample(const std::string& sourceUrlOrFile,
                               const std::string& cacheFilename,
                               const std::string& expectedSha256,
                               std::uint64_t expectedBytes,
                               const fs::path& parentDir,
                               const std::string& projectName,
                               const std::string& installId,
                               const std::string& renderBackend,
                               bool launchAfter) {
            if (workerRunning.load()) {
                setStatus("Another background download or update task is already running.", true);
                return;
            }
            joinWorkerIfIdle();

            workerKind              = AsyncTaskKind::ImportSample;
            workerSampleParentDir   = parentDir;
            workerSampleProjectName = projectName;
            workerSampleInstallId   = installId;
            workerSampleRenderer    = renderBackend;
            workerSampleLaunchAfter = launchAfter;
            workerRunning           = true;
            workerCompleted         = false;
            setWorkerProgress("Preparing sample template...", 0.0f);

            const fs::path cacheDirCopy = sampleCacheDir;
            worker = std::thread([this, sourceUrlOrFile, cacheFilename, expectedSha256, expectedBytes, cacheDirCopy]() {
                std::error_code ec;
                const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
                const fs::path workDir    = fs::temp_directory_path(ec) /
                                            ("CatSplatHub_sample_" + std::to_string(stamp));
                const fs::path extractDir = workDir / "extracted";

                std::string err;
                fs::path archiveToExtract;
                bool ok = true;

                // Reuse previously downloaded sample template from persistent cache when valid!
                const std::string effectiveName = !cacheFilename.empty()
                    ? cacheFilename
                    : fs::path(sourceUrlOrFile).filename().string();
                if (!effectiveName.empty() &&
                    hub::FindCachedSampleArchive(cacheDirCopy, effectiveName, expectedSha256, archiveToExtract)) {
                    setWorkerProgress("Using cached sample template (no download needed)...", 0.65f);
                } else {
                    const fs::path dlPath = workDir / (effectiveName.empty() ? std::string("sample.zip") : effectiveName);
                    ok = hub::DownloadFile(
                        sourceUrlOrFile, dlPath,
                        [&](std::uint64_t got, std::uint64_t total) {
                            const std::uint64_t denom = (total > 0) ? total : expectedBytes;
                            const float frac = (denom > 0)
                                ? std::clamp(static_cast<float>(got) / static_cast<float>(denom), 0.0f, 1.0f)
                                : -1.0f;
                            setWorkerProgress("Downloading sample template (cached for reuse)...", frac);
                        },
                        err);

                    if (ok && !expectedSha256.empty()) {
                        setWorkerProgress("Verifying sample SHA-256...", -1.0f);
                        std::string actualHex;
                        if (!hub::Sha256FileHex(dlPath, actualHex, err)) {
                            ok = false;
                        } else if (actualHex != expectedSha256) {
                            ok  = false;
                            err = "Sample SHA-256 checksum mismatch.";
                        }
                    }

                    if (ok) {
                        fs::path storedPath;
                        std::string cacheErr;
                        if (hub::StoreSampleArchiveInCache(dlPath, cacheDirCopy, effectiveName, storedPath, cacheErr)) {
                            archiveToExtract = storedPath;
                        } else {
                            archiveToExtract = dlPath;
                        }
                    }
                }

                if (ok) {
                    setWorkerProgress("Extracting sample project...", -1.0f);
                    ok = hub::ExtractArchive(archiveToExtract, extractDir, err);
                }

                if (!ok) {
                    fs::remove_all(workDir, ec);
                }

                {
                    std::lock_guard<std::mutex> lk(workerMutex);
                    workerOk        = ok;
                    workerError     = err;
                    workerStagedDir = extractDir;
                }
                workerRunning   = false;
                workerCompleted = true;
            });
        }

        void startSelfUpdateHub(const std::string& version, const hub::ReleaseAsset& asset) {
            if (workerRunning.load()) {
                setStatus("Another background download or update task is already running.", true);
                return;
            }
            joinWorkerIfIdle();

            workerKind      = AsyncTaskKind::UpdateHub;
            workerVersion   = version;
            workerRunning   = true;
            workerCompleted = false;
            setWorkerProgress("Downloading Cat Splat Hub " + version + "...", 0.0f);

            worker = std::thread([this, version, asset]() {
                std::error_code ec;
                const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
                const fs::path workDir     = fs::temp_directory_path(ec) /
                                             ("CatSplatHub_selfupdate_" + std::to_string(stamp));
                const fs::path archivePath = workDir / asset.filename;
                const fs::path extractDir  = workDir / "extracted";

                std::string err;
                bool ok = hub::DownloadFile(
                    asset.url, archivePath,
                    [&](std::uint64_t got, std::uint64_t total) {
                        const std::uint64_t denom = (total > 0) ? total : asset.sizeBytes;
                        const float frac = (denom > 0)
                            ? std::clamp(static_cast<float>(got) / static_cast<float>(denom), 0.0f, 1.0f)
                            : -1.0f;
                        setWorkerProgress("Downloading Cat Splat Hub " + version + "...", frac);
                    },
                    err);

                if (ok && !asset.sha256.empty()) {
                    setWorkerProgress("Verifying Hub SHA-256...", -1.0f);
                    std::string actualHex;
                    if (!hub::Sha256FileHex(archivePath, actualHex, err)) {
                        ok = false;
                    } else if (actualHex != asset.sha256) {
                        ok  = false;
                        err = "Hub update SHA-256 checksum mismatch.";
                    }
                }

                if (ok) {
                    setWorkerProgress("Extracting Hub update...", -1.0f);
                    ok = hub::ExtractArchive(archivePath, extractDir, err);
                }

                if (!ok) {
                    fs::remove_all(workDir, ec);
                }

                {
                    std::lock_guard<std::mutex> lk(workerMutex);
                    workerOk        = ok;
                    workerError     = err;
                    workerStagedDir = extractDir;
                }
                workerRunning   = false;
                workerCompleted = true;
            });
        }

        void pollAsyncTasks() {
            if (!workerCompleted.exchange(false)) return;
            joinWorkerIfIdle();

            bool ok = false;
            std::string err;
            fs::path stagedDir;
            hub::ReleaseCatalog fetchedCat;
            {
                std::lock_guard<std::mutex> lk(workerMutex);
                ok         = workerOk;
                err        = workerError;
                stagedDir  = workerStagedDir;
                fetchedCat = std::move(workerCatalogResult);
            }

            const AsyncTaskKind kind = workerKind;
            workerKind = AsyncTaskKind::None;
            std::error_code ec;

            if (kind == AsyncTaskKind::CheckUpdates) {
                catalogFetched = true;
                if (ok) {
                    catalog = std::move(fetchedCat);
                    catalogError.clear();
                    refreshHubUpdateBanner();
                    setStatus("Found " + std::to_string(catalog.releases.size()) +
                              " Cat Splat release(s) in catalog.");
                } else {
                    catalogError = err;
                    setStatus("Update check failed: " + err, true);
                }
            } else if (kind == AsyncTaskKind::InstallEngine) {
                if (ok) {
                    std::string installId, instErr;
                    if (hub::InstallStagedEngineDirectory(
                            stagedDir, managedInstallsDir, workerVersion, model, installId, instErr)) {
                        saveConfig();
                        setStatus("Installed Cat Splat Engine " + workerVersion + " into Hub-managed installs.");
                    } else {
                        setStatus("Install failed: " + instErr, true);
                    }
                } else {
                    setStatus("Engine download failed: " + err, true);
                }
                if (!stagedDir.empty()) fs::remove_all(stagedDir.parent_path(), ec);
            } else if (kind == AsyncTaskKind::ImportSample) {
                refreshCachedSamples();
                if (ok) {
                    std::string impErr;
                    if (hub::ImportSampleProjectDirectory(
                            stagedDir, workerSampleParentDir, workerSampleProjectName,
                            workerSampleInstallId, model, impErr, workerSampleRenderer)) {
                        saveConfig();
                        setStatus("Imported sample project '" + workerSampleProjectName +
                                  "' (" + (workerSampleRenderer.empty() ? std::string("Default") : workerSampleRenderer) +
                                  ") with C# IDE workspace files.");
                        if (workerSampleLaunchAfter && !model.projects().empty()) {
                            hub::LaunchCommand cmd;
                            if (model.BuildLaunchCommand(0, /*launchPlayer=*/false, cmd, impErr) &&
                                hub::LaunchDetachedProcess(cmd, impErr)) {
                                model.MarkProjectOpened(0);
                                saveConfig();
                                setStatus("Imported & launched '" + workerSampleProjectName + "' in Editor.");
                            }
                        }
                    } else {
                        setStatus("Sample import failed: " + impErr, true);
                    }
                } else {
                    setStatus("Sample download failed: " + err, true);
                }
                if (!stagedDir.empty()) fs::remove_all(stagedDir.parent_path(), ec);
            } else if (kind == AsyncTaskKind::UpdateHub) {
                if (ok) {
                    std::string updErr;
                    if (hub::LaunchHubSelfUpdateAndExit(stagedDir, exeDir, exePath, updErr)) {
                        setStatus("Restarting Cat Splat Hub to apply v" + workerVersion + "...");
                        requestExitForUpdate = true;
                    } else {
                        setStatus("Hub self-update failed: " + updErr, true);
                        fs::remove_all(stagedDir.parent_path(), ec);
                    }
                } else {
                    setStatus("Hub update download failed: " + err, true);
                    if (!stagedDir.empty()) fs::remove_all(stagedDir.parent_path(), ec);
                }
            }
        }

        void openNewProjectWithTemplate(hub::ProjectTemplate tmpl) {
            newTemplate    = tmpl;
            newRendererIdx = rendererIndexFromName(hub::TemplateDefaultRenderer(tmpl));
            newScriptIdx   = scriptIndexFromName(hub::TemplateDefaultScripts(tmpl));
            openNewProjectModal = true;
        }

        void launchDemoWorkspace(const hub::EngineInstall& inst,
                                 const char* rendererFlag,
                                 const char* sceneArg = nullptr) {
            hub::LaunchCommand cmd;
            cmd.executable = inst.editorExe;
            cmd.workingDir = inst.binDir;
            cmd.args = {"--project", inst.binDir, rendererFlag};
            if (sceneArg && *sceneArg) cmd.args.push_back(sceneArg);
            std::string err;
            if (hub::LaunchDetachedProcess(cmd, err)) {
                setStatus(std::string("Launched ") + inst.name + " (" + rendererFlag + ")" +
                          (sceneArg ? (std::string(" -> ") + sceneArg) : " in default workspace."));
            } else {
                setStatus("Launch failed: " + err, true);
            }
        }
    };

    void DrawNewProjectModal(HubUiState& st) {
        if (st.openNewProjectModal) {
            ImGui::OpenPopup("Create New Project");
            st.openNewProjectModal = false;
            st.newProjectError.clear();
            if (st.newProjectLocation[0] == '\0') {
                const std::string defDir = hub::HubModel::DefaultProjectsDirectory().string();
                std::snprintf(st.newProjectLocation, sizeof(st.newProjectLocation), "%s", defDir.c_str());
            }
            if (st.newInstallId.empty()) {
                if (const auto* def = st.model.DefaultInstall()) {
                    st.newInstallId = def->id;
                }
            }
        }

        const float s = st.dpiScale;
        ImGui::SetNextWindowSize(ImVec2(820.0f * s, 0.0f), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * s, 20.0f * s));
        const bool open = ImGui::BeginPopupModal(
            "Create New Project", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar();
        if (!open) return;

        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::TextUnformatted("Create New Project");
        if (st.fonts.heading) ImGui::PopFont();
        ImGui::TextColored(kMuted, "Choose a starting template and configure your project's renderer and scripting runtime.");
        ImGui::Spacing();
        ImGui::Spacing();

        const hub::ProjectTemplate templates[3] = {
            hub::ProjectTemplate::Vulkan3DPBR,
            hub::ProjectTemplate::Fighting2D,
            hub::ProjectTemplate::Blank
        };

        const float cardW = (ImGui::GetContentRegionAvail().x - 20.0f * s) / 3.0f;
        const float cardH = 162.0f * s;
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine();
            const hub::ProjectTemplate tmpl = templates[i];
            const bool selected = (st.newTemplate == tmpl);

            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_ChildBg,
                                  selected ? mixColor(kCard, kAccent, 0.14f) : kCard);
            ImGui::PushStyleColor(ImGuiCol_Border, selected ? kAccent : kBorder);
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, selected ? 2.0f : 1.0f);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * s, 12.0f * s));

            ImGui::BeginChild("ModalTemplateCard", ImVec2(cardW, cardH),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding,
                              ImGuiWindowFlags_NoScrollbar);
            if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
            ImGui::TextColored(selected ? kAccent : kText, "%s", hub::TemplateDisplayName(tmpl));
            if (st.fonts.bold) ImGui::PopFont();

            ImGui::Spacing();
            if (st.fonts.small) ImGui::PushFont(st.fonts.small);
            ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
            ImGui::TextWrapped("%s", hub::TemplateDescription(tmpl));
            ImGui::PopStyleColor();
            if (st.fonts.small) ImGui::PopFont();

            ImGui::SetCursorPosY(cardH - 38.0f * s);
            const char* defR = hub::TemplateDefaultRenderer(tmpl);
            DrawPill(defR, std::strcmp(defR, "Vulkan") == 0 ? kAccent : kBlue, st.fonts, s);
            ImGui::SameLine();
            DrawPill(hub::TemplateDefaultScripts(tmpl), kGreen, st.fonts, s);

            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                st.newTemplate    = tmpl;
                st.newRendererIdx = rendererIndexFromName(defR);
                st.newScriptIdx   = scriptIndexFromName(hub::TemplateDefaultScripts(tmpl));
            }
            ImGui::EndChild();
            ImGui::PopStyleVar(2);
            ImGui::PopStyleColor(2);
            ImGui::PopID();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Project Name");
        if (st.fonts.bold) ImGui::PopFont();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##ProjName", st.newProjectName, sizeof(st.newProjectName));

        ImGui::Spacing();
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Location");
        if (st.fonts.bold) ImGui::PopFont();
        const float browseBtnW = 112.0f * s;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseBtnW - 10.0f * s);
        ImGui::InputText("##ProjLoc", st.newProjectLocation, sizeof(st.newProjectLocation));
        ImGui::SameLine();
        if (SecondaryButton("Browse...", ImVec2(browseBtnW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Parent Folder for New Project", picked)) {
                std::snprintf(st.newProjectLocation, sizeof(st.newProjectLocation),
                              "%s", picked.string().c_str());
            }
        }

        const fs::path previewPath = fs::path(st.newProjectLocation) / st.newProjectName;
        if (st.fonts.small) ImGui::PushFont(st.fonts.small);
        ImGui::TextColored(kMuted, "Destination: %s", previewPath.string().c_str());
        if (st.fonts.small) ImGui::PopFont();

        ImGui::Spacing();
        const float colW = (ImGui::GetContentRegionAvail().x - 20.0f * s) / 3.0f;

        ImGui::BeginGroup();
        ImGui::TextColored(kMuted, "Renderer");
        ImGui::SetNextItemWidth(colW);
        ImGui::Combo("##NewRenderer", &st.newRendererIdx, kRenderers, IM_ARRAYSIZE(kRenderers));
        ImGui::EndGroup();

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextColored(kMuted, "Scripting");
        ImGui::SetNextItemWidth(colW);
        ImGui::Combo("##NewScripts", &st.newScriptIdx, kScripts, IM_ARRAYSIZE(kScripts));
        ImGui::EndGroup();

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextColored(kMuted, "Engine Install");
        ImGui::SetNextItemWidth(colW);
        const auto* curInst = st.model.FindInstall(st.newInstallId);
        if (!curInst) curInst = st.model.DefaultInstall();
        const char* previewLabel = curInst ? curInst->name.c_str() : "(No install found)";
        if (ImGui::BeginCombo("##NewInstall", previewLabel)) {
            for (const auto& inst : st.model.installs()) {
                const bool isSel = (curInst && curInst->id == inst.id);
                if (ImGui::Selectable(inst.name.c_str(), isSel)) {
                    st.newInstallId = inst.id;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndGroup();

        ImGui::Spacing();
        ImGui::Checkbox("Launch in Editor immediately after creating", &st.launchAfterCreate);

        if (!st.newProjectError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kRed, "%s", st.newProjectError.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float btnH = 36.0f * s;
        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 270.0f * s);
        if (SecondaryButton("Cancel", ImVec2(110.0f * s, btnH))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Create Project", st.fonts, ImVec2(150.0f * s, btnH))) {
            std::string err;
            if (st.model.CreateProjectFromTemplate(
                    fs::path(st.newProjectLocation),
                    st.newProjectName,
                    st.newTemplate,
                    kRenderers[st.newRendererIdx],
                    kScripts[st.newScriptIdx],
                    st.newInstallId,
                    err)) {
                st.saveConfig();
                st.setStatus(std::string("Created project '") + st.newProjectName + "'.");
                if (st.launchAfterCreate && !st.model.projects().empty()) {
                    hub::LaunchCommand cmd;
                    if (st.model.BuildLaunchCommand(0, /*launchPlayer=*/false, cmd, err)) {
                        if (hub::LaunchDetachedProcess(cmd, err)) {
                            st.model.MarkProjectOpened(0);
                            st.saveConfig();
                            st.setStatus(std::string("Created & launched '") + st.newProjectName + "' in Editor.");
                        } else {
                            st.setStatus("Project created, but launch failed: " + err, true);
                        }
                    } else {
                        st.setStatus("Project created, but could not launch: " + err, true);
                    }
                }
                ImGui::CloseCurrentPopup();
            } else {
                st.newProjectError = err;
            }
        }

        ImGui::EndPopup();
    }

    void DrawAddExistingProjectModal(HubUiState& st) {
        if (st.openAddProjectModal) {
            ImGui::OpenPopup("Add Existing Project");
            st.openAddProjectModal = false;
            st.existingProjectError.clear();
        }

        const float s = st.dpiScale;
        ImGui::SetNextWindowSize(ImVec2(600.0f * s, 0.0f), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * s, 18.0f * s));
        const bool open = ImGui::BeginPopupModal(
            "Add Existing Project", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar();
        if (!open) return;

        ImGui::TextUnformatted("Select a project directory (containing Exported/ or scene assets):");
        ImGui::Spacing();
        const float browseW = 110.0f * s;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 10.0f * s);
        ImGui::InputText("##ExistProjPath", st.existingProjectPath, sizeof(st.existingProjectPath));
        ImGui::SameLine();
        if (SecondaryButton("Browse...", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Existing Cat Splat Project Folder", picked)) {
                std::snprintf(st.existingProjectPath, sizeof(st.existingProjectPath),
                              "%s", picked.string().c_str());
            }
        }

        if (!st.existingProjectError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kRed, "%s", st.existingProjectError.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 240.0f * s);
        if (SecondaryButton("Cancel", ImVec2(105.0f * s, 34.0f * s))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Add Project", st.fonts, ImVec2(125.0f * s, 34.0f * s))) {
            std::string err;
            if (st.model.AddExistingProject(fs::path(st.existingProjectPath), err)) {
                st.saveConfig();
                st.setStatus(std::string("Added project: ") + st.existingProjectPath);
                ImGui::CloseCurrentPopup();
            } else {
                st.existingProjectError = err;
            }
        }
        ImGui::EndPopup();
    }

    void DrawAddCustomInstallModal(HubUiState& st) {
        if (st.openAddInstallModal) {
            ImGui::OpenPopup("Add Engine Install");
            st.openAddInstallModal = false;
            st.customInstallError.clear();
        }

        const float s = st.dpiScale;
        ImGui::SetNextWindowSize(ImVec2(620.0f * s, 0.0f), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * s, 18.0f * s));
        const bool open = ImGui::BeginPopupModal(
            "Add Engine Install", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar();
        if (!open) return;

        ImGui::TextUnformatted("Select a build output folder containing Editor.exe (e.g. build/bin/RelWithDebInfo):");
        ImGui::Spacing();
        const float browseW = 110.0f * s;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 10.0f * s);
        ImGui::InputText("##CustomInstallPath", st.customInstallPath, sizeof(st.customInstallPath));
        ImGui::SameLine();
        if (SecondaryButton("Browse...", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Engine Install Binary Folder", picked)) {
                std::snprintf(st.customInstallPath, sizeof(st.customInstallPath),
                              "%s", picked.string().c_str());
            }
        }

        if (!st.customInstallError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kRed, "%s", st.customInstallError.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 240.0f * s);
        if (SecondaryButton("Cancel", ImVec2(105.0f * s, 34.0f * s))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Add Install", st.fonts, ImVec2(125.0f * s, 34.0f * s))) {
            std::string err;
            if (st.model.AddCustomInstall(fs::path(st.customInstallPath), err)) {
                st.saveConfig();
                st.setStatus(std::string("Registered engine install: ") + st.customInstallPath);
                ImGui::CloseCurrentPopup();
            } else {
                st.customInstallError = err;
            }
        }
        ImGui::EndPopup();
    }

    void DrawExportProjectModal(HubUiState& st) {
        if (st.openExportModal) {
            ImGui::OpenPopup("Export Standalone Package");
            st.openExportModal  = false;
            st.exportHaveResult = false;
            st.exportResult     = {};
            if (st.exportProjectIdx >= 0 &&
                static_cast<std::size_t>(st.exportProjectIdx) < st.model.projects().size()) {
                const auto& proj = st.model.projects()[static_cast<std::size_t>(st.exportProjectIdx)];
                st.exportPresetIdx = (proj.renderBackend == "OpenGL") ? 1 : 0;
                const auto preset = static_cast<hub::ExportTargetPreset>(st.exportPresetIdx);
                const fs::path defOut = fs::path(proj.path) / "Builds" / hub::ExportPresetId(preset);
                std::snprintf(st.exportOutputDir, sizeof(st.exportOutputDir), "%s", defOut.string().c_str());
                st.exportTemplateDir[0] = '\0'; // auto-use project's Engine Install
            }
        }

        const float s = st.dpiScale;
        ImGui::SetNextWindowSize(ImVec2(660.0f * s, 0.0f), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * s, 20.0f * s));
        const bool open = ImGui::BeginPopupModal(
            "Export Standalone Package", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar();
        if (!open) return;

        if (st.exportProjectIdx < 0 ||
            static_cast<std::size_t>(st.exportProjectIdx) >= st.model.projects().size()) {
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }

        const auto& proj = st.model.projects()[static_cast<std::size_t>(st.exportProjectIdx)];
        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::Text("Export '%s'", proj.name.c_str());
        if (st.fonts.heading) ImGui::PopFont();
        ImGui::TextColored(kMuted,
            "Packages a stripped standalone Player bundle with your project's Exported/ assets and compiled C# scripts.");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const char* presetLabels[4] = {
            hub::ExportPresetDisplayName(hub::ExportTargetPreset::WindowsX64Vulkan),
            hub::ExportPresetDisplayName(hub::ExportTargetPreset::WindowsX64OpenGL),
            hub::ExportPresetDisplayName(hub::ExportTargetPreset::LinuxSteamDeckVulkan),
            hub::ExportPresetDisplayName(hub::ExportTargetPreset::WebWasmWebGPU),
        };
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Target Hardware Profile");
        if (st.fonts.bold) ImGui::PopFont();
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##ExportPreset", &st.exportPresetIdx, presetLabels, 4)) {
            const auto preset = static_cast<hub::ExportTargetPreset>(st.exportPresetIdx);
            const fs::path defOut = fs::path(proj.path) / "Builds" / hub::ExportPresetId(preset);
            std::snprintf(st.exportOutputDir, sizeof(st.exportOutputDir), "%s", defOut.string().c_str());
        }

        ImGui::Spacing();
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Output Folder");
        if (st.fonts.bold) ImGui::PopFont();
        const float browseW = 110.0f * s;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 10.0f * s);
        ImGui::InputText("##ExportOutDir", st.exportOutputDir, sizeof(st.exportOutputDir));
        ImGui::SameLine();
        if (SecondaryButton("Browse...", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Export Output Folder", picked)) {
                std::snprintf(st.exportOutputDir, sizeof(st.exportOutputDir), "%s", picked.string().c_str());
            }
        }

        ImGui::Spacing();
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Export Template Folder (optional)");
        if (st.fonts.bold) ImGui::PopFont();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 10.0f * s);
        ImGui::InputTextWithHint("##ExportTemplateDir",
                                 "Leave blank to use project's Engine Install (Windows x64)",
                                 st.exportTemplateDir, sizeof(st.exportTemplateDir));
        ImGui::SameLine();
        if (SecondaryButton("Browse...##Tmpl", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Cross-Platform Export Template Folder", picked)) {
                std::snprintf(st.exportTemplateDir, sizeof(st.exportTemplateDir), "%s", picked.string().c_str());
            }
        }

        if (st.exportHaveResult) {
            ImGui::Spacing();
            if (st.exportResult.ok) {
                const double mb = static_cast<double>(st.exportResult.totalBytes) / (1024.0 * 1024.0);
                ImGui::TextColored(kGreen,
                    "Exported OK (%.1f MB | %d runtime, %d assets, %d dev files stripped)",
                    mb, st.exportResult.runtimeFiles, st.exportResult.assetFiles, st.exportResult.strippedFiles);
                if (SecondaryButton("Open Export Folder", ImVec2(170.0f * s, 32.0f * s))) {
                    hub::RevealInExplorer(fs::path(st.exportResult.outputDir));
                }
            } else {
                ImGui::TextColored(kRed, "%s", st.exportResult.error.c_str());
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 275.0f * s);
        if (SecondaryButton("Close", ImVec2(105.0f * s, 36.0f * s))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Export Package", st.fonts, ImVec2(160.0f * s, 36.0f * s))) {
            const auto preset = static_cast<hub::ExportTargetPreset>(st.exportPresetIdx);
            st.exportResult = st.model.ExportProjectPackage(
                static_cast<std::size_t>(st.exportProjectIdx),
                preset,
                fs::path(st.exportOutputDir),
                st.exportTemplateDir[0] ? fs::path(st.exportTemplateDir) : fs::path());
            st.exportHaveResult = true;
            if (st.exportResult.ok) {
                st.setStatus("Exported '" + proj.name + "' (" + hub::ExportPresetId(preset) + ") -> " + st.exportResult.outputDir);
            } else {
                st.setStatus("Export failed: " + st.exportResult.error, true);
            }
        }

        ImGui::EndPopup();
    }

    void DrawImportSampleModal(HubUiState& st) {
        if (st.openImportSampleModal) {
            ImGui::OpenPopup("Import Sample Project");
            st.openImportSampleModal = false;
            st.sampleImportError.clear();
            st.refreshCachedSamples();
            if (st.sampleProjectLocation[0] == '\0') {
                const std::string defDir = hub::HubModel::DefaultProjectsDirectory().string();
                std::snprintf(st.sampleProjectLocation, sizeof(st.sampleProjectLocation), "%s", defDir.c_str());
            }
            // Auto-suggest an unused project folder name so users can quickly spin up
            // multiple independent projects from the same cached sample template.
            {
                std::error_code ec;
                const fs::path baseDir(st.sampleProjectLocation);
                std::string candidate = "PlatformerDemo";
                if (fs::exists(baseDir / candidate, ec)) {
                    for (int n = 2; n < 100; ++n) {
                        std::string next = "PlatformerDemo" + std::to_string(n);
                        if (!fs::exists(baseDir / next, ec)) {
                            candidate = std::move(next);
                            break;
                        }
                    }
                }
                std::snprintf(st.sampleProjectName, sizeof(st.sampleProjectName), "%s", candidate.c_str());
            }
            if (st.sampleInstallId.empty()) {
                if (const auto* def = st.model.DefaultInstall()) {
                    st.sampleInstallId = def->id;
                }
            }
            if (!st.catalogFetched && !st.workerRunning.load()) {
                st.startCheckUpdates();
            }
        }

        const float s = st.dpiScale;
        ImGui::SetNextWindowSize(ImVec2(680.0f * s, 0.0f), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * s, 20.0f * s));
        const bool open = ImGui::BeginPopupModal(
            "Import Sample Project", nullptr,
            ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoResize);
        ImGui::PopStyleVar();
        if (!open) return;

        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::TextUnformatted("Import Sample Project");
        if (st.fonts.heading) ImGui::PopFont();
        ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
        ImGui::TextWrapped(
            "Download a standalone sample once (cached locally for instant offline reuse across separate projects) "
            "or pick a local sample .zip. Choose Vulkan or OpenGL below.");
        ImGui::PopStyleColor();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        struct SampleChoice {
            std::string   label;
            std::string   filename;
            std::string   sourceUrlOrPath;
            std::string   sha256;
            std::uint64_t sizeBytes = 0;
            bool          isCached  = false;
        };
        std::vector<SampleChoice> samples;

        // 1. Add all locally cached sample templates first (works completely offline!)
        for (const auto& cs : st.cachedSamples) {
            char buf[256];
            std::snprintf(buf, sizeof(buf), "%s  (%s%.1f MB)  [Cached]",
                          cs.name.c_str(),
                          cs.version.empty() ? "" : ("v" + cs.version + ", ").c_str(),
                          static_cast<double>(cs.sizeBytes) / (1024.0 * 1024.0));
            samples.push_back({buf, cs.filename, cs.archivePath, cs.sha256, cs.sizeBytes, true});
        }

        // 2. Merge remote release catalog samples (deduplicating by filename; if a
        //    remote sample matches a cached file's verified SHA-256, mark it Cached!)
        for (const auto& rel : st.catalog.releases) {
            if (rel.prerelease && !st.includePrereleases) continue;
            for (const auto& a : rel.assets) {
                if (a.kind != hub::ReleaseAssetKind::Sample) continue;
                fs::path cachedHit;
                const bool verifiedCached = hub::FindCachedSampleArchive(
                    st.sampleCacheDir, a.filename, a.sha256, cachedHit);

                bool updatedExisting = false;
                for (auto& existing : samples) {
                    if (existing.filename == a.filename) {
                        if (!verifiedCached) {
                            // Cached copy differs from official hash: prefer verified download
                            existing.isCached        = false;
                            existing.sourceUrlOrPath = a.url;
                            existing.sha256          = a.sha256;
                            existing.sizeBytes       = a.sizeBytes;
                            char buf[256];
                            std::snprintf(buf, sizeof(buf), "%s  (v%s, %.1f MB)  [Download once]",
                                          a.displayName.empty() ? a.filename.c_str() : a.displayName.c_str(),
                                          rel.version.c_str(),
                                          static_cast<double>(a.sizeBytes) / (1024.0 * 1024.0));
                            existing.label = buf;
                        } else if (!a.sha256.empty()) {
                            existing.sha256 = a.sha256;
                        }
                        updatedExisting = true;
                        break;
                    }
                }
                if (!updatedExisting) {
                    char buf[256];
                    std::snprintf(buf, sizeof(buf), "%s  (v%s, %.1f MB)  %s",
                                  a.displayName.empty() ? a.filename.c_str() : a.displayName.c_str(),
                                  rel.version.c_str(),
                                  static_cast<double>(a.sizeBytes) / (1024.0 * 1024.0),
                                  verifiedCached ? "[Cached]" : "[Download once]");
                    samples.push_back({
                        buf,
                        a.filename,
                        verifiedCached ? cachedHit.string() : a.url,
                        a.sha256,
                        a.sizeBytes,
                        verifiedCached
                    });
                }
            }
        }

        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Sample Templates (Cached & Releases)");
        if (st.fonts.bold) ImGui::PopFont();
        if (!samples.empty()) {
            if (st.sampleCatalogIdx >= static_cast<int>(samples.size())) st.sampleCatalogIdx = 0;
            const auto& curSample = samples[static_cast<std::size_t>(st.sampleCatalogIdx)];
            const float refreshW = 104.0f * s;
            const float cacheW   = 112.0f * s;
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - refreshW - cacheW - 20.0f * s);
            if (ImGui::BeginCombo("##SampleReleaseCombo", curSample.label.c_str())) {
                for (int i = 0; i < static_cast<int>(samples.size()); ++i) {
                    const bool sel = (st.sampleCatalogIdx == i);
                    if (ImGui::Selectable(samples[static_cast<std::size_t>(i)].label.c_str(), sel)) {
                        st.sampleCatalogIdx = i;
                        st.sampleLocalArchive[0] = '\0';
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(st.workerRunning.load());
            if (SecondaryButton("Refresh##Samp", ImVec2(refreshW, 0))) {
                st.refreshCachedSamples();
                st.startCheckUpdates();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (SecondaryButton("Cache Dir##Samp", ImVec2(cacheW, 0))) {
                std::error_code ec;
                fs::create_directories(st.sampleCacheDir, ec);
                hub::RevealInExplorer(st.sampleCacheDir);
            }
            if (curSample.isCached && st.sampleLocalArchive[0] == '\0') {
                DrawPill("Cached Locally - Reused Without Re-downloading", kGreen, st.fonts, s);
            }
        } else {
            ImGui::TextColored(kMuted, st.workerRunning.load()
                ? "Fetching sample catalog..."
                : "No cached or remote samples loaded yet (refresh or pick a local .zip below).");
            ImGui::SameLine();
            ImGui::BeginDisabled(st.workerRunning.load());
            if (SecondaryButton("Check Releases##Samp", ImVec2(150.0f * s, 0))) {
                st.startCheckUpdates();
            }
            ImGui::EndDisabled();
        }

        ImGui::Spacing();
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Or Local Sample Archive (.zip, optional)");
        if (st.fonts.bold) ImGui::PopFont();
        const float browseW = 110.0f * s;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 10.0f * s);
        ImGui::InputTextWithHint("##SampleLocalZip",
                                 "Leave blank to download selected release sample above",
                                 st.sampleLocalArchive, sizeof(st.sampleLocalArchive));
        ImGui::SameLine();
        if (SecondaryButton("Browse...##SampZip", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForArchiveFile("Select Cat Splat Sample Archive (.zip)", picked)) {
                std::snprintf(st.sampleLocalArchive, sizeof(st.sampleLocalArchive), "%s", picked.string().c_str());
            }
        }

        ImGui::Spacing();
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Project Name");
        if (st.fonts.bold) ImGui::PopFont();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##SampProjName", st.sampleProjectName, sizeof(st.sampleProjectName));

        ImGui::Spacing();
        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Location");
        if (st.fonts.bold) ImGui::PopFont();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 10.0f * s);
        ImGui::InputText("##SampProjLoc", st.sampleProjectLocation, sizeof(st.sampleProjectLocation));
        ImGui::SameLine();
        if (SecondaryButton("Browse...##SampLoc", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Parent Folder for Imported Sample", picked)) {
                std::snprintf(st.sampleProjectLocation, sizeof(st.sampleProjectLocation), "%s", picked.string().c_str());
            }
        }

        ImGui::Spacing();
        const float halfColW = (ImGui::GetContentRegionAvail().x - 12.0f * s) * 0.5f;
        ImGui::BeginGroup();
        ImGui::TextColored(kMuted, "Renderer");
        ImGui::SetNextItemWidth(halfColW);
        ImGui::Combo("##SampRenderer", &st.sampleRendererIdx, kRenderers, IM_ARRAYSIZE(kRenderers));
        ImGui::EndGroup();

        ImGui::SameLine(0.0f, 12.0f * s);
        ImGui::BeginGroup();
        ImGui::TextColored(kMuted, "Engine Install");
        ImGui::SetNextItemWidth(halfColW);
        const auto* curInst = st.model.FindInstall(st.sampleInstallId);
        if (!curInst) curInst = st.model.DefaultInstall();
        if (ImGui::BeginCombo("##SampInstall", curInst ? curInst->name.c_str() : "(No install found)")) {
            for (const auto& inst : st.model.installs()) {
                const bool isSel = (curInst && curInst->id == inst.id);
                if (ImGui::Selectable(inst.name.c_str(), isSel)) {
                    st.sampleInstallId = inst.id;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndGroup();

        ImGui::Spacing();
        ImGui::Checkbox("Launch in Editor immediately after importing", &st.launchSampleAfterImport);

        if (!st.sampleImportError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kRed, "%s", st.sampleImportError.c_str());
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 285.0f * s);
        if (SecondaryButton("Cancel##Samp", ImVec2(110.0f * s, 36.0f * s))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(st.workerRunning.load());
        if (AccentButton("Import Sample", st.fonts, ImVec2(165.0f * s, 36.0f * s))) {
            std::string srcUrl;
            std::string cacheFilename;
            std::string expectedSha;
            std::uint64_t expectedBytes = 0;
            if (st.sampleLocalArchive[0] != '\0') {
                srcUrl        = st.sampleLocalArchive;
                cacheFilename = fs::path(st.sampleLocalArchive).filename().string();
            } else if (!samples.empty()) {
                const auto& chosen = samples[static_cast<std::size_t>(st.sampleCatalogIdx)];
                srcUrl        = chosen.sourceUrlOrPath;
                cacheFilename = chosen.filename;
                expectedSha   = chosen.sha256;
                expectedBytes = chosen.sizeBytes;
            }

            if (srcUrl.empty()) {
                st.sampleImportError = "Select a cached/release sample or browse for a local .zip archive.";
            } else if (st.sampleProjectName[0] == '\0') {
                st.sampleImportError = "Please enter a project name.";
            } else {
                st.startImportSample(srcUrl, cacheFilename, expectedSha, expectedBytes,
                                     fs::path(st.sampleProjectLocation),
                                     st.sampleProjectName,
                                     st.sampleInstallId,
                                     kRenderers[st.sampleRendererIdx],
                                     st.launchSampleAfterImport);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndDisabled();

        ImGui::EndPopup();
    }

    void DrawProjectsTab(HubUiState& st) {
        const float s = st.dpiScale;

        // ---- Page Header Row (responsive: adapts search width or wraps cleanly) ----
        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::TextUnformatted("Projects");
        if (st.fonts.heading) ImGui::PopFont();

        const float importBtnW  = 128.0f * s;
        const float refreshBtnW = 82.0f * s;
        const float newBtnW     = 134.0f * s;
        const float gap         = ImGui::GetStyle().ItemSpacing.x;
        const float fixedBtnsW  = importBtnW + refreshBtnW + newBtnW + gap * 3.0f;
        const float headerRight = ImGui::GetWindowContentRegionMax().x;
        const float afterTitleW = (ImGui::GetWindowPos().x + headerRight) - ImGui::GetItemRectMax().x - gap;

        float searchW = 240.0f * s;
        if (afterTitleW >= fixedBtnsW + 150.0f * s) {
            searchW = std::clamp(afterTitleW - fixedBtnsW - 12.0f * s, 150.0f * s, 240.0f * s);
            ImGui::SameLine();
            const float totalW = searchW + fixedBtnsW;
            if (ImGui::GetCursorPosX() + totalW < headerRight) {
                ImGui::SetCursorPosX(headerRight - totalW);
            }
        } else {
            ImGui::Spacing();
            const float availLineW = ImGui::GetContentRegionAvail().x;
            searchW = (availLineW >= fixedBtnsW + 150.0f * s)
                ? std::clamp(availLineW - fixedBtnsW, 150.0f * s, 260.0f * s)
                : availLineW;
        }
        ImGui::SetNextItemWidth(searchW);
        ImGui::InputTextWithHint("##ProjectSearch", "Search projects by name or path...",
                                 st.searchBuf, sizeof(st.searchBuf));
        SameLineOrWrap(importBtnW);
        if (SecondaryButton("Import Sample", ImVec2(importBtnW, 0))) {
            st.openImportSampleModal = true;
        }
        SameLineOrWrap(refreshBtnW);
        if (SecondaryButton("Refresh", ImVec2(refreshBtnW, 0))) {
            st.model.RefreshProjectStatus();
            st.saveConfig();
            st.setStatus("Refreshed project list and settings.");
        }
        SameLineOrWrap(newBtnW);
        if (AccentButton("+ New Project", st.fonts, ImVec2(newBtnW, 0))) {
            st.openNewProjectModal = true;
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("ProjectsScroll", ImVec2(0, 0), ImGuiChildFlags_None);
        ImGui::PopStyleColor();

        if (st.model.projects().empty()) {
            // ---- Card 1: Hero Welcome Banner (auto-sized, zero clipping) ----
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f * s, 20.0f * s));
            ImGui::BeginChild("EmptyWelcomeCard", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                              ImGuiWindowFlags_NoScrollbar);
            {
                // Left warm-amber accent bar
                const ImVec2 pMin = ImGui::GetWindowPos();
                const ImVec2 pMax(pMin.x + 4.0f * s, pMin.y + ImGui::GetWindowHeight());
                ImGui::GetWindowDrawList()->AddRectFilled(pMin, pMax, toU32(kAccent), 4.0f * s);
            }

            if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
            ImGui::TextUnformatted("Welcome to Cat Splat Hub");
            if (st.fonts.heading) ImGui::PopFont();
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
            ImGui::TextWrapped(
                "Manage isolated Cat Splat Engine projects, switch renderers (Vulkan 1.3 RT / OpenGL) and scripting runtimes per project, "
                "or import standalone sample demos.");
            ImGui::PopStyleColor();
            ImGui::Spacing();
            ImGui::Spacing();

            if (AccentButton("+ New Project from Template", st.fonts, ImVec2(248.0f * s, 38.0f * s))) {
                st.openNewProjectModal = true;
            }
            SameLineOrWrap(198.0f * s);
            if (SecondaryButton("Import Sample Demo...", ImVec2(198.0f * s, 38.0f * s))) {
                st.openImportSampleModal = true;
            }
            SameLineOrWrap(198.0f * s);
            if (SecondaryButton("Add Existing Folder...", ImVec2(198.0f * s, 38.0f * s))) {
                fs::path picked;
                if (hub::BrowseForFolder("Select Existing Cat Splat Project Folder", picked)) {
                    std::string err;
                    if (st.model.AddExistingProject(picked, err)) {
                        st.saveConfig();
                        st.setStatus("Added project: " + picked.string());
                    } else {
                        st.setStatus(err, true);
                    }
                } else {
                    st.openAddProjectModal = true;
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();

            ImGui::Spacing();
            ImGui::Spacing();

            // ---- Section 2: Quick-Start Templates Strip ----
            if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
            ImGui::TextUnformatted("Start from a Template");
            if (st.fonts.bold) ImGui::PopFont();
            ImGui::Spacing();

            const hub::ProjectTemplate quickTemplates[3] = {
                hub::ProjectTemplate::Vulkan3DPBR,
                hub::ProjectTemplate::Fighting2D,
                hub::ProjectTemplate::Blank
            };
            const float stripAvailW = ImGui::GetContentRegionAvail().x;
            const bool stackTemplates = (stripAvailW < 680.0f * s);
            const float tplW = stackTemplates ? 0.0f : (stripAvailW - 24.0f * s) / 3.0f;
            for (int i = 0; i < 3; ++i) {
                if (i > 0 && !stackTemplates) ImGui::SameLine(0.0f, 12.0f * s);
                const hub::ProjectTemplate tmpl = quickTemplates[i];
                ImGui::PushID(100 + i);
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * s, 16.0f * s));
                ImGui::BeginChild("QuickTemplateCard",
                                  stackTemplates ? ImVec2(0.0f, 0.0f) : ImVec2(tplW, 186.0f * s),
                                  ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding |
                                      (stackTemplates ? ImGuiChildFlags_AutoResizeY : ImGuiChildFlags_None),
                                  ImGuiWindowFlags_NoScrollbar);
                const bool hovered = ImGui::IsWindowHovered();
                if (hovered) {
                    const ImVec2 wMin = ImGui::GetWindowPos();
                    const ImVec2 wMax(wMin.x + ImGui::GetWindowWidth(), wMin.y + ImGui::GetWindowHeight());
                    ImGui::GetWindowDrawList()->AddRect(wMin, wMax, toU32(kAccent, 0.85f), 8.0f * s, 0, 1.5f);
                }

                if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
                ImGui::TextColored(hovered ? kAccent : kText, "%s", hub::TemplateDisplayName(tmpl));
                if (st.fonts.bold) ImGui::PopFont();

                ImGui::Spacing();
                if (st.fonts.small) ImGui::PushFont(st.fonts.small);
                ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
                ImGui::TextWrapped("%s", hub::TemplateDescription(tmpl));
                ImGui::PopStyleColor();
                if (st.fonts.small) ImGui::PopFont();

                if (stackTemplates) {
                    ImGui::Spacing();
                } else {
                    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 6.0f * s, 144.0f * s));
                }
                const char* defR = hub::TemplateDefaultRenderer(tmpl);
                DrawPill(defR, std::strcmp(defR, "Vulkan") == 0 ? kAccent : kBlue, st.fonts, s);
                ImGui::SameLine();
                DrawPill(hub::TemplateDefaultScripts(tmpl), kGreen, st.fonts, s);

                if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    st.openNewProjectWithTemplate(tmpl);
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                ImGui::PopID();
                if (stackTemplates) ImGui::Spacing();
            }

            // ---- Section 3: Default Engine Workspace Card ----
            if (const auto* def = st.model.DefaultInstall()) {
                ImGui::Spacing();
                ImGui::Spacing();
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f * s, 16.0f * s));
                ImGui::BeginChild("QuickWorkspaceCard", ImVec2(0, 0),
                                  ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                                  ImGuiWindowFlags_NoScrollbar);

                if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
                ImGui::TextUnformatted("Default Engine Workspace");
                if (st.fonts.bold) ImGui::PopFont();
                ImGui::SameLine();
                DrawPill("DEFAULT INSTALL", kAccent, st.fonts, s);
                if (def->hasVulkan) {
                    ImGui::SameLine();
                    DrawPill("Vulkan RT + Slang", kGreen, st.fonts, s);
                }
                if (def->hasCSharp) {
                    ImGui::SameLine();
                    DrawPill("C# CoreCLR", kBlue, st.fonts, s);
                }

                if (st.fonts.small) ImGui::PushFont(st.fonts.small);
                ImGui::TextColored(kMuted, "%s  |  %s", def->name.c_str(), def->binDir.c_str());
                if (st.fonts.small) ImGui::PopFont();

                ImGui::Spacing();
                if (AccentButton("Vulkan RT Showcase", st.fonts, ImVec2(196.0f * s, 36.0f * s))) {
                    st.launchDemoWorkspace(*def, "--vulkan", "Exported/vulkan_showcase.json");
                }
                SameLineOrWrap(186.0f * s);
                if (SecondaryButton("Blank Scene (Vulkan)", ImVec2(186.0f * s, 36.0f * s))) {
                    st.launchDemoWorkspace(*def, "--vulkan");
                }
                SameLineOrWrap(186.0f * s);
                if (SecondaryButton("Blank Scene (OpenGL)", ImVec2(186.0f * s, 36.0f * s))) {
                    st.launchDemoWorkspace(*def, "--opengl");
                }
                SameLineOrWrap(92.0f * s);
                if (SecondaryButton("Folder", ImVec2(92.0f * s, 36.0f * s))) {
                    hub::RevealInExplorer(fs::path(def->binDir));
                }

                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
            }
        } else {
            int removeIdx       = -1;
            int launchEditorIdx = -1;
            int launchPlayerIdx = -1;

            auto& projects = st.model.projects();
            for (std::size_t i = 0; i < projects.size(); ++i) {
                auto& proj = projects[i];
                if (!containsCaseInsensitive(proj.name, st.searchBuf) &&
                    !containsCaseInsensitive(proj.path, st.searchBuf)) {
                    continue;
                }

                ImGui::PushID(static_cast<int>(i));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f * s, 16.0f * s));
                ImGui::BeginChild("ProjectCard", ImVec2(0, 0),
                                  ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                                  ImGuiWindowFlags_NoScrollbar);

                // Row 1: Project Name + Template Pill + Missing Warning + Last Opened
                if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
                ImGui::TextUnformatted(proj.name.c_str());
                if (st.fonts.bold) ImGui::PopFont();

                ImGui::SameLine();
                DrawPill(proj.templateName.c_str(), kPurple, st.fonts, s);

                if (proj.missingOnDisk) {
                    ImGui::SameLine();
                    DrawPill("Missing on Disk", kRed, st.fonts, s);
                }

                const std::string openedText = "Last opened: " +
                    (proj.lastOpenedIso.empty() ? "Never" : proj.lastOpenedIso);
                if (st.fonts.small) ImGui::PushFont(st.fonts.small);
                const float openedW   = ImGui::CalcTextSize(openedText.c_str()).x;
                const float rightEdge = ImGui::GetWindowContentRegionMax().x;
                if (FitsOnSameLine(openedW + 12.0f * s)) {
                    ImGui::SameLine();
                    if (ImGui::GetCursorPosX() + openedW < rightEdge) {
                        ImGui::SetCursorPosX(rightEdge - openedW);
                    }
                }
                ImGui::TextColored(kMuted, "%s", openedText.c_str());

                // Row 2: Full path
                ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
                ImGui::TextWrapped("%s", proj.path.c_str());
                ImGui::PopStyleColor();
                if (st.fonts.small) ImGui::PopFont();

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                // Row 3: Per-project settings (with responsive wrapping so action
                // buttons NEVER clip when the Hub window is unmaximized or narrow).
                int rIdx = rendererIndexFromName(proj.renderBackend);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kMuted, "Renderer");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(100.0f * s);
                if (ImGui::Combo("##ProjRenderer", &rIdx, kRenderers, IM_ARRAYSIZE(kRenderers))) {
                    proj.renderBackend    = kRenderers[rIdx];
                    proj.enableRayTracing = (proj.renderBackend == "Vulkan");
                    std::string err;
                    if (st.model.SyncProjectSettingsToDisk(i, err)) {
                        st.saveConfig();
                        st.setStatus("Updated " + proj.name + " renderer to " + proj.renderBackend + ".");
                    } else {
                        st.setStatus(err, true);
                    }
                }

                SameLineOrWrap(156.0f * s, 14.0f * s);
                int sIdx = scriptIndexFromName(proj.scriptBackend);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kMuted, "Scripts");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(96.0f * s);
                if (ImGui::Combo("##ProjScripts", &sIdx, kScripts, IM_ARRAYSIZE(kScripts))) {
                    proj.scriptBackend = kScripts[sIdx];
                    std::string err;
                    if (st.model.SyncProjectSettingsToDisk(i, err)) {
                        st.saveConfig();
                        st.setStatus("Updated " + proj.name + " script backend to " + proj.scriptBackend + ".");
                    } else {
                        st.setStatus(err, true);
                    }
                }

                SameLineOrWrap(220.0f * s, 14.0f * s);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kMuted, "Install");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(160.0f * s);
                const auto* assigned  = st.model.FindInstall(proj.installId);
                const auto* effective = assigned ? assigned : st.model.DefaultInstall();
                const std::string instLabel = assigned
                    ? assigned->version
                    : (effective ? ("Default (" + effective->version + ")") : "(None)");
                if (ImGui::BeginCombo("##ProjInstall", instLabel.c_str())) {
                    if (ImGui::Selectable("Default Install", proj.installId.empty())) {
                        std::string err;
                        if (st.model.SetProjectInstall(i, "", err)) {
                            st.saveConfig();
                            st.setStatus("Switched '" + proj.name + "' to Default Install (C# SDK props refreshed).");
                        } else {
                            st.setStatus(err, true);
                        }
                    }
                    for (const auto& inst : st.model.installs()) {
                        const bool isSel = (proj.installId == inst.id);
                        if (ImGui::Selectable(inst.name.c_str(), isSel)) {
                            std::string err;
                            if (st.model.SetProjectInstall(i, inst.id, err)) {
                                st.saveConfig();
                                st.setStatus("Switched '" + proj.name + "' to " + inst.name +
                                             " (C# SDK props refreshed).");
                            } else {
                                st.setStatus(err, true);
                            }
                        }
                    }
                    ImGui::EndCombo();
                }

                const float openW   = 118.0f * s;
                const float playW   = 64.0f * s;
                const float exportW = 72.0f * s;
                const float folderW = 72.0f * s;
                const float removeW = 76.0f * s;
                const float btnGap  = ImGui::GetStyle().ItemSpacing.x;
                const float buttonsW = openW + playW + exportW + folderW + removeW + btnGap * 4.0f;
                const float cardRight = ImGui::GetWindowContentRegionMax().x;

                if (FitsOnSameLine(buttonsW + 16.0f * s)) {
                    ImGui::SameLine();
                    if (ImGui::GetCursorPosX() + buttonsW < cardRight) {
                        ImGui::SetCursorPosX(cardRight - buttonsW);
                    }
                } else {
                    ImGui::Spacing();
                }

                ImGui::BeginDisabled(proj.missingOnDisk);
                if (AccentButton("Open Editor", st.fonts, ImVec2(openW, 0))) {
                    launchEditorIdx = static_cast<int>(i);
                }
                SameLineOrWrap(playW);
                if (SecondaryButton("Play", ImVec2(playW, 0))) {
                    launchPlayerIdx = static_cast<int>(i);
                }
                SameLineOrWrap(exportW);
                if (SecondaryButton("Export", ImVec2(exportW, 0))) {
                    st.exportProjectIdx = static_cast<int>(i);
                    st.openExportModal  = true;
                }
                SameLineOrWrap(folderW);
                if (SecondaryButton("Folder", ImVec2(folderW, 0))) {
                    hub::RevealInExplorer(fs::path(proj.path));
                }
                ImGui::EndDisabled();

                SameLineOrWrap(removeW);
                if (SecondaryButton("Remove", ImVec2(removeW, 0))) {
                    removeIdx = static_cast<int>(i);
                }

                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                ImGui::PopID();
                ImGui::Spacing();
            }

            if (launchEditorIdx >= 0) {
                std::string err;
                hub::LaunchCommand cmd;
                const std::size_t idx = static_cast<std::size_t>(launchEditorIdx);
                const std::string pName     = st.model.projects()[idx].name;
                const std::string pRenderer = st.model.projects()[idx].renderBackend;
                if (st.model.BuildLaunchCommand(idx, /*launchPlayer=*/false, cmd, err)) {
                    if (hub::LaunchDetachedProcess(cmd, err)) {
                        st.model.MarkProjectOpened(idx);
                        st.saveConfig();
                        st.setStatus("Launched '" + pName + "' in Editor (" + pRenderer + ").");
                    } else {
                        st.setStatus("Failed to launch Editor: " + err, true);
                    }
                } else {
                    st.setStatus(err, true);
                }
            } else if (launchPlayerIdx >= 0) {
                std::string err;
                hub::LaunchCommand cmd;
                const std::size_t idx = static_cast<std::size_t>(launchPlayerIdx);
                const std::string pName = st.model.projects()[idx].name;
                if (st.model.BuildLaunchCommand(idx, /*launchPlayer=*/true, cmd, err)) {
                    if (hub::LaunchDetachedProcess(cmd, err)) {
                        st.model.MarkProjectOpened(idx);
                        st.saveConfig();
                        st.setStatus("Launched '" + pName + "' in Player.");
                    } else {
                        st.setStatus("Failed to launch Player: " + err, true);
                    }
                } else {
                    st.setStatus(err, true);
                }
            } else if (removeIdx >= 0) {
                const std::string name = st.model.projects()[static_cast<std::size_t>(removeIdx)].name;
                st.model.RemoveProject(static_cast<std::size_t>(removeIdx));
                st.saveConfig();
                st.setStatus("Removed '" + name + "' from Hub list (files on disk untouched).");
            }
        }

        ImGui::EndChild();
    }

    void DrawInstallsTab(HubUiState& st) {
        const float s = st.dpiScale;

        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::TextUnformatted("Engine Installs");
        if (st.fonts.heading) ImGui::PopFont();

        const float checkBtnW  = 148.0f * s;
        const float rescanBtnW = 164.0f * s;
        const float addInstW   = 144.0f * s;
        const float gap        = ImGui::GetStyle().ItemSpacing.x;
        const float actionsW   = checkBtnW + rescanBtnW + addInstW + gap * 2.0f;
        const float rightEdge  = ImGui::GetWindowContentRegionMax().x;
        if (FitsOnSameLine(actionsW + 16.0f * s)) {
            ImGui::SameLine();
            if (ImGui::GetCursorPosX() + actionsW < rightEdge) {
                ImGui::SetCursorPosX(rightEdge - actionsW);
            }
        } else {
            ImGui::Spacing();
        }
        ImGui::BeginDisabled(st.workerRunning.load());
        if (SecondaryButton("Check Updates", ImVec2(checkBtnW, 0))) {
            st.startCheckUpdates();
        }
        ImGui::EndDisabled();
        SameLineOrWrap(rescanBtnW);
        if (SecondaryButton("Rescan Local Builds", ImVec2(rescanBtnW, 0))) {
            const int n = st.model.DiscoverLocalInstalls(st.exeDir, st.repoRoot, st.managedInstallsDir);
            st.saveConfig();
            st.setStatus("Discovered " + std::to_string(n) + " engine install(s).");
        }
        SameLineOrWrap(addInstW);
        if (AccentButton("+ Add Install...", st.fonts, ImVec2(addInstW, 0))) {
            st.openAddInstallModal = true;
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("InstallsScroll", ImVec2(0, 0), ImGuiChildFlags_None);
        ImGui::PopStyleColor();

        if (st.model.installs().empty()) {
            ImGui::TextColored(kMuted,
                "No Cat Splat Engine builds found yet. Download a release below or click '+ Add Install...'.");
        } else {
            std::string removeId;
            std::string uninstallId;
            std::string defaultId;

            for (std::size_t i = 0; i < st.model.installs().size(); ++i) {
                const auto& inst = st.model.installs()[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f * s, 16.0f * s));
                ImGui::BeginChild("InstallCard", ImVec2(0, 0),
                                  ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                                  ImGuiWindowFlags_NoScrollbar);

                if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
                ImGui::TextUnformatted(inst.name.c_str());
                if (st.fonts.bold) ImGui::PopFont();

                if (inst.isDefault) {
                    ImGui::SameLine();
                    DrawPill("DEFAULT", kAccent, st.fonts, s);
                }
                ImGui::SameLine();
                if (inst.managedByHub) {
                    DrawPill("Hub-Managed", kPurple, st.fonts, s);
                } else {
                    DrawPill(inst.autoDetected ? "Auto-detected" : "Custom", kMuted, st.fonts, s);
                }
                if (!inst.version.empty()) {
                    ImGui::SameLine();
                    DrawPill(("v" + inst.version).c_str(), kBlue, st.fonts, s);
                }

                if (st.fonts.small) ImGui::PushFont(st.fonts.small);
                ImGui::TextColored(kMuted, "%s", inst.binDir.c_str());
                if (st.fonts.small) ImGui::PopFont();

                ImGui::Spacing();
                DrawPill(inst.hasVulkan ? "Vulkan RT + Slang" : "OpenGL Only",
                         inst.hasVulkan ? kGreen : kMuted, st.fonts, s);
                ImGui::SameLine();
                DrawPill(inst.hasCSharp ? "C# CoreCLR" : "No C# SDK",
                         inst.hasCSharp ? kBlue : kMuted, st.fonts, s);
                ImGui::SameLine();
                DrawPill(!inst.playerExe.empty() ? "Player Built" : "No Player",
                         !inst.playerExe.empty() ? kGreen : kMuted, st.fonts, s);

                const float cardRight = ImGui::GetWindowContentRegionMax().x;
                const float defBtnW   = 110.0f * s;
                const float openBtnW  = 128.0f * s;
                const float fldBtnW   = 76.0f * s;
                const float remBtnW   = 90.0f * s;
                const float iGap      = ImGui::GetStyle().ItemSpacing.x;
                const float btnsW     = defBtnW + openBtnW + fldBtnW + remBtnW + iGap * 3.0f;

                if (FitsOnSameLine(btnsW + 16.0f * s)) {
                    ImGui::SameLine();
                    if (ImGui::GetCursorPosX() + btnsW < cardRight) {
                        ImGui::SetCursorPosX(cardRight - btnsW);
                    }
                } else {
                    ImGui::Spacing();
                }

                if (!inst.isDefault) {
                    if (SecondaryButton("Set Default", ImVec2(defBtnW, 0))) {
                        defaultId = inst.id;
                    }
                } else {
                    ImGui::BeginDisabled(true);
                    SecondaryButton("Default", ImVec2(defBtnW, 0));
                    ImGui::EndDisabled();
                }
                SameLineOrWrap(openBtnW);
                if (AccentButton("Open Blank", st.fonts, ImVec2(openBtnW, 0))) {
                    st.launchDemoWorkspace(inst, inst.hasVulkan ? "--vulkan" : "--opengl");
                }
                SameLineOrWrap(fldBtnW);
                if (SecondaryButton("Folder", ImVec2(fldBtnW, 0))) {
                    hub::RevealInExplorer(fs::path(inst.binDir));
                }
                SameLineOrWrap(remBtnW);
                if (inst.managedByHub) {
                    if (SecondaryButton("Uninstall", ImVec2(remBtnW, 0))) {
                        uninstallId = inst.id;
                    }
                } else {
                    if (SecondaryButton("Remove", ImVec2(remBtnW, 0))) {
                        removeId = inst.id;
                    }
                }

                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                ImGui::PopID();
                ImGui::Spacing();
            }

            if (!defaultId.empty()) {
                st.model.SetDefaultInstall(defaultId);
                st.saveConfig();
                st.setStatus("Updated default engine install.");
            }
            if (!removeId.empty()) {
                st.model.RemoveInstall(removeId);
                st.saveConfig();
                st.setStatus("Removed engine install from Hub list.");
            }
            if (!uninstallId.empty()) {
                std::string uErr;
                if (hub::UninstallManagedInstall(st.model, uninstallId, uErr)) {
                    st.saveConfig();
                    st.setStatus("Uninstalled Hub-managed Engine version.");
                } else {
                    st.setStatus(uErr, true);
                }
            }
        }

        // ---- Available Official & Custom Engine Releases (EV2.20) ----
        ImGui::Spacing();
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f * s, 16.0f * s));
        ImGui::BeginChild("ReleasesCard", ImVec2(0, 0),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                          ImGuiWindowFlags_NoScrollbar);

        if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
        ImGui::TextUnformatted("Official Releases & Updates");
        if (st.fonts.bold) ImGui::PopFont();
        ImGui::SameLine();
        DrawPill(hub::CurrentPlatformId(), kBlue, st.fonts, s);

        ImGui::Spacing();
        if (st.fonts.small) ImGui::PushFont(st.fonts.small);
        ImGui::TextColored(kMuted, "Update Source (leave blank for GitHub Releases, or enter a manifest URL / local release folder):");
        if (st.fonts.small) ImGui::PopFont();

        const float browseW = 112.0f * s;
        const float checkW  = 148.0f * s;
        const float relAvailW = ImGui::GetContentRegionAvail().x;
        if (relAvailW >= browseW + checkW + 220.0f * s) {
            ImGui::SetNextItemWidth(relAvailW - browseW - checkW - 20.0f * s);
            ImGui::InputTextWithHint("##UpdateSource",
                                     hub::DefaultGitHubReleasesApiUrl(),
                                     st.updateSourceBuf, sizeof(st.updateSourceBuf));
            ImGui::SameLine();
        } else {
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##UpdateSource",
                                     hub::DefaultGitHubReleasesApiUrl(),
                                     st.updateSourceBuf, sizeof(st.updateSourceBuf));
        }
        if (SecondaryButton("Local Folder...", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Local Release Folder (with release_manifest.json)", picked)) {
                std::snprintf(st.updateSourceBuf, sizeof(st.updateSourceBuf), "%s", picked.string().c_str());
                st.startCheckUpdates();
            }
        }
        SameLineOrWrap(checkW);
        ImGui::BeginDisabled(st.workerRunning.load());
        if (AccentButton("Check Releases", st.fonts, ImVec2(checkW, 0))) {
            st.startCheckUpdates();
        }
        ImGui::EndDisabled();

        if (ImGui::Checkbox("Include prerelease builds", &st.includePrereleases)) {
            st.model.setIncludePrereleases(st.includePrereleases);
            st.refreshHubUpdateBanner();
            st.saveConfig();
        }

        if (!st.catalogError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kRed, "%s", st.catalogError.c_str());
        } else if (!st.catalogFetched) {
            ImGui::Spacing();
            ImGui::TextColored(kMuted, "Click 'Check Releases' to query GitHub Releases (or a local release folder) for Engine, Hub, and Sample packages.");
        } else if (st.catalog.releases.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kMuted, "No published releases found at this update source yet.");
        } else {
            ImGui::Spacing();
            ImGui::Separator();
            ImGui::Spacing();
            const std::string plat = hub::CurrentPlatformId();
            int shown = 0;
            for (std::size_t ri = 0; ri < st.catalog.releases.size(); ++ri) {
                const auto& rel = st.catalog.releases[ri];
                if (rel.prerelease && !st.includePrereleases) continue;
                const auto* engAsset = hub::FindReleaseAsset(rel, hub::ReleaseAssetKind::Engine, plat);
                if (!engAsset) continue;
                ++shown;

                ImGui::PushID(static_cast<int>(5000 + ri));
                if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
                ImGui::Text("Cat Splat Engine %s", rel.version.c_str());
                if (st.fonts.bold) ImGui::PopFont();
                ImGui::SameLine();
                DrawPill(rel.prerelease ? "Prerelease" : "Stable",
                         rel.prerelease ? kAccent : kGreen, st.fonts, s);

                if (engAsset->sizeBytes > 0) {
                    ImGui::SameLine();
                    char szBuf[48];
                    std::snprintf(szBuf, sizeof(szBuf), "%.1f MB",
                                  static_cast<double>(engAsset->sizeBytes) / (1024.0 * 1024.0));
                    if (st.fonts.small) ImGui::PushFont(st.fonts.small);
                    ImGui::TextColored(kMuted, "%s", szBuf);
                    if (st.fonts.small) ImGui::PopFont();
                }

                const bool alreadyInstalled = st.isVersionInstalled(rel.version);
                const float rowRight = ImGui::GetWindowContentRegionMax().x;
                const float btnW = 162.0f * s;
                if (FitsOnSameLine(btnW + 12.0f * s)) {
                    ImGui::SameLine();
                    if (ImGui::GetCursorPosX() + btnW < rowRight) {
                        ImGui::SetCursorPosX(rowRight - btnW);
                    }
                }
                if (alreadyInstalled) {
                    DrawPill("Installed", kGreen, st.fonts, s);
                } else {
                    ImGui::BeginDisabled(st.workerRunning.load());
                    if (AccentButton("Download & Install", st.fonts, ImVec2(btnW, 0))) {
                        st.startDownloadAndInstallEngine(rel.version, *engAsset);
                    }
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
                ImGui::Spacing();
            }
            if (shown == 0) {
                ImGui::TextColored(kMuted, "No Engine release archives matching platform '%s' (toggle prereleases if looking for test builds).", plat.c_str());
            }
        }

        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        ImGui::EndChild();
    }

} // namespace

int main() {
    if (!glfwInit()) {
        std::cerr << "Cat Splat Hub: glfwInit() failed\n";
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    GLFWwindow* window = glfwCreateWindow(1280, 780, "Cat Splat Hub", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        std::cerr << "Cat Splat Hub: glfwCreateWindow() failed\n";
        return 1;
    }
    glfwSetWindowSizeLimits(window, 880, 580, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1);

    if (!gladLoadGLLoader(reinterpret_cast<GLADloadproc>(glfwGetProcAddress))) {
        glfwDestroyWindow(window);
        glfwTerminate();
        std::cerr << "Cat Splat Hub: gladLoadGLLoader() failed\n";
        return 1;
    }

    float xscale = 1.0f, yscale = 1.0f;
    glfwGetWindowContentScale(window, &xscale, &yscale);
    const float dpiScale = std::clamp(std::max(xscale, yscale), 1.0f, 2.5f);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    ImGui::StyleColorsDark();
    ApplyHubTheme(ImGui::GetStyle(), dpiScale);

    HubUiState st;
    st.dpiScale           = dpiScale;
    st.exeDir             = hub::CurrentExecutableDirectory();
    st.exePath            = hub::CurrentExecutablePath();
    st.configPath         = hub::HubModel::DefaultConfigPath();
    st.managedInstallsDir = hub::DefaultManagedInstallsDirectory();
    st.sampleCacheDir     = hub::DefaultSampleCacheDirectory();
#ifdef CSE_BUILD_SOURCE_DIR
    st.repoRoot           = fs::path(CSE_BUILD_SOURCE_DIR);
#endif
    st.fonts     = LoadHubFonts(io, st.exeDir, dpiScale);
    st.dotnetSdk = hub::DetectDotnetSdk();
    st.refreshCachedSamples();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    const bool loadedOk = st.model.Load(st.configPath);
    if (!st.model.updateSourceUrl().empty()) {
        std::snprintf(st.updateSourceBuf, sizeof(st.updateSourceBuf), "%s",
                      st.model.updateSourceUrl().c_str());
    }
    st.includePrereleases = st.model.includePrereleases();
    const int found = st.model.DiscoverLocalInstalls(st.exeDir, st.repoRoot, st.managedInstallsDir);
    if (loadedOk && st.model.safeToSave()) {
        st.saveConfig();
        st.setStatus("Ready  -  " + std::to_string(found) + " engine install(s) detected, " +
                     std::to_string(st.model.projects().size()) + " project(s) registered.");
    } else {
        st.setStatus("Warning: could not parse hub.json (" + st.model.lastLoadError() +
                     ") — file preserved on disk (read-only until fixed).", true);
    }

    while (!glfwWindowShouldClose(window)) {
        glfwWaitEventsTimeout(0.05);
        st.pollAsyncTasks();
        if (st.requestExitForUpdate) {
            glfwSetWindowShouldClose(window, GLFW_TRUE);
            continue;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        const ImGuiViewport* vp = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(vp->WorkPos);
        ImGui::SetNextWindowSize(vp->WorkSize);

        constexpr ImGuiWindowFlags kRootFlags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoBringToFrontOnFocus;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::Begin("##HubRoot", nullptr, kRootFlags);
        ImGui::PopStyleVar(2);

        const float s          = st.dpiScale;
        const float statusBarH = 38.0f * s;
        const float bodyH      = std::max(100.0f, vp->WorkSize.y - statusBarH);
        const float sidebarW   = (vp->WorkSize.x < 1060.0f * s) ? (224.0f * s) : (256.0f * s);
        const float mainPadX   = (vp->WorkSize.x < 1060.0f * s) ? (18.0f * s) : (28.0f * s);

        // ---- Left Navigation Rail (scrollable if resized very short — never clips!) ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kSidebar);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * s, 20.0f * s));
        ImGui::BeginChild("Sidebar", ImVec2(sidebarW, bodyH),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding);

        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::TextColored(kAccent, "CAT SPLAT");
        if (st.fonts.heading) ImGui::PopFont();
        if (st.fonts.small) ImGui::PushFont(st.fonts.small);
#ifdef CSE_ENGINE_VERSION
        ImGui::TextColored(kMuted, "Engine Hub  v%s", CSE_ENGINE_VERSION);
#else
        ImGui::TextColored(kMuted, "Engine Hub  v2.0");
#endif
        if (st.fonts.small) ImGui::PopFont();

        ImGui::Spacing();
        if (st.dotnetSdk.hasNet10) {
            const std::string lbl = ".NET " + st.dotnetSdk.highestVersion + " Ready";
            DrawPill(lbl.c_str(), kGreen, st.fonts, s);
        } else {
            DrawPill(".NET 10 SDK Missing", kAccent, st.fonts, s);
            ImGui::SameLine();
            if (SecondaryButton("Get", ImVec2(48.0f * s, 0))) {
                hub::OpenUrlInBrowser("https://dotnet.microsoft.com/download/dotnet/10.0");
            }
        }

        ImGui::Dummy(ImVec2(0, 12.0f * s));

        if (AccentButton("+ New Project", st.fonts, ImVec2(-1, 38.0f * s))) {
            st.openNewProjectModal = true;
        }
        ImGui::Spacing();
        if (SecondaryButton("Add Existing...", ImVec2(-1, 34.0f * s))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Existing Cat Splat Project Folder", picked)) {
                std::string err;
                if (st.model.AddExistingProject(picked, err)) {
                    st.saveConfig();
                    st.setStatus("Added project: " + picked.string());
                } else {
                    st.setStatus(err, true);
                }
            } else {
                st.openAddProjectModal = true;
            }
        }

        ImGui::Dummy(ImVec2(0, 10.0f * s));
        ImGui::Separator();
        ImGui::Dummy(ImVec2(0, 10.0f * s));

        auto navButton = [&](const char* label, HubTab tab, std::size_t count) {
            const bool active = (st.activeTab == tab);
            char full[64];
            std::snprintf(full, sizeof(full), "  %s  (%zu)", label, count);
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  active ? mixColor(kCard, kAccent, 0.20f) : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mixColor(kCard, kAccent, 0.16f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive,  mixColor(kCard, kAccent, 0.28f));
            ImGui::PushStyleColor(ImGuiCol_Border,        active ? mixColor(kBorder, kAccent, 0.40f) : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_Text,          active ? kAccent : kText);
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
            if (st.fonts.bold && active) ImGui::PushFont(st.fonts.bold);

            const ImVec2 btnPos = ImGui::GetCursorScreenPos();
            const float btnH = 40.0f * s;
            if (ImGui::Button(full, ImVec2(-1, btnH))) {
                st.activeTab = tab;
            }
            if (active) {
                ImGui::GetWindowDrawList()->AddRectFilled(
                    ImVec2(btnPos.x, btnPos.y + 4.0f * s),
                    ImVec2(btnPos.x + 3.5f * s, btnPos.y + btnH - 4.0f * s),
                    toU32(kAccent), 2.0f * s);
            }

            if (st.fonts.bold && active) ImGui::PopFont();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(5);
        };

        navButton("Projects", HubTab::Projects, st.model.projects().size());
        ImGui::Spacing();
        navButton("Installs", HubTab::Installs, st.model.installs().size());

        // Bottom quick-launch default workspace (sized accurately with bottom padding)
        const float bottomBlockH = 204.0f * s;
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 18.0f * s, bodyH - bottomBlockH));
        ImGui::Separator();
        ImGui::Spacing();
        if (st.fonts.small) ImGui::PushFont(st.fonts.small);
        ImGui::TextColored(kMuted, "DEFAULT WORKSPACE");
        if (st.fonts.small) ImGui::PopFont();
        ImGui::Spacing();
        if (const auto* def = st.model.DefaultInstall()) {
            if (AccentButton("Vulkan RT Showcase", st.fonts, ImVec2(-1, 34.0f * s))) {
                st.launchDemoWorkspace(*def, "--vulkan", "Exported/vulkan_showcase.json");
            }
            ImGui::Spacing();
            if (SecondaryButton("Blank Scene (Vulkan)", ImVec2(-1, 32.0f * s))) {
                st.launchDemoWorkspace(*def, "--vulkan");
            }
            ImGui::Spacing();
            if (SecondaryButton("Blank Scene (OpenGL)", ImVec2(-1, 32.0f * s))) {
                st.launchDemoWorkspace(*def, "--opengl");
            }
        } else {
            ImGui::TextColored(kRed, "No install found");
        }

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        // ---- Main Content Area (ALWAYS uses WindowPadding so headers never clip!) ----
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kBg);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(mainPadX, 22.0f * s));
        ImGui::BeginChild("MainContent", ImVec2(0, bodyH),
                          ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);

        // Hub self-update notification banner (EV2.20)
        if (st.hasHubUpdate) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, mixColor(kCard, kAccent, 0.14f));
            ImGui::PushStyleColor(ImGuiCol_Border, kAccent);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f * s, 10.0f * s));
            ImGui::BeginChild("HubUpdateBanner", ImVec2(0, 0),
                              ImGuiChildFlags_Border | ImGuiChildFlags_AutoResizeY,
                              ImGuiWindowFlags_NoScrollbar);
            ImGui::AlignTextToFramePadding();
            if (st.fonts.bold) ImGui::PushFont(st.fonts.bold);
            ImGui::TextColored(kAccent, "Cat Splat Hub v%s is available", st.hubUpdateVersion.c_str());
            if (st.fonts.bold) ImGui::PopFont();
            ImGui::SameLine();
            ImGui::TextColored(kMuted, "(current v%s)", HubUiState::currentHubVersionString().c_str());
            const float updBtnW = 188.0f * s;
            const float bannerRight = ImGui::GetWindowContentRegionMax().x;
            if (FitsOnSameLine(updBtnW + 12.0f * s)) {
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + updBtnW < bannerRight) {
                    ImGui::SetCursorPosX(bannerRight - updBtnW);
                }
            }
            ImGui::BeginDisabled(st.workerRunning.load());
            if (AccentButton("Update Hub & Restart", st.fonts, ImVec2(updBtnW, 0))) {
                st.startSelfUpdateHub(st.hubUpdateVersion, st.hubUpdateAsset);
            }
            ImGui::EndDisabled();
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::Spacing();
        }

        // Active download / verification / extraction progress bar
        if (st.workerRunning.load()) {
            std::string stageCopy;
            float fracCopy = -1.0f;
            {
                std::lock_guard<std::mutex> lk(st.workerMutex);
                stageCopy = st.workerStage;
                fracCopy  = st.workerProgress;
            }
            const float barVal = (fracCopy >= 0.0f)
                ? fracCopy
                : static_cast<float>(0.5 + 0.5 * std::sin(ImGui::GetTime() * 3.0));
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, kAccent);
            ImGui::ProgressBar(barVal, ImVec2(-1.0f, 22.0f * s), stageCopy.c_str());
            ImGui::PopStyleColor();
            ImGui::Spacing();
        }

        if (st.activeTab == HubTab::Projects) {
            DrawProjectsTab(st);
        } else {
            DrawInstallsTab(st);
        }

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        // ---- Status Bar ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kSidebar);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * s, 0.0f));
        ImGui::BeginChild("StatusBar", ImVec2(0, statusBarH),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);
        {
            if (st.fonts.small) ImGui::PushFont(st.fonts.small);
            const float textH = ImGui::GetTextLineHeight();
            ImGui::SetCursorPosY(std::max(0.0f, (statusBarH - textH) * 0.5f));
            const ImVec2 dotPos = ImGui::GetCursorScreenPos();
            const float r = 4.0f * s;
            ImGui::GetWindowDrawList()->AddCircleFilled(
                ImVec2(dotPos.x + r, dotPos.y + textH * 0.5f),
                r, toU32(st.statusIsError ? kRed : kGreen));
            ImGui::Dummy(ImVec2(r * 2.0f + 8.0f * s, textH));
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::TextColored(st.statusIsError ? kRed : kMuted, "%s", st.statusMessage.c_str());
            if (st.fonts.small) ImGui::PopFont();
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        DrawNewProjectModal(st);
        DrawImportSampleModal(st);
        DrawAddExistingProjectModal(st);
        DrawAddCustomInstallModal(st);
        DrawExportProjectModal(st);

        ImGui::End();

        ImGui::Render();
        int fbw = 0, fbh = 0;
        glfwGetFramebufferSize(window, &fbw, &fbh);
        glViewport(0, 0, fbw, fbh);
        glClearColor(kBg.x, kBg.y, kBg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        glfwSwapBuffers(window);
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return 0;
}
