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
        };

        void mat4ToRowMajor3x4(const glm::mat4& m, float out[12]) {
            // GLM is column-major: m[col][row]
            out[0] = m[0][0]; out[1] = m[1][0]; out[2]  = m[2][0]; out[3]  = m[3][0];
            out[4] = m[0][1]; out[5] = m[1][1]; out[6]  = m[2][1]; out[7]  = m[3][1];
            out[8] = m[0][2]; out[9] = m[1][2]; out[10] = m[2][2]; out[11] = m[3][2];
        }

        // Unit cube centered at origin [-0.5, 0.5]^3 (12 triangles = 36 float3 vertices)
        std::vector<float> makeUnitCubeVertices() {
            const float v[8][3] = {
                {-0.5f,-0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f},
                {-0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}
            };
            const int idx[36] = {
                0,1,2, 0,2,3,  4,6,5, 4,7,6,
                0,4,5, 0,5,1,  3,2,6, 3,6,7,
                0,3,7, 0,7,4,  1,5,6, 1,6,2
            };
            std::vector<float> out;
            out.reserve(36 * 3);
            for (int i : idx) {
                out.push_back(v[i][0]);
                out.push_back(v[i][1]);
                out.push_back(v[i][2]);
            }
            return out;
        }

        // Large studio ground plane at y = 0 ([-100, 100]^2)
        std::vector<float> makeGroundPlaneVertices() {
            return {
                -100.f, 0.f, -100.f,   100.f, 0.f, -100.f,   100.f, 0.f,  100.f,
                -100.f, 0.f, -100.f,   100.f, 0.f,  100.f,  -100.f, 0.f,  100.f
            };
        }

    } // namespace

    struct VulkanRayTracingRenderer::Impl {
        struct CachedBlas {
            RHIBufferHandle      vb{};
            RHIAccelStructHandle blas{};
        };

        IRHIBackend*     rhi = nullptr;
        bool             initialized = false;
        RHIShaderHandle  computeShader{};
        RHIBufferHandle  ubo{};
        RHITextureHandle outputTex{};
        uint32_t         outputW = 0;
        uint32_t         outputH = 0;

        CachedBlas       groundBlas{};
        CachedBlas       cubeBlas{};
        std::unordered_map<const Model*, CachedBlas> modelBlasCache;

        RHIAccelStructHandle tlas{};
        uint32_t             tlasCapacity = 0;

        uint32_t         lastInstanceCount = 0;
        float            lastGpuMs = 0.0f;
        std::string      lastError;

        CachedBlas buildBlasFromPositions(const std::vector<float>& positions, const char* name) {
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
            return cb;
        }

        RHIAccelStructHandle getOrCreateModelBlas(const Model* model) {
            if (!model) return cubeBlas.blas;
            auto it = modelBlasCache.find(model);
            if (it != modelBlasCache.end()) {
                return it->second.blas.IsValid() ? it->second.blas : cubeBlas.blas;
            }
            // Flatten model meshes into a single float3 triangle soup for BLAS
            std::vector<float> tris;
            for (const auto& mesh : model->Meshes()) {
                const auto& verts = mesh.Vertices();
                const auto& idxs = mesh.Indices();
                if (!idxs.empty()) {
                    tris.reserve(tris.size() + idxs.size() * 3);
                    for (unsigned int idx : idxs) {
                        if (idx < verts.size()) {
                            const auto& p = verts[idx].Position;
                            tris.push_back(p.x);
                            tris.push_back(p.y);
                            tris.push_back(p.z);
                        }
                    }
                } else {
                    tris.reserve(tris.size() + verts.size() * 3);
                    for (const auto& v : verts) {
                        tris.push_back(v.Position.x);
                        tris.push_back(v.Position.y);
                        tris.push_back(v.Position.z);
                    }
                }
            }
            CachedBlas cb = (tris.size() >= 9)
                ? buildBlasFromPositions(tris, model->SourcePath().empty() ? "Model" : model->SourcePath().c_str())
                : CachedBlas{};
            modelBlasCache[model] = cb;
            return cb.blas.IsValid() ? cb.blas : cubeBlas.blas;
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

        impl_->groundBlas = impl_->buildBlasFromPositions(makeGroundPlaneVertices(), "RTGroundPlane");
        impl_->cubeBlas   = impl_->buildBlasFromPositions(makeUnitCubeVertices(),    "RTUnitCube");
        if (!impl_->groundBlas.blas.IsValid() || !impl_->cubeBlas.blas.IsValid()) {
            impl_->lastError = "Failed to build base primitive BLASes";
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
        if (impl_->ubo.IsValid())           rhi->DestroyBuffer(impl_->ubo);
        if (impl_->computeShader.IsValid()) rhi->DestroyShader(impl_->computeShader);

        auto destroyBlas = [&](Impl::CachedBlas& cb) {
            if (cb.blas.IsValid()) rhi->DestroyAccelerationStructure(cb.blas);
            if (cb.vb.IsValid())   rhi->DestroyBuffer(cb.vb);
            cb = {};
        };
        destroyBlas(impl_->groundBlas);
        destroyBlas(impl_->cubeBlas);
        for (auto& [ptr, cb] : impl_->modelBlasCache) destroyBlas(cb);
        impl_->modelBlasCache.clear();

        impl_->tlas = {};
        impl_->tlasCapacity = 0;
        impl_->outputTex = {};
        impl_->outputW = 0;
        impl_->outputH = 0;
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

        // Collect TLAS instances: instance 0 = studio floor plane, 1..N = ECS entities
        std::vector<RHIRayTracingInstance> instances;
        {
            RHIRayTracingInstance floorInst;
            floorInst.blas = impl_->groundBlas.blas;
            floorInst.instanceID = 0;
            floorInst.instanceMask = 0xFF;
            mat4ToRowMajor3x4(glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.01f, 0.0f)),
                              floorInst.transform3x4);
            instances.push_back(floorInst);
        }

        uint32_t nextInstanceId = 1;
        auto& reg = scene.registry;
        for (auto e : reg.view<Transform>()) {
            // Skip camera-only or light-only helper entities without geometry
            const bool hasModel = reg.all_of<ModelComponent>(e) &&
                                  reg.get<ModelComponent>(e).model != nullptr;
            if (!hasModel && (reg.all_of<CameraComponent>(e) || reg.all_of<LightComponent>(e))) {
                continue;
            }
            const auto& xf = reg.get<Transform>(e);
            RHIRayTracingInstance inst;
            inst.blas = hasModel
                ? impl_->getOrCreateModelBlas(reg.get<ModelComponent>(e).model.get())
                : impl_->cubeBlas.blas;
            inst.instanceID = nextInstanceId++;
            inst.instanceMask = 0xFF;
            mat4ToRowMajor3x4(xf.modelMatrix, inst.transform3x4);
            instances.push_back(inst);
        }

        if (!impl_->ensureTlasCapacity(static_cast<uint32_t>(instances.size())) ||
            !impl_->ensureOutputTexture(width, height)) {
            impl_->lastError = "Failed to allocate RT TLAS or output texture";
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

        // Scene::LightDir() points from the sun downward by default; normalize toward sun
        glm::vec3 sun = -scene.LightDir();
        if (glm::length(sun) < 1e-4f) sun = glm::vec3(0.45f, 0.85f, 0.35f);
        sun = glm::normalize(sun);
        if (sun.y < 0.05f) sun = -sun;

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

        if (!impl_->rhi->UpdateBuffer(impl_->ubo, 0, &params, sizeof(params))) {
            impl_->lastError = "Failed to update RTSceneParamsUBO";
            return false;
        }

        RHIRayQueryDispatchDesc disp;
        disp.computeShader = impl_->computeShader;
        disp.outputTexture = impl_->outputTex;
        disp.tlas = impl_->tlas;
        disp.uniformBuffer = impl_->ubo;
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
