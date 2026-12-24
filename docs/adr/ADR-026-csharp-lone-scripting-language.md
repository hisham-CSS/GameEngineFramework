# ADR-026 — C# is the lone authored scripting language; Lua is removed

**Status.** Accepted 2026-12-24 · Approved by the author; amends [ADR-024](ADR-024-engine-v2-architecture.md) §2.3 (Lua retention) and authorizes removing `sol2` and `lua[cpp]` from `vcpkg.json`.

## 1. Context

[ADR-024](ADR-024-engine-v2-architecture.md) added C# scripting via CoreCLR (`CatSplat.SDK` + Roslyn source generation) and an optional Wasmtime backend for future NetWasm shipping, while retaining the older Lua 5.4 + sol2 backend (`EngineScriptLua`) as an optional lightweight language.

In practice, keeping Lua alongside C# carries ongoing maintenance cost with zero active users:

- **Zero scenes use Lua.** The shipped platformer demo (`Editor/src/Exported/scene.json`), all three Cat Splat Hub project templates, and `Editor/src/Exported/project.json` use C#. The entire Lua content footprint is two unreferenced example files (`spinner.lua`, `bouncer.lua`).
- **Two parallel surfaces drift.** Every new engine capability exposed to scripts (ECS creation/destruction, prefabs, reflected component properties, animation state machine, Inspector `[SerializeField]` reflection) landed on C# only, leaving Lua permanently behind while `DefaultScriptBackendName()` still returned `"Lua"` and the Editor/Hub UI still offered `.lua` file creation and backend switching.
- **Disproportionate build and packaging friction.** `vcpkg.json` pulls `sol2` and `lua[cpp]`, and vcpkg's applocal deployment fails to match the `+` characters in `lua-c++.dll`, forcing custom `POST_BUILD` and `install()` workarounds in `Engine/CMakeLists.txt`.
- **Lua is already forbidden from the fighting-game simulation** ([ARCHITECTURE.md](../ARCHITECTURE.md) D7) because non-string table keys hash by address and cannot be made cross-platform deterministic.

## 2. Decision

1. **Remove `LuaScriptBackend` and its dependencies.**
   - Delete `Engine/src/script/backends/LuaScriptBackend.{h,cpp}`, `CSE_ENABLE_LUA` / `CSE_WITH_LUA` / `EngineScriptLua`, and the `lua-c++.dll` staging/install workaround from `Engine/CMakeLists.txt`.
   - Remove `sol2` and `lua[cpp]` from `vcpkg.json`.
   - Delete the unreferenced `Editor/src/Exported/Scripts/{spinner,bouncer}.lua` samples and remove `.lua` creation, badges, and picker entries from `Editor/` and `Launcher/`.
   - Remove the Lua-only `ScriptSettings` fields (`callbackDeadlineMs`, `allowUnsafeLibraries`, `memoryLimitBytes`) and remove `ScriptingRuntimeMode::Lua` (keeping `CSharpCoreClr = 4` explicitly and upgrading legacy JSON value `3` to `CSharpCoreClr` on load).
2. **Make C# the sole authored scripting language and default backend.**
   - `DefaultScriptBackendName()` returns `"CSharp"` whenever `CSE_WITH_CORECLR` is compiled in, falling back to `"Null"` when built without .NET host headers.
3. **Keep the `IScriptBackend` seam, `Null`, and dormant `Wasm`.**
   - `NullScriptBackend` stays as the dependency-free fallback so minimal builds and headless tests always have a valid scripting subsystem.
   - `WasmScriptBackend` (Wasmtime) stays behind `IScriptBackend` as a dormant **runtime** target for future C#-to-WASM (NetWasm) shipping and sandboxed modding (still tracked under ROADMAP EV2.13), not as a second authored scripting language.
4. **Preserve every generic `ScriptWorld` test invariant.**
   - Engine-side invariants previously tested only through Lua in `tests/test_scripting.cpp` (entity-index execution order, mid-session enable running `OnStart` first, disabled scripts skipping `OnCollision`, fixed-tick latched input presses, unbound-action warn-once, path traversal rejection, runtime error isolation) move onto an in-process mock `IScriptBackend` so coverage runs unconditionally on every platform and configuration.

## 3. Trade-offs

- **No untrusted-script sandbox in C# yet.** Lua's instruction/time/memory sandbox disappears with Lua. C# scripts under CoreCLR run as trusted native-process .NET code with no infinite-loop kill switch. Sandboxed third-party mods remain the job of the Wasmtime/NetWasm runtime path (ADR-024) if and when that pipeline is completed.
- **Builds without .NET fall back to `Null`.** A developer compiling the engine without the .NET 10 SDK gets a working engine whose `ScriptWorld` defaults to `"Null"`.

## 4. Reversal Conditions

- A concrete product requirement calls for an embedded zero-SDK interpreted language (for example, live non-compiled modding on a platform where neither CoreCLR nor AOT-to-WASM is viable). Because `IScriptBackend` and `ScriptBackendRegistry` remain intact, re-adding a scripting backend is isolated to one static library and one registry entry.
