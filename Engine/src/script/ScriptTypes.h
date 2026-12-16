#pragma once
// Shared vocabulary for the scripting seam. Nothing here knows about Lua,
// entt, or any particular language runtime.

#include <cstdint>
#include <string>

namespace MyCoreEngine {

    // Opaque handle to one loaded script INSTANCE (not one script file).
    // Two entities running the same .lua file get two ids and two isolated
    // global environments, so per-entity state cannot bleed across objects.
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
        // Directory searched for script files and `require`d modules.
        std::string scriptDirectory;

        // Optional default compiled game script assembly (e.g.
        // CatSplat.SampleScripts.dll) for managed backends such as CoreCLR.
        // Allows attaching scripts by bare class name ("SpinnerBehaviour") or
        // source filename ("NewBehaviour.cs") without a manual .csscript file.
        std::string defaultAssemblyPath;

        // Hard cap on VM instructions per callback; 0 disables the check.
        // This exists because a script is authored content that runs inside
        // the editor's frame loop: `while true do end` in a user's file would
        // otherwise hang the editor with no way out but the task manager.
        // With a limit, the offending script is aborted and disabled and the
        // editor keeps running.
        uint32_t instructionLimit = 2'000'000;

        // Wall-clock budget per callback, in milliseconds; 0 disables it. The
        // instruction limit alone cannot bound a script that wraps a runaway
        // loop in `pcall` AND loops around that: each instruction-limit abort
        // is a Lua error, and a Lua error cannot cross a `pcall`, so the inner
        // pcall swallows every abort and the outer loop retries forever. A
        // time budget closes that hole -- once it is blown, the sandbox's
        // pcall/xpcall re-raise instead of returning, so the abort escapes
        // past every pcall level. Generous by design (the instruction limit
        // already caps a callback at ~1-2ms of work): only a true runaway
        // reaches a budget measured in hundreds of milliseconds.
        uint32_t callbackDeadlineMs = 1000;

        // Expose the language's unrestricted libraries (io, os, package,
        // debug), AND the bytecode loaders (load/loadfile/dofile) and
        // coroutines. Off by default: a shipped game running downloaded
        // scripts should not hand them the filesystem, process control, or a
        // way to execute unverified bytecode. The editor may turn it on for
        // authoring convenience with trusted content.
        //
        // WHY the loaders are gated by this: Lua's `load` accepts BINARY
        // chunks, and Lua 5.4 does not verify bytecode ("maliciously crafted
        // binary chunks can crash the interpreter"). A single load(bytes)()
        // is a memory-corruption primitive, so it must not be reachable from
        // untrusted content even though io/os are already withheld.
        bool allowUnsafeLibraries = false;

        // Hard cap on TOTAL bytes the VM may allocate; 0 disables it. The
        // instruction limit counts VM instructions and so cannot see a single
        // C-library call like string.rep('x', 2^31) that allocates gigabytes
        // uninterrupted. A capping allocator turns that from a host OOM crash
        // into an ordinary (catchable, then reported) Lua error.
        size_t memoryLimitBytes = 256ull * 1024 * 1024;
    };

} // namespace MyCoreEngine
