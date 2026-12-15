#include <gtest/gtest.h>
#include <Engine.h>

using namespace MyCoreEngine;

namespace {

    std::string firstError(const ScriptWorld& world) {
        for (const auto& st : world.Statuses()) {
            if (st.failed || !st.error.empty()) return st.error;
        }
        return {};
    }

    // Valid WebAssembly (WAT -> compiled by Wasmtime Cranelift JIT) exercising:
    // - host log string read from linear memory
    // - reflected component addition + float property write
    // - transform rotation read/modify across frames
    const char* kSpinnerWat = R"wat(
(module
  (import "env" "cse_log_str"       (func $log   (param i64 i32 i32)))
  (import "env" "cse_add_component" (func $add   (param i64 i32 i32) (result i32)))
  (import "env" "cse_set_float_prop"(func $setf  (param i64 i32 i32 i32 i32 f32) (result i32)))
  (import "env" "cse_get_rot_y"     (func $getry (param i64) (result f32)))
  (import "env" "cse_set_rot"       (func $setr  (param i64 f32 f32 f32) (result i32)))

  (memory (export "memory") 1)
  (data (i32.const 0)  "WASM on_start running!")
  (data (i32.const 32) "LightComponent")
  (data (i32.const 64) "intensity")

  (func (export "on_start") (param $e i64)
    (call $log (local.get $e) (i32.const 0) (i32.const 22))
    (drop (call $add (local.get $e) (i32.const 32) (i32.const 14)))
    (drop (call $setf (local.get $e)
                      (i32.const 32) (i32.const 14)
                      (i32.const 64) (i32.const 9)
                      (f32.const 77.5)))
  )

  (func (export "on_update") (param $e i64) (param $dt f32)
    (local $ry f32)
    (local.set $ry
      (f32.add (call $getry (local.get $e))
               (f32.mul (f32.const 120.0) (local.get $dt))))
    (drop (call $setr (local.get $e) (f32.const 0.0) (local.get $ry) (f32.const 0.0)))
  )
)
)wat";

    // Hostile infinite loop script to prove Wasmtime fuel metering aborts runaways.
    const char* kInfiniteLoopWat = R"wat(
(module
  (func (export "on_update") (param i64 f32)
    (loop $forever
      (br $forever)
    )
  )
)
)wat";

    // Stateful script incrementing a module global to prove per-entity isolation.
    const char* kCounterWat = R"wat(
(module
  (import "env" "cse_set_pos" (func $setp (param i64 f32 f32 f32) (result i32)))
  (global $count (mut f32) (f32.const 0.0))
  (func (export "on_update") (param $e i64) (param $dt f32)
    (global.set $count (f32.add (global.get $count) (local.get $dt)))
    (drop (call $setp (local.get $e) (global.get $count) (f32.const 0.0) (f32.const 0.0)))
  )
)
)wat";

} // namespace

TEST(WasmScripting, ExecutesWasmModuleAndMutatesEcsComponents) {
    RegisterBuiltinScriptBackends();
    if (!ScriptBackendRegistry::IsRegistered("Wasm")) {
        GTEST_SKIP() << "Wasmtime WASM backend not compiled in this build";
    }

    Scene scene;
    auto& reg = scene.registry;
    const entt::entity e = reg.create();
    reg.emplace<Name>(e, "WasmSpinner");
    reg.emplace<Transform>(e);
    reg.emplace<ScriptComponent>(e, ScriptComponent{ "spinner.wat", true });

    ScriptWorld world;
    ASSERT_TRUE(world.SetBackend("Wasm"));
    EXPECT_EQ(world.BackendName(), "Wasm");
    EXPECT_TRUE(world.Backend()->supportsInstructionLimit());
    world.SetScene(&scene);
    world.SetSourceResolver([](const std::string&, std::string& out) {
        out = kSpinnerWat;
        return true;
    });

    world.Build(reg);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);

    world.Start(reg);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);
    ASSERT_TRUE(reg.all_of<LightComponent>(e));
    EXPECT_FLOAT_EQ(reg.get<LightComponent>(e).intensity, 77.5f);

    world.Update(reg, 0.5f);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);
    EXPECT_NEAR(reg.get<Transform>(e).rotation.y, 60.0f, 1e-3f);

    world.Update(reg, 1.0f);
    EXPECT_NEAR(reg.get<Transform>(e).rotation.y, 180.0f, 1e-3f);
    world.Clear();
}

TEST(WasmScripting, IsolatesPerEntityStateAndAbortsInfiniteLoopsWithFuel) {
    RegisterBuiltinScriptBackends();
    if (!ScriptBackendRegistry::IsRegistered("Wasm")) {
        GTEST_SKIP() << "Wasmtime WASM backend not compiled in this build";
    }

    Scene scene;
    auto& reg = scene.registry;
    const entt::entity e1 = reg.create();
    reg.emplace<Name>(e1, "Counter1");
    reg.emplace<Transform>(e1);
    reg.emplace<ScriptComponent>(e1, ScriptComponent{ "counter.wat", true });

    const entt::entity e2 = reg.create();
    reg.emplace<Name>(e2, "Counter2");
    reg.emplace<Transform>(e2);
    reg.emplace<ScriptComponent>(e2, ScriptComponent{ "counter.wat", true });

    const entt::entity bad = reg.create();
    reg.emplace<Name>(bad, "InfiniteLoop");
    reg.emplace<Transform>(bad);
    reg.emplace<ScriptComponent>(bad, ScriptComponent{ "loop.wat", true });

    ScriptSettings settings{};
    settings.instructionLimit = 50'000;

    ScriptWorld world;
    ASSERT_TRUE(world.SetBackend("Wasm", settings));
    world.SetScene(&scene);
    world.SetSourceResolver([](const std::string& path, std::string& out) {
        out = (path == "loop.wat") ? kInfiniteLoopWat : kCounterWat;
        return true;
    });

    world.Build(reg);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);

    world.Start(reg);
    // Tick once: e1 & e2 advance to 1.0 independently, while `bad` traps out of fuel!
    world.Update(reg, 1.0f);

    EXPECT_EQ(world.FailedCount(), 1u);
    EXPECT_NEAR(reg.get<Transform>(e1).position.x, 1.0f, 1e-3f);
    EXPECT_NEAR(reg.get<Transform>(e2).position.x, 1.0f, 1e-3f);

    // Disable e2, tick again: e1 advances to 2.0 while e2 stays at 1.0 (zero shared state!).
    reg.get<ScriptComponent>(e2).enabled = false;
    world.Update(reg, 1.0f);
    EXPECT_NEAR(reg.get<Transform>(e1).position.x, 2.0f, 1e-3f);
    EXPECT_NEAR(reg.get<Transform>(e2).position.x, 1.0f, 1e-3f);
    world.Clear();
}
