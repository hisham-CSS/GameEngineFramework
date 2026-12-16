#pragma once
#include <GLFW/glfw3.h>
#include <cstdint>
#include "Engine.h"

struct ImGuiContext;

class EditorImGuiLayer {
public:
    ~EditorImGuiLayer() { Shutdown(); }
    void Init(GLFWwindow* window);  // OpenGL3 + GLFW backend
    bool InitVulkan(GLFWwindow* window, const MyCoreEngine::RHIVulkanNativeInfo& vkInfo);
    bool IsVulkan() const { return vulkanMode_; }
    void BeginFrame();
    void EndFrame();                // OpenGL3 render draw data
    void EndFrameVulkan(void* vkCommandBuffer);
    void Shutdown();

    // Native Vulkan texture descriptor registration (ImTextureID = VkDescriptorSet)
    uint64_t RegisterVulkanTexture(void* vkImageView);
    void     UnregisterVulkanTexture(uint64_t texId);

    bool WantCaptureKeyboard() const;
    bool WantTextInput() const; // true only while a text field is being edited
    bool WantCaptureMouse() const;

private:
    bool  initialized_ = false;
    bool  vulkanMode_ = false;
    void* vkDevice_ = nullptr;
    void* vkDescriptorPool_ = nullptr;
    void* vkUiSampler_ = nullptr;
};
