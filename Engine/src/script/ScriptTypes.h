#pragma once
// Shared vocabulary for the scripting seam. Nothing here knows about CoreCLR,
// Wasmtime, entt, or any particular language runtime.

#include <cstdint>
#include <string>

namespace MyCoreEngine {

    // Opaque handle to one loaded script INSTANCE (not one script file).
    // Two entities running the same script class get two ids and isolated
    // per-entity instances, so per-entity state cannot bleed across objects.
    enum class ScriptId : uint64_t { Invalid = 0 };

    inline bool IsValid(ScriptId id) { return id != ScriptId::Invalid; }

    // An entity as seen from inside a script. Deliberately a plain integer:
    // backends must never include entt, exactly as physics backends never see
    // entt::entity. ScriptWorld converts at the boundary.
    using ScriptEntity = uint64_t;
    inline constexpr ScriptEntity kInvalidScriptEntity = ~uint64_t(0);

    // A script failure. Reported across the seam as a value, never thrown:
    // an exception escaping a script callback would have to unwind through
    // the language runtime's own C frames, which is not portable.
    struct ScriptError {
        std::string message;  // includes chunk name + line when the backend can supply it
        int  line = -1;       // -1 when unknown
        bool ok() const { return message.empty(); }
    };

    // Inspector-visible field descriptor reported by a script backend (e.g. C#
    // [SerializeField] emitted via Roslyn source generation).
    struct ScriptFieldDesc {
        std::string name;
        std::string displayName;
        std::string type; // "float" | "bool" | "int"
        float       minVal = 0.0f;
        float       maxVal = 0.0f;
    };

    // Reflected script component type exposed by a managed/AOT backend (e.g.
    // C# [ScriptComponent] classes discovered via Roslyn ModuleInitializer) so
    // the Editor's Add Component menu can list every user script automatically.
    struct ScriptTypeDesc {
        std::string fullName;
        std::string shortName;
        std::string displayName;
    };

    struct ScriptSettings {
        // Directory searched for script files.
        std::string scriptDirectory;

        // Optional default compiled game script assembly (e.g.
        // GameScripts.dll or CatSplat.SampleScripts.dll) for CoreCLR.
        // Allows attaching scripts by bare class name ("SpinnerBehaviour") or
        // source filename ("SpinnerBehaviour.cs") without a manual .csscript file.
        std::string defaultAssemblyPath;

        // Hard cap on VM instructions / fuel per callback for sandboxed
        // runtimes such as Wasmtime; 0 disables the check.
        uint32_t instructionLimit = 2'000'000;
    };

} // namespace MyCoreEngine
