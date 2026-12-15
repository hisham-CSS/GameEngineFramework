#include "VFS.h"

#include "AssetDatabase.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace MyCoreEngine {

    namespace {
        constexpr char     kPakMagic[4] = { 'C', 'S', 'P', 'K' };
        constexpr uint32_t kPakVersion  = 1;

        uint64_t fnv1a64(const uint8_t* data, std::size_t size) {
            uint64_t h = 14695981039346656037ull;
            for (std::size_t i = 0; i < size; ++i) {
                h ^= static_cast<uint64_t>(data[i]);
                h *= 1099511628211ull;
            }
            return h;
        }

        template <typename T>
        void writePod(std::ofstream& out, const T& v) {
            out.write(reinterpret_cast<const char*>(&v), sizeof(T));
        }

        template <typename T>
        bool readPod(std::ifstream& in, T& v) {
            return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(T)));
        }

        bool isSafeVirtualPath(const std::string& p) {
            if (p.empty()) return false;
            if (p.find("..") != std::string::npos) return false;
            if (p.front() == '/' || p.find(':') != std::string::npos) return false;
            return true;
        }
    } // namespace

    std::string VirtualFileSystem::NormalizePath(const std::string& path) {
        return AssetDatabase::NormalizeRelativePath(path);
    }

    // ---- PakWriter ---------------------------------------------------------

    void PakWriter::AddMemory(const std::string& virtualPath,
                              const std::vector<uint8_t>& bytes,
                              const AssetGuid& guid) {
        const std::string norm = VirtualFileSystem::NormalizePath(virtualPath);
        if (!isSafeVirtualPath(norm)) return;
        AssetGuid g = guid.IsValid() ? guid : AssetGuid::FromDeterministicSeed(norm);
        for (auto& existing : items_) {
            if (existing.path == norm) {
                existing.guid = g;
                existing.data = bytes;
                return;
            }
        }
        items_.push_back(Item{ norm, g, bytes });
    }

    bool PakWriter::AddFileFromDisk(const std::string& virtualPath,
                                    const std::string& diskPath,
                                    const AssetGuid& guid) {
        std::ifstream in(diskPath, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const std::streamsize sz = in.tellg();
        if (sz < 0) return false;
        in.seekg(0, std::ios::beg);
        std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
        if (sz > 0 && !in.read(reinterpret_cast<char*>(buf.data()), sz)) {
            return false;
        }
        AddMemory(virtualPath, buf, guid);
        return true;
    }

    bool PakWriter::AddDirectory(const std::string& diskDir, const std::string& mountPrefix) {
        std::error_code ec;
        if (!fs::is_directory(diskDir, ec)) return false;

        AssetDatabase db;
        db.Scan(diskDir, /*writeMissingSidecars=*/false);
        const std::string prefix = VirtualFileSystem::NormalizePath(mountPrefix);

        for (const auto& rec : db.All()) {
            const fs::path absPath = fs::path(diskDir) / rec.relativePath;
            const std::string vpath = prefix.empty() ? rec.relativePath : (prefix + "/" + rec.relativePath);
            if (!AddFileFromDisk(vpath, absPath.string(), rec.guid)) {
                return false;
            }
        }
        return true;
    }

    bool PakWriter::WriteToFile(const std::string& pakPath) const {
        const fs::path dst(pakPath);
        if (dst.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(dst.parent_path(), ec);
        }
        const std::string tmpPath = pakPath + ".tmp";
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out) return false;

        // Header: magic(4) + version(4) + entryCount(4) + tocOffset(8) = 20 bytes
        out.write(kPakMagic, 4);
        writePod(out, kPakVersion);
        const uint32_t count = static_cast<uint32_t>(items_.size());
        writePod(out, count);
        uint64_t tocOffset = 0;
        const std::streampos tocOffsetPos = out.tellp();
        writePod(out, tocOffset);

        std::vector<PakEntry> toc;
        toc.reserve(items_.size());

        for (const auto& item : items_) {
            PakEntry e;
            e.path = item.path;
            e.guid = item.guid;
            e.offset = static_cast<uint64_t>(out.tellp());
            e.size = static_cast<uint64_t>(item.data.size());
            e.fnv64 = fnv1a64(item.data.data(), item.data.size());
            if (!item.data.empty()) {
                out.write(reinterpret_cast<const char*>(item.data.data()),
                          static_cast<std::streamsize>(item.data.size()));
            }
            toc.push_back(std::move(e));
        }

        tocOffset = static_cast<uint64_t>(out.tellp());
        for (const auto& e : toc) {
            const uint32_t pathLen = static_cast<uint32_t>(e.path.size());
            writePod(out, pathLen);
            out.write(e.path.data(), static_cast<std::streamsize>(pathLen));
            writePod(out, e.guid.hi);
            writePod(out, e.guid.lo);
            writePod(out, e.offset);
            writePod(out, e.size);
            writePod(out, e.fnv64);
        }

        out.seekp(tocOffsetPos);
        writePod(out, tocOffset);
        out.close();
        if (out.fail()) {
            std::error_code ec;
            fs::remove(tmpPath, ec);
            return false;
        }

        std::error_code ec;
        fs::remove(pakPath, ec);
        fs::rename(tmpPath, pakPath, ec);
        return !ec;
    }

    // ---- PakReader ---------------------------------------------------------

    bool PakReader::Open(const std::string& pakPath) {
        Close();
        std::ifstream in(pakPath, std::ios::binary);
        if (!in) return false;

        char magic[4]{};
        if (!in.read(magic, 4) || std::memcmp(magic, kPakMagic, 4) != 0) return false;

        uint32_t ver = 0, count = 0;
        uint64_t tocOffset = 0;
        if (!readPod(in, ver) || ver != kPakVersion) return false;
        if (!readPod(in, count) || !readPod(in, tocOffset)) return false;

        in.seekg(static_cast<std::streamoff>(tocOffset), std::ios::beg);
        if (!in) return false;

        entries_.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t pathLen = 0;
            if (!readPod(in, pathLen) || pathLen > 4096u) {
                Close();
                return false;
            }
            PakEntry e;
            e.path.resize(pathLen);
            if (!in.read(e.path.data(), static_cast<std::streamsize>(pathLen))) {
                Close();
                return false;
            }
            if (!readPod(in, e.guid.hi) || !readPod(in, e.guid.lo) ||
                !readPod(in, e.offset)  || !readPod(in, e.size) ||
                !readPod(in, e.fnv64)) {
                Close();
                return false;
            }
            const std::size_t idx = entries_.size();
            byPath_.emplace(e.path, idx);
            if (e.guid.IsValid()) byGuid_.emplace(e.guid, idx);
            entries_.push_back(std::move(e));
        }

        pakPath_ = pakPath;
        return true;
    }

    void PakReader::Close() {
        pakPath_.clear();
        entries_.clear();
        byPath_.clear();
        byGuid_.clear();
    }

    const PakEntry* PakReader::FindByPath(const std::string& virtualPath) const {
        auto it = byPath_.find(VirtualFileSystem::NormalizePath(virtualPath));
        if (it == byPath_.end()) return nullptr;
        return &entries_[it->second];
    }

    const PakEntry* PakReader::FindByGuid(const AssetGuid& guid) const {
        auto it = byGuid_.find(guid);
        if (it == byGuid_.end()) return nullptr;
        return &entries_[it->second];
    }

    bool PakReader::Exists(const std::string& virtualPath) const {
        return FindByPath(virtualPath) != nullptr;
    }

    bool PakReader::ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out,
                              bool verifyChecksum) const {
        const PakEntry* e = FindByPath(virtualPath);
        if (!e || pakPath_.empty()) return false;

        std::ifstream in(pakPath_, std::ios::binary);
        if (!in) return false;
        in.seekg(static_cast<std::streamoff>(e->offset), std::ios::beg);
        std::vector<uint8_t> buf(static_cast<std::size_t>(e->size));
        if (e->size > 0 && !in.read(reinterpret_cast<char*>(buf.data()),
                                    static_cast<std::streamsize>(e->size))) {
            return false;
        }
        if (verifyChecksum && fnv1a64(buf.data(), buf.size()) != e->fnv64) {
            return false;
        }
        out = std::move(buf);
        return true;
    }

    // ---- VirtualFileSystem -------------------------------------------------

    void VirtualFileSystem::sortMounts_() {
        std::stable_sort(mounts_.begin(), mounts_.end(),
                         [](const Mount& a, const Mount& b) { return a.priority > b.priority; });
    }

    bool VirtualFileSystem::MountDirectory(const std::string& diskDir, int priority) {
        std::error_code ec;
        if (!fs::is_directory(diskDir, ec)) return false;
        Mount m;
        m.priority = priority;
        m.isPak = false;
        m.diskDir = diskDir;
        mounts_.push_back(std::move(m));
        sortMounts_();
        return true;
    }

    bool VirtualFileSystem::MountPak(const std::string& pakPath, int priority) {
        auto reader = std::make_shared<PakReader>();
        if (!reader->Open(pakPath)) return false;
        Mount m;
        m.priority = priority;
        m.isPak = true;
        m.pak = std::move(reader);
        mounts_.push_back(std::move(m));
        sortMounts_();
        return true;
    }

    void VirtualFileSystem::ClearMounts() {
        mounts_.clear();
    }

    bool VirtualFileSystem::Exists(const std::string& virtualPath) const {
        const std::string norm = NormalizePath(virtualPath);
        if (!isSafeVirtualPath(norm)) return false;
        for (const auto& m : mounts_) {
            if (m.isPak) {
                if (m.pak && m.pak->Exists(norm)) return true;
            } else {
                std::error_code ec;
                if (fs::is_regular_file(fs::path(m.diskDir) / norm, ec)) return true;
            }
        }
        return false;
    }

    bool VirtualFileSystem::ReadBytes(const std::string& virtualPath, std::vector<uint8_t>& out) const {
        const std::string norm = NormalizePath(virtualPath);
        if (!isSafeVirtualPath(norm)) return false;
        for (const auto& m : mounts_) {
            if (m.isPak) {
                if (m.pak && m.pak->Exists(norm)) {
                    return m.pak->ReadBytes(norm, out, /*verifyChecksum=*/true);
                }
            } else {
                const fs::path full = fs::path(m.diskDir) / norm;
                std::error_code ec;
                if (!fs::is_regular_file(full, ec)) continue;
                std::ifstream in(full, std::ios::binary | std::ios::ate);
                if (!in) continue;
                const std::streamsize sz = in.tellg();
                if (sz < 0) continue;
                in.seekg(0, std::ios::beg);
                std::vector<uint8_t> buf(static_cast<std::size_t>(sz));
                if (sz > 0 && !in.read(reinterpret_cast<char*>(buf.data()), sz)) continue;
                out = std::move(buf);
                return true;
            }
        }
        return false;
    }

    bool VirtualFileSystem::ReadText(const std::string& virtualPath, std::string& out) const {
        std::vector<uint8_t> bytes;
        if (!ReadBytes(virtualPath, bytes)) return false;
        out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        return true;
    }

    bool VirtualFileSystem::ReadBytesByGuid(const AssetGuid& guid, std::vector<uint8_t>& out) const {
        if (!guid.IsValid()) return false;
        for (const auto& m : mounts_) {
            if (m.isPak && m.pak) {
                if (const PakEntry* e = m.pak->FindByGuid(guid)) {
                    return m.pak->ReadBytes(e->path, out, /*verifyChecksum=*/true);
                }
            }
        }
        return false;
    }

} // namespace MyCoreEngine
