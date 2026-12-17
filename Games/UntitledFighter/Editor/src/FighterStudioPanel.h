// Fighter Authoring Studio: live frame-data editor, 60 Hz animation scrubber,
// and kernel-matched 3D hitbox/hurtbox viewport gizmo studio synced directly
// with ComboProverPanel (Stage 5).
//
// Stays Engine-free and CseKernel-free: communicates 3D skinned preview actors
// and 3D world-space hitbox/hurtbox/pushbox overlays through the general-purpose
// editor::PanelContext seam (Editor/src/EditorPanel.h).
#pragma once

#include "EditorPanel.h"
#include "cse/data/CharacterData.h"

#include <cstdint>
#include <string>

// Shared live character document owned by UntitledFighterPanels.cpp so
// FighterStudioPanel and ComboProverPanel operate on ONE live CharacterData
// instance in memory: every frame-data edit re-runs the Combo Prover on the
// same frame, and clicking any move in ComboProverPanel jumps FighterStudioPanel
// straight to that move and highlights its 3D hitbox/hurtbox in the viewport.
struct FighterAuthoringSession {
    std::string               contentRoot = "Exported";
    std::string               relPath     = "Characters/fighter_a.json";
    cse::data::CharacterData  character;
    cse::data::LoadReport     loadReport;
    bool                      loaded        = false;
    bool                      loadAttempted = false;
    bool                      dirty         = false;
    std::string               selectedMoveId;
    std::string               pendingJumpMoveId;
    std::string               statusMessage;
    bool                      statusIsError = false;

    bool LoadFromDisk(const std::string& root, const std::string& newRelPath);
    bool SaveToDisk();
};

class FighterStudioPanel {
public:
    void Draw(const editor::PanelContext& ctx,
              FighterAuthoringSession& session,
              bool* pOpen = nullptr);

private:
    void syncSelection_(FighterAuthoringSession& session);
    void emitPreviewAndOverlay_(const editor::PanelContext& ctx,
                                const FighterAuthoringSession& session,
                                const cse::data::Move& move);
    void drawTimelineStrip_(const cse::data::Move& move, int totalFrames);

    char          pathBuf_[260]      = "Characters/fighter_a.json";
    char          moveFilter_[64]    = "";
    int           selectedMoveIdx_   = 0;
    int           currentFrame_      = 0;
    bool          playingAnim_       = false;
    bool          loopAnim_          = true;
    float         playbackAccumSec_  = 0.0f;
    float         playbackSpeed_     = 1.0f;
    bool          lockTotalFrames_   = true; // keep A21 clip duration intact by default

    // 3D Viewport Preview & Gizmo options
    bool          previewInViewport_ = true;
    bool          showTrainingRoom_  = true;
    bool          showHitbox_        = true;
    bool          showHurtbox_       = true;
    bool          showPushbox_       = true;
    bool          showReachRuler_    = true;
    bool          showGhostHitbox_   = true; // show hitbox outline during startup/recovery
    bool          pbrMaterialMode_   = true; // true = PBR (Vulkan RT), false = Toon
    bool          defenderCrouching_ = false;
    float         dummyGapPx_        = 36.0f; // body-to-body gap in kernel pixels
    float         boxDepthPx_        = 22.0f; // 3D extrusion thickness of hitbox/hurtbox volumes
    float         p1Tint_[3]         = { 0.95f, 0.55f, 0.35f };
    float         p2Tint_[3]         = { 0.40f, 0.65f, 0.95f };
    float         p1Metallic_        = 0.25f;
    float         p1Roughness_       = 0.35f;
    bool          focusCameraNext_   = true;
    bool          wasPreviewActive_  = false;

    // Add-cancel form state
    int           newCancelTarget_   = 0;
    int           newCancelDelay_    = 2;
    int           newCancelContact_  = 0; // 0=Hit, 1=Block, 2=Whiff, 3=Always
};
