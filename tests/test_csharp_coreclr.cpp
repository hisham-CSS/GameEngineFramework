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
}
