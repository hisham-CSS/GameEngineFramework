#include <gtest/gtest.h>
#include "Engine.h"

#include <algorithm>

using namespace MyCoreEngine;

TEST(RHI, BuiltinRegistryExposesNullAndOpenGL) {
    RegisterBuiltinRHIBackends();
    const auto list = RegisteredRHIBackends();
    EXPECT_NE(std::find(list.begin(), list.end(), "Null"), list.end());
    EXPECT_NE(std::find(list.begin(), list.end(), "OpenGL"), list.end());
    EXPECT_FALSE(DefaultRHIBackendName().empty());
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
