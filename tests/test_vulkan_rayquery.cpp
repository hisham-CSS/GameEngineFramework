#include <gtest/gtest.h>
#include <Engine.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <vector>

using namespace MyCoreEngine;

TEST(VulkanRayQuery, TracesPrimaryAndShadowRaysOnGpuAndReadsBackPixels) {
    RegisterBuiltinRHIBackends();

    if (!ShaderCompiler::IsAvailable()) {
        GTEST_SKIP() << "Slang compiler not enabled in this build";
    }
    const auto backends = RegisteredRHIBackends();
    if (std::find(backends.begin(), backends.end(), "Vulkan") == backends.end()) {
        GTEST_SKIP() << "NVRHI Vulkan backend not compiled in this build";
    }

    auto vk = CreateRHIBackend("Vulkan");
    ASSERT_NE(vk, nullptr);
    if (!vk->Initialize()) {
        GTEST_SKIP() << "No Vulkan 1.3 GPU available on this runner";
    }
    if (!vk->Capabilities().supportsRayQuery) {
        vk->Shutdown();
        GTEST_SKIP() << "GPU does not support VK_KHR_ray_query";
    }

    // 1. Compile rt_shadows_v2.slang -> SPIR-V 1.5 with SPV_KHR_ray_query
    const std::filesystem::path shaderPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_shadows_v2.slang";
    ASSERT_TRUE(std::filesystem::exists(shaderPath)) << shaderPath.string();

    const auto compiled = ShaderCompiler::CompileFile(
        shaderPath.string(), "CSMain", ShaderStage::Compute, ShaderBytecodeFormat::SPIRV);
    ASSERT_TRUE(compiled.ok) << compiled.diagnostics;
    ASSERT_FALSE(compiled.bytecode.empty());

    RHIShaderDesc shDesc;
    shDesc.stage = ShaderStage::Compute;
    shDesc.format = ShaderBytecodeFormat::SPIRV;
    shDesc.entryPoint = "CSMain";
    shDesc.bytecode = compiled.bytecode;
    shDesc.debugName = "rt_shadows_v2_CSMain";
    const RHIShaderHandle cs = vk->CreateShader(shDesc);
    ASSERT_TRUE(cs.IsValid());

    // 2. Build BLAS with a large ground quad (y=0) + floating occluder quad (y=1.5)
    //    4 triangles = 12 float3 vertices
    const std::vector<float> vertices = {
        // Ground quad (y = 0, x/z in [-6, 6])
        -6.f, 0.f, -6.f,   6.f, 0.f, -6.f,   6.f, 0.f,  6.f,
        -6.f, 0.f, -6.f,   6.f, 0.f,  6.f,  -6.f, 0.f,  6.f,
        // Floating occluder quad (y = 1.5, x in [-1.5, 1.5], z in [-0.5, 2.5])
        -1.5f, 1.5f, -0.5f,  1.5f, 1.5f, -0.5f,  1.5f, 1.5f, 2.5f,
        -1.5f, 1.5f, -0.5f,  1.5f, 1.5f,  2.5f, -1.5f, 1.5f, 2.5f,
    };

    RHIBufferDesc vbDesc;
    vbDesc.sizeBytes = vertices.size() * sizeof(float);
    vbDesc.usageFlags = static_cast<uint32_t>(BufferUsage::Vertex) |
                        static_cast<uint32_t>(BufferUsage::AccelInput);
    vbDesc.initialData = vertices.data();
    vbDesc.debugName = "RTSceneVertices";
    const RHIBufferHandle vb = vk->CreateBuffer(vbDesc);
    ASSERT_TRUE(vb.IsValid());

    RHIAccelStructDesc blasDesc;
    blasDesc.type = AccelStructType::BottomLevel;
    blasDesc.maxPrimitivesOrInstances = 4;
    blasDesc.debugName = "RTSceneBLAS";
    const RHIAccelStructHandle blas = vk->CreateAccelerationStructure(blasDesc);
    ASSERT_TRUE(blas.IsValid());
    ASSERT_TRUE(vk->BuildBottomLevelAS(blas, vb, 12, sizeof(float) * 3));

    RHIAccelStructDesc tlasDesc;
    tlasDesc.type = AccelStructType::TopLevel;
    tlasDesc.maxPrimitivesOrInstances = 1;
    tlasDesc.debugName = "RTSceneTLAS";
    const RHIAccelStructHandle tlas = vk->CreateAccelerationStructure(tlasDesc);
    ASSERT_TRUE(tlas.IsValid());

    RHIRayTracingInstance inst;
    inst.blas = blas;
    inst.instanceID = 0;
    inst.instanceMask = 0xFF;
    ASSERT_TRUE(vk->BuildTopLevelAS(tlas, { inst }));

    // 3. Create 64x64 UAV output texture + uniform buffer
    constexpr uint32_t kW = 64;
    constexpr uint32_t kH = 64;

    RHITextureDesc outDesc;
    outDesc.width = kW;
    outDesc.height = kH;
    outDesc.format = TextureFormat::RGBA8_UNORM;
    outDesc.storage = true;
    outDesc.debugName = "RTShadowOutput";
    const RHITextureHandle outTex = vk->CreateTexture(outDesc);
    ASSERT_TRUE(outTex.IsValid());

    struct alignas(16) RayParams {
        uint32_t width;
        uint32_t height;
        float    time;
        float    pad0;
        float    cameraPos[4];
        float    lightDir[4];
    };
    RayParams params{};
    params.width = kW;
    params.height = kH;
    params.cameraPos[0] = 0.0f;
    params.cameraPos[1] = 2.8f;
    params.cameraPos[2] = -5.5f;
    params.cameraPos[3] = 0.65f; // fovTan
    params.lightDir[0] = 0.35f;  // angled sun casts visible shadow beside occluder
    params.lightDir[1] = 1.0f;
    params.lightDir[2] = -0.25f;
    params.lightDir[3] = 0.0f;

    RHIBufferDesc ubDesc;
    ubDesc.sizeBytes = sizeof(RayParams);
    ubDesc.usageFlags = static_cast<uint32_t>(BufferUsage::Uniform);
    ubDesc.initialData = &params;
    ubDesc.debugName = "RTRayParamsUBO";
    const RHIBufferHandle ubo = vk->CreateBuffer(ubDesc);
    ASSERT_TRUE(ubo.IsValid());

    // 4. Dispatch hardware RayQuery compute pass on GPU and read back RGBA8 pixels!
    RHIRayQueryDispatchDesc disp;
    disp.computeShader = cs;
    disp.outputTexture = outTex;
    disp.tlas = tlas;
    disp.uniformBuffer = ubo;
    disp.groupsX = (kW + 7) / 8;
    disp.groupsY = (kH + 7) / 8;
    disp.groupsZ = 1;
    ASSERT_TRUE(vk->DispatchRayQueryCompute(disp));
    EXPECT_GE(vk->LastGpuFrameMs(), 0.0f);

    std::vector<uint8_t> pixels;
    ASSERT_TRUE(vk->ReadbackTextureRGBA8(outTex, kW, kH, pixels));
    ASSERT_EQ(pixels.size(), static_cast<size_t>(kW) * kH * 4u);

    uint32_t skyPixels = 0;
    uint32_t litPixels = 0;
    uint32_t shadowPixels = 0;
    for (size_t i = 0; i < pixels.size(); i += 4) {
        const uint8_t r = pixels[i + 0];
        const uint8_t g = pixels[i + 1];
        const uint8_t b = pixels[i + 2];
        const uint8_t a = pixels[i + 3];
        EXPECT_EQ(a, 255);
        if (b > r + 40) {
            ++skyPixels;
        } else if (r > 180 && g > 140 && b < 100) {
            ++litPixels;
        } else if (r < 80 && g < 80 && b < 90) {
            ++shadowPixels;
        }
    }

    std::cout << "[VulkanRayQuery] GPU=" << vk->Capabilities().deviceName
              << " time=" << vk->LastGpuFrameMs() << "ms"
              << " sky=" << skyPixels << " lit=" << litPixels
              << " shadow=" << shadowPixels << "\n";

    EXPECT_GT(skyPixels, 100u);
    EXPECT_GT(litPixels, 200u);
    EXPECT_GT(shadowPixels, 50u);

    // Clean teardown
    vk->DestroyBuffer(ubo);
    vk->DestroyTexture(outTex);
    vk->DestroyAccelerationStructure(tlas);
    vk->DestroyAccelerationStructure(blas);
    vk->DestroyBuffer(vb);
    vk->DestroyShader(cs);
    vk->EndFrame();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
}
