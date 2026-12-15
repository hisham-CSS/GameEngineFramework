#include <gtest/gtest.h>
#include "Engine.h"

#include <filesystem>

using namespace MyCoreEngine;

TEST(ScriptHostV2, CAbiCreatesEntitiesEditsReflectedPropsAndInstantiatesPrefabs) {
    Scene scene;
    ScriptWorld scripts;
    scripts.SetScene(&scene, nullptr);

    CseScriptHostVTable abi = MakeScriptHostCAbi(scripts.Host());
    ASSERT_EQ(abi.abiVersion, CSE_SCRIPT_ABI_VERSION);
    ASSERT_NE(abi.userData, nullptr);

    // Entity creation + transform + hierarchy via flat C ABI
    const CseEntityId parent = abi.createEntity(abi.userData, "Tank");
    const CseEntityId child  = abi.createEntity(abi.userData, "Turret");
    ASSERT_NE(parent, CSE_INVALID_ENTITY);
    ASSERT_NE(child, CSE_INVALID_ENTITY);
    EXPECT_EQ(abi.isValid(abi.userData, parent), 1u);
    EXPECT_EQ(abi.findByName(abi.userData, "Tank"), parent);

    ASSERT_EQ(abi.setPosition(abi.userData, parent, CseVec3{ 3.f, 4.f, 5.f }), 1u);
    CseVec3 pos{};
    ASSERT_EQ(abi.getPosition(abi.userData, parent, &pos), 1u);
    EXPECT_FLOAT_EQ(pos.x, 3.f);
    EXPECT_FLOAT_EQ(pos.y, 4.f);
    EXPECT_FLOAT_EQ(pos.z, 5.f);

    ASSERT_EQ(abi.setParent(abi.userData, child, parent), 1u);
    EXPECT_EQ(abi.getParent(abi.userData, child), parent);
    // Cycle prevented
    EXPECT_EQ(abi.setParent(abi.userData, parent, child), 0u);

    // Reflected component add/edit/read/remove via C ABI
    EXPECT_EQ(abi.hasComponent(abi.userData, child, "LightComponent"), 0u);
    ASSERT_EQ(abi.addComponent(abi.userData, child, "LightComponent"), 1u);
    EXPECT_EQ(abi.hasComponent(abi.userData, child, "LightComponent"), 1u);
    ASSERT_EQ(abi.setFloatProp(abi.userData, child, "LightComponent", "intensity", 42.5f), 1u);
    float intensity = 0.f;
    ASSERT_EQ(abi.getFloatProp(abi.userData, child, "LightComponent", "intensity", &intensity), 1u);
    EXPECT_FLOAT_EQ(intensity, 42.5f);

    ASSERT_EQ(abi.setBoolProp(abi.userData, child, "LightComponent", "enabled", 0u), 1u);
    uint8_t enabled = 1u;
    ASSERT_EQ(abi.getBoolProp(abi.userData, child, "LightComponent", "enabled", &enabled), 1u);
    EXPECT_EQ(enabled, 0u);

    // Prefab instantiation through C ABI
    const std::string prefabPath = (std::filesystem::temp_directory_path() / "cse_script_v2_test.prefab").string();
    {
        Scene author;
        auto e = author.createEntity();
        e.addComponent<Name>().value = "SpawnedOrb";
        e.addComponent<Transform>();
        e.addComponent<LightComponent>().range = 77.f;
        ASSERT_TRUE(PrefabSystem::Save(PrefabSystem::CaptureFromEntity(author.registry, e), prefabPath));
    }

    const CseEntityId orb = abi.instantiatePrefab(abi.userData, prefabPath.c_str(), CseVec3{ 1.f, 2.f, 3.f });
    ASSERT_NE(orb, CSE_INVALID_ENTITY);
    float range = 0.f;
    ASSERT_EQ(abi.getFloatProp(abi.userData, orb, "LightComponent", "range", &range), 1u);
    EXPECT_FLOAT_EQ(range, 77.f);

    // Destroy cleans up entity
    ASSERT_EQ(abi.destroyEntity(abi.userData, orb), 1u);
    EXPECT_EQ(abi.isValid(abi.userData, orb), 0u);

    std::error_code ec;
    std::filesystem::remove(prefabPath, ec);
}
