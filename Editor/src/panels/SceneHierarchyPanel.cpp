#include "SceneHierarchyPanel.h"
#include "AssetBrowserPanel.h"
#include "../UndoHistory.h"
#include "imgui.h"
#include "Engine.h" // for Name, Transform, Parent, etc.

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>
#include <vector>

static bool IsUnnamed(entt::registry& reg, entt::entity e) {
    auto* n = reg.try_get<Name>(e);
    return !n || n->value.empty();
}

static const char* GetEntityLabel(entt::registry& reg, entt::entity e) {
    if (IsUnnamed(reg, e)) return "Unnamed";
    return reg.get<Name>(e).value.c_str();
}

namespace {
    struct PendingAction {
        enum class Kind { None, Delete, CreateChild, Reparent, Unparent, SavePrefab } kind = Kind::None;
        entt::entity target = entt::null;
        entt::entity newParent = entt::null;
    };

    constexpr const char* kDragPayload = SceneHierarchyPanel::kEntityPayload;

    bool containsCaseInsensitive(const char* haystack, const char* needle) {
        if (!needle || !*needle) return true;
        if (!haystack) return false;
        const size_t nlen = std::strlen(needle);
        for (const char* p = haystack; *p; ++p) {
            size_t i = 0;
            while (i < nlen && p[i] &&
                   std::tolower(static_cast<unsigned char>(p[i])) ==
                   std::tolower(static_cast<unsigned char>(needle[i]))) {
                ++i;
            }
            if (i == nlen) return true;
        }
        return false;
    }
} // namespace

bool SceneHierarchyPanel::Draw(entt::registry& reg, entt::entity& selected, UndoHistory& undo,
                               bool* pOpen, bool* outCasterSetChanged,
                               entt::entity* outSavePrefab, bool playing) {
    bool changed = false;
    if (outSavePrefab) *outSavePrefab = entt::null;
    if (ImGui::Begin("Scene Hierarchy", pOpen)) {
        if (ImGui::Button("+ Create Entity")) {
            entt::entity e = reg.create();
            reg.emplace<Name>(e, Name{ "Entity" });
            reg.emplace<Transform>(e);
            undo.recordCreate(reg, e, "Create entity");
            selected = e;
            changed = true;
        }
        ImGui::SameLine();
        const bool canSavePrefab = (!playing && selected != entt::null && reg.valid(selected));
        ImGui::BeginDisabled(!canSavePrefab);
        if (ImGui::Button("Save Prefab")) {
            if (outSavePrefab) *outSavePrefab = selected;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("Save selected entity as a .prefab asset (Ctrl+Shift+P)\nTip: You can also drag any entity into the Assets panel.");
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##hier_filter", "Search entities...", filterBuf_, sizeof(filterBuf_));
        ImGui::Separator();

        // Build adjacency only when Parent components exist (O(1) fast path for flat scenes!)
        const bool hasAnyParents = !reg.view<Parent>().empty();
        std::unordered_map<entt::entity, std::vector<entt::entity>> children;
        roots_.clear();
        flatRows_.clear();

        const bool filtering = (filterBuf_[0] != '\0');
        if (!hasAnyParents) {
            for (auto e : reg.view<entt::entity>()) {
                if (filtering && !containsCaseInsensitive(GetEntityLabel(reg, e), filterBuf_)) continue;
                flatRows_.push_back(FlatRow{ e, 0, false, false });
            }
        } else {
            for (auto e : reg.view<entt::entity>()) {
                const auto* p = reg.try_get<Parent>(e);
                if (p && p->value != entt::null && reg.valid(p->value)) {
                    children[p->value].push_back(e);
                } else {
                    roots_.push_back(e);
                }
            }
            auto appendSubtree = [&](auto&& self, entt::entity e, int depth) -> void {
                const auto itc = children.find(e);
                const bool hasCh = (itc != children.end() && !itc->second.empty());
                const uint32_t key = static_cast<uint32_t>(entt::to_entity(e));
                const bool exp = filtering || expanded_.count(key) > 0;
                if (!filtering || containsCaseInsensitive(GetEntityLabel(reg, e), filterBuf_)) {
                    flatRows_.push_back(FlatRow{ e, depth, hasCh, exp });
                }
                if (hasCh && exp) {
                    for (auto c : itc->second) self(self, c, depth + 1);
                }
            };
            for (auto r : roots_) appendSubtree(appendSubtree, r, 0);
        }

        PendingAction action;

        // Virtualized scrolling via ImGuiListClipper: draws only the ~25 visible
        // rows per frame even with 400..50,000 entities in the scene!
        ImGui::BeginChild("##hier_scroll", ImVec2(0, 0), false);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(flatRows_.size()));
        while (clipper.Step()) {
            for (int rowIdx = clipper.DisplayStart; rowIdx < clipper.DisplayEnd; ++rowIdx) {
                const FlatRow& row = flatRows_[rowIdx];
                const entt::entity e = row.entity;

                ImGui::PushID(static_cast<int>(entt::to_integral(e)));
                if (row.depth > 0) ImGui::Indent(row.depth * 14.0f);

                const bool isPrefabInst = reg.any_of<MyCoreEngine::PrefabInstance>(e);
                const bool dim = !isPrefabInst && IsUnnamed(reg, e) && e != selected;
                if (isPrefabInst) {
                    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(130, 215, 255, 255));
                } else if (dim) {
                    ImGui::PushStyleColor(ImGuiCol_Text,
                                          ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
                }

                if (row.hasChildren) {
                    const char* arrow = row.expanded ? "v" : ">";
                    if (ImGui::SmallButton(arrow)) {
                        const uint32_t key = static_cast<uint32_t>(entt::to_entity(e));
                        if (row.expanded) expanded_.erase(key);
                        else expanded_.insert(key);
                    }
                    ImGui::SameLine(0.f, 4.f);
                }

                char labelBuf[160];
                std::snprintf(labelBuf, sizeof(labelBuf), "%s [%u]",
                              GetEntityLabel(reg, e), (unsigned)entt::to_entity(e));
                if (ImGui::Selectable(labelBuf, e == selected, ImGuiSelectableFlags_SpanAllColumns)) {
                    selected = e;
                    changed = true;
                }
                if (isPrefabInst || dim) ImGui::PopStyleColor();

                if (ImGui::BeginDragDropSource()) {
                    ImGui::SetDragDropPayload(kDragPayload, &e, sizeof(e));
                    ImGui::Text("%s  (drop on Assets to save Prefab)", GetEntityLabel(reg, e));
                    ImGui::EndDragDropSource();
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kDragPayload)) {
                        action.kind = PendingAction::Kind::Reparent;
                        action.target = *(const entt::entity*)pl->Data;
                        action.newParent = e;
                    }
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(AssetBrowserPanel::kScriptPayload)) {
                        const std::string dropped(static_cast<const char*>(pl->Data));
                        undo.record(reg, e, "Attach script " + dropped, [&] {
                            auto& sc = reg.get_or_emplace<MyCoreEngine::ScriptComponent>(e);
                            sc.path = dropped;
                            sc.enabled = true;
                            if (!reg.any_of<Transform>(e)) reg.emplace<Transform>(e);
                        });
                        selected = e;
                        changed = true;
                    }
                    ImGui::EndDragDropTarget();
                }

                if (ImGui::BeginPopupContextItem()) {
                    if (ImGui::MenuItem("Create Child")) {
                        action.kind = PendingAction::Kind::CreateChild;
                        action.target = e;
                    }
                    if (ImGui::MenuItem("Save as Prefab", "Ctrl+Shift+P", false, !playing)) {
                        action.kind = PendingAction::Kind::SavePrefab;
                        action.target = e;
                    }
                    if (reg.any_of<Parent>(e) && ImGui::MenuItem("Unparent")) {
                        action.kind = PendingAction::Kind::Unparent;
                        action.target = e;
                    }
                    if (ImGui::MenuItem(!row.hasChildren ? "Delete Entity" : "Delete Entity (with children)")) {
                        action.kind = PendingAction::Kind::Delete;
                        action.target = e;
                    }
                    ImGui::EndPopup();
                }

                if (row.depth > 0) ImGui::Unindent(row.depth * 14.0f);
                ImGui::PopID();
            }
        }
        clipper.End();

        // Remaining space accepts drops as "make it a root"
        ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x,
                            std::max(24.f, ImGui::GetContentRegionAvail().y)));
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(kDragPayload)) {
                action.kind = PendingAction::Kind::Unparent;
                action.target = *(const entt::entity*)pl->Data;
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::EndChild();

        // Apply deferred registry mutations safely after iteration
        if (action.kind != PendingAction::Kind::None && !reg.valid(action.target)) {
            action.kind = PendingAction::Kind::None;
        }
        if (action.kind == PendingAction::Kind::Reparent && !reg.valid(action.newParent)) {
            action.kind = PendingAction::Kind::None;
        }
        switch (action.kind) {
        case PendingAction::Kind::Delete: {
            std::string label = std::string("Delete '") + GetEntityLabel(reg, action.target) + "'";
            undo.recordDelete(reg, action.target, std::move(label));
            if (!reg.valid(selected)) selected = entt::null;
            changed = true;
            if (outCasterSetChanged) *outCasterSetChanged = true;
            break;
        }
        case PendingAction::Kind::CreateChild: {
            entt::entity e = reg.create();
            reg.emplace<Name>(e, Name{ "Entity" });
            reg.emplace<Transform>(e);
            reg.emplace<Parent>(e, Parent{ action.target });
            expanded_.insert(static_cast<uint32_t>(entt::to_entity(action.target)));
            undo.recordCreate(reg, e, "Create child entity");
            selected = e;
            changed = true;
            break;
        }
        case PendingAction::Kind::Reparent: {
            const auto* curP = reg.try_get<Parent>(action.target);
            const bool sameParent = curP && curP->value == action.newParent;
            if (action.target != action.newParent && !sameParent) {
                std::string label = std::string("Parent '") + GetEntityLabel(reg, action.target) +
                    "' under '" + GetEntityLabel(reg, action.newParent) + "'";
                undo.record(reg, action.target, std::move(label), [&] {
                    MyCoreEngine::SetParentKeepWorld(reg, action.target, action.newParent);
                });
                expanded_.insert(static_cast<uint32_t>(entt::to_entity(action.newParent)));
                changed = true;
            }
            break;
        }
        case PendingAction::Kind::Unparent: {
            if (reg.any_of<Parent>(action.target)) {
                std::string label = std::string("Unparent '") + GetEntityLabel(reg, action.target) + "'";
                undo.record(reg, action.target, std::move(label), [&] {
                    MyCoreEngine::SetParentKeepWorld(reg, action.target, entt::null);
                });
                changed = true;
            }
            break;
        }
        case PendingAction::Kind::SavePrefab: {
            if (outSavePrefab) *outSavePrefab = action.target;
            break;
        }
        default: break;
        }
    }
    ImGui::End();
    return changed;
}
