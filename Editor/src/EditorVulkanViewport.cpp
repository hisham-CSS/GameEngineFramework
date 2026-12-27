// Choosing the RHI device, drawing a viewport with the ray tracer, sharing its
// image with OpenGL, and falling back when the device is lost.
#include <glad/glad.h>

#include "EditorApplication.h"

#include "Engine.h"

#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

void EditorApplication::initRhiProbe_(const std::string& preferredBackend)
{
    if (glfwGetCurrentContext() != nullptr) glFinish();
    releaseRtInterop_(sceneRtInterop_);
    releaseRtInterop_(gameRtInterop_);
    sceneRtInterop_.lastW = sceneRtInterop_.lastH = 0;
    gameRtInterop_.lastW  = gameRtInterop_.lastH  = 0;
    vkRtRenderer_.Shutdown();
    gameVkRtRenderer_.Shutdown();
    gameVkUiRenderer_.Shutdown();
    if (nativeVulkanMode_) {
        uiTextures_.Clear();
        uiFont_.Release();
    }
    vulkanRtViewport_ = false;
    gameVulkanRtViewport_ = false;
    if (rhiProbe_) {
        rhiProbe_->Shutdown();
        rhiProbe_.reset();
    }
    auto tryBackend = [&](const std::string& name) -> bool {
        auto b = MyCoreEngine::CreateRHIBackend(name);
        if (b && b->Initialize()) {
            rhiProbe_ = std::move(b);
            engineV2Status_ = "RHI active: " + std::string(rhiProbe_->Name()) +
                              " (" + rhiProbe_->Capabilities().deviceName + ")";
            return true;
        }
        return false;
    };
    if (!preferredBackend.empty() && tryBackend(preferredBackend)) return;
    if (preferredBackend != "Vulkan" && tryBackend("Vulkan")) return;
    if (preferredBackend != "OpenGL" && tryBackend("OpenGL")) return;
    tryBackend("Null");
}

namespace {
    using PFN_glCreateMemoryObjectsEXT      = void (APIENTRY*)(GLsizei, GLuint*);
    using PFN_glDeleteMemoryObjectsEXT      = void (APIENTRY*)(GLsizei, const GLuint*);
    using PFN_glMemoryObjectParameterivEXT  = void (APIENTRY*)(GLuint, GLenum, const GLint*);
    using PFN_glImportMemoryWin32HandleEXT  = void (APIENTRY*)(GLuint, GLuint64, GLenum, void*);
    using PFN_glTexStorageMem2DEXT          = void (APIENTRY*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLuint, GLuint64);
    constexpr GLenum kGL_DEDICATED_MEMORY_OBJECT_EXT   = 0x9581;
    constexpr GLenum kGL_HANDLE_TYPE_OPAQUE_WIN32_EXT  = 0x9587;

    struct GlExtMemProcs {
        PFN_glCreateMemoryObjectsEXT     createMem = nullptr;
        PFN_glDeleteMemoryObjectsEXT     deleteMem = nullptr;
        PFN_glMemoryObjectParameterivEXT memParam  = nullptr;
        PFN_glImportMemoryWin32HandleEXT importWin32 = nullptr;
        PFN_glTexStorageMem2DEXT         texStorageMem2D = nullptr;
        bool loaded = false;

        bool ensureLoaded() {
            if (!loaded) {
                loaded = true;
                createMem       = reinterpret_cast<PFN_glCreateMemoryObjectsEXT>(glfwGetProcAddress("glCreateMemoryObjectsEXT"));
                deleteMem       = reinterpret_cast<PFN_glDeleteMemoryObjectsEXT>(glfwGetProcAddress("glDeleteMemoryObjectsEXT"));
                memParam        = reinterpret_cast<PFN_glMemoryObjectParameterivEXT>(glfwGetProcAddress("glMemoryObjectParameterivEXT"));
                importWin32     = reinterpret_cast<PFN_glImportMemoryWin32HandleEXT>(glfwGetProcAddress("glImportMemoryWin32HandleEXT"));
                texStorageMem2D = reinterpret_cast<PFN_glTexStorageMem2DEXT>(glfwGetProcAddress("glTexStorageMem2DEXT"));
            }
            return createMem && deleteMem && memParam && importWin32 && texStorageMem2D;
        }
    };

    GlExtMemProcs& glExtMem() {
        static GlExtMemProcs p;
        return p;
    }
} // namespace

void EditorApplication::releaseRtInterop_(RtViewportInterop& vp)
{
    if (vp.vkImGuiTex != 0) {
        ui_.UnregisterVulkanTexture(vp.vkImGuiTex);
        vp.vkImGuiTex = 0;
        vp.vkImGuiVersion = 0;
    }
    if (vp.interopTex != 0) {
        if (!nativeVulkanMode_ && glfwGetCurrentContext() != nullptr) {
            GLuint t = vp.interopTex;
            glDeleteTextures(1, &t);
        }
        vp.interopTex = 0;
    }
    if (vp.interopMemObj != 0) {
        if (!nativeVulkanMode_ && glfwGetCurrentContext() != nullptr && glExtMem().deleteMem) {
            GLuint m = vp.interopMemObj;
            glExtMem().deleteMem(1, &m);
        }
        vp.interopMemObj = 0;
    }
    vp.importedVersion = 0;
}

bool EditorApplication::ensureRtInteropTexture_(MyCoreEngine::VulkanRayTracingRenderer& rt,
                                                RtViewportInterop& vp)
{
#ifndef _WIN32
    rtInteropProbed_ = true;
    rtInteropSupported_ = false;
    return false;
#else
    if (!rtInteropProbed_) {
        rtInteropProbed_ = true;
        rtInteropSupported_ = glExtMem().ensureLoaded();
    }
    if (!rtInteropSupported_) return false;

    const uint64_t ver = rt.OutputTextureVersion();
    if (ver == 0) return false;
    if (ver == vp.importedVersion && vp.interopTex != 0) return true;

    releaseRtInterop_(vp);

    uint64_t rawHandle = 0;
    uint64_t allocBytes = 0;
    uint32_t outW = 0, outH = 0;
    if (!rt.GetOutputSharedHandle(rawHandle, allocBytes, outW, outH) ||
        rawHandle == 0 || allocBytes == 0 || outW == 0 || outH == 0) {
        rtInteropSupported_ = false;
        return false;
    }

    // Drain any stale GL errors before importing
    while (glGetError() != GL_NO_ERROR) {}

    GLuint memObj = 0;
    glExtMem().createMem(1, &memObj);
    const GLint dedicated = GL_TRUE;
    glExtMem().memParam(memObj, kGL_DEDICATED_MEMORY_OBJECT_EXT, &dedicated);
    glExtMem().importWin32(memObj, static_cast<GLuint64>(allocBytes),
                           kGL_HANDLE_TYPE_OPAQUE_WIN32_EXT,
                           reinterpret_cast<void*>(static_cast<uintptr_t>(rawHandle)));

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glExtMem().texStorageMem2D(GL_TEXTURE_2D, 1, GL_RGBA8,
                               static_cast<GLsizei>(outW), static_cast<GLsizei>(outH),
                               memObj, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    const GLenum err = glGetError();
    if (err != GL_NO_ERROR || tex == 0 || memObj == 0) {
        if (tex != 0) glDeleteTextures(1, &tex);
        if (memObj != 0) glExtMem().deleteMem(1, &memObj);
        rtInteropSupported_ = false;
        CSE_LOG_WARN("RHI", "Vulkan-OpenGL shared memory interop unavailable (GL err=" +
                            std::to_string(static_cast<unsigned>(err)) + "); falling back to readback.");
        return false;
    }

    vp.interopTex = tex;
    vp.interopMemObj = memObj;
    vp.importedVersion = ver;
    CSE_LOG_INFO("RHI", "Vulkan RT: Zero-copy Win32 VRAM interop active (" +
                        std::to_string(outW) + "x" + std::to_string(outH) + " RGBA8)");
    return true;
#endif
}

uint64_t EditorApplication::renderVulkanRtViewport_(MyCoreEngine::Scene& scene,
                                                    MyCoreEngine::VulkanRayTracingRenderer& rt,
                                                    RtViewportInterop& vp,
                                                    const MyCoreEngine::RTCameraParams& rtCam,
                                                    float viewW, float viewH,
                                                    bool& outDeviceLost)
{
    outDeviceLost = false;
    if (!rt.IsInitialized() || !rhiProbe_ || rhiProbe_->IsDeviceLost() ||
        viewW < 16.f || viewH < 16.f) {
        return 0;
    }

    const float clampedScale = std::clamp(rtResScale_, 0.25f, 1.50f);
    const bool fastGpuPath = nativeVulkanMode_ || !rtInteropProbed_ || rtInteropSupported_;
    const uint32_t maxW = fastGpuPath ? 2560u : 1280u;
    const uint32_t maxH = fastGpuPath ? 1440u : 720u;
    uint32_t rtW = std::clamp<uint32_t>(static_cast<uint32_t>(viewW * clampedScale), 64u, maxW);
    uint32_t rtH = std::clamp<uint32_t>(static_cast<uint32_t>(viewH * clampedScale), 64u, maxH);
    rtW = std::max(64u, (rtW / 8u) * 8u);
    rtH = std::max(64u, (rtH / 8u) * 8u);

    // Debounce reallocations while dragging a dock splitter (prevents 60x/s VkImage churn)
    if (vp.lastW != 0 && vp.lastH != 0 && (rtW != vp.lastW || rtH != vp.lastH) &&
        ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        rtW = vp.lastW;
        rtH = vp.lastH;
    }

    const float nowSec = static_cast<float>(glfwGetTime());

    // Native Vulkan 1.3 Swapchain fast-path: ZERO OpenGL, ZERO Win32 interop, ZERO readback!
    if (nativeVulkanMode_) {
        if (rtW != vp.lastW || rtH != vp.lastH) {
            releaseRtInterop_(vp);
            vp.lastW = rtW;
            vp.lastH = rtH;
        }
        if (!rt.RenderSceneToGpu(scene, rtCam, rtW, rtH, nowSec)) {
            if (rhiProbe_->IsDeviceLost()) outDeviceLost = true;
            return 0;
        }
        const uint64_t ver = rt.OutputTextureVersion();
        if (ver != vp.vkImGuiVersion || vp.vkImGuiTex == 0) {
            if (vp.vkImGuiTex != 0) {
                ui_.UnregisterVulkanTexture(vp.vkImGuiTex);
                vp.vkImGuiTex = 0;
            }
            void* view = rhiProbe_->GetNativeVulkanImageView(rt.OutputTexture());
            vp.vkImGuiTex = ui_.RegisterVulkanTexture(view);
            vp.vkImGuiVersion = ver;
        }
        if (rhiProbe_->IsDeviceLost()) { outDeviceLost = true; return 0; }
        return vp.vkImGuiTex;
    }

    // OpenGL Host Interop path:
    // Drain OpenGL before Vulkan frees/rewrites shared Win32 VRAM memory.
    if (rtW != vp.lastW || rtH != vp.lastH) {
        glFinish();
        releaseRtInterop_(vp);
        vp.lastW = rtW;
        vp.lastH = rtH;
    } else if (vp.interopTex != 0) {
        glFinish();
    }

    if (!rtInteropProbed_ || rtInteropSupported_) {
        if (rt.RenderSceneToGpu(scene, rtCam, rtW, rtH, nowSec) &&
            ensureRtInteropTexture_(rt, vp) && vp.interopTex != 0) {
            if (rhiProbe_->IsDeviceLost()) { outDeviceLost = true; return 0; }
            return static_cast<uint64_t>(vp.interopTex);
        }
    }

    if (!rhiProbe_->IsDeviceLost() &&
        rt.RenderScene(scene, rtCam, rtW, rtH, nowSec, vp.pixels) &&
        vp.pixels.size() == static_cast<size_t>(rtW) * rtH * 4u) {
        if (vp.displayTex == 0) {
            glGenTextures(1, &vp.displayTex);
            glBindTexture(GL_TEXTURE_2D, vp.displayTex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        } else {
            glBindTexture(GL_TEXTURE_2D, vp.displayTex);
        }
        if (vp.displayW != rtW || vp.displayH != rtH) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)rtW, (GLsizei)rtH, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, vp.pixels.data());
            vp.displayW = rtW;
            vp.displayH = rtH;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, (GLsizei)rtW, (GLsizei)rtH,
                            GL_RGBA, GL_UNSIGNED_BYTE, vp.pixels.data());
        }
        glBindTexture(GL_TEXTURE_2D, 0);
        if (rhiProbe_->IsDeviceLost()) { outDeviceLost = true; return 0; }
        return static_cast<uint64_t>(vp.displayTex);
    }

    if (rhiProbe_->IsDeviceLost()) {
        outDeviceLost = true;
    }
    return 0;
}

void EditorApplication::handleVulkanDeviceLost_()
{
    if (glfwGetCurrentContext() != nullptr) glFinish();
    releaseRtInterop_(sceneRtInterop_);
    releaseRtInterop_(gameRtInterop_);
    vkRtRenderer_.Shutdown();
    gameVkRtRenderer_.Shutdown();
    gameVkUiRenderer_.Shutdown();
    if (nativeVulkanMode_) {
        uiTextures_.Clear();
        uiFont_.Release();
    }
    vulkanRtViewport_ = false;
    gameVulkanRtViewport_ = false;
    sceneRtInterop_.lastW = sceneRtInterop_.lastH = 0;
    gameRtInterop_.lastW  = gameRtInterop_.lastH  = 0;
    engineV2Status_ = "Vulkan GPU device lost (TDR) — switched back to OpenGL. Click 'Reinitialize RHI Device' in Settings -> Engine v2 to recover.";
    CSE_LOG_ERROR("Editor", engineV2Status_);
}
