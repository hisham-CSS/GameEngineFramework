#include <gtest/gtest.h>
#include "Engine.h"

#include <filesystem>

using namespace MyCoreEngine;

namespace {
    struct TestHealthComponent {
        float current = 100.0f;
        float max = 100.0f;
        bool  invulnerable = false;
        std::string faction = "Neutral";
    };
}

TEST(Reflection, BuiltinComponentsArePreRegisteredAndEditable) {
    auto& cr = ComponentRegistry::Instance();
    EXPECT_NE(cr.Find("Transform"), nullptr);
    EXPECT_NE(cr.Find("LightComponent"), nullptr);
    EXPECT_NE(cr.Find("RigidBody"), nullptr);
    EXPECT_NE(cr.Find("AudioSourceComponent"), nullptr);

    entt::registry reg;
    auto e = reg.create();
    auto& xf = reg.emplace<Transform>(e);
    xf.dirty = false;

    EXPECT_TRUE(cr.SetFieldValue(reg, e, "Transform", "position", glm::vec3(1.f, 2.f, 3.f)));
    EXPECT_TRUE(xf.dirty); // editing Transform via reflection dirties the matrix

    PropertyValue out;
    ASSERT_TRUE(cr.GetFieldValue(reg, e, "Transform", "position", out));
    EXPECT_EQ(std::get<glm::vec3>(out), glm::vec3(1.f, 2.f, 3.f));
}

TEST(Reflection, CaptureApplyAndDiffWorkForCustomComponents) {
    auto& cr = ComponentRegistry::Instance();
    ComponentBuilder<TestHealthComponent>("TestHealthComponent", "Health", "Gameplay")
        .Field("current",      "Current",      &TestHealthComponent::current,      FieldType::Float, 0.f, 1000.f)
        .Field("max",          "Max",          &TestHealthComponent::max,          FieldType::Float, 1.f, 1000.f)
        .Field("invulnerable", "Invulnerable", &TestHealthComponent::invulnerable, FieldType::Bool)
        .Field("faction",      "Faction",      &TestHealthComponent::faction,      FieldType::String)
        .Register();

    entt::registry reg;
    auto a = reg.create();
    reg.emplace<Transform>(a).position = glm::vec3(0.f, 5.f, 0.f);
    auto& h = reg.emplace<TestHealthComponent>(a);
    h.current = 42.f;
    h.faction = "Cats";

    const auto baseSnap = cr.CaptureEntity(reg, a, false);
    const auto dynSnap  = cr.CaptureEntity(reg, a, true);
    EXPECT_EQ(dynSnap.count("TestHealthComponent"), 1u);
    EXPECT_EQ(dynSnap.count("Transform"), 0u);

    // Apply onto fresh entity B
    auto b = reg.create();
    cr.ApplyEntity(reg, b, baseSnap, false);
    ASSERT_TRUE(reg.all_of<Transform>(b));
    ASSERT_TRUE(reg.all_of<TestHealthComponent>(b));
    EXPECT_FLOAT_EQ(reg.get<TestHealthComponent>(b).current, 42.f);
    EXPECT_EQ(reg.get<TestHealthComponent>(b).faction, "Cats");

    // Mutate B and compute sparse override diff
    reg.get<TestHealthComponent>(b).current = 15.f;
    const auto instSnap = cr.CaptureEntity(reg, b, false);
    const auto diff = ComponentRegistry::DiffComponents(baseSnap, instSnap);
    ASSERT_EQ(diff.size(), 1u);
    ASSERT_EQ(diff.count("TestHealthComponent"), 1u);
    ASSERT_EQ(diff.at("TestHealthComponent").size(), 1u);
    EXPECT_FLOAT_EQ(std::get<float>(diff.at("TestHealthComponent").at("current")), 15.f);

    // Apply sparse override onto A without disturbing faction or Transform
    cr.ApplyOverrides(reg, a, diff);
    EXPECT_FLOAT_EQ(reg.get<TestHealthComponent>(a).current, 15.f);
    EXPECT_EQ(reg.get<TestHealthComponent>(a).faction, "Cats");
    EXPECT_EQ(reg.get<Transform>(a).position, glm::vec3(0.f, 5.f, 0.f));

    cr.Unregister("TestHealthComponent");
    EXPECT_EQ(cr.Find("TestHealthComponent"), nullptr);
}

TEST(Reflection, DynamicComponentRoundTripsThroughSceneSerializer) {
    auto& cr = ComponentRegistry::Instance();
    ComponentBuilder<TestHealthComponent>("TestHealthComponent", "Health", "Gameplay")
        .Field("current",      "Current",      &TestHealthComponent::current,      FieldType::Float)
        .Field("max",          "Max",          &TestHealthComponent::max,          FieldType::Float)
        .Field("invulnerable", "Invulnerable", &TestHealthComponent::invulnerable, FieldType::Bool)
        .Field("faction",      "Faction",      &TestHealthComponent::faction,      FieldType::String)
        .Register();

    const std::string tmpPath = (std::filesystem::temp_directory_path() / "cse_test_reflection_scene.json").string();

    {
        Scene scene;
        AssetManager assets;
        auto e = scene.createEntity();
        e.addComponent<Name>().value = "Hero";
        e.addComponent<Transform>();
        auto& h = e.addComponent<TestHealthComponent>();
        h.current = 73.5f;
        h.max = 150.f;
        h.invulnerable = true;
        h.faction = "Splat";

        SceneSerializer ser(scene, assets);
        ASSERT_TRUE(ser.Save(tmpPath));
    }

    {
        Scene loaded;
        AssetManager assets;
        SceneSerializer ser(loaded, assets);
        ASSERT_TRUE(ser.Load(tmpPath));

        auto view = loaded.registry.view<TestHealthComponent>();
        ASSERT_EQ(view.size(), 1u);
        const auto& h = view.get<TestHealthComponent>(*view.begin());
        EXPECT_FLOAT_EQ(h.current, 73.5f);
        EXPECT_FLOAT_EQ(h.max, 150.f);
        EXPECT_TRUE(h.invulnerable);
        EXPECT_EQ(h.faction, "Splat");
    }

    std::error_code ec;
    std::filesystem::remove(tmpPath, ec);
    cr.Unregister("TestHealthComponent");
}
