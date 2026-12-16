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
#include <unordered_map>

namespace MyCoreEngine {

    namespace {

        constexpr uint32_t kAtlasGrid   = 4;
        constexpr uint32_t kTileSize    = 512;
        constexpr uint32_t kAtlasSize   = kAtlasGrid * kTileSize; // 2048x2048 RGBA8 (16 tiles)
        constexpr uint32_t kMaxLights   = 64;

        struct alignas(16) SceneRayParamsUBO {
            uint32_t width;
            uint32_t height;
            uint32_t lightCount;
            float    fovTan;
            float    cameraPos[4];
            float    cameraForward[4];
            float    cameraRight[4];
            float    cameraUp[4];
            float    sunDir[4];
            float    sunColor[4];
        };

        struct alignas(16) RTInstanceInfoGPU {
            uint32_t vertexOffset;
            float    metallic;
            float    roughness;
            uint32_t flags;
            float    baseColor[4];
            float    atlasRect[4]; // u0, v0, uSpan, vSpan
        };

        struct alignas(16) RTVertexAttrGPU {
            float normalAndU[4]; // nx, ny, nz, u
            float vAndPad[4];    // v, 0, 0, 0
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
                    a.vAndPad[0]    = uvs[k][1];
                    outAttrs.push_back(a);
                }
            }
        }

        void pushTriangleAttrs(const Vertex& v0, const Vertex& v1, const Vertex& v2,
                               std::vector<RTVertexAttrGPU>& outAttrs) {
            glm::vec3 faceN = glm::cross(v1.Position - v0.Position, v2.Position - v0.Position);
            const float fl = glm::length(faceN);
            faceN = (fl > 1e-6f) ? (faceN / fl) : glm::vec3(0.f, 1.f, 0.f);

            auto emit = [&](const Vertex& v) {
                const float l = glm::length(v.Normal);
                const glm::vec3 nn = (l > 1e-4f) ? (v.Normal / l) : faceN;
                RTVertexAttrGPU a{};
                a.normalAndU[0] = nn.x;
                a.normalAndU[1] = nn.y;
                a.normalAndU[2] = nn.z;
                a.normalAndU[3] = v.TexCoords.x;
                a.vAndPad[0]    = v.TexCoords.y;
                outAttrs.push_back(a);
            };
            emit(v0);
            emit(v1);
            emit(v2);
        }

        void tileRect(uint32_t tileIdx, float outRect[4]) {
            const uint32_t tx = tileIdx % kAtlasGrid;
            const uint32_t ty = tileIdx / kAtlasGrid;
            // Half-texel inset prevents bilinear filtering bleed between adjacent tiles
            const float pad = 1.0f / static_cast<float>(kAtlasSize);
            const float inv = 1.0f / static_cast<float>(kAtlasGrid);
            outRect[0] = tx * inv + pad;
            outRect[1] = ty * inv + pad;
            outRect[2] = inv - 2.0f * pad;
            outRect[3] = inv - 2.0f * pad;
        }

    } // namespace

    struct VulkanRayTracingRenderer::Impl {
        struct CachedBlas {
            RHIBufferHandle      vb{};
            RHIAccelStructHandle blas{};
            uint32_t             vertexOffset = 0; // in RTVertexAttrGPU elements
        };

        IRHIBackend*     rhi = nullptr;
        bool             initialized = false;
        RHIShaderHandle  computeShader{};
        RHIBufferHandle  ubo{};
        RHITextureHandle outputTex{};
        uint32_t         outputW = 0;
        uint32_t         outputH = 0;

        CachedBlas       cubeBlas{};
        std::unordered_map<const Model*, CachedBlas> modelBlasCache;

        // Global packed vertex normals + UVs across all cached BLASes
        std::vector<RTVertexAttrGPU> allAttrs;
        RHIBufferHandle              attrsBuf{};
        bool                         attrsDirty = true;

        // Per-frame instance material/atlas table + dynamic lights buffer
        RHIBufferHandle              instancesBuf{};
        size_t                       instancesBufBytes = 0;
        RHIBufferHandle              lightsBuf{};

        // 2048x2048 RGBA8 diffuse texture atlas (tile 0 = solid white, tiles 1..15 = loaded textures)
        std::vector<uint8_t>                      atlasPixels;
        std::unordered_map<std::string, uint32_t> atlasTileByPath;
        uint32_t                                  nextAtlasTile = 1;
        RHITextureHandle                          atlasTex{};
        bool                                      atlasDirty = true;

        RHIAccelStructHandle tlas{};
        uint32_t             tlasCapacity = 0;
        uint64_t             lastSceneHash = 0;
        bool                 haveSceneHash = false;
        uint64_t             lastLightsHash = 0;
        bool                 haveLightsHash = false;
        uint32_t             cachedInstanceCount = 0;

        uint32_t         lastInstanceCount = 0;
        float            lastGpuMs = 0.0f;
        std::string      lastError;

        void initAtlasWhiteTile() {
            atlasPixels.assign(static_cast<size_t>(kAtlasSize) * kAtlasSize * 4u, 255u);
            atlasTileByPath.clear();
            nextAtlasTile = 1;
            atlasDirty = true;
        }

        uint32_t getOrLoadAtlasTile(const std::string& path) {
            if (path.empty()) return 0; // white tile
            auto it = atlasTileByPath.find(path);
            if (it != atlasTileByPath.end()) return it->second;
            if (nextAtlasTile >= kAtlasGrid * kAtlasGrid) return 0; // atlas full -> white fallback

            stbi_set_flip_vertically_on_load_thread(1);
            int w = 0, h = 0, c = 0;
            unsigned char* src = stbi_load(path.c_str(), &w, &h, &c, 4);
            if (!src || w <= 0 || h <= 0) {
                if (src) stbi_image_free(src);
                atlasTileByPath[path] = 0;
                return 0;
            }

            const uint32_t tileIdx = nextAtlasTile++;
            const uint32_t tx = (tileIdx % kAtlasGrid) * kTileSize;
            const uint32_t ty = (tileIdx / kAtlasGrid) * kTileSize;

            // Bilinear resample src (w x h) -> tile (kTileSize x kTileSize)
            for (uint32_t y = 0; y < kTileSize; ++y) {
                const float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(h) / static_cast<float>(kTileSize) - 0.5f;
                const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, h - 1);
                const int y1 = std::min(y0 + 1, h - 1);
                const float wy = std::clamp(fy - y0, 0.0f, 1.0f);

                for (uint32_t x = 0; x < kTileSize; ++x) {
                    const float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(w) / static_cast<float>(kTileSize) - 0.5f;
                    const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, w - 1);
                    const int x1 = std::min(x0 + 1, w - 1);
                    const float wx = std::clamp(fx - x0, 0.0f, 1.0f);

                    const uint8_t* p00 = src + (static_cast<size_t>(y0) * w + x0) * 4u;
                    const uint8_t* p10 = src + (static_cast<size_t>(y0) * w + x1) * 4u;
                    const uint8_t* p01 = src + (static_cast<size_t>(y1) * w + x0) * 4u;
                    const uint8_t* p11 = src + (static_cast<size_t>(y1) * w + x1) * 4u;

                    uint8_t* dst = atlasPixels.data() + (static_cast<size_t>(ty + y) * kAtlasSize + (tx + x)) * 4u;
                    for (int ch = 0; ch < 4; ++ch) {
                        const float top = p00[ch] * (1.f - wx) + p10[ch] * wx;
                        const float bot = p01[ch] * (1.f - wx) + p11[ch] * wx;
                        const float val = top * (1.f - wy) + bot * wy;
                        dst[ch] = static_cast<uint8_t>(std::clamp(val + 0.5f, 0.0f, 255.0f));
                    }
                }
            }

            stbi_image_free(src);
            atlasTileByPath[path] = tileIdx;
            atlasDirty = true;
            CSE_LOG_INFO("RHI", "Vulkan RT Atlas: loaded tile " + std::to_string(tileIdx) + " <- " + path);
            return tileIdx;
        }

        bool syncAtlasTexture() {
            if (!atlasDirty && atlasTex.IsValid()) return true;
            if (atlasTex.IsValid()) {
                rhi->DestroyTexture(atlasTex);
                atlasTex = {};
            }
            RHITextureDesc td;
            td.width = kAtlasSize;
            td.height = kAtlasSize;
            td.format = TextureFormat::RGBA8_UNORM;
            td.initialData = atlasPixels.data();
            td.debugName = "RTDiffuseAtlas2048";
            atlasTex = rhi->CreateTexture(td);
            if (!atlasTex.IsValid()) return false;
            atlasDirty = false;
            return true;
        }

        CachedBlas buildBlas(const std::vector<float>& positions,
                             const std::vector<RTVertexAttrGPU>& attrs,
                             const char* name) {
            CachedBlas cb{};
            if (!rhi || positions.size() < 9) return cb;
            const uint32_t vertCount = static_cast<uint32_t>(positions.size() / 3);
            const uint32_t triCount = vertCount / 3;

            RHIBufferDesc bd;
            bd.sizeBytes = positions.size() * sizeof(float);
            bd.usageFlags = static_cast<uint32_t>(BufferUsage::Vertex) |
                            static_cast<uint32_t>(BufferUsage::AccelInput);
            bd.initialData = positions.data();
            bd.debugName = std::string(name) + "_VB";
            cb.vb = rhi->CreateBuffer(bd);
            if (!cb.vb.IsValid()) return cb;

            RHIAccelStructDesc ad;
            ad.type = AccelStructType::BottomLevel;
            ad.maxPrimitivesOrInstances = triCount;
            ad.debugName = std::string(name) + "_BLAS";
            cb.blas = rhi->CreateAccelerationStructure(ad);
            if (!cb.blas.IsValid() || !rhi->BuildBottomLevelAS(cb.blas, cb.vb, vertCount, sizeof(float) * 3)) {
                if (cb.blas.IsValid()) rhi->DestroyAccelerationStructure(cb.blas);
                rhi->DestroyBuffer(cb.vb);
                return {};
            }

            cb.vertexOffset = static_cast<uint32_t>(allAttrs.size());
            allAttrs.insert(allAttrs.end(), attrs.begin(), attrs.end());
            attrsDirty = true;
            return cb;
        }

        const CachedBlas& getOrCreateModelBlas(const Model* model) {
            if (!model) return cubeBlas;
            auto it = modelBlasCache.find(model);
            if (it != modelBlasCache.end()) {
                return it->second.blas.IsValid() ? it->second : cubeBlas;
            }

            std::vector<float> tris;
            std::vector<RTVertexAttrGPU> attrs;
            for (const auto& mesh : model->Meshes()) {
                const auto& verts = mesh.Vertices();
                const auto& idxs = mesh.Indices();
                if (!idxs.empty()) {
                    const size_t triNum = idxs.size() / 3;
                    tris.reserve(tris.size() + triNum * 9);
                    attrs.reserve(attrs.size() + triNum * 3);
                    for (size_t t = 0; t + 2 < idxs.size(); t += 3) {
                        const unsigned i0 = idxs[t], i1 = idxs[t + 1], i2 = idxs[t + 2];
                        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;
                        const auto& v0 = verts[i0];
                        const auto& v1 = verts[i1];
                        const auto& v2 = verts[i2];
                        tris.push_back(v0.Position.x); tris.push_back(v0.Position.y); tris.push_back(v0.Position.z);
                        tris.push_back(v1.Position.x); tris.push_back(v1.Position.y); tris.push_back(v1.Position.z);
                        tris.push_back(v2.Position.x); tris.push_back(v2.Position.y); tris.push_back(v2.Position.z);
                        pushTriangleAttrs(v0, v1, v2, attrs);
                    }
                } else {
                    const size_t triNum = verts.size() / 3;
                    tris.reserve(tris.size() + triNum * 9);
                    attrs.reserve(attrs.size() + triNum * 3);
                    for (size_t t = 0; t + 2 < verts.size(); t += 3) {
                        const auto& v0 = verts[t];
                        const auto& v1 = verts[t + 1];
                        const auto& v2 = verts[t + 2];
                        tris.push_back(v0.Position.x); tris.push_back(v0.Position.y); tris.push_back(v0.Position.z);
                        tris.push_back(v1.Position.x); tris.push_back(v1.Position.y); tris.push_back(v1.Position.z);
                        tris.push_back(v2.Position.x); tris.push_back(v2.Position.y); tris.push_back(v2.Position.z);
                        pushTriangleAttrs(v0, v1, v2, attrs);
                    }
                }
            }
            CachedBlas cb = (tris.size() >= 9)
                ? buildBlas(tris, attrs, model->SourcePath().empty() ? "Model" : model->SourcePath().c_str())
                : CachedBlas{};
            auto [ins, _] = modelBlasCache.emplace(model, cb);
            return ins->second.blas.IsValid() ? ins->second : cubeBlas;
        }

        bool syncAttrsBuffer() {
            if (!attrsDirty && attrsBuf.IsValid()) return true;
            if (allAttrs.empty()) return false;
            if (attrsBuf.IsValid()) {
                rhi->DestroyBuffer(attrsBuf);
                attrsBuf = {};
            }
            RHIBufferDesc bd;
            bd.sizeBytes = allAttrs.size() * sizeof(RTVertexAttrGPU);
            bd.structStride = sizeof(RTVertexAttrGPU);
            bd.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
            bd.initialData = allAttrs.data();
            bd.debugName = "RTGlobalVertexAttrs";
            attrsBuf = rhi->CreateBuffer(bd);
            if (!attrsBuf.IsValid()) return false;
            attrsDirty = false;
            return true;
        }

        bool uploadInstancesBuffer(const std::vector<RTInstanceInfoGPU>& infos) {
            if (infos.empty()) return false;
            const size_t bytes = infos.size() * sizeof(RTInstanceInfoGPU);
            if (!instancesBuf.IsValid() || bytes > instancesBufBytes) {
                if (instancesBuf.IsValid()) {
                    rhi->DestroyBuffer(instancesBuf);
                    instancesBuf = {};
                }
                const size_t allocBytes = std::max<size_t>(bytes, 64 * sizeof(RTInstanceInfoGPU));
                RHIBufferDesc bd;
                bd.sizeBytes = allocBytes;
                bd.structStride = sizeof(RTInstanceInfoGPU);
                bd.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
                bd.debugName = "RTInstanceMaterials";
                instancesBuf = rhi->CreateBuffer(bd);
                if (!instancesBuf.IsValid()) return false;
                instancesBufBytes = allocBytes;
            }
            return rhi->UpdateBuffer(instancesBuf, 0, infos.data(), bytes);
        }

        bool ensureOutputTexture(uint32_t w, uint32_t h) {
            if (outputTex.IsValid() && outputW == w && outputH == h) return true;
            if (outputTex.IsValid()) {
                rhi->DestroyTexture(outputTex);
                outputTex = {};
            }
            RHITextureDesc td;
            td.width = w;
            td.height = h;
            td.format = TextureFormat::RGBA8_UNORM;
            td.storage = true;
            td.debugName = "VulkanRTViewportOutput";
            outputTex = rhi->CreateTexture(td);
            if (!outputTex.IsValid()) return false;
            outputW = w;
            outputH = h;
            return true;
        }

        bool ensureTlasCapacity(uint32_t count) {
            const uint32_t needed = std::max<uint32_t>(16u, count);
            if (tlas.IsValid() && tlasCapacity >= needed) return true;
            if (tlas.IsValid()) {
                rhi->DestroyAccelerationStructure(tlas);
                tlas = {};
            }
            RHIAccelStructDesc ad;
            ad.type = AccelStructType::TopLevel;
            ad.allowUpdate = true;
            ad.maxPrimitivesOrInstances = needed;
            ad.debugName = "VulkanRTSceneTLAS";
            tlas = rhi->CreateAccelerationStructure(ad);
            if (!tlas.IsValid()) return false;
            tlasCapacity = needed;
            return true;
        }
    };

    VulkanRayTracingRenderer::VulkanRayTracingRenderer() : impl_(std::make_unique<Impl>()) {}
    VulkanRayTracingRenderer::~VulkanRayTracingRenderer() { Shutdown(); }

    bool VulkanRayTracingRenderer::Initialize(IRHIBackend* rhi, const std::string& shaderPath) {
        Shutdown();
        if (!rhi || !rhi->IsInitialized()) {
            impl_->lastError = "VulkanRayTracingRenderer: RHI backend not initialized";
            return false;
        }
        if (!rhi->Capabilities().supportsRayQuery) {
            impl_->lastError = "VulkanRayTracingRenderer: GPU lacks VK_KHR_ray_query";
            return false;
        }
        if (!ShaderCompiler::IsAvailable()) {
            impl_->lastError = "VulkanRayTracingRenderer: Slang shader compiler unavailable";
            return false;
        }

        impl_->rhi = rhi;

        const auto compiled = ShaderCompiler::CompileFile(
            shaderPath, "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
        if (!compiled.ok) {
            impl_->lastError = "Slang compile failed (" + shaderPath + "): " + compiled.diagnostics;
            CSE_LOG_ERROR("RHI", impl_->lastError);
            return false;
        }

        RHIShaderDesc sd;
        sd.stage = ShaderStage::Compute;
        sd.format = ShaderBytecodeFormat::SPIRV;
        sd.entryPoint = "CSMain";
        sd.bytecode = compiled.bytecode;
        sd.debugName = "rt_scene_v2_CSMain";
        impl_->computeShader = rhi->CreateShader(sd);
        if (!impl_->computeShader.IsValid()) {
            impl_->lastError = "Failed to create Vulkan RT compute shader";
            return false;
        }

        RHIBufferDesc ubDesc;
        ubDesc.sizeBytes = sizeof(SceneRayParamsUBO);
        ubDesc.usageFlags = static_cast<uint32_t>(BufferUsage::Uniform);
        ubDesc.debugName = "RTSceneParamsUBO";
        impl_->ubo = rhi->CreateBuffer(ubDesc);

        RHIBufferDesc lbDesc;
        lbDesc.sizeBytes = sizeof(RTLightGPU) * kMaxLights;
        lbDesc.structStride = sizeof(RTLightGPU);
        lbDesc.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
        lbDesc.debugName = "RTSceneLights";
        impl_->lightsBuf = rhi->CreateBuffer(lbDesc);

        if (!impl_->ubo.IsValid() || !impl_->lightsBuf.IsValid()) {
            impl_->lastError = "Failed to create RTSceneParamsUBO / RTSceneLights";
            Shutdown();
            return false;
        }

        impl_->initAtlasWhiteTile();

        std::vector<float> cubePos;
        std::vector<RTVertexAttrGPU> cubeAttrs;
        makeUnitCubeGeometry(cubePos, cubeAttrs);
        impl_->cubeBlas = impl_->buildBlas(cubePos, cubeAttrs, "RTUnitCube");
        if (!impl_->cubeBlas.blas.IsValid()) {
            impl_->lastError = "Failed to build unit cube BLAS";
            Shutdown();
            return false;
        }

        impl_->initialized = true;
        impl_->lastError.clear();
        CSE_LOG_INFO("RHI", "VulkanRayTracingRenderer initialized on " + rhi->Capabilities().deviceName);
        return true;
    }

    void VulkanRayTracingRenderer::Shutdown() {
        if (!impl_ || !impl_->rhi) return;
        IRHIBackend* rhi = impl_->rhi;

        if (impl_->tlas.IsValid())          rhi->DestroyAccelerationStructure(impl_->tlas);
        if (impl_->outputTex.IsValid())     rhi->DestroyTexture(impl_->outputTex);
        if (impl_->atlasTex.IsValid())      rhi->DestroyTexture(impl_->atlasTex);
        if (impl_->lightsBuf.IsValid())     rhi->DestroyBuffer(impl_->lightsBuf);
        if (impl_->instancesBuf.IsValid())  rhi->DestroyBuffer(impl_->instancesBuf);
        if (impl_->attrsBuf.IsValid())      rhi->DestroyBuffer(impl_->attrsBuf);
        if (impl_->ubo.IsValid())           rhi->DestroyBuffer(impl_->ubo);
        if (impl_->computeShader.IsValid()) rhi->DestroyShader(impl_->computeShader);

        auto destroyBlas = [&](Impl::CachedBlas& cb) {
            if (cb.blas.IsValid()) rhi->DestroyAccelerationStructure(cb.blas);
            if (cb.vb.IsValid())   rhi->DestroyBuffer(cb.vb);
            cb = {};
        };
        destroyBlas(impl_->cubeBlas);
        for (auto& [ptr, cb] : impl_->modelBlasCache) destroyBlas(cb);
        impl_->modelBlasCache.clear();
        impl_->allAttrs.clear();
        impl_->atlasPixels.clear();
        impl_->atlasTileByPath.clear();

        impl_->tlas = {};
        impl_->tlasCapacity = 0;
        impl_->lastSceneHash = 0;
        impl_->haveSceneHash = false;
        impl_->lastLightsHash = 0;
        impl_->haveLightsHash = false;
        impl_->cachedInstanceCount = 0;
        impl_->outputTex = {};
        impl_->outputW = 0;
        impl_->outputH = 0;
        impl_->atlasTex = {};
        impl_->atlasDirty = true;
        impl_->lightsBuf = {};
        impl_->instancesBuf = {};
        impl_->instancesBufBytes = 0;
        impl_->attrsBuf = {};
        impl_->attrsDirty = true;
        impl_->ubo = {};
        impl_->computeShader = {};
        impl_->rhi = nullptr;
        impl_->initialized = false;
    }

    bool VulkanRayTracingRenderer::IsInitialized() const { return impl_->initialized; }

    bool VulkanRayTracingRenderer::RenderScene(Scene& scene,
                                               const RTCameraParams& camera,
                                               uint32_t width,
                                               uint32_t height,
                                               float timeSeconds,
                                               std::vector<uint8_t>& outRGBA) {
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

        auto pickMaterial = [&](entt::entity e, const Model* model) -> Material {
            if (auto* ov = reg.try_get<MaterialOverrides>(e)) {
                auto it = ov->byIndex.find(0);
                if (it != ov->byIndex.end() && it->second) return *it->second;
            }
            if (model) {
                // Prefer the first mesh's assigned material (carries the real diffuse texture!)
                for (const auto& mesh : model->Meshes()) {
                    if (mesh.GetMaterial() && !mesh.GetMaterial()->albedoPath.empty()) {
                        return *mesh.GetMaterial();
                    }
                }
                for (const auto& mh : model->Materials()) {
                    if (mh && !mh->albedoPath.empty()) return *mh;
                }
                for (const auto& mh : model->Materials()) {
                    if (mh) return *mh;
                }
            }
            return Material{};
        };

        for (auto e : reg.view<Transform>()) {
            const Model* model = nullptr;
            if (auto* mc = reg.try_get<ModelComponent>(e)) model = mc->model.get();
            if (sceneHasModels && !model) continue;
            if (!sceneHasModels && (reg.all_of<CameraComponent>(e) || reg.all_of<LightComponent>(e))) {
                continue;
            }

            const auto& xf = reg.get<Transform>(e);
            const Impl::CachedBlas& cb = model ? impl_->getOrCreateModelBlas(model) : impl_->cubeBlas;
            if (!cb.blas.IsValid()) continue;

            const Material mat = pickMaterial(e, model);
            const uint32_t tileIdx = impl_->getOrLoadAtlasTile(mat.albedoPath);
            const uint32_t id = static_cast<uint32_t>(instances.size());

            RHIRayTracingInstance inst;
            inst.blas = cb.blas;
            inst.instanceID = id;
            inst.instanceMask = 0xFF;
            mat4ToRowMajor3x4(xf.modelMatrix, inst.transform3x4);
            instances.push_back(inst);

            RTInstanceInfoGPU info{};
            info.vertexOffset = cb.vertexOffset;
            info.metallic = mat.metallic;
            info.roughness = std::clamp(mat.roughness, 0.05f, 1.0f);
            info.flags = 0;
            info.baseColor[0] = mat.baseColor.r;
            info.baseColor[1] = mat.baseColor.g;
            info.baseColor[2] = mat.baseColor.b;
            info.baseColor[3] = 1.0f;
            tileRect(tileIdx, info.atlasRect);
            instanceInfos.push_back(info);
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
            tileRect(0, info.atlasRect);
            instanceInfos.push_back(info);
        }

        // Compute a fast 64-bit fingerprint of instance transforms + materials;
        // when flying the camera over a static scene, skip TLAS & instance buffer
        // rebuild completely (huge win at 400+ instances!).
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
            sceneHash = mixBytes(sceneHash, instances[i].transform3x4, sizeof(float) * 12);
            sceneHash = mixBytes(sceneHash, &instanceInfos[i], sizeof(RTInstanceInfoGPU));
        }

        // Gather dynamic Point & Spot lights from ECS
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
        }

        if (!impl_->syncAttrsBuffer() ||
            !impl_->syncAtlasTexture() ||
            !impl_->ensureOutputTexture(width, height)) {
            impl_->lastError = "Failed to allocate RT GPU buffers/atlas/output texture";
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
        }

        const glm::vec3 fwd = glm::length(camera.forward) > 1e-4f
            ? glm::normalize(camera.forward) : glm::vec3(0.f, 0.f, -1.f);
        const glm::vec3 rgt = glm::length(camera.right) > 1e-4f
            ? glm::normalize(camera.right) : glm::normalize(glm::cross(fwd, glm::vec3(0.f, 1.f, 0.f)));
        const glm::vec3 up = glm::length(camera.up) > 1e-4f
            ? glm::normalize(camera.up) : glm::cross(rgt, fwd);

        glm::vec3 sun = -scene.LightDir();
        if (glm::length(sun) < 1e-4f) sun = glm::vec3(0.45f, 0.85f, 0.35f);
        sun = glm::normalize(sun);
        if (sun.y < 0.05f) sun = -sun;

        const glm::vec3 sunCol = scene.LightColor();
        const float sunInt = std::max(scene.LightIntensity(), 0.5f);

        SceneRayParamsUBO params{};
        params.width = width;
        params.height = height;
        params.lightCount = activeLights;
        params.fovTan = std::tan(glm::radians(std::clamp(camera.fovDeg, 15.0f, 120.0f) * 0.5f));
        params.cameraPos[0] = camera.position.x;
        params.cameraPos[1] = camera.position.y;
        params.cameraPos[2] = camera.position.z;
        params.cameraPos[3] = camera.enableReflections ? 1.0f : 0.0f;
        params.cameraForward[0] = fwd.x; params.cameraForward[1] = fwd.y; params.cameraForward[2] = fwd.z;
        params.cameraRight[0]   = rgt.x; params.cameraRight[1]   = rgt.y; params.cameraRight[2]   = rgt.z;
        params.cameraUp[0]      = up.x;  params.cameraUp[1]      = up.y;  params.cameraUp[2]      = up.z;
        params.sunDir[0]        = sun.x; params.sunDir[1]        = sun.y; params.sunDir[2]        = sun.z;
        params.sunDir[3]        = sunInt;
        params.sunColor[0]      = sunCol.r;
        params.sunColor[1]      = sunCol.g;
        params.sunColor[2]      = sunCol.b;
        params.sunColor[3]      = timeSeconds;

        if (!impl_->rhi->UpdateBuffer(impl_->ubo, 0, &params, sizeof(params))) {
            impl_->lastError = "Failed to update RTSceneParamsUBO";
            return false;
        }

        RHIRayQueryDispatchDesc disp;
        disp.computeShader   = impl_->computeShader;
        disp.outputTexture   = impl_->outputTex;
        disp.tlas            = impl_->tlas;
        disp.uniformBuffer   = impl_->ubo;
        disp.storageBuffer0  = impl_->instancesBuf;
        disp.storageBuffer1  = impl_->attrsBuf;
        disp.storageBuffer2  = impl_->lightsBuf;
        disp.sampledTexture0 = impl_->atlasTex;
        disp.groupsX = (width + 7u) / 8u;
        disp.groupsY = (height + 7u) / 8u;
        disp.groupsZ = 1u;

        if (!impl_->rhi->DispatchRayQueryCompute(disp)) {
            impl_->lastError = "DispatchRayQueryCompute failed";
            return false;
        }
        if (!impl_->rhi->ReadbackTextureRGBA8(impl_->outputTex, width, height, outRGBA)) {
            impl_->lastError = "ReadbackTextureRGBA8 failed";
            return false;
        }

        impl_->lastInstanceCount = static_cast<uint32_t>(instances.size());
        impl_->lastGpuMs = impl_->rhi->LastGpuFrameMs();
        return true;
    }

    uint32_t VulkanRayTracingRenderer::LastInstanceCount() const { return impl_->lastInstanceCount; }
    float    VulkanRayTracingRenderer::LastGpuMs() const { return impl_->lastGpuMs; }
    const std::string& VulkanRayTracingRenderer::LastError() const { return impl_->lastError; }

} // namespace MyCoreEngine
