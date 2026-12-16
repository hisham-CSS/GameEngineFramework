#include <glad/glad.h>
#include <GLFW/glfw3.h>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include "HubModel.h"
#include "LauncherOs.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

    namespace fs = std::filesystem;

    // Cat Splat charcoal + warm amber identity (shared visual language with Editor)
    constexpr ImVec4 kBg        = ImVec4(0.088f, 0.098f, 0.118f, 1.00f);
    constexpr ImVec4 kSidebar   = ImVec4(0.068f, 0.076f, 0.094f, 1.00f);
    constexpr ImVec4 kPanel     = ImVec4(0.125f, 0.141f, 0.172f, 1.00f);
    constexpr ImVec4 kRaised    = ImVec4(0.176f, 0.196f, 0.236f, 1.00f);
    constexpr ImVec4 kText      = ImVec4(0.890f, 0.906f, 0.935f, 1.00f);
    constexpr ImVec4 kMuted     = ImVec4(0.550f, 0.585f, 0.650f, 1.00f);
    constexpr ImVec4 kAccent    = ImVec4(0.945f, 0.631f, 0.251f, 1.00f);
    constexpr ImVec4 kAccentHov = ImVec4(0.985f, 0.705f, 0.340f, 1.00f);
    constexpr ImVec4 kAccentAct = ImVec4(0.835f, 0.525f, 0.180f, 1.00f);
    constexpr ImVec4 kGreen     = ImVec4(0.280f, 0.780f, 0.480f, 1.00f);
    constexpr ImVec4 kRed       = ImVec4(0.920f, 0.340f, 0.340f, 1.00f);
    constexpr ImVec4 kBlue      = ImVec4(0.380f, 0.660f, 0.960f, 1.00f);

    ImVec4 mixColor(const ImVec4& a, const ImVec4& b, float t) {
        return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t,
                      a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
    }

    void ApplyHubTheme(ImGuiStyle& s) {
        s.WindowRounding    = 0.0f;
        s.ChildRounding     = 6.0f;
        s.FrameRounding     = 5.0f;
        s.PopupRounding     = 6.0f;
        s.ScrollbarRounding = 6.0f;
        s.GrabRounding      = 5.0f;
        s.TabRounding       = 5.0f;
        s.WindowBorderSize  = 0.0f;
        s.ChildBorderSize   = 1.0f;
        s.FrameBorderSize   = 0.0f;
        s.PopupBorderSize   = 1.0f;
        s.WindowPadding     = ImVec2(14, 14);
        s.FramePadding      = ImVec2(10, 6);
        s.ItemSpacing       = ImVec2(10, 8);
        s.ItemInnerSpacing  = ImVec2(6, 4);
        s.ScrollbarSize     = 11.0f;

        ImVec4* c = s.Colors;
        c[ImGuiCol_Text]                 = kText;
        c[ImGuiCol_TextDisabled]         = kMuted;
        c[ImGuiCol_WindowBg]             = kBg;
        c[ImGuiCol_ChildBg]              = kPanel;
        c[ImGuiCol_PopupBg]              = ImVec4(0.105f, 0.118f, 0.145f, 1.00f);
        c[ImGuiCol_Border]               = ImVec4(0.220f, 0.248f, 0.300f, 0.75f);
        c[ImGuiCol_FrameBg]              = ImVec4(0.088f, 0.098f, 0.122f, 1.00f);
        c[ImGuiCol_FrameBgHovered]       = mixColor(kPanel, kAccent, 0.16f);
        c[ImGuiCol_FrameBgActive]        = mixColor(kPanel, kAccent, 0.28f);
        c[ImGuiCol_TitleBg]              = kSidebar;
        c[ImGuiCol_TitleBgActive]        = kRaised;
        c[ImGuiCol_ScrollbarBg]          = ImVec4(0, 0, 0, 0);
        c[ImGuiCol_ScrollbarGrab]        = kRaised;
        c[ImGuiCol_ScrollbarGrabHovered] = mixColor(kRaised, kAccent, 0.35f);
        c[ImGuiCol_ScrollbarGrabActive]  = kAccent;
        c[ImGuiCol_CheckMark]            = kAccent;
        c[ImGuiCol_Button]               = kRaised;
        c[ImGuiCol_ButtonHovered]        = mixColor(kRaised, kAccent, 0.30f);
        c[ImGuiCol_ButtonActive]         = mixColor(kRaised, kAccent, 0.50f);
        c[ImGuiCol_Header]               = mixColor(kPanel, kAccent, 0.18f);
        c[ImGuiCol_HeaderHovered]        = mixColor(kPanel, kAccent, 0.32f);
        c[ImGuiCol_HeaderActive]         = mixColor(kPanel, kAccent, 0.45f);
        c[ImGuiCol_Separator]            = ImVec4(0.220f, 0.248f, 0.300f, 0.60f);
        c[ImGuiCol_ModalWindowDimBg]     = ImVec4(0.03f, 0.035f, 0.045f, 0.72f);
    }

    bool AccentButton(const char* label, const ImVec2& size = ImVec2(0, 0)) {
        ImGui::PushStyleColor(ImGuiCol_Button,        kAccent);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kAccentHov);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,  kAccentAct);
        ImGui::PushStyleColor(ImGuiCol_Text,          ImVec4(0.08f, 0.08f, 0.10f, 1.0f));
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(4);
        return pressed;
    }

    void DrawPill(const char* text, const ImVec4& col) {
        const ImVec2 pad(8.0f, 2.5f);
        const ImVec2 sz = ImGui::CalcTextSize(text);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const ImVec2 end(pos.x + sz.x + pad.x * 2.0f, pos.y + sz.y + pad.y * 2.0f);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(pos, end,
                          ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, 0.18f)),
                          10.0f);
        dl->AddRect(pos, end,
                    ImGui::ColorConvertFloat4ToU32(ImVec4(col.x, col.y, col.z, 0.55f)),
                    10.0f);
        dl->AddText(ImVec2(pos.x + pad.x, pos.y + pad.y),
                    ImGui::ColorConvertFloat4ToU32(col), text);
        ImGui::Dummy(ImVec2(sz.x + pad.x * 2.0f, sz.y + pad.y * 2.0f));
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

    enum class HubTab {
        Projects = 0,
        Installs = 1
    };

    struct HubUiState {
        hub::HubModel model;
        fs::path configPath;
        fs::path exeDir;
        fs::path repoRoot;

        HubTab activeTab = HubTab::Projects;
        char searchBuf[128] = {};

        // Status banner
        std::string statusMessage;
        bool        statusIsError = false;

        // New Project modal state
        bool openNewProjectModal = false;
        hub::ProjectTemplate newTemplate = hub::ProjectTemplate::Vulkan3DPBR;
        char newProjectName[128] = "MyCatSplatGame";
        char newProjectLocation[512] = {};
        int  newRendererIdx = 0; // 0 = Vulkan, 1 = OpenGL
        int  newScriptIdx   = 0; // 0 = CSharp, 1 = Lua, 2 = Wasm
        std::string newInstallId;
        bool launchAfterCreate = true;
        std::string newProjectError;

        // Add Existing Project modal fallback (also supports Browse button)
        bool openAddProjectModal = false;
        char existingProjectPath[512] = {};
        std::string existingProjectError;

        // Add Custom Install modal
        bool openAddInstallModal = false;
        char customInstallPath[512] = {};
        std::string customInstallError;

        void setStatus(const std::string& msg, bool isErr = false) {
            statusMessage = msg;
            statusIsError = isErr;
        }

        void saveConfig() {
            model.Save(configPath);
        }

        void launchDemoWorkspace(const hub::EngineInstall& inst, const char* rendererFlag) {
            hub::LaunchCommand cmd;
            cmd.executable = inst.editorExe;
            cmd.workingDir = inst.binDir;
            cmd.args = {"--project", inst.binDir, rendererFlag};
            std::string err;
            if (hub::LaunchDetachedProcess(cmd, err)) {
                setStatus(std::string("Launched ") + inst.name + " (" + rendererFlag + ") in default workspace.");
            } else {
                setStatus("Launch failed: " + err, true);
            }
        }
    };

    constexpr const char* kRenderers[] = {"Vulkan", "OpenGL"};
    constexpr const char* kScripts[]   = {"CSharp", "Lua", "Wasm"};

    int rendererIndexFromName(const std::string& r) {
        return (r == "OpenGL") ? 1 : 0;
    }

    int scriptIndexFromName(const std::string& s) {
        if (s == "Lua")  return 1;
        if (s == "Wasm") return 2;
        return 0;
    }

    void DrawNewProjectModal(HubUiState& st, ImFont* headingFont) {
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

        ImGui::SetNextWindowSize(ImVec2(760, 540), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        if (!ImGui::BeginPopupModal("Create New Project", nullptr, ImGuiWindowFlags_NoResize)) {
            return;
        }

        if (headingFont) ImGui::PushFont(headingFont);
        ImGui::TextUnformatted("Choose a Template");
        if (headingFont) ImGui::PopFont();
        ImGui::Spacing();

        // 3 template cards
        const hub::ProjectTemplate templates[3] = {
            hub::ProjectTemplate::Vulkan3DPBR,
            hub::ProjectTemplate::Fighting2D,
            hub::ProjectTemplate::Blank
        };

        const float cardW = (ImGui::GetContentRegionAvail().x - 20.0f) / 3.0f;
        for (int i = 0; i < 3; ++i) {
            if (i > 0) ImGui::SameLine();
            const hub::ProjectTemplate tmpl = templates[i];
            const bool selected = (st.newTemplate == tmpl);

            ImGui::PushID(i);
            ImGui::PushStyleColor(ImGuiCol_ChildBg,
                                  selected ? mixColor(kPanel, kAccent, 0.14f) : kPanel);
            ImGui::PushStyleColor(ImGuiCol_Border,
                                  selected ? kAccent : ImVec4(0.24f, 0.27f, 0.33f, 0.8f));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, selected ? 2.0f : 1.0f);

            ImGui::BeginChild("TemplateCard", ImVec2(cardW, 148), true);
            if (selected) {
                ImGui::TextColored(kAccent, "%s", hub::TemplateDisplayName(tmpl));
            } else {
                ImGui::TextUnformatted(hub::TemplateDisplayName(tmpl));
            }
            ImGui::Spacing();
            ImGui::PushStyleColor(ImGuiCol_Text, kMuted);
            ImGui::TextWrapped("%s", hub::TemplateDescription(tmpl));
            ImGui::PopStyleColor();
            ImGui::SetCursorPosY(112.0f);
            DrawPill(hub::TemplateDefaultRenderer(tmpl),
                     std::strcmp(hub::TemplateDefaultRenderer(tmpl), "Vulkan") == 0 ? kAccent : kBlue);
            ImGui::SameLine();
            DrawPill(hub::TemplateDefaultScripts(tmpl), kGreen);

            if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                st.newTemplate = tmpl;
                st.newRendererIdx = rendererIndexFromName(hub::TemplateDefaultRenderer(tmpl));
                st.newScriptIdx   = scriptIndexFromName(hub::TemplateDefaultScripts(tmpl));
            }
            ImGui::EndChild();
            ImGui::PopStyleVar();
            ImGui::PopStyleColor(2);
            ImGui::PopID();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::TextUnformatted("Project Name");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputText("##ProjName", st.newProjectName, sizeof(st.newProjectName));

        ImGui::Spacing();
        ImGui::TextUnformatted("Location");
        const float browseBtnW = 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseBtnW - 8.0f);
        ImGui::InputText("##ProjLoc", st.newProjectLocation, sizeof(st.newProjectLocation));
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(browseBtnW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Parent Folder for New Project", picked)) {
                std::snprintf(st.newProjectLocation, sizeof(st.newProjectLocation),
                              "%s", picked.string().c_str());
            }
        }

        const fs::path previewPath = fs::path(st.newProjectLocation) / st.newProjectName;
        ImGui::TextColored(kMuted, "Will create: %s", previewPath.string().c_str());

        ImGui::Spacing();
        const float colW = (ImGui::GetContentRegionAvail().x - 20.0f) / 3.0f;

        ImGui::BeginGroup();
        ImGui::TextUnformatted("Renderer");
        ImGui::SetNextItemWidth(colW);
        ImGui::Combo("##NewRenderer", &st.newRendererIdx, kRenderers, IM_ARRAYSIZE(kRenderers));
        ImGui::EndGroup();

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted("Scripting");
        ImGui::SetNextItemWidth(colW);
        ImGui::Combo("##NewScripts", &st.newScriptIdx, kScripts, IM_ARRAYSIZE(kScripts));
        ImGui::EndGroup();

        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::TextUnformatted("Engine Install");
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
        ImGui::Checkbox("Open in Editor immediately after creating", &st.launchAfterCreate);

        if (!st.newProjectError.empty()) {
            ImGui::Spacing();
            ImGui::TextColored(kRed, "%s", st.newProjectError.c_str());
        }

        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - 52.0f);
        ImGui::Separator();
        ImGui::Spacing();

        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 248.0f);
        if (ImGui::Button("Cancel", ImVec2(100, 32))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Create Project", ImVec2(138, 32))) {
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

        ImGui::SetNextWindowSize(ImVec2(560, 195), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        if (!ImGui::BeginPopupModal("Add Existing Project", nullptr, ImGuiWindowFlags_NoResize)) {
            return;
        }

        ImGui::TextUnformatted("Select a project directory (containing Exported/ or scene assets):");
        ImGui::Spacing();
        const float browseW = 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 8.0f);
        ImGui::InputText("##ExistProjPath", st.existingProjectPath, sizeof(st.existingProjectPath));
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Existing Cat Splat Project Folder", picked)) {
                std::snprintf(st.existingProjectPath, sizeof(st.existingProjectPath),
                              "%s", picked.string().c_str());
            }
        }

        if (!st.existingProjectError.empty()) {
            ImGui::TextColored(kRed, "%s", st.existingProjectError.c_str());
        }

        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - 50.0f);
        ImGui::Separator();
        ImGui::Spacing();
        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 220.0f);
        if (ImGui::Button("Cancel", ImVec2(95, 30))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Add Project", ImVec2(115, 30))) {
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

        ImGui::SetNextWindowSize(ImVec2(580, 200), ImGuiCond_Appearing);
        const ImVec2 center = ImGui::GetMainViewport()->GetCenter();
        ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));

        if (!ImGui::BeginPopupModal("Add Engine Install", nullptr, ImGuiWindowFlags_NoResize)) {
            return;
        }

        ImGui::TextUnformatted("Select a build output folder containing Editor.exe (e.g. build/bin/RelWithDebInfo):");
        ImGui::Spacing();
        const float browseW = 100.0f;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - browseW - 8.0f);
        ImGui::InputText("##CustomInstallPath", st.customInstallPath, sizeof(st.customInstallPath));
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(browseW, 0))) {
            fs::path picked;
            if (hub::BrowseForFolder("Select Engine Install Binary Folder", picked)) {
                std::snprintf(st.customInstallPath, sizeof(st.customInstallPath),
                              "%s", picked.string().c_str());
            }
        }

        if (!st.customInstallError.empty()) {
            ImGui::TextColored(kRed, "%s", st.customInstallError.c_str());
        }

        ImGui::SetCursorPosY(ImGui::GetWindowHeight() - 50.0f);
        ImGui::Separator();
        ImGui::Spacing();
        const float rightX = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + rightX - 220.0f);
        if (ImGui::Button("Cancel", ImVec2(95, 30))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (AccentButton("Add Install", ImVec2(115, 30))) {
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

    void DrawProjectsTab(HubUiState& st, ImFont* headingFont) {
        if (headingFont) ImGui::PushFont(headingFont);
        ImGui::TextUnformatted("Projects");
        if (headingFont) ImGui::PopFont();

        ImGui::SameLine();
        const float avail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, avail - 360.0f));
        ImGui::SetNextItemWidth(260.0f);
        ImGui::InputTextWithHint("##ProjectSearch", "Filter projects...", st.searchBuf, sizeof(st.searchBuf));
        ImGui::SameLine();
        if (ImGui::Button("Refresh", ImVec2(88, 0))) {
            st.model.RefreshProjectStatus();
            st.saveConfig();
            st.setStatus("Refreshed project list and settings.");
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::BeginChild("ProjectsScroll", ImVec2(0, 0), false);

        if (st.model.projects().empty()) {
            ImGui::PushStyleColor(ImGuiCol_ChildBg, kPanel);
            ImGui::BeginChild("EmptyProjectsCard", ImVec2(0, 210), true);
            if (headingFont) ImGui::PushFont(headingFont);
            ImGui::TextUnformatted("Welcome to Cat Splat Hub");
            if (headingFont) ImGui::PopFont();
            ImGui::Spacing();
            ImGui::TextColored(kMuted,
                "Create an isolated project from a template, add an existing project folder,\n"
                "or jump straight into the Engine's default staged workspace.");
            ImGui::Spacing();
            ImGui::Spacing();

            if (AccentButton("+ New Project from Template", ImVec2(240, 36))) {
                st.openNewProjectModal = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Add Existing Folder...", ImVec2(190, 36))) {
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

            if (const auto* def = st.model.DefaultInstall()) {
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextColored(kMuted, "Quick Launch Default Engine Workspace (%s):", def->name.c_str());
                ImGui::Spacing();
                if (ImGui::Button("Open Engine Demo (Vulkan RT)", ImVec2(230, 32))) {
                    st.launchDemoWorkspace(*def, "--vulkan");
                }
                ImGui::SameLine();
                if (ImGui::Button("Open Engine Demo (OpenGL)", ImVec2(210, 32))) {
                    st.launchDemoWorkspace(*def, "--opengl");
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
        } else {
            int removeIdx = -1;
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
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kPanel);
                ImGui::BeginChild("ProjectCard", ImVec2(0, 122), true);

                // Row 1: Title + badges + last opened
                if (headingFont) ImGui::PushFont(headingFont);
                ImGui::TextUnformatted(proj.name.c_str());
                if (headingFont) ImGui::PopFont();

                ImGui::SameLine();
                DrawPill(proj.templateName.c_str(), kBlue);

                if (proj.missingOnDisk) {
                    ImGui::SameLine();
                    DrawPill("Missing on Disk", kRed);
                }

                const std::string openedText = "Last opened: " + (proj.lastOpenedIso.empty() ? "Never" : proj.lastOpenedIso);
                const float openedW = ImGui::CalcTextSize(openedText.c_str()).x;
                ImGui::SameLine();
                const float rightEdge = ImGui::GetWindowContentRegionMax().x;
                if (ImGui::GetCursorPosX() + openedW + 10.0f < rightEdge) {
                    ImGui::SetCursorPosX(rightEdge - openedW);
                }
                ImGui::TextColored(kMuted, "%s", openedText.c_str());

                // Row 2: Path
                ImGui::TextColored(kMuted, "%s", proj.path.c_str());

                // Row 3: Per-project backend controls + Launch actions
                ImGui::Spacing();
                int rIdx = rendererIndexFromName(proj.renderBackend);
                ImGui::AlignTextToFramePadding();
                ImGui::TextColored(kMuted, "Renderer:");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(98.0f);
                if (ImGui::Combo("##ProjRenderer", &rIdx, kRenderers, IM_ARRAYSIZE(kRenderers))) {
                    proj.renderBackend = kRenderers[rIdx];
                    proj.enableRayTracing = (proj.renderBackend == "Vulkan");
                    std::string err;
                    if (st.model.SyncProjectSettingsToDisk(i, err)) {
                        st.saveConfig();
                        st.setStatus("Updated " + proj.name + " renderer to " + proj.renderBackend + ".");
                    } else {
                        st.setStatus(err, true);
                    }
                }

                ImGui::SameLine();
                int sIdx = scriptIndexFromName(proj.scriptBackend);
                ImGui::TextColored(kMuted, "Scripts:");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(96.0f);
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

                ImGui::SameLine();
                ImGui::TextColored(kMuted, "Install:");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(185.0f);
                const auto* assigned = st.model.FindInstall(proj.installId);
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

                // Right-aligned action buttons
                const float buttonsW = 112.0f + 64.0f + 70.0f + 72.0f + 30.0f;
                ImGui::SameLine();
                const float curX = ImGui::GetCursorPosX();
                if (curX + buttonsW < rightEdge) {
                    ImGui::SetCursorPosX(rightEdge - buttonsW);
                }

                ImGui::BeginDisabled(proj.missingOnDisk);
                if (AccentButton("Open Editor", ImVec2(112, 0))) {
                    launchEditorIdx = static_cast<int>(i);
                }
                ImGui::SameLine();
                if (ImGui::Button("Play", ImVec2(64, 0))) {
                    launchPlayerIdx = static_cast<int>(i);
                }
                ImGui::SameLine();
                if (ImGui::Button("Folder", ImVec2(70, 0))) {
                    hub::RevealInExplorer(fs::path(proj.path));
                }
                ImGui::EndDisabled();

                ImGui::SameLine();
                if (ImGui::Button("Remove", ImVec2(72, 0))) {
                    removeIdx = static_cast<int>(i);
                }

                ImGui::EndChild();
                ImGui::PopStyleColor();
                ImGui::PopID();
                ImGui::Spacing();
            }

            if (launchEditorIdx >= 0) {
                std::string err;
                hub::LaunchCommand cmd;
                const std::size_t idx = static_cast<std::size_t>(launchEditorIdx);
                const std::string pName = st.model.projects()[idx].name;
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

    void DrawInstallsTab(HubUiState& st, ImFont* headingFont) {
        if (headingFont) ImGui::PushFont(headingFont);
        ImGui::TextUnformatted("Engine Installs");
        if (headingFont) ImGui::PopFont();

        ImGui::SameLine();
        const float avail = ImGui::GetContentRegionAvail().x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, avail - 332.0f));
        if (ImGui::Button("Rescan Local Builds", ImVec2(158, 0))) {
            const int n = st.model.DiscoverLocalInstalls(st.exeDir, st.repoRoot);
            st.saveConfig();
            st.setStatus("Discovered " + std::to_string(n) + " local engine install(s).");
        }
        ImGui::SameLine();
        if (AccentButton("+ Add Install...", ImVec2(162, 0))) {
            st.openAddInstallModal = true;
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        ImGui::BeginChild("InstallsScroll", ImVec2(0, 0), false);
        if (st.model.installs().empty()) {
            ImGui::TextColored(kMuted, "No Cat Splat Engine builds found yet. Click '+ Add Install...' to locate Editor.exe.");
        } else {
            std::string removeId;
            std::string defaultId;

            for (std::size_t i = 0; i < st.model.installs().size(); ++i) {
                const auto& inst = st.model.installs()[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, kPanel);
                ImGui::BeginChild("InstallCard", ImVec2(0, 118), true);

                if (headingFont) ImGui::PushFont(headingFont);
                ImGui::TextUnformatted(inst.name.c_str());
                if (headingFont) ImGui::PopFont();

                if (inst.isDefault) {
                    ImGui::SameLine();
                    DrawPill("DEFAULT", kAccent);
                }
                ImGui::SameLine();
                DrawPill(inst.autoDetected ? "Auto-detected" : "Custom", kMuted);

                ImGui::TextColored(kMuted, "%s", inst.binDir.c_str());

                ImGui::Spacing();
                DrawPill(inst.hasVulkan ? "Vulkan RT + Slang" : "OpenGL Only",
                         inst.hasVulkan ? kGreen : kMuted);
                ImGui::SameLine();
                DrawPill(inst.hasCSharp ? "C# CoreCLR" : "Lua Scripting",
                         inst.hasCSharp ? kBlue : kMuted);
                ImGui::SameLine();
                DrawPill(!inst.playerExe.empty() ? "Player Built" : "No Player",
                         !inst.playerExe.empty() ? kGreen : kMuted);

                const float rightEdge = ImGui::GetWindowContentRegionMax().x;
                const float actionsW = 105.0f + 108.0f + 74.0f + 74.0f + 30.0f;
                ImGui::SameLine();
                if (ImGui::GetCursorPosX() + actionsW < rightEdge) {
                    ImGui::SetCursorPosX(rightEdge - actionsW);
                }

                if (!inst.isDefault) {
                    if (ImGui::Button("Set Default", ImVec2(105, 0))) {
                        defaultId = inst.id;
                    }
                } else {
                    ImGui::BeginDisabled(true);
                    ImGui::Button("Default", ImVec2(105, 0));
                    ImGui::EndDisabled();
                }
                ImGui::SameLine();
                if (AccentButton("Open Demo", ImVec2(108, 0))) {
                    st.launchDemoWorkspace(inst, inst.hasVulkan ? "--vulkan" : "--opengl");
                }
                ImGui::SameLine();
                if (ImGui::Button("Folder", ImVec2(74, 0))) {
                    hub::RevealInExplorer(fs::path(inst.binDir));
                }
                ImGui::SameLine();
                if (ImGui::Button("Remove", ImVec2(74, 0))) {
                    removeId = inst.id;
                }

                ImGui::EndChild();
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
#ifdef __APPLE__
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#endif

    GLFWwindow* window = glfwCreateWindow(1160, 720, "Cat Splat Hub", nullptr, nullptr);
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

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr; // fixed layout, no stray imgui.ini

    ImGui::StyleColorsDark();
    ApplyHubTheme(ImGui::GetStyle());

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    // Initialize Hub state
    HubUiState st;
    st.exeDir     = hub::CurrentExecutableDirectory();
    st.configPath = hub::HubModel::DefaultConfigPath();
#ifdef CSE_BUILD_SOURCE_DIR
    st.repoRoot   = fs::path(CSE_BUILD_SOURCE_DIR);
#endif

    // Load crisp font if staged next to Launcher.exe
    ImFont* headingFont = nullptr;
    {
        std::error_code ec;
        const fs::path fontPath = st.exeDir / "Exported" / "Fonts" / "JetBrainsMono-Regular.ttf";
        if (fs::is_regular_file(fontPath, ec)) {
            io.Fonts->AddFontFromFileTTF(fontPath.string().c_str(), 15.5f);
            headingFont = io.Fonts->AddFontFromFileTTF(fontPath.string().c_str(), 21.0f);
        }
    }

    st.model.Load(st.configPath);
    const int found = st.model.DiscoverLocalInstalls(st.exeDir, st.repoRoot);
    st.saveConfig();
    st.setStatus("Ready - " + std::to_string(found) + " engine install(s) detected, " +
                 std::to_string(st.model.projects().size()) + " project(s) registered.");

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
        ImGui::Begin("##HubRoot", nullptr, kRootFlags);
        ImGui::PopStyleVar();

        const float statusBarH = 30.0f;
        const float bodyH      = vp->WorkSize.y - statusBarH;
        const float sidebarW   = 236.0f;

        // ---- Left Navigation Rail ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kSidebar);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16, 18));
        ImGui::BeginChild("Sidebar", ImVec2(sidebarW, bodyH), true);

        if (headingFont) ImGui::PushFont(headingFont);
        ImGui::TextColored(kAccent, "CAT SPLAT");
        if (headingFont) ImGui::PopFont();
        ImGui::TextColored(kMuted, "Engine Hub v2.0");

        ImGui::Spacing();
        ImGui::Spacing();

        if (AccentButton("+ New Project", ImVec2(-1, 36))) {
            st.openNewProjectModal = true;
        }
        if (ImGui::Button("Add Existing...", ImVec2(-1, 32))) {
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

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        auto navButton = [&](const char* label, HubTab tab, std::size_t count) {
            const bool active = (st.activeTab == tab);
            char full[64];
            std::snprintf(full, sizeof(full), "%s  (%zu)", label, count);
            ImGui::PushStyleColor(ImGuiCol_Button,
                                  active ? mixColor(kRaised, kAccent, 0.25f) : ImVec4(0, 0, 0, 0));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mixColor(kRaised, kAccent, 0.22f));
            ImGui::PushStyleColor(ImGuiCol_Text, active ? kAccent : kText);
            if (ImGui::Button(full, ImVec2(-1, 36))) {
                st.activeTab = tab;
            }
            ImGui::PopStyleColor(3);
        };

        navButton("Projects", HubTab::Projects, st.model.projects().size());
        navButton("Installs", HubTab::Installs, st.model.installs().size());

        // Bottom quick-launch default workspace
        ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 16.0f, bodyH - 118.0f));
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextColored(kMuted, "Default Workspace");
        if (const auto* def = st.model.DefaultInstall()) {
            if (ImGui::Button("Launch Vulkan RT", ImVec2(-1, 30))) {
                st.launchDemoWorkspace(*def, "--vulkan");
            }
            if (ImGui::Button("Launch OpenGL", ImVec2(-1, 30))) {
                st.launchDemoWorkspace(*def, "--opengl");
            }
        } else {
            ImGui::TextColored(kRed, "No install found");
        }

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        // ---- Main Content Area ----
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kBg);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22, 18));
        ImGui::BeginChild("MainContent", ImVec2(0, bodyH), false);

        if (st.activeTab == HubTab::Projects) {
            DrawProjectsTab(st, headingFont);
        } else {
            DrawInstallsTab(st, headingFont);
        }

        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        // ---- Status Bar ----
        ImGui::PushStyleColor(ImGuiCol_ChildBg, kSidebar);
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14, 6));
        ImGui::BeginChild("StatusBar", ImVec2(0, statusBarH), true, ImGuiWindowFlags_NoScrollbar);
        ImGui::TextColored(st.statusIsError ? kRed : kMuted, "%s", st.statusMessage.c_str());
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();

        DrawNewProjectModal(st, headingFont);
        DrawAddExistingProjectModal(st);
        DrawAddCustomInstallModal(st);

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
