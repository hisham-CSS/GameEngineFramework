# ADR-024 — Engine v2: Multi-Renderer RHI (NVRHI + WebGPU), Slang Shaders, Hybrid C# (CoreCLR + NetWasm/Wasmtime), and Hardware Export Templates

**Status.** Accepted 2026-12-15 · Architecture agreed in `/grill-me` and approved for dependency integration; Phase 1, Phase 2.1, Phase 4.1, and Phase 6.1 foundations landed on `engine-v2/architecture`; Phase 2.2+ integration underway · §2.3 Lua retention superseded by [ADR-026](ADR-026-csharp-lone-scripting-language.md) (2026-12-24).

## 1. Context

Cat Splat Engine already isolates physics (`IPhysicsBackend`), audio (`IAudioBackend`), and scripting (`IScriptBackend`) behind strict static-library seams (`cse_add_isolated_backend`). Rendering, asset cooking, scripting breadth, and cross-hardware export were the remaining structural gaps preventing the framework from functioning as a complete, high-fidelity, ECS-based Unity-class engine while preserving `Games/UntitledFighter` as an isolated showcase title.

## 2. Decisions

1. **Multi-Renderer RHI (`IRHIBackend` + `RenderGraph`):**
   - Wrap **NVIDIA NVRHI** (MIT) in an isolated backend (`EngineRHINvrhi`) for **Vulkan 1.3 + DX12 + Hardware Ray Tracing** (`VK_KHR_acceleration_structure` / `VK_KHR_ray_query` / DXR 1.1).
   - Add an isolated **WebGPU backend** (`EngineRHIWebGPU` over Emscripten `emdawnwebgpu`) for Browser exports.
   - Keep `OpenGLRHIBackend` as the migration bridge and low-end fallback.
   - Pluggable Render Pipeline Assets: **Forward+ Raster** (URP-lite) and **Deferred + Hybrid Ray Tracing** (HDRP-lite: RT Shadows, RT Reflections, RTAO via inline `RayQuery`, scaling to ReSTIR GI + denoising).
2. **Unified Shader Pipeline (`Slang`):**
   - Standardize shader authoring on **Slang**, compiled offline by `AssetCooker` into SPIR-V (Vulkan + RT), DXIL (DX12 + RT), WGSL (WebGPU), and GLSL (OpenGL fallback), plus reflection metadata.
3. **Hybrid ECS-First C# Scripting (`CatSplat.SDK`):**
   - One flat C ABI (`Engine/src/script/ScriptCAbi.h`) + Roslyn Source Generator (`CatSplat.Generators`) emitting zero-reflection AOT-safe dispatch and Inspector field metadata.
   - **CoreCLR (`HostFXR`)** backend in the Editor for ~1s Roslyn hot-reload and full VS/Rider debugging.
   - **NetWasm / NativeAOT-LLVM → Wasmtime** (`.wasm`) backend for sandboxed, cross-platform Desktop and Steam Deck shipping/modding, and browser-native WASM execution on Web.
   - Retain Lua (`EngineScriptLua`) as an optional lightweight backend.
4. **Hardware Export Templates & Cooked `.pak` Pipeline:**
   - Prebuilt stripped `Player` runtime templates (zero ImGui, zero Assimp) for **Windows x64**, **Linux x64 / Steam Deck**, and **Web (WebGPU + WASM)**.
   - Editor Build compiles C# → `.wasm`, cooks hardware-specific assets (`.cmesh`, `.ctex`, `.cshader`) into `game.pak`, and stamps the template with no C++ compiler required (falling back to `BuildPipeline` CMake builds only when native C++ title libraries like `UntitledFighter` are linked).

## 3. Dependencies Pending Human Approval (`vcpkg.json` / `ThirdParty/`)

Per `CLAUDE.md`, none of the following have been added yet; approving this ADR authorizes adding them in isolated backend targets:
- **NVIDIA NVRHI** (`ThirdParty/nvrhi` pinned submodule, MIT) + Vulkan headers/loader (`vulkan-headers`, `vulkan-loader` or LunarG SDK).
- **Slang** (`shader-slang` prebuilt release or vcpkg port, Apache-2.0 w/ LLVM exception) linked into `AssetCooker` (and optional Editor live-compiler).
- **Wasmtime C API** (`wasmtime` release archive or vcpkg port, Apache-2.0) isolated inside `EngineScriptWasm`.
- **HostFXR / nethost** (.NET SDK headers, MIT) isolated inside `EngineScriptCoreClr` (Editor-only).
- **KTX-Software / Basis Universal** (`ktx` vcpkg port, Apache-2.0) in `AssetCooker` for hardware BC7/BC5/ASTC/BasisU block encoding inside `.ctex`/`.ktx2`.

## 4. Reversal Conditions

- **NVRHI:** Revisit and replace `EngineRHINvrhi` with a custom `volk` + `VMA` Vulkan 1.3 backend if NVRHI's CMake/Vulkan extension surface lags a required ray-tracing feature; `IRHIBackend` isolates the rewrite to one `.cpp` target.
- **Slang:** Revisit and switch to `DXC` + `SPIRV-Cross` if Slang WGSL/GLSL codegen fails on a required render pass.
- **Hybrid CoreCLR + NetWasm:** Drop CoreCLR if NativeAOT-LLVM incremental builds reach <2s with full source-level DWARF debugging in VS/Rider.
