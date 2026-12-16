#pragma once
#include <entt/entt.hpp>

#include <unordered_set>
#include <vector>

class UndoHistory;

class SceneHierarchyPanel {
public:
    // returns true if selection changed; selected will be updated.
    // pOpen (optional) drives the window's close button — the editor gates the
    // whole Draw on the same bool, so clicking the tab X hides the panel.
    // outCasterSetChanged (optional) is set when this frame destroyed entities.
    bool Draw(entt::registry& reg, entt::entity& selected, UndoHistory& undo,
              bool* pOpen = nullptr, bool* outCasterSetChanged = nullptr);

private:
    struct FlatRow {
        entt::entity entity = entt::null;
        int          depth = 0;
        bool         hasChildren = false;
        bool         expanded = false;
    };

    char                             filterBuf_[128] = "";
    std::unordered_set<uint32_t>     expanded_;
    std::vector<entt::entity>        roots_;
    std::vector<FlatRow>             flatRows_;
};
