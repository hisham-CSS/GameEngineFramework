#include <gtest/gtest.h>
#include "Engine.h"

#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using namespace MyCoreEngine;

namespace {
    struct TempDir {
        fs::path path;
        explicit TempDir(const char* name) {
            path = fs::temp_directory_path() / name;
            std::error_code ec;
            fs::remove_all(path, ec);
            fs::create_directories(path, ec);
        }
        ~TempDir() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };
}

TEST(AssetGuid, GenerateParseAndDeterministicSeed) {
    const AssetGuid g1 = AssetGuid::Generate();
    const AssetGuid g2 = AssetGuid::Generate();
    EXPECT_TRUE(g1.IsValid());
    EXPECT_TRUE(g2.IsValid());
    EXPECT_NE(g1, g2);

    AssetGuid parsed;
    ASSERT_TRUE(AssetGuid::Parse(g1.ToString(), parsed));
    EXPECT_EQ(parsed, g1);

    AssetGuid bad;
    EXPECT_FALSE(AssetGuid::Parse("not-a-guid", bad));

    EXPECT_EQ(AssetGuid::FromDeterministicSeed("Models/hero.obj"),
              AssetGuid::FromDeterministicSeed("Models/hero.obj"));
}

TEST(AssetDatabase, AssignsPersistsAndTracksMovedGuids) {
    TempDir dir("cse_test_asset_db");
    {
        std::ofstream f(dir.path / "hero.prefab");
        f << "{}\n";
    }
    {
        std::ofstream f(dir.path / "wall.mat");
        f << "{}\n";
    }

    AssetDatabase db;
    ASSERT_TRUE(db.Scan(dir.path.string(), /*writeMissingSidecars=*/true));
    EXPECT_EQ(db.Count(), 2u);

    const AssetGuid heroGuid = db.ResolveGuid("hero.prefab");
    ASSERT_TRUE(heroGuid.IsValid());
    EXPECT_EQ(db.FindByPath("hero.prefab")->kind, AssetKind::Prefab);
    EXPECT_EQ(db.FindByPath("wall.mat")->kind, AssetKind::Material);

    // Re-scan reads persisted GUID back from .import sidecar
    AssetDatabase db2;
    ASSERT_TRUE(db2.Scan(dir.path.string(), /*writeMissingSidecars=*/false));
    EXPECT_EQ(db2.ResolveGuid("hero.prefab"), heroGuid);

    // Move preserves GUID
    ASSERT_TRUE(db2.NotifyMoved("hero.prefab", "Prefabs/hero.prefab", /*moveSidecarOnDisk=*/true));
    EXPECT_EQ(db2.ResolvePath(heroGuid), "Prefabs/hero.prefab");
    EXPECT_EQ(db2.FindByPath("hero.prefab"), nullptr);
}

TEST(VfsPak, PackReadChecksumAndMountPriorityOverlay) {
    TempDir dir("cse_test_vfs_pak");
    const std::string pakPath = (dir.path / "game.pak").string();
    const AssetGuid sceneGuid = AssetGuid::Generate();

    PakWriter writer;
    const std::string payloadA = "hello from pak";
    writer.AddMemory("Data/hello.txt",
                     std::vector<uint8_t>(payloadA.begin(), payloadA.end()),
                     sceneGuid);
    ASSERT_TRUE(writer.WriteToFile(pakPath));

    VirtualFileSystem vfs;
    ASSERT_TRUE(vfs.MountPak(pakPath, /*priority=*/10));
    EXPECT_TRUE(vfs.Exists("Data/hello.txt"));

    std::string text;
    ASSERT_TRUE(vfs.ReadText("Data/hello.txt", text));
    EXPECT_EQ(text, payloadA);

    // GUID lookup works across mounted paks
    std::vector<uint8_t> byGuid;
    ASSERT_TRUE(vfs.ReadBytesByGuid(sceneGuid, byGuid));
    EXPECT_EQ(std::string(byGuid.begin(), byGuid.end()), payloadA);

    // Higher-priority loose overlay directory overrides pak entry
    fs::create_directories(dir.path / "patch" / "Data");
    {
        std::ofstream pf(dir.path / "patch" / "Data" / "hello.txt");
        pf << "patched override";
    }
    ASSERT_TRUE(vfs.MountDirectory((dir.path / "patch").string(), /*priority=*/20));
    ASSERT_TRUE(vfs.ReadText("Data/hello.txt", text));
    EXPECT_EQ(text, "patched override");

    // Path traversal refused
    EXPECT_FALSE(vfs.Exists("../escape.txt"));
}

TEST(VfsPak, MountPrefixListFilesMaterializeAndCleanup) {
    TempDir dir("cse_test_vfs_prefix");
    const std::string pakPath = (dir.path / "game.pak").string();

    PakWriter writer;
    const std::string txt = "mounted-under-exported";
    writer.AddMemory("UI/hud.cxml", std::vector<uint8_t>(txt.begin(), txt.end()));
    writer.AddMemory("Scripts/bin/GameScripts.dll", { 'M', 'Z', 0x01, 0x02 });
    writer.AddMemory("Scripts/bin/CatSplat.SDK.dll", { 'M', 'Z', 0x03, 0x04 });
    ASSERT_TRUE(writer.WriteToFile(pakPath));

    VirtualFileSystem vfs;
    ASSERT_TRUE(vfs.MountPak(pakPath, /*priority=*/0, "Exported"));
    EXPECT_TRUE(vfs.HasMountedPak());
    EXPECT_EQ(vfs.MountedPakEntryCount(), 3u);
    EXPECT_TRUE(vfs.Exists("Exported/UI/hud.cxml"));
    EXPECT_FALSE(vfs.Exists("UI/hud.cxml")); // prefix must match
    EXPECT_FALSE(vfs.Exists("Exported/../escape.txt"));

    std::string readOut;
    ASSERT_TRUE(vfs.ReadText("Exported/UI/hud.cxml", readOut));
    EXPECT_EQ(readOut, txt);

    const auto listed = vfs.ListFiles("Exported/Scripts/bin");
    ASSERT_EQ(listed.size(), 2u);

    std::string matFile;
    ASSERT_TRUE(vfs.ResolveToDiskPath("Exported/UI/hud.cxml", matFile));
    EXPECT_TRUE(fs::is_regular_file(matFile));

    std::string matDir;
    ASSERT_TRUE(vfs.MaterializeDirectory("Exported/Scripts/bin", matDir));
    EXPECT_TRUE(fs::is_regular_file(fs::path(matDir) / "GameScripts.dll"));
    EXPECT_TRUE(fs::is_regular_file(fs::path(matDir) / "CatSplat.SDK.dll"));

    const fs::path cacheFilePath(matFile);
    vfs.ClearMounts();
    EXPECT_FALSE(vfs.HasMountedPak());
    EXPECT_FALSE(fs::exists(cacheFilePath)) << "ClearMounts() leaked materialized cache file";
}

TEST(CookedAssets, CookedMeshRoundTripsGeometryLodsSkinSkeletonAndClips) {
    ModelCPUData src;
    src.valid = true;
    src.sourcePath = "Models/fighter.gltf";
    src.directory = "Models";
    src.poseBounds = { glm::vec3(-1.f), glm::vec3(1.f, 2.f, 1.f), true };

    ModelCPUData::MeshData m;
    m.materialIndex = 0;
    Vertex v0; v0.Position = { 0.f, 0.f, 0.f }; v0.Normal = { 0.f, 1.f, 0.f }; v0.TexCoords = { 0.f, 0.f };
    Vertex v1; v1.Position = { 1.f, 0.f, 0.f }; v1.Normal = { 0.f, 1.f, 0.f }; v1.TexCoords = { 1.f, 0.f };
    Vertex v2; v2.Position = { 0.f, 1.f, 0.f }; v2.Normal = { 0.f, 1.f, 0.f }; v2.TexCoords = { 0.f, 1.f };
    m.vertices = { v0, v1, v2 };
    m.indices = { 0, 1, 2 };
    m.lodIndices[1] = { 0, 1, 2 };
    m.skin.joints = { { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 } };
    m.skin.weights = { { 1, 0, 0, 0 }, { 1, 0, 0, 0 }, { 1, 0, 0, 0 } };
    src.meshes.push_back(m);

    ModelCPUData::MaterialData mat;
    mat.name = "HeroMat";
    mat.base.baseColor = glm::vec3(0.2f, 0.4f, 0.8f);
    mat.base.shadingModel = ShadingModel::Toon;
    mat.base.toonBands = 5;
    src.materials.push_back(mat);

    Skeleton::Joint rootJoint;
    rootJoint.name = "hips";
    rootJoint.parent = -1;
    src.skeleton.joints.push_back(rootJoint);

    Clip idle;
    idle.name = "idle";
    idle.frames = 2;
    idle.joints = 1;
    idle.local = { glm::mat4(1.0f), glm::mat4(2.0f) };
    src.clips.clips.push_back(idle);

    std::vector<uint8_t> bytes;
    ASSERT_TRUE(CookedMeshIO::SaveToBytes(src, bytes));

    ModelCPUData dst;
    ASSERT_TRUE(CookedMeshIO::LoadFromBytes(bytes, dst));
    EXPECT_TRUE(dst.valid);
    EXPECT_EQ(dst.sourcePath, src.sourcePath);
    ASSERT_EQ(dst.meshes.size(), 1u);
    EXPECT_EQ(dst.meshes[0].vertices.size(), 3u);
    EXPECT_EQ(dst.meshes[0].lodIndices[1].size(), 3u);
    EXPECT_EQ(dst.meshes[0].skin.joints.size(), 3u);
    ASSERT_EQ(dst.materials.size(), 1u);
    EXPECT_EQ(dst.materials[0].name, "HeroMat");
    EXPECT_EQ(dst.materials[0].base.shadingModel, ShadingModel::Toon);
    EXPECT_EQ(dst.materials[0].base.toonBands, 5);
    ASSERT_EQ(dst.skeleton.joints.size(), 1u);
    EXPECT_EQ(dst.skeleton.joints[0].name, "hips");
    ASSERT_EQ(dst.clips.clips.size(), 1u);
    EXPECT_EQ(dst.clips.clips[0].frames, 2u);
}

TEST(CookedAssets, MaterialAssetAndCookedTextureRoundTrip) {
    TempDir dir("cse_test_mat_tex");
    const std::string matPath = (dir.path / "metal.mat").string();

    MaterialAsset m;
    m.name = "BrushedSteel";
    m.baseColor = glm::vec3(0.7f, 0.72f, 0.75f);
    m.metallic = 0.95f;
    m.roughness = 0.25f;
    m.albedoMap = "Textures/steel_albedo.png";
    ASSERT_TRUE(MaterialAsset::Save(m, matPath));

    MaterialAsset loaded;
    ASSERT_TRUE(MaterialAsset::Load(matPath, loaded));
    EXPECT_EQ(loaded.name, "BrushedSteel");
    EXPECT_FLOAT_EQ(loaded.metallic, 0.95f);
    EXPECT_EQ(loaded.albedoMap, "Textures/steel_albedo.png");

    CookedTexture tex;
    tex.width = 2;
    tex.height = 2;
    tex.channels = 4;
    tex.srgb = true;
    tex.targetFormat = CookedTextureFormat::BC7;
    tex.pixels.assign(16, 200u);
    const std::string ctexPath = (dir.path / "tile.ctex").string();
    ASSERT_TRUE(CookedTextureIO::Save(tex, ctexPath));

    CookedTexture texLoaded;
    ASSERT_TRUE(CookedTextureIO::Load(ctexPath, texLoaded));
    EXPECT_EQ(texLoaded.width, 2u);
    EXPECT_EQ(texLoaded.targetFormat, CookedTextureFormat::BC7);
    EXPECT_EQ(texLoaded.pixels.size(), 16u);
}
