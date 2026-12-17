#include "FighterStudioPanel.h"
#include "FighterStudioMath.h"

#include "imgui.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

using cse::data::AttackKind;
using cse::data::AttackKindBit;
using cse::data::BlockHeight;
using cse::data::Cancel;
using cse::data::CharacterData;
using cse::data::Contact;
using cse::data::InvincibilityWindow;
using cse::data::LoadCharacterFile;
using cse::data::LoadOptions;
using cse::data::LoadReport;
using cse::data::Move;
using cse::data::MoveIndex;
using cse::data::SaveCharacterFilePatch;
using cse::data::Stance;

using namespace untitledfighter::studio;

namespace {

const ImVec4 kColGood (0.35f, 0.90f, 0.45f, 1.0f);
const ImVec4 kColWarn (1.00f, 0.70f, 0.25f, 1.0f);
const ImVec4 kColBad  (1.00f, 0.35f, 0.32f, 1.0f);
const ImVec4 kColInfo (0.45f, 0.78f, 1.00f, 1.0f);

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

const char* stanceShort(Stance s) {
    switch (s) {
        case Stance::Standing:  return "ST";
        case Stance::Crouching: return "CR";
        case Stance::Air:       return "AIR";
        case Stance::Ground:    return "GRD";
        case Stance::Any:       return "ANY";
    }
    return "ANY";
}

const char* phaseLabel(FramePhase p) {
    switch (p) {
        case FramePhase::Startup:  return "STARTUP";
        case FramePhase::Active:   return "ACTIVE";
        case FramePhase::Recovery: return "RECOVERY";
    }
    return "STARTUP";
}

std::string joinContentPath(const std::string& root, const std::string& rel) {
    if (rel.empty()) return {};
    if (root.empty()) return rel;
    return (std::filesystem::path(root) / rel).generic_string();
}

int findClipLength(const CharacterData& c, const std::string& clipName) {
    for (const auto& cl : c.anim3dClips) {
        if (cl.name == clipName) return cl.frames;
    }
    return 0;
}

editor::WireBox3D makeSubBox3D(const SubBox& b, float zCenter, float halfDepth,
                               float r, float g, float bl, float a,
                               float fillAlpha, float thickness, std::string label) {
    editor::WireBox3D w{};
    w.min[0] = SubToWorldPx(b.x0);
    w.min[1] = SubToWorldPx(b.y0);
    w.min[2] = zCenter - halfDepth;
    w.max[0] = SubToWorldPx(b.x1);
    w.max[1] = SubToWorldPx(b.y1);
    w.max[2] = zCenter + halfDepth;
    w.color[0] = r; w.color[1] = g; w.color[2] = bl; w.color[3] = a;
    w.fillAlpha = fillAlpha;
    w.thickness = thickness;
    w.label = std::move(label);
    return w;
}

} // namespace

// --- FighterAuthoringSession -------------------------------------------------

bool FighterAuthoringSession::LoadFromDisk(const std::string& root, const std::string& newRelPath) {
    contentRoot = root.empty() ? "Exported" : root;
    relPath = newRelPath;
    loadAttempted = true;

    CharacterData next;
    LoadReport rep;
    LoadOptions opts;
    opts.contentRoot = contentRoot;

    if (!LoadCharacterFile(contentRoot, relPath, opts, next, rep)) {
        loadReport = std::move(rep);
        statusMessage = "Load failed: " + loadReport.error;
        statusIsError = true;
        return false;
    }

    character = std::move(next);
    loadReport = std::move(rep);
    loaded = true;
    dirty = false;
    if (!character.moves.empty()) {
        if (selectedMoveId.empty() || character.FindMove(selectedMoveId) == cse::data::kInvalidMove) {
            selectedMoveId = character.moves[0].id;
        }
    } else {
        selectedMoveId.clear();
    }
    statusMessage = "Loaded " + character.id + " (" + std::to_string(character.moves.size()) +
                    " moves, " + std::to_string(character.cancels.size()) + " cancels)";
    statusIsError = false;
    return true;
}

bool FighterAuthoringSession::SaveToDisk() {
    if (!loaded || relPath.empty()) {
        statusMessage = "Nothing loaded to save";
        statusIsError = true;
        return false;
    }

    LoadOptions opts;
    opts.contentRoot = contentRoot;
    LoadReport rep;
    if (!SaveCharacterFilePatch(contentRoot, relPath, character, opts, rep)) {
        statusMessage = "Save refused: " + rep.error;
        statusIsError = true;
        return false;
    }

    dirty = false;
    statusMessage = "Saved " + relPath + " (validated clean)";
    statusIsError = false;
    return true;
}

// --- FighterStudioPanel ------------------------------------------------------

void FighterStudioPanel::syncSelection_(FighterAuthoringSession& session) {
    if (!session.loaded || session.character.moves.empty()) {
        selectedMoveIdx_ = 0;
        currentFrame_ = 0;
        return;
    }

    // Handle jump requests coming from ComboProverPanel (clicking a loop witness,
    // dead cancel, unreachable move, or resource spender)!
    if (!session.pendingJumpMoveId.empty()) {
        const MoveIndex idx = session.character.FindMove(session.pendingJumpMoveId);
        if (idx != cse::data::kInvalidMove && idx < session.character.moves.size()) {
            selectedMoveIdx_ = static_cast<int>(idx);
            session.selectedMoveId = session.character.moves[idx].id;
            // Jump straight to the first active frame so the hitbox pops immediately!
            currentFrame_ = std::max(0, session.character.moves[idx].startup);
            playingAnim_ = false;
        }
        session.pendingJumpMoveId.clear();
    }

    if (selectedMoveIdx_ < 0 || selectedMoveIdx_ >= static_cast<int>(session.character.moves.size())) {
        selectedMoveIdx_ = 0;
    }
    session.selectedMoveId = session.character.moves[static_cast<std::size_t>(selectedMoveIdx_)].id;

    const int total = MoveTotalFrames(session.character.moves[static_cast<std::size_t>(selectedMoveIdx_)]);
    currentFrame_ = std::clamp(currentFrame_, 0, std::max(0, total - 1));
}

void FighterStudioPanel::drawTimelineStrip_(const Move& move, int totalFrames) {
    const float availW = std::max(120.0f, ImGui::GetContentRegionAvail().x);
    const float barH = 26.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + availW, p0.y + barH);

    ImGui::InvisibleButton("##frame_timeline_scrub", ImVec2(availW, barH));
    const bool hovered = ImGui::IsItemHovered();
    const bool active  = ImGui::IsItemActive();

    if ((active || (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))) && totalFrames > 0) {
        const float relX = std::clamp((ImGui::GetIO().MousePos.x - p0.x) / availW, 0.0f, 0.9999f);
        currentFrame_ = std::clamp(static_cast<int>(relX * static_cast<float>(totalFrames)), 0, totalFrames - 1);
        playingAnim_ = false;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, IM_COL32(20, 22, 28, 255), 3.0f);

    const float cellW = availW / static_cast<float>(std::max(1, totalFrames));
    for (int f = 0; f < totalFrames; ++f) {
        const float x0 = p0.x + static_cast<float>(f) * cellW;
        const float x1 = x0 + std::max(1.0f, cellW - 1.0f);
        const FramePhase ph = ClassifyFrame(move, f);

        ImU32 col = IM_COL32(55, 115, 210, 220); // startup blue
        if (ph == FramePhase::Active)   col = IM_COL32(225, 62, 58, 240);  // active red
        if (ph == FramePhase::Recovery) col = IM_COL32(58, 170, 95, 210);  // recovery green

        dl->AddRectFilled(ImVec2(x0, p0.y + 4.0f), ImVec2(x1, p1.y - 4.0f), col);

        const int tick1 = f + 1;
        if (move.hasCancelWindow && tick1 >= move.cancelWindowOpen && tick1 <= move.cancelWindowClose) {
            dl->AddRectFilled(ImVec2(x0, p0.y), ImVec2(x1, p0.y + 4.0f), IM_COL32(250, 195, 50, 255));
        }
        for (const InvincibilityWindow& w : move.invincibility) {
            if (tick1 >= w.fromTick && tick1 < w.fromTick + w.ticks) {
                dl->AddRectFilled(ImVec2(x0, p1.y - 4.0f), ImVec2(x1, p1.y), IM_COL32(255, 245, 175, 255));
                break;
            }
        }
    }

    // Current frame playhead highlight
    const float hx0 = p0.x + static_cast<float>(currentFrame_) * cellW;
    const float hx1 = hx0 + std::max(2.0f, cellW);
    dl->AddRect(ImVec2(hx0, p0.y), ImVec2(hx1, p1.y), IM_COL32(255, 255, 255, 255), 0.0f, 0, 2.0f);
    dl->AddRect(p0, p1, IM_COL32(95, 100, 118, 220), 3.0f);

    if (hovered && totalFrames > 0) {
        const float relX = std::clamp((ImGui::GetIO().MousePos.x - p0.x) / availW, 0.0f, 0.9999f);
        const int hf = std::clamp(static_cast<int>(relX * static_cast<float>(totalFrames)), 0, totalFrames - 1);
        ImGui::SetTooltip("Frame %d / %d (%s)\nClick or drag to scrub",
                          hf + 1, totalFrames, phaseLabel(ClassifyFrame(move, hf)));
    }
}

void FighterStudioPanel::emitPreviewAndOverlay_(const editor::PanelContext& ctx,
                                                const FighterAuthoringSession& session,
                                                const Move& move) {
    if (!previewInViewport_ || ctx.playing) {
        wasPreviewActive_ = false;
        return;
    }

    const std::int32_t halfWSub = cse::data::kDefaultBodyHalfWidthSub;
    const std::int32_t gapSub   = static_cast<std::int32_t>(std::lround(dummyGapPx_ * static_cast<float>(kSubPerPx)));
    const std::int32_t centerDistSub = 2 * halfWSub + gapSub;
    const std::int32_t atkXSub  = -centerDistSub / 2;
    const std::int32_t defXSub  = atkXSub + centerDistSub;

    const FrameBoxSnapshot snap = EvaluateFrameBoxes(
        session.character, move, currentFrame_, atkXSub, defXSub, defenderCrouching_);

    const float atkX = SubToWorldPx(atkXSub);
    const float defX = SubToWorldPx(defXSub);

    // 1. Emit transient 3D preview actors (skinned P1 + P2 + optional Training Room)
    if (ctx.preview) {
        const std::string modelPath = !session.character.anim3dModel.empty()
            ? joinContentPath(session.contentRoot, session.character.anim3dModel)
            : joinContentPath(session.contentRoot, "Characters/fighter_a/model/fighter_a.gltf");

        const std::string p1Clip = move.anim3dClip.empty() ? move.id : move.anim3dClip;
        const std::string p2Clip = defenderCrouching_ ? "crouch_idle" : "idle";

        // Attacker P1
        {
            editor::PreviewActorDesc p1{};
            p1.name = "[Preview] Fighter P1 (" + move.id + ")";
            p1.modelPath = modelPath;
            p1.clipName = p1Clip;
            p1.frameIndex = static_cast<std::uint32_t>(std::max(0, currentFrame_));
            p1.position[0] = atkX; p1.position[1] = 0.0f; p1.position[2] = 0.0f;
            p1.rotationDeg[1] = 90.0f; // face +X (ADR-019 D5: yaw, never negative scale)
            p1.overrideMaterial = true;
            p1.toonShading = !pbrMaterialMode_;
            p1.baseColor[0] = p1Tint_[0]; p1.baseColor[1] = p1Tint_[1]; p1.baseColor[2] = p1Tint_[2];
            p1.metallic = p1Metallic_;
            p1.roughness = p1Roughness_;
            if (snap.isInvincible) {
                p1.emissive[0] = 0.45f; p1.emissive[1] = 0.38f; p1.emissive[2] = 0.12f;
            }
            ctx.preview->actors.push_back(std::move(p1));
        }

        // Training Dummy P2
        {
            editor::PreviewActorDesc p2{};
            p2.name = "[Preview] Training Dummy P2";
            p2.modelPath = modelPath;
            p2.clipName = p2Clip;
            p2.frameIndex = static_cast<std::uint32_t>(currentFrame_ % 2);
            p2.position[0] = defX; p2.position[1] = 0.0f; p2.position[2] = 0.5f;
            p2.rotationDeg[1] = -90.0f; // face -X
            p2.overrideMaterial = true;
            p2.toonShading = !pbrMaterialMode_;
            p2.baseColor[0] = p2Tint_[0]; p2.baseColor[1] = p2Tint_[1]; p2.baseColor[2] = p2Tint_[2];
            p2.metallic = p1Metallic_;
            p2.roughness = p1Roughness_;
            if (snap.hitboxActive && snap.wouldConnect) {
                // Flash dummy slightly on active contact frame!
                p2.emissive[0] = 0.50f; p2.emissive[1] = 0.10f; p2.emissive[2] = 0.08f;
            }
            ctx.preview->actors.push_back(std::move(p2));
        }

        // Optional Training Room 3D stage backdrop
        if (showTrainingRoom_) {
            const std::string stagePath = joinContentPath(
                session.contentRoot, "UntitledFighter/Stage/training_room.gltf");
            if (std::filesystem::exists(stagePath)) {
                editor::PreviewActorDesc stage{};
                stage.name = "[Preview] Training Room";
                stage.modelPath = stagePath;
                stage.castsShadow = false;
                ctx.preview->actors.push_back(std::move(stage));
            }
        }

        if (focusCameraNext_ || !wasPreviewActive_) {
            ctx.preview->camera.focusRequested = true;
            ctx.preview->camera.position[0] = 0.0f;
            ctx.preview->camera.position[1] = 44.0f;
            ctx.preview->camera.position[2] = 175.0f;
            ctx.preview->camera.target[0] = 0.0f;
            ctx.preview->camera.target[1] = 32.0f;
            ctx.preview->camera.target[2] = 0.0f;
            ctx.preview->camera.farClip = 2500.0f;
            focusCameraNext_ = false;
        }
        wasPreviewActive_ = true;
    }

    // 2. Emit 3D world-space hitbox / hurtbox / pushbox / reach gizmos
    if (ctx.overlay) {
        const float halfD = std::max(2.0f, boxDepthPx_ * 0.5f);

        if (showPushbox_) {
            ctx.overlay->boxes.push_back(makeSubBox3D(
                snap.attackerPushbox, 0.0f, halfD * 0.72f,
                1.0f, 0.85f, 0.20f, 0.80f, 0.05f, 1.5f, ""));
            ctx.overlay->boxes.push_back(makeSubBox3D(
                snap.defenderPushbox, 0.5f, halfD * 0.72f,
                1.0f, 0.85f, 0.20f, 0.80f, 0.05f, 1.5f, ""));
        }

        if (showHurtbox_) {
            if (move.hasHurtboxOverride) {
                ctx.overlay->boxes.push_back(makeSubBox3D(
                    snap.attackerHurtbox, 0.0f, halfD,
                    0.20f, 0.92f, 0.95f, 0.95f, 0.14f, 2.0f, "P1 HURT (OVR)"));
            } else {
                ctx.overlay->boxes.push_back(makeSubBox3D(
                    snap.attackerHurtbox, 0.0f, halfD,
                    0.22f, 0.90f, 0.42f, 0.90f, 0.12f, 2.0f,
                    snap.isInvincible ? "P1 INVINCIBLE" : "P1 HURT"));
            }

            const bool hitNow = snap.hitboxActive && snap.wouldConnect;
            ctx.overlay->boxes.push_back(makeSubBox3D(
                snap.defenderHurtbox, 0.5f, halfD,
                hitNow ? 1.0f : 0.22f,
                hitNow ? 0.45f : 0.85f,
                hitNow ? 0.20f : 0.48f,
                0.95f,
                hitNow ? 0.24f : 0.12f,
                2.0f,
                defenderCrouching_ ? "P2 HURT (CR)" : "P2 HURT"));
        }

        if (snap.isInvincible) {
            ctx.overlay->boxes.push_back(makeSubBox3D(
                snap.attackerHurtbox, 0.0f, halfD * 1.18f,
                1.0f, 0.92f, 0.45f, 1.0f, 0.18f, 2.5f, ""));
        }

        if (showHitbox_ && snap.hasHitboxGeometry) {
            if (snap.hitboxActive) {
                ctx.overlay->boxes.push_back(makeSubBox3D(
                    snap.attackerHitbox, 0.0f, halfD * 1.08f,
                    1.0f, 0.22f, 0.22f, 1.0f, 0.26f, 2.6f,
                    snap.wouldConnect ? "HITBOX [CONTACT!]" : "HITBOX [ACTIVE]"));
            } else if (showGhostHitbox_) {
                ctx.overlay->boxes.push_back(makeSubBox3D(
                    snap.attackerHitbox, 0.0f, halfD * 1.02f,
                    1.0f, 0.45f, 0.35f, 0.42f, 0.04f, 1.2f, "HITBOX (ghost)"));
            }
        }

        if (showReachRuler_) {
            const float p1Front = SubToWorldPx(snap.attackerPushbox.x1);
            const float p2Front = SubToWorldPx(snap.defenderPushbox.x0);
            editor::Line3D gapLine{};
            gapLine.a[0] = p1Front; gapLine.a[1] = 2.0f; gapLine.a[2] = halfD + 2.0f;
            gapLine.b[0] = p2Front; gapLine.b[1] = 2.0f; gapLine.b[2] = halfD + 2.0f;
            gapLine.color[0] = snap.wouldConnect ? 0.35f : 0.95f;
            gapLine.color[1] = snap.wouldConnect ? 0.95f : 0.65f;
            gapLine.color[2] = 0.35f;
            gapLine.color[3] = 0.95f;
            gapLine.thickness = 2.5f;
            ctx.overlay->lines.push_back(gapLine);

            char badge[96];
            if (move.reachSub == cse::data::kNoReach) {
                std::snprintf(badge, sizeof(badge), "Gap %.1f px | Reach: projectile/none",
                              SubToWorldPx(snap.gapSub));
            } else {
                std::snprintf(badge, sizeof(badge), "Gap %.1f px / Reach %.1f px (%s)",
                              SubToWorldPx(snap.gapSub),
                              SubToWorldPx(move.reachSub),
                              snap.wouldConnect ? "IN RANGE" : "WHIFF");
            }
            editor::Label3D lbl{};
            lbl.pos[0] = 0.5f * (p1Front + p2Front);
            lbl.pos[1] = -6.0f;
            lbl.pos[2] = halfD + 2.0f;
            lbl.color[0] = gapLine.color[0];
            lbl.color[1] = gapLine.color[1];
            lbl.color[2] = gapLine.color[2];
            lbl.color[3] = 1.0f;
            lbl.text = badge;
            ctx.overlay->labels.push_back(std::move(lbl));
        }
    }
}

void FighterStudioPanel::Draw(const editor::PanelContext& ctx,
                              FighterAuthoringSession& session,
                              bool* pOpen) {
    if (!ImGui::Begin("Fighter Authoring Studio", pOpen)) {
        ImGui::End();
        return;
    }

    // Auto-load the default shipped character on first open so designers land
    // immediately on a live 3D fighter + frame timeline + Combo Prover verdict.
    if (!session.loadAttempted) {
        session.LoadFromDisk(ctx.contentRoot, pathBuf_);
    } else if (std::strcmp(pathBuf_, session.relPath.c_str()) != 0 && !session.relPath.empty()) {
        std::snprintf(pathBuf_, sizeof(pathBuf_), "%s", session.relPath.c_str());
    }

    // ---- Top Character Bar ----
    ImGui::SetNextItemWidth(220.0f);
    const bool enterPressed = ImGui::InputText("##fighter_path", pathBuf_, sizeof(pathBuf_),
                                               ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Load") || enterPressed) {
        if (session.LoadFromDisk(ctx.contentRoot, pathBuf_)) {
            selectedMoveIdx_ = 0;
            currentFrame_ = 0;
            focusCameraNext_ = true;
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("fighter_a")) {
        std::snprintf(pathBuf_, sizeof(pathBuf_), "%s", "Characters/fighter_a.json");
        if (session.LoadFromDisk(ctx.contentRoot, pathBuf_)) {
            selectedMoveIdx_ = 0;
            currentFrame_ = 0;
        }
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("fighter_a_infinite")) {
        std::snprintf(pathBuf_, sizeof(pathBuf_), "%s", "Characters/fighter_a_infinite.json");
        if (session.LoadFromDisk(ctx.contentRoot, pathBuf_)) {
            selectedMoveIdx_ = 0;
            currentFrame_ = 0;
        }
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(!session.loaded || !session.dirty || ctx.playing);
    if (session.dirty) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.56f, 0.28f, 1.0f));
    if (ImGui::Button(session.dirty ? "Save JSON *" : "Save JSON")) {
        session.SaveToDisk();
    }
    if (session.dirty) ImGui::PopStyleColor();
    ImGui::EndDisabled();

    ImGui::SameLine();
    ImGui::BeginDisabled(!session.loaded || !session.dirty || ctx.playing);
    if (ImGui::Button("Revert")) {
        session.LoadFromDisk(ctx.contentRoot, session.relPath);
    }
    ImGui::EndDisabled();

    if (!session.statusMessage.empty()) {
        ImGui::TextColored(session.statusIsError ? kColBad : kColGood, "%s", session.statusMessage.c_str());
    }
    if (ctx.playing) {
        ImGui::TextColored(kColWarn, "Play mode active: frame-data editing and viewport preview are paused.");
    }

    if (!session.loaded || session.character.moves.empty()) {
        ImGui::TextDisabled("Load a character JSON (e.g. Characters/fighter_a.json) to start authoring.");
        ImGui::End();
        return;
    }

    syncSelection_(session);
    Move& move = session.character.moves[static_cast<std::size_t>(selectedMoveIdx_)];
    const int totalFrames = MoveTotalFrames(move);

    // Advance 60 Hz animation scrubber when Playing
    if (playingAnim_ && ctx.deltaTime > 0.0f && totalFrames > 0) {
        playbackAccumSec_ += ctx.deltaTime * playbackSpeed_;
        constexpr float kTickSec = 1.0f / 60.0f;
        while (playbackAccumSec_ >= kTickSec) {
            playbackAccumSec_ -= kTickSec;
            ++currentFrame_;
            if (currentFrame_ >= totalFrames) {
                if (loopAnim_) {
                    currentFrame_ = 0;
                } else {
                    currentFrame_ = totalFrames - 1;
                    playingAnim_ = false;
                    break;
                }
            }
        }
    }

    ImGui::Separator();

    // ---- 3D Viewport Preview & Gizmo Toolbar ----
    ImGui::Checkbox("3D Viewport Preview", &previewInViewport_);
    ImGui::SameLine();
    if (ImGui::SmallButton("Frame Camera")) {
        focusCameraNext_ = true;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Stage", &showTrainingRoom_);
    ImGui::SameLine();
    ImGui::Checkbox("Hitbox", &showHitbox_);
    ImGui::SameLine();
    ImGui::Checkbox("Hurtbox", &showHurtbox_);
    ImGui::SameLine();
    ImGui::Checkbox("Pushbox", &showPushbox_);
    ImGui::SameLine();
    ImGui::Checkbox("Ruler", &showReachRuler_);

    // ---- Split Main Body: Move Browser (left) | Timeline + Frame Inspector (right) ----
    const float panelW = ImGui::GetContentRegionAvail().x;
    const float leftW = std::clamp(panelW * 0.34f, 180.0f, 290.0f);

    if (ImGui::BeginChild("##fighter_moves_col", ImVec2(leftW, 0.0f), true)) {
        ImGui::TextColored(kColInfo, "Moves (%zu)", session.character.moves.size());
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##move_filter", "Filter moves...", moveFilter_, sizeof(moveFilter_));
        const std::string needle = toLowerCopy(moveFilter_);
        ImGui::Separator();

        for (int i = 0; i < static_cast<int>(session.character.moves.size()); ++i) {
            const Move& m = session.character.moves[static_cast<std::size_t>(i)];
            if (!needle.empty()) {
                if (toLowerCopy(m.id).find(needle) == std::string::npos &&
                    toLowerCopy(m.label).find(needle) == std::string::npos) {
                    continue;
                }
            }
            const int onHit = MoveOnHitAdvantage(m);
            char row[160];
            std::snprintf(row, sizeof(row), "[%s] %s  (%d/%d/%d, %+d)##mv_%d",
                          stanceShort(m.stance), m.id.c_str(),
                          m.startup, m.active, m.recovery, onHit, i);
            const bool isSel = (i == selectedMoveIdx_);
            if (ImGui::Selectable(row, isSel)) {
                selectedMoveIdx_ = i;
                session.selectedMoveId = m.id;
                currentFrame_ = std::clamp(m.startup, 0, std::max(0, MoveTotalFrames(m) - 1));
                playingAnim_ = false;
            }
        }
    }
    ImGui::EndChild();

    ImGui::SameLine();

    if (ImGui::BeginChild("##fighter_detail_col", ImVec2(0.0f, 0.0f), true)) {
        const int onHit   = MoveOnHitAdvantage(move);
        const int onBlock = MoveOnBlockAdvantage(move);
        const std::string clipName = move.anim3dClip.empty() ? move.id : move.anim3dClip;
        const int clipLen = findClipLength(session.character, clipName);

        ImGui::TextColored(kColInfo, "%s", move.id.c_str());
        if (!move.label.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("— %s", move.label.c_str());
        }
        ImGui::Text("Total: %df  |  On Hit: ", totalFrames);
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(onHit > 0 ? kColGood : (onHit == 0 ? kColWarn : kColBad), "%+df", onHit);
        ImGui::SameLine();
        ImGui::Text(" |  On Block: ");
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(onBlock > 0 ? kColGood : (onBlock == 0 ? kColWarn : kColBad), "%+df", onBlock);
        if (clipLen > 0) {
            ImGui::SameLine();
            const bool match = (clipLen == totalFrames);
            ImGui::TextColored(match ? kColGood : kColWarn, " |  3D Clip '%s': %df%s",
                               clipName.c_str(), clipLen, match ? "" : " (A21 mismatch!)");
        }

        // ---- 60 Hz Scrubber Controls ----
        if (ImGui::Button(playingAnim_ ? "Pause" : "Play")) {
            playingAnim_ = !playingAnim_;
        }
        ImGui::SameLine();
        if (ImGui::Button("-1f")) {
            playingAnim_ = false;
            currentFrame_ = (currentFrame_ > 0) ? (currentFrame_ - 1) : (totalFrames - 1);
        }
        ImGui::SameLine();
        if (ImGui::Button("+1f")) {
            playingAnim_ = false;
            currentFrame_ = (currentFrame_ + 1) % totalFrames;
        }
        ImGui::SameLine();
        if (ImGui::Button("Active")) {
            playingAnim_ = false;
            currentFrame_ = std::clamp(move.startup, 0, totalFrames - 1);
        }
        ImGui::SameLine();
        ImGui::Checkbox("Loop", &loopAnim_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(76.0f);
        ImGui::SliderFloat("##spd", &playbackSpeed_, 0.1f, 2.0f, "%.2fx");

        drawTimelineStrip_(move, totalFrames);

        // Evaluate current frame snapshot for instant status bar
        const std::int32_t halfWSub = cse::data::kDefaultBodyHalfWidthSub;
        const std::int32_t gapSub = static_cast<std::int32_t>(std::lround(dummyGapPx_ * static_cast<float>(kSubPerPx)));
        const std::int32_t distSub = 2 * halfWSub + gapSub;
        const FrameBoxSnapshot snap = EvaluateFrameBoxes(
            session.character, move, currentFrame_, -distSub / 2, distSub - distSub / 2, defenderCrouching_);

        ImGui::Text("Frame %d/%d  [%s]", currentFrame_ + 1, totalFrames, phaseLabel(snap.phase));
        ImGui::SameLine();
        ImGui::TextColored(snap.hitboxActive ? kColBad : ImVec4(0.6f, 0.6f, 0.65f, 1.f),
                           snap.hitboxActive ? " | HITBOX LIVE" : " | Hitbox Off");
        if (snap.hasHitboxGeometry) {
            ImGui::SameLine();
            ImGui::TextColored(snap.wouldConnect ? kColGood : kColWarn,
                               snap.wouldConnect ? " | IN RANGE" : " | WHIFF");
        }
        if (snap.inCancelWindow) {
            ImGui::SameLine();
            ImGui::TextColored(kColWarn, " | CANCEL");
        }
        if (snap.isInvincible) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(1.0f, 0.95f, 0.55f, 1.0f), " | INVINCIBLE");
        }

        ImGui::Separator();

        // ---- Live Frame Data (Instant Sync to ComboProverPanel!) ----
        ImGui::BeginDisabled(ctx.playing);
        if (ImGui::CollapsingHeader("Frame Data & Reach (Live Combo Prover Sync)", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (clipLen > 0) {
                ImGui::Checkbox("Lock Total Frames to 3D Clip (A21)", &lockTotalFrames_);
            }
            bool edited = false;

            int s = move.startup;
            int a = move.active;
            int r = move.recovery;
            const int targetTotal = (clipLen > 0) ? clipLen : totalFrames;

            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("Startup", &s, 0.25f, 0, 120)) {
                s = std::clamp(s, 0, lockTotalFrames_ ? std::max(0, targetTotal - std::max(1, a)) : 120);
                move.startup = s;
                if (lockTotalFrames_) move.recovery = std::max(0, targetTotal - move.startup - move.active);
                edited = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("Active", &a, 0.25f, 1, 60)) {
                a = std::clamp(a, 1, lockTotalFrames_ ? std::max(1, targetTotal - move.startup) : 60);
                move.active = a;
                if (lockTotalFrames_) move.recovery = std::max(0, targetTotal - move.startup - move.active);
                edited = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("Recovery", &r, 0.25f, 0, 120)) {
                r = std::clamp(r, 0, 120);
                move.recovery = r;
                if (lockTotalFrames_ && clipLen > 0) {
                    // User explicitly edited recovery -> unlock A21 auto-balance
                    lockTotalFrames_ = false;
                }
                edited = true;
            }

            int hs = move.hitstun;
            int bs = move.blockstunTicks;
            int hstop = move.hitstopTicks;
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("Hitstun", &hs, 0.25f, 0, 120)) { move.hitstun = hs; edited = true; }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("Blockstun", &bs, 0.25f, 0, 120)) { move.blockstunTicks = bs; edited = true; }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragInt("Hitstop", &hstop, 0.25f, 0, 60)) { move.hitstopTicks = hstop; edited = true; }

            float dmg = static_cast<float>(move.damageHundredths) / 100.0f;
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragFloat("Damage", &dmg, 1.0f, 0.0f, 1000.0f, "%.1f")) {
                move.damageHundredths = static_cast<std::int32_t>(std::lround(dmg * 100.0f));
                edited = true;
            }
            ImGui::SameLine();
            bool hasReach = (move.reachSub != cse::data::kNoReach);
            if (ImGui::Checkbox("Reach##en", &hasReach)) {
                move.reachSub = hasReach ? (40 * kSubPerPx) : cse::data::kNoReach;
                edited = true;
            }
            if (hasReach) {
                ImGui::SameLine();
                float reachPx = SubToWorldPx(move.reachSub);
                ImGui::SetNextItemWidth(110.0f);
                if (ImGui::DragFloat("Reach (px)", &reachPx, 0.5f, 0.0f, 300.0f, "%.1f")) {
                    move.reachSub = static_cast<std::int32_t>(std::lround(reachPx * static_cast<float>(kSubPerPx)));
                    edited = true;
                }
            }

            float pushPx = SubToWorldPx(move.pushbackSub);
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::DragFloat("Pushback (px)", &pushPx, 0.5f, 0.0f, 200.0f, "%.1f")) {
                move.pushbackSub = static_cast<std::int32_t>(std::lround(pushPx * static_cast<float>(kSubPerPx)));
                edited = true;
            }
            ImGui::SameLine();
            int stanceIdx = static_cast<int>(move.stance);
            const char* kStances[] = { "Any", "Ground", "Air", "Standing", "Crouching" };
            ImGui::SetNextItemWidth(110.0f);
            if (ImGui::Combo("Stance", &stanceIdx, kStances, 5)) {
                move.stance = static_cast<Stance>(stanceIdx);
                edited = true;
            }
            ImGui::SameLine();
            int blkIdx = static_cast<int>(move.blockedAs);
            const char* kBlocks[] = { "High (Overhead)", "Mid", "Low" };
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::Combo("Blocked As", &blkIdx, kBlocks, 3)) {
                move.blockedAs = static_cast<BlockHeight>(blkIdx);
                edited = true;
            }

            // Cancel window
            bool hasCW = move.hasCancelWindow;
            if (ImGui::Checkbox("Cancel Window", &hasCW)) {
                move.hasCancelWindow = hasCW;
                if (hasCW && move.cancelWindowClose < move.cancelWindowOpen) {
                    move.cancelWindowOpen = std::max(1, move.startup + 1);
                    move.cancelWindowClose = std::max(move.cancelWindowOpen, move.startup + move.active + 2);
                }
                edited = true;
            }
            if (move.hasCancelWindow) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(85.0f);
                if (ImGui::DragInt("Open", &move.cancelWindowOpen, 0.25f, 1, totalFrames)) {
                    move.cancelWindowClose = std::max(move.cancelWindowClose, move.cancelWindowOpen);
                    edited = true;
                }
                ImGui::SameLine();
                ImGui::SetNextItemWidth(85.0f);
                if (ImGui::DragInt("Close", &move.cancelWindowClose, 0.25f, move.cancelWindowOpen, totalFrames)) {
                    edited = true;
                }
            }

            // Per-move Hurtbox Override (e.g. low-profiling crouching normals / hop-overs)
            bool hasHurtOvr = move.hasHurtboxOverride;
            if (ImGui::Checkbox("Custom Hurtbox Override (px)", &hasHurtOvr)) {
                move.hasHurtboxOverride = hasHurtOvr;
                if (hasHurtOvr && (move.hurtboxOverride.x1 <= move.hurtboxOverride.x0 ||
                                   move.hurtboxOverride.y1 <= move.hurtboxOverride.y0)) {
                    move.hurtboxOverride.x0 = -cse::data::kDefaultBodyHalfWidthSub;
                    move.hurtboxOverride.y0 = 0;
                    move.hurtboxOverride.x1 =  cse::data::kDefaultBodyHalfWidthSub;
                    move.hurtboxOverride.y1 = (move.stance == Stance::Crouching && session.character.crouchHeightSub > 0)
                        ? session.character.crouchHeightSub
                        : cse::data::kDefaultBodyHeightSub;
                }
                edited = true;
            }
            if (move.hasHurtboxOverride) {
                float b[4] = {
                    SubToWorldPx(move.hurtboxOverride.x0),
                    SubToWorldPx(move.hurtboxOverride.y0),
                    SubToWorldPx(move.hurtboxOverride.x1),
                    SubToWorldPx(move.hurtboxOverride.y1)
                };
                if (ImGui::DragFloat4("x0, y0, x1, y1", b, 0.5f, -200.0f, 200.0f, "%.1f")) {
                    if (b[2] <= b[0] + 1.0f) b[2] = b[0] + 1.0f;
                    if (b[3] <= b[1] + 1.0f) b[3] = b[1] + 1.0f;
                    move.hurtboxOverride.x0 = static_cast<std::int32_t>(std::lround(b[0] * static_cast<float>(kSubPerPx)));
                    move.hurtboxOverride.y0 = static_cast<std::int32_t>(std::lround(b[1] * static_cast<float>(kSubPerPx)));
                    move.hurtboxOverride.x1 = static_cast<std::int32_t>(std::lround(b[2] * static_cast<float>(kSubPerPx)));
                    move.hurtboxOverride.y1 = static_cast<std::int32_t>(std::lround(b[3] * static_cast<float>(kSubPerPx)));
                    edited = true;
                }
            }

            if (edited) {
                session.dirty = true;
            }
        }

        // ---- Invincibility Windows ----
        if (ImGui::CollapsingHeader("Invincibility Windows")) {
            int removeIdx = -1;
            for (int wi = 0; wi < static_cast<int>(move.invincibility.size()); ++wi) {
                InvincibilityWindow& w = move.invincibility[static_cast<std::size_t>(wi)];
                ImGui::PushID(wi);
                ImGui::SetNextItemWidth(70.0f);
                if (ImGui::DragInt("From", &w.fromTick, 0.25f, 1, totalFrames)) session.dirty = true;
                ImGui::SameLine();
                ImGui::SetNextItemWidth(70.0f);
                if (ImGui::DragInt("Ticks", &w.ticks, 0.25f, 1, totalFrames)) session.dirty = true;
                ImGui::SameLine();
                bool isAll = (w.kinds == cse::data::kAllAttackKinds);
                bool isAir = !isAll && ((w.kinds & AttackKindBit(AttackKind::Aerial)) != 0);
                if (ImGui::SmallButton(isAll ? "All" : (isAir ? "Aerial" : "Custom"))) {
                    w.kinds = isAll ? AttackKindBit(AttackKind::Aerial) : cse::data::kAllAttackKinds;
                    session.dirty = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("X")) removeIdx = wi;
                ImGui::PopID();
            }
            if (removeIdx >= 0) {
                move.invincibility.erase(move.invincibility.begin() + removeIdx);
                session.dirty = true;
            }
            if (ImGui::SmallButton("+ Add Invincibility Window")) {
                InvincibilityWindow nw{};
                nw.fromTick = 1;
                nw.ticks = std::max(1, std::min(6, totalFrames));
                nw.kinds = AttackKindBit(AttackKind::Aerial);
                move.invincibility.push_back(nw);
                session.dirty = true;
            }
        }

        // ---- Outgoing Cancel Edges (Live Combo Prover Graph) ----
        if (ImGui::CollapsingHeader("Outgoing Cancel Edges", ImGuiTreeNodeFlags_DefaultOpen)) {
            const MoveIndex curIdx = static_cast<MoveIndex>(selectedMoveIdx_);
            int eraseCancelIdx = -1;
            int shownCount = 0;

            for (int ci = 0; ci < static_cast<int>(session.character.cancels.size()); ++ci) {
                Cancel& edge = session.character.cancels[static_cast<std::size_t>(ci)];
                if (edge.from != curIdx) continue;
                ++shownCount;
                const char* toName = (edge.to < session.character.moves.size())
                    ? session.character.moves[edge.to].id.c_str()
                    : "?";

                ImGui::PushID(ci);
                if (ImGui::SmallButton("->")) {
                    selectedMoveIdx_ = static_cast<int>(edge.to);
                    session.selectedMoveId = toName;
                    currentFrame_ = std::max(0, session.character.moves[edge.to].startup);
                }
                ImGui::SameLine();
                ImGui::Text("%-18s", toName);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(64.0f);
                if (ImGui::DragInt("delay", &edge.delay, 0.25f, 0, 60)) {
                    session.dirty = true;
                }
                ImGui::SameLine();
                int cIdx = static_cast<int>(edge.on);
                const char* kContacts[] = { "Hit", "Block", "Whiff", "Always" };
                ImGui::SetNextItemWidth(76.0f);
                if (ImGui::Combo("##on", &cIdx, kContacts, 4)) {
                    edge.on = static_cast<Contact>(cIdx);
                    session.dirty = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Del")) {
                    eraseCancelIdx = ci;
                }
                ImGui::PopID();
            }

            if (shownCount == 0) {
                ImGui::TextDisabled("No outgoing cancels from %s.", move.id.c_str());
            }

            if (eraseCancelIdx >= 0) {
                session.character.cancels.erase(session.character.cancels.begin() + eraseCancelIdx);
                session.character.RebuildIndices();
                session.dirty = true;
            }

            ImGui::Separator();
            newCancelTarget_ = std::clamp(newCancelTarget_, 0, static_cast<int>(session.character.moves.size()) - 1);
            ImGui::SetNextItemWidth(140.0f);
            if (ImGui::BeginCombo("##new_cancel_to",
                                  session.character.moves[static_cast<std::size_t>(newCancelTarget_)].id.c_str())) {
                for (int i = 0; i < static_cast<int>(session.character.moves.size()); ++i) {
                    const bool sel = (i == newCancelTarget_);
                    if (ImGui::Selectable(session.character.moves[static_cast<std::size_t>(i)].id.c_str(), sel)) {
                        newCancelTarget_ = i;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(60.0f);
            ImGui::DragInt("Delay##nc", &newCancelDelay_, 0.25f, 0, 60);
            ImGui::SameLine();
            const char* kContacts[] = { "Hit", "Block", "Whiff", "Always" };
            ImGui::SetNextItemWidth(76.0f);
            ImGui::Combo("##nc_on", &newCancelContact_, kContacts, 4);
            ImGui::SameLine();
            if (ImGui::Button("+ Add Cancel")) {
                Cancel nc{};
                nc.from  = curIdx;
                nc.to    = static_cast<MoveIndex>(newCancelTarget_);
                nc.delay = std::max(0, newCancelDelay_);
                nc.on    = static_cast<Contact>(std::clamp(newCancelContact_, 0, 3));
                nc.certain = true;
                session.character.cancels.push_back(std::move(nc));
                session.character.RebuildIndices();
                session.dirty = true;
            }
        }
        ImGui::EndDisabled();

        // ---- 3D Training Dummy Spacing & Vulkan PBR Look ----
        if (ImGui::CollapsingHeader("3D Training Dummy & Vulkan PBR Look", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SetNextItemWidth(160.0f);
            ImGui::SliderFloat("Dummy Gap (px)", &dummyGapPx_, 0.0f, 150.0f, "%.1f px");
            ImGui::SameLine();
            if (ImGui::SmallButton("0px")) dummyGapPx_ = 0.0f;
            if (move.reachSub != cse::data::kNoReach && move.reachSub >= 0) {
                ImGui::SameLine();
                if (ImGui::SmallButton("Exact Reach")) {
                    dummyGapPx_ = SubToWorldPx(move.reachSub);
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("Whiff (+1px)")) {
                    dummyGapPx_ = SubToWorldPx(move.reachSub) + 1.0f;
                }
            }
            ImGui::SameLine();
            ImGui::Checkbox("Dummy Crouch", &defenderCrouching_);

            ImGui::Checkbox("PBR Material (Vulkan RT)", &pbrMaterialMode_);
            ImGui::SameLine();
            ImGui::Checkbox("Ghost Hitbox", &showGhostHitbox_);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(85.0f);
            ImGui::SliderFloat("Box Depth", &boxDepthPx_, 4.0f, 60.0f, "%.0f px");

            ImGui::SetNextItemWidth(100.0f);
            ImGui::ColorEdit3("P1 Tint", p1Tint_, ImGuiColorEditFlags_NoInputs);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(100.0f);
            ImGui::ColorEdit3("P2 Tint", p2Tint_, ImGuiColorEditFlags_NoInputs);
            if (pbrMaterialMode_) {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(76.0f);
                ImGui::SliderFloat("Metal", &p1Metallic_, 0.0f, 1.0f, "%.2f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(76.0f);
                ImGui::SliderFloat("Rough", &p1Roughness_, 0.08f, 1.0f, "%.2f");
            }
        }
    }
    ImGui::EndChild();

    // Emit live 3D skinned fighter preview + 3D hitbox/hurtbox overlays for the viewport
    emitPreviewAndOverlay_(ctx, session, move);

    ImGui::End();
}
