#include "ShaderCompiler.h"

#include <cstring>
#include <fstream>
#include <sstream>

#ifdef CSE_WITH_SLANG
#include <slang.h>
#include <slang-com-ptr.h>
#endif

namespace MyCoreEngine::detail {

    bool SlangCompilerAvailable() {
#ifdef CSE_WITH_SLANG
        return true;
#else
        return false;
#endif
    }

    ShaderCompileResult CompileWithSlang(const ShaderCompileRequest& req) {
        ShaderCompileResult result;
        result.format = req.target;

#ifndef CSE_WITH_SLANG
        result.diagnostics = "Slang shader compiler is not enabled in this build (CSE_WITH_SLANG off).";
        return result;
#else
        Slang::ComPtr<slang::IGlobalSession> globalSession;
        if (SLANG_FAILED(slang::createGlobalSession(globalSession.writeRef())) || !globalSession) {
            result.diagnostics = "slang::createGlobalSession failed";
            return result;
        }

        slang::TargetDesc targetDesc{};
        switch (req.target) {
        case ShaderBytecodeFormat::SPIRV:
            targetDesc.format = SLANG_SPIRV;
            targetDesc.profile = globalSession->findProfile("spirv_1_5");
            targetDesc.flags = SLANG_TARGET_FLAG_GENERATE_SPIRV_DIRECTLY;
            break;
        case ShaderBytecodeFormat::GLSL:
            targetDesc.format = SLANG_GLSL;
            targetDesc.profile = globalSession->findProfile("glsl_450");
            break;
        case ShaderBytecodeFormat::WGSL:
            // Slang 2024.11 does not yet expose SLANG_WGSL; upgrade shader-slang
            // to >= 2024.14 (or transpile SPIR-V -> WGSL via Tint/Naga) for WebGPU.
            result.diagnostics = "WGSL target requires Slang >= 2024.14 (installed: 2024.11)";
            return result;
        case ShaderBytecodeFormat::HLSL:
            targetDesc.format = SLANG_HLSL;
            targetDesc.profile = globalSession->findProfile("sm_6_5");
            break;
        case ShaderBytecodeFormat::DXIL:
            targetDesc.format = SLANG_DXIL;
            targetDesc.profile = globalSession->findProfile("sm_6_5");
            break;
        }

        std::vector<const char*> searchPtrs;
        searchPtrs.reserve(req.searchPaths.size());
        for (const auto& sp : req.searchPaths) searchPtrs.push_back(sp.c_str());

        std::vector<slang::PreprocessorMacroDesc> macros;
        macros.reserve(req.defines.size());
        for (const auto& kv : req.defines) {
            macros.push_back({ kv.first.c_str(), kv.second.c_str() });
        }

        slang::SessionDesc sessionDesc{};
        sessionDesc.targets = &targetDesc;
        sessionDesc.targetCount = 1;
        sessionDesc.searchPaths = searchPtrs.empty() ? nullptr : searchPtrs.data();
        sessionDesc.searchPathCount = static_cast<SlangInt>(searchPtrs.size());
        sessionDesc.preprocessorMacros = macros.empty() ? nullptr : macros.data();
        sessionDesc.preprocessorMacroCount = static_cast<SlangInt>(macros.size());

        Slang::ComPtr<slang::ISession> session;
        if (SLANG_FAILED(globalSession->createSession(sessionDesc, session.writeRef())) || !session) {
            result.diagnostics = "slang::createSession failed";
            return result;
        }

        auto appendDiag = [&](slang::IBlob* blob) {
            if (blob && blob->getBufferSize() > 0) {
                if (!result.diagnostics.empty()) result.diagnostics += "\n";
                result.diagnostics.append(static_cast<const char*>(blob->getBufferPointer()),
                                          blob->getBufferSize());
            }
        };

        Slang::ComPtr<slang::IBlob> diag;
        slang::IModule* module = session->loadModuleFromSourceString(
            "cse_module",
            req.sourceName.c_str(),
            req.sourceCode.c_str(),
            diag.writeRef());
        appendDiag(diag.get());
        if (!module) {
            return result;
        }

        SlangStage slangStage = SLANG_STAGE_VERTEX;
        switch (req.stage) {
        case ShaderStage::Vertex:     slangStage = SLANG_STAGE_VERTEX; break;
        case ShaderStage::Fragment:   slangStage = SLANG_STAGE_FRAGMENT; break;
        case ShaderStage::Compute:    slangStage = SLANG_STAGE_COMPUTE; break;
        case ShaderStage::RayGen:     slangStage = SLANG_STAGE_RAY_GENERATION; break;
        case ShaderStage::ClosestHit: slangStage = SLANG_STAGE_CLOSEST_HIT; break;
        case ShaderStage::Miss:       slangStage = SLANG_STAGE_MISS; break;
        case ShaderStage::AnyHit:     slangStage = SLANG_STAGE_ANY_HIT; break;
        }

        Slang::ComPtr<slang::IEntryPoint> entryPoint;
        diag = nullptr;
        if (SLANG_FAILED(module->findAndCheckEntryPoint(req.entryPoint.c_str(), slangStage,
                                                        entryPoint.writeRef(), diag.writeRef())) ||
            !entryPoint) {
            appendDiag(diag.get());
            if (result.diagnostics.empty()) {
                result.diagnostics = "Entry point not found: " + req.entryPoint;
            }
            return result;
        }
        appendDiag(diag.get());

        slang::IComponentType* components[] = { module, entryPoint.get() };
        Slang::ComPtr<slang::IComponentType> program;
        diag = nullptr;
        if (SLANG_FAILED(session->createCompositeComponentType(components, 2, program.writeRef(),
                                                               diag.writeRef())) ||
            !program) {
            appendDiag(diag.get());
            return result;
        }
        appendDiag(diag.get());

        Slang::ComPtr<slang::IComponentType> linked;
        diag = nullptr;
        if (SLANG_FAILED(program->link(linked.writeRef(), diag.writeRef())) || !linked) {
            appendDiag(diag.get());
            return result;
        }
        appendDiag(diag.get());

        // Extract top-level parameter reflection
        if (slang::ProgramLayout* layout = linked->getLayout(0)) {
            const unsigned paramCount = layout->getParameterCount();
            for (unsigned i = 0; i < paramCount; ++i) {
                slang::VariableLayoutReflection* param = layout->getParameterByIndex(i);
                if (!param) continue;
                ShaderParamReflection pr;
                pr.name = param->getName() ? param->getName() : "";
                pr.binding = static_cast<uint32_t>(param->getBindingIndex());
                pr.space = static_cast<uint32_t>(param->getBindingSpace());
                result.parameters.push_back(std::move(pr));
            }
        }

        Slang::ComPtr<slang::IBlob> code;
        diag = nullptr;
        if (SLANG_FAILED(linked->getEntryPointCode(0, 0, code.writeRef(), diag.writeRef())) ||
            !code || code->getBufferSize() == 0) {
            appendDiag(diag.get());
            if (result.diagnostics.empty()) {
                result.diagnostics = "Slang emitted empty bytecode";
            }
            return result;
        }
        appendDiag(diag.get());

        const auto* ptr = static_cast<const uint8_t*>(code->getBufferPointer());
        result.bytecode.assign(ptr, ptr + code->getBufferSize());
        result.ok = true;
        return result;
#endif
    }

} // namespace MyCoreEngine::detail
