#include "VulkanRayTracingRenderer.h"
#include "../assets/VFS.h"
#include "../core/Application.h"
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
#include <unordered_set>

namespace MyCoreEngine {

    namespace {

        constexpr uint32_t kMaxBindlessAlbedoDim = 4096;
        constexpr uint32_t kMaxBindlessOrmDim    = 2048;
        constexpr uint32_t kMaxEnvW              = 1024;
        constexpr uint32_t kMaxEnvH              = 512;
        constexpr uint32_t kMaxLights            = 64;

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
            float    envZenith[4];          // xyz = zenith,  w = drawSkybox (1/0)
            float    envHorizon[4];         // xyz = horizon, w = envSunIntensity
            float    envGround[4];          // xyz = ground,  w = 0
            float    fogColorAndDensity[4]; // xyz = fog RGB, w = density
            float    fogParams[4];          // x = heightFalloff, y = maxOpacity, z = scattering, w = enabled (1/0)
        };

        struct alignas(16) DenoiseParamsUBO {
            uint32_t width;
            uint32_t height;
            uint32_t frameIndex;
            uint32_t flags;            // bit0=temporal, bit1=spatial, bit2=historyValid,
                                       // bit3=bloom, bit4=outline, bit5=colorGrade, bit6=vignette
            float    cameraPos[4];     // xyz = curr eye,     w = curr fovTan
            float    cameraForward[4]; // xyz = curr forward, w = temporalAlpha
            float    cameraRight[4];   // xyz = curr right,   w = exposure
            float    cameraUp[4];      // xyz = curr up,      w = toneMapper (0=ACES, 1=AgX, 2=Neutral)
            float    prevCamPos[4];    // xyz = prev eye,     w = prev fovTan
            float    prevCamForward[4];
            float    prevCamRight[4];
            float    prevCamUp[4];
            float    bloomParams[4];    // x = threshold, y = intensity, z = 0, w = 0
            float    outlineColor[4];   // rgb = ink color, w = strength
            float    outlineParams[4];  // x = thicknessPx, y = threshold, z = 0, w = 0
            float    gradeParamsA[4];   // x = contrast, y = saturation, z = temperature, w = tint
            float    gradeParamsB[4];   // x = lift, y = gain, z = 0, w = 0
            float    vignetteParams[4]; // x = intensity, y = roundness, z = smoothness, w = 0
        };

        struct alignas(16) RTInstanceInfoGPU {
            uint32_t vertexOffset;
            float    metallic;
            float    roughness;
            uint32_t flags;            // bit0=normalMap, bit1=roughMap, bit2=metalMap, bit3=aoMap,
                                       // bit4=isToon, bit5=alphaMask, bit6=alphaBlend, bit7=emissiveMap
            float    baseColor[4];     // rgb = linear baseColor, a = scalar ao
            uint32_t texIndices[4];    // x=albedoIdx, y=normalIdx, z=ormIdx, w=emissiveIdx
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

        uint64_t fnvMixBytes(uint64_t h, const void* ptr, size_t n) {
            const auto* p = static_cast<const uint8_t*>(ptr);
            for (size_t i = 0; i < n; ++i) {
                h ^= p[i];
                h *= 1099511628211ull;
            }
            return h;
        }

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

        void pushTriangleAttrs(const glm::vec3& p0, const glm::vec3& n0, const glm::vec2& uv0,
                               const glm::vec3& p1, const glm::vec3& n1, const glm::vec2& uv1,
                               const glm::vec3& p2, const glm::vec3& n2, const glm::vec2& uv2,
                               std::vector<RTVertexAttrGPU>& outAttrs) {
            glm::vec3 faceN = glm::cross(p1 - p0, p2 - p0);
            const float fl = glm::length(faceN);
            faceN = (fl > 1e-6f) ? (faceN / fl) : glm::vec3(0.f, 1.f, 0.f);

            glm::vec3 triT(1.f, 0.f, 0.f);
            float triSign = 1.0f;
            computeTriangleTangent(p0, p1, p2, uv0, uv1, uv2, faceN, triT, triSign);

            auto emit = [&](const glm::vec3& nIn, const glm::vec2& uv) {
                const float l = glm::length(nIn);
                const glm::vec3 nn = (l > 1e-4f) ? (nIn / l) : faceN;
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
                a.normalAndU[3] = uv.x;
                a.tangentAndV[0] = tt.x;
                a.tangentAndV[1] = tt.y;
                a.tangentAndV[2] = tt.z;
                a.tangentAndV[3] = uv.y;
                a.bitangentSign[0] = triSign;
                outAttrs.push_back(a);
            };
            emit(n0, uv0);
            emit(n1, uv1);
            emit(n2, uv2);
        }

        void pushTriangleAttrs(const Vertex& v0, const Vertex& v1, const Vertex& v2,
                               std::vector<RTVertexAttrGPU>& outAttrs) {
            pushTriangleAttrs(v0.Position, v0.Normal, v0.TexCoords,
                              v1.Position, v1.Normal, v1.TexCoords,
                              v2.Position, v2.Normal, v2.TexCoords,
                              outAttrs);
        }

        void bilinearResizeRGBA8(const uint8_t* src, int srcW, int srcH,
                                 uint32_t dstW, uint32_t dstH,
                                 std::vector<uint8_t>& outPixels) {
            outPixels.resize(static_cast<size_t>(dstW) * dstH * 4u);
            for (uint32_t y = 0; y < dstH; ++y) {
                const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(srcH) / static_cast<float>(dstH) - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, srcH - 1);
                const int y1 = std::min(y0 + 1, srcH - 1);
                const float wy = std::clamp(fy - y0, 0.0f, 1.0f);
                for (uint32_t x = 0; x < dstW; ++x) {
                    const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(srcW) / static_cast<float>(dstW) - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, srcW - 1);
                    const int x1 = std::min(x0 + 1, srcW - 1);
                    const float wx = std::clamp(fx - x0, 0.0f, 1.0f);

                    const uint8_t* p00 = src + (static_cast<size_t>(y0) * srcW + x0) * 4u;
                    const uint8_t* p10 = src + (static_cast<size_t>(y0) * srcW + x1) * 4u;
                    const uint8_t* p01 = src + (static_cast<size_t>(y1) * srcW + x0) * 4u;
                    const uint8_t* p11 = src + (static_cast<size_t>(y1) * srcW + x1) * 4u;

                    uint8_t* dst = outPixels.data() + (static_cast<size_t>(y) * dstW + x) * 4u;
                    for (int ch = 0; ch < 4; ++ch) {
                        const float top = p00[ch] * (1.f - wx) + p10[ch] * wx;
                        const float bot = p01[ch] * (1.f - wx) + p11[ch] * wx;
                        dst[ch] = static_cast<uint8_t>(std::clamp(top * (1.f - wy) + bot * wy + 0.5f, 0.0f, 255.0f));
                    }
                }
            }
        }

        void sampleChannelIntoBuffer(const uint8_t* src, int srcW, int srcH, int srcChannel,
                                     uint8_t* dstPixels, uint32_t dstW, uint32_t dstH,
                                     int dstChannel) {
            for (uint32_t y = 0; y < dstH; ++y) {
                const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(srcH) / static_cast<float>(dstH) - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, srcH - 1);
                const int y1 = std::min(y0 + 1, srcH - 1);
                const float wy = std::clamp(fy - y0, 0.0f, 1.0f);
                for (uint32_t x = 0; x < dstW; ++x) {
                    const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(srcW) / static_cast<float>(dstW) - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, srcW - 1);
                    const int x1 = std::min(x0 + 1, srcW - 1);
                    const float wx = std::clamp(fx - x0, 0.0f, 1.0f);

                    const float p00 = src[(static_cast<size_t>(y0) * srcW + x0) * 4u + srcChannel];
                    const float p10 = src[(static_cast<size_t>(y0) * srcW + x1) * 4u + srcChannel];
                    const float p01 = src[(static_cast<size_t>(y1) * srcW + x0) * 4u + srcChannel];
                    const float p11 = src[(static_cast<size_t>(y1) * srcW + x1) * 4u + srcChannel];
                    const float top = p00 * (1.f - wx) + p10 * wx;
                    const float bot = p01 * (1.f - wx) + p11 * wx;
                    dstPixels[(static_cast<size_t>(y) * dstW + x) * 4u + dstChannel] =
                        static_cast<uint8_t>(std::clamp(top * (1.f - wy) + bot * wy + 0.5f, 0.0f, 255.0f));
                }
            }
        }

        bool modelHasSkinData(const Model* model) {
            if (!model) return false;
            for (const auto& m : model->Meshes()) {
                if (m.HasSkinData()) return true;
            }
            return false;
        }

        glm::mat4 evalSkinMatrix(const std::vector<glm::mat4>& palette,
                                 const glm::ivec4& j,
                                 const glm::vec4& w) {
            const size_t n = palette.size();
            const float wSum = w.x + w.y + w.z + w.w;
            if (wSum < 1e-5f || n == 0) return glm::mat4(1.0f);
            const float inv = 1.0f / wSum;
            glm::mat4 m(0.0f);
            bool any = false;
            if (w.x > 0.0f && j.x >= 0 && static_cast<size_t>(j.x) < n) { m += palette[j.x] * (w.x * inv); any = true; }
            if (w.y > 0.0f && j.y >= 0 && static_cast<size_t>(j.y) < n) { m += palette[j.y] * (w.y * inv); any = true; }
            if (w.z > 0.0f && j.z >= 0 && static_cast<size_t>(j.z) < n) { m += palette[j.z] * (w.z * inv); any = true; }
            if (w.w > 0.0f && j.w >= 0 && static_cast<size_t>(j.w) < n) { m += palette[j.w] * (w.w * inv); any = true; }
            return any ? m : glm::mat4(1.0f);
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

        struct SkinnedGroup {
            size_t                       materialSlot = 0;
            RHIBufferHandle              vb{};
            RHIAccelStructHandle         blas{};
            uint32_t                     vertexOffset = 0;
            uint32_t                     vertexCount = 0;
            bool                         blasBuiltOnce = false;
            std::vector<glm::vec3>       restPos;
            std::vector<glm::vec3>       restNrm;
            std::vector<glm::vec2>       restUV;
            std::vector<glm::ivec4>      restJoints;
            std::vector<glm::vec4>       restWeights;
            std::vector<float>           posedPos;
            std::vector<RTVertexAttrGPU> posedAttrs;
        };

        struct CachedSkinnedEntity {
            const Model*              model = nullptr;
            uint64_t                  lastPoseHash = 0;
            bool                      havePoseHash = false;
            std::vector<SkinnedGroup> groups;
        };

        struct BindlessTexEntry {
            RHITextureHandle tex{};
            uint32_t         slot = UINT32_MAX;
        };

        struct OrmCacheEntry {
            uint32_t slot = 0;
            uint32_t flags = 0;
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
        std::unordered_map<const Model*, CachedModelBlas>      modelBlasCache;
        std::unordered_map<uint64_t, CachedSkinnedEntity>      skinnedCache;

        // Global packed vertex normals + tangents + UVs across all cached & skinned BLASes
        std::vector<RTVertexAttrGPU> allAttrs;
        RHIBufferHandle              attrsBuf{};
        bool                         attrsDirty = true;

        // Per-frame instance material/bindless table + dynamic lights buffer
        RHIBufferHandle              instancesBuf{};
        size_t                       instancesBufBytes = 0;
        RHIBufferHandle              lightsBuf{};

        // True Vulkan Bindless Texture Table (native 2K/4K PBR maps, set=1 binding=0)
        std::vector<BindlessTexEntry>               ownedBindlessTextures;
        std::unordered_map<std::string, uint32_t>   bindlessSlotByPath;
        std::unordered_map<std::string, OrmCacheEntry> bindlessOrmByKey;
        uint32_t                                    whiteSlot = 0;
        uint32_t                                    flatNormalSlot = 0;
        uint32_t                                    blackSlot = 0;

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
        uint64_t             skinnedRefitEpoch = 0;

        // Temporal accumulation camera history
        uint32_t  frameIndex = 0;
        bool      historyValid = false;
        glm::vec3 prevCamPos{ 0.f };
        glm::vec3 prevCamFwd{ 0.f, 0.f, -1.f };
        glm::vec3 prevCamRight{ 1.f, 0.f, 0.f };
        glm::vec3 prevCamUp{ 0.f, 1.f, 0.f };
        float     prevFovTan = 0.577f;
        float     prevOrthoHalfH = 0.0f;

        uint32_t    lastInstanceCount = 0;
        uint32_t    lastActiveLightCount = 0;
        float       lastGpuMs = 0.0f;
        std::string lastError;

        uint32_t createAndRegisterBindlessTex(uint32_t w, uint32_t h,
                                              const uint8_t* rgba,
                                              const char* debugName) {
            if (!rhi || !rgba || w == 0 || h == 0) return UINT32_MAX;
            RHITextureDesc td;
            td.width = w;
            td.height = h;
            td.format = TextureFormat::RGBA8_UNORM;
            td.initialData = rgba;
            td.debugName = debugName;
            const RHITextureHandle tex = rhi->CreateTexture(td);
            if (!tex.IsValid()) return UINT32_MAX;

            const uint32_t slot = rhi->RegisterBindlessTexture(tex);
            if (slot == UINT32_MAX) {
                rhi->DestroyTexture(tex);
                return UINT32_MAX;
            }
            ownedBindlessTextures.push_back({ tex, slot });
            return slot;
        }

        bool initDefaultBindlessTextures() {
            const uint8_t whitePx[4]      = { 255u, 255u, 255u, 255u };
            const uint8_t flatNormalPx[4] = { 128u, 128u, 255u, 255u };
            const uint8_t blackPx[4]      = {   0u,   0u,   0u, 255u };

            whiteSlot      = createAndRegisterBindlessTex(1, 1, whitePx,      "RT_Bindless_White1x1");
            flatNormalSlot = createAndRegisterBindlessTex(1, 1, flatNormalPx, "RT_Bindless_FlatNormal1x1");
            blackSlot      = createAndRegisterBindlessTex(1, 1, blackPx,      "RT_Bindless_Black1x1");
            return whiteSlot != UINT32_MAX && flatNormalSlot != UINT32_MAX && blackSlot != UINT32_MAX;
        }

        void destroyBindlessTextures() {
            if (rhi && rhi->IsInitialized()) {
                for (const auto& e : ownedBindlessTextures) {
                    if (e.slot != UINT32_MAX) rhi->UnregisterBindlessTexture(e.slot);
                    if (e.tex.IsValid())      rhi->DestroyTexture(e.tex);
                }
            }
            ownedBindlessTextures.clear();
            bindlessSlotByPath.clear();
            bindlessOrmByKey.clear();
            whiteSlot = flatNormalSlot = blackSlot = 0;
        }

        uint32_t getOrLoadBindlessTexture(const std::string& path,
                                          uint32_t fallbackSlot,
                                          const char* tag,
                                          bool* outLoaded = nullptr) {
            if (outLoaded) *outLoaded = false;
            if (path.empty()) return fallbackSlot;
            auto it = bindlessSlotByPath.find(path);
            if (it != bindlessSlotByPath.end()) {
                if (outLoaded) *outLoaded = (it->second != UINT32_MAX);
                return (it->second != UINT32_MAX) ? it->second : fallbackSlot;
            }

            int w = 0, h = 0, c = 0;
            std::vector<unsigned char> embeddedBuf;
            unsigned char* stbiSrc = nullptr;
            const unsigned char* src = nullptr;
            if (Model::FindEmbeddedTextureRGBA(path, w, h, embeddedBuf)) {
                src = embeddedBuf.data();
            } else {
                stbi_set_flip_vertically_on_load_thread(1);
                stbiSrc = stbi_load(path.c_str(), &w, &h, &c, 4);
                if (!stbiSrc) {
                    std::vector<uint8_t> vfsBytes;
                    if (VirtualFileSystem::Global().ReadBytes(path, vfsBytes) && !vfsBytes.empty()) {
                        stbiSrc = stbi_load_from_memory(vfsBytes.data(),
                                                        static_cast<int>(vfsBytes.size()),
                                                        &w, &h, &c, 4);
                    }
                }
                src = stbiSrc;
            }
            if (!src || w <= 0 || h <= 0) {
                if (stbiSrc) stbi_image_free(stbiSrc);
                bindlessSlotByPath[path] = UINT32_MAX;
                return fallbackSlot;
            }

            const uint32_t hwMax = rhi->Capabilities().maxTextureSize ? rhi->Capabilities().maxTextureSize : kMaxBindlessAlbedoDim;
            const uint32_t maxDim = std::min<uint32_t>(kMaxBindlessAlbedoDim, hwMax);
            uint32_t outW = static_cast<uint32_t>(w);
            uint32_t outH = static_cast<uint32_t>(h);
            std::vector<uint8_t> resized;
            const uint8_t* uploadPtr = src;

            if (outW > maxDim || outH > maxDim) {
                const float scale = static_cast<float>(maxDim) / static_cast<float>(std::max(outW, outH));
                outW = std::max(1u, static_cast<uint32_t>(std::round(outW * scale)));
                outH = std::max(1u, static_cast<uint32_t>(std::round(outH * scale)));
                bilinearResizeRGBA8(src, w, h, outW, outH, resized);
                uploadPtr = resized.data();
            }

            const std::string dbg = std::string("RT_Bindless_") + tag + "_" +
                                    std::filesystem::path(path).filename().string();
            const uint32_t slot = createAndRegisterBindlessTex(outW, outH, uploadPtr, dbg.c_str());
            if (stbiSrc) stbi_image_free(stbiSrc);

            if (slot == UINT32_MAX) {
                bindlessSlotByPath[path] = UINT32_MAX;
                return fallbackSlot;
            }
            bindlessSlotByPath[path] = slot;
            if (outLoaded) *outLoaded = true;
            CSE_LOG_INFO("RHI", std::string("Vulkan RT Bindless ") + tag + ": slot " +
                                std::to_string(slot) + " (" + std::to_string(outW) + "x" +
                                std::to_string(outH) + ") <- " + path);
            return slot;
        }

        uint32_t getOrPackBindlessOrm(const std::string& aoPath,
                                      const std::string& roughPath,
                                      const std::string& metalPath,
                                      uint32_t& outFlags) {
            if (aoPath.empty() && roughPath.empty() && metalPath.empty()) return whiteSlot;
            const std::string key = aoPath + "|" + roughPath + "|" + metalPath;
            auto it = bindlessOrmByKey.find(key);
            if (it != bindlessOrmByKey.end()) {
                outFlags |= it->second.flags;
                return it->second.slot;
            }

            struct LoadedImg {
                std::vector<unsigned char> owned;
                unsigned char* stbiPtr = nullptr;
                const unsigned char* pixels = nullptr;
                int w = 0;
                int h = 0;
                LoadedImg() = default;
                LoadedImg(LoadedImg&& o) noexcept
                    : owned(std::move(o.owned)), stbiPtr(o.stbiPtr), pixels(o.pixels), w(o.w), h(o.h) {
                    o.stbiPtr = nullptr;
                    o.pixels = nullptr;
                    if (!owned.empty()) pixels = owned.data();
                }
                LoadedImg& operator=(LoadedImg&& o) noexcept {
                    if (this != &o) {
                        if (stbiPtr) stbi_image_free(stbiPtr);
                        owned = std::move(o.owned);
                        stbiPtr = o.stbiPtr;
                        pixels = o.pixels;
                        w = o.w;
                        h = o.h;
                        o.stbiPtr = nullptr;
                        o.pixels = nullptr;
                        if (!owned.empty()) pixels = owned.data();
                    }
                    return *this;
                }
                LoadedImg(const LoadedImg&) = delete;
                LoadedImg& operator=(const LoadedImg&) = delete;
                ~LoadedImg() { if (stbiPtr) stbi_image_free(stbiPtr); }
            };
            auto loadImg = [](const std::string& p) -> LoadedImg {
                LoadedImg out;
                if (p.empty()) return out;
                if (Model::FindEmbeddedTextureRGBA(p, out.w, out.h, out.owned)) {
                    out.pixels = out.owned.data();
                    return out;
                }
                stbi_set_flip_vertically_on_load_thread(1);
                int c = 0;
                out.stbiPtr = stbi_load(p.c_str(), &out.w, &out.h, &c, 4);
                if (!out.stbiPtr) {
                    std::vector<uint8_t> vfsBytes;
                    if (VirtualFileSystem::Global().ReadBytes(p, vfsBytes) && !vfsBytes.empty()) {
                        out.stbiPtr = stbi_load_from_memory(vfsBytes.data(),
                                                            static_cast<int>(vfsBytes.size()),
                                                            &out.w, &out.h, &c, 4);
                    }
                }
                if (!out.stbiPtr || out.w <= 0 || out.h <= 0) {
                    if (out.stbiPtr) stbi_image_free(out.stbiPtr);
                    out.stbiPtr = nullptr;
                    out.pixels = nullptr;
                    out.w = out.h = 0;
                } else {
                    out.pixels = out.stbiPtr;
                }
                return out;
            };

            const bool gltfCombinedMR = (!roughPath.empty() && roughPath == metalPath);
            LoadedImg aoImg, roughImg, metalImg;
            if (gltfCombinedMR) {
                roughImg = loadImg(roughPath);
                if (!aoPath.empty() && aoPath != roughPath) {
                    aoImg = loadImg(aoPath);
                }
            } else {
                aoImg    = loadImg(aoPath);
                roughImg = loadImg(roughPath);
                metalImg = loadImg(metalPath);
            }

            uint32_t maxW = 0, maxH = 0;
            auto consider = [&](const LoadedImg& img) {
                if (img.pixels) {
                    maxW = std::max(maxW, static_cast<uint32_t>(img.w));
                    maxH = std::max(maxH, static_cast<uint32_t>(img.h));
                }
            };
            consider(aoImg);
            consider(roughImg);
            consider(metalImg);

            if (maxW == 0 || maxH == 0) {
                bindlessOrmByKey[key] = { whiteSlot, 0u };
                return whiteSlot;
            }

            const uint32_t hwMax = rhi->Capabilities().maxTextureSize ? rhi->Capabilities().maxTextureSize : kMaxBindlessOrmDim;
            const uint32_t capDim = std::min<uint32_t>(kMaxBindlessOrmDim, hwMax);
            uint32_t outW = maxW;
            uint32_t outH = maxH;
            if (outW > capDim || outH > capDim) {
                const float scale = static_cast<float>(capDim) / static_cast<float>(std::max(outW, outH));
                outW = std::max(1u, static_cast<uint32_t>(std::round(outW * scale)));
                outH = std::max(1u, static_cast<uint32_t>(std::round(outH * scale)));
            }

            std::vector<uint8_t> packed(static_cast<size_t>(outW) * outH * 4u, 255u);
            uint32_t packedFlags = 0;

            if (gltfCombinedMR && roughImg.pixels) {
                if (aoPath == roughPath) {
                    sampleChannelIntoBuffer(roughImg.pixels, roughImg.w, roughImg.h, 0, packed.data(), outW, outH, 0);
                    packedFlags |= 8u;
                }
                sampleChannelIntoBuffer(roughImg.pixels, roughImg.w, roughImg.h, 1, packed.data(), outW, outH, 1);
                sampleChannelIntoBuffer(roughImg.pixels, roughImg.w, roughImg.h, 2, packed.data(), outW, outH, 2);
                packedFlags |= (2u | 4u);
                if (aoImg.pixels) {
                    sampleChannelIntoBuffer(aoImg.pixels, aoImg.w, aoImg.h, 0, packed.data(), outW, outH, 0);
                    packedFlags |= 8u;
                }
            } else {
                if (aoImg.pixels) {
                    sampleChannelIntoBuffer(aoImg.pixels, aoImg.w, aoImg.h, 0, packed.data(), outW, outH, 0);
                    packedFlags |= 8u;
                }
                if (roughImg.pixels) {
                    sampleChannelIntoBuffer(roughImg.pixels, roughImg.w, roughImg.h, 0, packed.data(), outW, outH, 1);
                    packedFlags |= 2u;
                }
                if (metalImg.pixels) {
                    sampleChannelIntoBuffer(metalImg.pixels, metalImg.w, metalImg.h, 0, packed.data(), outW, outH, 2);
                    packedFlags |= 4u;
                }
            }

            const uint32_t slot = createAndRegisterBindlessTex(outW, outH, packed.data(), "RT_Bindless_ORM");
            if (slot == UINT32_MAX) {
                bindlessOrmByKey[key] = { whiteSlot, 0u };
                return whiteSlot;
            }
            bindlessOrmByKey[key] = { slot, packedFlags };
            outFlags |= packedFlags;
            CSE_LOG_INFO("RHI", "Vulkan RT Bindless ORM: slot " + std::to_string(slot) +
                                " (" + std::to_string(outW) + "x" + std::to_string(outH) + ")");
            return slot;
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
                if (!src) {
                    std::vector<uint8_t> vfsBytes;
                    if (VirtualFileSystem::Global().ReadBytes(targetPath, vfsBytes) && !vfsBytes.empty()) {
                        src = stbi_loadf_from_memory(vfsBytes.data(),
                                                     static_cast<int>(vfsBytes.size()),
                                                     &w, &h, &c, 4);
                    }
                }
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

            // 1x1 neutral fallback texture so binding 6 (gEnvMap) is always valid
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
            bd.dynamic = true;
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

        void destroySkinnedEntity(CachedSkinnedEntity& rec) {
            if (rhi && rhi->IsInitialized()) {
                for (auto& g : rec.groups) {
                    if (g.blas.IsValid()) rhi->DestroyAccelerationStructure(g.blas);
                    if (g.vb.IsValid())   rhi->DestroyBuffer(g.vb);
                }
            }
            rec.groups.clear();
        }

        CachedSkinnedEntity* getOrUpdateSkinnedEntity(uint64_t entityKey,
                                                      const Model* model,
                                                      const SkinnedPose& pose,
                                                      bool& outRefitted) {
            outRefitted = false;
            auto it = skinnedCache.find(entityKey);
            if (it != skinnedCache.end() && it->second.model != model) {
                destroySkinnedEntity(it->second);
                skinnedCache.erase(it);
                it = skinnedCache.end();
            }

            if (it == skinnedCache.end()) {
                struct SkinnedBucket {
                    std::vector<glm::vec3>  restPos;
                    std::vector<glm::vec3>  restNrm;
                    std::vector<glm::vec2>  restUV;
                    std::vector<glm::ivec4> restJoints;
                    std::vector<glm::vec4>  restWeights;
                };
                std::map<size_t, SkinnedBucket> buckets;

                auto appendVert = [](SkinnedBucket& b, const Vertex& v,
                                     const SkinData& skin, size_t idx) {
                    b.restPos.push_back(v.Position);
                    b.restNrm.push_back(v.Normal);
                    b.restUV.push_back(v.TexCoords);
                    if (idx < skin.joints.size() && idx < skin.weights.size()) {
                        b.restJoints.push_back(skin.joints[idx]);
                        b.restWeights.push_back(skin.weights[idx]);
                    } else {
                        b.restJoints.emplace_back(0, 0, 0, 0);
                        b.restWeights.emplace_back(1.0f, 0.0f, 0.0f, 0.0f);
                    }
                };

                for (const auto& mesh : model->Meshes()) {
                    const size_t slot = mesh.MaterialIndex();
                    auto& b = buckets[slot];
                    const auto& verts = mesh.Vertices();
                    const auto& inds  = mesh.Indices();
                    const auto& skin  = mesh.Skin();
                    if (inds.size() >= 3) {
                        for (size_t i = 0; i + 2 < inds.size(); i += 3) {
                            const uint32_t i0 = inds[i + 0];
                            const uint32_t i1 = inds[i + 1];
                            const uint32_t i2 = inds[i + 2];
                            if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;
                            appendVert(b, verts[i0], skin, i0);
                            appendVert(b, verts[i1], skin, i1);
                            appendVert(b, verts[i2], skin, i2);
                        }
                    } else if (verts.size() >= 3) {
                        for (size_t i = 0; i + 2 < verts.size(); i += 3) {
                            appendVert(b, verts[i + 0], skin, i + 0);
                            appendVert(b, verts[i + 1], skin, i + 1);
                            appendVert(b, verts[i + 2], skin, i + 2);
                        }
                    }
                }

                CachedSkinnedEntity rec;
                rec.model = model;
                for (auto& [slot, b] : buckets) {
                    const uint32_t vCount = static_cast<uint32_t>(b.restPos.size());
                    if (vCount < 3u) continue;

                    SkinnedGroup g{};
                    g.materialSlot = slot;
                    g.vertexCount  = vCount;
                    g.restPos      = std::move(b.restPos);
                    g.restNrm      = std::move(b.restNrm);
                    g.restUV       = std::move(b.restUV);
                    g.restJoints   = std::move(b.restJoints);
                    g.restWeights  = std::move(b.restWeights);
                    g.posedPos.resize(static_cast<size_t>(vCount) * 3u);
                    g.posedAttrs.reserve(vCount);

                    RHIBufferDesc vbd;
                    vbd.sizeBytes = static_cast<size_t>(vCount) * 3u * sizeof(float);
                    vbd.usageFlags = static_cast<uint32_t>(BufferUsage::Vertex) |
                                     static_cast<uint32_t>(BufferUsage::AccelInput);
                    vbd.dynamic = true;
                    vbd.debugName = "SkinnedE" + std::to_string(entityKey) + "_Slot" + std::to_string(slot) + "_VB";
                    g.vb = rhi->CreateBuffer(vbd);
                    if (!g.vb.IsValid()) continue;

                    RHIAccelStructDesc bd;
                    bd.type = AccelStructType::BottomLevel;
                    bd.maxPrimitivesOrInstances = vCount / 3u;
                    bd.allowUpdate = true; // enables fast Vulkan BLAS PerformUpdate refit!
                    bd.debugName = "SkinnedE" + std::to_string(entityKey) + "_Slot" + std::to_string(slot) + "_BLAS";
                    g.blas = rhi->CreateAccelerationStructure(bd);
                    if (!g.blas.IsValid()) {
                        rhi->DestroyBuffer(g.vb);
                        continue;
                    }

                    g.vertexOffset = static_cast<uint32_t>(allAttrs.size());
                    allAttrs.resize(allAttrs.size() + vCount);
                    attrsDirty = true;
                    rec.groups.push_back(std::move(g));
                }

                if (rec.groups.empty()) return nullptr;
                auto [insIt, _] = skinnedCache.emplace(entityKey, std::move(rec));
                it = insIt;
            }

            CachedSkinnedEntity& rec = it->second;
            uint64_t poseHash = 1469598103934665603ull;
            const size_t palCount = pose.palette.size();
            poseHash = fnvMixBytes(poseHash, &palCount, sizeof(palCount));
            if (palCount > 0) {
                poseHash = fnvMixBytes(poseHash, pose.palette.data(), palCount * sizeof(glm::mat4));
            }
            if (rec.havePoseHash && rec.lastPoseHash == poseHash) {
                return &rec;
            }

            // CPU linear-blend skinning + Vulkan BLAS PerformUpdate refit
            for (auto& g : rec.groups) {
                g.posedAttrs.clear();
                std::vector<glm::vec3> tmpPos(g.vertexCount);
                std::vector<glm::vec3> tmpNrm(g.vertexCount);

                for (uint32_t i = 0; i < g.vertexCount; ++i) {
                    const glm::mat4 m = evalSkinMatrix(pose.palette, g.restJoints[i], g.restWeights[i]);
                    const glm::vec3 p = glm::vec3(m * glm::vec4(g.restPos[i], 1.0f));
                    const glm::vec3 n = glm::mat3(m) * g.restNrm[i];
                    tmpPos[i] = p;
                    tmpNrm[i] = n;
                    g.posedPos[static_cast<size_t>(i) * 3u + 0u] = p.x;
                    g.posedPos[static_cast<size_t>(i) * 3u + 1u] = p.y;
                    g.posedPos[static_cast<size_t>(i) * 3u + 2u] = p.z;
                }
                for (uint32_t i = 0; i + 2u < g.vertexCount; i += 3u) {
                    pushTriangleAttrs(tmpPos[i + 0], tmpNrm[i + 0], g.restUV[i + 0],
                                      tmpPos[i + 1], tmpNrm[i + 1], g.restUV[i + 1],
                                      tmpPos[i + 2], tmpNrm[i + 2], g.restUV[i + 2],
                                      g.posedAttrs);
                }

                rhi->UpdateBuffer(g.vb, 0, g.posedPos.data(), g.posedPos.size() * sizeof(float));
                // Full PreferFastBuild BLAS rebuild (not in-place PerformUpdate) keeps
                // BVH bounds crisp under large limb rotations (e.g. 130-deg jump arms)
                // and synchronizes the vertex write cleanly before TLAS build.
                rhi->BuildBottomLevelAS(g.blas, g.vb, g.vertexCount, sizeof(float) * 3u,
                                        {}, 0, /*performUpdate=*/false);
                g.blasBuiltOnce = true;

                std::memcpy(allAttrs.data() + g.vertexOffset,
                            g.posedAttrs.data(),
                            g.posedAttrs.size() * sizeof(RTVertexAttrGPU));
                if (!attrsDirty && attrsBuf.IsValid()) {
                    rhi->UpdateBuffer(attrsBuf,
                                      static_cast<size_t>(g.vertexOffset) * sizeof(RTVertexAttrGPU),
                                      g.posedAttrs.data(),
                                      g.posedAttrs.size() * sizeof(RTVertexAttrGPU));
                }
            }

            rec.lastPoseHash = poseHash;
            rec.havePoseHash = true;
            outRefitted = true;
            return &rec;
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
            od.renderTarget = true; // allows 2D UI & game-mode hardware overlay pass directly on outputTex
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

        const std::string resolvedShader  = Application::ResolveAssetPath(shaderPath);
        const std::string resolvedDenoise = Application::ResolveAssetPath(denoiseShaderPath);

        const auto compiledRt = ShaderCompiler::CompileFile(
            resolvedShader, "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
        if (!compiledRt.ok) {
            impl_->lastError = "Slang compile failed (" + shaderPath + "): " + compiledRt.diagnostics;
            CSE_LOG_ERROR("RHI", impl_->lastError);
            return false;
        }

        const auto compiledDenoise = ShaderCompiler::CompileFile(
            resolvedDenoise, "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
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
        sd1.debugName = "RTSceneV2_Pass1_Bindless_Skinned";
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

        if (!impl_->initDefaultBindlessTextures()) {
            impl_->lastError = "Failed to initialize Vulkan bindless fallback textures";
            Shutdown();
            return false;
        }

        impl_->allAttrs.clear();
        impl_->attrsDirty = true;

        std::vector<float> cubePos;
        std::vector<RTVertexAttrGPU> cubeAttrs;
        makeUnitCubeGeometry(cubePos, cubeAttrs);
        if (!impl_->createBlasFromTriangles(cubePos, cubeAttrs, "UnitCube", impl_->cubeBlas)) {
            impl_->lastError = "Failed to build unit cube BLAS";
            Shutdown();
            return false;
        }

        impl_->initialized = true;
        CSE_LOG_INFO("RHI", "VulkanRayTracingRenderer (Bindless 4K PBR + Skinned BLAS Refit + HDR IBL + Temporal Denoiser) initialized on " +
                            rhi->Capabilities().deviceName);
        return true;
    }

    void VulkanRayTracingRenderer::Shutdown() {
        if (!impl_) return;
        if (impl_->rhi && impl_->rhi->IsInitialized()) {
            for (auto& [k, sk] : impl_->skinnedCache) {
                impl_->destroySkinnedEntity(sk);
            }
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
            impl_->destroyBindlessTextures();
            if (impl_->envMapTex.IsValid())     impl_->rhi->DestroyTexture(impl_->envMapTex);
            if (impl_->lightsBuf.IsValid())     impl_->rhi->DestroyBuffer(impl_->lightsBuf);
            if (impl_->instancesBuf.IsValid())  impl_->rhi->DestroyBuffer(impl_->instancesBuf);
            if (impl_->attrsBuf.IsValid())      impl_->rhi->DestroyBuffer(impl_->attrsBuf);
            if (impl_->rtUbo.IsValid())         impl_->rhi->DestroyBuffer(impl_->rtUbo);
            if (impl_->denoiseUbo.IsValid())    impl_->rhi->DestroyBuffer(impl_->denoiseUbo);
            if (impl_->rtShader.IsValid())      impl_->rhi->DestroyShader(impl_->rtShader);
            if (impl_->denoiseShader.IsValid()) impl_->rhi->DestroyShader(impl_->denoiseShader);
        } else {
            impl_->destroyBindlessTextures();
        }
        impl_->skinnedCache.clear();
        impl_->modelBlasCache.clear();
        impl_->allAttrs.clear();
        impl_->cubeBlas = {};
        impl_->tlas = {};
        impl_->tlasCapacity = 0;
        impl_->lastSceneHash = 0;
        impl_->haveSceneHash = false;
        impl_->lastLightsHash = 0;
        impl_->haveLightsHash = false;
        impl_->cachedInstanceCount = 0;
        impl_->skinnedRefitEpoch = 0;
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
        std::unordered_set<uint64_t>       activeSkinnedKeys;
        bool                               anySkinnedRefit = false;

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

        auto emitInstance = [&](entt::entity e, const Transform& xf,
                                RHIAccelStructHandle blas, uint32_t vertexOffset,
                                const Material& mat) {
            if (!blas.IsValid()) return;
            uint32_t matFlags = 0;
            bool loadedNormal = false;
            bool loadedEmissive = false;
            const uint32_t albSlot = impl_->getOrLoadBindlessTexture(mat.albedoPath,   impl_->whiteSlot,      "Albedo");
            const uint32_t nrmSlot = impl_->getOrLoadBindlessTexture(mat.normalPath,   impl_->flatNormalSlot, "Normal", &loadedNormal);
            const uint32_t emSlot  = impl_->getOrLoadBindlessTexture(mat.emissivePath, impl_->blackSlot,      "Emissive", &loadedEmissive);
            const uint32_t ormSlot = impl_->getOrPackBindlessOrm(mat.aoPath, mat.roughnessPath, mat.metallicPath, matFlags);

            if (loadedNormal)                           matFlags |= 1u;
            if (mat.shadingModel == ShadingModel::Toon) matFlags |= 16u;
            if (mat.alphaMode == AlphaMode::Mask)       matFlags |= 32u;
            if (mat.alphaMode == AlphaMode::Blend)      matFlags |= 64u;
            if (loadedEmissive)                         matFlags |= 128u;

            const uint32_t id = static_cast<uint32_t>(instances.size());

            RHIRayTracingInstance inst;
            inst.blas = blas;
            inst.instanceID = id;
            // Honor Casts Shadows (NoShadow tag): bit 0 = primary/refl, bit 1 = shadow caster
            inst.instanceMask = reg.any_of<NoShadow>(e) ? 0x01u : 0xFFu;
            mat4ToRowMajor3x4(xf.modelMatrix, inst.transform3x4);
            instances.push_back(inst);

            RTInstanceInfoGPU info{};
            info.vertexOffset  = vertexOffset;
            info.metallic      = std::clamp(mat.metallic, 0.0f, 1.0f);
            info.roughness     = std::clamp(mat.roughness, 0.045f, 1.0f);
            info.flags         = matFlags;
            info.baseColor[0]  = mat.baseColor.r;
            info.baseColor[1]  = mat.baseColor.g;
            info.baseColor[2]  = mat.baseColor.b;
            info.baseColor[3]  = std::clamp(mat.ao, 0.0f, 1.0f);
            info.texIndices[0] = albSlot;
            info.texIndices[1] = nrmSlot;
            info.texIndices[2] = ormSlot;
            info.texIndices[3] = emSlot;
            info.emissive[0]   = mat.emissive.r;
            info.emissive[1]   = mat.emissive.g;
            info.emissive[2]   = mat.emissive.b;
            info.emissive[3]   = (mat.alphaMode == AlphaMode::Mask)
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
                const auto* pose = reg.try_get<SkinnedPose>(e);
                if (pose && pose->valid && !pose->palette.empty() && modelHasSkinData(model)) {
                    const uint64_t entityKey = static_cast<uint64_t>(entt::to_integral(e));
                    bool refitted = false;
                    if (auto* sk = impl_->getOrUpdateSkinnedEntity(entityKey, model, *pose, refitted)) {
                        activeSkinnedKeys.insert(entityKey);
                        if (refitted) anySkinnedRefit = true;
                        for (const auto& g : sk->groups) {
                            emitInstance(e, xf, g.blas, g.vertexOffset,
                                         pickMaterialForSlot(e, model, g.materialSlot));
                        }
                        continue;
                    }
                }
                const Impl::CachedModelBlas& cmb = impl_->getOrCreateModelBlas(model);
                for (const auto& cb : cmb.groups) {
                    emitInstance(e, xf, cb.blas, cb.vertexOffset,
                                 pickMaterialForSlot(e, model, cb.materialSlot));
                }
            } else {
                emitInstance(e, xf, impl_->cubeBlas.blas, impl_->cubeBlas.vertexOffset,
                             pickMaterialForSlot(e, nullptr, 0));
            }
        }

        // Prune deleted or unposed skinned entities so VRAM never leaks across scenes.
        for (auto it = impl_->skinnedCache.begin(); it != impl_->skinnedCache.end(); ) {
            if (activeSkinnedKeys.find(it->first) == activeSkinnedKeys.end()) {
                impl_->destroySkinnedEntity(it->second);
                it = impl_->skinnedCache.erase(it);
                anySkinnedRefit = true;
            } else {
                ++it;
            }
        }
        if (anySkinnedRefit) {
            impl_->skinnedRefitEpoch++;
        }

        if (instances.empty()) {
            RHIRayTracingInstance dummy;
            dummy.blas = impl_->cubeBlas.blas;
            dummy.instanceID = 0;
            dummy.instanceMask = 0x00;
            instances.push_back(dummy);
            RTInstanceInfoGPU info{};
            info.vertexOffset  = impl_->cubeBlas.vertexOffset;
            info.roughness     = 0.5f;
            info.baseColor[0]  = info.baseColor[1] = info.baseColor[2] = info.baseColor[3] = 1.0f;
            info.texIndices[0] = impl_->whiteSlot;
            info.texIndices[1] = impl_->flatNormalSlot;
            info.texIndices[2] = impl_->whiteSlot;
            info.texIndices[3] = impl_->blackSlot;
            instanceInfos.push_back(info);
        }

        uint64_t sceneHash = 1469598103934665603ull;
        const size_t instCount = instances.size();
        sceneHash = fnvMixBytes(sceneHash, &instCount, sizeof(instCount));
        sceneHash = fnvMixBytes(sceneHash, &impl_->skinnedRefitEpoch, sizeof(impl_->skinnedRefitEpoch));
        for (size_t i = 0; i < instCount; ++i) {
            sceneHash = fnvMixBytes(sceneHash, &instances[i].blas.id, sizeof(uint64_t));
            sceneHash = fnvMixBytes(sceneHash, &instances[i].instanceMask, sizeof(uint8_t));
            sceneHash = fnvMixBytes(sceneHash, instances[i].transform3x4, sizeof(float) * 12);
            sceneHash = fnvMixBytes(sceneHash, &instanceInfos[i], sizeof(RTInstanceInfoGPU));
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
        lightsHash = fnvMixBytes(lightsHash, &activeLights, sizeof(activeLights));
        if (!lights.empty()) {
            lightsHash = fnvMixBytes(lightsHash, lights.data(), lights.size() * sizeof(RTLightGPU));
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
            !impl_->ensureEnvMap(scene) ||
            !impl_->ensureResolutionTargets(width, height)) {
            impl_->lastError = "Failed to allocate RT GPU buffers/envMap/targets";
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
            impl_->historyValid = false; // immediate visual feedback when geometry/materials/poses change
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

        // ---- Pass 1: Hardware RayQuery PBR + Bindless 4K Maps + HDR IBL -> currHdrTex + gbufTex[writeIdx] ----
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
        const auto& pfx = scene.PostFX();
        rtParams.sunDir[0]        = sun.x;             rtParams.sunDir[1]        = sun.y;             rtParams.sunDir[2]        = sun.z;             rtParams.sunDir[3]        = sunInt;
        rtParams.sunColor[0]      = sunCol.r;          rtParams.sunColor[1]      = sunCol.g;          rtParams.sunColor[2]      = sunCol.b;          rtParams.sunColor[3]      = timeSeconds;
        rtParams.envZenith[0]     = env.zenith.r;      rtParams.envZenith[1]     = env.zenith.g;      rtParams.envZenith[2]     = env.zenith.b;      rtParams.envZenith[3]     = env.drawSkybox ? 1.0f : 0.0f;
        rtParams.envHorizon[0]    = env.horizon.r;     rtParams.envHorizon[1]    = env.horizon.g;     rtParams.envHorizon[2]    = env.horizon.b;     rtParams.envHorizon[3]    = env.sunIntensity;
        const float orthoHalfH = camera.orthographic
            ? std::max(camera.orthoHalfHeight, 0.01f)
            : 0.0f;
        if ((orthoHalfH > 0.0f) != (impl_->prevOrthoHalfH > 0.0f)) {
            impl_->historyValid = false;
        }
        rtParams.envGround[0]     = env.ground.r;      rtParams.envGround[1]     = env.ground.g;      rtParams.envGround[2]     = env.ground.b;      rtParams.envGround[3]     = orthoHalfH;
        rtParams.fogColorAndDensity[0] = pfx.fog.color.r;
        rtParams.fogColorAndDensity[1] = pfx.fog.color.g;
        rtParams.fogColorAndDensity[2] = pfx.fog.color.b;
        rtParams.fogColorAndDensity[3] = std::max(pfx.fog.density, 0.0f);
        rtParams.fogParams[0] = std::max(pfx.fog.heightFalloff, 0.0f);
        rtParams.fogParams[1] = std::clamp(pfx.fog.maxOpacity, 0.0f, 1.0f);
        rtParams.fogParams[2] = std::clamp(pfx.fog.scattering, 0.0f, 2.0f);
        rtParams.fogParams[3] = pfx.fog.enabled ? 1.0f : 0.0f;

        if (!impl_->rhi->UpdateBuffer(impl_->rtUbo, 0, &rtParams, sizeof(rtParams))) {
            impl_->lastError = "Failed to update RTSceneParamsUBO";
            return false;
        }

        RHIRayQueryDispatchDesc rqDisp;
        rqDisp.computeShader       = impl_->rtShader;
        rqDisp.outputTexture       = impl_->currHdrTex;
        rqDisp.outputTexture1      = impl_->gbufTex[writeIdx];
        rqDisp.tlas                = impl_->tlas;
        rqDisp.uniformBuffer       = impl_->rtUbo;
        rqDisp.storageBuffer0      = impl_->instancesBuf;
        rqDisp.storageBuffer1      = impl_->attrsBuf;
        rqDisp.storageBuffer2      = impl_->lightsBuf;
        rqDisp.sampledTexture0     = impl_->envMapTex; // binding 6 = gEnvMap, binding 7 = gSampler (repeat)
        rqDisp.useBindlessTextures = true;             // set 1 binding 0 = gBindlessTextures[]
        rqDisp.groupsX             = (width + 7u) / 8u;
        rqDisp.groupsY             = (height + 7u) / 8u;
        rqDisp.groupsZ             = 1u;

        if (!impl_->rhi->DispatchRayQueryCompute(rqDisp)) {
            impl_->lastError = "DispatchRayQueryCompute failed";
            return false;
        }

        // ---- Pass 2: Temporal Reprojection + Edge-Aware Spatial Denoiser + Unified Post-FX Stack ----
        uint32_t denoiseFlags = 0;
        if (camera.enableTemporalDenoise) denoiseFlags |= 1u;
        if (camera.enableSpatialDenoise)  denoiseFlags |= 2u;
        if (impl_->historyValid)          denoiseFlags |= 4u;
        if (pfx.bloom.enabled)            denoiseFlags |= 8u;
        if (pfx.outline.enabled)          denoiseFlags |= 16u;
        if (pfx.colorGrade.enabled)       denoiseFlags |= 32u;
        if (pfx.vignette.enabled)         denoiseFlags |= 64u;

        const float effectiveExposure = std::clamp(camera.exposure * pfx.exposure, 0.05f, 16.0f);

        DenoiseParamsUBO dnParams{};
        dnParams.width      = width;
        dnParams.height     = height;
        dnParams.frameIndex = impl_->frameIndex;
        dnParams.flags      = denoiseFlags;
        dnParams.cameraPos[0]      = camera.position.x;   dnParams.cameraPos[1]      = camera.position.y;   dnParams.cameraPos[2]      = camera.position.z;   dnParams.cameraPos[3]      = fovTan;
        dnParams.cameraForward[0]  = fwd.x;               dnParams.cameraForward[1]  = fwd.y;               dnParams.cameraForward[2]  = fwd.z;               dnParams.cameraForward[3]  = 0.14f;
        dnParams.cameraRight[0]    = rgt.x;               dnParams.cameraRight[1]    = rgt.y;               dnParams.cameraRight[2]    = rgt.z;               dnParams.cameraRight[3]    = effectiveExposure;
        dnParams.cameraUp[0]       = up.x;                dnParams.cameraUp[1]       = up.y;                dnParams.cameraUp[2]       = up.z;                dnParams.cameraUp[3]       = static_cast<float>(static_cast<int>(pfx.toneMapper));
        dnParams.prevCamPos[0]     = impl_->prevCamPos.x; dnParams.prevCamPos[1]     = impl_->prevCamPos.y; dnParams.prevCamPos[2]     = impl_->prevCamPos.z; dnParams.prevCamPos[3]     = impl_->prevFovTan;
        dnParams.prevCamForward[0] = impl_->prevCamFwd.x; dnParams.prevCamForward[1] = impl_->prevCamFwd.y; dnParams.prevCamForward[2] = impl_->prevCamFwd.z; dnParams.prevCamForward[3] = orthoHalfH;
        dnParams.prevCamRight[0]   = impl_->prevCamRight.x; dnParams.prevCamRight[1] = impl_->prevCamRight.y; dnParams.prevCamRight[2] = impl_->prevCamRight.z; dnParams.prevCamRight[3] = impl_->prevOrthoHalfH;
        dnParams.prevCamUp[0]      = impl_->prevCamUp.x;  dnParams.prevCamUp[1]      = impl_->prevCamUp.y;  dnParams.prevCamUp[2]      = impl_->prevCamUp.z;
        dnParams.bloomParams[0]    = std::max(pfx.bloom.threshold, 0.0f);
        dnParams.bloomParams[1]    = std::max(pfx.bloom.intensity, 0.0f);
        dnParams.outlineColor[0]   = pfx.outline.color.r;
        dnParams.outlineColor[1]   = pfx.outline.color.g;
        dnParams.outlineColor[2]   = pfx.outline.color.b;
        dnParams.outlineColor[3]   = std::clamp(pfx.outline.strength, 0.0f, 1.0f);
        dnParams.outlineParams[0]  = std::clamp(pfx.outline.thickness, 0.5f, 4.0f);
        dnParams.outlineParams[1]  = std::clamp(pfx.outline.threshold, 0.01f, 1.0f);
        dnParams.gradeParamsA[0]   = std::clamp(pfx.colorGrade.contrast, 0.25f, 3.0f);
        dnParams.gradeParamsA[1]   = std::clamp(pfx.colorGrade.saturation, 0.0f, 3.0f);
        dnParams.gradeParamsA[2]   = std::clamp(pfx.colorGrade.temperature, -1.0f, 1.0f);
        dnParams.gradeParamsA[3]   = std::clamp(pfx.colorGrade.tint, -1.0f, 1.0f);
        dnParams.gradeParamsB[0]   = std::clamp(pfx.colorGrade.lift, -0.5f, 0.5f);
        dnParams.gradeParamsB[1]   = std::clamp(pfx.colorGrade.gain, 0.25f, 3.0f);
        dnParams.vignetteParams[0] = std::clamp(pfx.vignette.intensity, 0.0f, 1.0f);
        dnParams.vignetteParams[1] = std::clamp(pfx.vignette.roundness, 0.0f, 1.0f);
        dnParams.vignetteParams[2] = std::clamp(pfx.vignette.smoothness, 0.05f, 1.0f);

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
        impl_->prevFovTan     = fovTan;
        impl_->prevOrthoHalfH = orthoHalfH;
        impl_->historyValid = true;
        impl_->frameIndex++;

        impl_->lastInstanceCount = static_cast<uint32_t>(instances.size());
        impl_->lastActiveLightCount = activeLights + 1u; // punctual lights + directional sun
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

    RHITextureHandle VulkanRayTracingRenderer::OutputTexture() const {
        return impl_ ? impl_->outputTex : RHITextureHandle{};
    }

    uint64_t VulkanRayTracingRenderer::OutputTextureVersion() const {
        return impl_ ? impl_->outputTexVersion : 0;
    }

    uint32_t VulkanRayTracingRenderer::LastInstanceCount() const { return impl_->lastInstanceCount; }
    uint32_t VulkanRayTracingRenderer::LastActiveLightCount() const { return impl_->lastActiveLightCount; }
    uint32_t VulkanRayTracingRenderer::BindlessTextureCount() const {
        return impl_ ? static_cast<uint32_t>(impl_->ownedBindlessTextures.size()) : 0u;
    }
    uint32_t VulkanRayTracingRenderer::SkinnedEntityCount() const {
        return impl_ ? static_cast<uint32_t>(impl_->skinnedCache.size()) : 0u;
    }
    float    VulkanRayTracingRenderer::LastGpuMs() const { return impl_->lastGpuMs; }
    bool     VulkanRayTracingRenderer::HasHdrEnvironment() const { return impl_ && impl_->hasHdrEnv; }
    const std::string& VulkanRayTracingRenderer::LastError() const { return impl_->lastError; }

} // namespace MyCoreEngine
