#include <gtest/gtest.h>
#include <Engine.h>

#include <filesystem>
#include <fstream>

using namespace MyCoreEngine;

namespace {

    std::filesystem::path findSampleScriptsDll() {
#ifdef CSE_REPO_ROOT
        const std::filesystem::path root(CSE_REPO_ROOT);
#else
        const std::filesystem::path root = std::filesystem::current_path();
#endif
        const std::filesystem::path rel =
            root / "Scripting" / "CatSplat.SampleScripts" / "bin" / "Release" / "net10.0" / "CatSplat.SampleScripts.dll";
        if (std::filesystem::exists(rel)) return rel;
        const std::filesystem::path dbg =
            root / "Scripting" / "CatSplat.SampleScripts" / "bin" / "Debug" / "net10.0" / "CatSplat.SampleScripts.dll";
        if (std::filesystem::exists(dbg)) return dbg;
        return {};
    }

    std::string firstError(const ScriptWorld& world) {
        for (const auto& st : world.Statuses()) {
            if (st.failed || !st.error.empty()) return st.error;
        }
        return {};
    }

} // namespace

TEST(CoreClrScripting, BackendRegisteredAndExecutesCSharpBehaviour) {
    RegisterBuiltinScriptBackends();

    if (!ScriptBackendRegistry::IsRegistered("CSharp")) {
        GTEST_SKIP() << "CoreCLR C# backend not compiled in this build";
    }

    const std::filesystem::path dllPath = findSampleScriptsDll();
    if (dllPath.empty()) {
        GTEST_SKIP() << "CatSplat.SampleScripts.dll not built yet (run dotnet build Scripting/CatSplat.SampleScripts)";
    }

    Scene scene;
    auto& reg = scene.registry;
    const entt::entity spinner = reg.create();
    reg.emplace<Name>(spinner, "CSharpSpinner");
    reg.emplace<Transform>(spinner);
    reg.emplace<ScriptComponent>(spinner, ScriptComponent{ "spinner.csscript", true });

    ScriptWorld world;
    ASSERT_TRUE(world.SetBackend("CSharp"));
    EXPECT_EQ(world.BackendName(), "CSharp");
    world.SetScene(&scene);

    world.SetSourceResolver([&](const std::string& /*path*/, std::string& outSource) {
        outSource = "assembly=" + dllPath.string() + "\ntype=SampleGame.SpinnerBehaviour\n";
        return true;
    });

    world.Build(reg);
    ASSERT_EQ(world.InstanceCount(), 1u);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);

    // OnStart runs in real .NET 10 CoreCLR via HostFXR + Roslyn [ModuleInitializer]:
    // SpinnerBehaviour adds LightComponent and sets intensity = 55.0f.
    world.Start(reg);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);

    ASSERT_TRUE(reg.all_of<LightComponent>(spinner));
    EXPECT_NEAR(reg.get<LightComponent>(spinner).intensity, 55.0f, 1e-3f);

    // OnUpdate(1.0f) spins Transform.rotation.y by +90 deg/sec.
    world.Update(reg, 1.0f);
    ASSERT_EQ(world.FailedCount(), 0u) << firstError(world);
    EXPECT_NEAR(reg.get<Transform>(spinner).rotation.y, 90.0f, 1e-3f);

    // Second frame advances by another +45 deg.
    world.Update(reg, 0.5f);
    EXPECT_NEAR(reg.get<Transform>(spinner).rotation.y, 135.0f, 1e-3f);

    // Zero-reflection [SerializeField] metadata + live Inspector property mutation!
    const auto fields = world.GetEntityScriptFields(spinner);
    ASSERT_EQ(fields.size(), 1u);
    EXPECT_EQ(fields[0].name, "SpinSpeed");
    EXPECT_EQ(fields[0].displayName, "Degrees / Sec");
    EXPECT_EQ(fields[0].type, "float");
    EXPECT_FLOAT_EQ(fields[0].minVal, -360.0f);
    EXPECT_FLOAT_EQ(fields[0].maxVal, 360.0f);

    float spinSpeed = 0.0f;
    ASSERT_TRUE(world.GetEntityScriptFloat(spinner, "SpinSpeed", spinSpeed));
    EXPECT_FLOAT_EQ(spinSpeed, 90.0f);

    // Reverse spin to -180 deg/sec live and tick 0.5s -> 135 - 90 = 45 deg!
    ASSERT_TRUE(world.SetEntityScriptFloat(spinner, "SpinSpeed", -180.0f));
    world.Update(reg, 0.5f);
    EXPECT_NEAR(reg.get<Transform>(spinner).rotation.y, 45.0f, 1e-3f);

    // Teardown & second Play session re-binds cleanly without re-initializing CoreCLR.
    world.Clear();

    Scene scene2;
    auto& reg2 = scene2.registry;
    const entt::entity spinner2 = reg2.create();
    reg2.emplace<Name>(spinner2, "CSharpSpinner2");
    reg2.emplace<Transform>(spinner2);
    reg2.emplace<ScriptComponent>(spinner2, ScriptComponent{ "spinner2.csscript", true });

    ScriptWorld world2;
    ASSERT_TRUE(world2.SetBackend("CSharp"));
    world2.SetScene(&scene2);
    world2.SetSourceResolver([&](const std::string&, std::string& outSource) {
        outSource = dllPath.string() + "::SpinnerBehaviour";
        return true;
    });
    world2.Build(reg2);
    ASSERT_EQ(world2.FailedCount(), 0u) << firstError(world2);
    world2.Start(reg2);
    world2.Update(reg2, 2.0f);
    ASSERT_EQ(world2.FailedCount(), 0u) << firstError(world2);
    EXPECT_NEAR(reg2.get<Transform>(spinner2).rotation.y, 180.0f, 1e-3f);
    world2.Clear();

    // 3. Unity-style direct ".cs" filename + reflected AvailableScriptTypes() with zero .csscript descriptor!
    ScriptSettings settingsWithDefault{};
    settingsWithDefault.defaultAssemblyPath = dllPath.string();

    ScriptWorld world3;
    ASSERT_TRUE(world3.SetBackend("CSharp", settingsWithDefault));

    // AvailableScriptTypes() immediately reflects every [ScriptComponent] class for Editor's Add Component menu
    const auto types = world3.AvailableScriptTypes();
    ASSERT_FALSE(types.empty());
    bool foundSpinner = false;
    for (const auto& td : types) {
        if (td.fullName == "SampleGame.SpinnerBehaviour") {
            EXPECT_EQ(td.shortName, "SpinnerBehaviour");
            EXPECT_EQ(td.displayName, "C# Spinner");
            foundSpinner = true;
        }
    }
    EXPECT_TRUE(foundSpinner);

    Scene scene3;
    auto& reg3 = scene3.registry;
    const entt::entity eCs = reg3.create();
    reg3.emplace<Name>(eCs, "DirectCsFile");
    reg3.emplace<Transform>(eCs);
    reg3.emplace<ScriptComponent>(eCs, ScriptComponent{ "SpinnerBehaviour.cs", true });

    const entt::entity eBare = reg3.create();
    reg3.emplace<Name>(eBare, "BareTypeName");
    reg3.emplace<Transform>(eBare);
    ScriptComponent bareSc;
    bareSc.path = "SampleGame.SpinnerBehaviour";
    bareSc.enabled = true;
    bareSc.floatProps["SpinSpeed"] = -45.0f; // authored Edit-mode [SerializeField] override!
    reg3.emplace<ScriptComponent>(eBare, bareSc);

    world3.SetScene(&scene3);
    world3.Build(reg3);
    ASSERT_EQ(world3.FailedCount(), 0u) << firstError(world3);
    // Edit-mode [SerializeField] override is applied immediately on Build (before Start/Play!)
    float prePlaySpeed = 0.0f;
    ASSERT_TRUE(world3.GetEntityScriptFloat(eBare, "SpinSpeed", prePlaySpeed));
    EXPECT_FLOAT_EQ(prePlaySpeed, -45.0f);

    world3.Start(reg3);
    world3.Update(reg3, 1.0f);
    EXPECT_NEAR(reg3.get<Transform>(eCs).rotation.y, 90.0f, 1e-3f);
    EXPECT_NEAR(reg3.get<Transform>(eBare).rotation.y, -45.0f, 1e-3f);

    // 4. Verify neither CatSplat.SDK.dll nor CatSplat.SampleScripts.dll is locked
    //    on disk while CoreCLR is live (required for in-Editor `dotnet build` hot-reload).
    {
        const std::filesystem::path sdkBeside = dllPath.parent_path() / "CatSplat.SDK.dll";
        std::fstream sdkRw(sdkBeside, std::ios::in | std::ios::out | std::ios::binary);
        EXPECT_TRUE(sdkRw.is_open()) << "CatSplat.SDK.dll is locked on disk by CoreCLR!";
        std::fstream gameRw(dllPath, std::ios::in | std::ios::out | std::ios::binary);
        EXPECT_TRUE(gameRw.is_open()) << "CatSplat.SampleScripts.dll is locked on disk by CoreCLR!";
    }
    world3.Clear();

    // 5. Gameplay API v2: rich [SerializeField] types (int, Vector3, Color, string, float, bool),
    //    SceneSerializer persistence, Physics (Raycast + Velocity + AddImpulse), and OnCollision!
    {
        Scene gpScene;
        auto& gReg = gpScene.registry;

        // Ground plane at y = 0 for Physics.Raycast
        const entt::entity ground = gReg.create();
        gReg.emplace<Name>(ground, "Ground");
        gReg.emplace<Transform>(ground, Transform{});
        gReg.emplace<RigidBody>(ground, RigidBody{ BodyType::Static });
        gReg.emplace<PlaneCollider>(ground, PlaneCollider{});

        // Player entity at y = 3.0 with dynamic box collider + authored rich ScriptComponent overrides
        const entt::entity player = gReg.create();
        gReg.emplace<Name>(player, "HeroPlayer");
        Transform pxf;
        pxf.position = { 0.0f, 3.0f, 0.0f };
        gReg.emplace<Transform>(player, pxf);
        gReg.emplace<RigidBody>(player, RigidBody{ BodyType::Dynamic, 1.0f });
        gReg.emplace<BoxCollider>(player, BoxCollider{ glm::vec3(0.5f) });

        ScriptComponent psc;
        psc.path = "SampleGame.PlayerControllerBehaviour";
        psc.enabled = true;
        psc.floatProps["MoveSpeed"] = 14.5f;
        psc.boolProps["CanJump"]    = false;
        psc.intProps["MaxJumps"]    = 4;
        psc.vec3Props["SpawnOffset"] = { 0.0f, 2.0f, 0.0f };
        psc.colorProps["TintColor"]  = { 0.9f, 0.3f, 0.1f, 0.8f };
        psc.stringProps["TagLabel"]  = "FighterP1";
        gReg.emplace<ScriptComponent>(player, psc);

        // Round-trip through SceneSerializer to verify rich [SerializeField] JSON persistence!
        const std::filesystem::path tmpScene =
            std::filesystem::temp_directory_path() / "catsplat_test_csharp_v2_scene.json";
        AssetManager assets;
        {
            SceneSerializer saver(gpScene, assets);
            ASSERT_TRUE(saver.Save(tmpScene.string()));
        }
        Scene loadedScene;
        {
            SceneSerializer loader(loadedScene, assets);
            ASSERT_TRUE(loader.Load(tmpScene.string()));
        }
        std::error_code rmEc;
        std::filesystem::remove(tmpScene, rmEc);

        entt::entity loadedPlayer = entt::null;
        for (auto e : loadedScene.registry.view<Name, ScriptComponent>()) {
            if (loadedScene.registry.get<Name>(e).value == "HeroPlayer") {
                loadedPlayer = e;
                break;
            }
        }
        ASSERT_TRUE(loadedPlayer != entt::null);

        loadedScene.UpdateTransforms();
        PhysicsWorld phys;
        RegisterBuiltinPhysicsBackends();
        ASSERT_TRUE(phys.SetBackend("Simple"));
        phys.Build(loadedScene.registry);

        ScriptWorld gpWorld;
        ASSERT_TRUE(gpWorld.SetBackend("CSharp", settingsWithDefault));
        gpWorld.SetScene(&loadedScene);
        gpWorld.SetPhysics(&phys);
        gpWorld.Build(loadedScene.registry);
        ASSERT_EQ(gpWorld.FailedCount(), 0u) << firstError(gpWorld);

        // Verify all 6 rich [SerializeField] types survived Save -> Load -> ScriptWorld::Build!
        float moveSpeed = 0.0f;
        bool canJump = true;
        int maxJumps = 0;
        float spawnOff[3]{};
        float tint[4]{};
        std::string tag;
        ASSERT_TRUE(gpWorld.GetEntityScriptFloat(loadedPlayer, "MoveSpeed", moveSpeed));
        ASSERT_TRUE(gpWorld.GetEntityScriptBool(loadedPlayer, "CanJump", canJump));
        ASSERT_TRUE(gpWorld.GetEntityScriptInt(loadedPlayer, "MaxJumps", maxJumps));
        ASSERT_TRUE(gpWorld.GetEntityScriptVec3(loadedPlayer, "SpawnOffset", spawnOff));
        ASSERT_TRUE(gpWorld.GetEntityScriptColor(loadedPlayer, "TintColor", tint));
        ASSERT_TRUE(gpWorld.GetEntityScriptString(loadedPlayer, "TagLabel", tag));

        EXPECT_FLOAT_EQ(moveSpeed, 14.5f);
        EXPECT_FALSE(canJump);
        EXPECT_EQ(maxJumps, 4);
        EXPECT_FLOAT_EQ(spawnOff[1], 2.0f);
        EXPECT_NEAR(tint[0], 0.9f, 1e-4f);
        EXPECT_NEAR(tint[3], 0.8f, 1e-4f);
        EXPECT_EQ(tag, "FighterP1");

        // OnStart adds SpawnOffset (0, 2, 0) -> y moves from 3.0 to 5.0
        gpWorld.Start(loadedScene.registry);
        EXPECT_NEAR(loadedScene.registry.get<Transform>(loadedPlayer).position.y, 5.0f, 1e-3f);

        // FixedUpdate runs Physics.Raycast straight down -> hits ground plane at distance ~5.0!
        gpWorld.FixedUpdate(loadedScene.registry, 1.0f / 60.0f);
        ASSERT_EQ(gpWorld.FailedCount(), 0u) << firstError(gpWorld);
        float hitDist = -1.0f;
        ASSERT_TRUE(gpWorld.GetEntityScriptFloat(loadedPlayer, "LastRayHitDistance", hitDist));
        EXPECT_GT(hitDist, 0.5f);
        EXPECT_LT(hitDist, 6.0f);

        // DispatchCollision fires C# EntityBehaviour.OnCollision(CollisionInfo) -> increments CollisionCount!
        gpWorld.DispatchCollision(loadedPlayer, entt::null, "begin", false,
                                  { 0.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, 12.0f);
        int colCount = 0;
        ASSERT_TRUE(gpWorld.GetEntityScriptInt(loadedPlayer, "CollisionCount", colCount));
        EXPECT_EQ(colCount, 1);

        // Live mutation of string / vec3 / color / int fields works cleanly too
        ASSERT_TRUE(gpWorld.SetEntityScriptString(loadedPlayer, "TagLabel", "BossP2"));
        ASSERT_TRUE(gpWorld.GetEntityScriptString(loadedPlayer, "TagLabel", tag));
        EXPECT_EQ(tag, "BossP2");

        gpWorld.Clear();
    }
}
