#include <gtest/gtest.h>

#include "Engine.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace MyCoreEngine;

namespace {

Skeleton makeTwoJointSkeleton() {
    Skeleton s;
    Skeleton::Joint root;
    root.name = "root";
    root.parent = -1;
    root.localBind = glm::mat4(1.0f);
    root.inverseBind = glm::mat4(1.0f);

    Skeleton::Joint tip;
    tip.name = "tip";
    tip.parent = 0;
    tip.localBind = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
    tip.inverseBind = glm::inverse(tip.localBind);

    s.joints = { root, tip };
    return s;
}

Clip makeConstantRotClip(const std::string& name, std::uint32_t frames, float angleDegPerFrame, float baseAngleDeg = 0.0f) {
    Clip c;
    c.name = name;
    c.frames = frames;
    c.joints = 2;
    c.local.resize(static_cast<std::size_t>(frames) * 2u);
    for (std::uint32_t k = 0; k < frames; ++k) {
        c.local[k * 2u + 0u] = glm::mat4(1.0f);
        const float deg = baseAngleDeg + angleDegPerFrame * static_cast<float>(k);
        glm::mat4 t = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        glm::mat4 r = glm::rotate(glm::mat4(1.0f), glm::radians(deg), glm::vec3(1.0f, 0.0f, 0.0f));
        c.local[k * 2u + 1u] = t * r;
    }
    return c;
}

std::string findModelsFixturesDir() {
    namespace fs = std::filesystem;
    fs::path here = fs::current_path();
    for (int i = 0; i < 8; ++i) {
        const fs::path cand = here / "tests" / "fixtures" / "models";
        if (fs::exists(cand / "two_bone_strip.gltf")) return cand.string();
        if (!here.has_parent_path() || here.parent_path() == here) break;
        here = here.parent_path();
    }
    return "tests/fixtures/models";
}

} // namespace

TEST(AnimationFSM, SmoothSubFrameInterpolationAndSlerp) {
    const Skeleton skel = makeTwoJointSkeleton();
    // 0 deg at frame 0, 90 deg about X at frame 1
    const Clip clip = makeConstantRotClip("swing", 2, 90.0f, 0.0f);

    LocalPose midPose;
    // Halfway between frame 0 and frame 1 at 60 Hz => 45 deg about X
    SampleClipSmooth(skel, clip, 0.5f / 60.0f, 60.0f, /*loop=*/false, midPose);
    ASSERT_EQ(midPose.joints.size(), 2u);

    const glm::quat expected = glm::angleAxis(glm::radians(45.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    const float dot = std::fabs(glm::dot(midPose.joints[1].rotation, expected));
    EXPECT_NEAR(dot, 1.0f, 1e-4f);
    EXPECT_NEAR(midPose.joints[1].translation.y, 1.0f, 1e-5f);

    // Palette composition matches world * inverseBind cleanly
    std::vector<glm::mat4> palette;
    ComposeSkinPalette(skel, midPose, palette);
    ASSERT_EQ(palette.size(), 2u);
    const glm::vec3 tipRest(0.0f, 2.0f, 0.0f);
    const glm::vec3 posed = glm::vec3(palette[1] * glm::vec4(tipRest, 1.0f));
    // Tip point (0,2,0) rotated +45 deg around X about pivot (0,1,0) -> (0, 1 + cos45, sin45)
    EXPECT_NEAR(posed.x, 0.0f, 1e-4f);
    EXPECT_NEAR(posed.y, 1.0f + std::cos(glm::radians(45.0f)), 1e-4f);
    EXPECT_NEAR(posed.z, std::sin(glm::radians(45.0f)), 1e-4f);
}

TEST(AnimationFSM, OneDimensionalBlendTreeContinuousMixing) {
    const Skeleton skel = makeTwoJointSkeleton();
    ClipSet clips;
    clips.clips.push_back(makeConstantRotClip("idle", 10, 0.0f, 0.0f));   // 0 deg
    clips.clips.push_back(makeConstantRotClip("run",  10, 0.0f, 80.0f));  // 80 deg

    AnimatorComponent anim;
    AnimState loco;
    loco.name = "Locomotion";
    loco.blendParam = "Speed";
    loco.blendNodes = { { 0.0f, "idle" }, { 1.0f, "run" } };
    anim.states.push_back(loco);
    anim.defaultState = "Locomotion";

    SkinnedPose pose;
    auto tipAngleDeg = [&](float speed) -> float {
        anim.SetFloat("Speed", speed);
        AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 1.0f / 60.0f);
        EXPECT_TRUE(pose.valid);
        const glm::vec3 p = glm::vec3(pose.palette[1] * glm::vec4(0.0f, 2.0f, 0.0f, 1.0f)) - glm::vec3(0.0f, 1.0f, 0.0f);
        return glm::degrees(std::atan2(p.z, p.y));
    };

    EXPECT_NEAR(tipAngleDeg(0.0f), 0.0f, 1e-3f);
    EXPECT_NEAR(tipAngleDeg(0.5f), 40.0f, 1e-3f);
    EXPECT_NEAR(tipAngleDeg(1.0f), 80.0f, 1e-3f);
    // Clamping outside range
    EXPECT_NEAR(tipAngleDeg(2.5f), 80.0f, 1e-3f);
}

TEST(AnimationFSM, ParameterDrivenTransitionsCrossfadeAndExitTime) {
    const Skeleton skel = makeTwoJointSkeleton();
    ClipSet clips;
    clips.clips.push_back(makeConstantRotClip("idle",   10, 0.0f, 0.0f));
    clips.clips.push_back(makeConstantRotClip("walk",   10, 0.0f, 60.0f));
    clips.clips.push_back(makeConstantRotClip("attack", 6,  0.0f, 90.0f));

    AnimatorComponent anim;
    anim.states = {
        AnimState{ "Idle",   "idle",   "", {}, 1.0f, true },
        AnimState{ "Walk",   "walk",   "", {}, 1.0f, true },
        AnimState{ "Attack", "attack", "", {}, 1.0f, false },
    };
    anim.defaultState = "Idle";

    // Idle -> Walk when Speed > 0.1 (crossfade 0.2s)
    AnimTransition tWalk;
    tWalk.fromState = "Idle";
    tWalk.toState = "Walk";
    tWalk.crossfadeSeconds = 0.2f;
    tWalk.conditions = { { "Speed", AnimCompareOp::FloatGreater, 0.1f } };

    // AnyState (*) -> Attack on "Strike" trigger (crossfade 0.1s)
    AnimTransition tAttack;
    tAttack.fromState = "*";
    tAttack.toState = "Attack";
    tAttack.crossfadeSeconds = 0.1f;
    tAttack.conditions = { { "Strike", AnimCompareOp::Trigger, 0.0f } };

    // Attack -> Idle via exitTime >= 0.8 (no conditions)
    AnimTransition tRecover;
    tRecover.fromState = "Attack";
    tRecover.toState = "Idle";
    tRecover.crossfadeSeconds = 0.1f;
    tRecover.hasExitTime = true;
    tRecover.exitTime = 0.8f;

    anim.transitions = { tWalk, tAttack, tRecover };

    SkinnedPose pose;
    AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 0.016f);
    EXPECT_EQ(anim.currentState, "Idle");
    EXPECT_FALSE(anim.IsBlending());

    // Raise Speed -> triggers crossfade to Walk
    anim.SetFloat("Speed", 0.5f);
    AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 0.05f);
    EXPECT_EQ(anim.currentState, "Walk");
    EXPECT_TRUE(anim.IsBlending());
    EXPECT_EQ(anim.prevState, "Idle");

    // Halfway through 0.2s crossfade (0.1s elapsed)
    AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 0.10f);
    EXPECT_TRUE(anim.IsBlending());
    EXPECT_NEAR(anim.BlendAlpha(), 0.5f, 1e-3f);

    // Finish crossfade
    AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 0.15f);
    EXPECT_FALSE(anim.IsBlending());

    // Fire Trigger from AnyState -> Attack, and verify trigger is consumed
    anim.SetTrigger("Strike");
    AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 0.016f);
    EXPECT_EQ(anim.currentState, "Attack");
    EXPECT_EQ(anim.triggers.count("Strike"), 0u);

    // Advance past 80% of 6-frame (0.1s) attack clip -> auto-exits to Idle
    anim.SetFloat("Speed", 0.0f);
    AnimatorSystem::UpdateEntity(skel, clips, anim, pose, 0.09f);
    EXPECT_EQ(anim.currentState, "Idle");
}

TEST(AnimationFSM, SceneSerializerRoundTripAnimatorComponent) {
    Scene src;
    auto e = src.registry.create();
    src.registry.emplace<Name>(e, Name{ "HeroAnim" });
    src.registry.emplace<Transform>(e);

    AnimatorComponent ac;
    ac.enabled = true;
    ac.playing = true;
    ac.previewInEditMode = false;
    ac.globalSpeed = 1.25f;
    ac.defaultState = "Locomotion";
    ac.SetFloat("Speed", 0.75f);
    ac.SetBool("Grounded", true);

    AnimState loco;
    loco.name = "Locomotion";
    loco.blendParam = "Speed";
    loco.blendNodes = { { 0.0f, "idle" }, { 1.0f, "run" } };
    ac.states.push_back(loco);
    ac.states.push_back(AnimState{ "Jump", "jump", "", {}, 1.0f, false });

    AnimTransition tr;
    tr.fromState = "Locomotion";
    tr.toState = "Jump";
    tr.crossfadeSeconds = 0.12f;
    tr.hasExitTime = false;
    tr.conditions = { { "Grounded", AnimCompareOp::BoolFalse, 0.0f } };
    ac.transitions.push_back(tr);

    src.registry.emplace<AnimatorComponent>(e, ac);

    AssetManager assets;
    const std::string path = "test_animator_roundtrip.json";
    ASSERT_TRUE(SceneSerializer(src, assets).Save(path));

    Scene dst;
    ASSERT_TRUE(SceneSerializer(dst, assets).Load(path));
    std::remove(path.c_str());

    auto view = dst.registry.view<Name, AnimatorComponent>();
    int found = 0;
    for (auto ent : view) {
        if (view.get<Name>(ent).value != "HeroAnim") continue;
        ++found;
        const auto& loaded = view.get<AnimatorComponent>(ent);
        EXPECT_TRUE(loaded.enabled);
        EXPECT_TRUE(loaded.playing);
        EXPECT_FALSE(loaded.previewInEditMode);
        EXPECT_NEAR(loaded.globalSpeed, 1.25f, 1e-5f);
        EXPECT_EQ(loaded.defaultState, "Locomotion");
        EXPECT_NEAR(loaded.GetFloat("Speed"), 0.75f, 1e-5f);
        EXPECT_TRUE(loaded.GetBool("Grounded"));
        ASSERT_EQ(loaded.states.size(), 2u);
        EXPECT_TRUE(loaded.states[0].IsBlendTree());
        ASSERT_EQ(loaded.states[0].blendNodes.size(), 2u);
        EXPECT_EQ(loaded.states[0].blendNodes[1].clipName, "run");
        ASSERT_EQ(loaded.transitions.size(), 1u);
        EXPECT_EQ(loaded.transitions[0].toState, "Jump");
        ASSERT_EQ(loaded.transitions[0].conditions.size(), 1u);
        EXPECT_EQ(loaded.transitions[0].conditions[0].op, AnimCompareOp::BoolFalse);
    }
    EXPECT_EQ(found, 1);
}

TEST(AnimationFSM, EmbeddedGltfDataUriTextureDecodesForBothGLAndVulkan) {
    // 1x1 red PNG as base64 data URI (valid PNG, 68 bytes)
    const char* kRedPngUri =
        "data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAIAAACQd1PeAAAADElEQVR4nGP4z8AAAAMBAQDJ/pLvAAAAAElFTkSuQmCC";

    // Build exact 68-byte binary geometry buffer (3x vec3 pos, 3x vec2 uv, 3x uint16 idx + 2 pad)
    std::vector<uint8_t> bin;
    auto pushBytes = [&](const void* ptr, size_t n) {
        const auto* b = static_cast<const uint8_t*>(ptr);
        bin.insert(bin.end(), b, b + n);
    };
    const float pos[9] = { 0.f, 0.f, 0.f,  1.f, 0.f, 0.f,  0.f, 1.f, 0.f };
    const float uvs[6] = { 0.f, 0.f,  1.f, 0.f,  0.f, 1.f };
    const uint16_t idx[4] = { 0, 1, 2, 0 };
    pushBytes(pos, sizeof(pos)); // 36 bytes
    pushBytes(uvs, sizeof(uvs)); // 24 bytes
    pushBytes(idx, sizeof(idx)); // 8 bytes -> 68 bytes total

    auto base64Encode = [](const std::vector<uint8_t>& in) -> std::string {
        static const char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        out.reserve(((in.size() + 2) / 3) * 4);
        for (size_t i = 0; i < in.size(); i += 3) {
            const uint32_t v = (static_cast<uint32_t>(in[i]) << 16)
                             | (i + 1 < in.size() ? static_cast<uint32_t>(in[i + 1]) << 8 : 0u)
                             | (i + 2 < in.size() ? static_cast<uint32_t>(in[i + 2]) : 0u);
            out.push_back(kTbl[(v >> 18) & 63]);
            out.push_back(kTbl[(v >> 12) & 63]);
            out.push_back(i + 1 < in.size() ? kTbl[(v >> 6) & 63] : '=');
            out.push_back(i + 2 < in.size() ? kTbl[v & 63] : '=');
        }
        return out;
    };
    const std::string kBinUri = "data:application/octet-stream;base64," + base64Encode(bin);

    const std::string gltfPath = "test_embedded_pbr.gltf";
    {
        std::ofstream f(gltfPath);
        f << "{\n"
          << "  \"asset\": { \"version\": \"2.0\" },\n"
          << "  \"scene\": 0,\n"
          << "  \"scenes\": [{ \"nodes\": [0] }],\n"
          << "  \"nodes\": [{ \"mesh\": 0 }],\n"
          << "  \"buffers\": [{ \"uri\": \"" << kBinUri << "\", \"byteLength\": 68 }],\n"
          << "  \"bufferViews\": [\n"
          << "    { \"buffer\": 0, \"byteOffset\": 0,  \"byteLength\": 36, \"target\": 34962 },\n"
          << "    { \"buffer\": 0, \"byteOffset\": 36, \"byteLength\": 24, \"target\": 34962 },\n"
          << "    { \"buffer\": 0, \"byteOffset\": 60, \"byteLength\": 6,  \"target\": 34963 }\n"
          << "  ],\n"
          << "  \"accessors\": [\n"
          << "    { \"bufferView\": 0, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC3\", \"min\": [0,0,0], \"max\": [1,1,0] },\n"
          << "    { \"bufferView\": 1, \"componentType\": 5126, \"count\": 3, \"type\": \"VEC2\" },\n"
          << "    { \"bufferView\": 2, \"componentType\": 5123, \"count\": 3, \"type\": \"SCALAR\" }\n"
          << "  ],\n"
          << "  \"images\": [{ \"uri\": \"" << kRedPngUri << "\" }],\n"
          << "  \"textures\": [{ \"source\": 0 }],\n"
          << "  \"materials\": [{\n"
          << "    \"name\": \"EmbeddedPBR\",\n"
          << "    \"doubleSided\": true,\n"
          << "    \"alphaMode\": \"MASK\",\n"
          << "    \"alphaCutoff\": 0.4,\n"
          << "    \"pbrMetallicRoughness\": {\n"
          << "      \"baseColorFactor\": [0.8, 0.4, 0.2, 1.0],\n"
          << "      \"metallicFactor\": 0.7,\n"
          << "      \"roughnessFactor\": 0.3,\n"
          << "      \"baseColorTexture\": { \"index\": 0 },\n"
          << "      \"metallicRoughnessTexture\": { \"index\": 0 }\n"
          << "    }\n"
          << "  }],\n"
          << "  \"meshes\": [{ \"primitives\": [{ \"attributes\": { \"POSITION\": 0, \"TEXCOORD_0\": 1 }, \"indices\": 2, \"material\": 0 }] }]\n"
          << "}\n";
    }

    const ModelCPUData cpu = Model::Decode(gltfPath);
    std::remove(gltfPath.c_str());

    ASSERT_TRUE(cpu.valid) << cpu.importError;
    int matIdx = -1;
    for (std::size_t i = 0; i < cpu.materials.size(); ++i) {
        if (cpu.materials[i].name == "EmbeddedPBR") matIdx = static_cast<int>(i);
    }
    ASSERT_NE(matIdx, -1);

    const auto& md = cpu.materials[matIdx];
    EXPECT_TRUE(md.base.doubleSided);
    EXPECT_EQ(md.base.alphaMode, AlphaMode::Mask);
    EXPECT_NEAR(md.base.alphaCutoff, 0.4f, 1e-4f);
    EXPECT_NEAR(md.base.baseColor.r, 0.8f, 1e-4f);
    EXPECT_NEAR(md.base.metallic, 0.7f, 1e-4f);
    EXPECT_NEAR(md.base.roughness, 0.3f, 1e-4f);

    ASSERT_GE(md.albedo, 0);
    ASSERT_GE(md.metallic, 0);
    ASSERT_GE(md.roughness, 0);
    const auto& albTex = cpu.textures[md.albedo];
    EXPECT_TRUE(albTex.embedded);
    EXPECT_TRUE(albTex.decoded);
    EXPECT_EQ(albTex.width, 1);
    EXPECT_EQ(albTex.height, 1);
    ASSERT_EQ(albTex.pixels.size(), 4u);
    EXPECT_EQ(albTex.pixels[0], 255u);
    EXPECT_EQ(albTex.pixels[1], 0u);
    EXPECT_EQ(albTex.pixels[2], 0u);

    // Vulkan RT lookup path finds the embedded texture directly without disk I/O!
    int w = 0, h = 0;
    std::vector<unsigned char> vkRgba;
    ASSERT_TRUE(Model::FindEmbeddedTextureRGBA(albTex.file, w, h, vkRgba));
    EXPECT_EQ(w, 1);
    EXPECT_EQ(h, 1);
    ASSERT_EQ(vkRgba.size(), 4u);
    EXPECT_EQ(vkRgba[0], 255u);
}

TEST(AnimationFSM, ScriptHostAndCAbiV3DriveAnimatorComponent) {
    Scene scene;
    auto e = scene.registry.create();
    scene.registry.emplace<Transform>(e);
    scene.registry.emplace<Name>(e, Name{ "Fighter" });
    scene.registry.emplace<AnimatorComponent>(e);

    ScriptWorld scripts;
    scripts.SetScene(&scene, nullptr);
    scripts.Rebuild(scene.registry);

    CseScriptHostVTable abi = MakeScriptHostCAbi(scripts.Host());
    ASSERT_EQ(abi.abiVersion, CSE_SCRIPT_ABI_VERSION);
    ASSERT_EQ(abi.abiVersion, 3u);
    ASSERT_NE(abi.playAnimation, nullptr);
    ASSERT_NE(abi.setAnimFloat, nullptr);
    ASSERT_NE(abi.getAnimFloat, nullptr);
    ASSERT_NE(abi.setAnimBool, nullptr);
    ASSERT_NE(abi.setAnimTrigger, nullptr);

    const CseEntityId eid = static_cast<CseEntityId>(entt::to_integral(e));
    EXPECT_EQ(abi.playAnimation(abi.userData, eid, "Run", 0.2f), 1u);
    EXPECT_EQ(abi.setAnimFloat(abi.userData, eid, "Speed", 1.5f), 1u);
    float outSpeed = 0.0f;
    EXPECT_EQ(abi.getAnimFloat(abi.userData, eid, "Speed", &outSpeed), 1u);
    EXPECT_NEAR(outSpeed, 1.5f, 1e-5f);
    EXPECT_EQ(abi.setAnimBool(abi.userData, eid, "Crouch", 1u), 1u);
    EXPECT_EQ(abi.setAnimTrigger(abi.userData, eid, "Attack"), 1u);

    const auto& ac = scene.registry.get<AnimatorComponent>(e);
    EXPECT_EQ(ac.currentState, "Run");
    EXPECT_NEAR(ac.GetFloat("Speed"), 1.5f, 1e-5f);
    EXPECT_TRUE(ac.GetBool("Crouch"));
    EXPECT_EQ(ac.triggers.count("Attack"), 1u);
}

TEST(AnimationFSM, RealSkinnedGltfAnimatorDrivesSkinnedPoseAndVulkanBlasRefit) {
    const std::string stripPath = findModelsFixturesDir() + "/two_bone_strip.gltf";
    ModelCPUData cpu = Model::Decode(stripPath);
    ASSERT_TRUE(cpu.valid) << cpu.importError;
    auto model = std::make_shared<Model>(std::move(cpu));
    ASSERT_TRUE(model->IsSkinned());
    ASSERT_GE(model->GetClips().clips.size(), 2u);

    Scene scene;
    auto e = scene.registry.create();
    scene.registry.emplace<Transform>(e);
    scene.registry.emplace<ModelComponent>(e, ModelComponent{ model });

    AnimatorComponent anim;
    anim.states = {
        AnimState{ "Fourteen", "fourteen", "", {}, 1.0f, true },
        AnimState{ "Held",     "held",     "", {}, 1.0f, true },
    };
    anim.defaultState = "Fourteen";
    scene.registry.emplace<AnimatorComponent>(e, anim);

    AnimatorSystem::UpdateRegistry(scene.registry, 0.0f, /*isPlayMode=*/true);
    ASSERT_TRUE(scene.registry.all_of<SkinnedPose>(e));
    const glm::mat4 frame0Tip = scene.registry.get<SkinnedPose>(e).palette[1];

    AnimatorSystem::UpdateRegistry(scene.registry, 0.10f, /*isPlayMode=*/true);
    const glm::mat4 frame6Tip = scene.registry.get<SkinnedPose>(e).palette[1];
    EXPECT_NE(frame0Tip, frame6Tip) << "AnimatorSystem did not advance skinned pose";

    // Optional Vulkan 1.3 RT skinned BLAS refit verification when GPU supports RayQuery
    RegisterBuiltinRHIBackends();
    if (!ShaderCompiler::IsAvailable()) {
        GTEST_SKIP() << "Slang compiler not enabled";
    }
    const auto backends = RegisteredRHIBackends();
    if (std::find(backends.begin(), backends.end(), "Vulkan") == backends.end()) {
        GTEST_SKIP() << "Vulkan RHI backend not registered";
    }
    auto vk = CreateRHIBackend("Vulkan");
    if (!vk || !vk->Initialize() || !vk->Capabilities().supportsRayQuery) {
        if (vk) vk->Shutdown();
        GTEST_SKIP() << "Vulkan RayQuery GPU not available in this environment";
    }

    const std::filesystem::path shaderPath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_scene_v2.slang";
    const std::filesystem::path denoisePath =
        std::filesystem::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_temporal_denoise.slang";

    VulkanRayTracingRenderer rt;
    if (rt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) {
        RTCameraParams cam;
        cam.position = { 0.0f, 1.0f, 4.0f };
        cam.forward  = { 0.0f, 0.0f, -1.0f };
        cam.right    = { 1.0f, 0.0f,  0.0f };
        cam.up       = { 0.0f, 1.0f,  0.0f };
        cam.fovDeg   = 55.0f;

        std::vector<uint8_t> rgba0, rgba1;
        ASSERT_TRUE(rt.RenderScene(scene, cam, 128, 128, 0.0f, rgba0)) << rt.LastError();
        AnimatorSystem::UpdateRegistry(scene.registry, 0.08f, /*isPlayMode=*/true);
        ASSERT_TRUE(rt.RenderScene(scene, cam, 128, 128, 0.08f, rgba1)) << rt.LastError();
        EXPECT_GE(rt.SkinnedEntityCount(), 1u);
        EXPECT_EQ(rgba1.size(), 128u * 128u * 4u);
        rt.Shutdown();
    }
    vk->Shutdown();
}

TEST(AnimationFSM, LoadsAndSimulates3DPlatformerExampleScene) {
    namespace fs = std::filesystem;
    const std::string scenePath = "Exported/scene.json";
    ASSERT_TRUE(fs::exists(scenePath)) << "Staged Exported/scene.json missing";

    Scene scene;
    AssetManager assets;
    SceneLoadReport report;
    ASSERT_TRUE(SceneSerializer(scene, assets).Load(scenePath, &report));
    EXPECT_TRUE(report.complete())
        << "Platformer scene had failed/rejected models (failed="
        << report.failedModels.size() << ", rejected=" << report.rejectedModels.size() << ")";

    entt::entity player = entt::null;
    entt::entity enemy  = entt::null;
    entt::entity star1  = entt::null;
    for (auto e : scene.registry.view<Name>()) {
        const auto& n = scene.registry.get<Name>(e).value;
        if (n == "Player")        player = e;
        if (n == "PatrolEnemy")   enemy  = e;
        if (n == "StarCrystal_1") star1  = e;
    }
    ASSERT_TRUE(player != entt::null);
    ASSERT_TRUE(enemy  != entt::null);
    ASSERT_TRUE(star1  != entt::null);

    // Verify both hero and enemy are skinned multi-clip glTF characters with AnimatorComponents
    ASSERT_TRUE(scene.registry.all_of<ModelComponent>(player));
    ASSERT_TRUE(scene.registry.all_of<AnimatorComponent>(player));
    ASSERT_TRUE(scene.registry.all_of<ModelComponent>(enemy));
    ASSERT_TRUE(scene.registry.all_of<AnimatorComponent>(enemy));
    auto& playerModel = scene.registry.get<ModelComponent>(player).model;
    auto& enemyModel  = scene.registry.get<ModelComponent>(enemy).model;
    ASSERT_NE(playerModel, nullptr);
    ASSERT_NE(enemyModel, nullptr);
    EXPECT_TRUE(playerModel->IsSkinned());
    EXPECT_TRUE(enemyModel->IsSkinned());
    EXPECT_EQ(playerModel->GetSkeleton().joints.size(), 8u);
    EXPECT_EQ(playerModel->GetClips().clips.size(), 4u);
    EXPECT_EQ(enemyModel->GetSkeleton().joints.size(), 7u);
    EXPECT_EQ(enemyModel->GetClips().clips.size(), 3u);

    // Tick AnimatorSystem -> populates SkinnedPose for BOTH hero and enemy
    AnimatorSystem::UpdateRegistry(scene.registry, 0.016f, /*isPlayMode=*/true);
    ASSERT_TRUE(scene.registry.all_of<SkinnedPose>(player));
    ASSERT_TRUE(scene.registry.all_of<SkinnedPose>(enemy));
    EXPECT_TRUE(scene.registry.get<SkinnedPose>(player).valid);
    EXPECT_TRUE(scene.registry.get<SkinnedPose>(enemy).valid);

    // Boot Jolt physics + CoreCLR C# scripts and verify live enemy patrol + star spin!
    RegisterBuiltinPhysicsBackends();
    RegisterBuiltinScriptBackends();
    const fs::path sampleDll =
        fs::path(CSE_REPO_ROOT) / "Scripting" / "CatSplat.SampleScripts" / "bin" / "Release" / "net10.0" / "CatSplat.SampleScripts.dll";
    if (fs::exists(sampleDll) && ScriptBackendRegistry::IsRegistered("CSharp")) {
        PhysicsWorld physics;
        physics.SetBackend("Jolt");
        physics.Rebuild(scene.registry);

        ScriptWorld scripts;
        ASSERT_TRUE(scripts.SetBackend("CSharp"));
        scripts.SetScene(&scene, &assets);
        scripts.SetPhysics(&physics);
        scripts.SetSourceResolver([&](const std::string& path, std::string& outSource) {
            const std::string stem = fs::path(path).stem().string();
            outSource = "assembly=" + sampleDll.string() + "\ntype=SampleGame." + stem + "\n";
            return true;
        });
        scripts.Rebuild(scene.registry);
        scripts.Start(scene.registry);

        const glm::vec3 enemyStartPos = scene.registry.get<Transform>(enemy).position;
        const glm::vec3 starStartRot  = scene.registry.get<Transform>(star1).rotation;

        for (int f = 0; f < 15; ++f) {
            constexpr float dt = 1.0f / 60.0f;
            physics.Step(scene.registry, dt);
            scripts.FixedUpdate(scene.registry, dt);
            scripts.Update(scene.registry, dt);
            scene.UpdateTransforms();
            AnimatorSystem::UpdateRegistry(scene.registry, dt, /*isPlayMode=*/true);
        }

        const glm::vec3 enemyEndPos = scene.registry.get<Transform>(enemy).position;
        const glm::vec3 starEndRot  = scene.registry.get<Transform>(star1).rotation;
        EXPECT_GT(glm::length(enemyEndPos - enemyStartPos), 0.1f)
            << "PatrolEnemy C# AI did not move during simulation";
        EXPECT_NE(starEndRot.y, starStartRot.y)
            << "StarCrystalSpin C# script did not spin the crystal";

        scripts.Clear();
        physics.Clear();
    }

    // Verify 1D Blend Tree uses weighted effective duration so Run (24f = 0.4s)
    // plays at full 1.0x speed instead of slow-mo Idle (60f = 1.0s) duration!
    {
        auto& heroAnim = scene.registry.get<AnimatorComponent>(player);
        const AnimState* loco = heroAnim.FindState("Locomotion");
        ASSERT_NE(loco, nullptr);
        heroAnim.SetFloat("Speed", 0.0f);
        EXPECT_NEAR(heroAnim.StateDurationSeconds(*loco, playerModel->GetClips()), 1.0f, 1e-4f);
        heroAnim.SetFloat("Speed", 1.0f);
        EXPECT_NEAR(heroAnim.StateDurationSeconds(*loco, playerModel->GetClips()), 0.4f, 1e-4f);
        heroAnim.SetFloat("Speed", 0.5f);
        EXPECT_NEAR(heroAnim.StateDurationSeconds(*loco, playerModel->GetClips()), 0.7f, 1e-4f);
    }

    // Optional Vulkan 1.3 RT rendering of BOTH live skinned characters in the platformer courtyard
    RegisterBuiltinRHIBackends();
    if (ShaderCompiler::IsAvailable()) {
        const auto backends = RegisteredRHIBackends();
        if (std::find(backends.begin(), backends.end(), "Vulkan") != backends.end()) {
            auto vk = CreateRHIBackend("Vulkan");
            if (vk && vk->Initialize() && vk->Capabilities().supportsRayQuery) {
                const fs::path shaderPath =
                    fs::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_scene_v2.slang";
                const fs::path denoisePath =
                    fs::path(CSE_REPO_ROOT) / "Editor" / "src" / "Exported" / "Shaders" / "rt_temporal_denoise.slang";
                VulkanRayTracingRenderer rt;
                if (rt.Initialize(vk.get(), shaderPath.string(), denoisePath.string())) {
                    auto& heroAnim = scene.registry.get<AnimatorComponent>(player);
                    heroAnim.SetFloat("Speed", 1.0f);
                    heroAnim.SetBool("Grounded", true);
                    const glm::vec3 heroPos = scene.registry.get<Transform>(player).position;
                    RTCameraParams cam;
                    cam.position = heroPos + glm::vec3(2.2f, 1.4f, 2.8f);
                    cam.forward  = glm::normalize((heroPos + glm::vec3(0.f, 0.9f, 0.f)) - cam.position);
                    cam.right    = glm::normalize(glm::cross(cam.forward, glm::vec3(0.f, 1.f, 0.f)));
                    cam.up       = glm::cross(cam.right, cam.forward);
                    cam.fovDeg   = 50.0f;

                    std::vector<uint8_t> rgba0, rgba1;
                    AnimatorSystem::UpdateRegistry(scene.registry, 0.0f, true);
                    ASSERT_TRUE(rt.RenderScene(scene, cam, 160, 120, 0.0f, rgba0)) << rt.LastError();

                    AnimatorSystem::UpdateRegistry(scene.registry, 0.10f, true);
                    ASSERT_TRUE(rt.RenderScene(scene, cam, 160, 120, 0.10f, rgba1)) << rt.LastError();

                    int diffPx = 0;
                    for (size_t i = 0; i < rgba0.size(); i += 4) {
                        if (std::abs((int)rgba0[i] - (int)rgba1[i]) +
                            std::abs((int)rgba0[i+1] - (int)rgba1[i+1]) +
                            std::abs((int)rgba0[i+2] - (int)rgba1[i+2]) > 15) ++diffPx;
                    }
                    EXPECT_GT(diffPx, 200) << "Animated hero BLAS did not visibly change between run frames";
                    EXPECT_EQ(rt.SkinnedEntityCount(), 2u); // BOTH Player + PatrolEnemy skinned BLAS!
                    rt.Shutdown();
                }
            }
            if (vk) vk->Shutdown();
        }
    }
}
