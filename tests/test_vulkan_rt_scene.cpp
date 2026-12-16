#include <gtest/gtest.h>
#include <Engine.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

using namespace MyCoreEngine;

TEST(VulkanRTScene, RendersEcsSceneWithDynamicCameraAndCleansUpResources) {
    RegisterBuiltinRHIBackends();
    if (!ShaderCompiler::IsAvailable()) {
        GTEST_SKIP() << "Slang compiler not enabled";
    }
    const auto backends = RegisteredRHIBackends();
    if (std::find(backends.begin(), backends.end(), "Vulkan") == backends.end()) {
        GTEST_SKIP() << "Vulkan RHI backend not compiled";
    }

    auto vk = CreateRHIBackend("Vulkan");
    ASSERT_NE(vk, nullptr);
    if (!vk->Initialize() || !vk->Capabilities().supportsRayQuery) {
        vk->Shutdown();
        GTEST_SKIP() << "No Vulkan 1.3 RayQuery GPU available";
    }

    const std::filesystem::path shaderPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_scene_v2.slang";
    const std::filesystem::path denoisePath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_temporal_denoise.slang";
    ASSERT_TRUE(std::filesystem::exists(shaderPath));
    ASSERT_TRUE(std::filesystem::exists(denoisePath));

    VulkanRayTracingRenderer rt;
    ASSERT_TRUE(rt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) << rt.LastError();
    EXPECT_GE(rt.BindlessTextureCount(), 3u); // 3 default bindless 1x1 fallbacks (white, flat normal, black)

    // Author a small ECS scene with an explicit ground slab + 3 cubes (no fake hardcoded floor!)
    Scene scene;
    const std::filesystem::path hdriFile =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Env" / "kloofendal_puresky_2k.hdr";
    if (std::filesystem::exists(hdriFile)) {
        scene.Environment().source = EnvironmentSettings::Source::HDRi;
        scene.Environment().hdriPath = hdriFile.string();
    }
    auto& reg = scene.registry;
    auto addCube = [&](const char* name, glm::vec3 pos, glm::vec3 scale) {
        const entt::entity e = reg.create();
        reg.emplace<Name>(e, name);
        Transform xf;
        xf.position = pos;
        xf.scale = scale;
        reg.emplace<Transform>(e, xf);
    };
    addCube("Ground",  {  0.0f, -0.5f,  0.0f }, { 40.0f, 1.0f, 40.0f });
    addCube("PillarA", { -1.5f,  1.0f,  0.0f }, {  1.0f, 2.0f,  1.0f });
    addCube("PillarB", {  1.5f,  1.5f,  1.0f }, {  1.2f, 3.0f,  1.2f });
    addCube("ArchTop", {  0.0f,  2.6f,  0.5f }, {  4.0f, 0.5f,  1.2f });

    // Frame 1: front-angle view
    RTCameraParams camA;
    camA.position = { 0.0f, 3.0f, -6.5f };
    camA.forward  = glm::normalize(glm::vec3(0.0f, -0.25f, 1.0f));
    camA.right    = glm::normalize(glm::cross(camA.forward, glm::vec3(0.f, 1.f, 0.f)));
    camA.up       = glm::cross(camA.right, camA.forward);
    camA.fovDeg   = 60.0f;
    camA.enableReflections = true;

    constexpr uint32_t kW = 128;
    constexpr uint32_t kH = 96;
    std::vector<uint8_t> frameA;
    ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 0.0f, frameA)) << rt.LastError();
    ASSERT_EQ(frameA.size(), static_cast<size_t>(kW) * kH * 4u);
    EXPECT_EQ(rt.LastInstanceCount(), 4u); // floor + 3 ECS cubes

    // Frame 2: orbit camera to the opposite side; pixel buffer must change visibly
    RTCameraParams camB = camA;
    camB.position = { 6.0f, 4.0f, 5.0f };
    camB.forward  = glm::normalize(glm::vec3(-6.0f, -3.0f, -5.0f));
    camB.right    = glm::normalize(glm::cross(camB.forward, glm::vec3(0.f, 1.f, 0.f)));
    camB.up       = glm::cross(camB.right, camB.forward);

    std::vector<uint8_t> frameB;
    ASSERT_TRUE(rt.RenderScene(scene, camB, kW, kH, 1.0f, frameB)) << rt.LastError();
    ASSERT_EQ(frameB.size(), frameA.size());

    uint32_t diffPixels = 0;
    for (size_t i = 0; i < frameA.size(); i += 4) {
        EXPECT_EQ(frameA[i + 3], 255);
        const int dr = std::abs(int(frameA[i]) - int(frameB[i]));
        const int dg = std::abs(int(frameA[i + 1]) - int(frameB[i + 1]));
        const int db = std::abs(int(frameA[i + 2]) - int(frameB[i + 2]));
        if (dr + dg + db > 12) ++diffPixels;
    }

    std::cout << "[VulkanRTScene] GPU=" << vk->Capabilities().deviceName
              << " 128x96 instances=" << rt.LastInstanceCount()
              << " time=" << rt.LastGpuMs() << "ms"
              << " orbitDiffPixels=" << diffPixels << "\n";
    EXPECT_GT(diffPixels, 500u);

    // Frame 3: drop a bright red Point Light in front of the arch -> must visibly light the scene!
    {
        const entt::entity lt = reg.create();
        reg.emplace<Name>(lt, "RedPointLight");
        Transform xf;
        xf.position = { 0.0f, 1.2f, -1.8f };
        reg.emplace<Transform>(lt, xf);
        LightComponent lc;
        lc.type = LightType::Point;
        lc.color = { 1.0f, 0.1f, 0.05f };
        lc.intensity = 25.0f;
        lc.range = 12.0f;
        lc.enabled = true;
        reg.emplace<LightComponent>(lt, lc);

        // Reset temporal history so the newly added light shows full radiance immediately
        rt.ResetTemporalHistory();
        std::vector<uint8_t> frameLit;
        ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 2.0f, frameLit)) << rt.LastError();
        // Run 3 more temporal accumulation frames on the same camera to exercise ping-pong denoising
        for (int f = 0; f < 3; ++f) {
            ASSERT_TRUE(rt.RenderSceneToGpu(scene, camA, kW, kH, 2.016f + f * 0.016f)) << rt.LastError();
        }
        uint32_t redBoostPixels = 0;
        for (size_t i = 0; i < frameA.size(); i += 4) {
            if (int(frameLit[i]) - int(frameA[i]) > 15) ++redBoostPixels;
        }
        std::cout << "[VulkanRTScene] PointLight redBoostPixels=" << redBoostPixels
                  << " HDRI=" << (rt.HasHdrEnvironment() ? "YES" : "NO")
                  << " denoisedGpuMs=" << rt.LastGpuMs() << "ms\n";
        EXPECT_GT(redBoostPixels, 200u);
        if (std::filesystem::exists(hdriFile)) {
            EXPECT_TRUE(rt.HasHdrEnvironment());
        }
    }

    // Frame 3b: verify Inspector MaterialOverrides (Base Color, Emissive, Toon, Blend, NoShadow)
    {
        std::vector<uint8_t> beforeMat;
        ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 2.5f, beforeMat)) << rt.LastError();

        // Override the ArchTop entity with vivid green emissive + Toon shading + NoShadow
        for (auto e : reg.view<Name>()) {
            if (reg.get<Name>(e).value == "ArchTop") {
                auto mat = std::make_shared<Material>();
                mat->baseColor = { 0.1f, 1.0f, 0.1f };
                mat->emissive  = { 0.0f, 1.8f, 0.0f };
                mat->shadingModel = ShadingModel::Toon;
                mat->toonBands = 3;
                mat->toonRimStrength = 0.6f;
                MaterialOverrides ov;
                ov.byIndex[0] = mat;
                reg.emplace_or_replace<MaterialOverrides>(e, ov);
                reg.emplace_or_replace<NoShadow>(e);
            } else if (reg.get<Name>(e).value == "PillarA") {
                auto glass = std::make_shared<Material>();
                glass->baseColor = { 0.4f, 0.7f, 1.0f };
                glass->alphaMode = AlphaMode::Blend;
                glass->opacity   = 0.35f;
                MaterialOverrides ov;
                ov.byIndex[0] = glass;
                reg.emplace_or_replace<MaterialOverrides>(e, ov);
            }
        }

        std::vector<uint8_t> afterMat;
        ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 2.6f, afterMat)) << rt.LastError();
        uint32_t greenBoostPixels = 0;
        for (size_t i = 0; i < beforeMat.size(); i += 4) {
            if (int(afterMat[i + 1]) - int(beforeMat[i + 1]) > 20) ++greenBoostPixels;
        }
        std::cout << "[VulkanRTScene] MaterialOverride(Toon+Emissive+Blend+NoShadow) greenBoostPixels="
                  << greenBoostPixels << "\n";
        EXPECT_GT(greenBoostPixels, 100u);
    }

    // Frame 4: Bindless texture loading + Skinned Mesh BLAS Refit + Dual Viewport (Scene + Game) test
    {
        // 4a. Verify native bindless texture registration on a real disk texture
        const std::filesystem::path texPath =
            std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Model" / "diffuse.jpg";
        const uint32_t beforeBindlessCount = rt.BindlessTextureCount();
        if (std::filesystem::exists(texPath)) {
            for (auto e : reg.view<Name>()) {
                if (reg.get<Name>(e).value == "PillarB") {
                    auto mat = std::make_shared<Material>();
                    mat->baseColor = { 1.0f, 1.0f, 1.0f };
                    mat->albedoPath = texPath.string();
                    MaterialOverrides ov;
                    ov.byIndex[0] = mat;
                    reg.emplace_or_replace<MaterialOverrides>(e, ov);
                }
            }
            std::vector<uint8_t> frameTex;
            ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 2.7f, frameTex)) << rt.LastError();
            EXPECT_GT(rt.BindlessTextureCount(), beforeBindlessCount);
        }

        // 4b. Verify Skinned Mesh BLAS Refit (allowUpdate + PerformUpdate):
        //     Create a 2-bone skinned quad Model headless, render at rest pose, then move bone 1 ->
        //     assert SkinnedEntityCount() == 1 and pixels visibly change!
        ModelCPUData skinCpu;
        skinCpu.valid = true;
        skinCpu.sourcePath = "synthetic_skinned_quad";
        Skeleton::Joint j0{}; j0.name = "Root"; j0.parent = -1;
        Skeleton::Joint j1{}; j1.name = "Tip";  j1.parent = 0;
        skinCpu.skeleton.joints.push_back(j0);
        skinCpu.skeleton.joints.push_back(j1);
        ModelCPUData::MaterialData smat;
        smat.base.baseColor = { 1.0f, 0.2f, 0.9f };
        smat.base.emissive  = { 0.8f, 0.1f, 0.6f };
        skinCpu.materials.push_back(smat);

        ModelCPUData::MeshData smesh;
        smesh.materialIndex = 0;
        const glm::vec3 pos[4] = {
            { -1.2f, 0.2f, -1.5f },
            {  1.2f, 0.2f, -1.5f },
            {  1.2f, 2.4f, -1.5f },
            { -1.2f, 2.4f, -1.5f },
        };
        const glm::vec2 uvs[4] = { {0,0}, {1,0}, {1,1}, {0,1} };
        for (int i = 0; i < 4; ++i) {
            Vertex v{};
            v.Position  = pos[i];
            v.Normal    = { 0.f, 0.f, -1.f };
            v.TexCoords = uvs[i];
            smesh.vertices.push_back(v);
            smesh.skin.joints.emplace_back(i >= 2 ? 1 : 0, 0, 0, 0);
            smesh.skin.weights.emplace_back(1.0f, 0.0f, 0.0f, 0.0f);
        }
        smesh.indices = { 0, 1, 2, 0, 2, 3 };
        skinCpu.meshes.push_back(std::move(smesh));
        auto skinnedModel = std::make_shared<Model>(std::move(skinCpu));
        ASSERT_EQ(skinnedModel->Meshes().size(), 1u);
        ASSERT_TRUE(skinnedModel->Meshes()[0].HasSkinData());

        const entt::entity skEnt = reg.create();
        reg.emplace<Name>(skEnt, "SkinnedBanner");
        reg.emplace<Transform>(skEnt, Transform{});
        reg.emplace<ModelComponent>(skEnt, ModelComponent{ skinnedModel });
        SkinnedPose pose;
        pose.valid = true;
        pose.palette = { glm::mat4(1.0f), glm::mat4(1.0f) };
        reg.emplace<SkinnedPose>(skEnt, pose);

        // Render Frame 1 at identity pose
        std::vector<uint8_t> frameSkinA;
        ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 2.8f, frameSkinA)) << rt.LastError();
        EXPECT_EQ(rt.SkinnedEntityCount(), 1u);

        // Move bone 1 by (+2.5, +1.0, 0.0) and trigger BLAS PerformUpdate refit
        reg.get<SkinnedPose>(skEnt).palette[1] =
            glm::translate(glm::mat4(1.0f), glm::vec3(2.5f, 1.0f, 0.0f));
        std::vector<uint8_t> frameSkinB;
        ASSERT_TRUE(rt.RenderScene(scene, camA, kW, kH, 2.9f, frameSkinB)) << rt.LastError();
        EXPECT_EQ(rt.SkinnedEntityCount(), 1u);

        uint32_t skinDiffPixels = 0;
        for (size_t i = 0; i < frameSkinA.size(); i += 4) {
            const int d = std::abs(int(frameSkinA[i]) - int(frameSkinB[i])) +
                          std::abs(int(frameSkinA[i + 1]) - int(frameSkinB[i + 1])) +
                          std::abs(int(frameSkinA[i + 2]) - int(frameSkinB[i + 2]));
            if (d > 20) ++skinDiffPixels;
        }
        std::cout << "[VulkanRTScene] BindlessTex=" << rt.BindlessTextureCount()
                  << " SkinnedBLASRefit diffPixels=" << skinDiffPixels << "\n";
        EXPECT_GT(skinDiffPixels, 150u);

        // 4c. Verify Dual Viewport (Scene + Game sharing the same Vulkan RHI device)
        VulkanRayTracingRenderer gameRt;
        ASSERT_TRUE(gameRt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) << gameRt.LastError();
        for (int f = 0; f < 4; ++f) {
            ASSERT_TRUE(rt.RenderSceneToGpu(scene, camA, 128, 96, 3.0f + f * 0.016f)) << rt.LastError();
            ASSERT_TRUE(gameRt.RenderSceneToGpu(scene, camB, 160, 96, 3.0f + f * 0.016f)) << gameRt.LastError();
            ASSERT_FALSE(vk->IsDeviceLost());
            vk->EndFrame();
        }
        gameRt.Shutdown();
        reg.destroy(skEnt);
    }

    // Frame 5: 60-frame + multi-resize soak test (verifies NVRHI GC & zero device-lost/leaks)
    {
        // One render after deleting skEnt so skinnedCache prunes its BLAS before snapshotting baseline
        ASSERT_TRUE(rt.RenderSceneToGpu(scene, camA, 128, 96, 3.1f)) << rt.LastError();
        EXPECT_EQ(rt.SkinnedEntityCount(), 0u);
        const std::size_t baselineResources = vk->LiveResourceCount();
        const uint32_t sizes[3][2] = { { 128u, 96u }, { 256u, 144u }, { 192u, 108u } };
        for (int s = 0; s < 3; ++s) {
            const uint32_t rw = sizes[s][0];
            const uint32_t rh = sizes[s][1];
            for (int f = 0; f < 20; ++f) {
                ASSERT_TRUE(rt.RenderSceneToGpu(scene, camA, rw, rh, 3.2f + (s * 20 + f) * 0.016f))
                    << rt.LastError();
                ASSERT_FALSE(vk->IsDeviceLost());
                vk->EndFrame();
            }
#ifdef _WIN32
            uint64_t handle = 0;
            uint64_t allocBytes = 0;
            uint32_t outW = 0, outH = 0;
            if (rt.GetOutputSharedHandle(handle, allocBytes, outW, outH)) {
                EXPECT_NE(handle, 0u);
                EXPECT_GT(allocBytes, 0u);
                EXPECT_EQ(outW, rw);
                EXPECT_EQ(outH, rh);
                ::CloseHandle(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(handle)));
            }
#endif
        }
        EXPECT_EQ(vk->LiveResourceCount(), baselineResources);
        std::cout << "[VulkanRTScene] 60-frame + 3-resize soak PASSED (deviceLost=NO, liveResources="
                  << vk->LiveResourceCount() << ")\n";
    }

    rt.Shutdown();
    vk->EndFrame();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}
