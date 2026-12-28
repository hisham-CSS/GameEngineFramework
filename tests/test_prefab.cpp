#include <gtest/gtest.h>
#include "Engine.h"

#include <filesystem>

using namespace MyCoreEngine;

namespace {
    std::string tempPrefabPath(const char* name) {
        return (std::filesystem::temp_directory_path() / name).string();
    }
}

TEST(Prefab, CaptureSaveInstantiateAndRevertHierarchy) {
    const std::string path = tempPrefabPath("cse_test_turret.prefab");

    Scene author;
    auto base = author.createEntity();
    base.addComponent<Name>().value = "TurretBase";
    auto& bxf = base.addComponent<Transform>();
    bxf.position = glm::vec3(0.f, 1.f, 0.f);
    auto& light = base.addComponent<LightComponent>();
    light.intensity = 25.f;
    light.range = 30.f;

    auto barrel = author.createEntity();
    barrel.addComponent<Name>().value = "Barrel";
    auto& kxf = barrel.addComponent<Transform>();
    kxf.position = glm::vec3(0.f, 0.5f, -1.f);
    barrel.addComponent<Parent>(Parent{ base });

    PrefabAsset captured = PrefabSystem::CaptureFromEntity(author.registry, base);
    ASSERT_EQ(captured.nodes.size(), 2u);
    ASSERT_TRUE(PrefabSystem::Save(captured, path));

    Scene runtime;
    const glm::vec3 spawnPos(10.f, 0.f, -5.f);
    entt::entity instRoot = PrefabSystem::Instantiate(runtime, nullptr, path, &spawnPos);
    ASSERT_TRUE(instRoot != entt::null);
    ASSERT_TRUE(runtime.registry.valid(instRoot));
    EXPECT_EQ(runtime.registry.get<Name>(instRoot).value, "TurretBase");
    EXPECT_EQ(runtime.registry.get<Transform>(instRoot).position, spawnPos);
    EXPECT_FLOAT_EQ(runtime.registry.get<LightComponent>(instRoot).intensity, 25.f);

    // Child exists and is parented to instRoot
    int childCount = 0;
    for (auto e : runtime.registry.view<Parent>()) {
        if (runtime.registry.get<Parent>(e).value == instRoot) {
            ++childCount;
            EXPECT_EQ(runtime.registry.get<Name>(e).value, "Barrel");
            EXPECT_EQ(runtime.registry.get<Transform>(e).position, glm::vec3(0.f, 0.5f, -1.f));
        }
    }
    EXPECT_EQ(childCount, 1);

    // Override intensity on instance, verify diff detects it, then revert (keeping spawnPos)
    runtime.registry.get<LightComponent>(instRoot).intensity = 99.f;
    PrefabAsset loaded;
    ASSERT_TRUE(PrefabSystem::Load(path, loaded));
    const auto overrides = PrefabSystem::ComputeNodeOverrides(runtime.registry, instRoot, loaded);
    ASSERT_EQ(overrides.count("LightComponent"), 1u);
    EXPECT_FLOAT_EQ(std::get<float>(overrides.at("LightComponent").at("intensity")), 99.f);

    ASSERT_TRUE(PrefabSystem::RevertNode(runtime.registry, nullptr, instRoot, loaded, /*preserveRootPosition=*/true));
    EXPECT_FLOAT_EQ(runtime.registry.get<LightComponent>(instRoot).intensity, 25.f);
    EXPECT_EQ(runtime.registry.get<Transform>(instRoot).position, spawnPos);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST(Prefab, NestedPrefabWithSparseOverridesAndCycleGuard) {
    const std::string wheelPath = tempPrefabPath("cse_test_wheel.prefab");
    const std::string carPath   = tempPrefabPath("cse_test_car.prefab");
    const std::string cycleA    = tempPrefabPath("cse_test_cycle_a.prefab");
    const std::string cycleB    = tempPrefabPath("cse_test_cycle_b.prefab");

    // 1. Author inner prefab (Wheel)
    {
        Scene s;
        auto w = s.createEntity();
        w.addComponent<Name>().value = "Wheel";
        w.addComponent<Transform>().scale = glm::vec3(0.5f);
        auto& rb = w.addComponent<RigidBody>();
        rb.mass = 5.f;
        rb.friction = 0.8f;
        ASSERT_TRUE(PrefabSystem::Save(PrefabSystem::CaptureFromEntity(s.registry, w), wheelPath));
    }

    // 2. Author outer prefab (Car) nesting Wheel with overridden mass
    {
        Scene s;
        auto car = s.createEntity();
        car.addComponent<Name>().value = "Car";
        car.addComponent<Transform>();

        entt::entity wheelInst = PrefabSystem::Instantiate(s, nullptr, wheelPath);
        ASSERT_TRUE(wheelInst != entt::null);
        s.registry.emplace<Parent>(wheelInst, Parent{ car });
        s.registry.get<RigidBody>(wheelInst).mass = 12.f; // override!

        PrefabAsset carAsset = PrefabSystem::CaptureFromEntity(s.registry, car);
        ASSERT_EQ(carAsset.nodes.size(), 2u);
        EXPECT_EQ(carAsset.nodes[1].nestedPrefabPath, wheelPath);
        ASSERT_TRUE(PrefabSystem::Save(carAsset, carPath));
    }

    // 3. Instantiate Car and verify nested wheel kept friction=0.8 AND mass override=12.0
    {
        Scene runtime;
        entt::entity carEnt = PrefabSystem::Instantiate(runtime, nullptr, carPath);
        ASSERT_TRUE(carEnt != entt::null);
        bool foundWheel = false;
        for (auto e : runtime.registry.view<Parent, RigidBody>()) {
            if (runtime.registry.get<Parent>(e).value == carEnt) {
                foundWheel = true;
                EXPECT_FLOAT_EQ(runtime.registry.get<RigidBody>(e).mass, 12.f);
                EXPECT_FLOAT_EQ(runtime.registry.get<RigidBody>(e).friction, 0.8f);
            }
        }
        EXPECT_TRUE(foundWheel);
    }

    // 4. Cyclic nested prefabs fail safely without infinite recursion
    {
        PrefabAsset a; a.name = "A";
        a.nodes.push_back(PrefabNode{ "root", -1, false, "", "", {} });
        a.nodes.push_back(PrefabNode{ "child", 0, false, "", cycleB, {} });
        ASSERT_TRUE(PrefabSystem::Save(a, cycleA));

        PrefabAsset b; b.name = "B";
        b.nodes.push_back(PrefabNode{ "root", -1, false, "", "", {} });
        b.nodes.push_back(PrefabNode{ "child", 0, false, "", cycleA, {} });
        ASSERT_TRUE(PrefabSystem::Save(b, cycleB));

        Scene s;
        EXPECT_TRUE(PrefabSystem::Instantiate(s, nullptr, cycleA) == entt::null);
    }

    std::error_code ec;
    std::filesystem::remove(wheelPath, ec);
    std::filesystem::remove(carPath, ec);
    std::filesystem::remove(cycleA, ec);
    std::filesystem::remove(cycleB, ec);
}

TEST(Prefab, PreservesAnimatorGraphAndScriptValuesAcrossSaveInstantiateRevertAndApply) {
    // EV2.5: PrefabSystem must preserve full AnimatorComponent graphs (states,
    // 1D blend trees, transitions, conditions, float/bool params) and all six
    // authored ScriptComponent [SerializeField] property maps across Capture,
    // Save, Load, Instantiate, RevertNode, and ApplyToPrefab.
    const std::string path = tempPrefabPath("cse_test_hero_ev25.prefab");

    Scene author;
    auto hero = author.createEntity();
    hero.addComponent<Name>().value = "Hero";
    hero.addComponent<Transform>().position = glm::vec3(1.f, 2.f, 3.f);

    auto& sc = hero.addComponent<ScriptComponent>();
    sc.path = "HeroController.cs";
    sc.enabled = true;
    sc.floatProps["moveSpeed"]  = 7.5f;
    sc.floatProps["gravity"]    = -18.0f;
    sc.boolProps["doubleJump"]  = true;
    sc.intProps["maxLives"]     = 3;
    sc.vec3Props["spawnOffset"] = { 1.0f, 2.0f, 3.0f };
    sc.colorProps["tint"]       = { 0.25f, 0.5f, 0.75f, 1.0f };
    sc.stringProps["heroTitle"] = "Sir Splat";

    auto& ac = hero.addComponent<AnimatorComponent>();
    ac.enabled           = true;
    ac.playing           = true;
    ac.previewInEditMode = false;
    ac.sampleRateHz      = 60.0f;
    ac.globalSpeed       = 1.25f;
    ac.defaultState      = "Locomotion";

    AnimState loco;
    loco.name       = "Locomotion";
    loco.blendParam = "speed";
    loco.speed      = 1.1f;
    loco.loop       = true;
    loco.blendNodes = { { 0.0f, "idle" }, { 4.0f, "run" } };
    ac.states.push_back(loco);

    AnimState jump;
    jump.name     = "Jump";
    jump.clipName = "jump";
    jump.speed    = 1.0f;
    jump.loop     = false;
    ac.states.push_back(jump);

    AnimTransition toJump;
    toJump.fromState        = "Locomotion";
    toJump.toState          = "Jump";
    toJump.crossfadeSeconds = 0.2f;
    toJump.hasExitTime      = false;
    toJump.conditions       = {
        { "speed",    AnimCompareOp::FloatGreater, 0.5f },
        { "grounded", AnimCompareOp::BoolFalse,    0.0f },
    };
    ac.transitions.push_back(toJump);

    AnimTransition backLoco;
    backLoco.fromState        = "Jump";
    backLoco.toState          = "Locomotion";
    backLoco.crossfadeSeconds = 0.12f;
    backLoco.hasExitTime      = true;
    backLoco.exitTime         = 0.85f;
    backLoco.conditions       = {
        { "land", AnimCompareOp::Trigger, 0.0f },
    };
    ac.transitions.push_back(backLoco);

    ac.floatParams["speed"]   = 2.5f;
    ac.boolParams["grounded"] = true;

    PrefabAsset captured = PrefabSystem::CaptureFromEntity(author.registry, hero);
    ASSERT_TRUE(PrefabSystem::Save(captured, path));

    Scene runtime;
    const glm::vec3 spawnPos(10.f, 0.f, -4.f);
    entt::entity inst = PrefabSystem::Instantiate(runtime, nullptr, path, &spawnPos);
    ASSERT_TRUE(inst != entt::null);

    // 1. All six ScriptComponent [SerializeField] maps survive round-trip.
    ASSERT_TRUE(runtime.registry.all_of<ScriptComponent>(inst));
    const auto& rsc = runtime.registry.get<ScriptComponent>(inst);
    EXPECT_EQ(rsc.path, "HeroController.cs");
    EXPECT_TRUE(rsc.enabled);
    ASSERT_EQ(rsc.floatProps.count("moveSpeed"), 1u);
    EXPECT_FLOAT_EQ(rsc.floatProps.at("moveSpeed"), 7.5f);
    ASSERT_EQ(rsc.floatProps.count("gravity"), 1u);
    EXPECT_FLOAT_EQ(rsc.floatProps.at("gravity"), -18.0f);
    ASSERT_EQ(rsc.boolProps.count("doubleJump"), 1u);
    EXPECT_TRUE(rsc.boolProps.at("doubleJump"));
    ASSERT_EQ(rsc.intProps.count("maxLives"), 1u);
    EXPECT_EQ(rsc.intProps.at("maxLives"), 3);
    ASSERT_EQ(rsc.vec3Props.count("spawnOffset"), 1u);
    EXPECT_FLOAT_EQ(rsc.vec3Props.at("spawnOffset")[1], 2.0f);
    ASSERT_EQ(rsc.colorProps.count("tint"), 1u);
    EXPECT_FLOAT_EQ(rsc.colorProps.at("tint")[2], 0.75f);
    ASSERT_EQ(rsc.stringProps.count("heroTitle"), 1u);
    EXPECT_EQ(rsc.stringProps.at("heroTitle"), "Sir Splat");

    // 2. Full AnimatorComponent graph (states, blendNodes, transitions, conditions, params) survives.
    ASSERT_TRUE(runtime.registry.all_of<AnimatorComponent>(inst));
    const auto& rac = runtime.registry.get<AnimatorComponent>(inst);
    EXPECT_EQ(rac.defaultState, "Locomotion");
    EXPECT_FLOAT_EQ(rac.globalSpeed, 1.25f);
    EXPECT_FALSE(rac.previewInEditMode);
    ASSERT_EQ(rac.states.size(), 2u);
    EXPECT_EQ(rac.states[0].name, "Locomotion");
    EXPECT_EQ(rac.states[0].blendParam, "speed");
    EXPECT_FLOAT_EQ(rac.states[0].speed, 1.1f);
    ASSERT_EQ(rac.states[0].blendNodes.size(), 2u);
    EXPECT_EQ(rac.states[0].blendNodes[0].clipName, "idle");
    EXPECT_FLOAT_EQ(rac.states[0].blendNodes[1].threshold, 4.0f);
    EXPECT_EQ(rac.states[0].blendNodes[1].clipName, "run");
    EXPECT_EQ(rac.states[1].name, "Jump");
    EXPECT_EQ(rac.states[1].clipName, "jump");
    EXPECT_FALSE(rac.states[1].loop);

    ASSERT_EQ(rac.transitions.size(), 2u);
    EXPECT_EQ(rac.transitions[0].fromState, "Locomotion");
    EXPECT_EQ(rac.transitions[0].toState, "Jump");
    EXPECT_FLOAT_EQ(rac.transitions[0].crossfadeSeconds, 0.2f);
    ASSERT_EQ(rac.transitions[0].conditions.size(), 2u);
    EXPECT_EQ(rac.transitions[0].conditions[0].param, "speed");
    EXPECT_EQ(rac.transitions[0].conditions[0].op, AnimCompareOp::FloatGreater);
    EXPECT_FLOAT_EQ(rac.transitions[0].conditions[0].threshold, 0.5f);
    EXPECT_EQ(rac.transitions[0].conditions[1].op, AnimCompareOp::BoolFalse);
    EXPECT_TRUE(rac.transitions[1].hasExitTime);
    EXPECT_FLOAT_EQ(rac.transitions[1].exitTime, 0.85f);
    ASSERT_EQ(rac.transitions[1].conditions.size(), 1u);
    EXPECT_EQ(rac.transitions[1].conditions[0].op, AnimCompareOp::Trigger);

    ASSERT_EQ(rac.floatParams.count("speed"), 1u);
    EXPECT_FLOAT_EQ(rac.floatParams.at("speed"), 2.5f);
    ASSERT_EQ(rac.boolParams.count("grounded"), 1u);
    EXPECT_TRUE(rac.boolParams.at("grounded"));

    // 3. Mutate both script values and animator graph, then RevertNode restores them cleanly.
    auto& mutSc = runtime.registry.get<ScriptComponent>(inst);
    mutSc.floatProps["moveSpeed"] = 99.f;
    mutSc.stringProps["extraDirty"] = "removeMe";
    auto& mutAc = runtime.registry.get<AnimatorComponent>(inst);
    mutAc.states.clear();
    mutAc.floatParams["speed"] = 42.f;

    PrefabAsset loaded;
    ASSERT_TRUE(PrefabSystem::Load(path, loaded));
    ASSERT_TRUE(PrefabSystem::RevertNode(runtime.registry, nullptr, inst, loaded, /*preserveRootPosition=*/true));
    EXPECT_FLOAT_EQ(runtime.registry.get<ScriptComponent>(inst).floatProps.at("moveSpeed"), 7.5f);
    EXPECT_EQ(runtime.registry.get<ScriptComponent>(inst).stringProps.count("extraDirty"), 0u);
    EXPECT_EQ(runtime.registry.get<AnimatorComponent>(inst).states.size(), 2u);
    EXPECT_FLOAT_EQ(runtime.registry.get<AnimatorComponent>(inst).floatParams.at("speed"), 2.5f);
    EXPECT_EQ(runtime.registry.get<Transform>(inst).position, spawnPos);

    // 4. ApplyToPrefab persists edited script values and animator params back to disk.
    runtime.registry.get<ScriptComponent>(inst).intProps["maxLives"] = 5;
    runtime.registry.get<AnimatorComponent>(inst).floatParams["speed"] = 3.25f;
    ASSERT_TRUE(PrefabSystem::ApplyToPrefab(runtime.registry, inst, path));

    Scene reloadedScene;
    entt::entity inst2 = PrefabSystem::Instantiate(reloadedScene, nullptr, path);
    ASSERT_TRUE(inst2 != entt::null);
    EXPECT_EQ(reloadedScene.registry.get<ScriptComponent>(inst2).intProps.at("maxLives"), 5);
    EXPECT_FLOAT_EQ(reloadedScene.registry.get<AnimatorComponent>(inst2).floatParams.at("speed"), 3.25f);
    EXPECT_EQ(reloadedScene.registry.get<AnimatorComponent>(inst2).states.size(), 2u);

    std::error_code ec;
    std::filesystem::remove(path, ec);
}

TEST(Prefab, NestedPrefabPreservesAndOverridesScriptValuesAndAnimatorGraph) {
    const std::string enemyPath = tempPrefabPath("cse_test_nested_enemy.prefab");
    const std::string squadPath = tempPrefabPath("cse_test_nested_squad.prefab");

    // Author inner enemy prefab with script values & animator graph
    {
        Scene s;
        auto e = s.createEntity();
        e.addComponent<Name>().value = "Enemy";
        e.addComponent<Transform>();
        auto& sc = e.addComponent<ScriptComponent>();
        sc.path = "EnemyAI.cs";
        sc.floatProps["speed"] = 5.0f;
        sc.intProps["hp"]      = 100;

        auto& ac = e.addComponent<AnimatorComponent>();
        ac.defaultState = "Idle";
        ac.states.push_back(AnimState{ "Idle", "idle", "", {}, 1.0f, true });
        ac.states.push_back(AnimState{ "Chase", "run", "", {}, 1.0f, true });
        ac.transitions.push_back(AnimTransition{ "Idle", "Chase", 0.15f, false, 0.9f,
            { AnimCondition{ "alert", AnimCompareOp::BoolTrue, 0.0f } } });
        ac.floatParams["speed"] = 1.0f;
        ac.boolParams["alert"]  = false;
        ASSERT_TRUE(PrefabSystem::Save(PrefabSystem::CaptureFromEntity(s.registry, e), enemyPath));
    }

    // Author outer squad prefab nesting Enemy with sparse script & animator param overrides
    {
        Scene s;
        auto squad = s.createEntity();
        squad.addComponent<Name>().value = "Squad";
        squad.addComponent<Transform>();

        entt::entity enemyInst = PrefabSystem::Instantiate(s, nullptr, enemyPath);
        ASSERT_TRUE(enemyInst != entt::null);
        s.registry.emplace<Parent>(enemyInst, Parent{ squad });
        s.registry.get<ScriptComponent>(enemyInst).floatProps["speed"] = 12.0f;
        s.registry.get<AnimatorComponent>(enemyInst).boolParams["alert"] = true;

        ASSERT_TRUE(PrefabSystem::Save(PrefabSystem::CaptureFromEntity(s.registry, squad), squadPath));
    }

    // Instantiate Squad and verify Enemy kept hp=100, animator states/transitions, AND both overrides
    {
        Scene runtime;
        entt::entity squadEnt = PrefabSystem::Instantiate(runtime, nullptr, squadPath);
        ASSERT_TRUE(squadEnt != entt::null);

        bool foundEnemy = false;
        for (auto e : runtime.registry.view<Parent, ScriptComponent, AnimatorComponent>()) {
            if (runtime.registry.get<Parent>(e).value != squadEnt) continue;
            foundEnemy = true;
            const auto& sc = runtime.registry.get<ScriptComponent>(e);
            ASSERT_EQ(sc.floatProps.count("speed"), 1u);
            EXPECT_FLOAT_EQ(sc.floatProps.at("speed"), 12.0f);
            ASSERT_EQ(sc.intProps.count("hp"), 1u);
            EXPECT_EQ(sc.intProps.at("hp"), 100);

            const auto& ac = runtime.registry.get<AnimatorComponent>(e);
            ASSERT_EQ(ac.states.size(), 2u);
            ASSERT_EQ(ac.transitions.size(), 1u);
            ASSERT_EQ(ac.floatParams.count("speed"), 1u);
            EXPECT_FLOAT_EQ(ac.floatParams.at("speed"), 1.0f);
            ASSERT_EQ(ac.boolParams.count("alert"), 1u);
            EXPECT_TRUE(ac.boolParams.at("alert"));
        }
        EXPECT_TRUE(foundEnemy);
    }

    std::error_code ec;
    std::filesystem::remove(enemyPath, ec);
    std::filesystem::remove(squadPath, ec);
}

TEST(Prefab, LoadsFromMountedGamePakViaVfs) {
    const std::filesystem::path tmpDir = std::filesystem::temp_directory_path() / "cse_test_prefab_vfs";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    const std::string loosePrefab = (tmpDir / "pak_unit.prefab").string();
    {
        Scene author;
        auto e = author.createEntity();
        e.addComponent<Name>().value = "PakUnit";
        e.addComponent<Transform>();
        auto& sc = e.addComponent<ScriptComponent>();
        sc.path = "Unit.cs";
        sc.intProps["rank"] = 7;
        ASSERT_TRUE(PrefabSystem::Save(PrefabSystem::CaptureFromEntity(author.registry, e), loosePrefab));
    }

    const std::string pakPath = (tmpDir / "game.pak").string();
    PakWriter writer;
    ASSERT_TRUE(writer.AddFileFromDisk("Prefabs/pak_unit.prefab", loosePrefab));
    ASSERT_TRUE(writer.WriteToFile(pakPath));
    std::filesystem::remove(loosePrefab, ec);

    struct VfsGuard { ~VfsGuard() { VirtualFileSystem::Global().ClearMounts(); } } guard;
    VirtualFileSystem::Global().ClearMounts();
    ASSERT_TRUE(VirtualFileSystem::Global().MountPak(pakPath, 0, "Exported"));

    Scene runtime;
    entt::entity inst = PrefabSystem::Instantiate(runtime, nullptr, "Exported/Prefabs/pak_unit.prefab");
    ASSERT_TRUE(inst != entt::null);
    EXPECT_EQ(runtime.registry.get<Name>(inst).value, "PakUnit");
    ASSERT_TRUE(runtime.registry.all_of<ScriptComponent>(inst));
    ASSERT_EQ(runtime.registry.get<ScriptComponent>(inst).intProps.count("rank"), 1u);
    EXPECT_EQ(runtime.registry.get<ScriptComponent>(inst).intProps.at("rank"), 7);

    VirtualFileSystem::Global().ClearMounts();
    std::filesystem::remove_all(tmpDir, ec);
}

TEST(Prefab, SuggestPrefabPathAndSaveAsPrefabLinksHierarchy) {
    const std::filesystem::path tmpDir =
        std::filesystem::temp_directory_path() / "cse_test_save_as_prefab";
    std::error_code ec;
    std::filesystem::remove_all(tmpDir, ec);
    std::filesystem::create_directories(tmpDir, ec);

    Scene scene;
    auto root = scene.createEntity();
    root.addComponent<Name>().value = "Boss Turret (v2)!";
    root.addComponent<Transform>().position = glm::vec3(2.f, 0.f, -3.f);
    auto& sc = root.addComponent<ScriptComponent>();
    sc.path = "TurretAI.cs";
    sc.floatProps["fireRate"] = 4.5f;

    auto barrel = scene.createEntity();
    barrel.addComponent<Name>().value = "Barrel";
    barrel.addComponent<Transform>().position = glm::vec3(0.f, 1.f, 0.f);
    barrel.addComponent<Parent>(Parent{ root });

    // Unnamed entity falls back to Prefab.prefab
    auto unnamed = scene.createEntity();
    unnamed.addComponent<Transform>();
    const std::string unnamedPath =
        PrefabSystem::SuggestPrefabPath(scene.registry, unnamed, tmpDir.string());
    EXPECT_EQ(std::filesystem::path(unnamedPath).filename().string(), "Prefab.prefab");

    // Named entity sanitizes special characters and deduplicates existing files
    const std::string suggested1 =
        PrefabSystem::SuggestPrefabPath(scene.registry, root, tmpDir.string());
    EXPECT_EQ(std::filesystem::path(suggested1).filename().string(), "Boss_Turret_v2.prefab");

    ASSERT_TRUE(PrefabSystem::SaveAsPrefab(scene.registry, root, suggested1, /*linkInstance=*/true));
    EXPECT_TRUE(std::filesystem::is_regular_file(suggested1));

    const std::string suggested2 =
        PrefabSystem::SuggestPrefabPath(scene.registry, root, tmpDir.string());
    EXPECT_EQ(std::filesystem::path(suggested2).filename().string(), "Boss_Turret_v2_1.prefab");

    // Root and child are both linked to the saved prefab with matching nodeIds
    ASSERT_TRUE(scene.registry.all_of<PrefabInstance>(root));
    const auto& rootPi = scene.registry.get<PrefabInstance>(root);
    EXPECT_TRUE(rootPi.isRoot);
    EXPECT_EQ(rootPi.nodeId, "root");
    EXPECT_EQ(rootPi.prefabPath, std::filesystem::path(suggested1).generic_string());

    ASSERT_TRUE(scene.registry.all_of<PrefabInstance>(barrel));
    const auto& childPi = scene.registry.get<PrefabInstance>(barrel);
    EXPECT_FALSE(childPi.isRoot);
    EXPECT_EQ(childPi.prefabPath, rootPi.prefabPath);

    // Loaded prefab contains matching nodeIds and RevertNode works immediately on both!
    PrefabAsset loaded;
    ASSERT_TRUE(PrefabSystem::Load(suggested1, loaded));
    ASSERT_NE(loaded.FindNode(childPi.nodeId), nullptr);

    scene.registry.get<ScriptComponent>(root).floatProps["fireRate"] = 99.f;
    scene.registry.get<Transform>(barrel).position = glm::vec3(9.f, 9.f, 9.f);
    ASSERT_TRUE(PrefabSystem::RevertNode(scene.registry, nullptr, root, loaded, /*preserveRootPosition=*/true));
    ASSERT_TRUE(PrefabSystem::RevertNode(scene.registry, nullptr, barrel, loaded, /*preserveRootPosition=*/false));
    EXPECT_FLOAT_EQ(scene.registry.get<ScriptComponent>(root).floatProps.at("fireRate"), 4.5f);
    EXPECT_EQ(scene.registry.get<Transform>(barrel).position, glm::vec3(0.f, 1.f, 0.f));

    std::filesystem::remove_all(tmpDir, ec);
}
