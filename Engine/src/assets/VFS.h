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
        // Higher priority wins when the same virtual path exists in multiple mounts.
        bool MountDirectory(const std::string& diskDir, int priority = 0);
        bool MountPak(const std::string& pakPath, int priority = 0);
        void ClearMounts();

        bool Exists(const std::string& virtualPath) const;
        bool ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out) const;
        bool ReadText(const std::string& virtualPath, std::string& out) const;

        // Resolves a GUID across all mounted .pak archives.
        bool ReadBytesByGuid(const AssetGuid& guid, std::vector<uint8_t>& out) const;

        static std::string NormalizePath(const std::string& path);

    private:
        struct Mount {
            int                        priority = 0;
            bool                       isPak = false;
            std::string                diskDir;
            std::shared_ptr<PakReader> pak;
        };
        std::vector<Mount> mounts_;
        void sortMounts_();
    };

} // namespace MyCoreEngine
