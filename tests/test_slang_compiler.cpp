#include <gtest/gtest.h>
#include "Engine.h"

#include <cstring>
#include <string>

using namespace MyCoreEngine;

TEST(SlangCompiler, CompilesSingleSlangSourceToSpirvWgslAndGlslWithReflection) {
    ASSERT_TRUE(ShaderCompiler::IsAvailable());

    // 1. SPIR-V (Vulkan)
    const auto spv = ShaderCompiler::CompileFile(
        "Exported/Shaders/pbr_v2.slang", "vertexMain",
        ShaderStage::Vertex, ShaderBytecodeFormat::SPIRV);
    ASSERT_TRUE(spv.ok) << spv.diagnostics;
    ASSERT_GE(spv.bytecode.size(), 4u);
    uint32_t magic = 0;
    std::memcpy(&magic, spv.bytecode.data(), sizeof(magic));
    EXPECT_EQ(magic, 0x07230203u); // official Khronos SPIR-V magic number
    EXPECT_FALSE(spv.parameters.empty());

    // 2. HLSL (DX12 / DXC)
    const auto hlsl = ShaderCompiler::CompileFile(
        "Exported/Shaders/pbr_v2.slang", "fragmentMain",
        ShaderStage::Fragment, ShaderBytecodeFormat::HLSL);
    ASSERT_TRUE(hlsl.ok) << hlsl.diagnostics;
    const std::string hlslText(reinterpret_cast<const char*>(hlsl.bytecode.data()), hlsl.bytecode.size());
    EXPECT_NE(hlslText.find("SV_TARGET"), std::string::npos);

    // 3. GLSL (OpenGL fallback)
    const auto glsl = ShaderCompiler::CompileFile(
        "Exported/Shaders/pbr_v2.slang", "fragmentMain",
        ShaderStage::Fragment, ShaderBytecodeFormat::GLSL);
    ASSERT_TRUE(glsl.ok) << glsl.diagnostics;
    const std::string glslText(reinterpret_cast<const char*>(glsl.bytecode.data()), glsl.bytecode.size());
    EXPECT_NE(glslText.find("#version"), std::string::npos);
}

TEST(SlangCompiler, ReportsSyntaxErrorCleanlyWithoutCrashing) {
    ASSERT_TRUE(ShaderCompiler::IsAvailable());
    ShaderCompileRequest req;
    req.sourceName = "broken.slang";
    req.sourceCode = "this is not valid slang syntax {{{";
    req.entryPoint = "vertexMain";
    req.stage = ShaderStage::Vertex;
    req.target = ShaderBytecodeFormat::SPIRV;

    const auto res = ShaderCompiler::Compile(req);
    EXPECT_FALSE(res.ok);
    EXPECT_FALSE(res.diagnostics.empty());
}
