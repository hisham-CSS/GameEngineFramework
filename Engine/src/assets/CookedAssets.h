#pragma once
// Binary cooked assets (.cmesh, .ctex) and standalone Material assets (.mat).
//
// .cmesh (CSMS v1): serializes a complete ModelCPUData (vertices, indices,
//   precomputed meshoptimizer LODs, skinning weights, material scalars,
//   skeleton joints, 60 Hz clips, poseBounds, and embedded textures). Loading a
//   .cmesh requires ZERO Assimp and ZERO meshoptimizer work at runtime.
// .ctex  (CSTX v1): stores cooked image dimensions, mip0 (downscaled to
//   ImportSettings::maxDimension), sRGB flag, and target hardware format tag.
// .mat   (JSON v1): standalone authored material asset referencing shader &
//   texture paths/GUIDs.

#include "../core/Core.h"
#include "../core/Material.h"
#include "../core/Model.h"

#include <cstdint>
#include <string>
#include <vector>

namespace MyCoreEngine {

    enum class CookedTextureFormat : uint8_t {
        RGBA8     = 0,
        BC7       = 1,
        BC5       = 2,
        ASTC_6x6  = 3,
        BasisU    = 4
    };

    ENGINE_API const char* CookedTextureFormatName(CookedTextureFormat fmt);

    struct ENGINE_API CookedTexture {
        uint32_t            width = 0;
        uint32_t            height = 0;
        uint8_t             channels = 4;
        bool                srgb = true;
        CookedTextureFormat targetFormat = CookedTextureFormat::RGBA8;
        std::vector<uint8_t> pixels; // RGBA8 mip0 payload (or encoded block bytes)
    };

    struct ENGINE_API MaterialAsset {
        static constexpr int kVersion = 1;

        std::string name = "Material";
        std::string shaderPath = "Exported/Shaders/frag.glsl";

        glm::vec3    baseColor{ 1.0f };
        float        metallic = 0.0f;
        float        roughness = 0.5f;
        float        ao = 1.0f;
        glm::vec3    emissive{ 0.0f };
        AlphaMode    alphaMode = AlphaMode::Opaque;
        float        opacity = 1.0f;
        float        alphaCutoff = 0.5f;
        bool         doubleSided = false;
        ShadingModel shadingModel = ShadingModel::PBR;
        int          toonBands = 4;
        float        toonSpecStrength = 0.35f;
        float        toonSpecSize = 0.5f;
        float        toonRimStrength = 0.25f;

        std::string albedoMap;
        std::string normalMap;
        std::string metallicMap;
        std::string roughnessMap;
        std::string aoMap;
        std::string emissiveMap;

        void ApplyScalarsTo(Material& dst) const;
        static MaterialAsset FromMaterial(const Material& src, const std::string& name = "Material");

        static bool Save(const MaterialAsset& mat, const std::string& path);
        static bool Load(const std::string& path, MaterialAsset& out, std::string* err = nullptr);
    };

    class ENGINE_API CookedMeshIO {
    public:
        static bool SaveToBytes(const ModelCPUData& data, std::vector<uint8_t>& out);
        static bool Save(const ModelCPUData& data, const std::string& path);
        static bool LoadFromBytes(const std::vector<uint8_t>& bytes, ModelCPUData& out);
        static bool Load(const std::string& path, ModelCPUData& out);
    };

    class ENGINE_API CookedTextureIO {
    public:
        // Decodes an image file via ImageIO/stb, box-downscales if larger than
        // `maxDimension` (> 0), and writes a .ctex binary file.
        static bool CookFromFile(const std::string& srcImagePath,
                                 const std::string& dstCtexPath,
                                 int maxDimension = 0,
                                 CookedTextureFormat targetFormat = CookedTextureFormat::RGBA8,
                                 bool srgb = true);

        static bool SaveToBytes(const CookedTexture& tex, std::vector<uint8_t>& out);
        static bool Save(const CookedTexture& tex, const std::string& path);
        static bool LoadFromBytes(const std::vector<uint8_t>& bytes, CookedTexture& out);
        static bool Load(const std::string& path, CookedTexture& out);
    };

    struct ENGINE_API CookProfile {
        std::string         name = "desktop";
        CookedTextureFormat defaultTextureFormat = CookedTextureFormat::BC7;
        int                 maxTextureDimension = 0; // 0 = honor per-asset .import
    };

    struct ENGINE_API CookReport {
        int modelsCooked = 0;
        int texturesCooked = 0;
        int filesCopied = 0;
        int errors = 0;
        std::vector<std::string> errorMessages;
    };

    class JobSystem;

    // Walks `assetRoot`, cooks models -> .cmesh, textures -> .ctex, copies
    // scenes/prefabs/UI/shaders/materials, and writes `asset_manifest.json`
    // into `outDir`.
    ENGINE_API CookReport CookAssetTree(const std::string& assetRoot,
                                        const std::string& outDir,
                                        const CookProfile& profile,
                                        JobSystem& jobs);

} // namespace MyCoreEngine
