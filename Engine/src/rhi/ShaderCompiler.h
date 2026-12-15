#pragma once
// Multi-target Slang shader compiler seam.
//
// Compiles a single .slang source module into SPIR-V (Vulkan + RT), DXIL
// (DX12 + RT), WGSL (WebGPU), or GLSL (OpenGL fallback), and extracts shader
// reflection metadata (uniform buffers, textures, samplers, bindings).
//
// Zero Slang SDK headers appear here: libslang is isolated inside
// EngineShaderSlang so consumers never see slang.h.

#include "../core/Core.h"
#include "RHITypes.h"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace MyCoreEngine {

    struct ENGINE_API ShaderCompileRequest {
        std::string          sourceName = "shader.slang";
        std::string          sourceCode;
        std::string          entryPoint = "main";
        ShaderStage          stage  = ShaderStage::Vertex;
        ShaderBytecodeFormat target = ShaderBytecodeFormat::SPIRV;
        std::vector<std::string> searchPaths;
        std::vector<std::pair<std::string, std::string>> defines;
    };

    struct ENGINE_API ShaderParamReflection {
        std::string name;
        uint32_t    binding = 0;
        uint32_t    space   = 0;
    };

    struct ENGINE_API ShaderCompileResult {
        bool                               ok = false;
        ShaderBytecodeFormat               format = ShaderBytecodeFormat::SPIRV;
        std::vector<uint8_t>               bytecode;
        std::string                        diagnostics;
        std::vector<ShaderParamReflection> parameters;
    };

    class ENGINE_API ShaderCompiler {
    public:
        static bool IsAvailable();
        static ShaderCompileResult Compile(const ShaderCompileRequest& req);
        static ShaderCompileResult CompileFile(const std::string& filePath,
                                               const std::string& entryPoint,
                                               ShaderStage stage,
                                               ShaderBytecodeFormat target);
    };

} // namespace MyCoreEngine
