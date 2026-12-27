#include "CookedAssets.h"

#include "AssetDatabase.h"
#include "ImportSettings.h"
#include "VFS.h"
#include "../core/JobSystem.h"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace MyCoreEngine {

    namespace {
        constexpr char     kMeshMagic[4] = { 'C', 'S', 'M', 'S' };
        constexpr uint32_t kMeshVersion  = 1;

        constexpr char     kTexMagic[4]  = { 'C', 'S', 'T', 'X' };
        constexpr uint32_t kTexVersion   = 1;

        class ByteWriter {
        public:
            std::vector<uint8_t> buf;

            template <typename T>
            void pod(const T& v) {
                const auto* p = reinterpret_cast<const uint8_t*>(&v);
                buf.insert(buf.end(), p, p + sizeof(T));
            }
            void bytes(const void* data, std::size_t n) {
                if (n == 0) return;
                const auto* p = static_cast<const uint8_t*>(data);
                buf.insert(buf.end(), p, p + n);
            }
            void str(const std::string& s) {
                const uint32_t n = static_cast<uint32_t>(s.size());
                pod(n);
                bytes(s.data(), n);
            }
        };

        class ByteReader {
        public:
            ByteReader(const uint8_t* p, std::size_t n) : data_(p), size_(n) {}

            template <typename T>
            bool pod(T& v) {
                if (pos_ + sizeof(T) > size_) return false;
                std::memcpy(&v, data_ + pos_, sizeof(T));
                pos_ += sizeof(T);
                return true;
            }
            bool bytes(void* dst, std::size_t n) {
                if (pos_ + n > size_) return false;
                if (n > 0) std::memcpy(dst, data_ + pos_, n);
                pos_ += n;
                return true;
            }
            bool str(std::string& s) {
                uint32_t n = 0;
                if (!pod(n) || pos_ + n > size_) return false;
                s.resize(n);
                return bytes(s.data(), n);
            }

        private:
            const uint8_t* data_ = nullptr;
            std::size_t    size_ = 0;
            std::size_t    pos_  = 0;
        };

        bool writeFileAtomic(const std::string& path, const std::vector<uint8_t>& data) {
            const fs::path dst(path);
            if (dst.has_parent_path()) {
                std::error_code ec;
                fs::create_directories(dst.parent_path(), ec);
            }
            const std::string tmp = path + ".tmp";
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out) return false;
            if (!data.empty()) {
                out.write(reinterpret_cast<const char*>(data.data()),
                          static_cast<std::streamsize>(data.size()));
            }
            out.close();
            if (out.fail()) {
                std::error_code ec;
                fs::remove(tmp, ec);
                return false;
            }
            std::error_code ec;
            fs::remove(path, ec);
            fs::rename(tmp, path, ec);
            return !ec;
        }

        bool readAllBytes(const std::string& path, std::vector<uint8_t>& out) {
            std::ifstream in(path, std::ios::binary | std::ios::ate);
            if (!in) {
                return VirtualFileSystem::Global().ReadBytes(path, out);
            }
            const std::streamsize sz = in.tellg();
            if (sz < 0) return false;
            in.seekg(0, std::ios::beg);
            out.resize(static_cast<std::size_t>(sz));
            if (sz > 0 && !in.read(reinterpret_cast<char*>(out.data()), sz)) return false;
            return true;
        }

        std::vector<uint8_t> boxDownscaleRGBA(const uint8_t* src, int w, int h, int dstW, int dstH) {
            std::vector<uint8_t> dst(static_cast<std::size_t>(dstW) * dstH * 4u);
            for (int y = 0; y < dstH; ++y) {
                const int sy0 = (y * h) / dstH;
                const int sy1 = std::max(sy0 + 1, ((y + 1) * h) / dstH);
                for (int x = 0; x < dstW; ++x) {
                    const int sx0 = (x * w) / dstW;
                    const int sx1 = std::max(sx0 + 1, ((x + 1) * w) / dstW);
                    uint32_t acc[4] = { 0, 0, 0, 0 };
                    uint32_t cnt = 0;
                    for (int sy = sy0; sy < sy1 && sy < h; ++sy) {
                        for (int sx = sx0; sx < sx1 && sx < w; ++sx) {
                            const std::size_t idx = (static_cast<std::size_t>(sy) * w + sx) * 4u;
                            acc[0] += src[idx + 0];
                            acc[1] += src[idx + 1];
                            acc[2] += src[idx + 2];
                            acc[3] += src[idx + 3];
                            ++cnt;
                        }
                    }
                    const std::size_t o = (static_cast<std::size_t>(y) * dstW + x) * 4u;
                    if (cnt > 0) {
                        dst[o + 0] = static_cast<uint8_t>(acc[0] / cnt);
                        dst[o + 1] = static_cast<uint8_t>(acc[1] / cnt);
                        dst[o + 2] = static_cast<uint8_t>(acc[2] / cnt);
                        dst[o + 3] = static_cast<uint8_t>(acc[3] / cnt);
                    }
                }
            }
            return dst;
        }
    } // namespace

    const char* CookedTextureFormatName(CookedTextureFormat fmt) {
        switch (fmt) {
        case CookedTextureFormat::RGBA8:    return "RGBA8";
        case CookedTextureFormat::BC7:      return "BC7";
        case CookedTextureFormat::BC5:      return "BC5";
        case CookedTextureFormat::ASTC_6x6: return "ASTC_6x6";
        case CookedTextureFormat::BasisU:   return "BasisU";
        }
        return "RGBA8";
    }

    // ---- MaterialAsset -----------------------------------------------------

    void MaterialAsset::ApplyScalarsTo(Material& dst) const {
        dst.baseColor        = baseColor;
        dst.metallic         = metallic;
        dst.roughness        = roughness;
        dst.ao               = ao;
        dst.emissive         = emissive;
        dst.alphaMode        = alphaMode;
        dst.opacity          = opacity;
        dst.alphaCutoff      = alphaCutoff;
        dst.doubleSided      = doubleSided;
        dst.shadingModel     = shadingModel;
        dst.toonBands        = toonBands;
        dst.toonSpecStrength = toonSpecStrength;
        dst.toonSpecSize     = toonSpecSize;
        dst.toonRimStrength  = toonRimStrength;
        if (!albedoMap.empty())    dst.albedoPath    = albedoMap;
        if (!normalMap.empty())    dst.normalPath    = normalMap;
        if (!metallicMap.empty())  dst.metallicPath  = metallicMap;
        if (!roughnessMap.empty()) dst.roughnessPath = roughnessMap;
        if (!aoMap.empty())        dst.aoPath        = aoMap;
        if (!emissiveMap.empty())  dst.emissivePath  = emissiveMap;
    }

    MaterialAsset MaterialAsset::FromMaterial(const Material& src, const std::string& name) {
        MaterialAsset m;
        m.name             = name;
        m.baseColor        = src.baseColor;
        m.metallic         = src.metallic;
        m.roughness        = src.roughness;
        m.ao               = src.ao;
        m.emissive         = src.emissive;
        m.alphaMode        = src.alphaMode;
        m.opacity          = src.opacity;
        m.alphaCutoff      = src.alphaCutoff;
        m.doubleSided      = src.doubleSided;
        m.shadingModel     = src.shadingModel;
        m.toonBands        = src.toonBands;
        m.toonSpecStrength = src.toonSpecStrength;
        m.toonSpecSize     = src.toonSpecSize;
        m.toonRimStrength  = src.toonRimStrength;
        m.albedoMap        = src.albedoPath;
        m.normalMap        = src.normalPath;
        m.metallicMap      = src.metallicPath;
        m.roughnessMap     = src.roughnessPath;
        m.aoMap            = src.aoPath;
        m.emissiveMap      = src.emissivePath;
        return m;
    }

    bool MaterialAsset::Save(const MaterialAsset& mat, const std::string& path) {
        try {
            const fs::path p(path);
            if (p.has_parent_path()) {
                std::error_code ec;
                fs::create_directories(p.parent_path(), ec);
            }
            json j;
            j["version"]          = kVersion;
            j["name"]             = mat.name;
            j["shaderPath"]       = mat.shaderPath;
            j["baseColor"]        = { mat.baseColor.x, mat.baseColor.y, mat.baseColor.z };
            j["metallic"]         = mat.metallic;
            j["roughness"]        = mat.roughness;
            j["ao"]               = mat.ao;
            j["emissive"]         = { mat.emissive.x, mat.emissive.y, mat.emissive.z };
            j["alphaMode"]        = static_cast<int>(mat.alphaMode);
            j["opacity"]          = mat.opacity;
            j["alphaCutoff"]      = mat.alphaCutoff;
            j["doubleSided"]      = mat.doubleSided;
            j["shadingModel"]     = static_cast<int>(mat.shadingModel);
            j["toonBands"]        = mat.toonBands;
            j["toonSpecStrength"] = mat.toonSpecStrength;
            j["toonSpecSize"]     = mat.toonSpecSize;
            j["toonRimStrength"]  = mat.toonRimStrength;
            j["textures"] = {
                { "albedo",    mat.albedoMap },
                { "normal",    mat.normalMap },
                { "metallic",  mat.metallicMap },
                { "roughness", mat.roughnessMap },
                { "ao",        mat.aoMap },
                { "emissive",  mat.emissiveMap },
            };
            std::ofstream out(path);
            if (!out) return false;
            out << j.dump(2) << "\n";
            return static_cast<bool>(out);
        } catch (...) {
            return false;
        }
    }

    bool MaterialAsset::Load(const std::string& path, MaterialAsset& out, std::string* err) {
        try {
            std::string text;
            std::ifstream in(path);
            if (in) {
                text.assign((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
            } else if (!VirtualFileSystem::Global().ReadText(path, text)) {
                if (err) *err = "cannot open file";
                return false;
            }
            json j = json::parse(text);
            if (!j.is_object()) {
                if (err) *err = "root is not a JSON object";
                return false;
            }
            MaterialAsset m;
            m.name       = j.value("name", m.name);
            m.shaderPath = j.value("shaderPath", m.shaderPath);
            if (j.contains("baseColor") && j["baseColor"].is_array() && j["baseColor"].size() == 3) {
                m.baseColor = { j["baseColor"][0].get<float>(), j["baseColor"][1].get<float>(), j["baseColor"][2].get<float>() };
            }
            if (j.contains("emissive") && j["emissive"].is_array() && j["emissive"].size() == 3) {
                m.emissive = { j["emissive"][0].get<float>(), j["emissive"][1].get<float>(), j["emissive"][2].get<float>() };
            }
            m.metallic         = j.value("metallic", m.metallic);
            m.roughness        = j.value("roughness", m.roughness);
            m.ao               = j.value("ao", m.ao);
            m.alphaMode        = static_cast<AlphaMode>(std::clamp(j.value("alphaMode", 0), 0, 2));
            m.opacity          = j.value("opacity", m.opacity);
            m.alphaCutoff      = j.value("alphaCutoff", m.alphaCutoff);
            m.doubleSided      = j.value("doubleSided", m.doubleSided);
            m.shadingModel     = static_cast<ShadingModel>(std::clamp(j.value("shadingModel", 0), 0, 1));
            m.toonBands        = j.value("toonBands", m.toonBands);
            m.toonSpecStrength = j.value("toonSpecStrength", m.toonSpecStrength);
            m.toonSpecSize     = j.value("toonSpecSize", m.toonSpecSize);
            m.toonRimStrength  = j.value("toonRimStrength", m.toonRimStrength);
            if (j.contains("textures") && j["textures"].is_object()) {
                const auto& jt = j["textures"];
                m.albedoMap    = jt.value("albedo", std::string());
                m.normalMap    = jt.value("normal", std::string());
                m.metallicMap  = jt.value("metallic", std::string());
                m.roughnessMap = jt.value("roughness", std::string());
                m.aoMap        = jt.value("ao", std::string());
                m.emissiveMap  = jt.value("emissive", std::string());
            }
            out = std::move(m);
            return true;
        } catch (const std::exception& ex) {
            if (err) *err = ex.what();
            return false;
        }
    }

    // ---- CookedMeshIO (.cmesh) ---------------------------------------------

    bool CookedMeshIO::SaveToBytes(const ModelCPUData& data, std::vector<uint8_t>& out) {
        if (!data.valid) return false;
        ByteWriter w;
        w.bytes(kMeshMagic, 4);
        w.pod(kMeshVersion);
        w.str(data.sourcePath);
        w.str(data.directory);

        // Pose bounds
        w.pod(data.poseBounds.min);
        w.pod(data.poseBounds.max);
        uint8_t pbValid = data.poseBounds.valid ? 1 : 0;
        w.pod(pbValid);

        // Textures
        w.pod(static_cast<uint32_t>(data.textures.size()));
        for (const auto& t : data.textures) {
            w.str(t.key);
            w.str(t.file);
            w.pod(t.width);
            w.pod(t.height);
            uint8_t flags = (t.srgb ? 1 : 0) | (t.decoded ? 2 : 0);
            w.pod(flags);
            w.pod(static_cast<uint32_t>(t.pixels.size()));
            w.bytes(t.pixels.data(), t.pixels.size());
        }

        // Materials
        w.pod(static_cast<uint32_t>(data.materials.size()));
        for (const auto& m : data.materials) {
            w.str(m.name);
            w.pod(m.base.baseColor);
            w.pod(m.base.metallic);
            w.pod(m.base.roughness);
            w.pod(m.base.ao);
            w.pod(m.base.emissive);
            w.pod(static_cast<uint8_t>(m.base.alphaMode));
            w.pod(m.base.opacity);
            w.pod(m.base.alphaCutoff);
            w.pod(static_cast<uint8_t>(m.base.doubleSided ? 1 : 0));
            w.pod(static_cast<uint8_t>(m.base.shadingModel));
            w.pod(m.base.toonBands);
            w.pod(m.base.toonSpecStrength);
            w.pod(m.base.toonSpecSize);
            w.pod(m.base.toonRimStrength);
            w.pod(m.albedo);
            w.pod(m.normal);
            w.pod(m.metallic);
            w.pod(m.roughness);
            w.pod(m.ao);
            w.pod(m.emissive);
        }

        // Meshes
        w.pod(static_cast<uint32_t>(data.meshes.size()));
        for (const auto& mesh : data.meshes) {
            w.pod(mesh.materialIndex);
            w.pod(static_cast<uint32_t>(mesh.vertices.size()));
            w.bytes(mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex));

            w.pod(static_cast<uint32_t>(mesh.indices.size()));
            w.bytes(mesh.indices.data(), mesh.indices.size() * sizeof(unsigned int));

            for (int l = 0; l < Mesh::kLodCount; ++l) {
                w.pod(static_cast<uint32_t>(mesh.lodIndices[l].size()));
                w.bytes(mesh.lodIndices[l].data(), mesh.lodIndices[l].size() * sizeof(unsigned int));
            }

            w.pod(static_cast<uint32_t>(mesh.skin.joints.size()));
            w.bytes(mesh.skin.joints.data(), mesh.skin.joints.size() * sizeof(glm::ivec4));
            w.bytes(mesh.skin.weights.data(), mesh.skin.weights.size() * sizeof(glm::vec4));
        }

        // Skeleton
        w.pod(static_cast<uint32_t>(data.skeleton.joints.size()));
        for (const auto& j : data.skeleton.joints) {
            w.str(j.name);
            w.pod(j.parent);
            w.pod(j.localBind);
            w.pod(j.inverseBind);
        }

        // Clips
        w.pod(static_cast<uint32_t>(data.clips.clips.size()));
        for (const auto& c : data.clips.clips) {
            w.str(c.name);
            w.pod(c.frames);
            w.pod(c.joints);
            w.pod(static_cast<uint32_t>(c.local.size()));
            w.bytes(c.local.data(), c.local.size() * sizeof(glm::mat4));
        }

        out = std::move(w.buf);
        return true;
    }

    bool CookedMeshIO::Save(const ModelCPUData& data, const std::string& path) {
        std::vector<uint8_t> bytes;
        if (!SaveToBytes(data, bytes)) return false;
        return writeFileAtomic(path, bytes);
    }

    bool CookedMeshIO::LoadFromBytes(const std::vector<uint8_t>& bytes, ModelCPUData& out) {
        ByteReader r(bytes.data(), bytes.size());
        char magic[4]{};
        uint32_t ver = 0;
        if (!r.bytes(magic, 4) || std::memcmp(magic, kMeshMagic, 4) != 0) return false;
        if (!r.pod(ver) || ver != kMeshVersion) return false;

        ModelCPUData d;
        if (!r.str(d.sourcePath) || !r.str(d.directory)) return false;
        uint8_t pbValid = 0;
        if (!r.pod(d.poseBounds.min) || !r.pod(d.poseBounds.max) || !r.pod(pbValid)) return false;
        d.poseBounds.valid = (pbValid != 0);

        uint32_t texCount = 0;
        if (!r.pod(texCount)) return false;
        d.textures.resize(texCount);
        for (uint32_t i = 0; i < texCount; ++i) {
            auto& t = d.textures[i];
            uint8_t flags = 0;
            uint32_t pixLen = 0;
            if (!r.str(t.key) || !r.str(t.file) || !r.pod(t.width) || !r.pod(t.height) ||
                !r.pod(flags) || !r.pod(pixLen)) return false;
            t.srgb = (flags & 1) != 0;
            t.decoded = (flags & 2) != 0;
            t.pixels.resize(pixLen);
            if (!r.bytes(t.pixels.data(), pixLen)) return false;
        }

        uint32_t matCount = 0;
        if (!r.pod(matCount)) return false;
        d.materials.resize(matCount);
        for (uint32_t i = 0; i < matCount; ++i) {
            auto& m = d.materials[i];
            uint8_t am = 0, ds = 0, sm = 0;
            if (!r.str(m.name) || !r.pod(m.base.baseColor) || !r.pod(m.base.metallic) ||
                !r.pod(m.base.roughness) || !r.pod(m.base.ao) || !r.pod(m.base.emissive) ||
                !r.pod(am) || !r.pod(m.base.opacity) || !r.pod(m.base.alphaCutoff) ||
                !r.pod(ds) || !r.pod(sm) || !r.pod(m.base.toonBands) ||
                !r.pod(m.base.toonSpecStrength) || !r.pod(m.base.toonSpecSize) ||
                !r.pod(m.base.toonRimStrength) ||
                !r.pod(m.albedo) || !r.pod(m.normal) || !r.pod(m.metallic) ||
                !r.pod(m.roughness) || !r.pod(m.ao) || !r.pod(m.emissive)) return false;
            m.base.alphaMode = static_cast<AlphaMode>(am);
            m.base.doubleSided = (ds != 0);
            m.base.shadingModel = static_cast<ShadingModel>(sm);
        }

        uint32_t meshCount = 0;
        if (!r.pod(meshCount)) return false;
        d.meshes.resize(meshCount);
        for (uint32_t i = 0; i < meshCount; ++i) {
            auto& mesh = d.meshes[i];
            uint32_t vCnt = 0, iCnt = 0, skinCnt = 0;
            if (!r.pod(mesh.materialIndex) || !r.pod(vCnt)) return false;
            mesh.vertices.resize(vCnt);
            if (!r.bytes(mesh.vertices.data(), vCnt * sizeof(Vertex))) return false;
            if (!r.pod(iCnt)) return false;
            mesh.indices.resize(iCnt);
            if (!r.bytes(mesh.indices.data(), iCnt * sizeof(unsigned int))) return false;
            for (int l = 0; l < Mesh::kLodCount; ++l) {
                uint32_t lCnt = 0;
                if (!r.pod(lCnt)) return false;
                mesh.lodIndices[l].resize(lCnt);
                if (!r.bytes(mesh.lodIndices[l].data(), lCnt * sizeof(unsigned int))) return false;
            }
            if (!r.pod(skinCnt)) return false;
            mesh.skin.joints.resize(skinCnt);
            mesh.skin.weights.resize(skinCnt);
            if (!r.bytes(mesh.skin.joints.data(), skinCnt * sizeof(glm::ivec4)) ||
                !r.bytes(mesh.skin.weights.data(), skinCnt * sizeof(glm::vec4))) return false;
        }

        uint32_t jointCount = 0;
        if (!r.pod(jointCount)) return false;
        d.skeleton.joints.resize(jointCount);
        for (uint32_t i = 0; i < jointCount; ++i) {
            auto& j = d.skeleton.joints[i];
            if (!r.str(j.name) || !r.pod(j.parent) ||
                !r.pod(j.localBind) || !r.pod(j.inverseBind)) return false;
        }

        uint32_t clipCount = 0;
        if (!r.pod(clipCount)) return false;
        d.clips.clips.resize(clipCount);
        for (uint32_t i = 0; i < clipCount; ++i) {
            auto& c = d.clips.clips[i];
            uint32_t matLen = 0;
            if (!r.str(c.name) || !r.pod(c.frames) || !r.pod(c.joints) || !r.pod(matLen)) return false;
            c.local.resize(matLen);
            if (!r.bytes(c.local.data(), matLen * sizeof(glm::mat4))) return false;
        }

        d.valid = true;
        out = std::move(d);
        return true;
    }

    bool CookedMeshIO::Load(const std::string& path, ModelCPUData& out) {
        std::vector<uint8_t> bytes;
        if (!readAllBytes(path, bytes)) return false;
        return LoadFromBytes(bytes, out);
    }

    // ---- CookedTextureIO (.ctex) -------------------------------------------

    bool CookedTextureIO::SaveToBytes(const CookedTexture& tex, std::vector<uint8_t>& out) {
        ByteWriter w;
        w.bytes(kTexMagic, 4);
        w.pod(kTexVersion);
        w.pod(tex.width);
        w.pod(tex.height);
        w.pod(tex.channels);
        w.pod(static_cast<uint8_t>(tex.srgb ? 1 : 0));
        w.pod(static_cast<uint8_t>(tex.targetFormat));
        w.pod(static_cast<uint32_t>(tex.pixels.size()));
        w.bytes(tex.pixels.data(), tex.pixels.size());
        out = std::move(w.buf);
        return true;
    }

    bool CookedTextureIO::Save(const CookedTexture& tex, const std::string& path) {
        std::vector<uint8_t> bytes;
        if (!SaveToBytes(tex, bytes)) return false;
        return writeFileAtomic(path, bytes);
    }

    bool CookedTextureIO::LoadFromBytes(const std::vector<uint8_t>& bytes, CookedTexture& out) {
        ByteReader r(bytes.data(), bytes.size());
        char magic[4]{};
        uint32_t ver = 0;
        if (!r.bytes(magic, 4) || std::memcmp(magic, kTexMagic, 4) != 0) return false;
        if (!r.pod(ver) || ver != kTexVersion) return false;

        CookedTexture t;
        uint8_t srgbByte = 0, fmtByte = 0;
        uint32_t pixLen = 0;
        if (!r.pod(t.width) || !r.pod(t.height) || !r.pod(t.channels) ||
            !r.pod(srgbByte) || !r.pod(fmtByte) || !r.pod(pixLen)) return false;
        t.srgb = (srgbByte != 0);
        t.targetFormat = static_cast<CookedTextureFormat>(fmtByte);
        t.pixels.resize(pixLen);
        if (!r.bytes(t.pixels.data(), pixLen)) return false;
        out = std::move(t);
        return true;
    }

    bool CookedTextureIO::Load(const std::string& path, CookedTexture& out) {
        std::vector<uint8_t> bytes;
        if (!readAllBytes(path, bytes)) return false;
        return LoadFromBytes(bytes, out);
    }

    bool CookedTextureIO::CookFromFile(const std::string& srcImagePath,
                                       const std::string& dstCtexPath,
                                       int maxDimension,
                                       CookedTextureFormat targetFormat,
                                       bool srgb) {
        int srcW = 0, srcH = 0, srcComp = 0;
        stbi_set_flip_vertically_on_load_thread(0);
        unsigned char* raw = stbi_load(srcImagePath.c_str(), &srcW, &srcH, &srcComp, 4);
        if (!raw || srcW <= 0 || srcH <= 0) {
            if (raw) stbi_image_free(raw);
            return false;
        }
        int dstW = srcW;
        int dstH = srcH;
        std::vector<uint8_t> pixels(raw, raw + static_cast<std::size_t>(srcW) * srcH * 4u);
        stbi_image_free(raw);

        if (maxDimension > 0 && (dstW > maxDimension || dstH > maxDimension)) {
            const float scale = static_cast<float>(maxDimension) /
                                static_cast<float>(std::max(dstW, dstH));
            const int newW = std::max(1, static_cast<int>(dstW * scale));
            const int newH = std::max(1, static_cast<int>(dstH * scale));
            pixels = boxDownscaleRGBA(pixels.data(), dstW, dstH, newW, newH);
            dstW = newW;
            dstH = newH;
        }

        CookedTexture ct;
        ct.width = static_cast<uint32_t>(dstW);
        ct.height = static_cast<uint32_t>(dstH);
        ct.channels = 4;
        ct.srgb = srgb;
        ct.targetFormat = targetFormat;
        ct.pixels = std::move(pixels);
        return Save(ct, dstCtexPath);
    }

    // ---- Batch Asset Tree Cooker -------------------------------------------

    CookReport CookAssetTree(const std::string& assetRoot,
                             const std::string& outDir,
                             const CookProfile& profile,
                             JobSystem& /*jobs*/) {
        CookReport report;
        std::error_code ec;
        if (!fs::is_directory(assetRoot, ec)) {
            report.errors++;
            report.errorMessages.push_back("Asset root not found: " + assetRoot);
            return report;
        }
        fs::create_directories(outDir, ec);

        AssetDatabase db;
        db.Scan(assetRoot, /*writeMissingSidecars=*/false);

        json manifest;
        manifest["profile"] = profile.name;
        manifest["defaultTextureFormat"] = CookedTextureFormatName(profile.defaultTextureFormat);
        json entries = json::array();

        for (const auto& rec : db.All()) {
            const fs::path src = fs::path(assetRoot) / rec.relativePath;
            const fs::path dstBase = fs::path(outDir) / rec.relativePath;
            if (dstBase.has_parent_path()) {
                fs::create_directories(dstBase.parent_path(), ec);
            }

            std::string cookedRel = rec.relativePath;
            const ImportSettings imp = LoadImportSettings(src.string());

            if (rec.kind == AssetKind::Model && src.extension() != ".cmesh") {
                ModelCPUData cpu = Model::Decode(src.string());
                if (!cpu.valid) {
                    report.errors++;
                    report.errorMessages.push_back("Model decode failed: " + rec.relativePath);
                    continue;
                }
                const fs::path cmeshDst = dstBase.string() + ".cmesh";
                if (!CookedMeshIO::Save(cpu, cmeshDst.string())) {
                    report.errors++;
                    report.errorMessages.push_back("Failed writing .cmesh: " + rec.relativePath);
                    continue;
                }
                cookedRel = rec.relativePath + ".cmesh";
                report.modelsCooked++;
            } else if (rec.kind == AssetKind::Texture && src.extension() != ".hdr" && src.extension() != ".ctex") {
                int maxDim = imp.maxDimension;
                if (profile.maxTextureDimension > 0) {
                    maxDim = (maxDim > 0) ? std::min(maxDim, profile.maxTextureDimension)
                                          : profile.maxTextureDimension;
                }
                const fs::path ctexDst = dstBase.string() + ".ctex";
                if (!CookedTextureIO::CookFromFile(src.string(), ctexDst.string(),
                                                   maxDim, profile.defaultTextureFormat, imp.sRGB)) {
                    report.errors++;
                    report.errorMessages.push_back("Texture cook failed: " + rec.relativePath);
                    continue;
                }
                cookedRel = rec.relativePath + ".ctex";
                report.texturesCooked++;
            } else {
                fs::copy_file(src, dstBase, fs::copy_options::overwrite_existing, ec);
                if (ec) {
                    report.errors++;
                    report.errorMessages.push_back("Copy failed: " + rec.relativePath);
                    continue;
                }
                report.filesCopied++;
            }

            entries.push_back({
                { "guid",   rec.guid.ToString() },
                { "source", rec.relativePath },
                { "cooked", cookedRel },
                { "kind",   AssetKindName(rec.kind) },
            });
        }

        manifest["assets"] = std::move(entries);
        std::ofstream mf(fs::path(outDir) / "asset_manifest.json");
        if (mf) {
            mf << manifest.dump(2) << "\n";
        }
        return report;
    }

} // namespace MyCoreEngine
