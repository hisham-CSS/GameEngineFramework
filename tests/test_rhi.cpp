#include <gtest/gtest.h>
#include "Engine.h"

#include <algorithm>

using namespace MyCoreEngine;

TEST(RHI, BuiltinRegistryExposesNullOpenGLAndWebGPU) {
    RegisterBuiltinRHIBackends();
    const auto list = RegisteredRHIBackends();
    EXPECT_NE(std::find(list.begin(), list.end(), "Null"), list.end());
    EXPECT_NE(std::find(list.begin(), list.end(), "OpenGL"), list.end());
    EXPECT_NE(std::find(list.begin(), list.end(), "WebGPU"), list.end());
    EXPECT_FALSE(DefaultRHIBackendName().empty());
}

TEST(RHI, WebGPUBackendValidatesWgslAndManagesResources) {
    auto rhi = CreateRHIBackend("WebGPU");
    ASSERT_NE(rhi, nullptr);
    EXPECT_EQ(rhi->API(), GraphicsAPI::WebGPU);
    ASSERT_TRUE(rhi->Initialize());
    EXPECT_TRUE(rhi->Capabilities().supportsCompute);
    EXPECT_FALSE(rhi->Capabilities().supportsRayQuery);

    // Rejects non-WGSL bytecode, accepts WGSL bytecode
    RHIShaderDesc bad;
    bad.stage = ShaderStage::Compute;
    bad.format = ShaderBytecodeFormat::SPIRV;
    bad.bytecode = { 0x03, 0x02, 0x23, 0x07 };
    EXPECT_FALSE(rhi->CreateShader(bad).IsValid());

    const std::string wgslSrc = "@compute @workgroup_size(1) fn main() {}";
    RHIShaderDesc good;
    good.stage = ShaderStage::Compute;
    good.format = ShaderBytecodeFormat::WGSL;
    good.entryPoint = "main";
    good.bytecode.assign(wgslSrc.begin(), wgslSrc.end());
    const auto sh = rhi->CreateShader(good);
    EXPECT_TRUE(sh.IsValid());

    RHIRenderTargetDesc rtd;
    rtd.width = 256;
    rtd.height = 256;
    const auto rt = rhi->CreateRenderTarget(rtd);
    EXPECT_TRUE(rt.IsValid());
    EXPECT_TRUE(rhi->GetRenderTargetColorTexture(rt).IsValid());
    EXPECT_TRUE(rhi->GetRenderTargetDepthTexture(rt).IsValid());

    rhi->DestroyShader(sh);
    rhi->DestroyRenderTarget(rt);
    EXPECT_EQ(rhi->LiveResourceCount(), 0u);
    rhi->Shutdown();
}

TEST(RHI, NullBackendResourceLifecycleAndRtCapabilityGuard) {
    auto rhi = CreateRHIBackend("Null");
    ASSERT_NE(rhi, nullptr);
    EXPECT_EQ(rhi->API(), GraphicsAPI::Null);
    ASSERT_TRUE(rhi->Initialize());
    EXPECT_TRUE(rhi->IsInitialized());
    EXPECT_EQ(rhi->LiveResourceCount(), 0u);
    EXPECT_FALSE(rhi->Capabilities().supportsRayQuery);

    RHIBufferDesc bd;
    bd.sizeBytes = 256;
    bd.usageFlags = static_cast<uint32_t>(BufferUsage::Uniform);
    const auto buf = rhi->CreateBuffer(bd);
    EXPECT_TRUE(buf.IsValid());
    const float data[4] = { 1.f, 2.f, 3.f, 4.f };
    EXPECT_TRUE(rhi->UpdateBuffer(buf, 0, data, sizeof(data)));

    RHITextureDesc td;
    td.width = 64;
    td.height = 64;
    td.format = TextureFormat::RGBA16F;
    const auto tex = rhi->CreateTexture(td);
    EXPECT_TRUE(tex.IsValid());

    RHIRenderTargetDesc rtd;
    rtd.width = 128;
    rtd.height = 128;
    const auto rt = rhi->CreateRenderTarget(rtd);
    EXPECT_TRUE(rt.IsValid());
    EXPECT_TRUE(rhi->GetRenderTargetColorTexture(rt).IsValid());
    EXPECT_TRUE(rhi->GetRenderTargetDepthTexture(rt).IsValid());

    // RT acceleration structures gracefully return invalid handle on non-RT backend
    RHIAccelStructDesc asd;
    asd.type = AccelStructType::BottomLevel;
    EXPECT_FALSE(rhi->CreateAccelerationStructure(asd).IsValid());

    EXPECT_EQ(rhi->LiveResourceCount(), 3u);

    rhi->DestroyBuffer(buf);
    rhi->DestroyTexture(tex);
    rhi->DestroyRenderTarget(rt);
    EXPECT_EQ(rhi->LiveResourceCount(), 0u);

    rhi->Shutdown();
    EXPECT_FALSE(rhi->IsInitialized());
}

TEST(RHI, Sprite2DVkSlangCompilesAllFourStagesAndNullBackendRejects2DOverlay) {
    // 1. Null/nullptr guards must fail cleanly without touching OpenGL.
    Renderer2D r2d;
    EXPECT_FALSE(r2d.InitRHI(nullptr));
    EXPECT_FALSE(r2d.IsReady());
    EXPECT_FALSE(r2d.IsRHIMode());

    Font font;
    EXPECT_FALSE(font.LoadFromFileRHI(nullptr, "Exported/Fonts/Roboto.ttf", kUIFontAtlasPixels));
    EXPECT_FALSE(font.IsValid());

    RegisterBuiltinRHIBackends();
    auto nullRhi = CreateRHIBackend("Null");
    ASSERT_NE(nullRhi, nullptr);
    ASSERT_TRUE(nullRhi->Initialize());
    RHI2DOverlayPassDesc dummyPass{};
    EXPECT_FALSE(nullRhi->Execute2DOverlayPass(dummyPass));
    nullRhi->Shutdown();

    // 2. Unified 2D Vulkan Slang module must compile all 4 entry points to SPIR-V
    //    (runs on headless Windows & Linux CI without a GPU).
    if (ShaderCompiler::IsAvailable()) {
        const std::string slangPath =
            std::string(CSE_REPO_ROOT) + "/Editor/src/Exported/Shaders/sprite2d_vk.slang";
        struct StageCheck { const char* entry; ShaderStage stage; };
        const StageCheck checks[] = {
            { "plainVert", ShaderStage::Vertex },
            { "plainFrag", ShaderStage::Fragment },
            { "boxVert",   ShaderStage::Vertex },
            { "boxFrag",   ShaderStage::Fragment },
        };
        for (const auto& c : checks) {
            const ShaderCompileResult res = ShaderCompiler::CompileFile(
                slangPath, c.entry, c.stage, ShaderBytecodeFormat::SPIRV);
            EXPECT_TRUE(res.ok) << c.entry << ": " << res.diagnostics;
            EXPECT_FALSE(res.bytecode.empty()) << c.entry;
        }
    }
}
