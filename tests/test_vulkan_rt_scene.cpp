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

TEST(VulkanRTScene, UnifiedPostFXStackVolumetricFogAgXAndSerialization) {
    // 1. Verify SceneSerializer round-trip of Stage 3 PostFX (fog, toneMapper, exposure)
    {
        Scene src;
        auto& p = src.PostFX();
        p.fog.enabled       = true;
        p.fog.density       = 0.015f;
        p.fog.heightFalloff = 0.12f;
        p.fog.maxOpacity    = 0.85f;
        p.fog.scattering    = 0.75f;
        p.fog.color         = { 0.30f, 0.45f, 0.65f };
        p.toneMapper        = Scene::PostFXSettings::ToneMapper::AgX;
        p.exposure          = 1.65f;
        p.bloom.enabled     = true;
        p.bloom.threshold   = 0.7f;
        p.bloom.intensity   = 1.1f;

        const auto tmpScene = std::filesystem::temp_directory_path() / "cse_stage3_postfx_scene.json";
        AssetManager assets;
        SceneSerializer saver(src, assets);
        ASSERT_TRUE(saver.Save(tmpScene.string()));

        Scene dst;
        SceneSerializer loader(dst, assets);
        ASSERT_TRUE(loader.Load(tmpScene.string()));
        std::error_code ec;
        std::filesystem::remove(tmpScene, ec);

        const auto& lp = dst.PostFX();
        EXPECT_TRUE(lp.fog.enabled);
        EXPECT_NEAR(lp.fog.density, 0.015f, 1e-5f);
        EXPECT_NEAR(lp.fog.heightFalloff, 0.12f, 1e-5f);
        EXPECT_NEAR(lp.fog.maxOpacity, 0.85f, 1e-5f);
        EXPECT_NEAR(lp.fog.scattering, 0.75f, 1e-5f);
        EXPECT_NEAR(lp.fog.color.z, 0.65f, 1e-4f);
        EXPECT_EQ(lp.toneMapper, Scene::PostFXSettings::ToneMapper::AgX);
        EXPECT_NEAR(lp.exposure, 1.65f, 1e-4f);
    }

    // 2. Live GPU test: Bloom + AgX + Volumetric Fog + Vignette + Spot/Point lights
    RegisterBuiltinRHIBackends();
    if (!ShaderCompiler::IsAvailable()) GTEST_SKIP() << "Slang compiler not enabled";
    auto vk = CreateRHIBackend("Vulkan");
    if (!vk || !vk->Initialize() || !vk->Capabilities().supportsRayQuery) {
        if (vk) vk->Shutdown();
        GTEST_SKIP() << "No Vulkan 1.3 RayQuery GPU available";
    }

    const std::filesystem::path shaderPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_scene_v2.slang";
    const std::filesystem::path denoisePath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_temporal_denoise.slang";

    VulkanRayTracingRenderer rt;
    ASSERT_TRUE(rt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) << rt.LastError();

    Scene scene;
    auto& reg = scene.registry;
    auto addCube = [&](const char* name, glm::vec3 pos, glm::vec3 scale) {
        const entt::entity e = reg.create();
        reg.emplace<Name>(e, name);
        Transform xf;
        xf.position = pos;
        xf.scale    = scale;
        reg.emplace<Transform>(e, xf);
        return e;
    };
    addCube("Ground", { 0.f, -0.5f, 0.f }, { 40.f, 1.f, 40.f });
    const entt::entity glowBox = addCube("EmissiveBeacon", { 0.f, 1.2f, 0.f }, { 1.4f, 1.4f, 1.4f });
    {
        auto mat = std::make_shared<Material>();
        mat->baseColor = { 1.0f, 0.4f, 0.1f };
        mat->emissive  = { 4.0f, 1.5f, 0.3f };
        MaterialOverrides mo;
        mo.byIndex[0] = mat;
        reg.emplace<MaterialOverrides>(glowBox, std::move(mo));
    }

    // Add both a Point light and a Spot light
    {
        const entt::entity pl = reg.create();
        Transform xf; xf.position = { -2.2f, 2.0f, -1.5f };
        reg.emplace<Transform>(pl, xf);
        LightComponent lc; lc.type = LightType::Point; lc.color = { 0.2f, 0.6f, 1.0f }; lc.intensity = 22.f; lc.range = 14.f;
        reg.emplace<LightComponent>(pl, lc);

        const entt::entity sl = reg.create();
        Transform sxf; sxf.position = { 2.5f, 3.0f, -2.0f }; sxf.rotation = { -35.f, 35.f, 0.f };
        reg.emplace<Transform>(sl, sxf);
        LightComponent sc; sc.type = LightType::Spot; sc.color = { 1.0f, 0.85f, 0.4f }; sc.intensity = 30.f; sc.range = 18.f;
        reg.emplace<LightComponent>(sl, sc);
    }

    RTCameraParams cam;
    cam.position = { 0.f, 2.2f, -5.5f };
    cam.forward  = glm::normalize(glm::vec3(0.f, -0.2f, 1.f));
    cam.right    = glm::normalize(glm::cross(cam.forward, glm::vec3(0.f, 1.f, 0.f)));
    cam.up       = glm::cross(cam.right, cam.forward);

    constexpr uint32_t kW = 128, kH = 96;

    // Baseline: ACES, fog off, bloom off, vignette off
    scene.PostFX().fog.enabled        = false;
    scene.PostFX().bloom.enabled      = false;
    scene.PostFX().vignette.enabled   = false;
    scene.PostFX().colorGrade.enabled = false;
    scene.PostFX().toneMapper         = Scene::PostFXSettings::ToneMapper::ACES;
    std::vector<uint8_t> baseFrame;
    ASSERT_TRUE(rt.RenderScene(scene, cam, kW, kH, 0.0f, baseFrame)) << rt.LastError();
    EXPECT_EQ(rt.LastActiveLightCount(), 3u); // Sun + Point + Spot

    // Post-FX ON: AgX + Bloom + Volumetric Fog + Vignette + ColorGrade
    scene.PostFX().fog.enabled        = true;
    scene.PostFX().fog.density        = 0.04f;
    scene.PostFX().fog.maxOpacity     = 0.80f;
    scene.PostFX().fog.scattering     = 1.0f;
    scene.PostFX().bloom.enabled      = true;
    scene.PostFX().bloom.threshold    = 0.6f;
    scene.PostFX().bloom.intensity    = 1.4f;
    scene.PostFX().vignette.enabled   = true;
    scene.PostFX().vignette.intensity = 0.7f;
    scene.PostFX().colorGrade.enabled = true;
    scene.PostFX().colorGrade.contrast = 1.25f;
    scene.PostFX().toneMapper         = Scene::PostFXSettings::ToneMapper::AgX;

    rt.ResetTemporalHistory();
    std::vector<uint8_t> postFrame;
    ASSERT_TRUE(rt.RenderScene(scene, cam, kW, kH, 0.1f, postFrame)) << rt.LastError();

    uint32_t postDiff = 0;
    for (size_t i = 0; i < baseFrame.size(); i += 4) {
        const int d = std::abs(int(postFrame[i])     - int(baseFrame[i])) +
                      std::abs(int(postFrame[i + 1]) - int(baseFrame[i + 1])) +
                      std::abs(int(postFrame[i + 2]) - int(baseFrame[i + 2]));
        if (d > 10) ++postDiff;
    }
    std::cout << "[VulkanRTScene] Unified PostFX + VolumetricFog + AgX diffPixels=" << postDiff
              << " activeLights=" << rt.LastActiveLightCount() << "\n";
    EXPECT_GT(postDiff, 1500u);

    rt.Shutdown();
    vk->EndFrame();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}

TEST(VulkanRTScene, LoadsAndRendersVulkanShowcaseDemoScene) {
    RegisterBuiltinRHIBackends();
    if (!ShaderCompiler::IsAvailable()) GTEST_SKIP() << "Slang compiler not enabled";
    auto vk = CreateRHIBackend("Vulkan");
    if (!vk || !vk->Initialize() || !vk->Capabilities().supportsRayQuery) {
        if (vk) vk->Shutdown();
        GTEST_SKIP() << "No Vulkan 1.3 RayQuery GPU available";
    }

    const std::filesystem::path oldCwd = std::filesystem::current_path();
    const std::filesystem::path editorSrcDir = std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src";
    std::filesystem::current_path(editorSrcDir);
    struct RestoreCwd {
        std::filesystem::path prev;
        ~RestoreCwd() { std::error_code ec; std::filesystem::current_path(prev, ec); }
    } guard{ oldCwd };

    Scene scene;
    AssetManager assets;
    SceneSerializer ser(scene, assets);
    ASSERT_TRUE(ser.Load("Exported/vulkan_showcase.json"));
    scene.UpdateTransforms();

    VulkanRayTracingRenderer rt;
    ASSERT_TRUE(rt.Initialize(vk.get(),
                              "Exported/Shaders/rt_scene_v2.slang",
                              "Exported/Shaders/rt_temporal_denoise.slang")) << rt.LastError();

    RTCameraParams cam;
    cam.position = { 0.0f, 3.1f, 9.6f };
    cam.forward  = glm::normalize(glm::vec3(0.0f, -0.165f, -0.986f));
    cam.right    = glm::normalize(glm::cross(cam.forward, glm::vec3(0.f, 1.f, 0.f)));
    cam.up       = glm::cross(cam.right, cam.forward);
    cam.fovDeg   = 50.0f;

    std::vector<uint8_t> rgba;
    ASSERT_TRUE(rt.RenderScene(scene, cam, 320, 180, 0.0f, rgba)) << rt.LastError();
    EXPECT_GE(rt.LastInstanceCount(), 14u);
    EXPECT_EQ(rt.LastActiveLightCount(), 6u); // 3 Point + 2 Spot + Sun
    EXPECT_TRUE(rt.HasHdrEnvironment());

    uint32_t nonBlack = 0;
    uint32_t warmPx = 0, coolPx = 0;
    for (size_t i = 0; i < rgba.size(); i += 4) {
        const int r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
        if (r + g + b > 30) ++nonBlack;
        if (r > b + 35 && r > 110) ++warmPx;
        if (b > r + 35 && b > 110) ++coolPx;
    }
    std::cout << "[VulkanShowcase] 320x180 inst=" << rt.LastInstanceCount()
              << " lights=" << rt.LastActiveLightCount()
              << " bindless=" << rt.BindlessTextureCount()
              << " gpuMs=" << rt.LastGpuMs()
              << " warmPx=" << warmPx << " coolPx=" << coolPx << "\n";
    EXPECT_GT(nonBlack, 30000u);
    EXPECT_GT(warmPx, 200u);
    EXPECT_GT(coolPx, 200u);

    rt.Shutdown();
    vk->EndFrame();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}

TEST(VulkanRTScene, RendersOrthographicSkinnedFightersInTrainingRoom) {
    RegisterBuiltinRHIBackends();
    if (!ShaderCompiler::IsAvailable()) GTEST_SKIP() << "Slang compiler not enabled";
    auto vk = CreateRHIBackend("Vulkan");
    if (!vk || !vk->Initialize() || !vk->Capabilities().supportsRayQuery) {
        if (vk) vk->Shutdown();
        GTEST_SKIP() << "No Vulkan 1.3 RayQuery GPU available";
    }

    const std::filesystem::path fighterModelPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Games" / "UntitledFighter" / "Assets" /
        "Characters" / "fighter_a" / "model" / "fighter_a.gltf";
    const std::filesystem::path stageModelPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Games" / "UntitledFighter" / "Assets" /
        "UntitledFighter" / "Stage" / "training_room.gltf";
    ASSERT_TRUE(std::filesystem::exists(fighterModelPath)) << fighterModelPath.string();
    ASSERT_TRUE(std::filesystem::exists(stageModelPath)) << stageModelPath.string();

    const std::filesystem::path shaderPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_scene_v2.slang";
    const std::filesystem::path denoisePath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_temporal_denoise.slang";

    Scene scene;
    AssetManager assets;
    auto fighterModel = assets.GetModel(fighterModelPath.string());
    auto stageModel   = assets.GetModel(stageModelPath.string());
    ASSERT_NE(fighterModel, nullptr);
    ASSERT_NE(stageModel, nullptr);
    ASSERT_TRUE(fighterModel->IsSkinned());
    ASSERT_FALSE(fighterModel->GetClips().Empty());

    // Training room backdrop
    {
        Entity st = scene.createEntity();
        st.addComponent<Name>(Name{ "Training Room" });
        st.addComponent<Transform>(Transform{});
        st.addComponent<ModelComponent>(ModelComponent{ stageModel });
        scene.registry.emplace<NoShadow>((entt::entity)st);
    }

    // P1 (warm orange PBR, stand_lp active frame 3) + P2 (cool blue PBR, idle)
    const glm::vec3 tints[2] = { { 0.95f, 0.55f, 0.35f }, { 0.35f, 0.65f, 0.98f } };
    const float posX[2]      = { -30.0f, 30.0f };
    const float yaw[2]       = { 90.0f, -90.0f };
    const char* clips[2]     = { "stand_lp", "idle" };
    const uint32_t frames[2] = { 3u, 0u };

    for (int slot = 0; slot < 2; ++slot) {
        Entity f = scene.createEntity();
        f.addComponent<Name>(Name{ slot == 0 ? "Fighter P1" : "Fighter P2" });
        Transform tf{};
        tf.position = { posX[slot], 0.0f, slot * 0.5f };
        tf.rotation = { 0.0f, yaw[slot], 0.0f };
        f.addComponent<Transform>(tf);
        f.addComponent<ModelComponent>(ModelComponent{ fighterModel });

        auto mat = std::make_shared<Material>();
        mat->shadingModel = ShadingModel::PBR;
        mat->baseColor    = tints[slot];
        mat->metallic     = 0.25f;
        mat->roughness    = 0.38f;
        MaterialOverrides ov;
        for (const Mesh& mesh : fighterModel->Meshes()) ov.byIndex[mesh.MaterialIndex()] = mat;
        scene.registry.emplace<MaterialOverrides>((entt::entity)f, std::move(ov));

        auto& pose = scene.registry.emplace<SkinnedPose>((entt::entity)f);
        const Clip* c = fighterModel->GetClips().Find(clips[slot]);
        ASSERT_NE(c, nullptr);
        pose.palette.resize(fighterModel->GetSkeleton().joints.size());
        SamplePalette(fighterModel->GetSkeleton(), *c, frames[slot], pose.palette.data());
        pose.valid = true;
    }
    // Match fight_look.json front-top sun direction so fighters facing the
    // +Z orthographic camera are directly key-lit rather than back-lit.
    scene.LightDir()       = glm::normalize(glm::vec3(-0.35f, -1.0f, -0.45f));
    scene.LightColor()     = glm::vec3(1.0f, 0.98f, 0.95f);
    scene.LightIntensity() = 3.2f;
    scene.UpdateTransforms();

    VulkanRayTracingRenderer rt;
    ASSERT_TRUE(rt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) << rt.LastError();

    // Orthographic 2.5D fight camera (matching FightLook's pixel-unit stage)
    RTCameraParams cam;
    cam.position        = { 0.0f, 36.0f, 400.0f };
    cam.forward         = { 0.0f, 0.0f, -1.0f };
    cam.right           = { 1.0f, 0.0f, 0.0f };
    cam.up              = { 0.0f, 1.0f, 0.0f };
    cam.orthographic    = true;
    cam.orthoHalfHeight = 55.0f;
    cam.enableReflections     = true;
    cam.enableRtao            = true;
    cam.enableSoftShadows     = true;
    cam.enableTemporalDenoise = true;
    cam.enableSpatialDenoise  = true;

    std::vector<uint8_t> rgba;
    ASSERT_TRUE(rt.RenderScene(scene, cam, 320, 180, 0.0f, rgba)) << rt.LastError();
    EXPECT_EQ(rt.SkinnedEntityCount(), 2u);

    // Render a second frame to exercise orthographic temporal reprojection!
    ASSERT_TRUE(rt.RenderScene(scene, cam, 320, 180, 1.0f / 60.0f, rgba)) << rt.LastError();

    // Count P1 warm-orange pixels on left half and P2 cool-blue pixels on right half
    uint32_t warmLeftPx = 0, coolRightPx = 0;
    for (uint32_t y = 0; y < 180; ++y) {
        for (uint32_t x = 0; x < 320; ++x) {
            const size_t i = (static_cast<size_t>(y) * 320u + x) * 4u;
            const int r = rgba[i], g = rgba[i + 1], b = rgba[i + 2];
            if (x < 160 && r > b + 30 && r > 90) ++warmLeftPx;
            if (x >= 160 && b > r + 25 && b > 90) ++coolRightPx;
        }
    }
    std::cout << "[VulkanOrthoFighters] 320x180 skinned=" << rt.SkinnedEntityCount()
              << " inst=" << rt.LastInstanceCount()
              << " gpuMs=" << rt.LastGpuMs()
              << " warmP1=" << warmLeftPx << " coolP2=" << coolRightPx << "\n";
    EXPECT_GT(warmLeftPx, 250u);
    EXPECT_GT(coolRightPx, 250u);

    rt.Shutdown();
    vk->EndFrame();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}
