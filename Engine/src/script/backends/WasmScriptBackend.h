#pragma once
// Wasmtime WebAssembly scripting backend behind IScriptBackend (ADR-024 Phase 4.3).
// Runs sandboxed .wasm modules (NetWasm / NativeAOT-LLVM C#, Rust, C++, or WAT)
// with per-instance linear memory isolation and fuel-metered infinite-loop guards.
// Completely SDK-free header: wasmtime.h is isolated inside EngineScriptWasm.

#include "../IScriptBackend.h"

#include <memory>

namespace MyCoreEngine {

    class ENGINE_API WasmScriptBackend final : public IScriptBackend {
    public:
        WasmScriptBackend();
        ~WasmScriptBackend() override;

        WasmScriptBackend(const WasmScriptBackend&) = delete;
        WasmScriptBackend& operator=(const WasmScriptBackend&) = delete;

        const char* name() const override { return "Wasm"; }
        const char* language() const override { return "WASM (Wasmtime/NetWasm)"; }

        bool initialize(const ScriptSettings& settings, IScriptHost* host) override;
        void shutdown() override;

        // `source` may be raw binary .wasm bytes ("\0asm...") or WAT text "(module ...)".
        ScriptId loadScript(const std::string& debugName,
                            const std::string& source,
                            ScriptError& err) override;
        void   destroyScript(ScriptId id) override;
        void   destroyAllScripts() override;
        size_t scriptCount() const override;

        bool hasCallback(ScriptId id, ScriptCallback cb) const override;

        bool callStart(ScriptId id, ScriptEntity self, ScriptError& err) override;
        bool callUpdate(ScriptId id, ScriptEntity self, float dt, ScriptError& err) override;
        bool callFixedUpdate(ScriptId id, ScriptEntity self, float fixedDt, ScriptError& err) override;
        bool callDestroy(ScriptId id, ScriptEntity self, ScriptError& err) override;
        bool callCollision(ScriptId id, ScriptEntity self,
                           const ScriptCollision& hit, ScriptError& err) override;

        bool supportsInstructionLimit() const override { return true; }
        bool supportsHotReload() const override { return true; }

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
