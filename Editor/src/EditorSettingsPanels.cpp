// The bodies of the Settings panel's rendering sections, and the Information
// panel. Which tab draws which body is decided in EditorApplication::Run.
#include <glad/glad.h>

#include "EditorApplication.h"

#include "Engine.h"

#include "imgui.h"

#include <cstdio>
#include <string>

// Body only -- the caller (the Rendering tab's "Lighting" header) provides the
// section. The scene's directional light and the shadow-casting sun both live
// under Lighting now, since editing one usually means editing the other.
void EditorApplication::DrawLightControls(MyCoreEngine::Scene& scene)
{
    auto& Ld = scene.LightDir();
    auto& Lc = scene.LightColor();
    auto& Li = scene.LightIntensity();
    ImGui::DragFloat3("Dir", &Ld.x, 0.01f);
    ImGui::ColorEdit3("Color", &Lc.x);
    ImGui::SliderFloat("Intensity", &Li, 0.0f, 10.0f);
}

void EditorApplication::DrawIBLHDRControls(MyCoreEngine::Scene& scene)
{
    if (!ImGui::CollapsingHeader("Environment", ImGuiTreeNodeFlags_None)) return;

    bool ibl = scene.GetIBLEnabled();
    if (ImGui::Checkbox("Enable IBL", &ibl)) scene.SetIBLEnabled(ibl);

    float iblInt = scene.GetIBLIntensity();
    if (ImGui::SliderFloat("IBL Intensity", &iblInt, 0.0f, 4.0f)) scene.SetIBLIntensity(iblInt);

    float exposure = scene.PostFX().exposure;
    if (ImGui::SliderFloat("Exposure", &exposure, 0.2f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
        scene.PostFX().exposure = exposure;
        renderer().setExposure(exposure);
    }

    // (Anti-aliasing moved to Post & Toggles.)

    ImGui::Separator();
    ImGui::TextUnformatted("Sky / IBL source");

    // Edited in place; the renderer re-bakes when the value actually changes,
    // so dragging a colour is fine but every committed change costs a bake.
    MyCoreEngine::EnvironmentSettings& env = scene.Environment();

    const char* kSources[] = { "Procedural sky", "HDRi file" };
    int src = static_cast<int>(env.source);
    if (ImGui::Combo("Source", &src, kSources, IM_ARRAYSIZE(kSources))) {
        env.source = static_cast<MyCoreEngine::EnvironmentSettings::Source>(src);
    }

    if (env.source == MyCoreEngine::EnvironmentSettings::Source::HDRi) {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "%s", env.hdriPath.c_str());
        if (ImGui::InputText("HDRi", buf, sizeof(buf))) env.hdriPath = buf;
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Equirectangular .hdr, relative to the working directory\n"
                              "e.g. Exported/Env/studio.hdr");
        }
        // A bad path falls back to the procedural sky rather than going black,
        // so say so here or the scene silently looks 'wrong but lit'.
        if (!renderer().EnvironmentError().empty()) {
            ImGui::TextColored(ImVec4(1.f, 0.55f, 0.25f, 1.f), "%s",
                               renderer().EnvironmentError().c_str());
            ImGui::TextDisabled("Using the procedural sky instead.");
        }
    } else {
        ImGui::ColorEdit3("Zenith", &env.zenith.x);
        ImGui::ColorEdit3("Horizon", &env.horizon.x);
        ImGui::ColorEdit3("Ground", &env.ground.x);
        ImGui::SliderFloat("Sun brightness", &env.sunIntensity, 0.f, 20.f);
        ImGui::TextDisabled("Sun position follows the Lighting section.");
    }

    ImGui::Checkbox("Draw skybox", &env.drawSkybox);
    if (env.drawSkybox) {
        ImGui::SliderFloat("Sky brightness", &env.skyIntensity, 0.f, 4.f);
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("Dims the DRAWN sky only.\n"
                              "Use IBL Intensity to change how much it lights the scene.");
        }
    }
}


// Body only -- drawn under the Rendering tab's "Lighting" header.
void EditorApplication::DrawSunShadowControls(MyCoreEngine::Scene& scene)
{
    // --- Directional light (Unity-style) ---
    ImGui::SeparatorText("Directional Light");

    bool useYawPitch = renderer().getUseSunYawPitch();
    if (ImGui::Checkbox("Rotate Sun (Yaw/Pitch)", &useYawPitch)) renderer().setUseSunYawPitch(useYawPitch);

    if (useYawPitch) {
        float yaw, pitch; renderer().getSunYawPitchDegrees(yaw, pitch);
        if (ImGui::SliderFloat("Yaw", &yaw, -180.f, 180.f) ||
            ImGui::SliderFloat("Pitch", &pitch, -89.f, 89.f)) {
            renderer().setSunYawPitchDegrees(yaw, pitch);
        }
    }
    else {
        glm::vec3 dir = renderer().sunDir();
        if (ImGui::DragFloat3("Sun dir", &dir.x, 0.01f, -1.0f, 1.0f)) {
            if (glm::length(dir) > 1e-6f) dir = glm::normalize(dir);
            renderer().setSunDir(dir);
        }
    }

    // Link the scene's shading light to the sun. This was a FRAME-LOCAL bool
    // initialised to true, which made it permanently dead: ImGui::Checkbox
    // reports the frame the value CHANGES, and by then the local had already
    // been flipped to false, so `if (useSunForShading)` never ran. It rendered
    // as checked while doing nothing, so shadows could swing round while the
    // diffuse shading stayed put. It is now real persisted state, and it
    // defaults OFF because that is what it has actually been doing.
    if (ImGui::Checkbox("Use Sun Dir for Shading Light", &syncShadingLightToSun_)) {
        if (syncShadingLightToSun_) scene.LightDir() = renderer().sunDir();
    }
    // Keep following while enabled, so dragging the sun carries the shading
    // direction with it rather than only syncing on the click.
    if (syncShadingLightToSun_) {
        scene.LightDir() = renderer().sunDir();
        ImGui::TextDisabled("Direct Light > Dir is driven by the sun.");
    }
    // --- CSM Controls ---
    ImGui::SeparatorText("Cascaded Shadows");

    bool on = renderer().getCSMEnabled();
    if (ImGui::Checkbox("CSM Enabled", &on)) renderer().setCSMEnabled(on);

    int casc = renderer().getCSMNumCascades();
    if (ImGui::SliderInt("Cascades", &casc, 1, 4)) {
        renderer().setCSMNumCascades(casc);
        demoteQualityToCustom_(scene);
    }

    int res = renderer().getCSMBaseResolution();
    if (ImGui::SliderInt("Base Resolution", &res, 512, 4096)) {
        renderer().setCSMBaseResolution(res);
        demoteQualityToCustom_(scene);
    }

    float lambda = renderer().getCSMLambda();
    if (ImGui::SliderFloat("Split Lambda", &lambda, 0.f, 1.f)) renderer().setCSMLambda(lambda);

    float maxDist = renderer().getCSMMaxShadowDistance();
    if (ImGui::SliderFloat("Max Shadow Distance", &maxDist, 10.f, 2000.f)) renderer().setCSMMaxShadowDistance(maxDist);

    float pad = renderer().getCSMCascadePadding();
    if (ImGui::SliderFloat("Cascade Padding (m)", &pad, 0.f, 50.f)) renderer().setCSMCascadePadding(pad);

    float margin = renderer().getCSMDepthMargin();
    if (ImGui::SliderFloat("Depth Margin (m)", &margin, 0.f, 50.f)) renderer().setCSMDepthMargin(margin);

    float posEps, angEps; renderer().getCSMEpsilons(posEps, angEps);
    if (ImGui::SliderFloat("Stability Pos Epsilon (m)", &posEps, 0.f, 0.5f) ||
        ImGui::SliderFloat("Stability Ang Epsilon (deg)", &angEps, 0.f, 5.f)) {
        renderer().setCSMEpsilons(posEps, angEps);
    }

    int budget = renderer().getCSMCascadeBudget();
    if (ImGui::SliderInt("Update Budget (cascades/frame)", &budget, 0, casc)) renderer().setCSMCascadeBudget(budget);
    ImGui::SameLine(); ImGui::TextDisabled("(0 = all)");

    ImGui::SeparatorText("Dynamic Caster Cost");
    int dynCap = renderer().getCSMDynamicIntervalCap();
    if (ImGui::SliderInt("Far Re-render Interval (frames)", &dynCap, 1, 4)) renderer().setCSMDynamicIntervalCap(dynCap);
    ImGui::SameLine(); ImGui::TextDisabled("(1 = every frame)");

    // Bias / culling
    ImGui::SeparatorText("Shadow Acne Controls");
    float slope = renderer().getCSMSlopeDepthBias();
    float cbias = renderer().getCSMConstantDepthBias();
    bool cullFront = renderer().getCSMCullFrontFaces();

    if (ImGui::SliderFloat("Slope Depth Bias", &slope, 0.f, 8.f)) renderer().setCSMSlopeDepthBias(slope);
    if (ImGui::SliderFloat("Constant Depth Bias", &cbias, 0.f, 16.f)) renderer().setCSMConstantDepthBias(cbias);
    if (ImGui::Checkbox("Cull Front Faces", &cullFront)) renderer().setCSMCullFrontFaces(cullFront);

    ImGui::SeparatorText("Shadow Filtering (PCF)");
    float rbc = renderer().getShadowBiasConst();
    if (ImGui::SliderFloat("Receiver Bias Const (texels)", &rbc, 0.f, 8.f)) renderer().setShadowBiasConst(rbc);
    float rbs = renderer().getShadowBiasSlope();
    if (ImGui::SliderFloat("Receiver Bias Slope (texels)", &rbs, 0.f, 8.f)) renderer().setShadowBiasSlope(rbs);
    static const char* kKernelLabels[4] = {
        "PCF Radius (cascade 0)", "PCF Radius (cascade 1)",
        "PCF Radius (cascade 2)", "PCF Radius (cascade 3)"
    };
    for (int i = 0; i < casc && i < 4; ++i) {
        int r = renderer().getCascadeKernel(i);
        if (ImGui::SliderInt(kKernelLabels[i], &r, 0, 4)) renderer().setCascadeKernel(i, r);
    }

    if (ImGui::Button("Force Rebuild CSM")) forceAllCSMUpdate_();
    // Debug
    if (ImGui::CollapsingHeader("CSM Debug", ImGuiTreeNodeFlags_None)) {
        static const char* kModes[] = {
            "Off", "Cascade index", "Shadow factor", "Light depth", "Sampled depth", "Projected UV"
        };
        int dbg = renderer().csmDebugMode();
        if (ImGui::Combo("Mode", &dbg, kModes, IM_ARRAYSIZE(kModes))) renderer().setCSMDebugMode(dbg);

        ImGui::SameLine();
        ImGui::TextDisabled("(?)");

        if (ImGui::IsItemHovered()) ImGui::SetTooltip(
            "Off: normal shading\n"
            "Cascade index: color per cascade\n"
            "Shadow factor: PCF result (white=lit)\n"
            "Light depth: light-space depth 0..1\n"
            "Sampled depth / Projected UV: debug sampling");
    }
}

void EditorApplication::DrawRenderingToggles(MyCoreEngine::Scene& scene)
{
    if (!ImGui::CollapsingHeader("Post & Toggles", ImGuiTreeNodeFlags_None)) return;

    bool aa = scene.GetAAEnabled();
    if (ImGui::Checkbox("Anti-aliasing (FXAA)", &aa)) { scene.SetAAEnabled(aa); demoteQualityToCustom_(scene); }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Post-process edge antialiasing, applied after tonemapping.\n"
                          "Costs ~0.2ms and one full-resolution LDR target.\n"
                          "Smooths staircased edges; perfectly axis-aligned ones\n"
                          "have no sub-pixel coverage to recover and are left as-is.");
    }

    // Post-process stack (tonemap -> effects -> FXAA). Effects chain through a
    // ping-pong pair allocated only while at least one is enabled.
    if (ImGui::TreeNodeEx("Post-process", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto& pfx = scene.PostFX();

        static constexpr const char* kToneMappers[] = {
            "ACES Filmic",
            "AgX (Highlight Preserving)",
            "Neutral"
        };
        int tmIdx = static_cast<int>(pfx.toneMapper);
        if (ImGui::Combo("Tone Mapper", &tmIdx, kToneMappers, 3)) {
            pfx.toneMapper = static_cast<MyCoreEngine::Scene::PostFXSettings::ToneMapper>(tmIdx);
        }

        // Volumetric height-fog + sun/light forward scattering
        ImGui::Checkbox("Volumetric Fog", &pfx.fog.enabled);
        if (pfx.fog.enabled) {
            ImGui::SliderFloat("Density##fog",       &pfx.fog.density,       0.0f, 0.05f, "%.4f");
            ImGui::SliderFloat("Height Falloff##fog",&pfx.fog.heightFalloff, 0.0f, 0.5f,  "%.3f");
            ImGui::SliderFloat("Max Opacity##fog",   &pfx.fog.maxOpacity,    0.0f, 1.0f,  "%.2f");
            ImGui::SliderFloat("Scattering##fog",    &pfx.fog.scattering,    0.0f, 1.5f,  "%.2f");
            ImGui::ColorEdit3("Fog Colour##fog",     &pfx.fog.color.x);
        }

        // Bloom (HDR glow, composited before tonemap). The signature AAA
        // effect and the one real fill cost here, so it's tier-gated.
        if (ImGui::Checkbox("Bloom", &pfx.bloom.enabled)) demoteQualityToCustom_(scene);
        if (pfx.bloom.enabled) {
            ImGui::SliderFloat("Threshold##bloom", &pfx.bloom.threshold, 0.f, 4.f);
            ImGui::SliderFloat("Intensity##bloom", &pfx.bloom.intensity, 0.f, 2.f);
        }

        // Ink outline (depth-edge) -- pairs with cel shading.
        ImGui::Checkbox("Ink outline", &pfx.outline.enabled);
        if (pfx.outline.enabled) {
            ImGui::SliderFloat("Thickness##out", &pfx.outline.thickness, 0.5f, 4.f, "%.1f px");
            ImGui::SliderFloat("Sensitivity##out", &pfx.outline.threshold, 0.02f, 0.6f);
            ImGui::SliderFloat("Strength##out", &pfx.outline.strength, 0.f, 1.f);
            ImGui::ColorEdit3("Ink colour##out", &pfx.outline.color.x);
        }

        // Procedural colour grade (LUT-style look-dev without an asset).
        ImGui::Checkbox("Colour grade", &pfx.colorGrade.enabled);
        if (pfx.colorGrade.enabled) {
            ImGui::SliderFloat("Contrast##cg",    &pfx.colorGrade.contrast,    0.5f, 2.f);
            ImGui::SliderFloat("Saturation##cg",  &pfx.colorGrade.saturation,  0.f, 2.f);
            ImGui::SliderFloat("Temperature##cg", &pfx.colorGrade.temperature, -1.f, 1.f);
            ImGui::SliderFloat("Tint##cg",        &pfx.colorGrade.tint,        -1.f, 1.f);
            ImGui::SliderFloat("Lift##cg",        &pfx.colorGrade.lift,        -0.5f, 0.5f);
            ImGui::SliderFloat("Gain##cg",        &pfx.colorGrade.gain,        0.5f, 2.f);
        }

        // Vignette (radial framing).
        auto& v = pfx.vignette;
        ImGui::Checkbox("Vignette", &v.enabled);
        if (v.enabled) {
            ImGui::SliderFloat("Intensity##vig",  &v.intensity,  0.f, 1.f);
            ImGui::SliderFloat("Roundness##vig",  &v.roundness,  0.f, 1.f);
            ImGui::SliderFloat("Smoothness##vig", &v.smoothness, 0.f, 1.f);
        }
        ImGui::TreePop();
    }

    bool vsync = vsyncEnabled();
    if (ImGui::Checkbox("VSync", &vsync)) setVSync(vsync);
    ImGui::SameLine(); ImGui::TextDisabled("(off = uncapped, for benchmarking)");

    bool inst = scene.GetInstancingEnabled();
    if (ImGui::Checkbox("Enable instancing", &inst)) scene.SetInstancingEnabled(inst);

    bool prepass = scene.GetDepthPrepassEnabled();
    if (ImGui::Checkbox("Depth prepass", &prepass)) { scene.SetDepthPrepassEnabled(prepass); demoteQualityToCustom_(scene); }
    ImGui::SameLine(); ImGui::TextDisabled("(shade each pixel once)");

    bool lod = scene.GetLODEnabled();
    if (ImGui::Checkbox("Enable mesh LOD", &lod)) { scene.SetLODEnabled(lod); demoteQualityToCustom_(scene); }
    float lodScale = scene.GetLODDistanceScale();
    if (ImGui::SliderFloat("LOD distance scale", &lodScale, 0.25f, 4.f)) { scene.SetLODDistanceScale(lodScale); demoteQualityToCustom_(scene); }
    ImGui::SameLine(); ImGui::TextDisabled("(higher = detail farther)");

    // Projected-size cull: the lever that actually speeds up wide/bird's-eye
    // views (they're vertex/instance-bound; shadows/fill are effectively free).
    // Higher pixel floor = more culled + more distant popping.
    bool smallCull = scene.GetSmallCullEnabled();
    if (ImGui::Checkbox("Cull tiny objects", &smallCull)) { scene.SetSmallCullEnabled(smallCull); demoteQualityToCustom_(scene); }
    float smallPx = scene.GetSmallCullPixels();
    if (ImGui::SliderFloat("Min on-screen px", &smallPx, 0.f, 48.f, "%.1f px")) { scene.SetSmallCullPixels(smallPx); demoteQualityToCustom_(scene); }
    ImGui::SameLine(); ImGui::TextDisabled("(?)");
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip(
            "Drops objects whose bounding sphere projects smaller than N pixels\n"
            "tall. Speeds up vertex/instance-bound wide & bird's-eye views.\n"
            "Low values (2-4px) are sub-visible. Higher values cull more but can\n"
            "pop distant objects and, with a low sun, leave their (still-cast)\n"
            "shadows briefly visible.");
    }

    bool nm = scene.GetNormalMapEnabled();
    if (ImGui::Checkbox("Enable normal mapping", &nm)) scene.SetNormalMapEnabled(nm);

    bool pbr = scene.GetPBREnabled();
    if (ImGui::Checkbox("Enable PBR (Cook-Torrance)", &pbr)) scene.SetPBREnabled(pbr);

    // ---- physics ----
    ImGui::SeparatorText("Physics");
    {
        // Backend list is whatever this build registered, so the picker is
        // honest: a build without an SDK simply doesn't offer it.
        const auto backends = MyCoreEngine::PhysicsBackendRegistry::Available();
        const std::string current = physics_.BackendName();
        if (ImGui::BeginCombo("Backend", current.empty() ? "(none)" : current.c_str())) {
            for (const auto& n : backends) {
                if (ImGui::Selectable(n.c_str(), n == current) && n != current) {
                    // Switching rebuilds the world under the new engine.
                    // Refused mid-play: bodies would vanish and every
                    // simulated pose would snap back.
                    if (playing_) {
                        physicsStatus_ = "Stop play before switching backend.";
                    }
                    else if (physics_.SetBackend(n)) {
                        physicsStatus_ = "Backend: " + n;
                    }
                    else {
                        physicsStatus_ = "FAILED to initialize " + n;
                    }
                }
            }
            ImGui::EndCombo();
        }
        glm::vec3 g = physics_.Gravity();
        if (ImGui::DragFloat3("Gravity", &g.x, 0.05f)) physics_.SetGravity(g);
        ImGui::Text("Bodies: %zu", physics_.BodyCount());
        if (!physics_.SkippedEntities().empty()) {
            ImGui::TextColored(ImVec4(1.f, 0.6f, 0.2f, 1.f),
                               "%zu body(s) skipped - no collider",
                               physics_.SkippedEntities().size());
        }
        if (!physicsStatus_.empty()) ImGui::TextDisabled("%s", physicsStatus_.c_str());
        ImGui::TextDisabled(playing_ ? "Simulating." : "Bodies build on Play.");
    }
}

void EditorApplication::DrawInformationPanel(const MyCoreEngine::Scene& scene, float dt)
{
    const auto& rs = scene.GetRenderStats();
    ImGui::Begin("Information", &panels_.information, ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::CollapsingHeader("Rendering Stats", ImGuiTreeNodeFlags_None)) {
        ImGui::Text("dt: %.3f ms (%.1f FPS)", dt * 1000.f, dt > 0.f ? 1.f / dt : 0.f);
        // GPU string: a hybrid laptop silently on the Intel iGPU is ~4-5x
        // slower than the dGPU — the fastest way to spot that here.
        if (nativeVulkanMode_) {
            const std::string gpuName = rhiProbe_ ? rhiProbe_->Capabilities().deviceName : "Vulkan 1.3";
            ImGui::TextDisabled("GPU: %s (Native Vulkan 1.3)", gpuName.c_str());
        } else {
            static const char* sGpu = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
            ImGui::TextDisabled("GPU: %s", sGpu ? sGpu : "(unknown)");
        }
        // Frame breakdown: which THIRD of the frame is slow. GL is async, so
        // 3D submission is usually small and the GPU wait (plus any vsync
        // block) lands in swap. A big "ui" means the editor panels, not the
        // renderer, own the frame.
        ImGui::Text("  3D submit: %6.2f ms", frameSceneRenderMs());
        ImGui::Text("  editor UI: %6.2f ms", frameUiMs());
        ImGui::Text("  swap/wait: %6.2f ms  (vsync %s)",
                    frameSwapMs(), vsyncEnabled() ? "ON" : "off");
        ImGui::Text("Cascades: %d, res: %d", renderer().getCSMNumCascades(), renderer().getCSMBaseResolution());
        ImGui::Text("Draws:            %u", rs.draws);
        ImGui::Text("Instanced draws:  %u", rs.instancedDraws);
        ImGui::Text("Instances:        %u", rs.instances);
        ImGui::Separator();
        ImGui::Text("Texture binds:    %u", rs.textureBinds);
        ImGui::Text("VAO binds:        %u", rs.vaoBinds);
        ImGui::Separator();
        ImGui::Text("Built items:      %u", rs.itemsBuilt);
        ImGui::Text("Culled (frustum): %u", rs.culled);
        ImGui::Text("Culled (size):    %u", rs.culledSmall);
        ImGui::Text("Submitted:        %u", rs.submitted);
        ImGui::Text("Lights (act/cull):%u / %u", rs.lightsActive, rs.lightsCulled);
        ImGui::Text("LOD 0/1/2:        %u / %u / %u",
            rs.lodInstances[0], rs.lodInstances[1], rs.lodInstances[2]);
        unsigned totalCalls = rs.draws + rs.instancedDraws;
        ImGui::Text("GPU draw calls:   %u", totalCalls);
    }
    ImGui::End();
}
