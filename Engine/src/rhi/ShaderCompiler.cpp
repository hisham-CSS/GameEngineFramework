#include "ShaderCompiler.h"
#include "../assets/VFS.h"

#include <fstream>
#include <sstream>

namespace MyCoreEngine {

    namespace detail {
        bool                SlangCompilerAvailable();
        ShaderCompileResult CompileWithSlang(const ShaderCompileRequest& req);
    }

    bool ShaderCompiler::IsAvailable() {
        return detail::SlangCompilerAvailable();
    }

    ShaderCompileResult ShaderCompiler::Compile(const ShaderCompileRequest& req) {
        return detail::CompileWithSlang(req);
    }

    ShaderCompileResult ShaderCompiler::CompileFile(const std::string& filePath,
                                                    const std::string& entryPoint,
                                                    ShaderStage stage,
                                                    ShaderBytecodeFormat target) {
        std::string sourceCode;
        std::ifstream in(filePath, std::ios::binary);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            sourceCode = ss.str();
        } else if (!VirtualFileSystem::Global().ReadText(filePath, sourceCode)) {
            ShaderCompileResult r;
            r.format = target;
            r.diagnostics = "Failed to open shader file: " + filePath;
            return r;
        }
        ShaderCompileRequest req;
        req.sourceName = filePath;
        req.sourceCode = std::move(sourceCode);
        req.entryPoint = entryPoint;
        req.stage = stage;
        req.target = target;
        return Compile(req);
    }

} // namespace MyCoreEngine
