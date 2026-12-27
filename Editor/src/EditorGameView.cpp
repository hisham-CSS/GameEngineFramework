// The Game view: the panel that runs the title's camera, modes and UI at a
// chosen aspect. The Scene view is DrawViewport in EditorApplication.cpp.
#include <glad/glad.h>

#include "EditorApplication.h"

#include "Engine.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace {

// What the Game view can be locked to. `ratio` <= 0 means "whatever the panel
// happens to be", which is the honest label for it: a dockable panel's shape is
// a property of your editor layout, not of the game.
struct GameAspectOption { const char* label; float ratio; };
const GameAspectOption kGameAspects[] = {
    { "Free",  0.0f },
    { "16:9",  16.0f / 9.0f },
    { "16:10", 16.0f / 10.0f },
    { "4:3",   4.0f / 3.0f },
    { "21:9",  21.0f / 9.0f },
};

// The largest box of `ratio` that fits inside `avail`, centred, in whole
// pixels. Rounded rather than left fractional: the surface becomes a texture
// sampled 1:1 by ImGui, and a half-pixel offset makes every glyph in the HUD
// soft for no reason.
ImVec2 FitAspect(const ImVec2& avail, float ratio, ImVec2& padOut) {
    if (ratio <= 0.0f) { padOut = ImVec2(0.0f, 0.0f); return avail; }
    float w = avail.x;
    float h = w / ratio;
    if (h > avail.y) { h = avail.y; w = h * ratio; }
    w = std::floor(w);
    h = std::floor(h);
    if (w < 1.0f) w = 1.0f;
    if (h < 1.0f) h = 1.0f;
    padOut = ImVec2(std::floor((avail.x - w) * 0.5f), std::floor((avail.y - h) * 0.5f));
    return ImVec2(w, h);
}

} // namespace

void EditorApplication::DrawGameViewport(MyCoreEngine::Scene& scene,
                                         MyCoreEngine::Shader* shader, float dt)
{
    using namespace MyCoreEngine;

    ImGui::SetNextWindowSize(ImVec2(640, 400), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2, 2));
    // NoNavInputs while the game surface owns the keyboard.
    //
    // This panel is the one place in the editor where two different UIs share a
    // window: our own toolbar widgets above, and the GAME's UI inside the image.
    // ImGui keyboard nav is enabled globally, so with the panel focused a Tab
    // was consumed TWICE — ImGui moved its own focus to the Blend field while
    // the same keystroke also moved focus inside the game's HUD. io.NavActive
    // documents this flag as exactly the off switch: "a window is focused and it
    // doesn't use the ImGuiWindowFlags_NoNavInputs flag".
    //
    // Uses LAST frame's ownership because window flags are decided at Begin,
    // before this frame's clicks are known — the same one-frame sampling the
    // focus flag below has always used.
    const ImGuiWindowFlags gameFlags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        (gameSurfaceFocused_ ? ImGuiWindowFlags_NoNavInputs : 0);
    const bool open = ImGui::Begin("Game", &panels_.game, gameFlags);
    ImGui::PopStyleVar();
    if (!open) {
        // hidden/collapsed: skip the whole second scene render
        gameViewFocused_ = false;
        gameSurfaceFocused_ = false;
        setGameplayInputEnabled(false);
        ImGui::End();
        return;
    }

    // Gameplay reads input only while THIS panel is focused, matching Unity.
    // Without it a key pressed while the Scene view is focused also drove the
    // game, so there was no way to fly around a running scene -- and every
    // Space both jumped the player and did whatever the editor wanted.
    // Focus is sampled here (inside the UI pass) and applies from the next
    // frame's gameplay block; a one-frame delay is imperceptible.
    gameViewFocused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    // Losing the panel hands the keyboard back to the editor. Clicking WITHIN
    // the panel is resolved further down, where the image rect is known.
    if (!gameViewFocused_) gameSurfaceFocused_ = false;
    // Gameplay keys off the SURFACE, not the panel: typing 0.5 into the Blend
    // field above must not also drive the player.
    setGameplayInputEnabled(playing_ && gameSurfaceFocused_);

    // toolbar: camera override picker + blend duration. The director keys
    // switches off CameraComponent priorities on its own; the picker is a
    // manual override for previewing any camera.
    {
        auto camLabel = [&](entt::entity e) -> std::string {
            const auto* n = scene.registry.try_get<Name>(e);
            std::string s = n ? n->value : ("Entity " + std::to_string((uint32_t)e));
            if (const auto* cc = scene.registry.try_get<CameraComponent>(e); cc && !cc->enabled)
                s += " (disabled)";
            return s;
        };
        entt::entity ov = gameDirector_.overrideCamera();
        const bool ovValid = ov != entt::null && scene.registry.valid(ov) &&
                             scene.registry.all_of<CameraComponent, Transform>(ov);
        if (ov != entt::null && !ovValid) {
            // the overridden camera vanished (deleted, component removed):
            // drop the override instead of leaving it armed while the combo
            // reads "Auto" — an undo could resurrect the entity under the
            // same handle later and silently hijack the Game view
            gameDirector_.setOverride(entt::null);
            ov = entt::null;
        }
        ImGui::SetNextItemWidth(180.f);
        if (ImGui::BeginCombo("##gamecamera",
                              ovValid ? camLabel(ov).c_str() : "Auto (director)")) {
            if (ImGui::Selectable("Auto (director)", !ovValid)) {
                gameDirector_.setOverride(entt::null);
            }
            for (auto [e, cc] : scene.registry.view<CameraComponent>().each()) {
                if (!scene.registry.all_of<Transform>(e)) continue;
                ImGui::PushID((int)(uint32_t)e);
                if (ImGui::Selectable(camLabel(e).c_str(), ov == e)) {
                    gameDirector_.setOverride(e);
                }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        float blend = gameDirector_.defaultBlendSeconds();
        ImGui::SetNextItemWidth(90.f);
        if (ImGui::DragFloat("Blend", &blend, 0.02f, 0.f, 10.f, "%.2fs",
                             ImGuiSliderFlags_AlwaysClamp)) {
            gameDirector_.setDefaultBlendSeconds(blend);
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Seconds to blend when the rendered camera changes\n(0 = hard cut)");
        }

        // Aspect lock. Sits with the camera picker because it answers the same
        // question: what is this panel actually showing me?
        //
        // OUTSIDE the playing_ gate, deliberately. What shape the surface is has
        // nothing to do with play mode, and authoring a HUD against it is
        // something you do while STOPPED — which is exactly when this control
        // was invisible the first time round.
        ImGui::SameLine();
        ImGui::TextUnformatted("|");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(72.f);
        if (ImGui::BeginCombo("##gameAspect", kGameAspects[gameAspect_].label)) {
            for (int i = 0; i < (int)IM_ARRAYSIZE(kGameAspects); ++i) {
                if (ImGui::Selectable(kGameAspects[i].label, i == gameAspect_)) {
                    gameAspect_ = i;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip(
                "Letterboxes the game surface to a fixed aspect ratio.\n"
                "A dockable panel's shape is a property of your layout, not of the\n"
                "game - a HUD authored against this panel at 2.3:1 reads quite\n"
                "differently in a shipped 16:9 window.\n\n"
                "This constrains the PREVIEW only. The player uses its real window.");
        }
        // The surface resolution, which is the number that actually decides how
        // a HUD lays out. Last frame's, since this frame's panel size is not
        // known until after the toolbar.
        ImGui::SameLine();
        if (nativeVulkanMode_) {
            ImGui::TextDisabled("%ux%u", gameRtInterop_.lastW, gameRtInterop_.lastH);
        } else {
            ImGui::TextDisabled("%dx%d", gameTarget_.width(), gameTarget_.height());
        }

        // Game View live Vulkan 1.3 Hardware Ray Tracing toggle (independent temporal history)
        ImGui::SameLine();
        ImGui::TextUnformatted("|");
        ImGui::SameLine();
        const bool gameVkAvail = MyCoreEngine::ShaderCompiler::IsAvailable() &&
            [&]() {
                const auto b = MyCoreEngine::RegisteredRHIBackends();
                return std::find(b.begin(), b.end(), "Vulkan") != b.end();
            }();
        ImGui::BeginDisabled(!gameVkAvail);
        if (ImGui::Checkbox("Vulkan RT##game", &gameVulkanRtViewport_)) {
            if (gameVulkanRtViewport_) {
                if (!rhiProbe_ || !rhiProbe_->IsInitialized() ||
                    std::string(rhiProbe_->Name()) != "Vulkan" || rhiProbe_->IsDeviceLost()) {
                    initRhiProbe_("Vulkan");
                    gameVulkanRtViewport_ = true;
                }
                if (!rhiProbe_ || !rhiProbe_->IsInitialized() ||
                    !rhiProbe_->Capabilities().supportsRayQuery ||
                    !gameVkRtRenderer_.Initialize(rhiProbe_.get(), "Exported/Shaders/rt_scene_v2.slang")) {
                    gameVulkanRtViewport_ = false;
                    engineV2Status_ = "Game View Vulkan RT init failed: " + gameVkRtRenderer_.LastError();
                    CSE_LOG_ERROR("Editor", engineV2Status_);
                }
            } else {
                if (!nativeVulkanMode_) glFinish();
                releaseRtInterop_(gameRtInterop_);
                gameRtInterop_.lastW = gameRtInterop_.lastH = 0;
            }
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip(gameVkAvail
                ? "Render Game View through Vulkan 1.3 Hardware Ray Tracing (Bindless 4K PBR + Skinned BLAS Refit).\n"
                  "Shares the Vulkan RHI device with independent temporal denoiser history."
                : "Requires Slang shader compiler and Vulkan 1.3 RayQuery-capable GPU.");
        }
        if (gameVulkanRtViewport_ && gameVkRtRenderer_.IsInitialized() &&
            (nativeVulkanMode_ || !modes_.activeOwnsScreen())) {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(0.45f, 0.95f, 0.55f, 1.f),
                               "%.2f ms%s",
                               gameVkRtRenderer_.LastGpuMs(),
                               nativeVulkanMode_ ? " [Native VK]"
                               : ((rtInteropSupported_ && gameRtInterop_.interopTex != 0) ? " [Zero-Copy]" : ""));
        }

        // Say WHERE input is going. Silence here is what made a working jump
        // look broken: the key was fine, the panel just did not have focus.
        if (playing_) {
            ImGui::SameLine();
            // gameSurfaceFocused_, not gameViewFocused_: the NARROWER flag is
            // the one the gameplay gate, the key forwarding and the highlight
            // border all read. The wider one is set by any left click inside
            // the panel -- including on the Blend field, the camera combo or
            // the aspect lock -- so the label read "Input: game" while input
            // was in fact going nowhere near it.
            if (gameSurfaceFocused_) {
                ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.f), "| Input: game");
            } else {
                ImGui::TextColored(ImVec4(1.f, 0.75f, 0.2f, 1.f), "| Click the image to give input to the game");
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("Gameplay reads input only while the game SURFACE holds the\n"
                                  "keyboard -- clicking the toolbar above focuses the panel but\n"
                                  "not the game. The Scene view stays navigable while playing.");
            }

            // WHICH MODE THIS EDITOR IS IN, and the way out of it.
            //
            // The same argument as the input label beside it: silence is what
            // makes working behaviour look broken. A mode owns the screen AND the
            // keyboard, so while one is up the fly camera stands down even with
            // the cursor over the Scene view (see the capture provider) -- and
            // "the camera stopped responding" with nothing on screen to explain
            // it is a bug report this panel has already produced once.
            //
            // The button is not a duplicate of the mode's own Escape. Escape is
            // the mode's, is consumed by the mode, and only arrives while the
            // surface has the keyboard; this is the EDITOR's way out, and it
            // works when the mode's own does not -- which is the state an author
            // debugging a mode is most likely to be in.
            if (IGameMode* activeMode = modes_.active()) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.85f, 0.55f, 0.95f, 1.f), "| Mode: %s",
                                   activeMode->DisplayName());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip(
                        "A game mode is running in this panel. It owns the surface and\n"
                        "the keyboard for as long as it is running, so the Scene view's\n"
                        "fly camera stands down -- press Stop to take them back.\n\n"
                        "Not while the image has focus, but always: Escape and gamepad\n"
                        "BACK mean 'leave the mode' here, and if the editor could act on\n"
                        "them it would quit with your unsaved work.\n\n"
                        "The scene keeps simulating underneath (the mode paints over it),\n"
                        "and every entity change still reverts on Stop.");
                }
                ImGui::SameLine();
                // Leaves NOW, mid-toolbar, which is safely before this frame's
                // RenderFrame further down: the UI pass then takes the ordinary
                // document path rather than drawing a half-exited mode.
                if (ImGui::SmallButton("Leave Mode")) modes_.Leave();
            }
        }
    }

    // A camera-less scene is not a reason to hide a MODE. A fight is not a scene
    // -- FightSession owns a POD GameState and no entities -- so a mode draws
    // over whatever the 3D pass produced and needs nothing from the director. The
    // early return below was written when the only thing this panel could show
    // was the scene; leaving it unqualified meant a mode entered from a menu in a
    // scene whose camera was later deleted (or a title front end that never had
    // one) simply vanished, still ticking, with the panel explaining how to add a
    // Camera component to a fight.
    //
    // gameCamera_ keeps whatever the director last wrote, or its default -- it is
    // a member and is always a valid camera, and nothing on screen comes from it
    // while a mode owns the surface anyway.
    if (!gameDirector_.Update(scene.registry, dt, gameCamera_) &&
        !modes_.activeOwnsScreen()) {
        ImGui::TextDisabled("No camera in the scene.");
        ImGui::TextDisabled("Select an entity and use Inspector > Add Component > Camera.");
        ImGui::End();
        return;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    // The SURFACE, not the panel. Everything downstream — the render target, the
    // pointer mapping, the focus border — is keyed to this rect, so a locked
    // aspect cannot leave the game's UI hit-testing against a box it was never
    // drawn in.
    ImVec2 pad(0.f, 0.f);
    const ImVec2 surface = FitAspect(avail, kGameAspects[gameAspect_].ratio, pad);
    // The panel's own top-left, captured ONCE. The image is drawn at
    // panelMin + pad further down, and the pointer below is mapped against the
    // same origin — reading the cursor twice would let the two disagree the
    // moment anything in between moved it.
    const ImVec2 panelMin = ImGui::GetCursorScreenPos();
    if (!nativeVulkanMode_ && surface.x >= 8.f && surface.y >= 8.f) {
        gameTarget_.Resize((int)surface.x, (int)surface.y);
    }

    // Pointer for the in-game UI, in UI-LOCAL pixels.
    //
    // This mapping is the whole reason UIPointerState is host-supplied: the
    // Game view is an image inside a dockable panel that can be moved, resized
    // or dragged to another monitor, so raw window coordinates would only line
    // up by accident. Captured HERE, before RenderFrame — the cursor position
    // is where the image is about to be drawn, and the HUD is painted during
    // that render, so reading it afterwards would be a frame late.
    //
    // `inside` is gated on the panel being hovered so the UI does not react to
    // a pointer that is over some other panel entirely. ImGui::IsWindowHovered
    // is used rather than IsItemHovered because the image item does not exist
    // yet at this point in the frame.
    {
        // Offset by the letterbox pad, and bounded by the SURFACE: a click in a
        // bar is outside the game, exactly as it is outside a fullscreen game's
        // letterbox.
        const ImVec2 origin(panelMin.x + pad.x, panelMin.y + pad.y);
        const ImVec2 m = ImGui::GetMousePos();
        MyCoreEngine::ui::UIPointerState p;
        p.position = { m.x - origin.x, m.y - origin.y };
        p.inside = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
                   p.position.x >= 0.f && p.position.y >= 0.f &&
                   p.position.x < surface.x && p.position.y < surface.y;
        // Only route clicks to the game UI when ImGui is not using the mouse
        // for its own dragging, so resizing the panel never presses a button.
        p.buttonDown = p.inside && ImGui::IsMouseDown(ImGuiMouseButton_Left);

        // Click-to-own-the-keyboard, resolved here because this is where the
        // image rect is known. Pressing the game surface hands the keyboard to
        // the game; pressing anything else in the panel — the camera picker, the
        // Blend field — hands it back to the editor. It is the same bargain as
        // clicking into a text field, and it is what makes Tab unambiguous.
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
            ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) {
            gameSurfaceFocused_ = p.inside;
        }

        // ImGui is the right source here for the same reason it is for the
        // keyboard below: the Game view is an ImGui window, so GLFW's own wheel
        // callback belongs to the Scene camera. Gated on exactly the expression
        // that computed p.inside, so hover, clicks and the wheel can never
        // disagree — and so this cannot fight the Scene view's zoom, since two
        // panels cannot both be hovered.
        //
        // io.MouseWheelH is documented ">0 scrolls Left", i.e. the CONTENT moves
        // right — already the engine's convention, so no sign flip.
        // io.MouseWheelRequestAxisSwap is deliberately ignored: GLFW performs no
        // such swap, and honouring it would make Shift+wheel behave differently
        // here and in the shipped player, which is what this panel exists to
        // rule out.
        if (p.inside) {
            const ImGuiIO& wio = ImGui::GetIO();
            p.wheel = { wio.MouseWheelH, wio.MouseWheel };
            p.shift = wio.KeyShift;
        }

        // Keyboard, but ONLY while the Game panel is focused. Otherwise typing
        // a name in the Inspector would also be typed into the game's UI, and
        // Tab would move focus in two places at once.
        //
        // ImGui is the right source here rather than GLFW: it has already
        // decoded text into codepoints (layouts, dead keys, IMEs) and it
        // resolves who owns the keyboard this frame, which is the whole
        // question. The player, which has no ImGui, reads GLFW directly.
        MyCoreEngine::ui::UIKeyboardState kb;
        // gameSurfaceFocused_, not gameViewFocused_: the panel also contains the
        // editor's own widgets, and while one of those has the keyboard the game
        // must not be reading it too. WantTextInput stays as a second guard for
        // the frame an ImGui field activates.
        if (gameSurfaceFocused_ && !ui_.WantTextInput()) {
            struct KeyMap { ImGuiKey imgui; MyCoreEngine::ui::UIKey ui; };
            static const KeyMap kKeys[] = {
                { ImGuiKey_Tab,        MyCoreEngine::ui::UIKey::Tab },
                { ImGuiKey_Enter,      MyCoreEngine::ui::UIKey::Enter },
                { ImGuiKey_KeypadEnter,MyCoreEngine::ui::UIKey::Enter },
                { ImGuiKey_Escape,     MyCoreEngine::ui::UIKey::Escape },
                { ImGuiKey_Backspace,  MyCoreEngine::ui::UIKey::Backspace },
                { ImGuiKey_Delete,     MyCoreEngine::ui::UIKey::Delete },
                { ImGuiKey_LeftArrow,  MyCoreEngine::ui::UIKey::Left },
                { ImGuiKey_RightArrow, MyCoreEngine::ui::UIKey::Right },
                { ImGuiKey_UpArrow,    MyCoreEngine::ui::UIKey::Up },
                { ImGuiKey_DownArrow,  MyCoreEngine::ui::UIKey::Down },
                { ImGuiKey_Home,       MyCoreEngine::ui::UIKey::Home },
                { ImGuiKey_End,        MyCoreEngine::ui::UIKey::End },
                { ImGuiKey_PageUp,     MyCoreEngine::ui::UIKey::PageUp },
                { ImGuiKey_PageDown,   MyCoreEngine::ui::UIKey::PageDown },
                { ImGuiKey_A,          MyCoreEngine::ui::UIKey::A },
                { ImGuiKey_C,          MyCoreEngine::ui::UIKey::C },
                { ImGuiKey_V,          MyCoreEngine::ui::UIKey::V },
                { ImGuiKey_X,          MyCoreEngine::ui::UIKey::X },
                { ImGuiKey_Z,          MyCoreEngine::ui::UIKey::Z },
                { ImGuiKey_Y,          MyCoreEngine::ui::UIKey::Y },
            };
            const ImGuiIO& io = ImGui::GetIO();
            for (const KeyMap& k : kKeys) {
                // `repeat` on, so held Backspace and arrows behave the way a
                // text field needs them to.
                if (!ImGui::IsKeyPressed(k.imgui, /*repeat=*/true)) continue;
                MyCoreEngine::ui::UIKeyEvent e;
                e.key = k.ui;
                e.shift = io.KeyShift;
                e.ctrl = io.KeyCtrl;
                e.alt = io.KeyAlt;
                kb.keys.push_back(e);
            }
            for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
                MyCoreEngine::Font::AppendUTF8(kb.text,
                                               std::uint32_t(io.InputQueueCharacters[i]));
            }
        }
        // When Native Vulkan Game View renders at rtResScale_ != 1.0, scale the
        // UI pointer from logical surface pixels into Vulkan texture pixels so
        // hover/click hit-testing matches the rendered HUD exactly.
        if (nativeVulkanMode_ && gameVulkanRtViewport_ &&
            gameRtInterop_.lastW > 0 && gameRtInterop_.lastH > 0 &&
            surface.x > 1.f && surface.y > 1.f) {
            p.position.x *= static_cast<float>(gameRtInterop_.lastW) / surface.x;
            p.position.y *= static_cast<float>(gameRtInterop_.lastH) / surface.y;
        }
        uiWorld_.SetPointer(p);
        uiWorld_.SetKeyboard(kb);
    }

    // Keep the look coherent with the Scene view: scene-level state (lights,
    // materials, toggles) is shared via the Scene itself; these few live on
    // the renderer and must be mirrored. Force direct-dir mode first —
    // otherwise the game renderer's own yaw/pitch default overwrites the
    // mirrored direction and sun edits never reach the Game view.
    gameRenderer_.setUseSunYawPitch(false);
    gameRenderer_.setSunDir(renderer().sunDir());
    renderer().setExposure(scene.PostFX().exposure);
    gameRenderer_.setExposure(scene.PostFX().exposure);
    // Every shadow/CSM setting, not just the enable flag. Only setCSMEnabled was
    // mirrored, so the Game view kept its own construction defaults (4 cascades
    // @2048) while the quality tier and every Sun & Shadows slider moved the
    // Scene view's renderer alone — the panel meant to preview the shipped build
    // showed better, longer-range shadows than the build itself.
    gameRenderer_.CopyShadowSettingsFrom(renderer());

    const ImVec2 imageSize(surface.x > 1.f ? surface.x : 1.f,
                           surface.y > 1.f ? surface.y : 1.f);

    uint64_t gameVulkanTex = 0;
    if (gameVulkanRtViewport_ && gameVkRtRenderer_.IsInitialized() &&
        (nativeVulkanMode_ || !modes_.activeOwnsScreen()) &&
        rhiProbe_ && !rhiProbe_->IsDeviceLost() &&
        imageSize.x >= 16.f && imageSize.y >= 16.f) {
        RTCameraParams rtCam;
        rtCam.position              = gameCamera_.Position;
        rtCam.forward               = gameCamera_.Front;
        rtCam.right                 = gameCamera_.Right;
        rtCam.up                    = gameCamera_.Up;
        rtCam.fovDeg                = gameCamera_.Zoom;
        rtCam.orthographic          = (gameCamera_.Projection == CameraProjection::Orthographic);
        rtCam.orthoHalfHeight       = gameCamera_.OrthoHalfHeight;
        rtCam.enableReflections     = enableRayTracing_;
        rtCam.enableRtao            = rtEnableRtao_;
        rtCam.enableSoftShadows     = rtEnableSoftShadows_;
        rtCam.enableTemporalDenoise = rtEnableTemporal_;
        rtCam.enableSpatialDenoise  = rtEnableSpatial_;
        rtCam.exposure              = 1.0f; // driven by unified scene.PostFX().exposure

        bool deviceLost = false;
        gameVulkanTex = renderVulkanRtViewport_(
            scene, gameVkRtRenderer_, gameRtInterop_, rtCam, imageSize.x, imageSize.y, deviceLost);
        if (deviceLost) {
            handleVulkanDeviceLost_();
            gameVulkanTex = 0;
        } else if (nativeVulkanMode_ && gameVulkanTex != 0 &&
                   gameVkUiRenderer_.IsReady() && gameUiDraw_ &&
                   gameVkRtRenderer_.OutputTexture().IsValid() &&
                   gameRtInterop_.lastW > 0 && gameRtInterop_.lastH > 0) {
            // Composite in-game UI documents and active game modes directly
            // onto the Vulkan Game View texture (EV2.1).
            gameVkUiRenderer_.SetRHITarget(gameVkRtRenderer_.OutputTexture(),
                                           /*clearOnFirstFlush=*/false);
            gameVkUiRenderer_.BeginScreen(static_cast<int>(gameRtInterop_.lastW),
                                          static_cast<int>(gameRtInterop_.lastH));
            gameUiDraw_(gameVkUiRenderer_,
                        static_cast<int>(gameRtInterop_.lastW),
                        static_cast<int>(gameRtInterop_.lastH),
                        dt);
            gameVkUiRenderer_.End();
        }
    }

    if (!nativeVulkanMode_ && shader && gameVulkanTex == 0 && gameTarget_.fbo() && gameTarget_.width() > 0) {
        gameRenderer_.RenderFrame(scene, *shader, gameCamera_,
                                  gameTarget_.width(), gameTarget_.height(), dt,
                                  gameTarget_.fbo());
        // mid-UI-frame offscreen render: restore the backbuffer binding —
        // ImGui's backend renders into whatever framebuffer is bound
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }

    const uint64_t finalGameTex = gameVulkanTex
        ? gameVulkanTex
        : (!nativeVulkanMode_ ? static_cast<uint64_t>(gameTarget_.colorTexture()) : 0ull);
    if (finalGameTex) {
        // The bars are painted rather than left as panel background, so the
        // locked surface reads as a screen with a shape instead of as a game
        // that failed to fill its window.
        if (pad.x > 0.f || pad.y > 0.f) {
            ImGui::GetWindowDrawList()->AddRectFilled(
                panelMin, ImVec2(panelMin.x + avail.x, panelMin.y + avail.y),
                IM_COL32(10, 10, 12, 255));
        }
        const ImVec2 imgMin(panelMin.x + pad.x, panelMin.y + pad.y);
        ImGui::SetCursorScreenPos(imgMin);
        // Vulkan RT textures are top-down (0..1); GL textures are bottom-up (1..0).
        const ImVec2 uv0 = gameVulkanTex ? ImVec2(0, 0) : ImVec2(0, 1);
        const ImVec2 uv1 = gameVulkanTex ? ImVec2(1, 1) : ImVec2(1, 0);
        ImGui::Image((ImTextureID)(uintptr_t)finalGameTex, imageSize, uv0, uv1);
        // Who owns the keyboard has to be VISIBLE, or "why does Tab not reach my
        // HUD" is unanswerable. Same idea as the caret in a focused text field:
        // the border says the game is reading your keystrokes, and clicking the
        // toolbar above takes them back.
        if (gameSurfaceFocused_) {
            ImGui::GetWindowDrawList()->AddRect(
                imgMin, ImVec2(imgMin.x + imageSize.x, imgMin.y + imageSize.y),
                ImGui::GetColorU32(ImGuiCol_NavHighlight), 0.0f, 0, 2.0f);
        }
    }
    ImGui::End();
}
