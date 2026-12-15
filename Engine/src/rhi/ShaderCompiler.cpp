#include "ShaderCompiler.h"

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
        std::ifstream in(filePath, std::ios::binary);
        if (!in) {
            ShaderCompileResult r;
            r.format = target;
            r.diagnostics = "Failed to open shader file: " + filePath;
            return r;
        }
        std::ostringstream ss;
        ss << in.rdbuf();
        ShaderCompileRequest req;
        req.sourceName = filePath;
        req.sourceCode = ss.str();
        req.entryPoint = entryPoint;
        req.stage = stage;
        req.target = target;
        return Compile(req);
    }

} // namespace MyCoreEngine
