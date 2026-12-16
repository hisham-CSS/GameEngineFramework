#include <gtest/gtest.h>
#include <Engine.h>

#include <algorithm>
#include <filesystem>
#include <iostream>

using namespace MyCoreEngine;

TEST(VulkanSwapchain, CreatesNativeSwapchainPresentsRtFramesAndResizesCleanly) {
    RegisterBuiltinRHIBackends();
    if (!ShaderCompiler::IsAvailable()) {
        GTEST_SKIP() << "Slang compiler not enabled";
    }
    const auto backends = RegisteredRHIBackends();
    if (std::find(backends.begin(), backends.end(), "Vulkan") == backends.end()) {
        GTEST_SKIP() << "Vulkan RHI backend not compiled";
    }
    if (!glfwInit()) {
        GTEST_SKIP() << "GLFW initialization unavailable in this environment";
    }

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    GLFWwindow* win = glfwCreateWindow(320, 240, "VulkanSwapchainTest", nullptr, nullptr);
    if (!win) {
        glfwTerminate();
        GTEST_SKIP() << "Could not create hidden GLFW_NO_API window";
    }

    auto vk = CreateRHIBackend("Vulkan");
    ASSERT_NE(vk, nullptr);
    if (!vk->Initialize() || !vk->Capabilities().supportsRayQuery) {
        vk->Shutdown();
        glfwDestroyWindow(win);
        glfwTerminate();
        GTEST_SKIP() << "No Vulkan 1.3 RayQuery GPU available";
    }

    ASSERT_TRUE(vk->CreateSwapchain(win, 320, 240, /*vsync=*/false));
    EXPECT_TRUE(vk->HasSwapchain());

    RHIVulkanNativeInfo info{};
    ASSERT_TRUE(vk->GetNativeVulkanInfo(info));
    EXPECT_NE(info.instance, nullptr);
    EXPECT_NE(info.physicalDevice, nullptr);
    EXPECT_NE(info.device, nullptr);
    EXPECT_NE(info.graphicsQueue, nullptr);
    EXPECT_NE(info.swapchainRenderPass, nullptr);
    EXPECT_NE(info.uiSampler, nullptr);
    EXPECT_GE(info.swapchainImageCount, 2u);
    EXPECT_GT(info.swapchainWidth, 0u);
    EXPECT_GT(info.swapchainHeight, 0u);

    const std::filesystem::path shaderPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_scene_v2.slang";
    const std::filesystem::path denoisePath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_temporal_denoise.slang";

    VulkanRayTracingRenderer rt;
    ASSERT_TRUE(rt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) << rt.LastError();

    Scene scene;
    {
        const entt::entity e = scene.registry.create();
        scene.registry.emplace<Name>(e, "Floor");
        Transform xf;
        xf.position = { 0.0f, -0.5f, 0.0f };
        xf.scale = { 20.0f, 1.0f, 20.0f };
        scene.registry.emplace<Transform>(e, xf);
    }

    RTCameraParams cam;
    cam.position = { 0.0f, 2.5f, -5.0f };
    cam.forward  = glm::normalize(glm::vec3(0.0f, -0.3f, 1.0f));
    cam.right    = glm::normalize(glm::cross(cam.forward, glm::vec3(0.f, 1.f, 0.f)));
    cam.up       = glm::cross(cam.right, cam.forward);

    // 1. Direct Player.exe fast path: RenderSceneToGpu + PresentTextureToSwapchain (zero OpenGL!)
    for (int f = 0; f < 6; ++f) {
        ASSERT_TRUE(rt.RenderSceneToGpu(scene, cam, 320, 240, f * 0.016f)) << rt.LastError();
        ASSERT_TRUE(rt.OutputTexture().IsValid());
        EXPECT_NE(vk->GetNativeVulkanImageView(rt.OutputTexture()), nullptr);
        ASSERT_TRUE(vk->PresentTextureToSwapchain(rt.OutputTexture()));
        ASSERT_FALSE(vk->IsDeviceLost());
        vk->EndFrame();
    }

    // 2. Resize + Editor.exe native ImGui render-pass path: BeginSwapchainFrame / EndSwapchainFrame
    ASSERT_TRUE(vk->ResizeSwapchain(400, 300, /*vsync=*/false));
    for (int f = 0; f < 4; ++f) {
        void* cmdBuf = nullptr;
        void* fb = nullptr;
        uint32_t sw = 0, sh = 0;
        ASSERT_TRUE(vk->BeginSwapchainFrame(cmdBuf, fb, sw, sh));
        EXPECT_NE(cmdBuf, nullptr);
        EXPECT_NE(fb, nullptr);
        EXPECT_GT(sw, 0u);
        EXPECT_GT(sh, 0u);
        ASSERT_TRUE(vk->EndSwapchainFrame());
        ASSERT_FALSE(vk->IsDeviceLost());
        vk->EndFrame();
    }

    std::cout << "[VulkanSwapchain] Native VK_KHR_swapchain PASSED on "
              << vk->Capabilities().deviceName
              << " (6 blit-presents + resize + 4 renderpass frames, deviceLost=NO)\n";

    rt.Shutdown();
    vk->DestroySwapchain();
    EXPECT_FALSE(vk->HasSwapchain());
    vk->EndFrame();
    EXPECT_EQ(vk->LiveResourceCount(), 0u);
    vk->Shutdown();
    glfwDestroyWindow(win);
    glfwTerminate();
}
