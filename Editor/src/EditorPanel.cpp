#include "EditorPanel.h"

#include "imgui.h"

#include <cstring>
#include <utility>

namespace editor {

void PanelRegistry::Add(std::unique_ptr<IEditorPanel> panel) {
    if (!panel) return;   // see the header: a failed registration must not
                          // become a null dereference inside a draw loop
    Entry e;
    e.visible = panel->VisibleByDefault();
    e.panel = std::move(panel);
    entries_.push_back(std::move(e));
}

void PanelRegistry::DrawMenuItems() {
    // No panels, no section. The separator is drawn HERE rather than by the
    // caller precisely so that an editor with no title attached shows nothing
    // at all -- a lone separator at the bottom of the Window menu is a hint
    // that something failed to load, and nothing failed.
    if (entries_.empty()) return;
    ImGui::Separator();
    for (Entry& e : entries_) {
        ImGui::MenuItem(e.panel->MenuLabel(), nullptr, &e.visible);
    }
}

void PanelRegistry::DrawVisible(const PanelContext& ctx) {
    overlay_.Clear();
    preview_.Clear();

    std::string openReq;
    PanelContext bound = ctx;
    if (!bound.overlay) bound.overlay = &overlay_;
    if (!bound.preview) bound.preview = &preview_;
    if (!bound.openPanelRequest) bound.openPanelRequest = &openReq;

    for (Entry& e : entries_) {
        if (!e.visible) continue;
        // The same bool for both, so the window's X and the menu checkbox are
        // one piece of state. The panel is expected to pass it to its
        // ImGui::Begin.
        e.panel->Draw(bound, &e.visible);
    }

    if (!openReq.empty()) {
        SetVisible(openReq.c_str(), true);
    }
}

bool PanelRegistry::SetVisible(const char* menuLabel, bool visible) {
    if (!menuLabel) return false;
    for (Entry& e : entries_) {
        if (e.panel && e.panel->MenuLabel() &&
            std::strcmp(e.panel->MenuLabel(), menuLabel) == 0) {
            e.visible = visible;
            return true;
        }
    }
    return false;
}

void PanelRegistry::ResetToDefaults() {
    for (Entry& e : entries_) e.visible = e.panel->VisibleByDefault();
    overlay_.Clear();
    preview_.Clear();
}

} // namespace editor
