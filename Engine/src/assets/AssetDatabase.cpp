#include "AssetDatabase.h"
#include "ImportSettings.h"

#include <algorithm>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;

namespace MyCoreEngine {

    namespace {
        std::string toLowerExt(const std::string& path) {
            fs::path p(path);
            std::string ext = p.extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return ext;
        }
    }

    AssetKind ClassifyAssetKind(const std::string& path) {
        const std::string ext = toLowerExt(path);
        if (ext == ".obj" || ext == ".fbx" || ext == ".gltf" || ext == ".glb" || ext == ".cmesh")
            return AssetKind::Model;
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" ||
            ext == ".hdr" || ext == ".dds" || ext == ".ktx2" || ext == ".ctex")
            return AssetKind::Texture;
        if (ext == ".glsl" || ext == ".vert" || ext == ".frag" || ext == ".slang" ||
            ext == ".hlsl" || ext == ".spv" || ext == ".cshader")
            return AssetKind::Shader;
        if (ext == ".mat")
            return AssetKind::Material;
        if (ext == ".json")
            return AssetKind::Scene;
        if (ext == ".prefab")
            return AssetKind::Prefab;
        if (ext == ".lua" || ext == ".cs" || ext == ".wasm")
            return AssetKind::Script;
        if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac")
            return AssetKind::Audio;
        if (ext == ".cxml" || ext == ".cstyle")
            return AssetKind::UI;
        if (ext == ".ttf" || ext == ".otf")
            return AssetKind::Font;
        return AssetKind::Other;
    }

    const char* AssetKindName(AssetKind kind) {
        switch (kind) {
        case AssetKind::Other:    return "Other";
        case AssetKind::Model:    return "Model";
        case AssetKind::Texture:  return "Texture";
        case AssetKind::Shader:   return "Shader";
        case AssetKind::Material: return "Material";
        case AssetKind::Scene:    return "Scene";
        case AssetKind::Prefab:   return "Prefab";
        case AssetKind::Script:   return "Script";
        case AssetKind::Audio:    return "Audio";
        case AssetKind::UI:       return "UI";
        case AssetKind::Font:     return "Font";
        }
        return "Other";
    }

    std::string AssetDatabase::NormalizeRelativePath(const std::string& p) {
        std::string s = p;
        std::replace(s.begin(), s.end(), '\\', '/');
        while (s.size() >= 2 && s[0] == '.' && s[1] == '/') {
            s.erase(0, 2);
        }
        while (!s.empty() && s.front() == '/') {
            s.erase(0, 1);
        }
        return s;
    }

    void AssetDatabase::Clear() {
        rootDir_.clear();
        records_.clear();
        byGuid_.clear();
        byPath_.clear();
    }

    bool AssetDatabase::Scan(const std::string& rootDir, bool writeMissingSidecars) {
        Clear();
        std::error_code ec;
        if (!fs::is_directory(rootDir, ec)) {
            return false;
        }
        rootDir_ = rootDir;

        std::vector<fs::path> files;
        for (auto it = fs::recursive_directory_iterator(
                 rootDir, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const fs::path p = it->path();
            if (p.extension() == ".import") continue;
            files.push_back(p);
        }
        std::sort(files.begin(), files.end());

        for (const auto& absPath : files) {
            std::string rel;
            try {
                rel = NormalizeRelativePath(fs::relative(absPath, rootDir).generic_string());
            } catch (...) {
                continue; // skip non-ACP filenames cleanly on MSVC
            }
            if (rel.empty()) continue;

            std::string absStr;
            try {
                absStr = absPath.string();
            } catch (...) {
                continue;
            }

            ImportSettings settings = LoadImportSettings(absStr);
            AssetGuid guid;
            if (!settings.guid.empty() && AssetGuid::Parse(settings.guid, guid)) {
                // Keep persisted GUID unless it collides with an already indexed asset.
                if (byGuid_.count(guid)) {
                    guid = AssetGuid::Generate();
                    settings.guid = guid.ToString();
                    if (writeMissingSidecars) SaveImportSettings(absStr, settings);
                }
            } else {
                guid = writeMissingSidecars
                    ? AssetGuid::Generate()
                    : AssetGuid::FromDeterministicSeed(rel);
                if (writeMissingSidecars) {
                    settings.guid = guid.ToString();
                    SaveImportSettings(absStr, settings);
                }
            }

            AssetRecord rec;
            rec.guid = guid;
            rec.relativePath = rel;
            rec.kind = ClassifyAssetKind(rel);
            rec.sizeBytes = static_cast<uint64_t>(fs::file_size(absPath, ec));

            const std::size_t idx = records_.size();
            byGuid_.emplace(rec.guid, idx);
            byPath_.emplace(rec.relativePath, idx);
            records_.push_back(std::move(rec));
        }

        return true;
    }

    const AssetRecord* AssetDatabase::FindByGuid(const AssetGuid& guid) const {
        auto it = byGuid_.find(guid);
        if (it == byGuid_.end()) return nullptr;
        return &records_[it->second];
    }

    const AssetRecord* AssetDatabase::FindByPath(const std::string& relativePath) const {
        auto it = byPath_.find(NormalizeRelativePath(relativePath));
        if (it == byPath_.end()) return nullptr;
        return &records_[it->second];
    }

    std::string AssetDatabase::ResolvePath(const AssetGuid& guid) const {
        const auto* r = FindByGuid(guid);
        return r ? r->relativePath : std::string();
    }

    AssetGuid AssetDatabase::ResolveGuid(const std::string& relativePath) const {
        const auto* r = FindByPath(relativePath);
        return r ? r->guid : AssetGuid{};
    }

    bool AssetDatabase::NotifyMoved(const std::string& oldRelativePath,
                                    const std::string& newRelativePath,
                                    bool moveSidecarOnDisk) {
        const std::string oldNorm = NormalizeRelativePath(oldRelativePath);
        const std::string newNorm = NormalizeRelativePath(newRelativePath);
        if (oldNorm.empty() || newNorm.empty() || oldNorm == newNorm) return false;

        auto it = byPath_.find(oldNorm);
        if (it == byPath_.end()) return false;
        if (byPath_.count(newNorm)) return false; // destination already tracked

        const std::size_t idx = it->second;
        byPath_.erase(it);
        records_[idx].relativePath = newNorm;
        records_[idx].kind = ClassifyAssetKind(newNorm);
        byPath_.emplace(newNorm, idx);

        if (moveSidecarOnDisk && !rootDir_.empty()) {
            std::error_code ec;
            const fs::path oldSidecar = ImportSettingsPathFor((fs::path(rootDir_) / oldNorm).string());
            const fs::path newSidecar = ImportSettingsPathFor((fs::path(rootDir_) / newNorm).string());
            if (fs::exists(oldSidecar, ec)) {
                if (newSidecar.has_parent_path()) {
                    fs::create_directories(newSidecar.parent_path(), ec);
                }
                fs::rename(oldSidecar, newSidecar, ec);
            }
        }
        return true;
    }

    std::vector<AssetRecord> AssetDatabase::All() const {
        return records_;
    }

} // namespace MyCoreEngine
