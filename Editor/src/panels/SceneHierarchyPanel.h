#pragma once
#include <entt/entt.hpp>

#include <unordered_set>
#include <vector>

class UndoHistory;

class SceneHierarchyPanel {
public:
    static constexpr const char* kEntityPayload = "CSE_ENTITY";

    // returns true if selection changed; selected will be updated.
    // pOpen (optional) drives the window's close button — the editor gates the
    // whole Draw on the same bool, so clicking the tab X hides the panel.
    // outCasterSetChanged (optional) is set when this frame destroyed entities.
    // outSavePrefab (optional) is set when the user requests saving an entity as a .prefab.
    bool Draw(entt::registry& reg, entt::entity& selected, UndoHistory& undo,
              bool* pOpen = nullptr, bool* outCasterSetChanged = nullptr,
              entt::entity* outSavePrefab = nullptr, bool playing = false);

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
