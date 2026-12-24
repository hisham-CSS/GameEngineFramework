// Scripting seam tests: ScriptBackendRegistry policy (ADR-026: C# is the sole
// authored scripting language and default backend; Lua is removed; Null is the
// always-available fallback) plus ScriptWorld's lifecycle, execution ordering,
// input latching, path sandboxing, and error-isolation contracts.
//
// Generic ScriptWorld invariants run against an in-process MockScriptBackend
// registered only for this test binary, so they run on every platform and
// configuration regardless of whether .NET or Wasmtime is installed.

#include <gtest/gtest.h>

#include "../Engine/src/core/Components.h"
#include "../Engine/src/core/InputMap.h"
#include "../Engine/src/script/IScriptBackend.h"
#include "../Engine/src/script/IScriptHost.h"
#include "../Engine/src/script/ScriptBackendRegistry.h"
#include "../Engine/src/script/ScriptComponent.h"
#include "../Engine/src/script/ScriptWorld.h"

#include <entt/entt.hpp>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

using namespace MyCoreEngine;

namespace {

    // Deterministic in-process test backend that exercises the full
    // IScriptBackend <-> IScriptHost seam without depending on any external
    // language runtime. Source text selects a tiny scripted behaviour token.
    class MockScriptBackend final : public IScriptBackend {
    public:
        const char* name() const override { return "Mock"; }
        const char* language() const override { return "Mock"; }

        bool initialize(const ScriptSettings&, IScriptHost* host) override {
            host_ = host;
            return host_ != nullptr;
        }
        void shutdown() override {
            scripts_.clear();
            host_ = nullptr;
        }

        ScriptId loadScript(const std::string& /*debugName*/,
                            const std::string& source,
                            ScriptError& err) override {
            err = {};
            if (source == "compile_error") {
                err.message = "mock syntax error";
                err.line = 1;
                return ScriptId::Invalid;
            }
            const uint64_t raw = nextId_++;
            Entry e;
            e.kind = source;
            scripts_[raw] = std::move(e);
            return static_cast<ScriptId>(raw);
        }

        void destroyScript(ScriptId id) override {
            scripts_.erase(static_cast<uint64_t>(id));
        }
        void destroyAllScripts() override { scripts_.clear(); }
        size_t scriptCount() const override { return scripts_.size(); }

        bool hasCallback(ScriptId id, ScriptCallback cb) const override {
            const auto it = scripts_.find(static_cast<uint64_t>(id));
            if (it == scripts_.end()) return false;
            const std::string& k = it->second.kind;
            if (k == "start_only") return cb == ScriptCallback::Start;
            return true;
        }

        bool callStart(ScriptId id, ScriptEntity self, ScriptError& err) override {
            auto it = scripts_.find(static_cast<uint64_t>(id));
            if (it == scripts_.end()) return false;
            Entry& e = it->second;
            if (e.kind == "move") {
                host_->setPosition(self, glm::vec3(1.f, 0.f, 0.f));
            } else if (e.kind == "dirty") {
                host_->setPosition(self, glm::vec3(5.f, 5.f, 5.f));
            } else if (e.kind == "start_only") {
                host_->setPosition(self, glm::vec3(2.f, 0.f, 0.f));
            } else if (e.kind == "seek") {
                const ScriptEntity t = host_->findByName("target");
                glm::vec3 p{};
                if (host_->isValid(t) && host_->getPosition(t, p)) {
                    host_->setPosition(self, p);
                }
            } else if (e.kind == "ghost") {
                const ScriptEntity g = host_->findByName("nobody");
                if (!host_->isValid(g)) host_->setPosition(self, glm::vec3(-1.f, 0.f, 0.f));
                host_->setPosition(g, glm::vec3(99.f, 99.f, 99.f));
                glm::vec3 p{};
                (void)host_->getPosition(g, p);
            } else if (e.kind == "late_start") {
                e.speed = 10.f;
                e.startRan = true;
            }
            (void)err;
            return true;
        }

        bool callUpdate(ScriptId id, ScriptEntity self, float dt, ScriptError& err) override {
            auto it = scripts_.find(static_cast<uint64_t>(id));
            if (it == scripts_.end()) return false;
            Entry& e = it->second;
            if (e.kind == "move") {
                glm::vec3 p{};
                host_->getPosition(self, p);
                host_->setPosition(self, p + glm::vec3(0.f, dt, 0.f));
            } else if (e.kind == "count") {
                e.counter += 1;
                host_->setPosition(self, glm::vec3(static_cast<float>(e.counter), 0.f, 0.f));
            } else if (e.kind == "step_x") {
                glm::vec3 p{};
                host_->getPosition(self, p);
                host_->setPosition(self, p + glm::vec3(1.f, 0.f, 0.f));
            } else if (e.kind == "boom") {
                err.message = "kaboom";
                return false;
            } else if (e.kind == "both") {
                glm::vec3 p{};
                host_->getPosition(self, p);
                host_->setPosition(self, p + glm::vec3(1.f, 0.f, 0.f));
            } else if (e.kind == "unbound_fly") {
                (void)host_->isActionDown("Fly");
            } else if (e.kind == "late_start") {
                if (!e.startRan) {
                    err.message = "OnUpdate ran before OnStart";
                    return false;
                }
                glm::vec3 p{};
                host_->getPosition(self, p);
                host_->setPosition(self, p + glm::vec3(e.speed * dt, 0.f, 0.f));
            } else if (e.kind == "talk") {
                host_->log(self, "info", "hello");
                host_->log(self, "info", "printed");
                host_->log(self, "warn", "careful");
            }
            return true;
        }

        bool callFixedUpdate(ScriptId id, ScriptEntity self, float /*fixedDt*/,
                             ScriptError& err) override {
            auto it = scripts_.find(static_cast<uint64_t>(id));
            if (it == scripts_.end()) return false;
            const Entry& e = it->second;
            if (e.kind == "both") {
                glm::vec3 p{};
                host_->getPosition(self, p);
                host_->setPosition(self, p + glm::vec3(0.f, 1.f, 0.f));
            } else if (e.kind == "jump_press") {
                if (host_->wasActionPressed("Jump")) {
                    glm::vec3 p{};
                    host_->getPosition(self, p);
                    host_->setPosition(self, p + glm::vec3(1.f, 0.f, 0.f));
                }
            }
            (void)err;
            return true;
        }

        bool callDestroy(ScriptId id, ScriptEntity self, ScriptError& err) override {
            auto it = scripts_.find(static_cast<uint64_t>(id));
            if (it == scripts_.end()) return true;
            if (it->second.kind == "destroy_mark") {
                host_->setPosition(self, glm::vec3(42.f, 0.f, 0.f));
            }
            (void)err;
            return true;
        }

        bool callCollision(ScriptId id, ScriptEntity self,
                           const ScriptCollision& hit, ScriptError& err) override {
            auto it = scripts_.find(static_cast<uint64_t>(id));
            if (it == scripts_.end()) return false;
            if (it->second.kind == "hit_record") {
                const char* otherName = host_->getName(hit.other);
                const float len = otherName ? static_cast<float>(std::string(otherName).size()) : 0.f;
                host_->setPosition(self, glm::vec3(len, hit.impulse, 0.f));
            } else if (it->second.kind == "hit_mark") {
                host_->setPosition(self, glm::vec3(99.f, 0.f, 0.f));
            }
            (void)err;
            return true;
        }

    private:
        struct Entry {
            std::string kind;
            int   counter = 0;
            float speed = 0.f;
            bool  startRan = false;
        };
        IScriptHost* host_ = nullptr;
        uint64_t nextId_ = 1;
        std::unordered_map<uint64_t, Entry> scripts_;
    };

    void ensureMockBackendRegistered() {
        RegisterBuiltinScriptBackends();
        if (!ScriptBackendRegistry::IsRegistered("Mock")) {
            ScriptBackendRegistry::Register("Mock", [] {
                return std::unique_ptr<IScriptBackend>(new MockScriptBackend());
            });
        }
    }

    // Fixture holding a registry, a world, and a name -> source table.
    struct ScriptFixture {
        entt::registry reg;
        ScriptWorld    world;
        std::map<std::string, std::string> sources;

        ScriptFixture() {
            ensureMockBackendRegistered();
            world.SetSourceResolver([this](const std::string& p, std::string& out) {
                auto it = sources.find(p);
                if (it == sources.end()) return false;
                out = it->second;
                return true;
            });
        }

        entt::entity makeEntity(const char* name, const char* scriptPath) {
            const entt::entity e = reg.create();
            reg.emplace<Name>(e, Name{ name });
            reg.emplace<Transform>(e);
            if (scriptPath) reg.emplace<ScriptComponent>(e, ScriptComponent{ scriptPath, true });
            return e;
        }

        glm::vec3 pos(entt::entity e) { return reg.get<Transform>(e).position; }
    };

    // Scripted keyboard, same seam test_input_map uses.
    class FakeInput : public InputMap {
    public:
        std::unordered_map<int, bool> keys;
    protected:
        bool pollKey(GLFWwindow*, int key) const override {
            auto it = keys.find(key);
            return it != keys.end() && it->second;
        }
        bool pollMouseButton(GLFWwindow*, int) const override { return false; }
        bool pollGamepad(GLFWgamepadstate&) const override { return false; }
    };

} // namespace

// ---------------------------------------------------------------- registry

TEST(ScriptRegistry, NullBackendIsAlwaysAvailable) {
    RegisterBuiltinScriptBackends();
    // The whole point of the Null backend: a build with no language runtime
    // still has a working scripting subsystem that does nothing.
    EXPECT_TRUE(ScriptBackendRegistry::IsRegistered("Null"));
    EXPECT_NE(ScriptBackendRegistry::Create("Null"), nullptr);
}

TEST(ScriptRegistry, LuaBackendIsRemovedAndDefaultPrefersCSharp) {
    // ADR-026: C# is the lone authored scripting language and the default
    // backend whenever CoreCLR is compiled in; Lua is removed.
    RegisterBuiltinScriptBackends();
    EXPECT_FALSE(ScriptBackendRegistry::IsRegistered("Lua"))
        << "Lua backend is still registered after ADR-026 removed it";
    EXPECT_EQ(ScriptBackendRegistry::Create("Lua"), nullptr)
        << "ScriptBackendRegistry::Create(\"Lua\") must return nullptr";

    const std::string def = DefaultScriptBackendName();
    if (ScriptBackendRegistry::IsRegistered("CSharp")) {
        EXPECT_EQ(def, "CSharp")
            << "DefaultScriptBackendName() returned '" << def
            << "' instead of 'CSharp' when CoreCLR is compiled in";
    } else {
        EXPECT_EQ(def, "Null")
            << "DefaultScriptBackendName() returned '" << def
            << "' instead of 'Null' when CoreCLR is absent";
    }
}

TEST(ScriptRegistry, UnknownBackendFailsCleanly) {
    ScriptWorld w;
    EXPECT_FALSE(w.SetBackend("Brainfuck"));
    // Must be EMPTY, not half-built: a failed SetBackend that left a backend
    // installed would run scripts against a runtime the caller rejected.
    EXPECT_FALSE(w.HasBackend());
    EXPECT_EQ(w.InstanceCount(), 0u);
}

TEST(ScriptRegistry, RegistrationIsIdempotent) {
    RegisterBuiltinScriptBackends();
    const size_t before = ScriptBackendRegistry::Available().size();
    RegisterBuiltinScriptBackends();
    // Called from both editor and player; must not duplicate list entries.
    EXPECT_EQ(ScriptBackendRegistry::Available().size(), before);
}

// ------------------------------------------------------------- ScriptWorld

TEST(ScriptWorld, BuildsOneInstancePerScriptedEntity) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Null"));
    f.sources["a.cs"] = "";
    f.makeEntity("scripted1", "a.cs");
    f.makeEntity("scripted2", "a.cs");
    f.makeEntity("plain", nullptr);

    f.world.Build(f.reg);
    EXPECT_EQ(f.world.InstanceCount(), 2u);
    EXPECT_EQ(f.world.FailedCount(), 0u);
}

TEST(ScriptWorld, MissingSourceFailsThatEntityOnly) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Null"));
    f.sources["good.cs"] = "";
    f.makeEntity("ok", "good.cs");
    f.makeEntity("broken", "does_not_exist.cs");

    f.world.Build(f.reg);
    EXPECT_EQ(f.world.InstanceCount(), 2u);
    // One bad path must not take down the other entity's script.
    EXPECT_EQ(f.world.FailedCount(), 1u);
}

TEST(ScriptWorld, RebuildDoesNotLeaveStaleInstances) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Null"));
    f.sources["a.cs"] = "";
    f.makeEntity("one", "a.cs");
    f.world.Build(f.reg);
    ASSERT_EQ(f.world.InstanceCount(), 1u);

    // Mimic a bulk restore (play-stop / undo): clear and resurrect. Every
    // cached entity->instance pair is stale even though handles look alike.
    f.reg.clear();
    f.makeEntity("one", "a.cs");
    f.makeEntity("two", "a.cs");
    f.world.Rebuild(f.reg);

    EXPECT_EQ(f.world.InstanceCount(), 2u);
}

TEST(ScriptWorld, RunsStartAndUpdate) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Move.cs"] = "move";
    const entt::entity e = f.makeEntity("mover", "Move.cs");

    f.world.Build(f.reg);
    ASSERT_EQ(f.world.FailedCount(), 0u) << "script failed to load";

    f.world.Start(f.reg);
    EXPECT_FLOAT_EQ(f.pos(e).x, 1.0f);

    f.world.Update(f.reg, 0.5f);
    f.world.Update(f.reg, 0.5f);
    EXPECT_FLOAT_EQ(f.pos(e).y, 1.0f);
    EXPECT_EQ(f.world.FailedCount(), 0u);
}

TEST(ScriptWorld, WritingATransformMarksItDirty) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Dirty.cs"] = "dirty";
    const entt::entity e = f.makeEntity("m", "Dirty.cs");

    f.world.Build(f.reg);
    f.reg.get<Transform>(e).dirty = false; // simulate a resolved hierarchy
    f.world.Start(f.reg);

    // Without the dirty flag the hierarchy keeps the STALE world matrix, so
    // the object renders and collides at its old position while its
    // component says otherwise -- a silent desync.
    EXPECT_TRUE(f.reg.get<Transform>(e).dirty);
}

TEST(ScriptWorld, EachEntityGetsItsOwnInstance) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Count.cs"] = "count";
    const entt::entity a = f.makeEntity("a", "Count.cs");
    const entt::entity b = f.makeEntity("b", "Count.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.Update(f.reg, 0.1f);

    EXPECT_FLOAT_EQ(f.pos(a).x, 1.0f);
    EXPECT_FLOAT_EQ(f.pos(b).x, 1.0f) << "entities are sharing a script instance";
}

TEST(ScriptWorld, CompileErrorIsReportedAndDisablesOnlyThatScript) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Bad.cs"]  = "compile_error";
    f.sources["Good.cs"] = "step_x";
    f.makeEntity("bad", "Bad.cs");
    const entt::entity good = f.makeEntity("good", "Good.cs");

    f.world.Build(f.reg);
    EXPECT_EQ(f.world.FailedCount(), 1u);

    f.world.Start(f.reg);
    f.world.Update(f.reg, 0.1f);
    // The healthy script still runs. A broken file is normal authoring input,
    // not a reason to stop the whole scene.
    EXPECT_FLOAT_EQ(f.pos(good).x, 1.0f);
}

TEST(ScriptWorld, RuntimeErrorDisablesScriptAfterFirstFailure) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Boom.cs"] = "boom";
    f.makeEntity("boom", "Boom.cs");

    f.world.Build(f.reg);
    EXPECT_EQ(f.world.FailedCount(), 0u) << "should load cleanly";

    f.world.Start(f.reg);
    f.world.ClearMessages();
    f.world.Update(f.reg, 0.1f);
    EXPECT_EQ(f.world.FailedCount(), 1u);
    const size_t afterFirst = f.world.DrainMessages().size();
    EXPECT_GE(afterFirst, 1u) << "the failure must be reported";

    // A broken script must not re-log every frame; at 60fps that buries the
    // console in seconds and makes the real first error unfindable.
    for (int i = 0; i < 10; ++i) f.world.Update(f.reg, 0.1f);
    EXPECT_EQ(f.world.DrainMessages().size(), afterFirst) << "error is spamming";
}

TEST(ScriptWorld, DisabledScriptDoesNotRunButStillLoads) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Step.cs"] = "step_x";
    const entt::entity e = f.makeEntity("m", "Step.cs");
    f.reg.get<ScriptComponent>(e).enabled = false;

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.Update(f.reg, 0.1f);

    EXPECT_FLOAT_EQ(f.pos(e).x, 0.0f) << "disabled script ran";
    // Still loaded, so errors surface in the editor immediately rather than
    // only once the author remembers to tick the box.
    EXPECT_EQ(f.world.InstanceCount(), 1u);
}

TEST(ScriptWorld, ScriptWithoutOnUpdateIsHarmless) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["StartOnly.cs"] = "start_only";
    const entt::entity e = f.makeEntity("s", "StartOnly.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    for (int i = 0; i < 5; ++i) f.world.Update(f.reg, 0.1f);

    EXPECT_FLOAT_EQ(f.pos(e).x, 2.0f);
    EXPECT_EQ(f.world.FailedCount(), 0u) << "a missing hook must not be an error";
}

TEST(ScriptWorld, FindByNameReachesAnotherEntity) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Seek.cs"] = "seek";
    const entt::entity seeker = f.makeEntity("seeker", "Seek.cs");
    const entt::entity target = f.makeEntity("target", nullptr);
    f.reg.get<Transform>(target).position = glm::vec3(7.f, 8.f, 9.f);

    f.world.Build(f.reg);
    f.world.Start(f.reg);

    EXPECT_FLOAT_EQ(f.pos(seeker).x, 7.0f);
    EXPECT_FLOAT_EQ(f.pos(seeker).z, 9.0f);
}

TEST(ScriptWorld, LookupOfMissingEntityIsSafe) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    // Calling methods on a handle to nothing must be a no-op, not a crash:
    // scripts hold entity ids across frames and objects get destroyed.
    f.sources["Ghost.cs"] = "ghost";
    const entt::entity e = f.makeEntity("g", "Ghost.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);

    EXPECT_EQ(f.world.FailedCount(), 0u);
    EXPECT_FLOAT_EQ(f.pos(e).x, -1.0f);
}

TEST(ScriptWorld, CollisionReachesBothSidesWithTheOtherEntity) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    // Each side records the OTHER entity's name length, proving the pairing
    // is not simply echoing `self` back.
    f.sources["Hit.cs"] = "hit_record";
    const entt::entity a = f.makeEntity("aaa", "Hit.cs");     // 3 chars
    const entt::entity b = f.makeEntity("bbbbb", "Hit.cs");   // 5 chars

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.DispatchCollision(a, b, "begin", false, glm::vec3(0.f), glm::vec3(0, 1, 0), 4.5f);

    EXPECT_FLOAT_EQ(f.pos(a).x, 5.0f) << "a should see b";
    EXPECT_FLOAT_EQ(f.pos(b).x, 3.0f) << "b should see a";
    EXPECT_FLOAT_EQ(f.pos(a).y, 4.5f) << "impulse did not reach the script";
}

TEST(ScriptWorld, DestroyHookFiresOnClear) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Destroy.cs"] = "destroy_mark";
    const entt::entity e = f.makeEntity("d", "Destroy.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.Clear();

    // Entities outlive the script world here, so the write must have landed.
    EXPECT_FLOAT_EQ(f.pos(e).x, 42.0f);
}

TEST(ScriptWorld, FixedUpdateIsSeparateFromUpdate) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Both.cs"] = "both";
    const entt::entity e = f.makeEntity("b", "Both.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.Update(f.reg, 0.016f);
    f.world.FixedUpdate(f.reg, 0.02f);
    f.world.FixedUpdate(f.reg, 0.02f);

    EXPECT_FLOAT_EQ(f.pos(e).x, 1.0f);
    EXPECT_FLOAT_EQ(f.pos(e).y, 2.0f);
}

TEST(ScriptWorld, PressReachesTheScriptFromTheFixedTick) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));

    FakeInput in;
    BindDefaultActions(in);
    f.world.SetInput(&in);

    f.sources["Jump.cs"] = "jump_press";
    const entt::entity e = f.makeEntity("jumper", "Jump.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);

    in.keys[GLFW_KEY_SPACE] = true;
    in.update(nullptr);

    // One press, but this frame runs THREE fixed ticks (a stalled frame).
    // Only the first tick's phase may see it, or one tap becomes a triple jump.
    in.beginInputPhase(); f.world.FixedUpdate(f.reg, 1.f / 60.f);
    in.beginInputPhase(); f.world.FixedUpdate(f.reg, 1.f / 60.f);
    in.beginInputPhase(); f.world.FixedUpdate(f.reg, 1.f / 60.f);
    EXPECT_FLOAT_EQ(f.pos(e).x, 1.0f) << "one press produced multiple jumps";

    // Now the reverse: the key goes down on a frame that runs NO tick, and
    // the tick arrives a frame later. The press must not be lost.
    in.keys[GLFW_KEY_SPACE] = false;
    in.update(nullptr);
    in.keys[GLFW_KEY_SPACE] = true;
    in.update(nullptr);   // down-edge frame, no tick runs
    in.update(nullptr);   // still held; frame-scoped edge is gone
    in.beginInputPhase();
    f.world.FixedUpdate(f.reg, 1.f / 60.f);
    EXPECT_FLOAT_EQ(f.pos(e).x, 2.0f) << "press was dropped by a zero-tick frame";
}

TEST(ScriptWorld, EveryScriptedEntitySeesTheSamePress) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));

    FakeInput in;
    BindDefaultActions(in);
    f.world.SetInput(&in);

    f.sources["Jump.cs"] = "jump_press";
    const entt::entity a = f.makeEntity("a", "Jump.cs");
    const entt::entity b = f.makeEntity("b", "Jump.cs");
    const entt::entity c = f.makeEntity("c", "Jump.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);

    in.keys[GLFW_KEY_SPACE] = true;
    in.update(nullptr);
    in.beginInputPhase();
    f.world.FixedUpdate(f.reg, 1.f / 60.f);

    EXPECT_FLOAT_EQ(f.pos(a).x, 1.0f);
    EXPECT_FLOAT_EQ(f.pos(b).x, 1.0f) << "second entity was starved of the press";
    EXPECT_FLOAT_EQ(f.pos(c).x, 1.0f) << "third entity was starved of the press";
}

TEST(ScriptWorld, UnboundActionWarnsOnceInsteadOfFailingSilently) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));

    FakeInput in;
    BindDefaultActions(in); // deliberately does NOT bind "Fly"
    f.world.SetInput(&in);

    f.sources["Fly.cs"] = "unbound_fly";
    f.makeEntity("f", "Fly.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.ClearMessages();

    for (int i = 0; i < 10; ++i) f.world.Update(f.reg, 0.016f);

    // Exactly one warning: enough to find the bug, not enough to bury the log.
    const auto& msgs = f.world.DrainMessages();
    int warnings = 0;
    for (const auto& m : msgs) {
        if (m.find("Fly") != std::string::npos) ++warnings;
    }
    EXPECT_EQ(warnings, 1) << "expected exactly one unbound-action warning";
    EXPECT_EQ(f.world.FailedCount(), 0u) << "an unbound action must not fail the script";
}

TEST(ScriptWorld, ScriptPathTraversalIsRejected) {
    // Uses the REAL default resolver (no injected sources), so the containment
    // check in defaultResolve_ is what is under test.
    entt::registry reg;
    ScriptWorld world;
    ensureMockBackendRegistered();
    ScriptSettings s;
    s.scriptDirectory = "Exported/Scripts";
    ASSERT_TRUE(world.SetBackend("Mock", s));

    std::vector<const char*> evilPaths = {
        "../../../etc/passwd",
        "/etc/shadow",
    };
#ifdef _WIN32
    evilPaths.push_back(R"(..\..\windows\system32\x)");
#endif
    for (const char* evil : evilPaths) {
        reg.clear();
        const entt::entity e = reg.create();
        reg.emplace<Name>(e, Name{ "evil" });
        reg.emplace<Transform>(e);
        reg.emplace<ScriptComponent>(e, ScriptComponent{ evil, true });
        world.Rebuild(reg);
        // The instance is created but must have FAILED to resolve -- the path
        // never reaches the filesystem read.
        EXPECT_EQ(world.FailedCount(), 1u) << "traversal path accepted: " << evil;
    }
}

// A disabled script must be disabled for EVERY hook, not just the ticking
// ones. Update and FixedUpdate checked ScriptComponent::enabled; collision
// dispatch did not -- and Build deliberately loads disabled scripts (so their
// errors surface immediately), so the instance is fully live.
TEST(ScriptWorld, DisabledScriptDoesNotReceiveCollisions) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Hit.cs"] = "hit_mark";
    const entt::entity off = f.makeEntity("off", "Hit.cs");
    const entt::entity on  = f.makeEntity("on",  "Hit.cs");
    f.reg.get<ScriptComponent>(off).enabled = false;

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.DispatchCollision(off, on, "begin", false, glm::vec3(0.f),
                              glm::vec3(0, 1, 0), 4.5f);

    EXPECT_FLOAT_EQ(f.pos(off).x, 0.0f)
        << "a DISABLED script ran its OnCollision";
    EXPECT_FLOAT_EQ(f.pos(on).x, 99.0f)
        << "the enabled side stopped receiving collisions -- the gate is too wide";
}

// Enabling a script mid-session must still run OnStart before anything else.
// Start() skips disabled instances and leaves `started` false, but the
// Inspector's Enabled checkbox is live during Play, so ticking it used to run
// OnUpdate against state OnStart never initialised.
TEST(ScriptWorld, EnablingMidSessionStartsBeforeTheFirstUpdate) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Late.cs"] = "late_start";
    const entt::entity e = f.makeEntity("late", "Late.cs");
    f.reg.get<ScriptComponent>(e).enabled = false;

    f.world.Build(f.reg);
    f.world.Start(f.reg);          // skipped: still disabled
    f.world.Update(f.reg, 0.1f);
    ASSERT_FLOAT_EQ(f.pos(e).x, 0.0f) << "the disabled script ran";

    // The author ticks Enabled in the Inspector, mid-Play.
    f.reg.get<ScriptComponent>(e).enabled = true;
    f.world.Update(f.reg, 0.1f);

    EXPECT_EQ(f.world.FailedCount(), 0u)
        << "OnUpdate ran before OnStart, so it used state that was never set up";
    EXPECT_FLOAT_EQ(f.pos(e).x, 1.0f)
        << "the script did not move as OnStart configured it";
}

TEST(ScriptWorld, LogLinesNameTheCallingEntity) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Talk.cs"] = "talk";
    f.makeEntity("Turret", "Talk.cs");
    f.makeEntity("Door",   "Talk.cs");

    f.world.Build(f.reg);
    f.world.Start(f.reg);
    f.world.ClearMessages();
    f.world.Update(f.reg, 0.1f);

    const auto& msgs = f.world.DrainMessages();
    ASSERT_FALSE(msgs.empty()) << "nothing was logged at all";

    int turret = 0, door = 0, anonymous = 0;
    for (const std::string& m : msgs) {
        if (m.find("Turret:") != std::string::npos) ++turret;
        if (m.find("Door:")   != std::string::npos) ++door;
        if (m.find("<entity>") != std::string::npos) ++anonymous;
    }

    EXPECT_EQ(anonymous, 0)
        << anonymous << " of " << msgs.size() << " log line(s) could not say which entity wrote them";
    EXPECT_EQ(turret, 3) << "Turret's three log calls were not all attributed to it";
    EXPECT_EQ(door, 3)   << "Door's three log calls were not all attributed to it";
}

// SCRIPT EXECUTION ORDER IS GAMEPLAY ORDER, so it must not depend on EnTT's
// internal pool layout.
//
// Build() walked reg.view<ScriptComponent>(), which yields POOL order. A pool is
// permuted by swap_and_pop whenever a component is removed, so deleting one
// scripted entity silently reorders the rest -- and two scripts that touch the
// same state resolve differently under a different order, with nothing in the
// scene file to explain it. Under rollback the same divergence appears between
// two peers who removed entities in a different sequence.
//
// The fix is to sort by ENTITY INDEX. Not the raw handle: version bits sit above
// the index and reset on load.
TEST(ScriptWorld, ExecutionOrderIsByEntityIndexNotPoolOrder) {
    ScriptFixture f;
    ASSERT_TRUE(f.world.SetBackend("Mock"));
    f.sources["Noop.cs"] = "noop";

    std::vector<entt::entity> made;
    for (int i = 0; i < 6; ++i)
        made.push_back(f.makeEntity(("e" + std::to_string(i)).c_str(), "Noop.cs"));

    // PERMUTE THE POOL. Removing a component from the middle makes EnTT
    // swap_and_pop the LAST element into the hole, so pool order stops matching
    // creation order. This is the ordinary consequence of deleting an entity.
    f.reg.remove<ScriptComponent>(made[1]);
    f.reg.remove<ScriptComponent>(made[3]);

    // Prove the premise: the view really does not yield ascending index now.
    std::vector<std::uint32_t> viewOrder;
    for (auto [e, sc] : f.reg.view<ScriptComponent>().each())
        viewOrder.push_back(static_cast<std::uint32_t>(entt::to_entity(e)));
    std::vector<std::uint32_t> ascending = viewOrder;
    std::sort(ascending.begin(), ascending.end());
    ASSERT_NE(viewOrder, ascending)
        << "EnTT no longer permutes pool order on removal, so this test cannot"
           " distinguish pool order from index order -- re-read the comment above";

    f.world.Build(f.reg);

    std::vector<std::uint32_t> ran;
    for (const auto& st : f.world.Statuses())
        ran.push_back(static_cast<std::uint32_t>(entt::to_entity(st.entity)));

    EXPECT_EQ(ran, ascending)
        << "scripts run in EnTT pool order, so removing an unrelated entity"
           " reorders gameplay";
}
