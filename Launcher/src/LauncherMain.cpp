#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include "HubModel.h"
#include "LauncherOs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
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

    struct HubUiState {
        hub::HubModel model;
        HubFonts fonts;
        float dpiScale = 1.0f;

        fs::path configPath;
        fs::path exeDir;
        fs::path repoRoot;

        HubTab activeTab = HubTab::Projects;
        char searchBuf[128] = {};

        std::string statusMessage;
        bool        statusIsError = false;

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

        void setStatus(const std::string& msg, bool isErr = false) {
            statusMessage = msg;
            statusIsError = isErr;
        }

        void saveConfig() {
            model.Save(configPath);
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

    void DrawProjectsTab(HubUiState& st) {
        const float s = st.dpiScale;

        // ---- Page Header Row ----
        if (st.fonts.heading) ImGui::PushFont(st.fonts.heading);
        ImGui::TextUnformatted("Projects");
        if (st.fonts.heading) ImGui::PopFont();

        ImGui::SameLine();
        const float controlsW = 280.0f * s + 96.0f * s + 142.0f * s + 20.0f * s;
        const float headerRight = ImGui::GetWindowContentRegionMax().x;
        if (ImGui::GetCursorPosX() + controlsW < headerRight) {
            ImGui::SetCursorPosX(headerRight - controlsW);
        }
        ImGui::SetNextItemWidth(280.0f * s);
        ImGui::InputTextWithHint("##ProjectSearch", "Search projects by name or path...",
                                 st.searchBuf, sizeof(st.searchBuf));
        ImGui::SameLine();
        if (SecondaryButton("Refresh", ImVec2(96.0f * s, 0))) {
            st.model.RefreshProjectStatus();
            st.saveConfig();
            st.setStatus("Refreshed project list and settings.");
        }
        ImGui::SameLine();
        if (AccentButton("+ New Project", st.fonts, ImVec2(142.0f * s, 0))) {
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
            ImGui::TextColored(kMuted,
                "Manage isolated Cat Splat Engine projects, switch renderers (Vulkan 1.3 RT / OpenGL) and scripting runtimes per project,\n"
                "or jump straight into the engine's default staged workspace.");
            ImGui::Spacing();
            ImGui::Spacing();

            if (AccentButton("+ New Project from Template", st.fonts, ImVec2(248.0f * s, 38.0f * s))) {
                st.openNewProjectModal = true;
            }
            ImGui::SameLine();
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
            const float tplW = (ImGui::GetContentRegionAvail().x - 24.0f * s) / 3.0f;
            for (int i = 0; i < 3; ++i) {
                if (i > 0) ImGui::SameLine(0.0f, 12.0f * s);
                const hub::ProjectTemplate tmpl = quickTemplates[i];
                ImGui::PushID(100 + i);
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kCard);
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * s, 16.0f * s));
                ImGui::BeginChild("QuickTemplateCard", ImVec2(tplW, 186.0f * s),
                                  ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding,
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

                ImGui::SetCursorPosY(144.0f * s);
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
                if (AccentButton("Vulkan RT Showcase", st.fonts, ImVec2(204.0f * s, 36.0f * s))) {
                    st.launchDemoWorkspace(*def, "--vulkan", "Exported/vulkan_showcase.json");
                }
                ImGui::SameLine();
                if (SecondaryButton("Default Scene (Vulkan)", ImVec2(194.0f * s, 36.0f * s))) {
                    st.launchDemoWorkspace(*def, "--vulkan");
                }
                ImGui::SameLine();
                if (SecondaryButton("Default Scene (OpenGL)", ImVec2(194.0f * s, 36.0f * s))) {
                    st.launchDemoWorkspace(*def, "--opengl");
                }
                ImGui::SameLine();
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
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + openedW + 12.0f * s < rightEdge) {
                    ImGui::SetCursorPosX(rightEdge - openedW);
                }
                ImGui::TextColored(kMuted, "%s", openedText.c_str());

                // Row 2: Full path
                ImGui::TextColored(kMuted, "%s", proj.path.c_str());
                if (st.fonts.small) ImGui::PopFont();

                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();

                // Row 3: Per-project settings + Launch buttons
                int rIdx = rendererIndexFromName(proj.renderBackend);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kMuted, "Renderer");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(104.0f * s);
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

                ImGui::SameLine(0.0f, 14.0f * s);
                int sIdx = scriptIndexFromName(proj.scriptBackend);
                ImGui::TextColored(kMuted, "Scripts");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(100.0f * s);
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

                ImGui::SameLine(0.0f, 14.0f * s);
                ImGui::TextColored(kMuted, "Install");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(175.0f * s);
                const auto* assigned  = st.model.FindInstall(proj.installId);
                const auto* effective = assigned ? assigned : st.model.DefaultInstall();
                const std::string instLabel = assigned
                    ? assigned->version
                    : (effective ? ("Default (" + effective->version + ")") : "(None)");
                if (ImGui::BeginCombo("##ProjInstall", instLabel.c_str())) {
                    if (ImGui::Selectable("Default Install", proj.installId.empty())) {
                        proj.installId.clear();
                        st.saveConfig();
                    }
                    for (const auto& inst : st.model.installs()) {
                        const bool isSel = (proj.installId == inst.id);
                        if (ImGui::Selectable(inst.name.c_str(), isSel)) {
                            proj.installId = inst.id;
                            st.saveConfig();
                        }
                    }
                    ImGui::EndCombo();
                }

                const float buttonsW = (122.0f + 66.0f + 76.0f + 74.0f + 78.0f + 40.0f) * s;
                const float cardRight = ImGui::GetWindowContentRegionMax().x;
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + buttonsW < cardRight) {
                    ImGui::SetCursorPosX(cardRight - buttonsW);
                }

                ImGui::BeginDisabled(proj.missingOnDisk);
                if (AccentButton("Open Editor", st.fonts, ImVec2(122.0f * s, 0))) {
                    launchEditorIdx = static_cast<int>(i);
                }
                ImGui::SameLine();
                if (SecondaryButton("Play", ImVec2(66.0f * s, 0))) {
                    launchPlayerIdx = static_cast<int>(i);
                }
                ImGui::SameLine();
                if (SecondaryButton("Export", ImVec2(76.0f * s, 0))) {
                    st.exportProjectIdx = static_cast<int>(i);
                    st.openExportModal  = true;
                }
                ImGui::SameLine();
                if (SecondaryButton("Folder", ImVec2(74.0f * s, 0))) {
                    hub::RevealInExplorer(fs::path(proj.path));
                }
                ImGui::EndDisabled();

                ImGui::SameLine();
                if (SecondaryButton("Remove", ImVec2(78.0f * s, 0))) {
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

        ImGui::SameLine();
        const float actionsW = (170.0f + 160.0f + 12.0f) * s;
        const float rightEdge = ImGui::GetWindowContentRegionMax().x;
        if (ImGui::GetCursorPosX() + actionsW < rightEdge) {
            ImGui::SetCursorPosX(rightEdge - actionsW);
        }
        if (SecondaryButton("Rescan Local Builds", ImVec2(170.0f * s, 0))) {
            const int n = st.model.DiscoverLocalInstalls(st.exeDir, st.repoRoot);
            st.saveConfig();
            st.setStatus("Discovered " + std::to_string(n) + " local engine install(s).");
        }
        ImGui::SameLine();
        if (AccentButton("+ Add Install...", st.fonts, ImVec2(160.0f * s, 0))) {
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
                "No Cat Splat Engine builds found yet. Click '+ Add Install...' to locate Editor.exe.");
        } else {
            std::string removeId;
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
                DrawPill(inst.autoDetected ? "Auto-detected" : "Custom", kMuted, st.fonts, s);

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
                const float btnsW = (112.0f + 132.0f + 78.0f + 80.0f + 30.0f) * s;
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + btnsW < cardRight) {
                    ImGui::SetCursorPosX(cardRight - btnsW);
                }

                if (!inst.isDefault) {
                    if (SecondaryButton("Set Default", ImVec2(112.0f * s, 0))) {
                        defaultId = inst.id;
                    }
                } else {
                    ImGui::BeginDisabled(true);
                    SecondaryButton("Default", ImVec2(112.0f * s, 0));
                    ImGui::EndDisabled();
                }
                ImGui::SameLine();
                if (AccentButton("Open Demo", st.fonts, ImVec2(132.0f * s, 0))) {
                    st.launchDemoWorkspace(inst, inst.hasVulkan ? "--vulkan" : "--opengl");
                }
                ImGui::SameLine();
                if (SecondaryButton("Folder", ImVec2(78.0f * s, 0))) {
                    hub::RevealInExplorer(fs::path(inst.binDir));
                }
                ImGui::SameLine();
                if (SecondaryButton("Remove", ImVec2(80.0f * s, 0))) {
                    removeId = inst.id;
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
        }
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

    GLFWwindow* window = glfwCreateWindow(1220, 760, "Cat Splat Hub", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        std::cerr << "Cat Splat Hub: glfwCreateWindow() failed\n";
        return 1;
    }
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
    st.dpiScale   = dpiScale;
    st.exeDir     = hub::CurrentExecutableDirectory();
    st.configPath = hub::HubModel::DefaultConfigPath();
#ifdef CSE_BUILD_SOURCE_DIR
    st.repoRoot   = fs::path(CSE_BUILD_SOURCE_DIR);
#endif
    st.fonts = LoadHubFonts(io, st.exeDir, dpiScale);

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    const bool loadedOk = st.model.Load(st.configPath);
    const int found = st.model.DiscoverLocalInstalls(st.exeDir, st.repoRoot);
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
        const float sidebarW   = 256.0f * s;

        // ---- Left Navigation Rail ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kSidebar);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18.0f * s, 20.0f * s));
        ImGui::BeginChild("Sidebar", ImVec2(sidebarW, bodyH),
                          ImGuiChildFlags_Border | ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);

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

        ImGui::Dummy(ImVec2(0, 14.0f * s));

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

        // Bottom quick-launch default workspace
        const float bottomBlockH = 172.0f * s;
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
            if (SecondaryButton("Launch Vulkan RT", ImVec2(-1, 32.0f * s))) {
                st.launchDemoWorkspace(*def, "--vulkan");
            }
            ImGui::Spacing();
            if (SecondaryButton("Launch OpenGL", ImVec2(-1, 32.0f * s))) {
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
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(28.0f * s, 22.0f * s));
        ImGui::BeginChild("MainContent", ImVec2(0, bodyH),
                          ImGuiChildFlags_AlwaysUseWindowPadding,
                          ImGuiWindowFlags_NoScrollbar);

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
