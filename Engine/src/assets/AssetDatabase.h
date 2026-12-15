#pragma once
// GUID-keyed Asset Database.
//
// Scans an asset root, assigns/reads persistent 128-bit GUIDs stored in
// .import sidecars, classifies AssetKind, and maintains O(1) bidirectional
// GUID <-> normalized relative path resolution across file moves/renames.

#include "../core/Core.h"
#include "AssetGuid.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace MyCoreEngine {

    enum class AssetKind : uint8_t {
        Other = 0,
        Model,
        Texture,
        Shader,
        Material,
        Scene,
        Prefab,
        Script,
        Audio,
        UI,
        Font
    };

    ENGINE_API AssetKind ClassifyAssetKind(const std::string& path);
    ENGINE_API const char* AssetKindName(AssetKind kind);

    struct ENGINE_API AssetRecord {
        AssetGuid   guid;
        std::string relativePath; // normalized forward-slash path relative to root
        AssetKind   kind = AssetKind::Other;
        uint64_t    sizeBytes = 0;
    };

    class ENGINE_API AssetDatabase {
    public:
        AssetDatabase() = default;

        // Walks `rootDir` recursively, skipping *.import sidecars. When
        // `writeMissingSidecars` is true, assigns and persists fresh GUIDs in
        // .import sidecars for any asset that lacks one; when false, derives a
        // deterministic in-memory GUID without touching disk.
        bool Scan(const std::string& rootDir, bool writeMissingSidecars = false);

        void Clear();

        const AssetRecord* FindByGuid(const AssetGuid& guid) const;
        const AssetRecord* FindByPath(const std::string& relativePath) const;

        // Resolves a GUID to its current normalized relative path, or empty.
        std::string ResolvePath(const AssetGuid& guid) const;
        // Resolves a relative path to its GUID, or invalid GUID.
        AssetGuid ResolveGuid(const std::string& relativePath) const;

        // Updates the index when an asset is moved/renamed on disk, keeping its
        // GUID stable (and moving its .import sidecar if `moveSidecarOnDisk`).
        bool NotifyMoved(const std::string& oldRelativePath,
                         const std::string& newRelativePath,
                         bool moveSidecarOnDisk = false);

        std::vector<AssetRecord> All() const;
        std::size_t Count() const { return records_.size(); }
        const std::string& RootDir() const { return rootDir_; }

        static std::string NormalizeRelativePath(const std::string& p);

    private:
        std::string rootDir_;
        std::vector<AssetRecord> records_;
        std::unordered_map<AssetGuid, std::size_t> byGuid_;
        std::unordered_map<std::string, std::size_t> byPath_;
    };

} // namespace MyCoreEngine
