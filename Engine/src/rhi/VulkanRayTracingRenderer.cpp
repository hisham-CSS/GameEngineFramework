#include "VulkanRayTracingRenderer.h"
#include "ShaderCompiler.h"
#include "../core/Components.h"
#include "../core/Log.h"
#include "../core/Scene.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace MyCoreEngine {

    namespace {

        struct alignas(16) SceneRayParamsUBO {
            uint32_t width;
            uint32_t height;
            float    time;
            float    fovTan;
            float    cameraPos[4];
            float    cameraForward[4];
            float    cameraRight[4];
            float    cameraUp[4];
            float    sunDir[4];
            float    sunColor[4];
        };

        struct alignas(16) RTInstanceInfoGPU {
            uint32_t normalOffset;
            float    metallic;
            float    roughness;
            uint32_t flags;
            float    baseColor[4];
        };

        void mat4ToRowMajor3x4(const glm::mat4& m, float out[12]) {
            out[0] = m[0][0]; out[1] = m[1][0]; out[2]  = m[2][0]; out[3]  = m[3][0];
            out[4] = m[0][1]; out[5] = m[1][1]; out[6]  = m[2][1]; out[7]  = m[3][1];
            out[8] = m[0][2]; out[9] = m[1][2]; out[10] = m[2][2]; out[11] = m[3][2];
        }

        // Unit cube centered at origin [-0.5, 0.5]^3 (12 triangles = 36 vertices)
        void makeUnitCubeGeometry(std::vector<float>& outPos, std::vector<float>& outNormals4) {
            const float v[8][3] = {
                {-0.5f,-0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f},
                {-0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}
            };
            const int faces[6][6] = {
                {0,1,2, 0,2,3}, // -Z
                {4,6,5, 4,7,6}, // +Z
                {0,4,5, 0,5,1}, // -Y
                {3,2,6, 3,6,7}, // +Y
                {0,3,7, 0,7,4}, // -X
                {1,5,6, 1,6,2}, // +X
            };
            const float fn[6][3] = {
                {0,0,-1}, {0,0,1}, {0,-1,0}, {0,1,0}, {-1,0,0}, {1,0,0}
            };
            outPos.reserve(36 * 3);
            outNormals4.reserve(36 * 4);
            for (int f = 0; f < 6; ++f) {
                for (int k = 0; k < 6; ++k) {
                    const int i = faces[f][k];
                    outPos.push_back(v[i][0]);
                    outPos.push_back(v[i][1]);
                    outPos.push_back(v[i][2]);
                    outNormals4.push_back(fn[f][0]);
                    outNormals4.push_back(fn[f][1]);
                    outNormals4.push_back(fn[f][2]);
                    outNormals4.push_back(0.0f);
                }
            }
        }

        void pushTriangleNormals(const glm::vec3& p0, const glm::vec3& p1, const glm::vec3& p2,
                                 const glm::vec3& n0, const glm::vec3& n1, const glm::vec3& n2,
                                 std::vector<float>& outNormals4) {
            glm::vec3 faceN = glm::cross(p1 - p0, p2 - p0);
            const float fl = glm::length(faceN);
            faceN = (fl > 1e-6f) ? (faceN / fl) : glm::vec3(0.f, 1.f, 0.f);
            auto emit = [&](const glm::vec3& n) {
                const float l = glm::length(n);
                const glm::vec3 nn = (l > 1e-4f) ? (n / l) : faceN;
                outNormals4.push_back(nn.x);
                outNormals4.push_back(nn.y);
                outNormals4.push_back(nn.z);
                outNormals4.push_back(0.0f);
            };
            emit(n0);
            emit(n1);
            emit(n2);
        }

    } // namespace

    struct VulkanRayTracingRenderer::Impl {
        struct CachedBlas {
            RHIBufferHandle      vb{};
            RHIAccelStructHandle blas{};
            uint32_t             normalOffset = 0; // in float4 elements inside allNormals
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

        // Global packed float4 vertex normals across all cached BLASes
        std::vector<float> allNormals4;
        RHIBufferHandle    normalsBuf{};
        bool               normalsDirty = true;

        // Per-frame instance material & normal-offset table
        RHIBufferHandle    instancesBuf{};
        size_t             instancesBufBytes = 0;

        RHIAccelStructHandle tlas{};
        uint32_t             tlasCapacity = 0;

        uint32_t         lastInstanceCount = 0;
        float            lastGpuMs = 0.0f;
        std::string      lastError;

        CachedBlas buildBlas(const std::vector<float>& positions,
                             const std::vector<float>& normals4,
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

            cb.normalOffset = static_cast<uint32_t>(allNormals4.size() / 4);
            allNormals4.insert(allNormals4.end(), normals4.begin(), normals4.end());
            normalsDirty = true;
            return cb;
        }

        const CachedBlas& getOrCreateModelBlas(const Model* model) {
            if (!model) return cubeBlas;
            auto it = modelBlasCache.find(model);
            if (it != modelBlasCache.end()) {
                return it->second.blas.IsValid() ? it->second : cubeBlas;
            }

            std::vector<float> tris;
            std::vector<float> norms;
            for (const auto& mesh : model->Meshes()) {
                const auto& verts = mesh.Vertices();
                const auto& idxs = mesh.Indices();
                if (!idxs.empty()) {
                    const size_t triNum = idxs.size() / 3;
                    tris.reserve(tris.size() + triNum * 9);
                    norms.reserve(norms.size() + triNum * 12);
                    for (size_t t = 0; t + 2 < idxs.size(); t += 3) {
                        const unsigned i0 = idxs[t], i1 = idxs[t + 1], i2 = idxs[t + 2];
                        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;
                        const auto& v0 = verts[i0];
                        const auto& v1 = verts[i1];
                        const auto& v2 = verts[i2];
                        tris.push_back(v0.Position.x); tris.push_back(v0.Position.y); tris.push_back(v0.Position.z);
                        tris.push_back(v1.Position.x); tris.push_back(v1.Position.y); tris.push_back(v1.Position.z);
                        tris.push_back(v2.Position.x); tris.push_back(v2.Position.y); tris.push_back(v2.Position.z);
                        pushTriangleNormals(v0.Position, v1.Position, v2.Position,
                                            v0.Normal, v1.Normal, v2.Normal, norms);
                    }
                } else {
                    const size_t triNum = verts.size() / 3;
                    tris.reserve(tris.size() + triNum * 9);
                    norms.reserve(norms.size() + triNum * 12);
                    for (size_t t = 0; t + 2 < verts.size(); t += 3) {
                        const auto& v0 = verts[t];
                        const auto& v1 = verts[t + 1];
                        const auto& v2 = verts[t + 2];
                        tris.push_back(v0.Position.x); tris.push_back(v0.Position.y); tris.push_back(v0.Position.z);
                        tris.push_back(v1.Position.x); tris.push_back(v1.Position.y); tris.push_back(v1.Position.z);
                        tris.push_back(v2.Position.x); tris.push_back(v2.Position.y); tris.push_back(v2.Position.z);
                        pushTriangleNormals(v0.Position, v1.Position, v2.Position,
                                            v0.Normal, v1.Normal, v2.Normal, norms);
                    }
                }
            }
            CachedBlas cb = (tris.size() >= 9)
                ? buildBlas(tris, norms, model->SourcePath().empty() ? "Model" : model->SourcePath().c_str())
                : CachedBlas{};
            auto [ins, _] = modelBlasCache.emplace(model, cb);
            return ins->second.blas.IsValid() ? ins->second : cubeBlas;
        }

        bool syncNormalsBuffer() {
            if (!normalsDirty && normalsBuf.IsValid()) return true;
            if (allNormals4.empty()) return false;
            if (normalsBuf.IsValid()) {
                rhi->DestroyBuffer(normalsBuf);
                normalsBuf = {};
            }
            RHIBufferDesc bd;
            bd.sizeBytes = allNormals4.size() * sizeof(float);
            bd.structStride = sizeof(float) * 4;
            bd.usageFlags = static_cast<uint32_t>(BufferUsage::Storage);
            bd.initialData = allNormals4.data();
            bd.debugName = "RTGlobalNormals";
            normalsBuf = rhi->CreateBuffer(bd);
            if (!normalsBuf.IsValid()) return false;
            normalsDirty = false;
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
        if (!impl_->ubo.IsValid()) {
            impl_->lastError = "Failed to create RTSceneParamsUBO";
            Shutdown();
            return false;
        }

        std::vector<float> cubePos, cubeNorm;
        makeUnitCubeGeometry(cubePos, cubeNorm);
        impl_->cubeBlas = impl_->buildBlas(cubePos, cubeNorm, "RTUnitCube");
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
        if (impl_->instancesBuf.IsValid())  rhi->DestroyBuffer(impl_->instancesBuf);
        if (impl_->normalsBuf.IsValid())    rhi->DestroyBuffer(impl_->normalsBuf);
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
        impl_->allNormals4.clear();

        impl_->tlas = {};
        impl_->tlasCapacity = 0;
        impl_->outputTex = {};
        impl_->outputW = 0;
        impl_->outputH = 0;
        impl_->instancesBuf = {};
        impl_->instancesBufBytes = 0;
        impl_->normalsBuf = {};
        impl_->normalsDirty = true;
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

        // Check whether the scene has real ModelComponents; if so, render ONLY
        // real ModelComponents (matching the OpenGL renderer 1-to-1 with zero
        // synthetic floor or mystery cubes for empty/HUD entities). Only fall
        // back to cube proxies for bare Transform-only scenes (headless tests).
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
            Material m;
            if (auto* ov = reg.try_get<MaterialOverrides>(e)) {
                auto it = ov->byIndex.find(0);
                if (it != ov->byIndex.end() && it->second) return *it->second;
            }
            if (model && !model->Materials().empty()) {
                for (const auto& mh : model->Materials()) {
                    if (mh) return *mh;
                }
            }
            return m;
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
            const uint32_t id = static_cast<uint32_t>(instances.size());

            RHIRayTracingInstance inst;
            inst.blas = cb.blas;
            inst.instanceID = id;
            inst.instanceMask = 0xFF;
            mat4ToRowMajor3x4(xf.modelMatrix, inst.transform3x4);
            instances.push_back(inst);

            RTInstanceInfoGPU info{};
            info.normalOffset = cb.normalOffset;
            info.metallic = mat.metallic;
            info.roughness = std::clamp(mat.roughness, 0.05f, 1.0f);
            info.flags = 0;
            info.baseColor[0] = mat.baseColor.r;
            info.baseColor[1] = mat.baseColor.g;
            info.baseColor[2] = mat.baseColor.b;
            info.baseColor[3] = 1.0f;
            instanceInfos.push_back(info);
        }

        // Empty scene guard: keep a single invisible degenerate or sky-only dispatch safe
        if (instances.empty()) {
            RHIRayTracingInstance dummy;
            dummy.blas = impl_->cubeBlas.blas;
            dummy.instanceID = 0;
            dummy.instanceMask = 0x00; // masked out so primary rays see pure sky
            instances.push_back(dummy);
            RTInstanceInfoGPU info{};
            info.normalOffset = impl_->cubeBlas.normalOffset;
            info.roughness = 0.5f;
            info.baseColor[0] = info.baseColor[1] = info.baseColor[2] = info.baseColor[3] = 1.0f;
            instanceInfos.push_back(info);
        }

        if (!impl_->syncNormalsBuffer() ||
            !impl_->uploadInstancesBuffer(instanceInfos) ||
            !impl_->ensureTlasCapacity(static_cast<uint32_t>(instances.size())) ||
            !impl_->ensureOutputTexture(width, height)) {
            impl_->lastError = "Failed to allocate RT GPU buffers/TLAS/output texture";
            return false;
        }

        if (!impl_->rhi->BuildTopLevelAS(impl_->tlas, instances)) {
            impl_->lastError = "BuildTopLevelAS failed";
            return false;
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
        params.time = timeSeconds;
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
        params.sunColor[3]      = 1.0f;

        if (!impl_->rhi->UpdateBuffer(impl_->ubo, 0, &params, sizeof(params))) {
            impl_->lastError = "Failed to update RTSceneParamsUBO";
            return false;
        }

        RHIRayQueryDispatchDesc disp;
        disp.computeShader  = impl_->computeShader;
        disp.outputTexture  = impl_->outputTex;
        disp.tlas           = impl_->tlas;
        disp.uniformBuffer  = impl_->ubo;
        disp.storageBuffer0 = impl_->instancesBuf;
        disp.storageBuffer1 = impl_->normalsBuf;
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
