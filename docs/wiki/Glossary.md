# Glossary

Verified: 2026-12-21 @ 5a3a55d

Words this project uses in a particular way.

## Engine

| Term | Meaning |
|---|---|
| **Backend** | One implementation behind an engine interface, such as Jolt behind `IPhysicsBackend`. See [Backend seams](Backend-Seams.md). |
| **Bundle** | The folder a build produces: a player, its DLLs and its assets. |
| **Cook** | Convert a source asset into the engine's binary form ahead of time. |
| **CSM** | Cascaded shadow maps. Several shadow maps for the sun, sharper near the camera. |
| **BLAS, TLAS** | Bottom-level and top-level acceleration structures. The Vulkan ray tracer builds one BLAS per mesh and one TLAS for the scene. |
| **Exported** | The asset root folder a program reads at run time. |
| **Fixed tick** | The constant-rate update used for physics and gameplay. 60 per second by default. |
| **Host** | A program that runs scenes: the editor or a player. |
| **IBL** | Image-based lighting. Ambient light taken from an environment image. |
| **RHI** | Rendering hardware interface: the layer over Vulkan, OpenGL and WebGPU. |
| **Scene swap** | Replacing the running scene. It is requested at any time and happens at a frame boundary. |
| **Seam** | A deliberate interface between two parts so that either can be replaced. |
| **Slang** | The shader language used by the Vulkan path. |
| **Staging** | Copying assets and DLLs next to the executables during a build. |
| **Title** | A game built on the engine, under `Games/`. |
| **vtable (script)** | The struct of C function pointers through which C# and WASM scripts call the engine. |

## Fighting game

| Term | Meaning |
|---|---|
| **Cancel** | Starting a move before the previous one has finished. |
| **Certificate** | The prover's evidence that a character's combos must end. |
| **Desync** | Two machines disagreeing about the match state. The match is aborted and a report is written. |
| **Exhibit** | One row of the cooked catalogue: a character variant and its verdict. |
| **Golden hash** | The expected result of a fixed match, checked on every toolchain. |
| **Hitstop** | A short freeze of both fighters when a hit lands. |
| **Hitstun, blockstun** | How long a fighter cannot act after being hit, or after blocking. |
| **Juggle** | Hitting an airborne opponent. A budget limits it. |
| **Kernel** | The integer-only simulation in `Games/UntitledFighter/Kernel/`. |
| **Loss ledger** | The table that records which authored fields reach the kernel exactly, approximately or not at all. |
| **Opening** | How a combo starts: neutral, counter-hit or air. The prover gives one verdict for each. |
| **Rollback** | Returning to an earlier state when a late input arrives, then simulating forward again. |
| **Sub-unit** | The kernel's length unit. 256 to a pixel. |
| **Witness** | The concrete move sequence behind a verdict, which the game can perform. |

## Documentation

| Term | Meaning |
|---|---|
| **ADR** | Architecture decision record. Frozen once accepted. |
| **Gate** | A script that fails the build. |
| **Living document** | One that must stay true, and carries a `Verified:` line. |
| **WP** | Work package: one line in the roadmap, with a "Done when". |
