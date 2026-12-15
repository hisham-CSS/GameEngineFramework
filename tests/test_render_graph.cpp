#include <gtest/gtest.h>
#include "Engine.h"

#include <string>
#include <vector>

using namespace MyCoreEngine;

TEST(RenderGraph, TopologicalOrderDeadPassCullingBarriersAndLifetimes) {
    auto rhi = CreateRHIBackend("Null");
    ASSERT_TRUE(rhi->Initialize());

    RenderGraph rg;
    const auto shadowMap = rg.CreateTexture("ShadowMap", { 2048, 2048, 1, 1, TextureFormat::DEPTH24 });
    const auto hdrColor  = rg.CreateTexture("HDRColor",  { 1280, 720,  1, 1, TextureFormat::RGBA16F });
    const auto unusedTex = rg.CreateTexture("Unused",    { 256,  256,  1, 1, TextureFormat::RGBA8_UNORM });
    const auto swapchain = rg.ImportTexture("Backbuffer", RHITextureHandle{ 999 }, ResourceState::Present);
    rg.MarkOutput(swapchain);

    std::vector<std::string> executed;

    // Deliberately add Tonemap BEFORE ForwardOpaque and ShadowCSM to verify
    // topological sorting reorders producer -> consumer correctly.
    rg.AddPass("Tonemap",
        [&](RGPassBuilder& b) {
            b.Read(hdrColor, ResourceState::ShaderRead);
            b.Write(swapchain, ResourceState::RenderTarget);
        },
        [&](IRHIBackend&) { executed.push_back("Tonemap"); });

    rg.AddPass("DeadDebugPass",
        [&](RGPassBuilder& b) {
            b.Write(unusedTex, ResourceState::RenderTarget);
        },
        [&](IRHIBackend&) { executed.push_back("DeadDebugPass"); });

    rg.AddPass("ForwardOpaque",
        [&](RGPassBuilder& b) {
            b.Read(shadowMap, ResourceState::DepthRead);
            b.Write(hdrColor, ResourceState::RenderTarget);
        },
        [&](IRHIBackend&) { executed.push_back("ForwardOpaque"); });

    rg.AddPass("ShadowCSM",
        [&](RGPassBuilder& b) {
            b.Write(shadowMap, ResourceState::DepthWrite);
        },
        [&](IRHIBackend&) { executed.push_back("ShadowCSM"); });

    std::string err;
    ASSERT_TRUE(rg.Compile(&err)) << err;

    const std::vector<std::string> expectedOrder = { "ShadowCSM", "ForwardOpaque", "Tonemap" };
    EXPECT_EQ(rg.CompiledPassOrder(), expectedOrder);

    rg.Execute(*rhi);
    EXPECT_EQ(executed, expectedOrder);

    // Verify automatic barrier transitions:
    // ShadowMap: Undefined -> DepthWrite (ShadowCSM), DepthWrite -> DepthRead (ForwardOpaque)
    // HDRColor:  Undefined -> RenderTarget (ForwardOpaque), RenderTarget -> ShaderRead (Tonemap)
    // Backbuffer: Present -> RenderTarget (Tonemap)
    EXPECT_GE(rg.TotalBarriers(), 5u);

    // Transient lifetime of ShadowMap is [0, 1] (ShadowCSM -> ForwardOpaque)
    const auto& lifetimes = rg.ResourceLifetimes();
    ASSERT_EQ(lifetimes.size(), 4u);
    EXPECT_EQ(lifetimes[0].firstPass, 0);
    EXPECT_EQ(lifetimes[0].lastPass, 1);
    // Unused texture has no active passes
    EXPECT_EQ(lifetimes[2].firstPass, -1);

    // DeadDebugPass appears in timings marked as culled
    bool foundCulled = false;
    for (const auto& t : rg.LastTimings()) {
        if (t.passName == "DeadDebugPass" && t.culled) foundCulled = true;
    }
    EXPECT_TRUE(foundCulled);
}

TEST(RenderGraph, RejectsCyclicPassDependency) {
    RenderGraph rg;
    const auto a = rg.CreateTexture("A", { 64, 64 });
    const auto b = rg.CreateTexture("B", { 64, 64 });

    rg.AddPass("Pass1", [&](RGPassBuilder& p) {
        p.Read(b, ResourceState::ShaderRead);
        p.Write(a, ResourceState::RenderTarget);
    }, {});

    rg.AddPass("Pass2", [&](RGPassBuilder& p) {
        p.Read(a, ResourceState::ShaderRead);
        p.Write(b, ResourceState::RenderTarget);
    }, {});

    std::string err;
    EXPECT_FALSE(rg.Compile(&err));
    EXPECT_FALSE(err.empty());
}
