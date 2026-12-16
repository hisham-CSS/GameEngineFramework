#pragma once
// CoreCLR (HostFXR) C# scripting backend behind IScriptBackend (ADR-024 Phase 4.3).
// Completely SDK-free header: nethost/hostfxr/coreclr_delegates are isolated
// inside EngineScriptCoreClr (CoreClrScriptBackend.cpp).

#include "../IScriptBackend.h"

#include <memory>

namespace MyCoreEngine {

    class ENGINE_API CoreClrScriptBackend final : public IScriptBackend {
    public:
        CoreClrScriptBackend();
        ~CoreClrScriptBackend() override;

        CoreClrScriptBackend(const CoreClrScriptBackend&) = delete;
        CoreClrScriptBackend& operator=(const CoreClrScriptBackend&) = delete;

        const char* name() const override { return "CSharp"; }
        const char* language() const override { return "C# (CoreCLR)"; }

        bool initialize(const ScriptSettings& settings, IScriptHost* host) override;
        void shutdown() override;

        // `source` may be either:
        //   1. Key-value lines:
        //        assembly=<path/to/MyGame.Scripts.dll>
        //        type=<Namespace.ClassName>
        //   2. Single-line "<path/to/MyGame.Scripts.dll>::<Namespace.ClassName>"
        //   3. If `source` omits assembly, `debugName` is checked for "<dll>::<type>".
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

        bool supportsHotReload() const override { return true; }
        bool acceptsUnresolvedPath() const override { return true; }
        void onReload() override;

        std::vector<ScriptTypeDesc>  listRegisteredTypes() const override;
        std::vector<ScriptFieldDesc> getFields(ScriptId id) const override;
        bool getFloatField(ScriptId id, const std::string& field, float& out) const override;
        bool setFloatField(ScriptId id, const std::string& field, float value) override;
        bool getBoolField(ScriptId id, const std::string& field, bool& out) const override;
        bool setBoolField(ScriptId id, const std::string& field, bool value) override;
        bool getIntField(ScriptId id, const std::string& field, int& out) const override;
        bool setIntField(ScriptId id, const std::string& field, int value) override;
        bool getVec3Field(ScriptId id, const std::string& field, float out[3]) const override;
        bool setVec3Field(ScriptId id, const std::string& field, const float value[3]) override;
        bool getColorField(ScriptId id, const std::string& field, float out[4]) const override;
        bool setColorField(ScriptId id, const std::string& field, const float value[4]) override;
        bool getStringField(ScriptId id, const std::string& field, std::string& out) const override;
        bool setStringField(ScriptId id, const std::string& field, const std::string& value) override;

        // Diagnostic helper for tests / editor status panels.
        int registeredFactoryCount() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl_;
    };

} // namespace MyCoreEngine
