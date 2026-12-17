#include <gtest/gtest.h>
#include "Engine.h"

#include <algorithm>
#include <cstdio>

using namespace MyCoreEngine;

TEST(RHIVulkan, InitializesNvrhiVulkan13CompilesSlangSpirvAndCreatesRtAccelStruct) {
    RegisterBuiltinRHIBackends();
    const auto backends = RegisteredRHIBackends();
    if (std::find(backends.begin(), backends.end(), "Vulkan") == backends.end()) {
        GTEST_SKIP() << "NVRHI Vulkan backend not compiled in this build";
    }

    auto rhi = CreateRHIBackend("Vulkan");
    ASSERT_NE(rhi, nullptr);
    if (!rhi->Initialize()) {
        rhi->Shutdown();
        GTEST_SKIP() << "No Vulkan 1.3 GPU/ICD available on this runner";
    }
    EXPECT_EQ(rhi->API(), GraphicsAPI::Vulkan);

    const auto& caps = rhi->Capabilities();
    EXPECT_FALSE(caps.deviceName.empty());
    EXPECT_GT(caps.maxTextureSize, 0u);
    EXPECT_TRUE(caps.supportsCompute);
    std::printf("[Vulkan RHI] Device: %s | VRAM: %u MB | RayQuery: %s | RTPipeline: %s\n",
                caps.deviceName.c_str(), caps.vramBudgetMB,
                caps.supportsRayQuery ? "YES" : "NO",
                caps.supportsRayTracingPipeline ? "YES" : "NO");

    // 1. Buffer creation + GPU upload
    const float verts[9] = { 0,0,0, 1,0,0, 0,1,0 };
    RHIBufferDesc bd;
    bd.sizeBytes = sizeof(verts);
    bd.usageFlags = static_cast<uint32_t>(BufferUsage::Vertex) |
                    static_cast<uint32_t>(BufferUsage::AccelInput);
    bd.initialData = verts;
    bd.debugName = "TestTriangleVB";
    const auto vb = rhi->CreateBuffer(bd);
    ASSERT_TRUE(vb.IsValid());
    EXPECT_TRUE(rhi->UpdateBuffer(vb, 0, verts, sizeof(verts)));

    // 2. RenderTarget creation (RGBA16F + D32F)
    RHIRenderTargetDesc rtd;
    rtd.width = 256;
    rtd.height = 256;
    rtd.colorFormat = TextureFormat::RGBA16F;
    rtd.depthFormat = TextureFormat::DEPTH32F;
    rtd.debugName = "TestVulkanHDR";
    const auto rt = rhi->CreateRenderTarget(rtd);
    ASSERT_TRUE(rt.IsValid());
    EXPECT_TRUE(rhi->GetRenderTargetColorTexture(rt).IsValid());
    EXPECT_TRUE(rhi->GetRenderTargetDepthTexture(rt).IsValid());

    // 3. Compile Slang -> SPIR-V -> Real Vulkan NVRHI Shader!
    ASSERT_TRUE(ShaderCompiler::IsAvailable());
    const auto spv = ShaderCompiler::CompileFile(
        "Exported/Shaders/pbr_v2.slang", "vertexMain",
        ShaderStage::Vertex, ShaderBytecodeFormat::SPIRV);
    ASSERT_TRUE(spv.ok) << spv.diagnostics;

    RHIShaderDesc sd;
    sd.stage = ShaderStage::Vertex;
    sd.format = ShaderBytecodeFormat::SPIRV;
    sd.entryPoint = "vertexMain";
    sd.bytecode = spv.bytecode;
    sd.debugName = "pbr_v2_vs";
    const auto sh = rhi->CreateShader(sd);
    ASSERT_TRUE(sh.IsValid());

    // 4. Hardware Ray Tracing BLAS + TLAS (when GPU supports RayQuery / AccelStruct)
    RHIAccelStructHandle blas{};
    RHIAccelStructHandle tlas{};
    if (caps.supportsRayQuery) {
        RHIAccelStructDesc blasDesc;
        blasDesc.type = AccelStructType::BottomLevel;
        blasDesc.allowUpdate = true;
        blasDesc.maxPrimitivesOrInstances = 1;
        blasDesc.debugName = "TestBLAS";
        blas = rhi->CreateAccelerationStructure(blasDesc);
        EXPECT_TRUE(blas.IsValid());

        RHIAccelStructDesc tlasDesc;
        tlasDesc.type = AccelStructType::TopLevel;
        tlasDesc.allowUpdate = true;
        tlasDesc.maxPrimitivesOrInstances = 16;
        tlasDesc.debugName = "TestTLAS";
        tlas = rhi->CreateAccelerationStructure(tlasDesc);
        EXPECT_TRUE(tlas.IsValid());
    }

    if (tlas.IsValid()) rhi->DestroyAccelerationStructure(tlas);
    if (blas.IsValid()) rhi->DestroyAccelerationStructure(blas);
    rhi->DestroyShader(sh);
    rhi->DestroyRenderTarget(rt);
    rhi->DestroyBuffer(vb);
    rhi->EndFrame();
    EXPECT_EQ(rhi->LiveResourceCount(), 0u);

    rhi->Shutdown();
    EXPECT_FALSE(rhi->IsInitialized());
}
