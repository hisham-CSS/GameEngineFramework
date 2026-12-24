# Testing

Verified: 2026-12-21 @ 5a3a55d

What the suite covers, how to run the part you need, and how to add to it. Test style is in the [style guide](../STYLE.md).

## Running

```bash
cmake --build --preset x64-relwithdebinfo-tests
ctest --preset x64-relwithdebinfo-tests --output-on-failure -j 4
```

| You want | Command |
|---|---|
| What CI gates on | `ctest --preset x64-relwithdebinfo-tests -LE "perf\|gl"` |
| Only tests that need a GPU context | `ctest --preset x64-relwithdebinfo-tests -L gl` |
| One test binary | `ctest --preset x64-relwithdebinfo-tests -R test_prefab` |
| One case | run the `test_*` executable with `--gtest_filter=Suite.Case` |

`-L gl` includes the Vulkan tests. They skip when there is no capable device, so a green run is not proof they ran. Look for `SKIPPED` in the output.

## What links what

The way a test links is part of what it proves. `test_kernel` links only the kernel, so if it ever needs the engine to build, the kernel's independence is gone.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    subgraph NoEngine["Never link Engine"]
        K["test_kernel"] --> CseKernel
        S["test_session"] --> CseNet
        D["test_character_data"] --> CseData
        G["test_game_core"] --> CseGame
    end
    subgraph WithEngine["engine_test macro"]
        E["test_prefab, test_physics,<br/>test_ui_*, test_rhi ..."] --> Engine
    end
    subgraph Both["Link both sides"]
        B["test_press_delivery,<br/>test_fight_mode"] --> Engine
        B --> CseGame
    end
```

## Which test covers which system

| Area | Tests |
|---|---|
| Core loop and services | `test_fixed_timestep`, `test_frame_gate`, `test_job_system`, `test_input_map`, `test_log`, `test_camera_director` |
| Scene and ECS | `test_scene_serializer`, `test_scene_loader`, `test_hierarchy`, `test_reflection`, `test_prefab`, `test_scene_runtime`, `test_lights`, `test_ortho_camera` |
| OpenGL rendering | `test_render_passes`, `test_post_chain`, `test_fxaa`, `test_ibl`, `test_mesh_material`, `test_scene_details`, `test_skinned_draw`, `test_splits`, `test_perf_render` (`perf;gl`) |
| RHI and Vulkan | `test_rhi`, `test_render_graph`, `test_slang_compiler`, `test_rhi_vulkan`, `test_vulkan_rayquery`, `test_vulkan_rt_scene`, `test_vulkan_swapchain` |
| Animation | `test_clip_sampler`, `test_animation_fsm`, `test_placeholder_rig`, `test_shipped_clips` |
| Assets | `test_asset_index`, `test_asset_manager_async`, `test_asset_validator`, `test_import_settings`, `test_model_decode`, `test_cooked_assets`, `test_stage_asset`, `cooker_*` |
| Scripting | `test_scripting`, `test_script_host_v2`, `test_csharp_coreclr`, `test_per_project_csharp`, `test_wasm_scripting` |
| Physics and audio | `test_physics`, `test_audio` |
| UI and 2D | `test_ui_*`, `test_renderer2d`, `test_font_text` |
| Editor, Hub, shipping | `test_undo_history`, `test_hub_launcher`, `test_build_settings`, `test_bundle_validate`, `test_hardware_profile` |
| Kernel and combat | `test_kernel`, `test_determinism_crossplat`, `test_combat`, `test_cancels`, `test_p2_mechanics` |
| Data and prover | `test_character_data`, `test_match_bridge`, `test_prover_adapter`, `test_prover_telemetry`, `test_variants` |
| Claims about combos | `test_ground_truth`, `test_gap_extent`, `test_one_frame`, `test_combo_search`, `test_catalogue` |
| Session and network | `test_session`, `test_session_driver`, `test_handshake`, `test_desync`, `test_online_two_peers` |
| Fight modes and presentation | `test_fight_mode`, `test_training_mode`, `test_pose_select`, `test_fight_presentation`, `test_fight_reconciler`, `test_character_hotreload`, `test_press_delivery`, `test_fighter_studio` |

There is no automated test for the editor's panels or for `Player/src/PlayerMain.cpp`. Those are checked by running them.

## Adding a test

1. Create `tests/test_<thing>.cpp`.
2. Register it in `tests/CMakeLists.txt`. Use `engine_test(test_<thing>)` for anything that needs the engine. Title tests list their libraries by hand.
3. If it creates a GL or Vulkan context, add it to the `gl` label list at the bottom of that file. Otherwise CI runs it with no display and it fails for an unrelated reason.
4. Name the case after the property, not the function: `P3Pushbox.TheCornerIsAWallOnBothSides`.
5. Prove it can fail. Put the old behaviour back, watch the test go red with the message you wrote, then restore the fix.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Red: write the test
    Red --> Green: write the change
    Green --> RedAgain: revert the change
    RedAgain --> Restored: it failed with<br/>your message
    RedAgain --> Red: it passed, so the<br/>test proves nothing
    Restored --> [*]: commit
```

## The golden hash

`test_determinism_crossplat` runs a fixed match and compares one hash with a constant. The Windows and Linux builds must both produce it. If it changes:

- and you did not intend to change the simulation, you have a bug. Do not update the constant.
- and you did, batch the change with any others, update the constant once, and explain why in the commit. The rule is in [Determinism](../DETERMINISM.md).
