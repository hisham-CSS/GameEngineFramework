#include <gtest/gtest.h>

#include "EditorPanel.h"
#include "FighterStudioMath.h"
#include "cse/data/CharacterData.h"
#include "cse/data/ProverAdapter.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace cse::data;
using namespace untitledfighter::studio;

struct ScopedTempDir {
    fs::path path;
    ScopedTempDir() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("cse_fighter_studio_test_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string fighterAssetsRoot() {
    return (fs::path(CSE_REPO_ROOT) / "Games" / "UntitledFighter" / "Assets").string();
}

} // namespace

TEST(FighterStudio, HitboxReachBoundaryMatchesKernelContract) {
    CharacterData ch;
    LoadReport rep;
    LoadOptions opts;
    opts.contentRoot = fighterAssetsRoot();
    ASSERT_TRUE(LoadCharacterFile(fighterAssetsRoot(), "Characters/fighter_a.json", opts, ch, rep))
        << rep.error;

    const MoveIndex lpIdx = ch.FindMove("stand_lp");
    ASSERT_NE(lpIdx, kInvalidMove);
    const Move& lp = ch.moves[lpIdx];
    ASSERT_GT(lp.reachSub, 0);

    const std::int32_t halfW = kDefaultBodyHalfWidthSub;

    // 1. Exact reach boundary: gap == reachSub -> HIT, gap == reachSub + 1 -> WHIFF!
    const std::int32_t atkX = 0;
    const std::int32_t defAtReach = atkX + 2 * halfW + lp.reachSub;
    const FrameBoxSnapshot hitSnap = EvaluateFrameBoxes(ch, lp, lp.startup, atkX, defAtReach, false);
    EXPECT_EQ(hitSnap.phase, FramePhase::Active);
    EXPECT_TRUE(hitSnap.hitboxActive);
    EXPECT_EQ(hitSnap.gapSub, lp.reachSub);
    EXPECT_TRUE(hitSnap.wouldConnect);

    const FrameBoxSnapshot whiffSnap = EvaluateFrameBoxes(ch, lp, lp.startup, atkX, defAtReach + 1, false);
    EXPECT_EQ(whiffSnap.gapSub, lp.reachSub + 1);
    EXPECT_FALSE(whiffSnap.wouldConnect);

    // 2. Startup vs Active vs Recovery phase transitions match Combat.cpp exactly
    ASSERT_GT(lp.startup, 0);
    EXPECT_EQ(ClassifyFrame(lp, 0), FramePhase::Startup);
    EXPECT_EQ(ClassifyFrame(lp, lp.startup - 1), FramePhase::Startup);
    EXPECT_EQ(ClassifyFrame(lp, lp.startup), FramePhase::Active);
    EXPECT_EQ(ClassifyFrame(lp, lp.startup + lp.active - 1), FramePhase::Active);
    EXPECT_EQ(ClassifyFrame(lp, lp.startup + lp.active), FramePhase::Recovery);

    const FrameBoxSnapshot startupSnap = EvaluateFrameBoxes(ch, lp, 0, atkX, defAtReach, false);
    EXPECT_FALSE(startupSnap.hitboxActive);
    EXPECT_TRUE(startupSnap.hasHitboxGeometry); // ghost preview available

    // 3. Cancel window & invincibility detection
    Move testMv = lp;
    testMv.hasCancelWindow = true;
    testMv.cancelWindowOpen = 5;
    testMv.cancelWindowClose = 8;
    testMv.invincibility.push_back(InvincibilityWindow{ 1, 3, AttackKindBit(AttackKind::Aerial) });
    testMv.hasHurtboxOverride = true;
    testMv.hurtboxOverride = BoxSub{ -2000, 1000, 2000, 9000 };

    const FrameBoxSnapshot invSnap = EvaluateFrameBoxes(ch, testMv, 1, 0, defAtReach, true);
    EXPECT_TRUE(invSnap.isInvincible);   // frame0=1 -> tick1=2 in [1..3]
    EXPECT_FALSE(invSnap.inCancelWindow);
    EXPECT_EQ(invSnap.attackerHurtbox.y0, 1000);
    EXPECT_EQ(invSnap.attackerHurtbox.y1, 9000);
    if (ch.crouchHeightSub > 0) {
        EXPECT_EQ(invSnap.defenderHurtbox.y1, ch.crouchHeightSub);
    }

    const FrameBoxSnapshot cwSnap = EvaluateFrameBoxes(ch, testMv, 4, 0, defAtReach, false);
    EXPECT_FALSE(cwSnap.isInvincible);   // frame0=4 -> tick1=5 outside [1..3]
    EXPECT_TRUE(cwSnap.inCancelWindow);  // tick1=5 in [5..8]
}

TEST(FighterStudio, LiveFrameDataEditFlipsComboProverAndPatchesJsonSafely) {
    // Copy fighter_a.json + its sidecar into an isolated temp root so we never mutate repo files
    ScopedTempDir tmp;
    const fs::path srcRoot(fighterAssetsRoot());
    const fs::path dstChars = tmp.path / "Characters";
    const fs::path dstModel = dstChars / "fighter_a" / "model";
    fs::create_directories(dstModel);
    fs::copy_file(srcRoot / "Characters" / "fighter_a.json",
                  dstChars / "fighter_a.json");
    fs::copy_file(srcRoot / "Characters" / "fighter_a" / "model" / "fighter_a.clips.json",
                  dstModel / "fighter_a.clips.json");

    LoadOptions opts;
    opts.contentRoot = tmp.path.string();
    CharacterData ch;
    LoadReport rep;
    ASSERT_TRUE(LoadCharacterFile(tmp.path.string(), "Characters/fighter_a.json", opts, ch, rep))
        << rep.error;

    // 1. Baseline fighter_a is TERMINATING
    ProverOptions popts;
    ProverResult baseRes;
    ProverReport baseRep;
    ASSERT_TRUE(AnalyseCharacter(ch, popts, baseRes, baseRep)) << baseRep.error;
    EXPECT_EQ(baseRes.status, ProverStatus::Terminating);

    // 2. Live in-memory edit (as done in FighterStudioPanel): add stand_lp -> stand_lp (delay 2, Hit)
    const MoveIndex lpIdx = ch.FindMove("stand_lp");
    ASSERT_NE(lpIdx, kInvalidMove);
    Cancel loopEdge{};
    loopEdge.from = lpIdx;
    loopEdge.to = lpIdx;
    loopEdge.delay = 2;
    loopEdge.on = Contact::Hit;
    loopEdge.certain = true;
    ch.cancels.push_back(loopEdge);
    ch.moves[lpIdx].damageHundredths = 3200; // 32.0 damage
    ch.RebuildIndices();

    ProverResult editedRes;
    ProverReport editedRep;
    ASSERT_TRUE(AnalyseCharacter(ch, popts, editedRes, editedRep)) << editedRep.error;
    EXPECT_EQ(editedRes.status, ProverStatus::Infinite);
    ASSERT_FALSE(editedRes.loop.empty());
    EXPECT_EQ(editedRes.loop[0], lpIdx);

    // 3. SaveCharacterFilePatch writes cleanly & round-trips through LoadCharacterFile
    LoadReport saveRep;
    ASSERT_TRUE(SaveCharacterFilePatch(tmp.path.string(), "Characters/fighter_a.json", ch, opts, saveRep))
        << saveRep.error;

    CharacterData reloaded;
    LoadReport reloadRep;
    ASSERT_TRUE(LoadCharacterFile(tmp.path.string(), "Characters/fighter_a.json", opts, reloaded, reloadRep))
        << reloadRep.error;
    EXPECT_EQ(reloaded.moves[reloaded.FindMove("stand_lp")].damageHundredths, 3200);

    ProverResult reloadedRes;
    ProverReport reloadedPr;
    ASSERT_TRUE(AnalyseCharacter(reloaded, popts, reloadedRes, reloadedPr)) << reloadedPr.error;
    EXPECT_EQ(reloadedRes.status, ProverStatus::Infinite);

    // 4. Fail-closed A21 check: breaking startup+active+recovery vs clip frame count refuses write!
    reloaded.moves[reloaded.FindMove("stand_lp")].recovery += 5;
    LoadReport badSaveRep;
    EXPECT_FALSE(SaveCharacterFilePatch(tmp.path.string(), "Characters/fighter_a.json", reloaded, opts, badSaveRep));
    EXPECT_FALSE(badSaveRep.error.empty());
}

TEST(FighterStudio, EditorPanelOverlayAndPreviewStructsWorkCleanly) {
    editor::ViewportOverlay overlay;
    EXPECT_TRUE(overlay.Empty());

    editor::WireBox3D box{};
    box.min[0] = -13.0f; box.min[1] = 0.0f; box.min[2] = -10.0f;
    box.max[0] =  13.0f; box.max[1] = 60.0f; box.max[2] =  10.0f;
    box.label = "P1 HURT";
    overlay.boxes.push_back(box);
    EXPECT_FALSE(overlay.Empty());
    overlay.Clear();
    EXPECT_TRUE(overlay.Empty());

    editor::PreviewSceneRequest req;
    EXPECT_FALSE(req.Active());
    editor::PreviewActorDesc actor{};
    actor.name = "[Preview] P1";
    actor.modelPath = "Exported/Characters/fighter_a/model/fighter_a.gltf";
    actor.clipName = "stand_lp";
    actor.frameIndex = 3;
    req.actors.push_back(actor);
    EXPECT_TRUE(req.Active());
    req.Clear();
    EXPECT_FALSE(req.Active());
}
