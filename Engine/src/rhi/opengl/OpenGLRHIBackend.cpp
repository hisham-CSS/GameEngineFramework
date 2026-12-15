#include "OpenGLRHIBackend.h"

#include "../../core/GLInit.h"
#include "../../core/Log.h"

#include <glad/glad.h>

#include <unordered_map>

namespace MyCoreEngine {

    namespace {
        struct GLFormatInfo {
            GLenum internalFormat = GL_RGBA8;
            GLenum format = GL_RGBA;
            GLenum type = GL_UNSIGNED_BYTE;
        };

        GLFormatInfo toGLFormat(TextureFormat f) {
            switch (f) {
            case TextureFormat::RGBA8_UNORM: return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE };
            case TextureFormat::RGBA8_SRGB:  return { GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE };
            case TextureFormat::RGBA16F:     return { GL_RGBA16F, GL_RGBA, GL_FLOAT };
            case TextureFormat::RGBA32F:     return { GL_RGBA32F, GL_RGBA, GL_FLOAT };
            case TextureFormat::R8_UNORM:    return { GL_R8, GL_RED, GL_UNSIGNED_BYTE };
            case TextureFormat::DEPTH24:     return { GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT };
            case TextureFormat::DEPTH32F:    return { GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT };
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB:
            case TextureFormat::BC5_UNORM:
                // Software fallback to RGBA8 when GL compressed upload isn't supplied
                return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE };
            }
            return { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE };
        }

        GLenum toGLBufferTarget(uint32_t usageFlags) {
            if (usageFlags & static_cast<uint32_t>(BufferUsage::Index))   return GL_ELEMENT_ARRAY_BUFFER;
            if (usageFlags & static_cast<uint32_t>(BufferUsage::Uniform)) return GL_UNIFORM_BUFFER;
            return GL_ARRAY_BUFFER;
        }
    } // namespace

    struct OpenGLRHIBackend::Impl {
        struct GLBufferRec {
            GLuint      id = 0;
            GLenum      target = GL_ARRAY_BUFFER;
            std::size_t sizeBytes = 0;
        };
        struct GLTexRec {
            GLuint id = 0;
            GLenum target = GL_TEXTURE_2D;
        };
        struct GLShaderRec {
            GLuint id = 0;
        };
        struct GLRenderTargetRec {
            GLuint           fbo = 0;
            RHITextureHandle colorTex{};
            RHITextureHandle depthTex{};
        };

        bool initialized = false;
        RHICapabilities caps{};
        uint64_t nextId = 1;
        std::unordered_map<uint64_t, GLBufferRec>       buffers;
        std::unordered_map<uint64_t, GLTexRec>          textures;
        std::unordered_map<uint64_t, GLShaderRec>       shaders;
        std::unordered_map<uint64_t, GLRenderTargetRec> renderTargets;
    };

    OpenGLRHIBackend::OpenGLRHIBackend() : impl_(std::make_unique<Impl>()) {}
    OpenGLRHIBackend::~OpenGLRHIBackend() { Shutdown(); }

    bool OpenGLRHIBackend::Initialize() {
        if (impl_->initialized) return true;
        if (!EnsureGLADLoaded()) {
            CSE_LOG_ERROR("RHI", "OpenGLRHIBackend::Initialize failed: no active GL context / GLAD");
            return false;
        }
        impl_->caps.api = GraphicsAPI::OpenGL;
        const char* rendererStr = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        impl_->caps.deviceName = rendererStr ? rendererStr : "OpenGL 3.3 Device";
        GLint maxTex = 4096;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTex);
        impl_->caps.maxTextureSize = static_cast<uint32_t>(maxTex > 0 ? maxTex : 4096);
        impl_->caps.supportsCompute = false;
        impl_->caps.supportsBindless = false;
        impl_->caps.supportsRayQuery = false;
        impl_->caps.supportsRayTracingPipeline = false;
        impl_->caps.supportsMeshShaders = false;
        impl_->caps.supportsTimestamps = false;
        impl_->initialized = true;
        return true;
    }

    void OpenGLRHIBackend::Shutdown() {
        if (!impl_ || !impl_->initialized) return;
        for (const auto& [_, rt] : impl_->renderTargets) {
            if (rt.fbo) glDeleteFramebuffers(1, &rt.fbo);
        }
        impl_->renderTargets.clear();
        for (const auto& [_, s] : impl_->shaders) {
            if (s.id) glDeleteShader(s.id);
        }
        impl_->shaders.clear();
        for (const auto& [_, t] : impl_->textures) {
            if (t.id) glDeleteTextures(1, &t.id);
        }
        impl_->textures.clear();
        for (const auto& [_, b] : impl_->buffers) {
            if (b.id) glDeleteBuffers(1, &b.id);
        }
        impl_->buffers.clear();
        impl_->initialized = false;
    }

    bool OpenGLRHIBackend::IsInitialized() const { return impl_->initialized; }
    const RHICapabilities& OpenGLRHIBackend::Capabilities() const { return impl_->caps; }

    RHIBufferHandle OpenGLRHIBackend::CreateBuffer(const RHIBufferDesc& desc) {
        if (!impl_->initialized || desc.sizeBytes == 0) return {};
        GLuint id = 0;
        glGenBuffers(1, &id);
        if (id == 0) return {};
        const GLenum target = toGLBufferTarget(desc.usageFlags);
        glBindBuffer(target, id);
        glBufferData(target, static_cast<GLsizeiptr>(desc.sizeBytes), desc.initialData,
                     desc.dynamic ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
        glBindBuffer(target, 0);

        const uint64_t handle = impl_->nextId++;
        impl_->buffers.emplace(handle, Impl::GLBufferRec{ id, target, desc.sizeBytes });
        return RHIBufferHandle{ handle };
    }

    void OpenGLRHIBackend::DestroyBuffer(RHIBufferHandle handle) {
        auto it = impl_->buffers.find(handle.id);
        if (it == impl_->buffers.end()) return;
        if (it->second.id) glDeleteBuffers(1, &it->second.id);
        impl_->buffers.erase(it);
    }

    bool OpenGLRHIBackend::UpdateBuffer(RHIBufferHandle handle, std::size_t offsetBytes,
                                        const void* data, std::size_t sizeBytes) {
        auto it = impl_->buffers.find(handle.id);
        if (it == impl_->buffers.end() || !data) return false;
        if (offsetBytes + sizeBytes > it->second.sizeBytes) return false;
        glBindBuffer(it->second.target, it->second.id);
        glBufferSubData(it->second.target, static_cast<GLintptr>(offsetBytes),
                        static_cast<GLsizeiptr>(sizeBytes), data);
        glBindBuffer(it->second.target, 0);
        return true;
    }

    RHITextureHandle OpenGLRHIBackend::CreateTexture(const RHITextureDesc& desc) {
        if (!impl_->initialized || desc.width == 0 || desc.height == 0) return {};
        GLuint id = 0;
        glGenTextures(1, &id);
        if (id == 0) return {};

        const GLFormatInfo fmt = toGLFormat(desc.format);
        const GLenum target = (desc.dimension == TextureDimension::TexCube)
            ? GL_TEXTURE_CUBE_MAP
            : (desc.dimension == TextureDimension::Tex2DArray ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D);

        glBindTexture(target, id);
        if (target == GL_TEXTURE_2D) {
            glTexImage2D(GL_TEXTURE_2D, 0, static_cast<GLint>(fmt.internalFormat),
                         static_cast<GLsizei>(desc.width), static_cast<GLsizei>(desc.height),
                         0, fmt.format, fmt.type, desc.initialData);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                            desc.mipLevels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            if (desc.mipLevels > 1 && desc.initialData) {
                glGenerateMipmap(GL_TEXTURE_2D);
            }
        }
        glBindTexture(target, 0);

        const uint64_t handle = impl_->nextId++;
        impl_->textures.emplace(handle, Impl::GLTexRec{ id, target });
        return RHITextureHandle{ handle };
    }

    void OpenGLRHIBackend::DestroyTexture(RHITextureHandle handle) {
        auto it = impl_->textures.find(handle.id);
        if (it == impl_->textures.end()) return;
        if (it->second.id) glDeleteTextures(1, &it->second.id);
        impl_->textures.erase(it);
    }

    RHIShaderHandle OpenGLRHIBackend::CreateShader(const RHIShaderDesc& desc) {
        if (!impl_->initialized || desc.bytecode.empty() || desc.format != ShaderBytecodeFormat::GLSL) {
            return {};
        }
        GLenum glStage = 0;
        switch (desc.stage) {
        case ShaderStage::Vertex:   glStage = GL_VERTEX_SHADER; break;
        case ShaderStage::Fragment: glStage = GL_FRAGMENT_SHADER; break;
        case ShaderStage::Compute:
        case ShaderStage::RayGen:
        case ShaderStage::ClosestHit:
        case ShaderStage::Miss:
        case ShaderStage::AnyHit:
            return {}; // unsupported on GL 3.3 Core
        }
        GLuint sh = glCreateShader(glStage);
        if (sh == 0) return {};
        const char* src = reinterpret_cast<const char*>(desc.bytecode.data());
        const GLint len = static_cast<GLint>(desc.bytecode.size());
        glShaderSource(sh, 1, &src, &len);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[512]{};
            glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
            CSE_LOG_ERROR("RHI", std::string("GL shader compile failed: ") + log);
            glDeleteShader(sh);
            return {};
        }
        const uint64_t handle = impl_->nextId++;
        impl_->shaders.emplace(handle, Impl::GLShaderRec{ sh });
        return RHIShaderHandle{ handle };
    }

    void OpenGLRHIBackend::DestroyShader(RHIShaderHandle handle) {
        auto it = impl_->shaders.find(handle.id);
        if (it == impl_->shaders.end()) return;
        if (it->second.id) glDeleteShader(it->second.id);
        impl_->shaders.erase(it);
    }

    RHIRenderTargetHandle OpenGLRHIBackend::CreateRenderTarget(const RHIRenderTargetDesc& desc) {
        if (!impl_->initialized || desc.width == 0 || desc.height == 0) return {};

        RHITextureDesc cdesc;
        cdesc.width = desc.width;
        cdesc.height = desc.height;
        cdesc.format = desc.colorFormat;
        cdesc.renderTarget = true;
        const RHITextureHandle colorTex = CreateTexture(cdesc);
        if (!colorTex.IsValid()) return {};

        RHITextureHandle depthTex{};
        if (desc.withDepth) {
            RHITextureDesc ddesc;
            ddesc.width = desc.width;
            ddesc.height = desc.height;
            ddesc.format = desc.depthFormat;
            ddesc.renderTarget = true;
            depthTex = CreateTexture(ddesc);
        }

        GLuint fbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               static_cast<GLuint>(NativeTextureHandle(colorTex)), 0);
        if (depthTex.IsValid()) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D,
                                   static_cast<GLuint>(NativeTextureHandle(depthTex)), 0);
        }
        const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            glDeleteFramebuffers(1, &fbo);
            DestroyTexture(colorTex);
            if (depthTex.IsValid()) DestroyTexture(depthTex);
            return {};
        }

        const uint64_t handle = impl_->nextId++;
        impl_->renderTargets.emplace(handle, Impl::GLRenderTargetRec{ fbo, colorTex, depthTex });
        return RHIRenderTargetHandle{ handle };
    }

    void OpenGLRHIBackend::DestroyRenderTarget(RHIRenderTargetHandle handle) {
        auto it = impl_->renderTargets.find(handle.id);
        if (it == impl_->renderTargets.end()) return;
        const auto rec = it->second;
        impl_->renderTargets.erase(it);
        if (rec.fbo) glDeleteFramebuffers(1, &rec.fbo);
        if (rec.colorTex.IsValid()) DestroyTexture(rec.colorTex);
        if (rec.depthTex.IsValid()) DestroyTexture(rec.depthTex);
    }

    RHITextureHandle OpenGLRHIBackend::GetRenderTargetColorTexture(RHIRenderTargetHandle rt) const {
        auto it = impl_->renderTargets.find(rt.id);
        return (it != impl_->renderTargets.end()) ? it->second.colorTex : RHITextureHandle{};
    }

    RHITextureHandle OpenGLRHIBackend::GetRenderTargetDepthTexture(RHIRenderTargetHandle rt) const {
        auto it = impl_->renderTargets.find(rt.id);
        return (it != impl_->renderTargets.end()) ? it->second.depthTex : RHITextureHandle{};
    }

    std::size_t OpenGLRHIBackend::LiveResourceCount() const {
        return impl_->buffers.size() + impl_->textures.size() +
               impl_->shaders.size() + impl_->renderTargets.size();
    }

    uint64_t OpenGLRHIBackend::NativeTextureHandle(RHITextureHandle handle) const {
        auto it = impl_->textures.find(handle.id);
        return (it != impl_->textures.end()) ? static_cast<uint64_t>(it->second.id) : 0;
    }

} // namespace MyCoreEngine
