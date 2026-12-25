#include "HubModel.h"
#include "CSharpIdeTemplates.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <sstream>

namespace hub {

    namespace fs = std::filesystem;

    namespace {
#ifdef _WIN32
        constexpr const char* kEditorExeName       = "Editor.exe";
        constexpr const char* kPlayerExeName       = "Player.exe";
        constexpr const char* kPlayerDebugExeName  = "PlayerDebug.exe";
        constexpr const char* kSlangLibName        = "slang.dll";
        constexpr const char* kNethostLibName      = "nethost.dll";
#else
        constexpr const char* kEditorExeName       = "Editor";
        constexpr const char* kPlayerExeName       = "Player";
        constexpr const char* kPlayerDebugExeName  = "PlayerDebug";
        constexpr const char* kSlangLibName        = "libslang.so";
        constexpr const char* kNethostLibName      = "libnethost.so";
#endif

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

        std::string sanitizeSlug(const std::string& raw) {
            std::string out;
            out.reserve(raw.size());
            for (unsigned char c : raw) {
                if (std::isalnum(c)) {
                    out.push_back(static_cast<char>(std::tolower(c)));
                } else if (c == '-' || c == '_' || c == ' ') {
                    if (!out.empty() && out.back() != '-') out.push_back('-');
                }
            }
            while (!out.empty() && out.back() == '-') out.pop_back();
            return out.empty() ? "install" : out;
        }

        bool isValidProjectName(const std::string& name) {
            if (name.empty() || name == "." || name == "..") return false;
            for (unsigned char c : name) {
                if (c < 32 || c == '/' || c == '\\' || c == ':' || c == '*' ||
                    c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
                    return false;
                }
            }
            return true;
        }

        void copyDirectoryIfPresent(const fs::path& src, const fs::path& dst) {
            std::error_code ec;
            if (!fs::is_directory(src, ec)) return;
            fs::create_directories(dst, ec);
            fs::copy(src, dst,
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing,
                     ec);
        }

        void copyFileIfPresent(const fs::path& src, const fs::path& dst) {
            std::error_code ec;
            if (!fs::is_regular_file(src, ec)) return;
            fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        }

        bool readProjectJsonPreferences(const fs::path& projectDir,
                                        std::string& renderBackend,
                                        std::string& scriptBackend,
                                        bool& enableRayTracing) {
            const fs::path jsonPath = projectDir / "Exported" / "project.json";
            std::ifstream in(jsonPath);
            if (!in.is_open()) return false;
            try {
                const nlohmann::json root = nlohmann::json::parse(in);
                if (root.contains("renderBackend") && root["renderBackend"].is_string()) {
                    renderBackend = root["renderBackend"].get<std::string>();
                }
                if (root.contains("scriptBackend") && root["scriptBackend"].is_string()) {
                    const std::string sb = root["scriptBackend"].get<std::string>();
                    if (!sb.empty()) scriptBackend = sb;
                }
                if (root.contains("enableRayTracing") && root["enableRayTracing"].is_boolean()) {
                    enableRayTracing = root["enableRayTracing"].get<bool>();
                }
                return true;
            } catch (...) {
                return false;
            }
        }

        nlohmann::json buildTemplateSceneJson(ProjectTemplate tmpl, bool hasBackpackModel) {
            nlohmann::json root;
            root["version"] = 1;

            nlohmann::json entities = nlohmann::json::array();

            if (tmpl == ProjectTemplate::Vulkan3DPBR) {
                entities.push_back({
                    {"name", "Ground"},
                    {"model", "Exported/Model/plane.obj"},
                    {"noShadow", true},
                    {"transform", {
                        {"position", {0.0, -1.0, 0.0}},
                        {"rotation", {0.0, 0.0, 0.0}},
                        {"scale",    {100.0, 1.0, 100.0}}
                    }}
                });
                if (hasBackpackModel) {
                    entities.push_back({
                        {"name", "Hero"},
                        {"model", "Exported/Model/backpack.obj"},
                        {"transform", {
                            {"position", {0.0, 0.6, 0.0}},
                            {"rotation", {0.0, 15.0, 0.0}},
                            {"scale",    {1.0, 1.0, 1.0}}
                        }}
                    });
                }
                entities.push_back({
                    {"name", "Main Camera"},
                    {"transform", {
                        {"position", {0.0, 2.5, 7.5}},
                        {"rotation", {-12.0, 0.0, 0.0}},
                        {"scale",    {1.0, 1.0, 1.0}}
                    }},
                    {"camera", {
                        {"fovDeg", 55.0},
                        {"nearClip", 0.1},
                        {"farClip", 1000.0},
                        {"priority", 0},
                        {"enabled", true}
                    }}
                });
            } else if (tmpl == ProjectTemplate::Fighting2D) {
                entities.push_back({
                    {"name", "Stage Floor"},
                    {"model", "Exported/Model/plane.obj"},
                    {"noShadow", true},
                    {"transform", {
                        {"position", {0.0, 0.0, 0.0}},
                        {"rotation", {0.0, 0.0, 0.0}},
                        {"scale",    {40.0, 1.0, 12.0}}
                    }}
                });
                entities.push_back({
                    {"name", "Fighter_P1"},
                    {"transform", {
                        {"position", {-3.0, 1.0, 0.0}},
                        {"rotation", {0.0, 90.0, 0.0}},
                        {"scale",    {1.0, 1.0, 1.0}}
                    }}
                });
                entities.push_back({
                    {"name", "Fighter_P2"},
                    {"transform", {
                        {"position", {3.0, 1.0, 0.0}},
                        {"rotation", {0.0, -90.0, 0.0}},
                        {"scale",    {1.0, 1.0, 1.0}}
                    }}
                });
                entities.push_back({
                    {"name", "Stage Camera"},
                    {"transform", {
                        {"position", {0.0, 2.5, 11.0}},
                        {"rotation", {-6.0, 0.0, 0.0}},
                        {"scale",    {1.0, 1.0, 1.0}}
                    }},
                    {"camera", {
                        {"fovDeg", 42.0},
                        {"nearClip", 0.1},
                        {"farClip", 500.0},
                        {"priority", 0},
                        {"enabled", true}
                    }}
                });
            } else {
                entities.push_back({
                    {"name", "Ground"},
                    {"model", "Exported/Model/plane.obj"},
                    {"noShadow", true},
                    {"transform", {
                        {"position", {0.0, 0.0, 0.0}},
                        {"rotation", {0.0, 0.0, 0.0}},
                        {"scale",    {30.0, 1.0, 30.0}}
                    }}
                });
                entities.push_back({
                    {"name", "Main Camera"},
                    {"transform", {
                        {"position", {0.0, 3.0, 10.0}},
                        {"rotation", {-10.0, 0.0, 0.0}},
                        {"scale",    {1.0, 1.0, 1.0}}
                    }},
                    {"camera", {
                        {"fovDeg", 60.0},
                        {"nearClip", 0.1},
                        {"farClip", 1000.0},
                        {"priority", 0},
                        {"enabled", true}
                    }}
                });
            }

            root["entities"] = std::move(entities);
            root["settings"] = {
                {"ao", 1.0},
                {"aoMapEnabled", true},
                {"iblEnabled", true},
                {"iblIntensity", 1.0},
                {"instancingEnabled", true},
                {"lightColor", {1.0, 1.0, 1.0}},
                {"lightDir", {0.282, -0.941, 0.188}},
                {"lightIntensity", 3.0},
                {"lodDistanceScale", 1.0},
                {"lodEnabled", true},
                {"metallic", 0.0},
                {"metallicMapEnabled", true},
                {"normalMapEnabled", true},
                {"pbrEnabled", true},
                {"roughness", 0.5},
                {"roughnessMapEnabled", true}
            };
            return root;
        }
    } // namespace

    const char* TemplateId(ProjectTemplate tmpl) {
        switch (tmpl) {
        case ProjectTemplate::Vulkan3DPBR: return "vulkan-3d-pbr";
        case ProjectTemplate::Fighting2D:  return "fighting-2d";
        case ProjectTemplate::Blank:       return "blank";
        }
        return "blank";
    }

    const char* TemplateDisplayName(ProjectTemplate tmpl) {
        switch (tmpl) {
        case ProjectTemplate::Vulkan3DPBR: return "3D Vulkan PBR + Ray Tracing";
        case ProjectTemplate::Fighting2D:  return "2D / Fighting Game";
        case ProjectTemplate::Blank:       return "Blank Project";
        }
        return "Blank Project";
    }

    const char* TemplateDescription(ProjectTemplate tmpl) {
        switch (tmpl) {
        case ProjectTemplate::Vulkan3DPBR:
            return "Native Vulkan 1.3 swapchain with hardware ray tracing, bindless PBR textures, IBL sky, and C# scripting.";
        case ProjectTemplate::Fighting2D:
            return "Side-view stage camera, grounded P1/P2 fighter anchors, and low-latency C# gameplay setup.";
        case ProjectTemplate::Blank:
            return "Minimal empty world with a Ground plane and Main Camera ready for your own assets.";
        }
        return "";
    }

    const char* TemplateDefaultRenderer(ProjectTemplate tmpl) {
        switch (tmpl) {
        case ProjectTemplate::Vulkan3DPBR: return "Vulkan";
        case ProjectTemplate::Fighting2D:  return "OpenGL";
        case ProjectTemplate::Blank:       return "Vulkan";
        }
        return "Vulkan";
    }

    const char* TemplateDefaultScripts(ProjectTemplate tmpl) {
        switch (tmpl) {
        case ProjectTemplate::Vulkan3DPBR: return "CSharp";
        case ProjectTemplate::Fighting2D:  return "CSharp";
        case ProjectTemplate::Blank:       return "CSharp";
        }
        return "CSharp";
    }

    fs::path HubModel::DefaultConfigPath() {
#ifdef _WIN32
        if (const char* appData = std::getenv("APPDATA"); appData && *appData) {
            return fs::path(appData) / "CatSplatHub" / "hub.json";
        }
        if (const char* userProfile = std::getenv("USERPROFILE"); userProfile && *userProfile) {
            return fs::path(userProfile) / ".CatSplatHub" / "hub.json";
        }
#else
        if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) {
            return fs::path(xdg) / "CatSplatHub" / "hub.json";
        }
        if (const char* home = std::getenv("HOME"); home && *home) {
            return fs::path(home) / ".config" / "CatSplatHub" / "hub.json";
        }
#endif
        return fs::current_path() / "hub.json";
    }

    fs::path HubModel::DefaultProjectsDirectory() {
#ifdef _WIN32
        if (const char* userProfile = std::getenv("USERPROFILE"); userProfile && *userProfile) {
            return fs::path(userProfile) / "Documents" / "CatSplatProjects";
        }
#else
        if (const char* home = std::getenv("HOME"); home && *home) {
            return fs::path(home) / "CatSplatProjects";
        }
#endif
        return fs::current_path() / "Projects";
    }

    std::string HubModel::CurrentTimestampIso() {
        const auto now = std::chrono::system_clock::now();
        const std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm tmBuf{};
#ifdef _WIN32
        localtime_s(&tmBuf, &tt);
#else
        localtime_r(&tt, &tmBuf);
#endif
        std::ostringstream oss;
        oss << std::put_time(&tmBuf, "%Y-%m-%d %H:%M");
        return oss.str();
    }

    bool HubModel::Load(const fs::path& configPath) {
        std::error_code ec;
        if (!fs::exists(configPath, ec)) {
            lastLoadStatus_ = HubLoadStatus::Missing;
            lastLoadError_.clear();
            return true; // fresh install: empty lists are valid
        }

        std::ifstream in(configPath);
        if (!in.is_open()) {
            lastLoadStatus_ = HubLoadStatus::Malformed;
            lastLoadError_  = "Could not open " + configPath.string();
            return false;
        }

        try {
            const nlohmann::json root = nlohmann::json::parse(in);
            if (!root.is_object()) {
                lastLoadStatus_ = HubLoadStatus::Malformed;
                lastLoadError_  = "hub.json root must be a JSON object";
                return false;
            }
            std::vector<EngineInstall> loadedInstalls;
            std::vector<HubProject>    loadedProjects;

            if (root.contains("installs") && root["installs"].is_array()) {
                for (const auto& j : root["installs"]) {
                    EngineInstall inst;
                    inst.id              = j.value("id", "");
                    inst.name            = j.value("name", "");
                    inst.version         = j.value("version", "2.0");
                    inst.channel         = j.value("channel", "local");
                    inst.binDir          = j.value("binDir", "");
                    inst.editorExe       = j.value("editorExe", "");
                    inst.playerExe       = j.value("playerExe", "");
                    inst.hasVulkan       = j.value("hasVulkan", false);
                    inst.hasCSharp       = j.value("hasCSharp", false);
                    inst.hasStagedAssets = j.value("hasStagedAssets", false);
                    inst.isDefault       = j.value("isDefault", false);
                    inst.autoDetected    = j.value("autoDetected", false);
                    inst.managedByHub    = j.value("managedByHub", false);
                    if (!inst.binDir.empty() && !inst.editorExe.empty()) {
                        if (inst.id.empty()) inst.id = sanitizeSlug(inst.name);
                        loadedInstalls.push_back(std::move(inst));
                    }
                }
            }

            if (root.contains("projects") && root["projects"].is_array()) {
                for (const auto& j : root["projects"]) {
                    HubProject proj;
                    proj.name             = j.value("name", "");
                    proj.path             = j.value("path", "");
                    proj.templateName     = j.value("templateName", "Existing Project");
                    proj.renderBackend    = j.value("renderBackend", "Vulkan");
                    proj.scriptBackend    = j.value("scriptBackend", "CSharp");
                    proj.enableRayTracing = j.value("enableRayTracing", true);
                    proj.installId        = j.value("installId", "");
                    proj.lastOpenedIso    = j.value("lastOpenedIso", "");
                    if (!proj.path.empty()) {
                        if (proj.name.empty()) {
                            proj.name = fs::path(proj.path).filename().string();
                        }
                        loadedProjects.push_back(std::move(proj));
                    }
                }
            }

            installs_ = std::move(loadedInstalls);
            projects_ = std::move(loadedProjects);
            updateSourceUrl_    = root.value("updateSourceUrl", "");
            includePrereleases_ = root.value("includePrereleases", false);
            RefreshProjectStatus();
            ensureDefaultInstall_();
            lastLoadStatus_ = HubLoadStatus::Ok;
            lastLoadError_.clear();
            return true;
        } catch (const std::exception& ex) {
            lastLoadStatus_ = HubLoadStatus::Malformed;
            lastLoadError_  = ex.what();
            return false;
        } catch (...) {
            lastLoadStatus_ = HubLoadStatus::Malformed;
            lastLoadError_  = "Unknown parse error reading hub.json";
            return false;
        }
    }

    bool HubModel::Save(const fs::path& configPath) const {
        if (!safeToSave()) {
            return false;
        }
        std::error_code ec;
        if (configPath.has_parent_path()) {
            fs::create_directories(configPath.parent_path(), ec);
        }

        nlohmann::json root;
        root["version"]            = 1;
        root["updateSourceUrl"]    = updateSourceUrl_;
        root["includePrereleases"] = includePrereleases_;

        nlohmann::json installsArr = nlohmann::json::array();
        for (const auto& inst : installs_) {
            installsArr.push_back({
                {"id",              inst.id},
                {"name",            inst.name},
                {"version",         inst.version},
                {"channel",         inst.channel},
                {"binDir",          inst.binDir},
                {"editorExe",       inst.editorExe},
                {"playerExe",       inst.playerExe},
                {"hasVulkan",       inst.hasVulkan},
                {"hasCSharp",       inst.hasCSharp},
                {"hasStagedAssets", inst.hasStagedAssets},
                {"isDefault",       inst.isDefault},
                {"autoDetected",    inst.autoDetected},
                {"managedByHub",    inst.managedByHub}
            });
        }
        root["installs"] = std::move(installsArr);

        nlohmann::json projectsArr = nlohmann::json::array();
        for (const auto& proj : projects_) {
            projectsArr.push_back({
                {"name",             proj.name},
                {"path",             proj.path},
                {"templateName",     proj.templateName},
                {"renderBackend",    proj.renderBackend},
                {"scriptBackend",    proj.scriptBackend},
                {"enableRayTracing", proj.enableRayTracing},
                {"installId",        proj.installId},
                {"lastOpenedIso",    proj.lastOpenedIso}
            });
        }
        root["projects"] = std::move(projectsArr);

        std::ofstream out(configPath);
        if (!out.is_open()) return false;
        out << root.dump(2) << "\n";
        return out.good();
    }

    EngineInstall HubModel::probeInstallDirectory_(const fs::path& binDir, bool autoDetected) const {
        std::error_code ec;
        const fs::path canon = fs::weakly_canonical(binDir, ec);
        const fs::path dir = ec ? binDir : canon;

        EngineInstall inst;
        const fs::path editorPath = dir / kEditorExeName;
        if (!fs::is_regular_file(editorPath, ec)) {
            return inst; // empty editorExe signals "not an install"
        }

        inst.binDir    = dir.string();
        inst.editorExe = editorPath.string();

        const fs::path playerShipping = dir / kPlayerExeName;
        const fs::path playerDebug    = dir / kPlayerDebugExeName;
        if (fs::is_regular_file(playerShipping, ec)) {
            inst.playerExe = playerShipping.string();
        } else if (fs::is_regular_file(playerDebug, ec)) {
            inst.playerExe = playerDebug.string();
        }

        const std::string configLabel = dir.filename().string();
        // Try to include preset name when under out/build/<preset>/build/bin/<Config>
        std::string presetLabel;
        if (dir.has_parent_path() && dir.parent_path().filename() == "bin") {
            const fs::path buildDir = dir.parent_path().parent_path();
            if (buildDir.has_parent_path() && buildDir.filename() == "build") {
                presetLabel = buildDir.parent_path().filename().string();
            }
        }

        inst.name = presetLabel.empty()
            ? ("Cat Splat Engine (" + configLabel + ")")
            : ("Cat Splat Engine (" + presetLabel + " / " + configLabel + ")");
        inst.version = configLabel.empty() ? "2.0-local" : ("2.0-" + configLabel);
        inst.channel = "local";
        inst.id = sanitizeSlug(presetLabel.empty() ? configLabel : (presetLabel + "-" + configLabel));

        // Read optional redistributable engine_manifest.json (ADR-027) for
        // authoritative version, display name, and channel metadata.
        const fs::path manifestPath = dir / "engine_manifest.json";
        if (fs::is_regular_file(manifestPath, ec)) {
            std::ifstream mf(manifestPath);
            if (mf.is_open()) {
                try {
                    const nlohmann::json mj = nlohmann::json::parse(mf);
                    if (mj.is_object()) {
                        const std::string mv = mj.value("version", "");
                        const std::string mn = mj.value("name", "");
                        const std::string mc = mj.value("channel", "");
                        if (!mv.empty()) {
                            inst.version = mv;
                            inst.id = sanitizeSlug("engine-" + mv);
                        }
                        if (!mn.empty()) inst.name = mn;
                        if (!mc.empty()) inst.channel = mc;
                    }
                } catch (...) {
                    // Malformed manifest falls back to directory-derived metadata.
                }
            }
        }

        inst.hasStagedAssets = fs::is_directory(dir / "Exported", ec);
        inst.hasVulkan = fs::is_regular_file(dir / kSlangLibName, ec) ||
                         fs::is_regular_file(dir / "Exported" / "Shaders" / "rt_scene_v2.slang", ec);
        inst.hasCSharp = (fs::is_regular_file(dir / "Scripting" / "CatSplat.SDK.dll", ec) &&
                          fs::is_regular_file(dir / "Scripting" / "CatSplat.Generators.dll", ec)) ||
                         fs::is_regular_file(dir / kNethostLibName, ec) ||
                         fs::is_regular_file(dir / "CatSplat.SDK.dll", ec) ||
                         fs::is_directory(dir / "Exported" / "Scripts", ec);
        inst.autoDetected = autoDetected;
        return inst;
    }

    bool HubModel::upsertInstall_(EngineInstall inst) {
        if (inst.editorExe.empty()) return false;
        const std::string key = normalizePathKey(inst.binDir);
        for (auto& existing : installs_) {
            if (normalizePathKey(existing.binDir) == key) {
                const bool wasDefault = existing.isDefault;
                const bool wasManaged = existing.managedByHub;
                const std::string keepId = existing.id;
                existing = std::move(inst);
                existing.id = keepId;
                existing.isDefault = wasDefault;
                existing.managedByHub = existing.managedByHub || wasManaged;
                return false;
            }
        }

        // Ensure unique ID
        std::string baseId = inst.id.empty() ? "install" : inst.id;
        std::string candidateId = baseId;
        int suffix = 2;
        while (FindInstall(candidateId) != nullptr) {
            candidateId = baseId + "-" + std::to_string(suffix++);
        }
        inst.id = candidateId;
        installs_.push_back(std::move(inst));
        return true;
    }

    void HubModel::ensureDefaultInstall_(const fs::path& preferredBinDir) {
        if (installs_.empty()) return;
        for (const auto& inst : installs_) {
            if (inst.isDefault) return;
        }
        if (!preferredBinDir.empty()) {
            const std::string prefKey = normalizePathKey(preferredBinDir);
            for (auto& inst : installs_) {
                if (normalizePathKey(inst.binDir) == prefKey) {
                    inst.isDefault = true;
                    return;
                }
            }
        }
        // Prefer RelWithDebInfo, then Release, then first entry
        for (const char* pref : {"RelWithDebInfo", "Release"}) {
            for (auto& inst : installs_) {
                if (fs::path(inst.binDir).filename() == pref) {
                    inst.isDefault = true;
                    return;
                }
            }
        }
        installs_.front().isDefault = true;
    }

    int HubModel::DiscoverLocalInstalls(const fs::path& launcherExeDir,
                                        const fs::path& repoRootHint,
                                        const fs::path& managedInstallsRoot) {
        std::error_code ec;
        std::vector<std::pair<fs::path, bool>> candidates; // (path, managedByHub)

        if (!launcherExeDir.empty()) {
            candidates.emplace_back(launcherExeDir, false);
            const fs::path binParent = launcherExeDir.parent_path();
            for (const char* cfg : {"RelWithDebInfo", "Release", "Debug"}) {
                candidates.emplace_back(binParent / cfg, false);
            }
        }

        if (!managedInstallsRoot.empty() && fs::is_directory(managedInstallsRoot, ec)) {
            for (const auto& entry : fs::directory_iterator(managedInstallsRoot, ec)) {
                if (entry.is_directory(ec)) {
                    candidates.emplace_back(entry.path(), true);
                }
            }
        }

        if (!repoRootHint.empty()) {
            const fs::path outBuild = repoRootHint / "out" / "build";
            if (fs::is_directory(outBuild, ec)) {
                for (const auto& entry : fs::directory_iterator(outBuild, ec)) {
                    if (!entry.is_directory(ec)) continue;
                    const fs::path binRoot = entry.path() / "build" / "bin";
                    if (fs::is_directory(binRoot, ec)) {
                        for (const auto& cfgEntry : fs::directory_iterator(binRoot, ec)) {
                            if (cfgEntry.is_directory(ec)) {
                                candidates.emplace_back(cfgEntry.path(), false);
                            }
                        }
                    }
                }
            }
            const fs::path directBin = repoRootHint / "build" / "bin";
            if (fs::is_directory(directBin, ec)) {
                for (const auto& cfgEntry : fs::directory_iterator(directBin, ec)) {
                    if (cfgEntry.is_directory(ec)) {
                        candidates.emplace_back(cfgEntry.path(), false);
                    }
                }
            }
        }

        for (const auto& [dir, isManaged] : candidates) {
            if (!fs::is_directory(dir, ec)) continue;
            EngineInstall inst = probeInstallDirectory_(dir, /*autoDetected=*/!isManaged);
            if (!inst.editorExe.empty()) {
                inst.managedByHub = isManaged;
                upsertInstall_(std::move(inst));
            }
        }

        ensureDefaultInstall_(launcherExeDir);
        return static_cast<int>(installs_.size());
    }

    bool HubModel::AddCustomInstall(const fs::path& dirOrExe, std::string& outError) {
        std::error_code ec;
        if (dirOrExe.empty() || !fs::exists(dirOrExe, ec)) {
            outError = "Selected path does not exist.";
            return false;
        }
        const fs::path dir = fs::is_regular_file(dirOrExe, ec) ? dirOrExe.parent_path() : dirOrExe;
        EngineInstall inst = probeInstallDirectory_(dir, /*autoDetected=*/false);
        if (inst.editorExe.empty()) {
            outError = std::string("Could not find ") + kEditorExeName + " inside '" + dir.string() + "'.";
            return false;
        }
        upsertInstall_(std::move(inst));
        ensureDefaultInstall_();
        return true;
    }

    bool HubModel::AddManagedInstall(const fs::path& binDir,
                                     std::string& outInstallId,
                                     std::string& outError) {
        std::error_code ec;
        if (binDir.empty() || !fs::is_directory(binDir, ec)) {
            outError = "Managed engine install directory does not exist: " + binDir.string();
            return false;
        }
        EngineInstall inst = probeInstallDirectory_(binDir, /*autoDetected=*/false);
        if (inst.editorExe.empty()) {
            outError = std::string("Managed install is missing ") + kEditorExeName +
                       " inside '" + binDir.string() + "'.";
            return false;
        }
        inst.managedByHub = true;
        const std::string key = normalizePathKey(inst.binDir);
        upsertInstall_(std::move(inst));
        ensureDefaultInstall_();
        for (const auto& existing : installs_) {
            if (normalizePathKey(existing.binDir) == key) {
                outInstallId = existing.id;
                return true;
            }
        }
        outError = "Failed registering managed engine install.";
        return false;
    }

    bool HubModel::RemoveInstall(const std::string& id) {
        const auto it = std::find_if(installs_.begin(), installs_.end(),
                                     [&](const EngineInstall& e) { return e.id == id; });
        if (it == installs_.end()) return false;
        const bool wasDefault = it->isDefault;
        installs_.erase(it);
        if (wasDefault) {
            ensureDefaultInstall_();
        }
        return true;
    }

    bool HubModel::SetDefaultInstall(const std::string& id) {
        bool found = false;
        for (const auto& inst : installs_) {
            if (inst.id == id) { found = true; break; }
        }
        if (!found) return false;
        for (auto& inst : installs_) {
            inst.isDefault = (inst.id == id);
        }
        return true;
    }

    const EngineInstall* HubModel::FindInstall(const std::string& id) const {
        if (id.empty()) return nullptr;
        for (const auto& inst : installs_) {
            if (inst.id == id) return &inst;
        }
        return nullptr;
    }

    const EngineInstall* HubModel::DefaultInstall() const {
        for (const auto& inst : installs_) {
            if (inst.isDefault) return &inst;
        }
        return installs_.empty() ? nullptr : &installs_.front();
    }

    bool HubModel::AddExistingProject(const fs::path& projectDir, std::string& outError) {
        std::error_code ec;
        if (projectDir.empty() || !fs::is_directory(projectDir, ec)) {
            outError = "Project folder does not exist.";
            return false;
        }
        const fs::path canon = fs::weakly_canonical(projectDir, ec);
        const fs::path resolved = ec ? projectDir : canon;

        const std::string key = normalizePathKey(resolved);
        for (std::size_t i = 0; i < projects_.size(); ++i) {
            if (normalizePathKey(projects_[i].path) == key) {
                readProjectJsonPreferences(resolved,
                                           projects_[i].renderBackend,
                                           projects_[i].scriptBackend,
                                           projects_[i].enableRayTracing);
                projects_[i].missingOnDisk = false;
                return true;
            }
        }

        HubProject proj;
        proj.name = resolved.filename().string();
        if (proj.name.empty()) proj.name = "CatSplatProject";
        proj.path = resolved.string();
        proj.templateName = fs::is_directory(resolved / "Exported", ec)
            ? "Cat Splat Project"
            : "Imported Folder";
        proj.renderBackend = "Vulkan";
        proj.scriptBackend = "CSharp";
        proj.enableRayTracing = true;
        readProjectJsonPreferences(resolved, proj.renderBackend, proj.scriptBackend, proj.enableRayTracing);
        if (const EngineInstall* def = DefaultInstall()) {
            proj.installId = def->id;
        }
        proj.lastOpenedIso = "Never";
        proj.missingOnDisk = false;

        projects_.insert(projects_.begin(), std::move(proj));
        return true;
    }

    bool HubModel::SetProjectInstall(std::size_t projectIndex,
                                     const std::string& installId,
                                     std::string& outError) {
        if (projectIndex >= projects_.size()) {
            outError = "Invalid project index.";
            return false;
        }
        const EngineInstall* target = installId.empty() ? DefaultInstall() : FindInstall(installId);
        if (!installId.empty() && !target) {
            outError = "Unknown engine install id: " + installId;
            return false;
        }
        HubProject& proj = projects_[projectIndex];
        proj.installId = installId;

        // Refresh CatSplat.SDK.props / IDE workspace files whenever the project
        // uses C# scripting so Roslyn LSP & dotnet build immediately bind to the
        // newly selected Engine Install's Scripting/ SDK (EV2.20).
        std::error_code ec;
        const fs::path projDir(proj.path);
        const bool isCSharpProject =
            proj.scriptBackend == "CSharp" ||
            fs::is_regular_file(projDir / "GameScripts.csproj", ec) ||
            fs::is_directory(projDir / "Exported" / "Scripts", ec);

        if (target && isCSharpProject && fs::is_directory(projDir, ec)) {
            namespace cside = MyCoreEngine::detail::csharp_ide;
            cside::SdkPaths sdk;
            fs::path cur(target->binDir);
            for (int depth = 0; depth < 7 && !cur.empty(); ++depth) {
                cside::ProbeSdkRoot(cur, sdk);
                if (sdk.hasBinaryRefs()) break;
                const fs::path parent = cur.parent_path();
                if (parent == cur) break;
                cur = parent;
            }
            if (sdk.isValid()) {
                std::string ideErr;
                if (!cside::WriteIdeWorkspaceFiles(
                        projDir, proj.name, sdk, /*forceRewriteCsproj=*/false, ideErr)) {
                    outError = "Switched install, but failed updating C# IDE files: " + ideErr;
                    return false;
                }
            }
        }
        return true;
    }

    bool HubModel::RemoveProject(std::size_t index) {
        if (index >= projects_.size()) return false;
        projects_.erase(projects_.begin() + static_cast<std::ptrdiff_t>(index));
        return true;
    }

    bool HubModel::CreateProjectFromTemplate(const fs::path& parentDir,
                                             const std::string& projectName,
                                             ProjectTemplate tmpl,
                                             const std::string& renderBackend,
                                             const std::string& scriptBackend,
                                             const std::string& installId,
                                             std::string& outError) {
        if (!isValidProjectName(projectName)) {
            outError = "Invalid project name. Avoid slashes and special filesystem characters.";
            return false;
        }
        if (parentDir.empty()) {
            outError = "Please select a parent directory for the new project.";
            return false;
        }

        const EngineInstall* inst = FindInstall(installId);
        if (!inst) inst = DefaultInstall();

        std::error_code ec;
        const fs::path projDir = parentDir / projectName;
        if (fs::exists(projDir, ec) && !fs::is_empty(projDir, ec)) {
            outError = "Target folder already exists and is not empty: " + projDir.string();
            return false;
        }

        const fs::path exportedDir = projDir / "Exported";
        fs::create_directories(exportedDir / "Shaders", ec);
        fs::create_directories(exportedDir / "Fonts", ec);
        fs::create_directories(exportedDir / "Icon", ec);
        fs::create_directories(exportedDir / "Layouts", ec);
        fs::create_directories(exportedDir / "Env", ec);
        fs::create_directories(exportedDir / "Model", ec);
        fs::create_directories(exportedDir / "Materials", ec);
        fs::create_directories(exportedDir / "Scripts", ec);
        if (ec) {
            outError = "Failed to create project directories: " + ec.message();
            return false;
        }

        // Stage runtime engine assets from the chosen install's Exported/ so
        // the newly created project boots immediately with zero missing files.
        bool hasBackpackModel = false;
        bool hasPlatformerDemo = false;
        if (inst && !inst->binDir.empty()) {
            const fs::path srcExported = fs::path(inst->binDir) / "Exported";
            if (fs::is_directory(srcExported, ec)) {
                copyDirectoryIfPresent(srcExported / "Shaders", exportedDir / "Shaders");
                copyDirectoryIfPresent(srcExported / "Fonts",   exportedDir / "Fonts");
                copyDirectoryIfPresent(srcExported / "Icon",    exportedDir / "Icon");
                copyDirectoryIfPresent(srcExported / "Layouts", exportedDir / "Layouts");
                copyDirectoryIfPresent(srcExported / "Env",     exportedDir / "Env");
                copyDirectoryIfPresent(srcExported / "UI",      exportedDir / "UI");

                copyFileIfPresent(srcExported / "Model" / "plane.obj", exportedDir / "Model" / "plane.obj");
                copyFileIfPresent(srcExported / "Model" / "plane.mtl", exportedDir / "Model" / "plane.mtl");
                copyFileIfPresent(srcExported / "Model" / "cube.obj",  exportedDir / "Model" / "cube.obj");
                copyFileIfPresent(srcExported / "Model" / "cube.mtl",  exportedDir / "Model" / "cube.mtl");
                copyFileIfPresent(srcExported / "Model" / "white.png", exportedDir / "Model" / "white.png");

                if (tmpl == ProjectTemplate::Vulkan3DPBR &&
                    fs::is_regular_file(srcExported / "Model" / "backpack.obj", ec)) {
                    for (const char* f : {"backpack.obj", "backpack.mtl", "diffuse.jpg",
                                          "normal.png", "roughness.jpg", "specular.jpg", "ao.jpg"}) {
                        copyFileIfPresent(srcExported / "Model" / f, exportedDir / "Model" / f);
                    }
                    hasBackpackModel = true;
                }
                if (tmpl == ProjectTemplate::Vulkan3DPBR &&
                    fs::is_regular_file(srcExported / "Model" / "platformer_hero.gltf", ec) &&
                    fs::is_regular_file(srcExported / "Model" / "platformer_enemy.gltf", ec) &&
                    fs::is_regular_file(srcExported / "scene.json", ec)) {
                    copyFileIfPresent(srcExported / "Model" / "platformer_hero.gltf",
                                      exportedDir / "Model" / "platformer_hero.gltf");
                    copyFileIfPresent(srcExported / "Model" / "platformer_enemy.gltf",
                                      exportedDir / "Model" / "platformer_enemy.gltf");
                    for (const char* s : {"PlatformerHeroController.cs", "PlatformerEnemyAI.cs", "StarCrystalSpin.cs"}) {
                        copyFileIfPresent(srcExported / "Scripts" / s, exportedDir / "Scripts" / s);
                    }
                    hasPlatformerDemo = true;
                }
            }
        }

        const std::string chosenRenderer = renderBackend.empty() ? TemplateDefaultRenderer(tmpl) : renderBackend;
        const std::string chosenScripts  = scriptBackend.empty() ? TemplateDefaultScripts(tmpl)  : scriptBackend;
        const bool enableRT = (chosenRenderer == "Vulkan");

        // Write Exported/project.json matching Engine's ProjectSettings schema
        {
            nlohmann::json pj;
            pj["startupScene"]          = "Exported/scene.json";
            pj["masterVolume"]          = 1.0f;
            pj["startupSceneFromBuild"] = false;
            pj["scriptBackend"]         = chosenScripts;
            pj["renderBackend"]         = chosenRenderer;
            pj["enableRayTracing"]      = enableRT;

            std::ofstream out(exportedDir / "project.json");
            if (!out.is_open()) {
                outError = "Failed to write Exported/project.json.";
                return false;
            }
            out << pj.dump(2) << "\n";
        }

        // Write Exported/scene.json for the chosen template
        if (hasPlatformerDemo && inst && !inst->binDir.empty()) {
            copyFileIfPresent(fs::path(inst->binDir) / "Exported" / "scene.json",
                              exportedDir / "scene.json");
        } else {
            const nlohmann::json sceneJson = buildTemplateSceneJson(tmpl, hasBackpackModel);
            std::ofstream out(exportedDir / "scene.json");
            if (!out.is_open()) {
                outError = "Failed to write Exported/scene.json.";
                return false;
            }
            out << sceneJson.dump(2) << "\n";
        }

        // Seed a valid starter C# script and synced IDE/LSP workspace files
        // (.csproj, CatSplat.SDK.props, <ProjectName>.sln, .vscode/*, .editorconfig).
        if (chosenScripts == "CSharp") {
            namespace cside = MyCoreEngine::detail::csharp_ide;
            std::string starterErr;
            cside::WriteFileText(
                exportedDir / "Scripts" / "StarterBehaviour.cs",
                cside::StarterBehaviourSource("StarterBehaviour", "GameScripts"),
                starterErr);

            cside::SdkPaths sdk;
            if (inst && !inst->binDir.empty()) {
                fs::path cur = fs::weakly_canonical(fs::path(inst->binDir), ec);
                for (int depth = 0; depth < 7 && !cur.empty(); ++depth) {
                    cside::ProbeSdkRoot(cur, sdk);
                    if (sdk.hasBinaryRefs() && sdk.hasProjectRefs()) break;
                    const fs::path parent = cur.parent_path();
                    if (parent == cur) break;
                    cur = parent;
                }
            }
            if (sdk.isValid()) {
                std::string ideErr;
                cside::WriteIdeWorkspaceFiles(
                    projDir, projectName, sdk, /*forceRewriteCsproj=*/false, ideErr);
            }
        }

        const fs::path canon = fs::weakly_canonical(projDir, ec);
        HubProject proj;
        proj.name             = projectName;
        proj.path             = (ec ? projDir : canon).string();
        proj.templateName     = TemplateDisplayName(tmpl);
        proj.renderBackend    = chosenRenderer;
        proj.scriptBackend    = chosenScripts;
        proj.enableRayTracing = enableRT;
        proj.installId        = inst ? inst->id : "";
        proj.lastOpenedIso    = CurrentTimestampIso();
        proj.missingOnDisk    = false;

        // Deduplicate if re-created at same path
        const std::string key = normalizePathKey(proj.path);
        projects_.erase(std::remove_if(projects_.begin(), projects_.end(),
                                       [&](const HubProject& p) { return normalizePathKey(p.path) == key; }),
                        projects_.end());
        projects_.insert(projects_.begin(), std::move(proj));
        return true;
    }

    bool HubModel::SyncProjectSettingsToDisk(std::size_t projectIndex, std::string& outError) {
        if (projectIndex >= projects_.size()) {
            outError = "Invalid project index.";
            return false;
        }
        const HubProject& proj = projects_[projectIndex];
        std::error_code ec;
        const fs::path exportedDir = fs::path(proj.path) / "Exported";
        if (!fs::is_directory(exportedDir, ec)) {
            fs::create_directories(exportedDir, ec);
        }
        const fs::path jsonPath = exportedDir / "project.json";

        nlohmann::json root;
        {
            std::ifstream in(jsonPath);
            if (in.is_open()) {
                try {
                    root = nlohmann::json::parse(in);
                } catch (...) {
                    root = nlohmann::json::object();
                }
            }
        }
        if (!root.is_object()) root = nlohmann::json::object();
        if (!root.contains("startupScene"))          root["startupScene"]          = "Exported/scene.json";
        if (!root.contains("masterVolume"))          root["masterVolume"]          = 1.0f;
        if (!root.contains("startupSceneFromBuild")) root["startupSceneFromBuild"] = false;

        root["renderBackend"]    = proj.renderBackend;
        root["scriptBackend"]    = proj.scriptBackend;
        root["enableRayTracing"] = proj.enableRayTracing;

        std::ofstream out(jsonPath);
        if (!out.is_open()) {
            outError = "Could not write " + jsonPath.string();
            return false;
        }
        out << root.dump(2) << "\n";
        return out.good();
    }

    void HubModel::RefreshProjectStatus() {
        std::error_code ec;
        for (auto& proj : projects_) {
            const fs::path p(proj.path);
            proj.missingOnDisk = !fs::is_directory(p, ec);
            if (!proj.missingOnDisk) {
                readProjectJsonPreferences(p, proj.renderBackend, proj.scriptBackend, proj.enableRayTracing);
            }
        }
    }

    std::size_t HubModel::MarkProjectOpened(std::size_t projectIndex) {
        if (projectIndex >= projects_.size()) return projectIndex;
        projects_[projectIndex].lastOpenedIso = CurrentTimestampIso();
        if (projectIndex > 0) {
            HubProject moved = std::move(projects_[projectIndex]);
            projects_.erase(projects_.begin() + static_cast<std::ptrdiff_t>(projectIndex));
            projects_.insert(projects_.begin(), std::move(moved));
        }
        return 0;
    }

    bool HubModel::BuildLaunchCommand(std::size_t projectIndex,
                                      bool launchPlayer,
                                      LaunchCommand& outCmd,
                                      std::string& outError) const {
        if (projectIndex >= projects_.size()) {
            outError = "Invalid project selection.";
            return false;
        }
        const HubProject& proj = projects_[projectIndex];
        std::error_code ec;
        if (!fs::is_directory(proj.path, ec)) {
            outError = "Project folder no longer exists on disk: " + proj.path;
            return false;
        }

        const EngineInstall* inst = FindInstall(proj.installId);
        if (!inst) inst = DefaultInstall();
        if (!inst) {
            outError = "No Cat Splat Engine install configured. Add one in the Installs tab.";
            return false;
        }

        const std::string& exe = launchPlayer ? inst->playerExe : inst->editorExe;
        if (exe.empty() || !fs::is_regular_file(exe, ec)) {
            outError = launchPlayer
                ? ("Selected engine install has no Player binary built (" + inst->binDir + ").")
                : ("Editor executable missing at: " + inst->editorExe);
            return false;
        }

        outCmd.executable = exe;
        outCmd.workingDir = proj.path;
        outCmd.args.clear();
        outCmd.args.push_back("--project");
        outCmd.args.push_back(proj.path);
        if (proj.renderBackend == "Vulkan") {
            outCmd.args.push_back("--vulkan");
        } else if (proj.renderBackend == "OpenGL") {
            outCmd.args.push_back("--opengl");
        }
        return true;
    }

    const char* ExportPresetId(ExportTargetPreset preset) {
        switch (preset) {
        case ExportTargetPreset::WindowsX64Vulkan:     return "win-x64-vulkan";
        case ExportTargetPreset::WindowsX64OpenGL:     return "win-x64-opengl";
        case ExportTargetPreset::LinuxSteamDeckVulkan: return "linux-x64-steamdeck";
        case ExportTargetPreset::WebWasmWebGPU:        return "web-wasm32-webgpu";
        }
        return "win-x64-vulkan";
    }

    const char* ExportPresetDisplayName(ExportTargetPreset preset) {
        switch (preset) {
        case ExportTargetPreset::WindowsX64Vulkan:     return "Windows x64 Desktop (Vulkan 1.3 + Ray Tracing)";
        case ExportTargetPreset::WindowsX64OpenGL:     return "Windows x64 Desktop (OpenGL 4.5 Compatibility)";
        case ExportTargetPreset::LinuxSteamDeckVulkan: return "Linux x64 / Steam Deck (Vulkan 1.3)";
        case ExportTargetPreset::WebWasmWebGPU:        return "Web Browser (WebGPU + WASM)";
        }
        return "Windows x64 Desktop (Vulkan 1.3 + Ray Tracing)";
    }

    ExportSummary HubModel::ExportProjectPackage(std::size_t projectIndex,
                                                 ExportTargetPreset preset,
                                                 const fs::path& outputDir,
                                                 const fs::path& customTemplateDir) const {
        ExportSummary sum;
        sum.outputDir = outputDir.string();

        if (projectIndex >= projects_.size()) {
            sum.error = "Invalid project selection.";
            return sum;
        }
        const HubProject& proj = projects_[projectIndex];
        std::error_code ec;
        const fs::path projRoot(proj.path);
        const fs::path srcExported = projRoot / "Exported";
        if (!fs::is_directory(srcExported, ec)) {
            sum.error = "Project is missing Exported/ directory: " + srcExported.string();
            return sum;
        }
        if (outputDir.empty()) {
            sum.error = "Please choose an output folder for the exported package.";
            return sum;
        }

        fs::path tmplDir = customTemplateDir;
        if (tmplDir.empty()) {
            const EngineInstall* inst = FindInstall(proj.installId);
            if (!inst) inst = DefaultInstall();
            if (inst) tmplDir = fs::path(inst->binDir);
        }
        if (tmplDir.empty() || !fs::is_directory(tmplDir, ec)) {
            sum.error = "Export template directory not found. Select a valid Engine Install or custom template folder.";
            return sum;
        }

        auto lowerStr = [](std::string s) {
            std::transform(s.begin(), s.end(), s.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return s;
        };

        // Validate required platform entry binaries
        bool hasShippingPlayer = false;
        if (preset == ExportTargetPreset::WindowsX64Vulkan ||
            preset == ExportTargetPreset::WindowsX64OpenGL) {
            const bool hasPlayer    = fs::is_regular_file(tmplDir / "Player.exe", ec);
            const bool hasPlayerDbg = fs::is_regular_file(tmplDir / "PlayerDebug.exe", ec);
            const bool hasEngine    = fs::is_regular_file(tmplDir / "Engine.dll", ec);
            if ((!hasPlayer && !hasPlayerDbg) || !hasEngine) {
                sum.error = "Windows export template is missing Player.exe/PlayerDebug.exe or Engine.dll in " + tmplDir.string();
                return sum;
            }
            hasShippingPlayer = hasPlayer;
        } else if (preset == ExportTargetPreset::LinuxSteamDeckVulkan) {
            if (!fs::is_regular_file(tmplDir / "Player", ec) ||
                !fs::is_regular_file(tmplDir / "libEngine.so", ec)) {
                sum.error = "Linux/Steam Deck export template requires Player and libEngine.so in " + tmplDir.string();
                return sum;
            }
            hasShippingPlayer = true;
        } else if (preset == ExportTargetPreset::WebWasmWebGPU) {
            if (!fs::is_regular_file(tmplDir / "index.html", ec) ||
                !fs::is_regular_file(tmplDir / "Player.js", ec) ||
                !fs::is_regular_file(tmplDir / "Player.wasm", ec)) {
                sum.error = "Web/WASM export template requires index.html, Player.js, and Player.wasm in " + tmplDir.string();
                return sum;
            }
            hasShippingPlayer = true;
        }

        fs::create_directories(outputDir, ec);
        if (ec) {
            sum.error = "Could not create export folder: " + outputDir.string();
            return sum;
        }

        // 1. Copy stripped runtime files from template directory
        for (const auto& entry : fs::recursive_directory_iterator(tmplDir, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(entry.path(), tmplDir, ec);
            if (rel.empty()) continue;
            const std::string top = lowerStr(rel.begin()->string());
            const std::string fn  = lowerStr(rel.filename().string());
            const std::string ext = lowerStr(rel.extension().string());

            const bool isDevOnly =
                top == "exported" || top == "layouts" || top == "scripting" ||
                ext == ".pdb" || ext == ".lib" || ext == ".exp" || ext == ".ilk" || ext == ".ini" ||
                fn == "engine_manifest.json" || fn == "hub_version.json" ||
                fn == "editor.exe" || fn == "editor" ||
                fn == "launcher.exe" || fn == "launcher" ||
                fn == "assetcooker.exe" || fn == "assetcooker" ||
                (hasShippingPlayer && (fn == "playerdebug.exe" || fn == "playerdebug"));

            if (isDevOnly) {
                sum.strippedFiles++;
                continue;
            }

            const fs::path dst = outputDir / rel;
            if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                sum.error = "Failed copying runtime file: " + rel.generic_string();
                return sum;
            }
            sum.runtimeFiles++;
            const auto sz = fs::file_size(dst, ec);
            if (!ec) sum.totalBytes += sz;
        }

        auto isExcludedExportAsset = [&](const fs::path& relUnderExported) -> bool {
            const std::string fn  = lowerStr(relUnderExported.filename().string());
            const std::string ext = lowerStr(relUnderExported.extension().string());
            if (ext == ".import" || fn == "build.json" || fn == ".csebuild") return true;
            const std::string relNorm = lowerStr(relUnderExported.generic_string());
            static const char* kUnshipped[] = {
                "model/backpack.obj",
                "model/backpack.mtl",
                "model/ao.jpg",
                "model/diffuse.jpg",
                "model/normal.png",
                "model/roughness.jpg",
                "model/specular.jpg",
                "model/source_attribution.txt",
            };
            for (const char* u : kUnshipped) {
                if (relNorm == u) return true;
            }
            return false;
        };

        auto isBuiltinEngineRuntimeAsset = [&](const fs::path& relUnderExported) -> bool {
            const std::string relNorm = lowerStr(relUnderExported.generic_string());
            static const char* kBuiltins[] = {
                "shaders/vertex.glsl",
                "shaders/frag.glsl",
                "shaders/prepass_frag.glsl",
                "shaders/shadow_depth_vert.glsl",
                "shaders/shadow_depth_frag.glsl",
                "shaders/tonemap_vert.glsl",
                "shaders/tonemap_frag.glsl",
                "shaders/bloom_bright_frag.glsl",
                "shaders/bloom_blur_frag.glsl",
                "shaders/bloom_composite_frag.glsl",
                "shaders/brdf_lut_frag.glsl",
                "shaders/colorgrade_frag.glsl",
                "shaders/cube_capture_vert.glsl",
                "shaders/equirect_to_cube_frag.glsl",
                "shaders/fxaa_frag.glsl",
                "shaders/irradiance_conv_frag.glsl",
                "shaders/outline_frag.glsl",
                "shaders/prefilter_frag.glsl",
                "shaders/procedural_sky_frag.glsl",
                "shaders/skybox_vert.glsl",
                "shaders/skybox_frag.glsl",
                "shaders/vignette_frag.glsl",
                "shaders/sprite2d_vert.glsl",
                "shaders/sprite2d_frag.glsl",
                "shaders/sprite2d_box_vert.glsl",
                "shaders/sprite2d_box_frag.glsl",
                "shaders/pbr_v2.slang",
                "shaders/rt_scene_v2.slang",
                "shaders/rt_shadows_v2.slang",
                "shaders/rt_temporal_denoise.slang",
                "fonts/roboto.ttf",
                "fonts/license-roboto.txt",
            };
            for (const char* b : kBuiltins) {
                if (relNorm == b) return true;
            }
            return false;
        };

        // 2. Copy missing built-in engine shaders/fonts from templateDir/Exported/ first
        //    so minimal standalone projects ship self-contained (never leaking demo-only
        //    files), then overlay the project's Exported/ directory on top.
        const fs::path dstExported = outputDir / "Exported";
        fs::create_directories(dstExported, ec);
        const fs::path tmplExported = tmplDir / "Exported";
        for (const char* fallbackDir : { "Shaders", "Fonts" }) {
            const fs::path fbSrc = tmplExported / fallbackDir;
            if (!fs::is_directory(fbSrc, ec)) continue;
            for (const auto& entry : fs::recursive_directory_iterator(fbSrc, ec)) {
                if (!entry.is_regular_file(ec)) continue;
                const fs::path rel = fs::relative(entry.path(), tmplExported, ec);
                if (!isBuiltinEngineRuntimeAsset(rel) || isExcludedExportAsset(rel)) continue;
                if (fs::exists(srcExported / rel, ec)) continue;
                const fs::path dst = dstExported / rel;
                if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
                fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
                if (!ec) {
                    sum.assetFiles++;
                    const auto sz = fs::file_size(dst, ec);
                    if (!ec) sum.totalBytes += sz;
                }
            }
        }
        for (const auto& entry : fs::recursive_directory_iterator(srcExported, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            const fs::path rel = fs::relative(entry.path(), srcExported, ec);
            if (isExcludedExportAsset(rel)) {
                sum.strippedFiles++;
                continue;
            }
            const fs::path dst = dstExported / rel;
            if (dst.has_parent_path()) fs::create_directories(dst.parent_path(), ec);
            fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                sum.error = "Failed copying asset: " + rel.generic_string();
                return sum;
            }
            sum.assetFiles++;
            const auto sz = fs::file_size(dst, ec);
            if (!ec) sum.totalBytes += sz;
        }

        // 3. Rewrite Exported/project.json for target hardware profile
        const std::string targetApi =
            (preset == ExportTargetPreset::WindowsX64OpenGL) ? "OpenGL"
            : (preset == ExportTargetPreset::WebWasmWebGPU)  ? "WebGPU"
                                                             : "Vulkan";
        const bool targetRT = (preset == ExportTargetPreset::WindowsX64Vulkan);
        {
            nlohmann::json pj;
            {
                std::ifstream in(srcExported / "project.json");
                if (in.is_open()) {
                    try { pj = nlohmann::json::parse(in); } catch (...) { pj = nlohmann::json::object(); }
                }
            }
            if (!pj.is_object()) pj = nlohmann::json::object();
            if (!pj.contains("startupScene")) pj["startupScene"] = "Exported/scene.json";
            if (!pj.contains("masterVolume")) pj["masterVolume"] = 1.0f;
            pj["startupSceneFromBuild"] = true;
            pj["renderBackend"]         = targetApi;
            pj["scriptBackend"]         = proj.scriptBackend.empty() ? "CSharp" : proj.scriptBackend;
            pj["enableRayTracing"]      = targetRT;

            std::ofstream out(dstExported / "project.json");
            if (!out.is_open()) {
                sum.error = "Failed writing bundle Exported/project.json.";
                return sum;
            }
            out << pj.dump(2) << "\n";
        }

        // 4. Write platform launcher script
        const std::string flag = (targetApi == "Vulkan") ? "--vulkan" : "--opengl";
        if (preset == ExportTargetPreset::WindowsX64Vulkan ||
            preset == ExportTargetPreset::WindowsX64OpenGL) {
            const std::string exeName = hasShippingPlayer ? "Player.exe" : "PlayerDebug.exe";
            std::ofstream bat(outputDir / "Play.bat");
            if (bat.is_open()) {
                bat << "@echo off\r\n"
                    << "cd /d \"%~dp0\"\r\n"
                    << "start \"\" \"%~dp0" << exeName << "\" " << flag << "\r\n";
            }
        } else if (preset == ExportTargetPreset::LinuxSteamDeckVulkan) {
            std::ofstream sh(outputDir / "play.sh");
            if (sh.is_open()) {
                sh << "#!/usr/bin/env bash\n"
                   << "cd \"$(dirname \"$0\")\"\n"
                   << "exec ./Player " << flag << " \"$@\"\n";
            }
        }

        // 5. Emit hardware_manifest.json
        sum.manifestPath = (outputDir / "hardware_manifest.json").string();
        {
            nlohmann::json mf;
            mf["profileId"]         = ExportPresetId(preset);
            mf["displayName"]       = ExportPresetDisplayName(preset);
            mf["projectName"]       = proj.name;
            mf["graphicsAPI"]       = targetApi;
            mf["enableRayTracing"]  = targetRT;
            mf["scriptBackend"]     = proj.scriptBackend;
            mf["runtimeFiles"]      = sum.runtimeFiles;
            mf["assetFiles"]        = sum.assetFiles;
            mf["strippedDevFiles"]  = sum.strippedFiles;
            mf["hasCSharpAssembly"] = fs::is_regular_file(
                dstExported / "Scripts" / "bin" / "GameScripts.dll", ec);

            std::ofstream mfOut(sum.manifestPath);
            if (!mfOut.is_open()) {
                sum.error = "Failed writing hardware_manifest.json.";
                return sum;
            }
            mfOut << mf.dump(2) << "\n";
        }

        sum.ok = true;
        return sum;
    }

} // namespace hub
