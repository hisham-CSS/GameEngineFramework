#pragma once
// Indexed binary .pak archive (CSPK v1) + Virtual File System (VFS).
//
// Editor mounts loose directories for instant hot-reload; shipped Players mount
// cooked .pak archives (with optional higher-priority patch .paks or loose
// overrides). All virtual paths normalize to lowercase-free forward slashes.

#include "../core/Core.h"
#include "AssetGuid.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace MyCoreEngine {

    struct ENGINE_API PakEntry {
        std::string path;
        AssetGuid   guid;
        uint64_t    offset = 0;
        uint64_t    size = 0;
        uint64_t    fnv64 = 0; // payload integrity hash
    };

    class ENGINE_API PakWriter {
    public:
        void AddMemory(const std::string& virtualPath,
                       const std::vector<uint8_t>& bytes,
                       const AssetGuid& guid = {});

        bool AddFileFromDisk(const std::string& virtualPath,
                             const std::string& diskPath,
                             const AssetGuid& guid = {});

        // Recursively adds every non-.import file under `diskDir`.
        bool AddDirectory(const std::string& diskDir, const std::string& mountPrefix = "");

        // Writes the indexed .pak archive atomically (write to .tmp then rename).
        bool WriteToFile(const std::string& pakPath) const;

        std::size_t EntryCount() const { return items_.size(); }

    private:
        struct Item {
            std::string          path;
            AssetGuid            guid;
            std::vector<uint8_t> data;
        };
        std::vector<Item> items_;
    };

    class ENGINE_API PakReader {
    public:
        bool Open(const std::string& pakPath);
        void Close();
        bool IsOpen() const { return !pakPath_.empty(); }

        bool Exists(const std::string& virtualPath) const;
        bool ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out,
                       bool verifyChecksum = true) const;

        const PakEntry* FindByPath(const std::string& virtualPath) const;
        const PakEntry* FindByGuid(const AssetGuid& guid) const;
        const std::vector<PakEntry>& Entries() const { return entries_; }

    private:
        std::string pakPath_;
        std::vector<PakEntry> entries_;
        std::unordered_map<std::string, std::size_t> byPath_;
        std::unordered_map<AssetGuid, std::size_t> byGuid_;
    };

    class ENGINE_API VirtualFileSystem {
    public:
        VirtualFileSystem() = default;
        ~VirtualFileSystem();
        VirtualFileSystem(const VirtualFileSystem&) = delete;
        VirtualFileSystem& operator=(const VirtualFileSystem&) = delete;

        // Process-wide runtime VFS mounted by shipped hosts (Player) when
        // game.pak is present, and consulted as a fallback by Engine loaders.
        static VirtualFileSystem& Global();

        // Mounts `<baseDir>/game.pak` at mountPrefix "Exported" (priority 0)
        // and, when `<baseDir>/Exported` exists on disk, mounts it at priority
        // 10 so loose files always override pak entries. Returns true iff a
        // .pak archive was mounted.
        bool MountDefaultGamePak(const std::string& baseDir = "");

        // Higher priority wins when the same virtual path exists in multiple mounts.
        // Optional `mountPrefix` (e.g. "Exported") lets a mount whose internal
        // paths are rooted at Exported/ answer queries prefixed with "Exported/".
        bool MountDirectory(const std::string& diskDir, int priority = 0,
                            const std::string& mountPrefix = "");
        bool MountPak(const std::string& pakPath, int priority = 0,
                      const std::string& mountPrefix = "");
        void ClearMounts();

        bool HasMountedPak() const;
        std::size_t MountedPakEntryCount() const;
        std::vector<std::string> ListFiles(const std::string& virtualPrefix = "") const;

        bool Exists(const std::string& virtualPath) const;
        bool ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out) const;
        bool ReadText(const std::string& virtualPath, std::string& out) const;

        // Materializes a single virtual file (or all files under a virtual
        // directory prefix) into a private per-VFS temp cache directory on disk
        // for native APIs that require filesystem paths (CoreCLR, Assimp,
        // miniaudio). Cleaned up automatically by ClearMounts() / destructor.
        bool ResolveToDiskPath(const std::string& virtualPath, std::string& outDiskPath) const;
        bool MaterializeDirectory(const std::string& virtualDirPrefix, std::string& outDiskDir) const;

        // Resolves a GUID across all mounted .pak archives.
        bool ReadBytesByGuid(const AssetGuid& guid, std::vector<uint8_t>& out) const;

        static std::string NormalizePath(const std::string& path);

    private:
        struct Mount {
            int                        priority = 0;
            bool                       isPak = false;
            std::string                prefix; // normalized optional mount prefix (e.g. "Exported")
            std::string                diskDir;
            std::shared_ptr<PakReader> pak;
        };
        mutable std::mutex mutex_;
        std::vector<Mount> mounts_;
        mutable std::string materializeRoot_;
        void sortMountsLocked_();
        void cleanupMaterializedLocked_();
        bool stripPrefix_(const Mount& m, const std::string& normPath, std::string& outRel) const;
        std::string ensureMaterializeRootLocked_() const;
        bool readBytesLocked_(const std::string& normPath, std::vector<uint8_t>& out) const;
        std::vector<std::string> listFilesLocked_(const std::string& normPrefix) const;
        bool writeMaterializedFileLocked_(const std::string& normPath,
                                          const std::vector<uint8_t>& bytes,
                                          std::string& outDiskPath) const;
    };

} // namespace MyCoreEngine
