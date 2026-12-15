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
