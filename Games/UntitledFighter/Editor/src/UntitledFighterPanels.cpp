// The title's half of the editor panel seam: what this game contributes to a
// general-purpose editor, and the one function the editor calls to get it.
//
// Stage 5 wires BOTH fighting-game authoring panels onto one shared
// FighterAuthoringSession so:
//   - Fighter Authoring Studio edits live CharacterData (frame data, reach,
//     hurtboxes, invincibility, cancel edges) and previews skinned PBR/Toon
//     fighters + 3D hitbox/hurtbox gizmos in the Vulkan RT / OpenGL viewport.
//   - Combo Prover observes that exact same live CharacterData via its 64-bit
//     fingerprint and re-proves termination/infinites on every edit (~0.04 ms).
//   - Clicking any move button in Combo Prover (witness loop, dead cancel,
//     unreachable move, resource spender) jumps Fighter Authoring Studio
//     straight to that move's first active frame in the 3D viewport.
#include "EditorPanel.h"        // the HOST's seam, from Editor/src

#include "ComboProverPanel.h"
#include "FighterStudioPanel.h"

#include <memory>

namespace {

class ComboProverEditorPanel final : public editor::IEditorPanel {
public:
    explicit ComboProverEditorPanel(std::shared_ptr<FighterAuthoringSession> session)
        : session_(std::move(session)) {}

    const char* MenuLabel() const override { return "Combo Prover"; }
    bool VisibleByDefault() const override { return false; }

    void Draw(const editor::PanelContext& ctx, bool* pOpen) override {
        panel_.SetContentRoot(ctx.contentRoot);

        // When Fighter Authoring Studio has a live character loaded, feed that
        // exact in-memory CharacterData to the prover so every frame-data or
        // cancel edit re-runs the proof live on the same frame. Otherwise fall
        // back to ComboProverPanel's standalone path loader.
        const cse::data::CharacterData* liveChar =
            (session_ && session_->loaded) ? &session_->character : nullptr;

        const ComboProverActions actions = panel_.Draw(liveChar, pOpen);

        if (!actions.jumpToMoveId.empty() && session_) {
            // If the user loaded a character in Combo Prover before opening
            // Fighter Studio, adopt it into the shared session cleanly.
            if (!session_->loaded && panel_.loadedCharacter() != nullptr) {
                session_->character = *panel_.loadedCharacter();
                session_->loaded = true;
                session_->loadAttempted = true;
            }
            session_->pendingJumpMoveId = actions.jumpToMoveId;
            if (ctx.openPanelRequest) {
                *ctx.openPanelRequest = "Fighter Authoring Studio";
            }
        }
    }

private:
    std::shared_ptr<FighterAuthoringSession> session_;
    ComboProverPanel panel_;
};

class FighterStudioEditorPanel final : public editor::IEditorPanel {
public:
    explicit FighterStudioEditorPanel(std::shared_ptr<FighterAuthoringSession> session)
        : session_(std::move(session)) {}

    const char* MenuLabel() const override { return "Fighter Authoring Studio"; }
    bool VisibleByDefault() const override { return false; }

    void Draw(const editor::PanelContext& ctx, bool* pOpen) override {
        if (!session_) return;
        panel_.Draw(ctx, *session_, pOpen);
    }

private:
    std::shared_ptr<FighterAuthoringSession> session_;
    FighterStudioPanel panel_;
};

} // namespace

namespace editor {

void RegisterTitlePanels(PanelRegistry& registry) {
    auto sharedSession = std::make_shared<FighterAuthoringSession>();
    registry.Add(std::make_unique<FighterStudioEditorPanel>(sharedSession));
    registry.Add(std::make_unique<ComboProverEditorPanel>(sharedSession));
}

} // namespace editor
