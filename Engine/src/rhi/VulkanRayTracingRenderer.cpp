#include "VulkanRayTracingRenderer.h"
#include "ShaderCompiler.h"
#include "../core/Components.h"
#include "../core/Log.h"
#include "../core/Scene.h"

#include <glm/gtc/matrix_transform.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <unordered_map>

namespace MyCoreEngine {

    namespace {

        constexpr uint32_t kAtlasGrid     = 4;
        constexpr uint32_t kTileSize      = 512;
        constexpr uint32_t kAtlasSize     = kAtlasGrid * kTileSize;    // 2048x2048 RGBA8 (16 tiles)
        constexpr uint32_t kOrmTileSize   = 256;
        constexpr uint32_t kOrmAtlasSize  = kAtlasGrid * kOrmTileSize; // 1024x1024 RGBA8 (16 tiles)
        constexpr uint32_t kMaxEnvW       = 1024;
        constexpr uint32_t kMaxEnvH       = 512;
        constexpr uint32_t kMaxLights     = 64;

        struct alignas(16) SceneRayParamsUBO {
            uint32_t width;
            uint32_t height;
            uint32_t lightCount;
            uint32_t frameIndex;
            float    cameraPos[4];     // xyz = eye,     w = fovTan
            float    cameraForward[4]; // xyz = forward, w = featureFlags
            float    cameraRight[4];   // xyz = right,   w = iblIntensity
            float    cameraUp[4];      // xyz = up,      w = skyIntensity
            float    sunDir[4];        // xyz = toSun,   w = sunIntensity
            float    sunColor[4];      // xyz = color,   w = timeSeconds
            float    envZenith[4];     // xyz = zenith,  w = drawSkybox (1/0)
            float    envHorizon[4];    // xyz = horizon, w = envSunIntensity
            float    envGround[4];     // xyz = ground,  w = 0
        };

        struct alignas(16) DenoiseParamsUBO {
            uint32_t width;
            uint32_t height;
            uint32_t frameIndex;
            uint32_t flags;            // bit0=temporal, bit1=spatial, bit2=historyValid
            float    cameraPos[4];     // xyz = curr eye,     w = curr fovTan
            float    cameraForward[4]; // xyz = curr forward, w = temporalAlpha
            float    cameraRight[4];   // xyz = curr right,   w = exposure
            float    cameraUp[4];      // xyz = curr up,      w = 0
            float    prevCamPos[4];    // xyz = prev eye,     w = prev fovTan
            float    prevCamForward[4];
            float    prevCamRight[4];
            float    prevCamUp[4];
        };

        struct alignas(16) RTInstanceInfoGPU {
            uint32_t vertexOffset;
            float    metallic;
            float    roughness;
            uint32_t flags;            // bit0=normalMap, bit1=roughMap, bit2=metalMap, bit3=aoMap,
                                       // bit4=isToon, bit5=alphaMask, bit6=alphaBlend
            float    baseColor[4];     // rgb = linear baseColor, a = scalar ao
            float    albedoRect[4];    // u0, v0, uSpan, vSpan
            float    normalRect[4];    // u0, v0, uSpan, vSpan
            float    ormRect[4];       // u0, v0, uSpan, vSpan
            float    emissive[4];      // rgb = linear emissive, a = opacity (Blend) or alphaCutoff (Mask)
            float    toonParams[4];    // x = bands, y = specStrength, z = specSize, w = rimStrength
        };

        struct alignas(16) RTVertexAttrGPU {
            float normalAndU[4];       // nx, ny, nz, u
            float tangentAndV[4];      // tx, ty, tz, v
            float bitangentSign[4];    // sign (+1 or -1), 0, 0, 0
        };

        struct alignas(16) RTLightGPU {
            float posAndRange[4];
            float colorAndInt[4];
            float dirAndType[4];
            float coneCos[4];
        };

        void mat4ToRowMajor3x4(const glm::mat4& m, float out[12]) {
            out[0] = m[0][0]; out[1] = m[1][0]; out[2]  = m[2][0]; out[3]  = m[3][0];
            out[4] = m[0][1]; out[5] = m[1][1]; out[6]  = m[2][1]; out[7]  = m[3][1];
            out[8] = m[0][2]; out[9] = m[1][2]; out[10] = m[2][2]; out[11] = m[3][2];
        }

        void computeTriangleTangent(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2,
                                    const glm::vec2& uv0, const glm::vec2& uv1, const glm::vec2& uv2,
                                    const glm::vec3& fallbackN,
                                    glm::vec3& outT, float& outSign) {
            const glm::vec3 e1 = p1 - p0;
            const glm::vec3 e2 = p2 - p0;
            const glm::vec2 d1 = uv1 - uv0;
            const glm::vec2 d2 = uv2 - uv0;
            const float det = d1.x * d2.y - d2.x * d1.y;
            if (std::abs(det) > 1e-7f) {
                const float inv = 1.0f / det;
                const glm::vec3 t = (e1 * d2.y - e2 * d1.y) * inv;
                const glm::vec3 b = (e2 * d1.x - e1 * d2.x) * inv;
                const float tl = glm::length(t);
                if (tl > 1e-6f) {
                    outT = t / tl;
                    outSign = (glm::dot(glm::cross(fallbackN, outT), b) < 0.0f) ? -1.0f : 1.0f;
                    return;
                }
            }
            const glm::vec3 up = (std::abs(fallbackN.y) < 0.99f) ? glm::vec3(0.f, 1.f, 0.f) : glm::vec3(1.f, 0.f, 0.f);
            outT = glm::normalize(glm::cross(up, fallbackN));
            outSign = 1.0f;
        }

        void makeUnitCubeGeometry(std::vector<float>& outPos, std::vector<RTVertexAttrGPU>& outAttrs) {
            const float v[8][3] = {
                {-0.5f,-0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f},
                {-0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}
            };
            const int faces[6][6] = {
                {0,1,2, 0,2,3}, {4,6,5, 4,7,6}, {0,4,5, 0,5,1},
                {3,2,6, 3,6,7}, {0,3,7, 0,7,4}, {1,5,6, 1,6,2},
            };
            const float fn[6][3] = {
                {0,0,-1}, {0,0,1}, {0,-1,0}, {0,1,0}, {-1,0,0}, {1,0,0}
            };
            const float ft[6][3] = {
                {1,0,0}, {-1,0,0}, {1,0,0}, {1,0,0}, {0,0,1}, {0,0,-1}
            };
            const float uvs[6][2] = { {0,0}, {1,0}, {1,1}, {0,0}, {1,1}, {0,1} };
            outPos.reserve(36 * 3);
            outAttrs.reserve(36);
            for (int f = 0; f < 6; ++f) {
                for (int k = 0; k < 6; ++k) {
                    const int i = faces[f][k];
                    outPos.push_back(v[i][0]);
                    outPos.push_back(v[i][1]);
                    outPos.push_back(v[i][2]);
                    RTVertexAttrGPU a{};
                    a.normalAndU[0] = fn[f][0];
                    a.normalAndU[1] = fn[f][1];
                    a.normalAndU[2] = fn[f][2];
                    a.normalAndU[3] = uvs[k][0];
                    a.tangentAndV[0] = ft[f][0];
                    a.tangentAndV[1] = ft[f][1];
                    a.tangentAndV[2] = ft[f][2];
                    a.tangentAndV[3] = uvs[k][1];
                    a.bitangentSign[0] = 1.0f;
                    outAttrs.push_back(a);
                }
            }
        }

        void pushTriangleAttrs(const Vertex& v0, const Vertex& v1, const Vertex& v2,
                               std::vector<RTVertexAttrGPU>& outAttrs) {
            glm::vec3 faceN = glm::cross(v1.Position - v0.Position, v2.Position - v0.Position);
            const float fl = glm::length(faceN);
            faceN = (fl > 1e-6f) ? (faceN / fl) : glm::vec3(0.f, 1.f, 0.f);

            glm::vec3 triT(1.f, 0.f, 0.f);
            float triSign = 1.0f;
            computeTriangleTangent(v0.Position, v1.Position, v2.Position,
                                   v0.TexCoords, v1.TexCoords, v2.TexCoords,
                                   faceN, triT, triSign);

            auto emit = [&](const Vertex& v) {
                const float l = glm::length(v.Normal);
                const glm::vec3 nn = (l > 1e-4f) ? (v.Normal / l) : faceN;
                glm::vec3 tt = triT - nn * glm::dot(nn, triT);
                const float tl = glm::length(tt);
                if (tl > 1e-5f) {
                    tt /= tl;
                } else {
                    const glm::vec3 up = (std::abs(nn.y) < 0.99f) ? glm::vec3(0.f, 1.f, 0.f) : glm::vec3(1.f, 0.f, 0.f);
                    tt = glm::normalize(glm::cross(up, nn));
                }
                RTVertexAttrGPU a{};
                a.normalAndU[0] = nn.x;
                a.normalAndU[1] = nn.y;
                a.normalAndU[2] = nn.z;
                a.normalAndU[3] = v.TexCoords.x;
                a.tangentAndV[0] = tt.x;
                a.tangentAndV[1] = tt.y;
                a.tangentAndV[2] = tt.z;
                a.tangentAndV[3] = v.TexCoords.y;
                a.bitangentSign[0] = triSign;
                outAttrs.push_back(a);
            };
            emit(v0);
            emit(v1);
            emit(v2);
        }

        void tileRect(uint32_t tileIdx, uint32_t atlasSize, float outRect[4]) {
            const uint32_t tx = tileIdx % kAtlasGrid;
            const uint32_t ty = tileIdx / kAtlasGrid;
            const float pad = 1.0f / static_cast<float>(atlasSize);
            const float inv = 1.0f / static_cast<float>(kAtlasGrid);
            outRect[0] = tx * inv + pad;
            outRect[1] = ty * inv + pad;
            outRect[2] = inv - 2.0f * pad;
            outRect[3] = inv - 2.0f * pad;
        }

        // Reusable 4x4 RGBA8 tiled texture atlas (used for Albedo and Normal maps).
        struct TiledAtlas {
            uint32_t atlasSize = kAtlasSize;
            uint32_t tileSize  = kTileSize;
            std::vector<uint8_t> pixels;
            std::unordered_map<std::string, uint32_t> tileByPath;
            uint32_t nextTile = 1;
            RHITextureHandle tex{};
            bool dirty = true;

            void init(uint8_t r, uint8_t g, uint8_t b, uint8_t a, uint32_t sz = kAtlasSize, uint32_t tsz = kTileSize) {
                atlasSize = sz;
                tileSize  = tsz;
                pixels.resize(static_cast<size_t>(atlasSize) * atlasSize * 4u);
                for (size_t i = 0; i < static_cast<size_t>(atlasSize) * atlasSize; ++i) {
                    pixels[i * 4u + 0u] = r;
                    pixels[i * 4u + 1u] = g;
                    pixels[i * 4u + 2u] = b;
                    pixels[i * 4u + 3u] = a;
                }
                tileByPath.clear();
                nextTile = 1;
                dirty = true;
            }

            uint32_t getOrLoad(const std::string& path, const char* tag) {
                if (path.empty()) return 0;
                auto it = tileByPath.find(path);
                if (it != tileByPath.end()) return it->second;
                if (nextTile >= kAtlasGrid * kAtlasGrid) return 0;

                stbi_set_flip_vertically_on_load_thread(1);
                int w = 0, h = 0, c = 0;
                unsigned char* src = stbi_load(path.c_str(), &w, &h, &c, 4);
                if (!src || w <= 0 || h <= 0) {
                    if (src) stbi_image_free(src);
                    tileByPath[path] = 0;
                    return 0;
                }

                const uint32_t tileIdx = nextTile++;
                const uint32_t tx = (tileIdx % kAtlasGrid) * tileSize;
                const uint32_t ty = (tileIdx / kAtlasGrid) * tileSize;

                for (uint32_t y = 0; y < tileSize; ++y) {
                    const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(h) / static_cast<float>(tileSize) - 0.5f;
                    const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, h - 1);
                    const int y1 = std::min(y0 + 1, h - 1);
                    const float wy = std::clamp(fy - y0, 0.0f, 1.0f);
                    for (uint32_t x = 0; x < tileSize; ++x) {
                        const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(w) / static_cast<float>(tileSize) - 0.5f;
                        const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, w - 1);
                        const int x1 = std::min(x0 + 1, w - 1);
                        const float wx = std::clamp(fx - x0, 0.0f, 1.0f);

                        const uint8_t* p00 = src + (static_cast<size_t>(y0) * w + x0) * 4u;
                        const uint8_t* p10 = src + (static_cast<size_t>(y0) * w + x1) * 4u;
                        const uint8_t* p01 = src + (static_cast<size_t>(y1) * w + x0) * 4u;
                        const uint8_t* p11 = src + (static_cast<size_t>(y1) * w + x1) * 4u;

                        uint8_t* dst = pixels.data() + (static_cast<size_t>(ty + y) * atlasSize + (tx + x)) * 4u;
                        for (int ch = 0; ch < 4; ++ch) {
                            const float top = p00[ch] * (1.f - wx) + p10[ch] * wx;
                            const float bot = p01[ch] * (1.f - wx) + p11[ch] * wx;
                            dst[ch] = static_cast<uint8_t>(std::clamp(top * (1.f - wy) + bot * wy + 0.5f, 0.0f, 255.0f));
                        }
                    }
                }
                stbi_image_free(src);
                tileByPath[path] = tileIdx;
                dirty = true;
                CSE_LOG_INFO("RHI", std::string("Vulkan RT ") + tag + " Atlas: tile " +
                                    std::to_string(tileIdx) + " <- " + path);
                return tileIdx;
            }

            bool sync(IRHIBackend* rhi, const char* debugName) {
                if (!dirty && tex.IsValid()) return true;
                if (tex.IsValid()) {
                    rhi->DestroyTexture(tex);
                    tex = {};
                }
                RHITextureDesc td;
                td.width = atlasSize;
                td.height = atlasSize;
                td.format = TextureFormat::RGBA8_UNORM;
                td.initialData = pixels.data();
                td.debugName = debugName;
                tex = rhi->CreateTexture(td);
                if (!tex.IsValid()) return false;
                dirty = false;
                return true;
            }

            void destroy(IRHIBackend* rhi) {
                if (tex.IsValid() && rhi) rhi->DestroyTexture(tex);
                tex = {};
                dirty = true;
            }
        };

        void sampleChannelIntoTile(const uint8_t* src, int w, int h, int srcChannel,
                                   uint8_t* atlasPixels, uint32_t atlasSize, uint32_t tileSize,
                                   uint32_t tileIdx, int dstChannel) {
            const uint32_t tx = (tileIdx % kAtlasGrid) * tileSize;
            const uint32_t ty = (tileIdx / kAtlasGrid) * tileSize;
            for (uint32_t y = 0; y < tileSize; ++y) {
                const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(h) / static_cast<float>(tileSize) - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, h - 1);
                const int y1 = std::min(y0 + 1, h - 1);
                const float wy = std::clamp(fy - y0, 0.0f, 1.0f);
                for (uint32_t x = 0; x < tileSize; ++x) {
                    const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(w) / static_cast<float>(tileSize) - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, w - 1);
                    const int x1 = std::min(x0 + 1, w - 1);
                    const float wx = std::clamp(fx - x0, 0.0f, 1.0f);
                    const float p00 = src[(static_cast<size_t>(y0) * w + x0) * 4u + srcChannel];
                    const float p10 = src[(static_cast<size_t>(y0) * w + x1) * 4u + srcChannel];
                    const float p01 = src[(static_cast<size_t>(y1) * w + x0) * 4u + srcChannel];
                    const float p11 = src[(static_cast<size_t>(y1) * w + x1) * 4u + srcChannel];
                    const float top = p00 * (1.f - wx) + p10 * wx;
                    const float bot = p01 * (1.f - wx) + p11 * wx;
                    uint8_t* dst = atlasPixels + (static_cast<size_t>(ty + y) * atlasSize + (tx + x)) * 4u;
                    dst[dstChannel] = static_cast<uint8_t>(std::clamp(top * (1.f - wy) + bot * wy + 0.5f, 0.0f, 255.0f));
                }
            }
        }

    } // namespace

    struct VulkanRayTracingRenderer::Impl {
        struct CachedBlas {
            RHIBufferHandle      vb{};
            RHIAccelStructHandle blas{};
            uint32_t             vertexOffset = 0; // in RTVertexAttrGPU elements
            size_t               materialSlot = 0; // index into Model::Materials() & MaterialOverrides::byIndex
        };

        struct CachedModelBlas {
            std::vector<CachedBlas> groups;
        };

        IRHIBackend*     rhi = nullptr;
        bool             initialized = false;
        RHIShaderHandle  rtShader{};
        RHIShaderHandle  denoiseShader{};
        RHIBufferHandle  rtUbo{};
        RHIBufferHandle  denoiseUbo{};

        // Per-resolution render targets:
        //  currHdrTex       (RGBA16F)  <- Pass 1 output radiance
        //  gbufTex[0/1]     (RGBA16F)  <- Pass 1 ping-pong (normal.xyz, hitDist)
        //  historyHdr[0/1]  (RGBA16F)  <- Pass 2 ping-pong temporally accumulated HDR
        //  outputTex        (RGBA8)    <- Pass 2 final tone-mapped display (Win32 shared!)
        RHITextureHandle currHdrTex{};
        RHITextureHandle gbufTex[2]{};
        RHITextureHandle historyHdr[2]{};
        RHITextureHandle outputTex{};
        uint32_t         outputW = 0;
        uint32_t         outputH = 0;
        uint64_t         outputTexVersion = 0;

        CachedBlas       cubeBlas{};
        std::unordered_map<const Model*, CachedModelBlas> modelBlasCache;

        // Global packed vertex normals + tangents + UVs across all cached BLASes
        std::vector<RTVertexAttrGPU> allAttrs;
        RHIBufferHandle              attrsBuf{};
        bool                         attrsDirty = true;

        // Per-frame instance material/atlas table + dynamic lights buffer
        RHIBufferHandle              instancesBuf{};
        size_t                       instancesBufBytes = 0;
        RHIBufferHandle              lightsBuf{};

        // 3 PBR Atlases (Albedo, Tangent-Space Normal, Packed ORM: R=AO, G=Rough, B=Metal)
        TiledAtlas albedoAtlas;
        TiledAtlas normalAtlas;
        TiledAtlas ormAtlas;
        std::unordered_map<std::string, uint32_t> ormTileByKey;

        // Equirectangular HDRI skybox (RGBA32F linear)
        RHITextureHandle envMapTex{};
        std::string      loadedHdriPath;
        bool             hasHdrEnv = false;

        // TLAS + scene dirty hashes
        RHIAccelStructHandle tlas{};
        uint32_t             tlasCapacity = 0;
        uint64_t             lastSceneHash = 0;
        bool                 haveSceneHash = false;
        uint64_t             lastLightsHash = 0;
        bool                 haveLightsHash = false;
        uint32_t             cachedInstanceCount = 0;

        // Temporal accumulation camera history
        uint32_t  frameIndex = 0;
        bool      historyValid = false;
        glm::vec3 prevCamPos{ 0.f };
        glm::vec3 prevCamFwd{ 0.f, 0.f, -1.f };
        glm::vec3 prevCamRight{ 1.f, 0.f, 0.f };
        glm::vec3 prevCamUp{ 0.f, 1.f, 0.f };
        float     prevFovTan = 0.577f;

        uint32_t    lastInstanceCount = 0;
        float       lastGpuMs = 0.0f;
        std::string lastError;

        uint32_t getOrPackOrmTile(const std::string& aoPath,
                                  const std::string& roughPath,
                                  const std::string& metalPath,
                                  uint32_t& outFlags) {
            if (aoPath.empty() && roughPath.empty() && metalPath.empty()) return 0;
            const std::string key = aoPath + "|" + roughPath + "|" + metalPath;
            auto it = ormTileByKey.find(key);
            if (it != ormTileByKey.end()) {
                if (!roughPath.empty()) outFlags |= 2u;
                if (!metalPath.empty()) outFlags |= 4u;
                if (!aoPath.empty())    outFlags |= 8u;
                return it->second;
            }
            if (ormAtlas.nextTile >= kAtlasGrid * kAtlasGrid) return 0;

            const uint32_t tileIdx = ormAtlas.nextTile++;
            const bool gltfCombinedMR = (!roughPath.empty() && roughPath == metalPath);
            bool anyLoaded = false;

            auto loadAndBlit = [&](const std::string& p, int srcCh, int dstCh, uint32_t bit) {
                if (p.empty()) return;
                stbi_set_flip_vertically_on_load_thread(1);
                int w = 0, h = 0, c = 0;
                unsigned char* src = stbi_load(p.c_str(), &w, &h, &c, 4);
                if (!src || w <= 0 || h <= 0) {
                    if (src) stbi_image_free(src);
                    return;
                }
                sampleChannelIntoTile(src, w, h, srcCh,
                                      ormAtlas.pixels.data(), ormAtlas.atlasSize, ormAtlas.tileSize,
                                      tileIdx, dstCh);
                stbi_image_free(src);
                outFlags |= bit;
                anyLoaded = true;
            };

            if (gltfCombinedMR) {
                stbi_set_flip_vertically_on_load_thread(1);
                int w = 0, h = 0, c = 0;
                unsigned char* src = stbi_load(roughPath.c_str(), &w, &h, &c, 4);
                if (src && w > 0 && h > 0) {
                    if (aoPath == roughPath) {
                        sampleChannelIntoTile(src, w, h, 0, ormAtlas.pixels.data(), ormAtlas.atlasSize, ormAtlas.tileSize, tileIdx, 0);
                        outFlags |= 8u;
                    }
                    sampleChannelIntoTile(src, w, h, 1, ormAtlas.pixels.data(), ormAtlas.atlasSize, ormAtlas.tileSize, tileIdx, 1);
                    sampleChannelIntoTile(src, w, h, 2, ormAtlas.pixels.data(), ormAtlas.atlasSize, ormAtlas.tileSize, tileIdx, 2);
                    outFlags |= (2u | 4u);
                    anyLoaded = true;
                }
                if (src) stbi_image_free(src);
                if (!aoPath.empty() && aoPath != roughPath) {
                    loadAndBlit(aoPath, 0, 0, 8u);
                }
            } else {
                loadAndBlit(aoPath,    0, 0, 8u);
                loadAndBlit(roughPath, 0, 1, 2u);
                loadAndBlit(metalPath, 0, 2, 4u);
            }

            if (!anyLoaded) {
                ormAtlas.nextTile--;
                ormTileByKey[key] = 0;
                return 0;
            }
            ormTileByKey[key] = tileIdx;
            ormAtlas.dirty = true;
            CSE_LOG_INFO("RHI", "Vulkan RT ORM Atlas: packed tile " + std::to_string(tileIdx) +
                                " (AO/Rough/Metal)");
            return tileIdx;
        }

        bool ensureEnvMap(const Scene& scene) {
            const auto& env = scene.Environment();
            const bool wantHdri = (env.source == EnvironmentSettings::Source::HDRi) && !env.hdriPath.empty();
            const std::string targetPath = wantHdri ? env.hdriPath : std::string();

            if (envMapTex.IsValid() && targetPath == loadedHdriPath) {
                return true;
            }
            if (envMapTex.IsValid()) {
                rhi->DestroyTexture(envMapTex);
                envMapTex = {};
            }
            loadedHdriPath = targetPath;
            hasHdrEnv = false;

            if (!targetPath.empty()) {
                stbi_set_flip_vertically_on_load_thread(0); // equirectangular HDR v=0 is zenith (+Y)
                int w = 0, h = 0, c = 0;
                float* src = stbi_loadf(targetPath.c_str(), &w, &h, &c, 4);
                if (src && w > 0 && h > 0) {
                    const uint32_t outW = std::min<uint32_t>(static_cast<uint32_t>(w), kMaxEnvW);
                    const uint32_t outH = std::min<uint32_t>(static_cast<uint32_t>(h), kMaxEnvH);
                    std::vector<float> rgba(static_cast<size_t>(outW) * outH * 4u);
                    for (uint32_t y = 0; y < outH; ++y) {
                        const int sy = std::clamp(static_cast<int>((y + 0.5f) * h / outH), 0, h - 1);
                        for (uint32_t x = 0; x < outW; ++x) {
                            const int sx = std::clamp(static_cast<int>((x + 0.5f) * w / outW), 0, w - 1);
                            const float* sp = src + (static_cast<size_t>(sy) * w + sx) * 4u;
                            float* dp = rgba.data() + (static_cast<size_t>(y) * outW + x) * 4u;
                            dp[0] = std::isfinite(sp[0]) ? std::clamp(sp[0], 0.0f, 64.0f) : 0.0f;
                            dp[1] = std::isfinite(sp[1]) ? std::clamp(sp[1], 0.0f, 64.0f) : 0.0f;
                            dp[2] = std::isfinite(sp[2]) ? std::clamp(sp[2], 0.0f, 64.0f) : 0.0f;
                            dp[3] = 1.0f;
                        }
                    }
                    stbi_image_free(src);

                    RHITextureDesc td;
                    td.width = outW;
                    td.height = outH;
                    td.format = TextureFormat::RGBA32F;
                    td.initialData = rgba.data();
                    td.debugName = "RT_HDRI_EnvMap";
                    envMapTex = rhi->CreateTexture(td);
                    if (envMapTex.IsValid()) {
                        hasHdrEnv = true;
                        CSE_LOG_INFO("RHI", "Vulkan RT IBL: loaded HDRI " + targetPath +
                                            " (" + std::to_string(outW) + "x" + std::to_string(outH) + " RGBA32F)");
                        return true;
                    }
                } else if (src) {
                    stbi_image_free(src);
                }
            }

            // 1x1 neutral fallback texture so binding 10 is always valid
            const float fallback[4] = { 0.4f, 0.5f, 0.65f, 1.0f };
            RHITextureDesc td;
            td.width = 1;
            td.height = 1;
            td.format = TextureFormat::RGBA32F;
            td.initialData = fallback;
            td.debugName = "RT_EnvFallback";
            envMapTex = rhi->CreateTexture(td);
            return envMapTex.IsValid();
        }

        bool syncAttrsBuffer() {
            if (!attrsDirty && attrsBuf.IsValid()) return true;
            if (attrsBuf.IsValid()) {
                rhi->DestroyBuffer(attrsBuf);
                attrsBuf = {};
            }
            if (allAttrs.empty()) return false;
            RHIBufferDesc bd;
            bd.sizeBytes = allAttrs.size() * sizeof(RTVertexAttrGPU);
            bd.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
            bd.structStride = sizeof(RTVertexAttrGPU);
            bd.initialData = allAttrs.data();
            bd.debugName = "RTVertexAttrs";
            attrsBuf = rhi->CreateBuffer(bd);
            if (!attrsBuf.IsValid()) return false;
            attrsDirty = false;
            return true;
        }

        bool createBlasFromTriangles(const std::vector<float>& positions,
                                     const std::vector<RTVertexAttrGPU>& attrs,
                                     const char* debugName,
                                     CachedBlas& out) {
            const uint32_t vertCount = static_cast<uint32_t>(positions.size() / 3u);
            if (vertCount < 3u || attrs.size() != vertCount) return false;

            RHIBufferDesc vbd;
            vbd.sizeBytes = positions.size() * sizeof(float);
            vbd.usageFlags = static_cast<uint32_t>(BufferUsage::Vertex) |
                             static_cast<uint32_t>(BufferUsage::AccelInput);
            vbd.initialData = positions.data();
            vbd.debugName = std::string(debugName) + "_VB";
            out.vb = rhi->CreateBuffer(vbd);
            if (!out.vb.IsValid()) return false;

            RHIAccelStructDesc bd;
            bd.type = AccelStructType::BottomLevel;
            bd.maxPrimitivesOrInstances = vertCount / 3u;
            bd.debugName = std::string(debugName) + "_BLAS";
            out.blas = rhi->CreateAccelerationStructure(bd);
            if (!out.blas.IsValid()) {
                rhi->DestroyBuffer(out.vb);
                out.vb = {};
                return false;
            }
            if (!rhi->BuildBottomLevelAS(out.blas, out.vb, vertCount, sizeof(float) * 3u)) {
                rhi->DestroyAccelerationStructure(out.blas);
                rhi->DestroyBuffer(out.vb);
                out.blas = {};
                out.vb = {};
                return false;
            }
            out.vertexOffset = static_cast<uint32_t>(allAttrs.size());
            allAttrs.insert(allAttrs.end(), attrs.begin(), attrs.end());
            attrsDirty = true;
            return true;
        }

        const CachedModelBlas& getOrCreateModelBlas(const Model* model) {
            auto it = modelBlasCache.find(model);
            if (it != modelBlasCache.end()) return it->second;

            // Group triangles by mesh.MaterialIndex() so every material slot gets its
            // own sub-BLAS and honors MaterialOverrides::byIndex[slot] identically to OpenGL.
            struct Bucket {
                std::vector<float>           positions;
                std::vector<RTVertexAttrGPU> attrs;
            };
            std::map<size_t, Bucket> buckets;

            for (const auto& mesh : model->Meshes()) {
                const size_t slot = mesh.MaterialIndex();
                auto& b = buckets[slot];
                const auto& verts = mesh.Vertices();
                const auto& inds  = mesh.Indices();
                if (inds.size() >= 3) {
                    b.positions.reserve(b.positions.size() + inds.size() * 3u);
                    b.attrs.reserve(b.attrs.size() + inds.size());
                    for (size_t i = 0; i + 2 < inds.size(); i += 3) {
                        const uint32_t i0 = inds[i + 0];
                        const uint32_t i1 = inds[i + 1];
                        const uint32_t i2 = inds[i + 2];
                        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;
                        const Vertex& v0 = verts[i0];
                        const Vertex& v1 = verts[i1];
                        const Vertex& v2 = verts[i2];
                        b.positions.push_back(v0.Position.x); b.positions.push_back(v0.Position.y); b.positions.push_back(v0.Position.z);
                        b.positions.push_back(v1.Position.x); b.positions.push_back(v1.Position.y); b.positions.push_back(v1.Position.z);
                        b.positions.push_back(v2.Position.x); b.positions.push_back(v2.Position.y); b.positions.push_back(v2.Position.z);
                        pushTriangleAttrs(v0, v1, v2, b.attrs);
                    }
                } else if (verts.size() >= 3) {
                    for (size_t i = 0; i + 2 < verts.size(); i += 3) {
                        const Vertex& v0 = verts[i + 0];
                        const Vertex& v1 = verts[i + 1];
                        const Vertex& v2 = verts[i + 2];
                        b.positions.push_back(v0.Position.x); b.positions.push_back(v0.Position.y); b.positions.push_back(v0.Position.z);
                        b.positions.push_back(v1.Position.x); b.positions.push_back(v1.Position.y); b.positions.push_back(v1.Position.z);
                        b.positions.push_back(v2.Position.x); b.positions.push_back(v2.Position.y); b.positions.push_back(v2.Position.z);
                        pushTriangleAttrs(v0, v1, v2, b.attrs);
                    }
                }
            }

            CachedModelBlas result;
            for (auto& [slot, b] : buckets) {
                CachedBlas cb{};
                cb.materialSlot = slot;
                const std::string tag = "ModelSlot" + std::to_string(slot);
                if (b.positions.size() >= 9 && createBlasFromTriangles(b.positions, b.attrs, tag.c_str(), cb)) {
                    result.groups.push_back(cb);
                }
            }
            if (result.groups.empty()) {
                result.groups.push_back(cubeBlas);
            }
            auto [insIt, _] = modelBlasCache.emplace(model, std::move(result));
            return insIt->second;
        }

        void destroyResolutionTargets() {
            if (!rhi) return;
            if (currHdrTex.IsValid())    { rhi->DestroyTexture(currHdrTex);    currHdrTex = {}; }
            if (gbufTex[0].IsValid())    { rhi->DestroyTexture(gbufTex[0]);    gbufTex[0] = {}; }
            if (gbufTex[1].IsValid())    { rhi->DestroyTexture(gbufTex[1]);    gbufTex[1] = {}; }
            if (historyHdr[0].IsValid()) { rhi->DestroyTexture(historyHdr[0]); historyHdr[0] = {}; }
            if (historyHdr[1].IsValid()) { rhi->DestroyTexture(historyHdr[1]); historyHdr[1] = {}; }
            if (outputTex.IsValid())     { rhi->DestroyTexture(outputTex);     outputTex = {}; }
            outputW = 0;
            outputH = 0;
            historyValid = false;
        }

        bool ensureResolutionTargets(uint32_t w, uint32_t h) {
            if (outputTex.IsValid() && outputW == w && outputH == h) return true;
            destroyResolutionTargets();

            auto makeHdr = [&](const char* name) {
                RHITextureDesc td;
                td.width = w;
                td.height = h;
                td.format = TextureFormat::RGBA16F;
                td.storage = true;
                td.debugName = name;
                return rhi->CreateTexture(td);
            };
            currHdrTex    = makeHdr("RT_CurrHDR");
            gbufTex[0]    = makeHdr("RT_GBuf0");
            gbufTex[1]    = makeHdr("RT_GBuf1");
            historyHdr[0] = makeHdr("RT_HistoryHDR0");
            historyHdr[1] = makeHdr("RT_HistoryHDR1");

            RHITextureDesc od;
            od.width = w;
            od.height = h;
            od.format = TextureFormat::RGBA8_UNORM;
            od.storage = true;
            od.exportSharedHandle = true; // zero-copy Vulkan -> OpenGL Win32 shared texture!
            od.debugName = "RT_FinalOutput_Shared";
            outputTex = rhi->CreateTexture(od);

            if (!currHdrTex.IsValid() || !gbufTex[0].IsValid() || !gbufTex[1].IsValid() ||
                !historyHdr[0].IsValid() || !historyHdr[1].IsValid() || !outputTex.IsValid()) {
                destroyResolutionTargets();
                return false;
            }
            outputW = w;
            outputH = h;
            outputTexVersion++;
            historyValid = false;
            return true;
        }

        bool ensureTlasCapacity(uint32_t instanceCount) {
            const uint32_t needed = std::max<uint32_t>(16u, instanceCount);
            if (tlas.IsValid() && tlasCapacity >= needed) return true;
            if (tlas.IsValid()) {
                rhi->DestroyAccelerationStructure(tlas);
                tlas = {};
            }
            tlasCapacity = needed * 2u;
            RHIAccelStructDesc td;
            td.type = AccelStructType::TopLevel;
            td.maxPrimitivesOrInstances = tlasCapacity;
            td.debugName = "SceneTLAS";
            tlas = rhi->CreateAccelerationStructure(td);
            return tlas.IsValid();
        }

        bool uploadInstancesBuffer(const std::vector<RTInstanceInfoGPU>& infos) {
            const size_t bytes = std::max<size_t>(1u, infos.size()) * sizeof(RTInstanceInfoGPU);
            if (!instancesBuf.IsValid() || instancesBufBytes < bytes) {
                if (instancesBuf.IsValid()) {
                    rhi->DestroyBuffer(instancesBuf);
                    instancesBuf = {};
                }
                instancesBufBytes = bytes * 2u;
                RHIBufferDesc bd;
                bd.sizeBytes = instancesBufBytes;
                bd.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
                bd.structStride = sizeof(RTInstanceInfoGPU);
                bd.dynamic = true;
                bd.debugName = "RTInstanceInfos";
                instancesBuf = rhi->CreateBuffer(bd);
                if (!instancesBuf.IsValid()) return false;
            }
            if (!infos.empty()) {
                return rhi->UpdateBuffer(instancesBuf, 0, infos.data(), infos.size() * sizeof(RTInstanceInfoGPU));
            }
            return true;
        }
    };

    VulkanRayTracingRenderer::VulkanRayTracingRenderer() : impl_(std::make_unique<Impl>()) {}
    VulkanRayTracingRenderer::~VulkanRayTracingRenderer() { Shutdown(); }

    bool VulkanRayTracingRenderer::Initialize(IRHIBackend* rhi,
                                              const std::string& shaderPath,
                                              const std::string& denoiseShaderPath) {
        Shutdown();
        if (!rhi || !rhi->IsInitialized()) {
            impl_->lastError = "RHI backend is not initialized";
            return false;
        }
        if (!rhi->Capabilities().supportsRayQuery) {
            impl_->lastError = "RHI backend does not support hardware RayQuery";
            return false;
        }
        if (!ShaderCompiler::IsAvailable()) {
            impl_->lastError = "Slang shader compiler is not available";
            return false;
        }

        const auto compiledRt = ShaderCompiler::CompileFile(
            shaderPath, "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
        if (!compiledRt.ok) {
            impl_->lastError = "Slang compile failed (" + shaderPath + "): " + compiledRt.diagnostics;
            CSE_LOG_ERROR("RHI", impl_->lastError);
            return false;
        }

        const auto compiledDenoise = ShaderCompiler::CompileFile(
            denoiseShaderPath, "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
        if (!compiledDenoise.ok) {
            impl_->lastError = "Slang compile failed (" + denoiseShaderPath + "): " + compiledDenoise.diagnostics;
            CSE_LOG_ERROR("RHI", impl_->lastError);
            return false;
        }

        impl_->rhi = rhi;

        RHIShaderDesc sd1;
        sd1.stage = ShaderStage::Compute;
        sd1.format = ShaderBytecodeFormat::SPIRV;
        sd1.entryPoint = "CSMain";
        sd1.bytecode = compiledRt.bytecode;
        sd1.debugName = "RTSceneV2_Pass1_PBR_IBL";
        impl_->rtShader = rhi->CreateShader(sd1);

        RHIShaderDesc sd2;
        sd2.stage = ShaderStage::Compute;
        sd2.format = ShaderBytecodeFormat::SPIRV;
        sd2.entryPoint = "CSMain";
        sd2.bytecode = compiledDenoise.bytecode;
        sd2.debugName = "RTSceneV2_Pass2_TemporalDenoise";
        impl_->denoiseShader = rhi->CreateShader(sd2);

        if (!impl_->rtShader.IsValid() || !impl_->denoiseShader.IsValid()) {
            impl_->lastError = "Failed to create Vulkan RT / Denoiser compute shaders";
            Shutdown();
            return false;
        }

        RHIBufferDesc ub1;
        ub1.sizeBytes = sizeof(SceneRayParamsUBO);
        ub1.usageFlags = static_cast<uint32_t>(BufferUsage::Uniform);
        ub1.dynamic = true;
        ub1.debugName = "RTSceneParamsUBO";
        impl_->rtUbo = rhi->CreateBuffer(ub1);

        RHIBufferDesc ub2;
        ub2.sizeBytes = sizeof(DenoiseParamsUBO);
        ub2.usageFlags = static_cast<uint32_t>(BufferUsage::Uniform);
        ub2.dynamic = true;
        ub2.debugName = "RTDenoiseParamsUBO";
        impl_->denoiseUbo = rhi->CreateBuffer(ub2);

        RHIBufferDesc lbd;
        lbd.sizeBytes = kMaxLights * sizeof(RTLightGPU);
        lbd.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
        lbd.structStride = sizeof(RTLightGPU);
        lbd.dynamic = true;
        lbd.debugName = "RTSceneLights";
        impl_->lightsBuf = rhi->CreateBuffer(lbd);

        if (!impl_->rtUbo.IsValid() || !impl_->denoiseUbo.IsValid() || !impl_->lightsBuf.IsValid()) {
            impl_->lastError = "Failed to create RT uniform/light buffers";
            Shutdown();
            return false;
        }

        impl_->allAttrs.clear();
        impl_->attrsDirty = true;
        impl_->albedoAtlas.init(255u, 255u, 255u, 255u, kAtlasSize, kTileSize);
        impl_->normalAtlas.init(128u, 128u, 255u, 255u, kAtlasSize, kTileSize);
        impl_->ormAtlas.init(255u, 255u, 255u, 255u, kOrmAtlasSize, kOrmTileSize);
        impl_->ormTileByKey.clear();

        std::vector<float> cubePos;
        std::vector<RTVertexAttrGPU> cubeAttrs;
        makeUnitCubeGeometry(cubePos, cubeAttrs);
        if (!impl_->createBlasFromTriangles(cubePos, cubeAttrs, "UnitCube", impl_->cubeBlas)) {
            impl_->lastError = "Failed to build unit cube BLAS";
            Shutdown();
            return false;
        }

        impl_->initialized = true;
        CSE_LOG_INFO("RHI", "VulkanRayTracingRenderer (RE9 PBR + Normal/ORM + HDR IBL + Temporal Denoiser) initialized on " +
                            rhi->Capabilities().deviceName);
        return true;
    }

    void VulkanRayTracingRenderer::Shutdown() {
        if (!impl_) return;
        if (impl_->rhi && impl_->rhi->IsInitialized()) {
            for (auto& [m, cmb] : impl_->modelBlasCache) {
                for (auto& cb : cmb.groups) {
                    if (cb.blas.IsValid() && cb.blas != impl_->cubeBlas.blas) {
                        impl_->rhi->DestroyAccelerationStructure(cb.blas);
                    }
                    if (cb.vb.IsValid() && cb.vb != impl_->cubeBlas.vb) {
                        impl_->rhi->DestroyBuffer(cb.vb);
                    }
                }
            }
            if (impl_->cubeBlas.blas.IsValid()) impl_->rhi->DestroyAccelerationStructure(impl_->cubeBlas.blas);
            if (impl_->cubeBlas.vb.IsValid())   impl_->rhi->DestroyBuffer(impl_->cubeBlas.vb);
            if (impl_->tlas.IsValid())          impl_->rhi->DestroyAccelerationStructure(impl_->tlas);
            impl_->destroyResolutionTargets();
            impl_->albedoAtlas.destroy(impl_->rhi);
            impl_->normalAtlas.destroy(impl_->rhi);
            impl_->ormAtlas.destroy(impl_->rhi);
            if (impl_->envMapTex.IsValid())     impl_->rhi->DestroyTexture(impl_->envMapTex);
            if (impl_->lightsBuf.IsValid())     impl_->rhi->DestroyBuffer(impl_->lightsBuf);
            if (impl_->instancesBuf.IsValid())  impl_->rhi->DestroyBuffer(impl_->instancesBuf);
            if (impl_->attrsBuf.IsValid())      impl_->rhi->DestroyBuffer(impl_->attrsBuf);
            if (impl_->rtUbo.IsValid())         impl_->rhi->DestroyBuffer(impl_->rtUbo);
            if (impl_->denoiseUbo.IsValid())    impl_->rhi->DestroyBuffer(impl_->denoiseUbo);
            if (impl_->rtShader.IsValid())      impl_->rhi->DestroyShader(impl_->rtShader);
            if (impl_->denoiseShader.IsValid()) impl_->rhi->DestroyShader(impl_->denoiseShader);
        }
        impl_->modelBlasCache.clear();
        impl_->allAttrs.clear();
        impl_->ormTileByKey.clear();
        impl_->cubeBlas = {};
        impl_->tlas = {};
        impl_->tlasCapacity = 0;
        impl_->lastSceneHash = 0;
        impl_->haveSceneHash = false;
        impl_->lastLightsHash = 0;
        impl_->haveLightsHash = false;
        impl_->cachedInstanceCount = 0;
        impl_->envMapTex = {};
        impl_->loadedHdriPath.clear();
        impl_->hasHdrEnv = false;
        impl_->lightsBuf = {};
        impl_->instancesBuf = {};
        impl_->instancesBufBytes = 0;
        impl_->attrsBuf = {};
        impl_->attrsDirty = true;
        impl_->rtUbo = {};
        impl_->denoiseUbo = {};
        impl_->rtShader = {};
        impl_->denoiseShader = {};
        impl_->frameIndex = 0;
        impl_->historyValid = false;
        impl_->rhi = nullptr;
        impl_->initialized = false;
    }

    bool VulkanRayTracingRenderer::IsInitialized() const { return impl_->initialized; }

    void VulkanRayTracingRenderer::ResetTemporalHistory() {
        if (impl_) impl_->historyValid = false;
    }

    bool VulkanRayTracingRenderer::RenderSceneToGpu(Scene& scene,
                                                    const RTCameraParams& camera,
                                                    uint32_t width,
                                                    uint32_t height,
                                                    float timeSeconds) {
        if (!impl_->initialized || !impl_->rhi || width == 0 || height == 0) return false;

        scene.UpdateTransforms();

        auto& reg = scene.registry;
        bool sceneHasModels = false;
        for (auto e : reg.view<Transform, ModelComponent>()) {
            if (reg.get<ModelComponent>(e).model != nullptr) {
                sceneHasModels = true;
                break;
            }
        }

        std::vector<RHIRayTracingInstance> instances;
        std::vector<RTInstanceInfoGPU>     instanceInfos;

        auto pickMaterialForSlot = [&](entt::entity e, const Model* model, size_t slot) -> Material {
            if (auto* ov = reg.try_get<MaterialOverrides>(e)) {
                auto it = ov->byIndex.find(slot);
                if (it != ov->byIndex.end() && it->second) return *it->second;
            }
            if (model) {
                const auto& mats = model->Materials();
                if (slot < mats.size() && mats[slot]) return *mats[slot];
                for (const auto& mh : mats) {
                    if (mh && !mh->albedoPath.empty()) return *mh;
                }
                for (const auto& mh : mats) {
                    if (mh) return *mh;
                }
            }
            return Material{};
        };

        auto emitInstance = [&](entt::entity e, const Transform& xf, const Impl::CachedBlas& cb,
                                const Material& mat) {
            if (!cb.blas.IsValid()) return;
            uint32_t matFlags = 0;
            const uint32_t albTile = impl_->albedoAtlas.getOrLoad(mat.albedoPath, "Albedo");
            const uint32_t nrmTile = impl_->normalAtlas.getOrLoad(mat.normalPath, "Normal");
            if (nrmTile != 0) matFlags |= 1u;
            const uint32_t ormTile = impl_->getOrPackOrmTile(
                mat.aoPath, mat.roughnessPath, mat.metallicPath, matFlags);
            if (mat.shadingModel == ShadingModel::Toon) matFlags |= 16u;
            if (mat.alphaMode == AlphaMode::Mask)       matFlags |= 32u;
            if (mat.alphaMode == AlphaMode::Blend)      matFlags |= 64u;

            const uint32_t id = static_cast<uint32_t>(instances.size());

            RHIRayTracingInstance inst;
            inst.blas = cb.blas;
            inst.instanceID = id;
            // Honor Casts Shadows (NoShadow tag): bit 0 = primary/refl, bit 1 = shadow caster
            inst.instanceMask = reg.any_of<NoShadow>(e) ? 0x01u : 0xFFu;
            mat4ToRowMajor3x4(xf.modelMatrix, inst.transform3x4);
            instances.push_back(inst);

            RTInstanceInfoGPU info{};
            info.vertexOffset = cb.vertexOffset;
            info.metallic     = std::clamp(mat.metallic, 0.0f, 1.0f);
            info.roughness    = std::clamp(mat.roughness, 0.045f, 1.0f);
            info.flags        = matFlags;
            info.baseColor[0] = mat.baseColor.r;
            info.baseColor[1] = mat.baseColor.g;
            info.baseColor[2] = mat.baseColor.b;
            info.baseColor[3] = std::clamp(mat.ao, 0.0f, 1.0f);
            tileRect(albTile, kAtlasSize, info.albedoRect);
            tileRect(nrmTile, kAtlasSize, info.normalRect);
            tileRect(ormTile, kOrmAtlasSize, info.ormRect);
            info.emissive[0] = mat.emissive.r;
            info.emissive[1] = mat.emissive.g;
            info.emissive[2] = mat.emissive.b;
            info.emissive[3] = (mat.alphaMode == AlphaMode::Mask)
                ? std::clamp(mat.alphaCutoff, 0.0f, 1.0f)
                : std::clamp(mat.opacity, 0.0f, 1.0f);
            info.toonParams[0] = static_cast<float>(std::clamp(mat.toonBands, 2, 8));
            info.toonParams[1] = std::clamp(mat.toonSpecStrength, 0.0f, 1.0f);
            info.toonParams[2] = std::clamp(mat.toonSpecSize, 0.0f, 1.0f);
            info.toonParams[3] = std::clamp(mat.toonRimStrength, 0.0f, 1.0f);
            instanceInfos.push_back(info);
        };

        for (auto e : reg.view<Transform>()) {
            const Model* model = nullptr;
            if (auto* mc = reg.try_get<ModelComponent>(e)) model = mc->model.get();
            if (sceneHasModels && !model) continue;
            if (!sceneHasModels && (reg.all_of<CameraComponent>(e) || reg.all_of<LightComponent>(e))) {
                continue;
            }

            const auto& xf = reg.get<Transform>(e);
            if (model) {
                const Impl::CachedModelBlas& cmb = impl_->getOrCreateModelBlas(model);
                for (const auto& cb : cmb.groups) {
                    emitInstance(e, xf, cb, pickMaterialForSlot(e, model, cb.materialSlot));
                }
            } else {
                emitInstance(e, xf, impl_->cubeBlas, pickMaterialForSlot(e, nullptr, 0));
            }
        }

        if (instances.empty()) {
            RHIRayTracingInstance dummy;
            dummy.blas = impl_->cubeBlas.blas;
            dummy.instanceID = 0;
            dummy.instanceMask = 0x00;
            instances.push_back(dummy);
            RTInstanceInfoGPU info{};
            info.vertexOffset = impl_->cubeBlas.vertexOffset;
            info.roughness = 0.5f;
            info.baseColor[0] = info.baseColor[1] = info.baseColor[2] = info.baseColor[3] = 1.0f;
            tileRect(0, kAtlasSize, info.albedoRect);
            tileRect(0, kAtlasSize, info.normalRect);
            tileRect(0, kOrmAtlasSize, info.ormRect);
            instanceInfos.push_back(info);
        }

        auto mixBytes = [](uint64_t h, const void* ptr, size_t n) -> uint64_t {
            const auto* p = static_cast<const uint8_t*>(ptr);
            for (size_t i = 0; i < n; ++i) {
                h ^= p[i];
                h *= 1099511628211ull;
            }
            return h;
        };
        uint64_t sceneHash = 1469598103934665603ull;
        const size_t instCount = instances.size();
        sceneHash = mixBytes(sceneHash, &instCount, sizeof(instCount));
        for (size_t i = 0; i < instCount; ++i) {
            sceneHash = mixBytes(sceneHash, &instances[i].blas.id, sizeof(uint64_t));
            sceneHash = mixBytes(sceneHash, &instances[i].instanceMask, sizeof(uint8_t));
            sceneHash = mixBytes(sceneHash, instances[i].transform3x4, sizeof(float) * 12);
            sceneHash = mixBytes(sceneHash, &instanceInfos[i], sizeof(RTInstanceInfoGPU));
        }

        std::vector<RTLightGPU> lights;
        for (auto [e, xf, lc] : reg.view<Transform, LightComponent>().each()) {
            if (!lc.enabled || lc.intensity <= 0.0f || lc.range <= 0.0f) continue;
            if (lights.size() >= kMaxLights) break;
            RTLightGPU lg{};
            const glm::vec3 worldPos(xf.modelMatrix[3]);
            const glm::vec3 worldDir = glm::normalize(glm::vec3(xf.modelMatrix * glm::vec4(0.f, 0.f, -1.f, 0.f)));
            lg.posAndRange[0] = worldPos.x;
            lg.posAndRange[1] = worldPos.y;
            lg.posAndRange[2] = worldPos.z;
            lg.posAndRange[3] = lc.range;
            lg.colorAndInt[0] = lc.color.r;
            lg.colorAndInt[1] = lc.color.g;
            lg.colorAndInt[2] = lc.color.b;
            lg.colorAndInt[3] = lc.intensity;
            lg.dirAndType[0]  = worldDir.x;
            lg.dirAndType[1]  = worldDir.y;
            lg.dirAndType[2]  = worldDir.z;
            lg.dirAndType[3]  = (lc.type == LightType::Spot) ? 1.0f : 0.0f;
            const float innerRad = glm::radians(std::clamp(lc.innerAngleDeg, 0.f, 89.f));
            const float outerRad = glm::radians(std::clamp(std::max(lc.outerAngleDeg, lc.innerAngleDeg + 0.5f), 0.5f, 89.5f));
            lg.coneCos[0] = std::cos(innerRad);
            lg.coneCos[1] = std::cos(outerRad);
            lights.push_back(lg);
        }
        const uint32_t activeLights = static_cast<uint32_t>(lights.size());
        uint64_t lightsHash = 1469598103934665603ull;
        lightsHash = mixBytes(lightsHash, &activeLights, sizeof(activeLights));
        if (!lights.empty()) {
            lightsHash = mixBytes(lightsHash, lights.data(), lights.size() * sizeof(RTLightGPU));
        }
        if (!impl_->haveLightsHash || lightsHash != impl_->lastLightsHash) {
            if (!lights.empty()) {
                impl_->rhi->UpdateBuffer(impl_->lightsBuf, 0, lights.data(), lights.size() * sizeof(RTLightGPU));
            }
            impl_->lastLightsHash = lightsHash;
            impl_->haveLightsHash = true;
            impl_->historyValid = false; // immediate visual feedback when lights change
        }

        if (!impl_->syncAttrsBuffer() ||
            !impl_->albedoAtlas.sync(impl_->rhi, "RT_AlbedoAtlas") ||
            !impl_->normalAtlas.sync(impl_->rhi, "RT_NormalAtlas") ||
            !impl_->ormAtlas.sync(impl_->rhi, "RT_OrmAtlas") ||
            !impl_->ensureEnvMap(scene) ||
            !impl_->ensureResolutionTargets(width, height)) {
            impl_->lastError = "Failed to allocate RT GPU buffers/atlases/envMap/targets";
            return false;
        }

        const bool sceneChanged = !impl_->haveSceneHash || sceneHash != impl_->lastSceneHash || !impl_->tlas.IsValid();
        if (sceneChanged) {
            if (!impl_->uploadInstancesBuffer(instanceInfos) ||
                !impl_->ensureTlasCapacity(static_cast<uint32_t>(instances.size()))) {
                impl_->lastError = "Failed to allocate RT instance buffer/TLAS";
                return false;
            }
            if (!impl_->rhi->BuildTopLevelAS(impl_->tlas, instances)) {
                impl_->lastError = "BuildTopLevelAS failed";
                return false;
            }
            impl_->lastSceneHash = sceneHash;
            impl_->haveSceneHash = true;
            impl_->cachedInstanceCount = static_cast<uint32_t>(instances.size());
            impl_->historyValid = false; // immediate visual feedback when materials/transforms change
        }

        const glm::vec3 fwd = glm::length(camera.forward) > 1e-4f
            ? glm::normalize(camera.forward) : glm::vec3(0.f, 0.f, -1.f);
        const glm::vec3 rgt = glm::length(camera.right) > 1e-4f
            ? glm::normalize(camera.right) : glm::normalize(glm::cross(fwd, glm::vec3(0.f, 1.f, 0.f)));
        const glm::vec3 up = glm::length(camera.up) > 1e-4f
            ? glm::normalize(camera.up) : glm::cross(rgt, fwd);
        const float fovTan = std::tan(glm::radians(std::clamp(camera.fovDeg, 15.0f, 120.0f) * 0.5f));

        glm::vec3 sun = -scene.LightDir();
        if (glm::length(sun) < 1e-4f) sun = glm::vec3(0.45f, 0.85f, 0.35f);
        sun = glm::normalize(sun);
        if (sun.y < 0.05f) sun = -sun;

        const glm::vec3 sunCol = scene.LightColor();
        const float sunInt = std::max(scene.LightIntensity(), 0.5f);
        const float iblInt = std::max(scene.GetIBLIntensity(), 0.1f);
        const float skyInt = std::max(scene.Environment().skyIntensity, 0.1f);

        uint32_t featureFlags = 0;
        if (camera.enableReflections) featureFlags |= 1u;
        if (camera.enableRtao)        featureFlags |= 2u;
        if (camera.enableSoftShadows) featureFlags |= 4u;
        if (impl_->hasHdrEnv)         featureFlags |= 8u;

        const uint32_t writeIdx = impl_->frameIndex & 1u;
        const uint32_t readIdx  = 1u - writeIdx;

        // ---- Pass 1: Hardware RayQuery PBR + Normal/ORM + HDR IBL -> currHdrTex + gbufTex[writeIdx] ----
        SceneRayParamsUBO rtParams{};
        rtParams.width      = width;
        rtParams.height     = height;
        rtParams.lightCount = activeLights;
        rtParams.frameIndex = impl_->frameIndex;
        rtParams.cameraPos[0]     = camera.position.x; rtParams.cameraPos[1]     = camera.position.y; rtParams.cameraPos[2]     = camera.position.z; rtParams.cameraPos[3]     = fovTan;
        rtParams.cameraForward[0] = fwd.x;             rtParams.cameraForward[1] = fwd.y;             rtParams.cameraForward[2] = fwd.z;             rtParams.cameraForward[3] = static_cast<float>(featureFlags);
        rtParams.cameraRight[0]   = rgt.x;             rtParams.cameraRight[1]   = rgt.y;             rtParams.cameraRight[2]   = rgt.z;             rtParams.cameraRight[3]   = iblInt;
        rtParams.cameraUp[0]      = up.x;              rtParams.cameraUp[1]      = up.y;              rtParams.cameraUp[2]      = up.z;              rtParams.cameraUp[3]      = skyInt;
        const auto& env = scene.Environment();
        rtParams.sunDir[0]        = sun.x;             rtParams.sunDir[1]        = sun.y;             rtParams.sunDir[2]        = sun.z;             rtParams.sunDir[3]        = sunInt;
        rtParams.sunColor[0]      = sunCol.r;          rtParams.sunColor[1]      = sunCol.g;          rtParams.sunColor[2]      = sunCol.b;          rtParams.sunColor[3]      = timeSeconds;
        rtParams.envZenith[0]     = env.zenith.r;      rtParams.envZenith[1]     = env.zenith.g;      rtParams.envZenith[2]     = env.zenith.b;      rtParams.envZenith[3]     = env.drawSkybox ? 1.0f : 0.0f;
        rtParams.envHorizon[0]    = env.horizon.r;     rtParams.envHorizon[1]    = env.horizon.g;     rtParams.envHorizon[2]    = env.horizon.b;     rtParams.envHorizon[3]    = env.sunIntensity;
        rtParams.envGround[0]     = env.ground.r;      rtParams.envGround[1]     = env.ground.g;      rtParams.envGround[2]     = env.ground.b;      rtParams.envGround[3]     = 0.0f;

        if (!impl_->rhi->UpdateBuffer(impl_->rtUbo, 0, &rtParams, sizeof(rtParams))) {
            impl_->lastError = "Failed to update RTSceneParamsUBO";
            return false;
        }

        RHIRayQueryDispatchDesc rqDisp;
        rqDisp.computeShader   = impl_->rtShader;
        rqDisp.outputTexture   = impl_->currHdrTex;
        rqDisp.outputTexture1  = impl_->gbufTex[writeIdx];
        rqDisp.tlas            = impl_->tlas;
        rqDisp.uniformBuffer   = impl_->rtUbo;
        rqDisp.storageBuffer0  = impl_->instancesBuf;
        rqDisp.storageBuffer1  = impl_->attrsBuf;
        rqDisp.storageBuffer2  = impl_->lightsBuf;
        rqDisp.sampledTexture0 = impl_->albedoAtlas.tex;
        rqDisp.sampledTexture1 = impl_->normalAtlas.tex;
        rqDisp.sampledTexture2 = impl_->ormAtlas.tex;
        rqDisp.sampledTexture3 = impl_->envMapTex;
        rqDisp.groupsX = (width + 7u) / 8u;
        rqDisp.groupsY = (height + 7u) / 8u;
        rqDisp.groupsZ = 1u;

        if (!impl_->rhi->DispatchRayQueryCompute(rqDisp)) {
            impl_->lastError = "DispatchRayQueryCompute failed";
            return false;
        }

        // ---- Pass 2: Temporal Reprojection + Edge-Aware Spatial Denoiser + ACES Tone Map ----
        uint32_t denoiseFlags = 0;
        if (camera.enableTemporalDenoise) denoiseFlags |= 1u;
        if (camera.enableSpatialDenoise)  denoiseFlags |= 2u;
        if (impl_->historyValid)          denoiseFlags |= 4u;

        DenoiseParamsUBO dnParams{};
        dnParams.width      = width;
        dnParams.height     = height;
        dnParams.frameIndex = impl_->frameIndex;
        dnParams.flags      = denoiseFlags;
        dnParams.cameraPos[0]      = camera.position.x;   dnParams.cameraPos[1]      = camera.position.y;   dnParams.cameraPos[2]      = camera.position.z;   dnParams.cameraPos[3]      = fovTan;
        dnParams.cameraForward[0]  = fwd.x;               dnParams.cameraForward[1]  = fwd.y;               dnParams.cameraForward[2]  = fwd.z;               dnParams.cameraForward[3]  = 0.14f;
        dnParams.cameraRight[0]    = rgt.x;               dnParams.cameraRight[1]    = rgt.y;               dnParams.cameraRight[2]    = rgt.z;               dnParams.cameraRight[3]    = std::max(camera.exposure, 0.1f);
        dnParams.cameraUp[0]       = up.x;                dnParams.cameraUp[1]       = up.y;                dnParams.cameraUp[2]       = up.z;                dnParams.cameraUp[3]       = 0.0f;
        dnParams.prevCamPos[0]     = impl_->prevCamPos.x; dnParams.prevCamPos[1]     = impl_->prevCamPos.y; dnParams.prevCamPos[2]     = impl_->prevCamPos.z; dnParams.prevCamPos[3]     = impl_->prevFovTan;
        dnParams.prevCamForward[0] = impl_->prevCamFwd.x; dnParams.prevCamForward[1] = impl_->prevCamFwd.y; dnParams.prevCamForward[2] = impl_->prevCamFwd.z;
        dnParams.prevCamRight[0]   = impl_->prevCamRight.x; dnParams.prevCamRight[1] = impl_->prevCamRight.y; dnParams.prevCamRight[2] = impl_->prevCamRight.z;
        dnParams.prevCamUp[0]      = impl_->prevCamUp.x;  dnParams.prevCamUp[1]      = impl_->prevCamUp.y;  dnParams.prevCamUp[2]      = impl_->prevCamUp.z;

        if (!impl_->rhi->UpdateBuffer(impl_->denoiseUbo, 0, &dnParams, sizeof(dnParams))) {
            impl_->lastError = "Failed to update RTDenoiseParamsUBO";
            return false;
        }

        RHIComputeDispatchDesc dnDisp;
        dnDisp.computeShader = impl_->denoiseShader;
        dnDisp.uav0          = impl_->outputTex;
        dnDisp.uav1          = impl_->historyHdr[writeIdx];
        dnDisp.ubo           = impl_->denoiseUbo;
        dnDisp.srv0          = impl_->currHdrTex;
        dnDisp.srv1          = impl_->gbufTex[writeIdx];
        dnDisp.srv2          = impl_->historyHdr[readIdx];
        dnDisp.srv3          = impl_->gbufTex[readIdx];
        dnDisp.groupsX       = (width + 7u) / 8u;
        dnDisp.groupsY       = (height + 7u) / 8u;
        dnDisp.groupsZ       = 1u;

        if (!impl_->rhi->DispatchCompute(dnDisp)) {
            impl_->lastError = "DispatchCompute (temporal denoiser) failed";
            return false;
        }

        impl_->rhi->WaitIdle();

        // Advance camera & temporal ping-pong state
        impl_->prevCamPos   = camera.position;
        impl_->prevCamFwd   = fwd;
        impl_->prevCamRight = rgt;
        impl_->prevCamUp    = up;
        impl_->prevFovTan   = fovTan;
        impl_->historyValid = true;
        impl_->frameIndex++;

        impl_->lastInstanceCount = static_cast<uint32_t>(instances.size());
        impl_->lastGpuMs = impl_->rhi->LastGpuFrameMs();
        return true;
    }

    bool VulkanRayTracingRenderer::RenderScene(Scene& scene,
                                               const RTCameraParams& camera,
                                               uint32_t width,
                                               uint32_t height,
                                               float timeSeconds,
                                               std::vector<uint8_t>& outRGBA) {
        if (!RenderSceneToGpu(scene, camera, width, height, timeSeconds)) return false;
        if (!impl_->rhi->ReadbackTextureRGBA8(impl_->outputTex, width, height, outRGBA)) {
            impl_->lastError = "ReadbackTextureRGBA8 failed";
            return false;
        }
        impl_->lastGpuMs = impl_->rhi->LastGpuFrameMs();
        return true;
    }

    bool VulkanRayTracingRenderer::GetOutputSharedHandle(uint64_t& outHandle,
                                                         uint64_t& outAllocBytes,
                                                         uint32_t& outW,
                                                         uint32_t& outH) const {
        outHandle = 0;
        outAllocBytes = 0;
        outW = 0;
        outH = 0;
        if (!impl_->initialized || !impl_->rhi || !impl_->outputTex.IsValid()) return false;
        if (!impl_->rhi->ExportTextureSharedHandle(impl_->outputTex, outHandle, outAllocBytes)) return false;
        outW = impl_->outputW;
        outH = impl_->outputH;
        return true;
    }

    uint64_t VulkanRayTracingRenderer::OutputTextureVersion() const {
        return impl_ ? impl_->outputTexVersion : 0;
    }

    uint32_t VulkanRayTracingRenderer::LastInstanceCount() const { return impl_->lastInstanceCount; }
    float    VulkanRayTracingRenderer::LastGpuMs() const { return impl_->lastGpuMs; }
    bool     VulkanRayTracingRenderer::HasHdrEnvironment() const { return impl_ && impl_->hasHdrEnv; }
    const std::string& VulkanRayTracingRenderer::LastError() const { return impl_->lastError; }

} // namespace MyCoreEngine
