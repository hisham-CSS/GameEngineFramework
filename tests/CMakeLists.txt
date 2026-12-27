# tests/CMakeLists.txt
include(FetchContent)

# GoogleTest
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE) # keep gtest out of the game package
FetchContent_MakeAvailable(googletest)

# One shared staging step for everything the test executables need at runtime:
# Engine.dll, its third-party DLLs (from the engine's bin dir, where vcpkg
# deploys them), and the Exported/ shaders+assets. A single target avoids the
# parallel-copy races that per-test POST_BUILD copies caused under Ninja
# (several tests copying the same file into tests/ at the same time).
#
# The DLLs are copied by GLOBBING the engine's output directory at build time
# (stage_runtime_dlls.cmake) rather than by naming them here. This was a list of
# seven names, and it was missing four; the one that mattered was
# PhysXCommon_64.dll, which no dependency analysis can find because Engine.dll
# does not import it -- PhysX_64 loads it itself at runtime. On a clean tree the
# physics tests died with an SEH 0xc06d007e and eighteen "resource deadlock would
# occur" cascades, while a developer machine with an older build lying around
# passed. See stage_runtime_dlls.cmake for the full story. Globbing also drops
# the $<CONFIG:Debug> 'd'-suffix genexes, which existed only to spell the names.
#
# WINDOWS-ONLY, still: `copy` fails on a missing source, those names do not exist
# next to libEngine.so, and this target once aborted the whole Linux build --
# taking the Editor and Player with it, because every test depends on it. Linux
# needs no staging at all: the loader resolves libEngine.so through the build
# RPATH. Only the Exported/ assets are shared by both platforms.
#
# The assets go through the SAME cmake/stage_runtime_assets.cmake the Editor and
# the players use. This was `cmake -E copy_directory`, which is a pure add-and-
# overwrite: a file deleted from the source tree stayed staged here forever. Two
# staging rules for one directory layout is the divergence that has already bitten
# this build twice, so there is now one script and the tests exercise it too.
#
# SAME ROOTS AS THE SHIPPING TREE, and that is the whole reason this reads a
# variable instead of naming a directory. `${CSE_ASSET_ROOTS}` is set by the root
# CMakeLists (the one file allowed to know a title exists) and is the engine's
# asset root plus every linked title's, in the order they layer -- so the tests
# stage the SAME Exported/ the game ships with. Several character tests read the
# staged tree on purpose rather than tests/fixtures, precisely so they are testing
# the artifact (see test_ground_truth below); if this staged only the engine's
# root, moving a title's content out of the engine asset root would leave those
# tests reading a directory that no longer exists, and the failure would look like
# a broken loader rather than a build step that lost a root.
#
# QUOTED, and it must be: unquoted, CMake splits `-DROOTS=a;b` into two arguments
# and the script silently sees one root -- then mirrors the staged tree against
# it and deletes the other root's files on every build. VERBATIM (already here)
# is what escapes the `;` for /bin/sh on Linux.
if (WIN32)
  add_custom_target(test_runtime_deps
    COMMAND ${CMAKE_COMMAND}
      -DSRC=$<TARGET_FILE_DIR:Engine>
      -DVCPKG_BIN=${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/$<$<CONFIG:Debug>:debug/>bin
      -DDST=${CMAKE_CURRENT_BINARY_DIR}
      -P ${CMAKE_SOURCE_DIR}/cmake/stage_runtime_dlls.cmake
    COMMAND ${CMAKE_COMMAND}
      "-DROOTS=${CSE_ASSET_ROOTS}"
      -DDST=${CMAKE_CURRENT_BINARY_DIR}/Exported
      -P ${CMAKE_SOURCE_DIR}/cmake/stage_runtime_assets.cmake
    COMMENT "Staging test runtime dependencies"
    VERBATIM)
else()
  add_custom_target(test_runtime_deps
    COMMAND ${CMAKE_COMMAND}
      "-DROOTS=${CSE_ASSET_ROOTS}"
      -DDST=${CMAKE_CURRENT_BINARY_DIR}/Exported
      -P ${CMAKE_SOURCE_DIR}/cmake/stage_runtime_assets.cmake
    COMMENT "Staging test runtime assets"
    VERBATIM)
endif()
add_dependencies(test_runtime_deps Engine)

# Third-party runtime DLLs staged beside Engine (e.g. PhysX, Slang, Wasmtime)
# are globbed dynamically in stage_runtime_dlls.cmake, so optional backends
# are copied when present and simply absent when disabled.

macro(engine_test name)
  add_executable(${name} ${name}.cpp)
  target_link_libraries(${name} PRIVATE Engine GTest::gtest_main)
  add_test(NAME ${name} COMMAND $<TARGET_FILE:${name}>)
  add_dependencies(${name} test_runtime_deps)
endmacro()

find_package(nlohmann_json CONFIG REQUIRED)

if (TARGET CseKernel)
# The kernel test links CseKernel and NOT Engine, which is the point: if it ever
# needs the Engine to build, the kernel has stopped being independent and
# ADR-002 CHOICE D has quietly failed. It also needs none of the staged runtime
# DLLs, because the kernel has no dependencies to stage.
add_executable(test_kernel test_kernel.cpp)
target_link_libraries(test_kernel PRIVATE CseKernel GTest::gtest_main)
add_test(NAME test_kernel COMMAND $<TARGET_FILE:test_kernel>)

# The kernel driven through the rollback session seam. Links CseKernel and
# CseNet and NOT Engine — and note it gets no access to gekkonet.h, because
# CseNet links GekkoNet PRIVATE. If this ever fails to compile for want of a
# GekkoNet header, the seam has leaked.
add_executable(test_session test_session.cpp)
target_link_libraries(test_session PRIVATE CseKernel CseNet GTest::gtest_main)
add_test(NAME test_session COMMAND $<TARGET_FILE:test_session>)

# ONLINE (ROADMAP M2.1): two processes, one match, over GekkoNet's built-in UDP
# adapter on 127.0.0.1. test_session's loopback tests prove the seam and the
# rollback between two kernels; this proves the TRANSPORT carries it. A plain
# executable per peer and a standard-library Python driver that compares what
# the two print (tests/two_peers.py); the Windows job runs it, the Linux job
# only compiles.
add_executable(online_peer online_peer.cpp)
target_link_libraries(online_peer PRIVATE CseGame CseKernel CseNet)

# THE CONNECT HANDSHAKE (ROADMAP M2.2; DETERMINISM A4, A5): the loaded arrays
# hashed (CseGame's HashMatchData), a mismatch named before any session exists,
# and the flow from offers to a session on the same transport.
add_executable(test_handshake test_handshake.cpp)
target_link_libraries(test_handshake PRIVATE CseGame CseData CseKernel CseNet nlohmann_json::nlohmann_json GTest::gtest_main)
add_dependencies(test_handshake test_runtime_deps)
add_test(NAME test_handshake COMMAND $<TARGET_FILE:test_handshake>)

# A DESYNC, NAMED (ROADMAP M2.3; DETERMINISM S8, T6): the reflection table
# covers every byte, the first divergent field is named, and two kernels that
# drift apart end with an artifact naming the tick and the field.
add_executable(test_desync test_desync.cpp)
target_link_libraries(test_desync PRIVATE CseGame CseKernel CseNet GTest::gtest_main)
add_test(NAME test_desync COMMAND $<TARGET_FILE:test_desync>)
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  set(_two_peers_python "${Python3_EXECUTABLE}")
else()
  set(_two_peers_python python)
endif()
add_test(NAME test_online_two_peers
         COMMAND "${_two_peers_python}" "${CMAKE_CURRENT_SOURCE_DIR}/two_peers.py" $<TARGET_FILE:online_peer> 240)
set_tests_properties(test_online_two_peers PROPERTIES TIMEOUT 180)

# The cross-toolchain golden hash. This is the test that turns "bit-identity is a
# property of integer arithmetic, not of a build flag" (ARCHITECTURE.md D2/D3)
# from an argument into a fact: the same simulation, compiled by MSVC and by gcc,
# must agree with one recorded constant. CI running it on both legs IS the
# cross-toolchain comparison — no test binary can compare itself to another
# platform, so the golden constant is the meeting point.
add_executable(test_determinism_crossplat test_determinism_crossplat.cpp)
target_link_libraries(test_determinism_crossplat PRIVATE CseKernel GTest::gtest_main)
add_test(NAME test_determinism_crossplat COMMAND $<TARGET_FILE:test_determinism_crossplat>)

# Character data loading. nlohmann is found above so both title and engine tests share it.
add_executable(test_character_data test_character_data.cpp)
target_link_libraries(test_character_data
    PRIVATE CseData nlohmann_json::nlohmann_json GTest::gtest_main)
add_test(NAME test_character_data COMMAND $<TARGET_FILE:test_character_data>)

# Hitboxes and hit resolution. Links CseKernel only — combat is simulation, and
# the simulation links nothing.
add_executable(test_combat test_combat.cpp)
target_link_libraries(test_combat PRIVATE CseKernel GTest::gtest_main)
add_test(NAME test_combat COMMAND $<TARGET_FILE:test_combat>)

# The ADR-005 P2 systems: blocking, hitstop, pushback, juggle, proration, hitstun
# decay, priority, typed invincibility, and a fighter count that is no longer two.
#
# A SEPARATE BINARY FROM test_combat ON PURPOSE. Every P2 field zero-initialises
# to "changes nothing" so that pre-P2 characters play identically -- which is
# also what would let all nine systems be broken without test_combat noticing a
# thing. This file authors each field and asserts the difference it makes; that
# is a different question from "does one hit resolve correctly", and mixing them
# would let the older file's passing hide the newer one's absence.
add_executable(test_p2_mechanics test_p2_mechanics.cpp)
target_link_libraries(test_p2_mechanics PRIVATE CseKernel GTest::gtest_main)
add_test(NAME test_p2_mechanics COMMAND $<TARGET_FILE:test_p2_mechanics>)

# The projection to the combo prover, run over the three real transcribed
# characters. This is the test behind research contribution #9: the artifact
# analysed is the artifact that ships.
#
# It links ComboProver directly as well as CseData, because the test asserts
# against comboprover's own Status enum — the SEAM is that ProverAdapter.h names
# no comboprover type, not that nothing may ever include the header.
add_executable(test_prover_adapter test_prover_adapter.cpp)
target_link_libraries(test_prover_adapter
    PRIVATE CseData ComboProver nlohmann_json::nlohmann_json GTest::gtest_main)
add_test(NAME test_prover_adapter COMMAND $<TARGET_FILE:test_prover_adapter>)

# A real transcribed character driving the real simulation. The first test to
# link BOTH CseData and CseKernel, which is the shape the note at the top of
# Combat.h predicts: the data layer builds a POD, the kernel consumes it, and
# the two never link to each other — only a caller links both.
add_executable(test_match_bridge test_match_bridge.cpp)
target_link_libraries(test_match_bridge PRIVATE CseData CseKernel GTest::gtest_main)
add_test(NAME test_match_bridge COMMAND $<TARGET_FILE:test_match_bridge>)

# Cancels: the rule that lets a connected move be interrupted into another, which
# is what makes the combos the prover reasons about performable at all.
add_executable(test_cancels test_cancels.cpp)
target_link_libraries(test_cancels PRIVATE CseData CseKernel GTest::gtest_main)
add_test(NAME test_cancels COMMAND $<TARGET_FILE:test_cancels>)

# GROUND-TRUTH VALIDATION — ARCHITECTURE.md 5.5 item 4, the evidence no offline
# analysis can produce: the loop the prover PRINTS, executed by the kernel as a
# scripted input trace.
#
# Unlike every other character test, this one reads the STAGED SHIPPING tree
# (Exported/Characters) rather than tests/fixtures/characters, because it is
# about the project's own characters rather than the MUGEN corpus. So it takes an
# explicit dependency on the staging target instead of relying on whatever a
# previous build happened to leave behind — the test walks up from the working
# directory to find them and would otherwise fall through to the source tree,
# silently testing unstaged content.
add_executable(test_ground_truth test_ground_truth.cpp)
target_link_libraries(test_ground_truth PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_ground_truth test_runtime_deps)
add_test(NAME test_ground_truth COMMAND $<TARGET_FILE:test_ground_truth>)

# HOW BIG THE GAP IS. test_ground_truth measured ONE of fighter_a's cycles
# executing forever in a kernel that has no juggle to stop it. This one
# enumerates the cancel graph's simple cycles from the loaded character —
# derived, not taken from the authoring report — and asks the same question of
# every one of them.
add_executable(test_gap_extent test_gap_extent.cpp)
target_link_libraries(test_gap_extent PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_gap_extent test_runtime_deps)
add_test(NAME test_gap_extent COMMAND $<TARGET_FILE:test_gap_extent>)

# ONE INTEGER, AND TWO BOUNDARIES THAT ARE NOT THE SAME BOUNDARY.
#
# fighter_a's `crouch_lp` self-cancel is authored at delay 10 and resolves to the
# kernel window [13, 9] — empty. The upper bound is the move's own authored
# `engine.cancel_window_ticks` close of 9 (MatchBuilder.cpp:427-435 clamps
# `duration - 1` by it); HITSTUN IS NOT IN THAT ARITHMETIC AT ALL, which is the
# thing to know before reasoning about this edge by hand.
#
# So the two boundaries sit three frames apart, and the test sweeps the delay to
# show it: the PROVER flips TERMINATING -> INFINITE at 10 -> 9 (it compares
# `startup <= hitstun - delay`, i.e. 3 <= 12 - delay, and prints a shortfall of
# exactly 1), while the KERNEL cannot perform the loop until delay 6 opens the
# window. The analysis is three frames ahead of the game — the conservative
# direction, which is the safe way round.
#
# The delay is mutated IN MEMORY — the shape test_character_data.cpp uses to make
# each load assertion fail on purpose — rather than by shipping a variant file.
# That holds everything else identical by construction, so the claim really is
# that one integer does it, and it keeps a deliberately-broken character out of
# the game's asset directory.
add_executable(test_one_frame test_one_frame.cpp)
target_link_libraries(test_one_frame
    PRIVATE CseGame CseData CseKernel nlohmann_json::nlohmann_json GTest::gtest_main)
add_dependencies(test_one_frame test_runtime_deps)
add_test(NAME test_one_frame COMMAND $<TARGET_FILE:test_one_frame>)

# THE GAME LAYER — the seam that makes a fight recordable, demonstrable and
# judged. Record→playback bit-identity, a hostile-replay fuzz pass, the
# tool-assisted player performing the prover's printed loop through the reusable
# source rather than by hand, and the live combo verdict.
#
# Links CseGame (which links CseKernel + CseData and deliberately nothing else),
# so this whole file runs headless — no window, no GL. That is not a convenience:
# every claim this project has earned was earned by a test that a clean CI
# machine could re-run, and a training mode whose session could only be exercised
# by launching an editor would be the first part of the argument nobody could
# check.
# THE SHOWCASE MECHANISM (ADR-011 section 4). Variants as by-id patches on the
# shipped fighter, each exhibit a verdict PAIR: the loader's refusals, the
# hitstun diff that hands the game an infinite the model cannot see, and the
# closed window whose dead cancels the tool names.
add_executable(test_variants test_variants.cpp)
target_link_libraries(test_variants PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_variants test_runtime_deps)
add_test(NAME test_variants COMMAND $<TARGET_FILE:test_variants>)

# VERDICTS BY EXECUTION (ADR-013). ComboSearch against the shipped pair: the
# authored infinite is FOUND as a replayable witness, the safe character is
# exhausted and its executed worst case measured, a small budget says
# UNRESOLVED and nothing else, and the whole result is bit-identical twice.
add_executable(test_combo_search test_combo_search.cpp)
target_link_libraries(test_combo_search PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_combo_search test_runtime_deps)
add_test(NAME test_combo_search COMMAND $<TARGET_FILE:test_combo_search>)

add_executable(test_game_core test_game_core.cpp)
target_link_libraries(test_game_core PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_game_core test_runtime_deps)
add_test(NAME test_game_core COMMAND $<TARGET_FILE:test_game_core>)

# TRAINING MODE, minus the window. The mode itself needed a GL context and a
# playtester until ROADMAP M2.4 gave it a headless InputMap seam (test_fight_mode
# below); almost everything it CLAIMS is a property of the seam it is
# built from — the Demonstrate handover, that frame-step and slow-mo are the
# host's business rather than a hidden clock, that reset really resets, and that
# the watcher raises a cycle the certificate retired but the kernel performs.
#
# Testing those here is what keeps the mode from being the one part of this
# project whose claims rest on somebody having looked at it.
add_executable(test_training_mode test_training_mode.cpp)
target_link_libraries(test_training_mode PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_training_mode test_runtime_deps)
add_test(NAME test_training_mode COMMAND $<TARGET_FILE:test_training_mode>)

# THE COOKER RECORDING (ROADMAP M1.6) — cooks a two-row subset of the showcase
# catalogue and audits the artifacts from the files: the replay decodes,
# matches the rebuilt bytes, and re-simulates bit-identical.
add_executable(test_catalogue test_catalogue.cpp)
target_link_libraries(test_catalogue PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_catalogue test_runtime_deps)
add_test(NAME test_catalogue COMMAND $<TARGET_FILE:test_catalogue>)

# CHARACTER HOT RELOAD (ROADMAP M1.5, ADR-016) — the (mtime, size) watch and
# the keep-last-good reload discipline, against real files and a real
# FightSession. The training mode's pollHotReload_ is thin glue over exactly
# this sequence; the glue itself is played by a human at review point R5.
add_executable(test_character_hotreload test_character_hotreload.cpp)
target_link_libraries(test_character_hotreload PRIVATE CseGame CseData CseKernel GTest::gtest_main)
add_test(NAME test_character_hotreload COMMAND $<TARGET_FILE:test_character_hotreload>)

# POSE SELECTION (ROADMAP M3.4a, ADR-019 D3/D9, DETERMINISM P4) — which clip a
# fighter wears and at which frame, as a pure function of GameState: a Restore
# reproduces every pose, the frame IS moveFrame, hitstop freezes it, and the
# precedence is the kernel's own. Headless, against the shipped fighter_a.
add_executable(test_pose_select test_pose_select.cpp)
# UntitledFighterPresentation since M3.4d: the three P4 acceptance tests compose the
# whole frame over the same rig sections 1-7 use, so they live here.
target_link_libraries(test_pose_select PRIVATE UntitledFighterPresentation CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_pose_select test_runtime_deps)
add_test(NAME test_pose_select COMMAND $<TARGET_FILE:test_pose_select>)

# THE PRESENTATION LIBRARY, LINKED HEADLESS (ROADMAP M3.4a's spike) — proves
# UntitledFighterPresentation links into a test with no GL context in every CI
# job before M3.4b-c put the clip table and the P4 acceptance tests into it.
# Deliberately no Engine on the link line: the day it needs one, P4 stops being
# a headless property and that is a decision, not a drive-by.
add_executable(test_fight_presentation test_fight_presentation.cpp)
target_link_libraries(test_fight_presentation PRIVATE UntitledFighterPresentation GTest::gtest_main)
add_test(NAME test_fight_presentation COMMAND $<TARGET_FILE:test_fight_presentation>)

# THE RECONCILER'S ENGINE HALF (ROADMAP M3.4c). Two of M3.4c's properties need
# Engine types -- a registry for the director to choose a camera from, and
# SamplePalette for the bytes a palette must equal -- so they link Engine and
# the title's FightScene, still with no window (Model::Decode and the director
# are both GL-free). The include dir is the one exception to "Modes exports no
# headers": this test IS the reason FightScene is a separate translation unit.
add_executable(test_fight_reconciler test_fight_reconciler.cpp)
target_include_directories(test_fight_reconciler PRIVATE ${CMAKE_SOURCE_DIR}/Games/UntitledFighter/Modes/src)
target_link_libraries(test_fight_reconciler PRIVATE UntitledFighterModes UntitledFighterPresentation CseGame Engine GTest::gtest_main)
add_test(NAME test_fight_reconciler COMMAND $<TARGET_FILE:test_fight_reconciler>)

# AUTHORING TELEMETRY (ROADMAP M1.7, ADR-017) — the log grows by one line per
# append and parses back. Pins the writer/reader pair the Combo Prover panel
# calls; the panel's runIfStale_ is its ImGui mirror.
add_executable(test_prover_telemetry test_prover_telemetry.cpp)
target_link_libraries(test_prover_telemetry PRIVATE CseData GTest::gtest_main)
add_test(NAME test_prover_telemetry COMMAND $<TARGET_FILE:test_prover_telemetry>)

# PRESS DELIVERY (ROADMAP M1.3h) — the one test that links Engine AND the game
# libraries, deliberately: the claim is that a tap crosses from the engine's
# InputMap latch, through the accumulator, into the latched session log and the
# kernel, and a test of either half alone is exactly the "modelled, not
# measured" gap the buffer review found.
add_executable(test_press_delivery test_press_delivery.cpp)
target_link_libraries(test_press_delivery PRIVATE Engine CseGame CseData CseKernel GTest::gtest_main)
add_dependencies(test_press_delivery test_runtime_deps)
add_test(NAME test_press_delivery COMMAND $<TARGET_FILE:test_press_delivery>)
endif() # TARGET CseKernel

# THE FRAME GATE (ROADMAP M2.4; DETERMINISM.md T3, N5) -- the two decisions
# Application::RunLoop makes every frame that a live session overrides (the
# gameplay dt from pause and time scale; whether the pad is suppressed), as
# the pure function the loop calls. The loop itself needs a window.
add_executable(test_frame_gate test_frame_gate.cpp)
target_link_libraries(test_frame_gate PRIVATE Engine GTest::gtest_main)
add_test(NAME test_frame_gate COMMAND $<TARGET_FILE:test_frame_gate>)

if (TARGET UntitledFighterModes)
# THE SESSION OWNS THE TICK COUNT (ROADMAP M2.4; DETERMINISM.md T1, T2, T3) --
# first the driver that turns Save/Load/Advance into Snapshot/Restore/Tick,
# then the mode itself with a session attached, headless through the InputMap
# seam M2.4 gave it. Both reach the Modes library's internal headers by path:
# that library exports no include directories on purpose (a host sees one
# registration function and nothing of the fight), and a test OF the mode is
# the one consumer that has to see inside it.
set(_modes_src ${CMAKE_SOURCE_DIR}/Games/UntitledFighter/Modes/src)
add_executable(test_session_driver test_session_driver.cpp)
target_include_directories(test_session_driver PRIVATE ${_modes_src})
target_link_libraries(test_session_driver PRIVATE UntitledFighterModes Engine CseGame CseData CseKernel CseNet GTest::gtest_main)
add_dependencies(test_session_driver test_runtime_deps)
add_test(NAME test_session_driver COMMAND $<TARGET_FILE:test_session_driver>)

# nlohmann is here for ONE reader (ROADMAP M2.5): the desync test parses the
# artifact the mode wrote, because the artifact's contract is "a script can
# read it", and a substring search over the text would pass a file no parser
# accepts.
add_executable(test_fight_mode test_fight_mode.cpp)
target_include_directories(test_fight_mode PRIVATE ${_modes_src})
target_compile_definitions(test_fight_mode PRIVATE GLFW_INCLUDE_NONE)
target_link_libraries(test_fight_mode PRIVATE UntitledFighterModes Engine CseGame CseData CseKernel CseNet UntitledFighterPresentation nlohmann_json::nlohmann_json GTest::gtest_main)
add_dependencies(test_fight_mode test_runtime_deps)
add_test(NAME test_fight_mode COMMAND $<TARGET_FILE:test_fight_mode>)

# SHIPPED CLIPS (ROADMAP M3.3c; ADR-019 D2) — the committed fighter_a model,
# decoded headlessly (Model::Decode is GL-free), held to the frame data through
# CharacterData + MatchBuilder + the kernel's MoveDuration: the second of D2's
# four enforcements, the one that reads the glTF itself rather than the sidecar,
# so it links Engine and the game libraries like test_press_delivery does.
add_executable(test_shipped_clips test_shipped_clips.cpp)
target_link_libraries(test_shipped_clips PRIVATE Engine CseData CseKernel GTest::gtest_main)
add_dependencies(test_shipped_clips test_runtime_deps)
add_test(NAME test_shipped_clips COMMAND $<TARGET_FILE:test_shipped_clips>)

# THE TRAINING ROOM AND THE LICENCE RULE (ROADMAP M3.5a; ADR-019 D5, D10) —
# the committed stage decoded headlessly and held to kStageHalfWidthSub (hence
# CseKernel), plus every shipped model's CREDITS.md against the one unshipped
# list Player/CMakeLists.txt reads.
add_executable(test_stage_asset test_stage_asset.cpp)
target_link_libraries(test_stage_asset PRIVATE Engine CseKernel GTest::gtest_main)
add_dependencies(test_stage_asset test_runtime_deps)
add_test(NAME test_stage_asset COMMAND $<TARGET_FILE:test_stage_asset>)
endif() # TARGET UntitledFighterModes

# BUILD SETTINGS — the scene list a Build assembles from, and the refusals that
# keep a hand-edited or copied settings file from writing somewhere it should
# not. Links Engine because BuildSettings lives there with the path sandbox it
# validates against.
add_executable(test_build_settings test_build_settings.cpp)
target_link_libraries(test_build_settings PRIVATE Engine GTest::gtest_main)
add_test(NAME test_build_settings COMMAND $<TARGET_FILE:test_build_settings>)

# The backstop that asks whether an assembled bundle can actually start.
#
# A SEPARATE BINARY FROM test_build_settings, which states in its own header
# that it deliberately touches nothing in BuildPipeline: it is about the settings
# FILE, and what the pipeline DOES with those settings belongs to its own test.
# This is that test, for the one part of the pipeline that is a pure function
# over two directories -- no toolchain, no child process, no build tree.
add_executable(test_bundle_validate test_bundle_validate.cpp)
target_link_libraries(test_bundle_validate PRIVATE Engine GTest::gtest_main)
add_test(NAME test_bundle_validate COMMAND $<TARGET_FILE:test_bundle_validate>)

engine_test(test_input_map)        # actions/axes/deadzone via scripted-input fake
engine_test(test_render_passes)    # GL-headless CSM/forward/tonemap wiring
engine_test(test_scene_details)    # cascade Z-split culling
engine_test(test_scene_serializer) # JSON scene round-trip
engine_test(test_fixed_timestep)   # fixed-step accumulator
engine_test(test_splits)           # CSM split math (pure CPU)
engine_test(test_undo_history)     # editor undo/redo snapshots (pure CPU)
engine_test(test_hierarchy)        # transform parenting (pure CPU)
engine_test(test_camera_director)  # Cinemachine-style selection/blending (pure CPU)
engine_test(test_ortho_camera)     # M3.2g orthographic camera: projection, frustum box, sync, director mode switch (pure CPU)
engine_test(test_asset_index)      # asset filesystem domain: scan/cache/find (pure CPU)
engine_test(test_job_system)       # P4-3 thread pool + main-thread completion pump (pure CPU)
engine_test(test_model_decode)     # P4-3 model decode stage (pure CPU — no GL by design)
engine_test(test_placeholder_rig)  # M3.3b the committed mannequin: palette + influence caps, 60 units tall, bone-for-bone manifest (pure CPU)
engine_test(test_clip_sampler)     # M3.2d frame-indexed sampler: same frame same bytes, clamp, rest identity (pure CPU)
engine_test(test_skinned_draw)     # M3.2e skinned GPU path: skin VBO, uBones palette, SKINNED variants (GL, probe pixels)
engine_test(test_asset_manager_async) # P4-3 async RequestModel: states/dedupe/cap (pure CPU)
engine_test(test_lights)           # punctual light selection + culling (pure CPU)
engine_test(test_physics)          # backend-conformance suite + PhysicsWorld/ECS (pure CPU)
engine_test(test_scripting)        # script seam + ScriptWorld isolation/error policy (pure CPU)
engine_test(test_audio)            # audio backend seam + registry (headless, no device needed)
engine_test(test_mesh_material)  # mesh->material-slot mapping (GL)
engine_test(test_ibl)              # IBL bake: needs a real GL context
engine_test(test_fxaa)             # FXAA edge/flat behaviour: needs a real GL context
engine_test(test_post_chain)       # LDR ping-pong routing + per-pass GL-state hygiene
engine_test(test_renderer2d)       # 2D batcher: batching, layers, clip, projections
engine_test(test_font_text)        # stb_truetype atlas bake, UTF-8, text layout
engine_test(test_ui_layout)        # element tree + flexbox against known CSS results
engine_test(test_ui_pass)          # UI overlay: draws on the final image, no chain slot
engine_test(test_ui_input)         # hit-testing, hover/press, bubbling events
engine_test(test_ui_stylesheet)    # .cstyle subset: selectors, cascade, diagnostics
engine_test(test_ui_markup)        # CXML subset: tree building, inline style, sandbox
engine_test(test_ui_hotreload)     # asset reload: change detection, re-binding, failure safety
engine_test(test_ui_value)         # the bound-value transport: coercion refusals, non-finite gate
engine_test(test_ui_binding)       # data sources, {hole} templates, the binder, hot-reload survival
engine_test(test_ui_nav)         # directional nav: the repeat clock, focus moves, paging
engine_test(test_ui_slider)      # <Slider>: the drag, the capture, the two-way value
engine_test(test_ui_menu)        # main-menu verbs + what a scene swap does to the UI
engine_test(test_ui_pseudo)        # :hover/:active — specificity, re-cascade, what it must not destroy
engine_test(test_ui_focus)         # keyboard focus, tab order, :focus/:disabled, UTF-8 input
engine_test(test_ui_selectors)     # descendant/child combinators, summed specificity
engine_test(test_ui_textfield)     # text entry: UTF-8 caret/editing, selection, mask, limits
engine_test(test_ui_twoway)        # element -> source: push-* state and a field's bind-value
engine_test(test_ui_component)     # UI as scene content: component, serialization, undo, UIWorld
engine_test(test_ui_classbind)     # classes= toggles: re-cascade, other bindings surviving, no recursion
engine_test(test_scene_loader)     # runtime scene swap: deferral, the contract, the report
engine_test(test_ui_scale)         # UI scaling: the authored-vs-real unit rule, and the origin
engine_test(test_ui_tabs)          # TabView: load-time expansion, panel visibility, focus
engine_test(test_ui_repeat)        # repeat= collection binding: fixed pool, sliding window, teardown
engine_test(test_ui_scroll)        # overflow: scroll — extent, clamp order, wheel routing, thumb capture
engine_test(test_import_settings)  # P4-3 phase 4: .import sidecar round-trip (pure CPU)
engine_test(test_asset_validator)  # P4-3 phase 4: cooker validate logic (pure CPU)

# AssetCooker CLI smoke: no args must print the usage text (matching on
# output, not exit code — a crash also exits nonzero and would fool
# WILL_FAIL, but it never prints "usage:")
add_test(NAME cooker_usage COMMAND AssetCooker)
set_tests_properties(cooker_usage PROPERTIES PASS_REGULAR_EXPRESSION "usage:")

# End-to-end validate over the staged test asset tree: the success path —
# warnings allowed, errors none, DONE protocol line intact
add_test(NAME cooker_validate COMMAND AssetCooker validate Exported
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(cooker_validate PROPERTIES
    PASS_REGULAR_EXPRESSION "DONE models=[0-9]+ textures=[0-9]+ warnings=[0-9]+ errors=0")

# ...and the fail-closed contract: a missing root must NOT validate clean
add_test(NAME cooker_missing_root COMMAND AssetCooker validate no_such_root_xyz
         WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
set_tests_properties(cooker_missing_root PROPERTIES
    PASS_REGULAR_EXPRESSION "asset root not found")

# UndoHistory lives in the Editor (it snapshots editor-managed components)
# but is ImGui-free, so it can be compiled straight into a headless test.
target_sources(test_undo_history PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src/UndoHistory.cpp)
target_include_directories(test_undo_history PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src)

# Same arrangement: the UI component test asserts the undo snapshot covers it,
# which is the check that catches EntitySnapshot's closed list being missed.
target_sources(test_ui_component PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src/UndoHistory.cpp)
target_include_directories(test_ui_component PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src)

engine_test(test_log)
engine_test(test_reflection)
engine_test(test_scene_runtime)
engine_test(test_prefab)
engine_test(test_cooked_assets)
engine_test(test_rhi)
target_compile_definitions(test_rhi PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
engine_test(test_rhi_vulkan)
engine_test(test_vulkan_rayquery)
target_compile_definitions(test_vulkan_rayquery PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
engine_test(test_vulkan_rt_scene)
target_compile_definitions(test_vulkan_rt_scene PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
engine_test(test_vulkan_ui)
target_compile_definitions(test_vulkan_ui PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
engine_test(test_vulkan_swapchain)
target_compile_definitions(test_vulkan_swapchain PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
engine_test(test_render_graph)
engine_test(test_slang_compiler)
engine_test(test_script_host_v2)
engine_test(test_csharp_coreclr)
target_compile_definitions(test_csharp_coreclr PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
engine_test(test_per_project_csharp)
target_compile_definitions(test_per_project_csharp PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
set_tests_properties(test_per_project_csharp PROPERTIES TIMEOUT 120)
engine_test(test_csharp_ide_lsp)
target_sources(test_csharp_ide_lsp PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src/OsShell.cpp)
target_include_directories(test_csharp_ide_lsp PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src)
if (WIN32)
    target_link_libraries(test_csharp_ide_lsp PRIVATE shell32)
endif()
target_compile_definitions(test_csharp_ide_lsp PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
set_tests_properties(test_csharp_ide_lsp PROPERTIES TIMEOUT 120)
engine_test(test_wasm_scripting)
set_tests_properties(test_wasm_scripting PROPERTIES TIMEOUT 60)
engine_test(test_hardware_profile)
engine_test(test_hub_launcher)
target_link_libraries(test_hub_launcher PRIVATE LauncherModel)
add_executable(test_hub_updater
    test_hub_updater.cpp
    ${CMAKE_SOURCE_DIR}/Launcher/src/LauncherOs.cpp
)
target_link_libraries(test_hub_updater PRIVATE LauncherModel GTest::gtest_main)
if (WIN32)
    target_link_libraries(test_hub_updater PRIVATE ole32 uuid shell32 winhttp)
endif()
add_test(NAME test_hub_updater COMMAND $<TARGET_FILE:test_hub_updater>)
set_tests_properties(test_hub_updater PROPERTIES TIMEOUT 30)
add_test(NAME test_resolve_engine_version
    COMMAND ${CMAKE_COMMAND} -DCSE_TEST_RESOLVE_VERSION=ON -P "${CMAKE_SOURCE_DIR}/cmake/ResolveEngineVersion.cmake")
engine_test(test_standalone_distribution)
target_sources(test_standalone_distribution PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src/OsShell.cpp)
target_include_directories(test_standalone_distribution PRIVATE ${CMAKE_SOURCE_DIR}/Editor/src)
target_link_libraries(test_standalone_distribution PRIVATE LauncherModel)
if (WIN32)
    target_link_libraries(test_standalone_distribution PRIVATE shell32)
endif()
engine_test(test_animation_fsm)
target_compile_definitions(test_animation_fsm PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")

if (TARGET CseData)
# Stage 5: Fighting Game Authoring Suite (headless: kernel-parity hitbox/hurtbox
# geometry, live Combo Prover edit->verdict sync, fail-closed JSON patch save,
# and EditorPanel overlay/preview contract). Links CseData only -- zero Engine,
# zero CseKernel, zero GL -- so it runs on both Windows and Linux CI.
add_executable(test_fighter_studio test_fighter_studio.cpp)
target_include_directories(test_fighter_studio PRIVATE
    ${CMAKE_SOURCE_DIR}/Editor/src
    ${CMAKE_SOURCE_DIR}/Games/UntitledFighter/Editor/src)
target_compile_definitions(test_fighter_studio PRIVATE CSE_REPO_ROOT="${CMAKE_SOURCE_DIR}")
target_link_libraries(test_fighter_studio PRIVATE CseData GTest::gtest_main)
add_test(NAME test_fighter_studio COMMAND $<TARGET_FILE:test_fighter_studio>)
endif() # TARGET CseData

engine_test(test_perf_render)      # P4-8 perf budgets (real GPU work)
# Timing test: never share the machine with other tests, and give the
# model load + 4 scenarios room to breathe.
set_tests_properties(test_perf_render PROPERTIES
  LABELS "perf;gl"
  RUN_SERIAL TRUE
  TIMEOUT 300)

target_compile_definitions(test_render_passes PRIVATE UNIT_TEST=1)

# Which tests need a real GL context. They create a hidden GLFW window and load
# GLAD, so they cannot run on a machine with no OpenGL driver at all -- which is
# every default CI runner. Labelling them lets CI choose: run everything under a
# software rasteriser (what .github/workflows/ci.yml does, via Mesa llvmpipe),
# or fall back to `ctest -LE "perf|gl"` and lose that coverage knowingly rather
# than by accident. Keep this list in step with the greps in the workflow.
set_tests_properties(
    test_font_text
    test_fxaa
    test_ibl
    test_mesh_material
    test_post_chain
    test_render_passes
    test_renderer2d
    test_rhi_vulkan
    test_vulkan_rayquery
    test_vulkan_rt_scene
    test_vulkan_ui
    test_vulkan_swapchain
    test_scene_details
    test_skinned_draw
    test_ui_layout
    test_ui_pass
  PROPERTIES LABELS "gl")

# The instruction-limit test proves a runaway script gets aborted. If that
# guard ever regresses the test HANGS instead of failing, so cap it: a red
# test is actionable, a stuck CI job is not.
set_tests_properties(test_scripting PROPERTIES TIMEOUT 120)
