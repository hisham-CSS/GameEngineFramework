#include "AssetBrowserPanel.h"
#include "SceneHierarchyPanel.h"
#include "../OsShell.h"
#include "imgui.h"
#include "Engine.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <vector>

using MyCoreEngine::AssetIndex;

namespace {

    std::string toLowerCopy(std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    bool containsCI(const std::string& haystack, const char* needle) {
        if (!needle || !*needle) return true;
        const std::string h = toLowerCopy(haystack);
        const std::string n = toLowerCopy(needle);
        return h.find(n) != std::string::npos;
    }

    bool isSameOrUnder(const std::string& path, const std::string& dir) {
        if (path == dir) return true;
        return path.size() > dir.size() &&
               path.compare(0, dir.size(), dir) == 0 &&
               path[dir.size()] == '/';
    }

    struct BadgeStyle {
        const char* tag;
        const char* typeName;
        ImU32       bgColor;
        ImU32       textColor;
    };

    BadgeStyle badgeFor(bool isDir, int assetKind, const std::string& ext) {
        if (isDir) {
            return { "DIR", "Folder", IM_COL32(62, 74, 94, 255), IM_COL32(238, 200, 110, 255) };
        }
        if (ext == ".cs") {
            return { "C#", "C# Script", IM_COL32(36, 98, 62, 255), IM_COL32(140, 245, 175, 255) };
        }
        if (ext == ".csscript") {
            return { "C#*", "C# Binding", IM_COL32(36, 86, 78, 255), IM_COL32(130, 235, 220, 255) };
        }
        if (ext == ".csproj" || ext == ".sln") {
            return { "NET", ".NET Project", IM_COL32(68, 52, 115, 255), IM_COL32(195, 165, 255, 255) };
        }
        if (ext == ".wasm" || ext == ".wat") {
            return { "WASM", "WebAssembly", IM_COL32(92, 54, 132, 255), IM_COL32(215, 165, 255, 255) };
        }
        if (ext == ".slang" || assetKind == static_cast<int>(AssetIndex::Kind::Shader)) {
            return { "SHD", "Shader", IM_COL32(118, 68, 36, 255), IM_COL32(255, 195, 125, 255) };
        }
        if (ext == ".prefab") {
            return { "PFB", "Prefab", IM_COL32(42, 92, 122, 255), IM_COL32(140, 220, 255, 255) };
        }
        if (ext == ".mat") {
            return { "MAT", "Material", IM_COL32(110, 48, 86, 255), IM_COL32(255, 160, 215, 255) };
        }
        if (ext == ".cxml" || ext == ".cstyle") {
            return { "UI", "UI Document", IM_COL32(48, 96, 108, 255), IM_COL32(145, 235, 240, 255) };
        }
        if (assetKind == static_cast<int>(AssetIndex::Kind::Model)) {
            return { "3D", "3D Model", IM_COL32(118, 82, 34, 255), IM_COL32(255, 210, 120, 255) };
        }
        if (assetKind == static_cast<int>(AssetIndex::Kind::SceneJson)) {
            return { "SCN", "Scene", IM_COL32(124, 58, 44, 255), IM_COL32(255, 175, 145, 255) };
        }
        if (assetKind == static_cast<int>(AssetIndex::Kind::Texture)) {
            return { "TEX", "Texture", IM_COL32(96, 52, 92, 255), IM_COL32(240, 175, 235, 255) };
        }
        if (ext == ".json") {
            return { "JSON", "JSON Data", IM_COL32(72, 76, 86, 255), IM_COL32(215, 215, 185, 255) };
        }
        return { "FILE", "File", IM_COL32(58, 62, 72, 255), IM_COL32(195, 200, 210, 255) };
    }

    bool isTextOrScriptExt(const std::string& ext) {
        return ext == ".cs" || ext == ".csscript" || ext == ".slang" ||
               ext == ".vert" || ext == ".frag" || ext == ".glsl" || ext == ".hlsl" ||
               ext == ".json" || ext == ".cxml" || ext == ".cstyle" || ext == ".txt" ||
               ext == ".md" || ext == ".csproj" || ext == ".sln" || ext == ".wat" ||
               ext == ".prefab" || ext == ".mat";
    }

    bool isAttachableScriptExt(const std::string& ext) {
        return ext == ".cs" || ext == ".csscript" || ext == ".wasm" || ext == ".wat";
    }

    // Normalizes a browsed script path into the value stored on ScriptComponent::path:
    //  - .cs files -> clean filename ("NewBehaviour.cs"), resolved via CoreCLR defaultAssemblyPath
    //  - Exported/Scripts/foo.wasm -> "foo.wasm" (relative to scriptDirectory)
    std::string scriptComponentPathFor(const std::string& relPath, const std::string& fileName, const std::string& ext) {
        if (ext == ".cs") return fileName;
        const std::string prefix = "Exported/Scripts/";
        if (relPath.rfind(prefix, 0) == 0) return relPath.substr(prefix.size());
        return relPath;
    }

    std::string formatSize(uintmax_t bytes) {
        char buf[32];
        if (bytes < 1024) {
            std::snprintf(buf, sizeof(buf), "%llu B", (unsigned long long)bytes);
        } else if (bytes < 1024 * 1024) {
            std::snprintf(buf, sizeof(buf), "%.1f KB", bytes / 1024.0);
        } else {
            std::snprintf(buf, sizeof(buf), "%.2f MB", bytes / (1024.0 * 1024.0));
        }
        return buf;
    }

} // namespace

void AssetBrowserPanel::SetSourceRoot(const std::filesystem::path& root) {
    if (sourceRoot_ != root) {
        sourceRoot_ = root;
        scriptTreeDirty_ = true;
    }
}

std::string AssetBrowserPanel::ActiveAssetsDirectory() const {
    if (activeRoot_ == RootMode::Assets && !selectedDir_.empty()) {
        return selectedDir_;
    }
    return "Exported/Prefabs";
}

void AssetBrowserPanel::rebuildScriptTree_() {
    namespace fs = std::filesystem;
    scriptTreeDirty_ = false;
    scriptRoot_ = ScriptDirNode{};
    scriptRoot_.name = "C# Scripts (Scripting)";
    scriptRoot_.relPath = "Scripting";

    const fs::path base = sourceRoot_.empty() ? fs::current_path() : sourceRoot_;
    const fs::path rootDir = base / "Scripting";
    scriptRoot_.fullPath = rootDir;

    std::error_code ec;
    if (!fs::is_directory(rootDir, ec)) return;

    auto walk = [&](auto&& self, ScriptDirNode& node) -> void {
        std::error_code itEc;
        for (const auto& entry : fs::directory_iterator(node.fullPath, itEc)) {
            const std::string name = entry.path().filename().string();
            if (name.empty() || name[0] == '.') continue;
            if (entry.is_directory(itEc)) {
                // Hide .NET build intermediates from the Project browser
                if (name == "bin" || name == "obj") continue;
                ScriptDirNode sub;
                sub.name = name;
                sub.relPath = node.relPath + "/" + name;
                sub.fullPath = entry.path();
                self(self, sub);
                node.subdirs.push_back(std::move(sub));
            } else if (entry.is_regular_file(itEc)) {
                FileEntry fe;
                fe.name = name;
                fe.relPath = node.relPath + "/" + name;
                fe.fullPath = entry.path();
                fe.isDir = false;
                fe.sizeBytes = entry.file_size(itEc);
                fe.extLower = toLowerCopy(entry.path().extension().string());
                node.files.push_back(std::move(fe));
            }
        }
        std::sort(node.subdirs.begin(), node.subdirs.end(),
                  [](const ScriptDirNode& a, const ScriptDirNode& b) { return a.name < b.name; });
        std::sort(node.files.begin(), node.files.end(),
                  [](const FileEntry& a, const FileEntry& b) { return a.name < b.name; });
    };
    walk(walk, scriptRoot_);
}

const AssetBrowserPanel::ScriptDirNode* AssetBrowserPanel::findScriptDir_(
    const ScriptDirNode& node, const std::string& relPath) const {
    if (node.relPath == relPath) return &node;
    for (const auto& sub : node.subdirs) {
        if (const auto* found = findScriptDir_(sub, relPath)) return found;
    }
    return nullptr;
}

void AssetBrowserPanel::navigateTo_(RootMode mode, const std::string& relPath) {
    activeRoot_ = mode;
    selectedDir_ = relPath;
    revealSelection_ = true;
}

void AssetBrowserPanel::drawBreadcrumbs_() {
    const std::string& sel = selectedDir_;
    size_t start = 0;
    bool first = true;
    while (start < sel.size()) {
        size_t slash = sel.find('/', start);
        if (slash == std::string::npos) slash = sel.size();
        const std::string segment = sel.substr(start, slash - start);
        const std::string upToHere = sel.substr(0, slash);

        if (!first) {
            ImGui::SameLine(0.f, 2.f);
            ImGui::TextDisabled(">");
            ImGui::SameLine(0.f, 2.f);
        }
        first = false;

        ImGui::PushID(static_cast<int>(start));
        if (upToHere == sel) {
            ImGui::TextUnformatted(segment.c_str());
        } else if (ImGui::SmallButton(segment.c_str())) {
            navigateTo_(activeRoot_, upToHere);
        }
        ImGui::PopID();
        start = slash + 1;
    }
}

void AssetBrowserPanel::drawAssetFolderTree_(const void* nodePtr, bool isRoot,
                                             bool playing, AssetBrowserActions& actions) {
    const auto& node = *static_cast<const AssetIndex::Node*>(nodePtr);

    bool hasSubdirs = false;
    for (const auto& c : node.children) {
        if (c.kind == AssetIndex::Kind::Directory) { hasSubdirs = true; break; }
    }

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                               ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (!hasSubdirs) flags |= ImGuiTreeNodeFlags_Leaf;
    if (activeRoot_ == RootMode::Assets && node.relPath == selectedDir_) flags |= ImGuiTreeNodeFlags_Selected;
    if (isRoot) flags |= ImGuiTreeNodeFlags_DefaultOpen;

    if (revealSelection_ && activeRoot_ == RootMode::Assets &&
        node.relPath != selectedDir_ && isSameOrUnder(selectedDir_, node.relPath)) {
        ImGui::SetNextItemOpen(true);
    }

    const char* label = isRoot ? "Assets (Exported)" : node.name.c_str();
    const bool open = ImGui::TreeNodeEx(node.relPath.c_str(), flags, "%s", label);
    if (revealSelection_ && activeRoot_ == RootMode::Assets && node.relPath == selectedDir_) {
        ImGui::SetScrollHereY();
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        activeRoot_ = RootMode::Assets;
        selectedDir_ = node.relPath;
    }
    if (!playing && ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(SceneHierarchyPanel::kEntityPayload)) {
            actions.createPrefabEntity = *static_cast<const entt::entity*>(pl->Data);
            actions.createPrefabDir = node.relPath;
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Open in File Explorer")) {
            editor::RevealInFileExplorer(node.relPath);
        }
        if (ImGui::MenuItem("Copy Path")) ImGui::SetClipboardText(node.relPath.c_str());
        ImGui::EndPopup();
    }
    if (open) {
        for (const auto& c : node.children) {
            if (c.kind == AssetIndex::Kind::Directory) drawAssetFolderTree_(&c, false, playing, actions);
        }
        ImGui::TreePop();
    }
}

void AssetBrowserPanel::drawScriptFolderTree_(const ScriptDirNode& node, bool isRoot) {
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                               ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (node.subdirs.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    if (activeRoot_ == RootMode::Scripting && node.relPath == selectedDir_) flags |= ImGuiTreeNodeFlags_Selected;
    if (isRoot) flags |= ImGuiTreeNodeFlags_DefaultOpen;

    if (revealSelection_ && activeRoot_ == RootMode::Scripting &&
        node.relPath != selectedDir_ && isSameOrUnder(selectedDir_, node.relPath)) {
        ImGui::SetNextItemOpen(true);
    }

    const bool open = ImGui::TreeNodeEx(node.relPath.c_str(), flags, "%s", node.name.c_str());
    if (revealSelection_ && activeRoot_ == RootMode::Scripting && node.relPath == selectedDir_) {
        ImGui::SetScrollHereY();
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        activeRoot_ = RootMode::Scripting;
        selectedDir_ = node.relPath;
    }
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Open in File Explorer")) {
            editor::RevealInFileExplorer(node.fullPath);
        }
        if (ImGui::MenuItem("Copy Path")) ImGui::SetClipboardText(node.fullPath.string().c_str());
        ImGui::EndPopup();
    }
    if (open) {
        for (const auto& sub : node.subdirs) drawScriptFolderTree_(sub, false);
        ImGui::TreePop();
    }
}

void AssetBrowserPanel::handleEntryDoubleClick_(const FileEntry& entry, bool playing,
                                                AssetBrowserActions& actions) {
    if (entry.isDir) {
        navigateTo_(activeRoot_, entry.relPath);
        return;
    }
    if (activeRoot_ == RootMode::Assets) {
        if (entry.extLower == ".prefab") {
            if (!playing) actions.spawnPrefab = entry.relPath;
            return;
        }
        if (entry.assetKind == static_cast<int>(AssetIndex::Kind::Model)) {
            actions.spawnModel = entry.relPath;
            return;
        }
        if (entry.assetKind == static_cast<int>(AssetIndex::Kind::SceneJson)) {
            if (!playing) actions.loadScene = entry.relPath;
            return;
        }
    }
    if (isTextOrScriptExt(entry.extLower)) {
        const auto resolved = editor::ResolveScriptSourcePath(entry.fullPath, sourceRoot_);
        editor::OpenInExternalEditor(resolved);
        return;
    }
    editor::OpenInExternalEditor(entry.fullPath);
}

void AssetBrowserPanel::drawEntryContextMenu_(const FileEntry& entry,
                                              entt::registry& reg,
                                              entt::entity selected,
                                              bool playing,
                                              AssetBrowserActions& actions) {
    if (!ImGui::BeginPopupContextItem()) return;

    if (entry.isDir) {
        if (ImGui::MenuItem("Open Folder")) navigateTo_(activeRoot_, entry.relPath);
        if (ImGui::MenuItem("Show in File Explorer")) editor::RevealInFileExplorer(entry.fullPath);
        if (ImGui::MenuItem("Copy Path")) ImGui::SetClipboardText(entry.fullPath.string().c_str());
        ImGui::EndPopup();
        return;
    }

    if (isAttachableScriptExt(entry.extLower)) {
        const bool canAttach = reg.valid(selected);
        if (ImGui::MenuItem("Attach to Selected Entity", nullptr, false, canAttach)) {
            actions.attachScript = scriptComponentPathFor(entry.relPath, entry.name, entry.extLower);
        }
        ImGui::Separator();
    }
    if (entry.extLower == ".csscript") {
        const auto csSrc = editor::ResolveScriptSourcePath(entry.fullPath, sourceRoot_);
        if (csSrc != entry.fullPath && ImGui::MenuItem("Open C# Source (.cs) in Editor")) {
            editor::OpenInExternalEditor(csSrc);
        }
    }
    if (isTextOrScriptExt(entry.extLower)) {
        const auto resolved = editor::ResolveScriptSourcePath(entry.fullPath, sourceRoot_);
        if (ImGui::MenuItem("Open in Code Editor")) {
            editor::OpenInExternalEditor(resolved);
        }
    } else {
        if (ImGui::MenuItem("Open with Default App")) {
            editor::OpenInExternalEditor(entry.fullPath);
        }
    }
    if (ImGui::MenuItem("Show in File Explorer")) {
        const auto resolved = isTextOrScriptExt(entry.extLower)
            ? editor::ResolveScriptSourcePath(entry.fullPath, sourceRoot_)
            : entry.fullPath;
        editor::RevealInFileExplorer(resolved);
    }

    if (activeRoot_ == RootMode::Assets) {
        if (entry.extLower == ".prefab") {
            ImGui::Separator();
            if (ImGui::MenuItem("Instantiate in Scene", nullptr, false, !playing)) {
                actions.spawnPrefab = entry.relPath;
            }
        } else if (entry.assetKind == static_cast<int>(AssetIndex::Kind::Model)) {
            ImGui::Separator();
            if (ImGui::MenuItem("Spawn in Scene")) actions.spawnModel = entry.relPath;
            const bool canAssign = reg.valid(selected);
            if (ImGui::MenuItem("Assign to Selected Entity", nullptr, false, canAssign)) {
                actions.assignModel = entry.relPath;
            }
        } else if (entry.assetKind == static_cast<int>(AssetIndex::Kind::SceneJson)) {
            ImGui::Separator();
            if (ImGui::MenuItem("Load Scene", nullptr, false, !playing)) {
                actions.loadScene = entry.relPath;
            }
            if (ImGui::MenuItem("Set as Startup Scene")) actions.setStartup = entry.relPath;
        }
    }

    ImGui::Separator();
    if (ImGui::MenuItem("Copy Relative Path")) ImGui::SetClipboardText(entry.relPath.c_str());
    if (ImGui::MenuItem("Copy Full Path"))     ImGui::SetClipboardText(entry.fullPath.string().c_str());
    ImGui::EndPopup();
}

void AssetBrowserPanel::drawContentsList_(const std::vector<FileEntry>& entries,
                                          entt::registry& reg,
                                          entt::entity selected,
                                          bool playing,
                                          AssetBrowserActions& actions) {
    if (entries.empty()) {
        ImGui::TextDisabled("(empty folder)");
        return;
    }

    const ImGuiTableFlags tflags = ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable |
                                   ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollY;
    if (ImGui::BeginTable("##asset_list_tbl", 3, tflags)) {
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 96.0f);
        ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 76.0f);
        ImGui::TableHeadersRow();

        for (const auto& e : entries) {
            ImGui::TableNextRow();
            ImGui::PushID(e.relPath.c_str());
            const BadgeStyle bs = badgeFor(e.isDir, e.assetKind, e.extLower);

            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, bs.textColor);
            ImGui::Text("[%s]", bs.tag);
            ImGui::PopStyleColor();
            ImGui::SameLine(0.f, 6.f);

            const bool isSelected = (e.relPath == selectedAsset_);
            ImGui::Selectable(e.name.c_str(), isSelected,
                              ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick);

            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
                pressedItemPath_ = e.relPath;
            }
            const bool hovered = ImGui::IsItemHovered();
            const bool dbl = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
            const float dragDistSq = ImGui::GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Left];
            // Only switch the Inspector to the asset view on mouse-up when the
            // user performed a clean click (not a drag-and-drop), so dragging a
            // script or model onto the selected entity's Inspector works smoothly.
            if (!dbl && !e.isDir && hovered &&
                ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                pressedItemPath_ == e.relPath &&
                dragDistSq < 16.0f &&
                ImGui::GetDragDropPayload() == nullptr) {
                selectedAsset_ = e.relPath;
                if (activeRoot_ == RootMode::Assets) actions.assetClicked = true;
            }
            if (dbl) handleEntryDoubleClick_(e, playing, actions);

            if (activeRoot_ == RootMode::Assets &&
                e.assetKind == static_cast<int>(AssetIndex::Kind::Model) &&
                ImGui::BeginDragDropSource()) {
                char payload[260] = {};
                std::snprintf(payload, sizeof(payload), "%s", e.relPath.c_str());
                ImGui::SetDragDropPayload(kAssetPayload, payload, sizeof(payload));
                ImGui::Text("Spawn %s", e.name.c_str());
                ImGui::EndDragDropSource();
            } else if (activeRoot_ == RootMode::Assets && !e.isDir && e.extLower == ".prefab" &&
                       ImGui::BeginDragDropSource()) {
                char payload[260] = {};
                std::snprintf(payload, sizeof(payload), "%s", e.relPath.c_str());
                ImGui::SetDragDropPayload(kPrefabPayload, payload, sizeof(payload));
                ImGui::Text("Instantiate Prefab: %s", e.name.c_str());
                ImGui::EndDragDropSource();
            } else if (!e.isDir && isAttachableScriptExt(e.extLower) && ImGui::BeginDragDropSource()) {
                const std::string sp = scriptComponentPathFor(e.relPath, e.name, e.extLower);
                char payload[260] = {};
                std::snprintf(payload, sizeof(payload), "%s", sp.c_str());
                ImGui::SetDragDropPayload(kScriptPayload, payload, sizeof(payload));
                ImGui::Text("Attach Script: %s", e.name.c_str());
                ImGui::EndDragDropSource();
            }
            if (activeRoot_ == RootMode::Assets && e.isDir && !playing && ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(SceneHierarchyPanel::kEntityPayload)) {
                    actions.createPrefabEntity = *static_cast<const entt::entity*>(pl->Data);
                    actions.createPrefabDir = e.relPath;
                }
                ImGui::EndDragDropTarget();
            }

            drawEntryContextMenu_(e, reg, selected, playing, actions);

            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", bs.typeName);

            ImGui::TableNextColumn();
            if (e.isDir) ImGui::TextDisabled("--");
            else ImGui::TextDisabled("%s", formatSize(e.sizeBytes).c_str());

            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

void AssetBrowserPanel::drawContentsIcons_(const std::vector<FileEntry>& entries,
                                           entt::registry& reg,
                                           entt::entity selected,
                                           bool playing,
                                           AssetBrowserActions& actions) {
    if (entries.empty()) {
        ImGui::TextDisabled("(empty folder)");
        return;
    }

    const float pad = 10.0f;
    const float cellW = iconSize_ + pad;
    const float availW = ImGui::GetContentRegionAvail().x;
    const int cols = std::max(1, static_cast<int>(availW / cellW));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    int col = 0;
    for (const auto& e : entries) {
        if (col > 0) ImGui::SameLine(0.f, pad);
        ImGui::PushID(e.relPath.c_str());

        const BadgeStyle bs = badgeFor(e.isDir, e.assetKind, e.extLower);
        const bool isSelected = (e.relPath == selectedAsset_);
        const float tileH = iconSize_ * 0.72f;
        const float cardH = tileH + 34.0f;

        ImGui::BeginGroup();
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 p1(p0.x + iconSize_, p0.y + cardH);

        ImGui::InvisibleButton("##tile", ImVec2(iconSize_, cardH));
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
            pressedItemPath_ = e.relPath;
        }
        const bool hovered = ImGui::IsItemHovered();
        const bool dbl = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
        const float dragDistSq = ImGui::GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Left];
        // Fire asset selection on mouse-up (clean click only, not drag-and-drop)
        // so dragging a script onto the selected entity's Inspector never hijacks it.
        if (!dbl && !e.isDir && hovered &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
            pressedItemPath_ == e.relPath &&
            dragDistSq < 16.0f &&
            ImGui::GetDragDropPayload() == nullptr) {
            selectedAsset_ = e.relPath;
            if (activeRoot_ == RootMode::Assets) actions.assetClicked = true;
        }
        if (dbl) handleEntryDoubleClick_(e, playing, actions);

        if (activeRoot_ == RootMode::Assets &&
            e.assetKind == static_cast<int>(AssetIndex::Kind::Model) &&
            ImGui::BeginDragDropSource()) {
            char payload[260] = {};
            std::snprintf(payload, sizeof(payload), "%s", e.relPath.c_str());
            ImGui::SetDragDropPayload(kAssetPayload, payload, sizeof(payload));
            ImGui::Text("Spawn %s", e.name.c_str());
            ImGui::EndDragDropSource();
        } else if (activeRoot_ == RootMode::Assets && !e.isDir && e.extLower == ".prefab" &&
                   ImGui::BeginDragDropSource()) {
            char payload[260] = {};
            std::snprintf(payload, sizeof(payload), "%s", e.relPath.c_str());
            ImGui::SetDragDropPayload(kPrefabPayload, payload, sizeof(payload));
            ImGui::Text("Instantiate Prefab: %s", e.name.c_str());
            ImGui::EndDragDropSource();
        } else if (!e.isDir && isAttachableScriptExt(e.extLower) && ImGui::BeginDragDropSource()) {
            const std::string sp = scriptComponentPathFor(e.relPath, e.name, e.extLower);
            char payload[260] = {};
            std::snprintf(payload, sizeof(payload), "%s", sp.c_str());
            ImGui::SetDragDropPayload(kScriptPayload, payload, sizeof(payload));
            ImGui::Text("Attach Script: %s", e.name.c_str());
            ImGui::EndDragDropSource();
        }
        if (activeRoot_ == RootMode::Assets && e.isDir && !playing && ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(SceneHierarchyPanel::kEntityPayload)) {
                actions.createPrefabEntity = *static_cast<const entt::entity*>(pl->Data);
                actions.createPrefabDir = e.relPath;
            }
            ImGui::EndDragDropTarget();
        }
        drawEntryContextMenu_(e, reg, selected, playing, actions);

        // Card background + hover/selection outline
        const ImU32 cardBg = isSelected ? IM_COL32(58, 72, 96, 255)
                           : hovered    ? IM_COL32(44, 50, 62, 255)
                                        : IM_COL32(30, 34, 42, 220);
        dl->AddRectFilled(p0, p1, cardBg, 6.0f);
        if (isSelected || hovered) {
            const ImU32 border = isSelected ? IM_COL32(241, 161, 64, 255) : IM_COL32(110, 125, 148, 200);
            dl->AddRect(p0, p1, border, 6.0f, 0, isSelected ? 2.0f : 1.0f);
        }

        // Colored badge icon box inside the card
        const ImVec2 b0(p0.x + 8.f, p0.y + 6.f);
        const ImVec2 b1(p0.x + iconSize_ - 8.f, p0.y + tileH - 2.f);
        dl->AddRectFilled(b0, b1, bs.bgColor, 5.0f);
        const ImVec2 tagSz = ImGui::CalcTextSize(bs.tag);
        dl->AddText(ImVec2((b0.x + b1.x - tagSz.x) * 0.5f, (b0.y + b1.y - tagSz.y) * 0.5f),
                    bs.textColor, bs.tag);

        // Truncated filename centered at bottom of card
        std::string display = e.name;
        const float maxTextW = iconSize_ - 8.0f;
        if (ImGui::CalcTextSize(display.c_str()).x > maxTextW && display.size() > 6) {
            while (display.size() > 4 && ImGui::CalcTextSize((display + "...").c_str()).x > maxTextW) {
                display.pop_back();
            }
            display += "...";
        }
        const ImVec2 txtSz = ImGui::CalcTextSize(display.c_str());
        dl->AddText(ImVec2(p0.x + (iconSize_ - txtSz.x) * 0.5f, p0.y + tileH + 7.0f),
                    IM_COL32(220, 225, 232, 255), display.c_str());

        if (hovered) {
            ImGui::SetTooltip("%s\n%s%s",
                              e.name.c_str(),
                              bs.typeName,
                              e.isDir ? "" : ("\n" + formatSize(e.sizeBytes) + "\nDouble-click to open").c_str());
        }

        ImGui::EndGroup();
        ImGui::PopID();

        if (++col >= cols) col = 0;
    }
}

AssetBrowserActions AssetBrowserPanel::Draw(entt::registry& reg, entt::entity selected,
                                            AssetIndex& index, bool playing,
                                            int loadingCount, bool validating,
                                            bool* pOpen) {
    AssetBrowserActions actions;

    if (scriptTreeDirty_) rebuildScriptTree_();
    if (selectedDir_.empty()) {
        activeRoot_ = RootMode::Assets;
        selectedDir_ = index.root().relPath;
    }

    ImGui::SetNextWindowSize(ImVec2(640, 380), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Assets", pOpen)) {
        // Resolve current directory under the active root
        const AssetIndex::Node* assetDir = nullptr;
        const ScriptDirNode*    scriptDir = nullptr;
        std::filesystem::path   activeFullPath;

        if (activeRoot_ == RootMode::Assets) {
            assetDir = index.find(selectedDir_);
            while (!assetDir || assetDir->kind != AssetIndex::Kind::Directory) {
                const size_t slash = selectedDir_.find_last_of('/');
                if (slash == std::string::npos) {
                    selectedDir_ = index.root().relPath;
                    assetDir = &index.root();
                    break;
                }
                selectedDir_.resize(slash);
                assetDir = index.find(selectedDir_);
            }
            activeFullPath = std::filesystem::path(selectedDir_);
        } else {
            scriptDir = findScriptDir_(scriptRoot_, selectedDir_);
            if (!scriptDir) {
                selectedDir_ = scriptRoot_.relPath;
                scriptDir = &scriptRoot_;
            }
            activeFullPath = scriptDir->fullPath;
        }

        // ---- Top Toolbar: Up, + New, Refresh, Open in Explorer, View Toggle, Search ----
        const bool canGoUp = (selectedDir_.find('/') != std::string::npos);
        ImGui::BeginDisabled(!canGoUp);
        if (ImGui::SmallButton("Up")) {
            const size_t slash = selectedDir_.find_last_of('/');
            if (slash != std::string::npos) navigateTo_(activeRoot_, selectedDir_.substr(0, slash));
        }
        ImGui::EndDisabled();

        ImGui::SameLine(0.f, 4.f);
        if (ImGui::SmallButton("+ New")) ImGui::OpenPopup("##new_asset_menu");
        if (ImGui::BeginPopup("##new_asset_menu")) {
            if (ImGui::MenuItem("Prefab from Selected Entity", "Ctrl+Shift+P", false,
                                !playing && reg.valid(selected))) {
                actions.createPrefabEntity = selected;
                actions.createPrefabDir = ActiveAssetsDirectory();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("C# Behaviour (.cs)...")) openNewCsPopup_ = true;
            if (ImGui::MenuItem("New Folder..."))         openNewFolderPopup_ = true;
            ImGui::EndPopup();
        }

        ImGui::SameLine(0.f, 4.f);
        if (ImGui::SmallButton("Build C#")) {
            actions.rebuildCSharp = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Compile & hot-reload C# scripts (dotnet build)");

        ImGui::SameLine(0.f, 4.f);
        if (ImGui::SmallButton("Refresh")) {
            index.forceRescan();
            scriptTreeDirty_ = true;
            fileSizeCache_.clear();
        }
        ImGui::SameLine(0.f, 4.f);
        if (ImGui::SmallButton("Explorer")) {
            editor::RevealInFileExplorer(activeFullPath);
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Open current folder in File Explorer");

        ImGui::SameLine(0.f, 4.f);
        ImGui::BeginDisabled(validating);
        if (ImGui::SmallButton("Validate")) actions.validateRequested = true;
        ImGui::EndDisabled();

        ImGui::SameLine(0.f, 10.f);
        if (ImGui::SmallButton(viewMode_ == ViewMode::Icons ? "Icons" : "List")) {
            viewMode_ = (viewMode_ == ViewMode::Icons) ? ViewMode::List : ViewMode::Icons;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Toggle between Icon Grid View and List Table View");

        if (viewMode_ == ViewMode::Icons) {
            ImGui::SameLine(0.f, 6.f);
            ImGui::SetNextItemWidth(70.f);
            ImGui::SliderFloat("##iconsz", &iconSize_, 64.0f, 128.0f, "");
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Icon size");
        }

        ImGui::SameLine(0.f, 8.f);
        ImGui::SetNextItemWidth(150.f);
        ImGui::InputTextWithHint("##asset_search", "Search...", searchBuf_, sizeof(searchBuf_));

        if (loadingCount > 0) {
            ImGui::SameLine(0.f, 10.f);
            ImGui::TextDisabled("loading %d...", loadingCount);
        }

        // Breadcrumb bar on second line for clean navigation
        drawBreadcrumbs_();
        ImGui::Separator();

        // ---- Creation Popups ----
        if (openNewCsPopup_) {
            ImGui::OpenPopup("Create C# Behaviour");
            openNewCsPopup_ = false;
        }
        if (ImGui::BeginPopupModal("Create C# Behaviour", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::InputText("Class Name", newCsNameBuf_, sizeof(newCsNameBuf_));
            if (ImGui::Button("Create & Open")) {
                actions.createCSharpScript = newCsNameBuf_;
                scriptTreeDirty_ = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        if (openNewFolderPopup_) {
            ImGui::OpenPopup("Create Folder");
            openNewFolderPopup_ = false;
        }
        if (ImGui::BeginPopupModal("Create Folder", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::InputText("Folder Name", newFolderBuf_, sizeof(newFolderBuf_));
            if (ImGui::Button("Create")) {
                std::error_code ec;
                std::filesystem::create_directories(activeFullPath / newFolderBuf_, ec);
                index.forceRescan();
                scriptTreeDirty_ = true;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }

        // ---- Split Pane: Left Folder Tree | Splitter | Right Content Pane ----
        const float height = ImGui::GetContentRegionAvail().y > 1.f
                                 ? ImGui::GetContentRegionAvail().y : 1.f;
        const float maxTree = ImGui::GetContentRegionAvail().x - 140.f;
        const float hiTree = maxTree > 90.f ? maxTree : 90.f;
        treeWidth_ = std::clamp(treeWidth_, 90.f, hiTree);

        ImGui::BeginChild("##foldertree", ImVec2(treeWidth_, height));
        drawAssetFolderTree_(&index.root(), true, playing, actions);
        if (!scriptRoot_.subdirs.empty() || !scriptRoot_.files.empty()) {
            ImGui::Spacing();
            drawScriptFolderTree_(scriptRoot_, true);
        }
        revealSelection_ = false;
        ImGui::EndChild();

        ImGui::SameLine(0.f, 0.f);
        ImGui::InvisibleButton("##splitter", ImVec2(6.f, height));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (ImGui::IsItemActive())
            treeWidth_ += ImGui::GetIO().MouseDelta.x;
        {
            const ImVec2 mn = ImGui::GetItemRectMin();
            const ImVec2 mx = ImGui::GetItemRectMax();
            const float x = (mn.x + mx.x) * 0.5f;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x, mn.y), ImVec2(x, mx.y),
                ImGui::GetColorU32(ImGuiCol_Separator));
        }
        ImGui::SameLine(0.f, 0.f);

        // Gather filtered entries for the selected directory
        std::vector<FileEntry> entries;
        if (activeRoot_ == RootMode::Assets && assetDir) {
            std::error_code ec;
            for (const auto& c : assetDir->children) {
                if (!containsCI(c.name, searchBuf_)) continue;
                FileEntry fe;
                fe.name = c.name;
                fe.relPath = c.relPath;
                fe.fullPath = std::filesystem::path(c.relPath);
                fe.isDir = (c.kind == AssetIndex::Kind::Directory);
                fe.assetKind = static_cast<int>(c.kind);
                fe.extLower = toLowerCopy(fe.fullPath.extension().string());
                if (fe.isDir) {
                    fe.sizeBytes = 0;
                } else {
                    auto itSz = fileSizeCache_.find(fe.relPath);
                    if (itSz == fileSizeCache_.end()) {
                        const uintmax_t sz = std::filesystem::file_size(fe.fullPath, ec);
                        itSz = fileSizeCache_.emplace(fe.relPath, ec ? 0 : sz).first;
                    }
                    fe.sizeBytes = itSz->second;
                }
                entries.push_back(std::move(fe));
            }
        } else if (activeRoot_ == RootMode::Scripting && scriptDir) {
            for (const auto& sub : scriptDir->subdirs) {
                if (!containsCI(sub.name, searchBuf_)) continue;
                FileEntry fe;
                fe.name = sub.name;
                fe.relPath = sub.relPath;
                fe.fullPath = sub.fullPath;
                fe.isDir = true;
                entries.push_back(std::move(fe));
            }
            for (const auto& f : scriptDir->files) {
                if (!containsCI(f.name, searchBuf_)) continue;
                entries.push_back(f);
            }
        }

        // Folders first, then alphabetical
        std::sort(entries.begin(), entries.end(), [](const FileEntry& a, const FileEntry& b) {
            if (a.isDir != b.isDir) return a.isDir > b.isDir;
            return a.name < b.name;
        });

        ImGui::BeginChild("##contents", ImVec2(0, height));
        if (viewMode_ == ViewMode::List) {
            drawContentsList_(entries, reg, selected, playing, actions);
        } else {
            drawContentsIcons_(entries, reg, selected, playing, actions);
        }
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            pressedItemPath_.clear();
        }
        ImGui::EndChild();
        // Unity-style Project View drop target: dropping any entity from Scene
        // Hierarchy onto the Assets contents pane saves a .prefab in this folder.
        if (activeRoot_ == RootMode::Assets && !playing && ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(SceneHierarchyPanel::kEntityPayload)) {
                if (actions.createPrefabEntity == entt::null) {
                    actions.createPrefabEntity = *static_cast<const entt::entity*>(pl->Data);
                    actions.createPrefabDir = selectedDir_;
                }
            }
            ImGui::EndDragDropTarget();
        }
    }
    ImGui::End();
    return actions;
}
