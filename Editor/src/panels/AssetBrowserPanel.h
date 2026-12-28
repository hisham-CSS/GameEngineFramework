#pragma once
#include <entt/entt.hpp>

#include <cstdint>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace MyCoreEngine { class AssetIndex; }

// Scene-level requests the panel can't perform itself (they touch undo
// history, async model requests, play-mode gating, CSM rebuilds, and
// C# script generation in the editor).
struct AssetBrowserActions {
    std::string loadScene;           // non-empty: load this scene file
    std::string setStartup;          // non-empty: make this the player startup scene
    std::string spawnModel;          // non-empty: spawn this model in front of the camera
    std::string assignModel;         // non-empty: assign this model to the selected entity
    std::string attachScript;        // non-empty: attach this .cs/.csscript/.wasm script to selected entity
    std::string createCSharpScript;  // non-empty: class name to generate in Exported/Scripts/
    std::string spawnPrefab;         // non-empty: instantiate this .prefab in front of the camera
    entt::entity createPrefabEntity = entt::null; // non-null: save this entity subtree as a .prefab
    std::string createPrefabDir;     // target directory under Exported/ for createPrefabEntity
    bool assetClicked = false;       // an asset row was selected (on mouse-up, non-drag) this frame
    bool validateRequested = false;  // toolbar "Validate" pressed
    bool rebuildCSharp = false;      // toolbar "Build C#" pressed
};

// Unity/Unreal-style Project & Asset Browser:
//  - Left folder tree with BOTH Assets (Exported/) and C# Scripts (Scripting/)
//  - Clickable breadcrumbs, Up navigation, Search filter, Open in Explorer
//  - Switchable List View (table: Name / Type / Size) and Icon Grid View
//  - Double-click & context menus to open scripts in external code editor or
//    reveal any file/folder in OS File Explorer.
class AssetBrowserPanel {
public:
    AssetBrowserActions Draw(entt::registry& reg, entt::entity selected,
                             MyCoreEngine::AssetIndex& index, bool playing,
                             int loadingCount, bool validating,
                             bool* pOpen = nullptr);

    static constexpr const char* kAssetPayload  = "CSE_ASSET_MODEL";  // char[260] path
    static constexpr const char* kScriptPayload = "CSE_ASSET_SCRIPT"; // char[260] path or C# filename
    static constexpr const char* kPrefabPayload = "CSE_ASSET_PREFAB"; // char[260] path (.prefab)

    // Current Assets directory (falls back to "Exported/Prefabs" when browsing Scripting/).
    std::string ActiveAssetsDirectory() const;

    // Single-clicked asset (relPath; empty = none) — the editor shows its
    // Inspector asset view for it. Cleared when an ENTITY gets selected.
    const std::string& selectedAsset() const { return selectedAsset_; }
    void clearAssetSelection() { selectedAsset_.clear(); }

    // Configure the repo root so the Project View also displays Scripting/ C# files.
    void SetSourceRoot(const std::filesystem::path& root);
    void RefreshScriptTree() { scriptTreeDirty_ = true; }

private:
    enum class RootMode { Assets = 0, Scripting = 1 };
    enum class ViewMode { Icons = 0, List = 1 };

    struct FileEntry {
        std::string name;
        std::string relPath;     // relative to Exported/ or Scripting/
        std::filesystem::path fullPath;
        bool        isDir = false;
        uintmax_t   sizeBytes = 0;
        int         assetKind = 0; // mirrors AssetIndex::Kind for Assets root
        std::string extLower;
    };

    struct ScriptDirNode {
        std::string name;
        std::string relPath;     // e.g. "Scripting" or "Scripting/CatSplat.SampleScripts"
        std::filesystem::path fullPath;
        std::vector<ScriptDirNode> subdirs;
        std::vector<FileEntry>     files;
    };

    void rebuildScriptTree_();
    const ScriptDirNode* findScriptDir_(const ScriptDirNode& node, const std::string& relPath) const;

    void drawBreadcrumbs_();
    void drawAssetFolderTree_(const void* node, bool isRoot, bool playing,
                              AssetBrowserActions& actions);
    void drawScriptFolderTree_(const ScriptDirNode& node, bool isRoot);
    void drawEntryContextMenu_(const FileEntry& entry, entt::registry& reg,
                               entt::entity selected, bool playing,
                               AssetBrowserActions& actions);
    void handleEntryDoubleClick_(const FileEntry& entry, bool playing,
                                 AssetBrowserActions& actions);
    void drawContentsList_(const std::vector<FileEntry>& entries,
                           entt::registry& reg, entt::entity selected,
                           bool playing, AssetBrowserActions& actions);
    void drawContentsIcons_(const std::vector<FileEntry>& entries,
                            entt::registry& reg, entt::entity selected,
                            bool playing, AssetBrowserActions& actions);
    void navigateTo_(RootMode mode, const std::string& relPath);

    std::filesystem::path sourceRoot_;
    ScriptDirNode         scriptRoot_;
    bool                  scriptTreeDirty_ = true;

    RootMode    activeRoot_ = RootMode::Assets;
    ViewMode    viewMode_   = ViewMode::Icons;
    float       iconSize_   = 82.0f;
    char        searchBuf_[128] = "";
    char        newCsNameBuf_[64] = "NewBehaviour";
    char        newFolderBuf_[64] = "NewFolder";
    bool        openNewCsPopup_ = false;
    bool        openNewFolderPopup_ = false;

    std::string selectedDir_;
    std::string selectedAsset_;
    std::string pressedItemPath_;
    bool        revealSelection_ = false;
    float       treeWidth_ = 185.f;
    std::unordered_map<std::string, uintmax_t> fileSizeCache_;
};
