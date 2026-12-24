# Recipes

Verified: 2026-12-21 @ 5a3a55d

Step-by-step instructions for the changes contributors make most. Each one lists every place that must change together, because most of them fail silently when one is missed.

## Add a component

Register it with the `ComponentRegistry` and you get scene saving, undo, prefab overrides and an Inspector section without writing any of them.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    S["struct Health"] --> B["ComponentBuilder"]
    B --> R["ComponentRegistry"]
    R --> Ser["scene.json<br/>under 'reflected'"]
    R --> Und["undo and redo"]
    R --> Ins["Inspector section"]
    R --> Pre["prefab overrides"]
    R --> Scr["script property access"]
```

```c++
struct Health { float current = 100.0f; float max = 100.0f; };

// Once, at start-up, in both the editor and the player.
MyCoreEngine::ComponentBuilder<Health>("Health", "Health", "Gameplay")
    .Field("current", "Current", &Health::current, MyCoreEngine::FieldType::Float, 0.f, 1000.f, 1.f)
    .Field("max",     "Max",     &Health::max,     MyCoreEngine::FieldType::Float, 1.f, 1000.f, 1.f)
    .Register();
```

- **Leave `builtinHandled` at its default, `false`.** The components the engine ships set it to `true`, which means hand-written code saves them and the generic path skips them. A new component marked `true` is never saved.
- **Register in every host that loads the scene.** A scene that names a component nobody registered loads without it.
- The name string is the key in saved files. Renaming it orphans existing data.
- `FieldType` is the list of supported field types. A field of any other type needs a new entry there plus the serializer and Inspector cases.

Tests to copy: `tests/test_reflection.cpp`, `tests/test_prefab.cpp`.

If you instead extend a *built-in* component, you are on the older path. Update `SceneSerializer` (save and load), `EntitySnapshot` in `Editor/src/UndoHistory.h` (capture, apply and compare), the Inspector, and the field list in `Engine/src/core/Reflection.cpp`. Miss the undo part and the field silently resets on undo.

## Add an OpenGL render pass

1. Create a header and a `.cpp` for your pass in `Engine/src/render/passes/`, deriving from `IRenderPass`. `VignettePass` is the smallest one to copy.
2. Put the shader in `Editor/src/Exported/Shaders/`.
3. Add the source file to `Engine/CMakeLists.txt`.
4. Add it to the pipeline in `Engine/src/core/Renderer.cpp`. Order is execution order.
5. For a post effect, override `wantsLdrSlot` and return early from `execute` when it is false.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Count["Renderer counts passes<br/>where wantsLdrSlot is true"] --> Slots["postPassesLeft"]
    Slots --> Next["each pass calls<br/>nextPostTarget"]
    Next --> Last["the last one writes<br/>to the screen"]
```

Step 5 matters because the renderer decides which pass is last by counting them beforehand. If your count and your `execute` disagree, the finished frame stays in an off-screen buffer and the screen is black. Use one expression for both.

A pass added here affects OpenGL only. The Vulkan renderer implements ray shading and fog in `Editor/src/Exported/Shaders/rt_scene_v2.slang` and post-processing effects (bloom, tonemap, outline, colour grade, vignette) in `Editor/src/Exported/Shaders/rt_temporal_denoise.slang`. See [Vulkan ray tracing](Vulkan-Ray-Tracing.md).

## Add a physics backend

1. Create `MyPhysicsBackend.h` and `.cpp` in `Engine/src/physics/backends/`. Implement every pure virtual in `IPhysicsBackend`. **The header must not include the SDK.** Keep its types behind a pointer in the `.cpp`.
2. In `Engine/CMakeLists.txt`, add an option, a `find_package`, and one `cse_add_isolated_backend` call.
3. In `Engine/src/physics/PhysicsBackendRegistry.cpp`, add the include and the `Register` call inside `#ifdef CSE_WITH_MYSDK`.
4. Add it to the shared conformance cases in `tests/test_physics.cpp`.

Report honestly from `supportsContactEvents`, `supportsShape` and `supportsTriggers`. Callers use those to warn an author instead of failing quietly.

Scripting and audio backends follow the same four steps with `IScriptBackend` and `IAudioBackend`.

## Expose an engine function to C# scripts

The call crosses a C ABI, so five files change together and their order must match exactly.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    A["IScriptHost.h<br/>virtual method"] --> B["ScriptWorld.cpp<br/>real implementation"]
    A --> C["ScriptCAbi.h<br/>function pointer"]
    C --> D["ScriptCAbi.cpp<br/>thunk"]
    C --> E["NativeHost.cs<br/>same field, same position"]
    E --> F["Ecs.cs<br/>the friendly C# API"]
```

1. Add the method to `Engine/src/script/IScriptHost.h` with a safe default body, so other hosts still compile.
2. Implement it in the host inside `Engine/src/script/ScriptWorld.cpp`.
3. Append a function pointer to `CseScriptHostVTable` in `Engine/src/script/ScriptCAbi.h` and fill it in `Engine/src/script/ScriptCAbi.cpp`.
4. Append the matching field in `Scripting/CatSplat.SDK/NativeHost.cs`.
5. Raise the version on **both** sides: `CSE_SCRIPT_ABI_VERSION` and `ExpectedAbiVersion`.
6. Add the public wrapper in `Scripting/CatSplat.SDK/Ecs.cs`.

Append, never insert. A field in the wrong position does not fail to compile. It calls the wrong function.

## Add an editor panel for a title

1. Derive from `editor::IEditorPanel` (`Editor/src/EditorPanel.h`) in the title's own `Editor/` directory.
2. Add it to the registry in the title's `RegisterTitlePanels`. For the fighter that is `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp`.

The panel appears in the **Window** menu by its `MenuLabel()`. Through `PanelContext` it can draw boxes, lines and labels in the Scene view, or ask the editor to show preview actors, without including any editor class. See [API: Editor](API-Editor.md).

## Add a mechanic to the fighting game

A mechanic is a field on a move, off by default, never a rule in the kernel. [ADR-011](../adr/ADR-011-mechanics-are-fields.md) asks for five parts:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    F["1. schema field<br/>schema.v2.json"] --> K["2. kernel slot<br/>MoveDef"]
    K --> L["3. loss ledger row<br/>MatchBuilder"]
    L --> T["4. property test"]
    T --> V["5. showcase variant"]
```

1. **Schema.** Append the field in `Games/UntitledFighter/Assets/Characters/schema.v2.json` and load it in `Games/UntitledFighter/Data/src/CharacterData.cpp`. Out-of-range values are load errors that name the key.
2. **Kernel.** Use an integer slot on `MoveDef` in `Games/UntitledFighter/Kernel/include/cse/kernel/Combat.h`. Zero must mean "this mechanic does not exist".
3. **Bridge.** Carry it in `Games/UntitledFighter/Data/src/MatchBuilder.cpp` and add its row to the loss ledger.
4. **Test.** State the property, and check that a file without the field behaves as before.
5. **Variant.** Add a character variant to the catalogue so the effect can be seen.

If it needs new state in `GameState`, stop and read the [determinism rules](../DETERMINISM.md) first. That struct is a wire format.

## Add a game mode

1. Derive from `MyCoreEngine::IGameMode` (`Engine/src/core/GameMode.h`).
2. Add it in the title's `RegisterTitleGameModes`.

It appears on the main menu in the player and in the editor's Game view, because both use the same registry. The menu markup has a fixed number of `menuMode` slots, so a mode beyond them is registered but has no button. `Enter` may fail: return `false` and set `error`, and the host stays on the menu.

## Change a page of this wiki

See [Contributing](Contributing.md#changing-the-documentation).
