#pragma once
#include "InspectorPanel.h"
#include "AssetBrowserPanel.h"
#include "../OsShell.h"
#include "../UndoHistory.h"
#include "imgui.h"
#include "imgui_stdlib.h"
#include "Engine.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

// Component-based Inspector: an entity shows ONLY the components attached
// to it — each in its own collapsible section with a native close (✕) to
// remove it — plus an Add Component popup for everything missing. This
// mirrors the ECS truth underneath: an absent component occupies zero
// memory (EnTT sparse sets), so what the panel shows is exactly what is
// stored. A default entity is Transform; everything else is opt-in.
// Transform is not removable (everything positional depends on it),
// matching the Unity convention.
//
// The NAME is the exception, and deliberately not in that list: it is
// identity, not a capability, so its field is always drawn. See the identity
// block in Draw for why that distinction earns its own rule.

static bool DragFloat3(const char* label, float v[3], float speed = 0.1f) {
    return ImGui::DragFloat3(label, v, speed);
}

bool InspectorPanel::Draw(entt::registry& reg, entt::entity selected,
                          UndoHistory& undo, MyCoreEngine::AssetManager* assets,
                          MyCoreEngine::ScriptWorld* scripts,
                          MyCoreEngine::AudioWorld* audio, bool* pOpen,
                          InspectorPrefabAction* outPrefabAction, bool playing) {
    bool shadowsDirty = false;
    if (outPrefabAction) *outPrefabAction = InspectorPrefabAction{};

    // Stop an orphaned preview voice the instant its Audio Source section will
    // no longer be drawn — selection moved, the entity was deleted (stale
    // handle), or the component was removed. Without this the Stop button
    // vanishes with a still-playing voice.
    //
    // This runs at the top of Draw, so it only fires while the Inspector is
    // drawing an ENTITY. If the panel stops being drawn entirely (closed, or
    // switched to the asset view) a playing preview is not stopped here. It is
    // one-shot, so it finishes on its own — but note the decoded buffer is only
    // freed when the backend reaps it, and in EDIT mode nothing pumps
    // AudioWorld::Update (it is gated on gameplay). Such a voice is therefore
    // released by the next audio_.Clear() (Play, Stop, scene load/new) rather
    // than promptly. Bounded and self-healing, but not instant.
    if (previewVoice_) {
        const bool ownerStillDraws =
            previewEntity_ == selected && reg.valid(previewEntity_) &&
            reg.any_of<MyCoreEngine::AudioSourceComponent>(previewEntity_);
        if (!ownerStillDraws && audio && audio->Backend()) {
            audio->Backend()->stop(previewVoice_);
            previewVoice_ = 0;
            previewEntity_ = entt::null;
        }
    }
    if (ImGui::Begin("Inspector", pOpen)) {
        if (selected == entt::null || !reg.valid(selected)) {
            ImGui::TextUnformatted("No entity selected.");
            ImGui::End();
            return false;
        }

        // Undo bookkeeping for drag/text widgets: capture the pre-edit state
        // when the item activates, push one coalesced entry when it
        // deactivates. Call right after the widget it tracks.
        auto trackItem = [&](const char* label) {
            if (ImGui::IsItemActivated()) undo.beginEdit(reg, selected, label);
            else if (ImGui::IsItemActive()) undo.touchEdit(label); // still alive
            if (ImGui::IsItemDeactivated()) {
                if (ImGui::IsItemDeactivatedAfterEdit()) undo.endEditIf(reg, label);
                else undo.cancelEditIf(label); // activated but nothing changed
            }
        };

        // For ABSOLUTE sliders (SliderFloat): clicking the track jumps the
        // value on the activation frame, BEFORE any begin-edit could run —
        // so the undo "before" must be the value read prior to the widget.
        // We briefly restore it around beginEdit's capture. (Drag widgets
        // are delta-based and don't need this.)
        auto trackSliderItem = [&](const char* label, float& liveValue, float preValue) {
            if (ImGui::IsItemActivated()) {
                const float jumped = liveValue;
                liveValue = preValue;
                undo.beginEdit(reg, selected, label);
                liveValue = jumped;
            }
            else if (ImGui::IsItemActive()) undo.touchEdit(label);
            if (ImGui::IsItemDeactivated()) {
                if (ImGui::IsItemDeactivatedAfterEdit()) undo.endEditIf(reg, label);
                else undo.cancelEditIf(label);
            }
        };

        // ---- entity identity (not a component section) --------------------
        // ALWAYS drawn, even with no Name component. A name is identity, not a
        // capability an entity opts into: gating this field on the component
        // made every entity a scene file did not name unrenameable, and the
        // loader only writes a Name when the json carries a "name" key — so the
        // sample scene's 399 unnamed backpacks had no rename field at all and
        // no hint that one existed.
        //
        // Storage stays sparse: absent component == empty name == "unnamed". An
        // entity carrying Name{""} would serialize a "name": "" nobody can see
        // and read as NAMED everywhere that tests for the component, so clearing
        // the field removes it rather than emptying it.
        {
            const Name* have = reg.try_get<Name>(selected);
            // Reseeded from the registry every frame. While the field is active
            // ImGui edits its own copy and only hands it back on a change, which
            // is what makes the component appearing and disappearing mid-edit
            // harmless. std::string, not a char[128]: an externally authored
            // scene can carry a name longer than any buffer we would pick, and
            // silently amputating it on the first keystroke is data loss.
            std::string text = have ? have->value : std::string();
            if (ImGui::InputTextWithHint("Name", "Unnamed", &text)) {
                if (text.empty()) reg.remove<Name>(selected);
                else reg.emplace_or_replace<Name>(selected, Name{ text });
            }
            // Undo captures on ACTIVATION, before any typing, so the "before"
            // snapshot of a nameless entity has hasName=false and Ctrl+Z takes
            // the component away again (UndoHistory apply's else-remove).
            trackItem("Rename");
        }
        ImGui::TextDisabled("Entity ID: %u", (uint32_t)selected);

        // ---- Prefab bar (Unity-style) -------------------------------------
        {
            const auto* pi = reg.try_get<MyCoreEngine::PrefabInstance>(selected);
            ImGui::BeginDisabled(playing);
            if (pi && !pi->prefabPath.empty()) {
                const std::string pName = std::filesystem::path(pi->prefabPath).filename().string();
                ImGui::TextColored(ImVec4(0.51f, 0.84f, 1.0f, 1.0f), "Prefab: %s", pName.c_str());
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s (%s)", pi->prefabPath.c_str(), pi->nodeId.c_str());
                if (ImGui::SmallButton("Apply")) {
                    if (outPrefabAction) {
                        outPrefabAction->kind = InspectorPrefabAction::Kind::Apply;
                        outPrefabAction->prefabPath = pi->prefabPath;
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Write this instance's changes back to %s", pName.c_str());
                ImGui::SameLine(0.f, 6.f);
                if (ImGui::SmallButton("Revert")) {
                    if (outPrefabAction) {
                        outPrefabAction->kind = InspectorPrefabAction::Kind::Revert;
                        outPrefabAction->prefabPath = pi->prefabPath;
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Restore this entity to %s defaults", pName.c_str());
                ImGui::SameLine(0.f, 6.f);
                if (ImGui::SmallButton("Save New Prefab")) {
                    if (outPrefabAction) outPrefabAction->kind = InspectorPrefabAction::Kind::SaveNew;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Save as a new .prefab asset (Ctrl+Shift+P)");
            } else {
                if (ImGui::SmallButton("Save as Prefab")) {
                    if (outPrefabAction) outPrefabAction->kind = InspectorPrefabAction::Kind::SaveNew;
                }
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    ImGui::SetTooltip("Save this entity and its children as a .prefab asset (Ctrl+Shift+P)\nTip: You can also drag it from Scene Hierarchy into Assets.");
                }
            }
            ImGui::EndDisabled();
        }
        ImGui::Spacing();

        // ---- Transform (not removable: everything positional needs it) ----
        if (auto* t = reg.try_get<Transform>(selected)) {
            if (ImGui::CollapsingHeader("Transform", ImGuiTreeNodeFlags_DefaultOpen)) {
                if (auto* par = reg.try_get<Parent>(selected); par && reg.valid(par->value)) {
                    // Same word the Hierarchy and the Name field's placeholder
                    // use, so one parent reads the same in all three places.
                    const char* pname = "Unnamed";
                    if (auto* pn = reg.try_get<Name>(par->value); pn && !pn->value.empty())
                        pname = pn->value.c_str();
                    ImGui::TextDisabled("Local to parent '%s'", pname);
                }
                float pos[3] = { t->position.x, t->position.y, t->position.z };
                float rot[3] = { t->rotation.x, t->rotation.y, t->rotation.z };
                float scl[3] = { t->scale.x,    t->scale.y,    t->scale.z };
                if (DragFloat3("Position", pos)) { t->position = { pos[0],pos[1],pos[2] }; t->dirty = true; }
                trackItem("Position");
                if (DragFloat3("Rotation", rot)) { t->rotation = { rot[0],rot[1],rot[2] }; t->dirty = true; }
                trackItem("Rotation");
                if (DragFloat3("Scale", scl)) { t->scale = { scl[0],scl[1],scl[2] }; t->dirty = true; }
                trackItem("Scale");
            }
        }

        // ---- Camera -------------------------------------------------------
        if (auto* cam = reg.try_get<CameraComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Camera", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                // Projection (M3.2g): perspective reads the FOV slider,
                // orthographic the half-height drag. The mode switch is an
                // undo record like Enabled; every lens edit refits the
                // cascades below.
                {
                    int mode = static_cast<int>(cam->projection);
                    const char* modes[] = { "Perspective", "Orthographic" };
                    if (ImGui::Combo("Projection", &mode, modes, 2) &&
                        mode != static_cast<int>(cam->projection)) {
                        const CameraProjection chosen = (mode == 1) ? CameraProjection::Orthographic
                                                                    : CameraProjection::Perspective;
                        undo.record(reg, selected, "Camera projection", [&] {
                            cam->projection = chosen;
                        });
                        shadowsDirty = true;
                    }
                }
                const float preFov = cam->fovDeg;
                const float preHalf = cam->orthoHalfHeight;
                if (cam->projection == CameraProjection::Orthographic) {
                    // fixed widget bounds + the invariant enforced in code, as
                    // for the clip planes below; zero divides in glm::ortho
                    ImGui::DragFloat("Half height", &cam->orthoHalfHeight, 0.1f,
                                     0.001f, 100000.f, "%.2f",
                                     ImGuiSliderFlags_AlwaysClamp);
                    cam->orthoHalfHeight = glm::clamp(cam->orthoHalfHeight, 0.001f, 100000.f);
                    trackItem("Camera half height");
                }
                else {
                    // AlwaysClamp: Ctrl+Click typing must not escape the range —
                    // fov outside (0,180) degenerates the projection
                    ImGui::SliderFloat("FOV (deg)", &cam->fovDeg, 20.f, 120.f, "%.0f",
                                       ImGuiSliderFlags_AlwaysClamp);
                    trackSliderItem("Camera FOV", cam->fovDeg, preFov);
                }

                // clip planes. Widget bounds are FIXED constants and the
                // near < far invariant is enforced in code right after each
                // widget (before trackItem snapshots the edit): dynamic
                // bounds can collapse to v_min == v_max, which our ImGui
                // (1.91.0) treats as UNBOUNDED — clamping silently off —
                // and absolute epsilons round away at large depths. Editing
                // near past far pushes far along (Unity-style).
                const float preNear = cam->nearClip;
                ImGui::DragFloat("Near Clip", &cam->nearClip, 0.01f,
                                 0.001f, 100000.f, "%.3f",
                                 ImGuiSliderFlags_AlwaysClamp);
                cam->nearClip = glm::clamp(cam->nearClip, 0.001f, 100000.f);
                cam->farClip = std::max(cam->farClip, MinFarClipFor(cam->nearClip));
                trackItem("Camera near clip");
                const float preFar = cam->farClip;
                ImGui::DragFloat("Far Clip", &cam->farClip, 1.f,
                                 0.002f, 200000.f, "%.1f",
                                 ImGuiSliderFlags_AlwaysClamp);
                cam->farClip = glm::clamp(cam->farClip,
                                          MinFarClipFor(cam->nearClip), 200000.f);
                trackItem("Camera far clip");

                // lens changes move the view frustum: the CSM cascades fit
                // it, so refit even though no caster/camera moved
                if (cam->fovDeg != preFov || cam->orthoHalfHeight != preHalf ||
                    cam->nearClip != preNear || cam->farClip != preFar) {
                    shadowsDirty = true;
                }

                ImGui::DragInt("Priority", &cam->priority, 0.1f);
                trackItem("Camera priority");
                bool enabled = cam->enabled;
                if (ImGui::Checkbox("Enabled", &enabled)) {
                    undo.record(reg, selected, enabled ? "Enable camera"
                                                       : "Disable camera", [&] {
                        cam->enabled = enabled;
                    });
                }
                ImGui::TextDisabled("Highest-priority enabled camera renders;");
                ImGui::TextDisabled("switches blend via the camera director.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove camera", [&] {
                    reg.remove<CameraComponent>(selected);
                });
            }
        }

        // ---- Model (owns the AABB, shadow casting, and material overrides) -
        if (reg.any_of<ModelComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Model", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                auto* mc = reg.try_get<ModelComponent>(selected);
                if (mc->model) {
                    ImGui::TextWrapped("Path: %s", mc->model->SourcePath().c_str());
                }
                else {
                    ImGui::TextDisabled("(no model loaded — set a path or use the Assets panel)");
                }
                // A skinned model, read-only (ROADMAP M3.2f): what it carries,
                // and a DEBUG scrub that writes a SkinnedPose from a clip and
                // a frame. The pose is derived data -- the fight mode overwrites
                // it every frame and the serializer never saves it -- so the
                // scrub is for looking at a clip in the editor, nothing more.
                if (mc->model && mc->model->IsSkinned()) {
                    const auto& skel  = mc->model->GetSkeleton();
                    const auto& clips = mc->model->GetClips();
                    ImGui::Text("Skinned: %zu joints, %zu clips", skel.joints.size(), clips.clips.size());
                    if (!clips.clips.empty()) {
                        static int clipIdx = 0;
                        static int frame = 0;
                        clipIdx = std::clamp(clipIdx, 0, (int)clips.clips.size() - 1);
                        const Clip& clip = clips.clips[clipIdx];
                        if (ImGui::BeginCombo("Clip (debug scrub)", clip.name.c_str())) {
                            for (int i = 0; i < (int)clips.clips.size(); ++i) {
                                const bool sel = (i == clipIdx);
                                if (ImGui::Selectable(clips.clips[i].name.c_str(), sel)) { clipIdx = i; frame = 0; }
                                if (sel) ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                        const int last = std::max(0, (int)clips.clips[clipIdx].frames - 1);
                        frame = std::clamp(frame, 0, last);
                        ImGui::SliderInt("Frame", &frame, 0, last);
                        if (ImGui::SmallButton("Apply pose")) {
                            SkinnedPose sp;
                            sp.palette.resize(skel.joints.size());
                            SamplePalette(skel, clips.clips[clipIdx], (std::uint32_t)frame, sp.palette.data());
                            sp.valid = true;
                            reg.emplace_or_replace<SkinnedPose>(selected, std::move(sp));
                        }
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Rest")) reg.remove<SkinnedPose>(selected);
                        if (!reg.any_of<MyCoreEngine::AnimatorComponent>(selected)) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("+ Animator")) {
                                undo.record(reg, selected, "Add animator", [&] {
                                    MyCoreEngine::AnimatorComponent ac;
                                    for (const auto& c : clips.clips) {
                                        MyCoreEngine::AnimState st;
                                        st.name = c.name;
                                        st.clipName = c.name;
                                        ac.states.push_back(std::move(st));
                                    }
                                    if (!ac.states.empty()) ac.defaultState = ac.states.front().name;
                                    reg.emplace<MyCoreEngine::AnimatorComponent>(selected, std::move(ac));
                                });
                            }
                        }
                    }
                }

                if (assets) {
                    static char modelPath[260] = "Exported/Model/plane.obj";
                    ImGui::InputText("##modelpath", modelPath, sizeof(modelPath));
                    ImGui::SameLine();
                    if (ImGui::SmallButton(mc->model ? "Replace" : "Load")) {
                        if (auto model = assets->GetModel(modelPath); model && !model->Meshes().empty()) {
                            undo.record(reg, selected, mc->model ? "Replace model" : "Load model", [&] {
                                reg.emplace_or_replace<ModelComponent>(selected, ModelComponent{ model });
                                reg.emplace_or_replace<AABB>(selected, generateAABB(*model));
                                if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                            });
                            shadowsDirty = true; // swapped caster, clean transform
                            mc = reg.try_get<ModelComponent>(selected);
                        }
                    }
                }

                // shadow casting is a property of rendered geometry — it
                // lives with the model (NoShadow tag underneath)
                bool castsShadows = !reg.any_of<NoShadow>(selected);
                if (ImGui::Checkbox("Casts Shadows", &castsShadows)) {
                    undo.record(reg, selected,
                                castsShadows ? "Enable shadow casting" : "Disable shadow casting", [&] {
                        if (castsShadows) reg.remove<NoShadow>(selected);
                        else if (!reg.any_of<NoShadow>(selected)) reg.emplace<NoShadow>(selected);
                    });
                    shadowsDirty = true; // caster set changed, transform untouched
                }

                // --- material overrides (per model slot) ---
                if (mc && mc->model) {
                    const auto& mats = mc->model->Materials();
                    // Only show material slots that meshes actually USE. Import
                    // often leaves a spurious empty default material (e.g.
                    // Assimp adds one for OBJ) that no mesh references -- listing
                    // it as "Material 1" is pure confusion: making it unique or
                    // editing it has no visible effect because nothing renders
                    // with it. Slots are relabelled with a running 1-based
                    // number over the USED ones, so the first real material is
                    // "Material 1" even if its import slot is 1.
                    std::vector<bool> slotUsed(mats.size(), false);
                    for (const auto& mesh : mc->model->Meshes()) {
                        const size_t s = mesh.MaterialIndex();
                        if (s < slotUsed.size()) slotUsed[s] = true;
                    }
                    if (!mats.empty() && ImGui::TreeNodeEx("Materials", ImGuiTreeNodeFlags_DefaultOpen)) {
                        auto* overrides = reg.try_get<MaterialOverrides>(selected);
                        int shownNo = 0; // friendly 1-based number over used slots
                        for (size_t i = 0; i < mats.size(); ++i) {
                            if (!slotUsed[i]) continue; // hide phantom/unused slots
                            auto& shared = mats[i];
                            ++shownNo;
                            ImGui::PushID((int)i);
                            if (ImGui::TreeNode("Mat", "Material %d", shownNo)) {
                                char lblBase[48], lblEmi[48], lblMet[48], lblRgh[48], lblAO[48];
                                snprintf(lblBase, sizeof(lblBase), "Material %d base color", (int)i + 1);
                                snprintf(lblEmi,  sizeof(lblEmi),  "Material %d emissive",   (int)i + 1);
                                snprintf(lblMet,  sizeof(lblMet),  "Material %d metallic",   (int)i + 1);
                                snprintf(lblRgh,  sizeof(lblRgh),  "Material %d roughness",  (int)i + 1);
                                snprintf(lblAO,   sizeof(lblAO),   "Material %d AO",         (int)i + 1);

                                MyCoreEngine::Material* editing = nullptr;
                                if (overrides) {
                                    auto it = overrides->byIndex.find(i);
                                    if (it != overrides->byIndex.end() && it->second) {
                                        editing = it->second.get();
                                    }
                                }
                                if (!editing) {
                                    // read-only shared summary: editing the shared
                                    // material would silently change every entity
                                    // using this model (and bypass undo) — that's
                                    // what "Make unique" is for
                                    ImGui::TextDisabled("(shared)");
                                    ImGui::BeginDisabled();
                                    float base[3] = { shared->baseColor.r, shared->baseColor.g, shared->baseColor.b };
                                    ImGui::ColorEdit3("Base Color", base, ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoInputs);
                                    float emi[3] = { shared->emissive.r,  shared->emissive.g,  shared->emissive.b };
                                    ImGui::ColorEdit3("Emissive", emi, ImGuiColorEditFlags_NoPicker | ImGuiColorEditFlags_NoInputs);
                                    ImGui::SliderFloat("Metallic", &shared->metallic, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_NoInput);
                                    ImGui::SliderFloat("Roughness", &shared->roughness, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_NoInput);
                                    ImGui::SliderFloat("AO", &shared->ao, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_NoInput);
                                    ImGui::EndDisabled();
                                    if (ImGui::Button("Make unique for this entity")) {
                                        char lbl[48];
                                        snprintf(lbl, sizeof(lbl), "Make material %d unique", (int)i + 1);
                                        undo.record(reg, selected, lbl, [&] {
                                            if (!overrides) {
                                                overrides = &reg.emplace<MaterialOverrides>(selected);
                                            }
                                            auto clone = std::make_shared<MyCoreEngine::Material>(*shared);
                                            overrides->byIndex[i] = clone;
                                            editing = clone.get();
                                        });
                                    }
                                }
                                if (editing) {
                                    ImGui::TextDisabled("(override)");
                                    float base[3] = { editing->baseColor.r, editing->baseColor.g, editing->baseColor.b };
                                    if (ImGui::ColorEdit3("Base Color", base)) editing->baseColor = { base[0], base[1], base[2] };
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip(
                                            "TINT, multiplied over the albedo texture -- not a fill colour.\n"
                                            "White (1,1,1) leaves the texture untouched; black makes the whole\n"
                                            "material black. It applies to EVERY mesh that uses this material,\n"
                                            "so on a single-material model it recolours the whole object.");
                                    }
                                    trackItem(lblBase);
                                    float emi[3] = { editing->emissive.r,  editing->emissive.g,  editing->emissive.b };
                                    if (ImGui::ColorEdit3("Emissive", emi))  editing->emissive = { emi[0], emi[1], emi[2] };
                                    trackItem(lblEmi);
                                    const float preMet = editing->metallic;
                                    ImGui::SliderFloat("Metallic", &editing->metallic, 0.0f, 1.0f);
                                    trackSliderItem(lblMet, editing->metallic, preMet);
                                    const float preRgh = editing->roughness;
                                    ImGui::SliderFloat("Roughness", &editing->roughness, 0.0f, 1.0f);
                                    trackSliderItem(lblRgh, editing->roughness, preRgh);
                                    const float preAO = editing->ao;
                                    ImGui::SliderFloat("AO", &editing->ao, 0.0f, 1.0f);
                                    trackSliderItem(lblAO, editing->ao, preAO);

                                    // --- Shading model (per-material) ---
                                    const char* kShading[] = { "PBR", "Toon (cel)" };
                                    int sm = static_cast<int>(editing->shadingModel);
                                    if (ImGui::Combo("Shading", &sm, kShading, IM_ARRAYSIZE(kShading))) {
                                        char lbl[48];
                                        snprintf(lbl, sizeof(lbl), "Material %d shading", (int)i + 1);
                                        undo.record(reg, selected, lbl, [&] {
                                            editing->shadingModel = static_cast<MyCoreEngine::ShadingModel>(sm);
                                        });
                                    }
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Toon: banded cel shading + hard specular + rim light.\n"
                                                          "Pair it with the Ink outline post effect\n"
                                                          "(Settings > Rendering > Post & Toggles > Post-process).");
                                    }

                                    // Shader-specific settings: shown only for the active shading
                                    // model, so the panel stays relevant to what's selected.
                                    if (editing->shadingModel == MyCoreEngine::ShadingModel::Toon) {
                                        ImGui::SeparatorText("Toon settings");
                                        int tb = editing->toonBands;
                                        if (ImGui::SliderInt("Bands##toon", &tb, 2, 8)) {
                                            char lbl[52]; snprintf(lbl, sizeof(lbl), "Material %d toon bands", (int)i + 1);
                                            undo.record(reg, selected, lbl, [&] { editing->toonBands = tb; });
                                        }
                                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Number of hard diffuse steps.");

                                        const float preSS = editing->toonSpecStrength;
                                        ImGui::SliderFloat("Specular##toon", &editing->toonSpecStrength, 0.0f, 1.0f);
                                        char lS[52]; snprintf(lS, sizeof(lS), "Material %d toon specular", (int)i + 1);
                                        trackSliderItem(lS, editing->toonSpecStrength, preSS);

                                        const float preSZ = editing->toonSpecSize;
                                        ImGui::SliderFloat("Spec size##toon", &editing->toonSpecSize, 0.0f, 1.0f);
                                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 = tiny sharp dot, 1 = broad soft sheen.");
                                        char lZ[52]; snprintf(lZ, sizeof(lZ), "Material %d toon spec size", (int)i + 1);
                                        trackSliderItem(lZ, editing->toonSpecSize, preSZ);

                                        const float preRim = editing->toonRimStrength;
                                        ImGui::SliderFloat("Rim##toon", &editing->toonRimStrength, 0.0f, 1.0f);
                                        char lR[52]; snprintf(lR, sizeof(lR), "Material %d toon rim", (int)i + 1);
                                        trackSliderItem(lR, editing->toonRimStrength, preRim);
                                    }

                                    // --- Transparency ---
                                    const char* kAlpha[] = { "Opaque", "Mask (cutout)", "Blend" };
                                    int am = static_cast<int>(editing->alphaMode);
                                    if (ImGui::Combo("Alpha mode", &am, kAlpha, IM_ARRAYSIZE(kAlpha))) {
                                        char lbl[48];
                                        snprintf(lbl, sizeof(lbl), "Material %d alpha mode", (int)i + 1);
                                        undo.record(reg, selected, lbl, [&] {
                                            editing->alphaMode = static_cast<MyCoreEngine::AlphaMode>(am);
                                        });
                                    }
                                    if (ImGui::IsItemHovered()) {
                                        ImGui::SetTooltip("Blend: true translucency (glass/water), sorted and composited.\n"
                                                          "Mask: hard cutout (foliage) via the albedo alpha channel.\n"
                                                          "Both need an albedo texture with an alpha channel to vary per-pixel.");
                                    }
                                    if (editing->alphaMode == MyCoreEngine::AlphaMode::Blend) {
                                        const float preOp = editing->opacity;
                                        ImGui::SliderFloat("Opacity", &editing->opacity, 0.0f, 1.0f);
                                        char lbl[48]; snprintf(lbl, sizeof(lbl), "Material %d opacity", (int)i + 1);
                                        trackSliderItem(lbl, editing->opacity, preOp);
                                    }
                                    if (editing->alphaMode == MyCoreEngine::AlphaMode::Mask) {
                                        const float preCut = editing->alphaCutoff;
                                        ImGui::SliderFloat("Cutoff", &editing->alphaCutoff, 0.0f, 1.0f);
                                        char lbl[48]; snprintf(lbl, sizeof(lbl), "Material %d cutoff", (int)i + 1);
                                        trackSliderItem(lbl, editing->alphaCutoff, preCut);
                                    }
                                    if (editing->alphaMode != MyCoreEngine::AlphaMode::Opaque) {
                                        bool ds = editing->doubleSided;
                                        if (ImGui::Checkbox("Double sided", &ds)) {
                                            char lbl[52]; snprintf(lbl, sizeof(lbl), "Material %d double sided", (int)i + 1);
                                            undo.record(reg, selected, lbl, [&] { editing->doubleSided = ds; });
                                        }
                                    }

                                    if (ImGui::Button("Revert to shared")) {
                                        char lbl[48];
                                        snprintf(lbl, sizeof(lbl), "Revert material %d to shared", (int)i + 1);
                                        undo.record(reg, selected, lbl, [&] {
                                            overrides->byIndex.erase(i);
                                            if (overrides->byIndex.empty()) {
                                                reg.remove<MaterialOverrides>(selected);
                                                overrides = nullptr;
                                            }
                                        });
                                        editing = nullptr;
                                    }
                                }
                                ImGui::SeparatorText("Textures (OpenGL + Vulkan RT)");
                                const MyCoreEngine::Material* src = editing ? editing : shared.get();
                                auto texSummary = [](bool hasGl, const std::string& p) -> std::string {
                                    if (!p.empty()) return std::filesystem::path(p).filename().string();
                                    return hasGl ? "(embedded)" : "(none)";
                                };
                                if (editing) {
                                    auto editTexPath = [&](const char* label, std::string& pathField, const char* undoLbl) {
                                        char tbuf[260];
                                        std::snprintf(tbuf, sizeof(tbuf), "%s", pathField.c_str());
                                        if (ImGui::InputText(label, tbuf, sizeof(tbuf))) {
                                            pathField = tbuf;
                                        }
                                        trackItem(undoLbl);
                                    };
                                    editTexPath("Albedo Map",    editing->albedoPath,    "Change albedo map");
                                    editTexPath("Normal Map",    editing->normalPath,    "Change normal map");
                                    editTexPath("Roughness Map", editing->roughnessPath, "Change roughness map");
                                    editTexPath("Metallic Map",  editing->metallicPath,  "Change metallic map");
                                    editTexPath("AO Map",        editing->aoPath,        "Change AO map");
                                } else {
                                    ImGui::Text("Albedo:    %s", texSummary(src->hasAlbedo(), src->albedoPath).c_str());
                                    ImGui::Text("Normal:    %s", texSummary(src->hasNormal(), src->normalPath).c_str());
                                    ImGui::Text("Metallic:  %s", texSummary(src->hasMetallic(), src->metallicPath).c_str());
                                    ImGui::Text("Roughness: %s", texSummary(src->hasRoughness(), src->roughnessPath).c_str());
                                    ImGui::Text("AO:        %s", texSummary(src->hasAO(), src->aoPath).c_str());
                                    ImGui::Text("Emissive:  %s", texSummary(src->hasEmissive(), src->emissivePath).c_str());
                                }
                                ImGui::TreePop();
                            }
                            ImGui::PopID();
                        }
                        ImGui::TreePop();
                    }
                }
            }
            if (!keep) {
                undo.record(reg, selected, "Remove model", [&] {
                    reg.remove<ModelComponent>(selected);
                    reg.remove<AABB>(selected);
                });
                shadowsDirty = true; // removed caster leaves a baked shadow
            }
        }

        // ---- Light ---------------------------------------------------------
        if (auto* lc = reg.try_get<LightComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Light", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                const char* kTypes[] = { "Point", "Spot" };
                int type = static_cast<int>(lc->type);
                if (ImGui::Combo("Type", &type, kTypes, IM_ARRAYSIZE(kTypes))) {
                    undo.record(reg, selected, "Change light type", [&] {
                        reg.get<LightComponent>(selected).type = static_cast<LightType>(type);
                    });
                }

                bool on = lc->enabled;
                if (ImGui::Checkbox("Enabled", &on)) {
                    undo.record(reg, selected, "Toggle light", [&] {
                        reg.get<LightComponent>(selected).enabled = on;
                    });
                }

                ImGui::ColorEdit3("Color", &lc->color.x);
                trackItem("Change light color");
                ImGui::DragFloat("Intensity", &lc->intensity, 0.25f, 0.f, 10000.f);
                trackItem("Change light intensity");
                ImGui::DragFloat("Range", &lc->range, 0.25f, 0.f, 10000.f, "%.2f m");
                trackItem("Change light range");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Distance at which the light reaches zero.\n"
                                      "Also the cull bound — smaller is cheaper.");
                }

                if (lc->type == LightType::Spot) {
                    ImGui::DragFloat("Inner angle", &lc->innerAngleDeg, 0.5f, 0.f, 89.9f, "%.1f deg");
                    trackItem("Change spot inner angle");
                    ImGui::DragFloat("Outer angle", &lc->outerAngleDeg, 0.5f, 0.f, 89.9f, "%.1f deg");
                    trackItem("Change spot outer angle");
                    // An outer cone smaller than the inner makes the falloff run
                    // backwards and lights everything OUTSIDE the cone instead.
                    if (lc->outerAngleDeg < lc->innerAngleDeg) {
                        ImGui::TextColored(ImVec4(1.f, 0.6f, 0.2f, 1.f),
                                           "Outer angle is clamped to the inner angle.");
                    }
                    ImGui::TextDisabled("Aims down the entity's -Z axis.");
                }

                ImGui::TextDisabled("Vulkan RT: hardware ray-traced shadows; OpenGL: unshadowed.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove light",
                            [&] { reg.remove<LightComponent>(selected); });
            }
        }

        // ---- Script --------------------------------------------------------
        if (auto* sc = reg.try_get<MyCoreEngine::ScriptComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Script", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                char buf[260];
                std::snprintf(buf, sizeof(buf), "%s", sc->path.c_str());
                if (ImGui::InputText("File", buf, sizeof(buf))) {
                    sc->path = buf;
                }
                if (ImGui::BeginDragDropTarget()) {
                    if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(AssetBrowserPanel::kScriptPayload)) {
                        const std::string dropped(static_cast<const char*>(pl->Data));
                        undo.record(reg, selected, "Assign script", [&] {
                            reg.get<MyCoreEngine::ScriptComponent>(selected).path = dropped;
                        });
                        if (scripts) scripts->Rebuild(reg);
                    }
                    ImGui::EndDragDropTarget();
                }
                trackItem("Change script file");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Drop any .cs script here, or pick a C# Behaviour below.\n"
                                      "Examples: PlatformerHeroController.cs, SpinnerBehaviour");
                }

                // Reflected C# [ScriptComponent] picker right inside the Script component
                if (scripts) {
                    const auto csTypes = scripts->AvailableScriptTypes();
                    if (!csTypes.empty()) {
                        if (ImGui::BeginCombo("C# Behaviour", sc->path.empty() ? "(select...)" : sc->path.c_str())) {
                            for (const auto& td : csTypes) {
                                const bool sel = (sc->path == td.fullName || sc->path == td.shortName ||
                                                  sc->path == td.shortName + ".cs");
                                const std::string itemLabel = td.displayName + " (" + td.shortName + ")";
                                if (ImGui::Selectable(itemLabel.c_str(), sel)) {
                                    undo.record(reg, selected, "Select C# behaviour", [&] {
                                        reg.get<MyCoreEngine::ScriptComponent>(selected).path = td.fullName;
                                    });
                                    scripts->Rebuild(reg);
                                }
                                if (sel) ImGui::SetItemDefaultFocus();
                            }
                            ImGui::EndCombo();
                        }
                    }
                }
                if (!sc->path.empty()) {
                    auto resolveScript = [&]() {
#ifdef CSE_BUILD_SOURCE_DIR
                        const std::filesystem::path resolved =
                            editor::ResolveScriptSourcePath(sc->path, CSE_BUILD_SOURCE_DIR);
#else
                        const std::filesystem::path resolved =
                            editor::ResolveScriptSourcePath(sc->path);
#endif
                        std::error_code ec;
                        if (std::filesystem::exists(resolved, ec)) return resolved;
                        const std::filesystem::path fallback = std::filesystem::path("Exported/Scripts") / sc->path;
                        if (std::filesystem::exists(fallback, ec)) return fallback;
                        return resolved;
                    };
                    if (ImGui::SmallButton("Open in Code Editor")) {
                        editor::OpenInExternalEditor(resolveScript());
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Show in Explorer")) {
                        editor::RevealInFileExplorer(resolveScript());
                    }
                    if (scripts) {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Reload")) {
                            scripts->Rebuild(reg);
                        }
                    }
                }

                bool on = sc->enabled;
                if (ImGui::Checkbox("Enabled", &on)) {
                    undo.record(reg, selected, "Toggle script", [&] {
                        reg.get<MyCoreEngine::ScriptComponent>(selected).enabled = on;
                    });
                }

                // Surface this entity's compile/runtime error HERE. A script
                // error that only reaches the console is easy to miss while
                // you are looking straight at the field that caused it.
                if (scripts) {
                    for (const auto& st : scripts->Statuses()) {
                        if (st.entity != selected) continue;
                        if (st.failed) {
                            ImGui::TextColored(ImVec4(1.f, 0.35f, 0.3f, 1.f), "Error");
                            ImGui::TextWrapped("%s", st.error.c_str());
                        } else if (st.loaded) {
                            ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.f), "Loaded (%s)",
                                               scripts->BackendName().c_str());
                        }
                        break;
                    }

                    // Live [SerializeField] properties for loaded C# / managed scripts.
                    // Edits persist onto ScriptComponent::floatProps/boolProps so they
                    // work in Edit mode, survive Play/Stop & Undo/Redo, and save in scene.json.
                    const auto fields = scripts->GetEntityScriptFields(selected);
                    if (!fields.empty()) {
                        ImGui::Separator();
                        ImGui::TextDisabled("Serialized Fields");
                        const bool hasOverrides = !sc->floatProps.empty() || !sc->boolProps.empty() ||
                                                  !sc->intProps.empty() || !sc->vec3Props.empty() ||
                                                  !sc->colorProps.empty() || !sc->stringProps.empty();
                        if (hasOverrides) {
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Reset")) {
                                undo.record(reg, selected, "Reset script fields", [&] {
                                    auto& s = reg.get<MyCoreEngine::ScriptComponent>(selected);
                                    s.floatProps.clear();
                                    s.boolProps.clear();
                                    s.intProps.clear();
                                    s.vec3Props.clear();
                                    s.colorProps.clear();
                                    s.stringProps.clear();
                                });
                                scripts->Rebuild(reg);
                            }
                        }
                        for (const auto& f : fields) {
                            const std::string label = f.displayName + "##cs_" + f.name;
                            const std::string undoLabel = "Edit " + f.displayName;
                            if (f.type == "float") {
                                float val = 0.0f;
                                if (scripts->GetEntityScriptFloat(selected, f.name, val)) {
                                    const bool hadOverride = (sc->floatProps.find(f.name) != sc->floatProps.end());
                                    const float preVal = val;
                                    bool changed = (f.minVal < f.maxVal)
                                        ? ImGui::SliderFloat(label.c_str(), &val, f.minVal, f.maxVal)
                                        : ImGui::DragFloat(label.c_str(), &val, 0.1f);
                                    if (ImGui::IsItemActivated()) {
                                        undo.beginEdit(reg, selected, undoLabel.c_str());
                                    } else if (ImGui::IsItemActive()) {
                                        undo.touchEdit(undoLabel.c_str());
                                    }
                                    if (changed) {
                                        scripts->SetEntityScriptFloat(selected, f.name, val);
                                        sc->floatProps[f.name] = val;
                                    }
                                    if (ImGui::IsItemDeactivated()) {
                                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                                            undo.endEditIf(reg, undoLabel.c_str());
                                        } else {
                                            if (!hadOverride && val == preVal) sc->floatProps.erase(f.name);
                                            undo.cancelEditIf(undoLabel.c_str());
                                        }
                                    }
                                }
                            } else if (f.type == "bool") {
                                bool val = false;
                                if (scripts->GetEntityScriptBool(selected, f.name, val)) {
                                    if (ImGui::Checkbox(label.c_str(), &val)) {
                                        undo.record(reg, selected, undoLabel, [&] {
                                            reg.get<MyCoreEngine::ScriptComponent>(selected).boolProps[f.name] = val;
                                        });
                                        scripts->SetEntityScriptBool(selected, f.name, val);
                                    }
                                }
                            } else if (f.type == "int") {
                                int val = 0;
                                if (scripts->GetEntityScriptInt(selected, f.name, val)) {
                                    const bool hadOverride = (sc->intProps.find(f.name) != sc->intProps.end());
                                    const int preVal = val;
                                    bool changed = (f.minVal < f.maxVal)
                                        ? ImGui::SliderInt(label.c_str(), &val, static_cast<int>(f.minVal), static_cast<int>(f.maxVal))
                                        : ImGui::DragInt(label.c_str(), &val, 1.0f);
                                    if (ImGui::IsItemActivated()) {
                                        undo.beginEdit(reg, selected, undoLabel.c_str());
                                    } else if (ImGui::IsItemActive()) {
                                        undo.touchEdit(undoLabel.c_str());
                                    }
                                    if (changed) {
                                        scripts->SetEntityScriptInt(selected, f.name, val);
                                        sc->intProps[f.name] = val;
                                    }
                                    if (ImGui::IsItemDeactivated()) {
                                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                                            undo.endEditIf(reg, undoLabel.c_str());
                                        } else {
                                            if (!hadOverride && val == preVal) sc->intProps.erase(f.name);
                                            undo.cancelEditIf(undoLabel.c_str());
                                        }
                                    }
                                }
                            } else if (f.type == "vec3") {
                                float v[3] = { 0.f, 0.f, 0.f };
                                if (scripts->GetEntityScriptVec3(selected, f.name, v)) {
                                    const bool hadOverride = (sc->vec3Props.find(f.name) != sc->vec3Props.end());
                                    const std::array<float, 3> preVal = { v[0], v[1], v[2] };
                                    const bool changed = ImGui::DragFloat3(label.c_str(), v, 0.1f);
                                    if (ImGui::IsItemActivated()) {
                                        undo.beginEdit(reg, selected, undoLabel.c_str());
                                    } else if (ImGui::IsItemActive()) {
                                        undo.touchEdit(undoLabel.c_str());
                                    }
                                    if (changed) {
                                        scripts->SetEntityScriptVec3(selected, f.name, v);
                                        sc->vec3Props[f.name] = { v[0], v[1], v[2] };
                                    }
                                    if (ImGui::IsItemDeactivated()) {
                                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                                            undo.endEditIf(reg, undoLabel.c_str());
                                        } else {
                                            const std::array<float, 3> curVal = { v[0], v[1], v[2] };
                                            if (!hadOverride && curVal == preVal) sc->vec3Props.erase(f.name);
                                            undo.cancelEditIf(undoLabel.c_str());
                                        }
                                    }
                                }
                            } else if (f.type == "color") {
                                float c[4] = { 1.f, 1.f, 1.f, 1.f };
                                if (scripts->GetEntityScriptColor(selected, f.name, c)) {
                                    const bool hadOverride = (sc->colorProps.find(f.name) != sc->colorProps.end());
                                    const std::array<float, 4> preVal = { c[0], c[1], c[2], c[3] };
                                    const bool changed = ImGui::ColorEdit4(label.c_str(), c);
                                    if (ImGui::IsItemActivated()) {
                                        undo.beginEdit(reg, selected, undoLabel.c_str());
                                    } else if (ImGui::IsItemActive()) {
                                        undo.touchEdit(undoLabel.c_str());
                                    }
                                    if (changed) {
                                        scripts->SetEntityScriptColor(selected, f.name, c);
                                        sc->colorProps[f.name] = { c[0], c[1], c[2], c[3] };
                                    }
                                    if (ImGui::IsItemDeactivated()) {
                                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                                            undo.endEditIf(reg, undoLabel.c_str());
                                        } else {
                                            const std::array<float, 4> curVal = { c[0], c[1], c[2], c[3] };
                                            if (!hadOverride && curVal == preVal) sc->colorProps.erase(f.name);
                                            undo.cancelEditIf(undoLabel.c_str());
                                        }
                                    }
                                }
                            } else if (f.type == "string") {
                                std::string val;
                                if (scripts->GetEntityScriptString(selected, f.name, val)) {
                                    char buf[512];
                                    std::snprintf(buf, sizeof(buf), "%s", val.c_str());
                                    const bool hadOverride = (sc->stringProps.find(f.name) != sc->stringProps.end());
                                    const std::string preVal = val;
                                    const bool changed = ImGui::InputText(label.c_str(), buf, sizeof(buf));
                                    if (ImGui::IsItemActivated()) {
                                        undo.beginEdit(reg, selected, undoLabel.c_str());
                                    } else if (ImGui::IsItemActive()) {
                                        undo.touchEdit(undoLabel.c_str());
                                    }
                                    if (changed) {
                                        const std::string nextVal(buf);
                                        scripts->SetEntityScriptString(selected, f.name, nextVal);
                                        sc->stringProps[f.name] = nextVal;
                                    }
                                    if (ImGui::IsItemDeactivated()) {
                                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                                            undo.endEditIf(reg, undoLabel.c_str());
                                        } else {
                                            if (!hadOverride && std::string(buf) == preVal) sc->stringProps.erase(f.name);
                                            undo.cancelEditIf(undoLabel.c_str());
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                ImGui::TextDisabled("Hooks: OnStart, OnUpdate(dt),\n"
                                    "OnFixedUpdate(dt), OnCollision(c), OnDestroy");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove script",
                            [&] { reg.remove<MyCoreEngine::ScriptComponent>(selected); });
            }
        }

        // ---- Audio Source --------------------------------------------------
        if (auto* as = reg.try_get<MyCoreEngine::AudioSourceComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Audio Source", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                char buf[260];
                std::snprintf(buf, sizeof(buf), "%s", as->clip.c_str());
                if (ImGui::InputText("Clip", buf, sizeof(buf))) {
                    as->clip = buf;
                }
                trackItem("Change audio clip");
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Sound file path relative to the working dir,\n"
                                      "e.g. Exported/Audio/footstep.wav (WAV/MP3/FLAC/OGG).");
                }

                const float preVol = as->volume;
                // AlwaysClamp: Ctrl+Click types a raw value, and a >1 gain both
                // blows out the mix and is saved, only to be silently clamped
                // back on the next load.
                ImGui::SliderFloat("Volume", &as->volume, 0.0f, 1.0f, "%.3f",
                                   ImGuiSliderFlags_AlwaysClamp);
                trackSliderItem("Change audio volume", as->volume, preVol);

                const float prePitch = as->pitch;
                ImGui::SliderFloat("Pitch", &as->pitch, 0.25f, 4.0f, "%.2fx",
                                   ImGuiSliderFlags_AlwaysClamp);
                trackSliderItem("Change audio pitch", as->pitch, prePitch);
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also scales playback speed.");

                bool loop = as->loop;
                if (ImGui::Checkbox("Loop", &loop)) {
                    undo.record(reg, selected, "Toggle audio loop", [&] {
                        reg.get<MyCoreEngine::AudioSourceComponent>(selected).loop = loop;
                    });
                }
                ImGui::SameLine();
                bool playOnStart = as->playOnStart;
                if (ImGui::Checkbox("Play on start", &playOnStart)) {
                    undo.record(reg, selected, "Toggle play on start", [&] {
                        reg.get<MyCoreEngine::AudioSourceComponent>(selected).playOnStart = playOnStart;
                    });
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Begins automatically on Play / when the shipped game boots.");
                }

                bool spatial = as->spatial;
                if (ImGui::Checkbox("Spatial (3D)", &spatial)) {
                    undo.record(reg, selected, "Toggle audio spatial", [&] {
                        reg.get<MyCoreEngine::AudioSourceComponent>(selected).spatial = spatial;
                    });
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("3D: attenuates with distance from the listener.\n"
                                      "2D: constant volume, ignores position (music/UI).");
                }

                // Distance falloff only means anything for a 3D source.
                if (as->spatial) {
                    ImGui::DragFloat("Min distance", &as->minDistance, 0.05f,
                                     MyCoreEngine::kMinAudibleDistance, 100000.f, "%.2f m");
                    // Strictly positive: the attenuation model divides by this,
                    // so 0 made the source permanently, silently inaudible at
                    // every distance — and round-tripped through the scene file.
                    as->minDistance = std::max(MyCoreEngine::kMinAudibleDistance, as->minDistance);
                    trackItem("Change audio min distance");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Full volume within this radius.");
                    ImGui::DragFloat("Max distance", &as->maxDistance, 0.25f, 0.f, 100000.f, "%.2f m");
                    // keep max strictly past min so the falloff span never collapses
                    as->maxDistance = std::max(as->maxDistance,
                                               as->minDistance + MyCoreEngine::kMinAudibleDistance);
                    trackItem("Change audio max distance");
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Attenuated to silence out here.");
                }

                // Preview auditions the clip through the editor's always-on
                // audio backend, so no Play press is needed. Forced to 2D (so
                // it is always audible regardless of the entity's distance from
                // the listener) and one-shot (so an orphaned audition always
                // self-reaps even if this panel stops being drawn). The Stop
                // button just cuts a long audition short.
                ImGui::Spacing();
                if (audio && audio->HasBackend()) {
                    const bool playing = previewVoice_ != 0 && previewEntity_ == selected &&
                                         audio->Backend() && audio->Backend()->isPlaying(previewVoice_);
                    if (!playing && previewVoice_ != 0 && previewEntity_ == selected) {
                        // The audition finished on its own. In EDIT mode the
                        // AudioWorld::Update reaper never runs (it's gated on
                        // gameplay), so the backend won't free this voice for us
                        // — stop() it explicitly (safe on an already-finished id)
                        // or the decoded buffer leaks until the next stopAll().
                        if (auto* b = audio->Backend()) b->stop(previewVoice_);
                        previewVoice_ = 0;
                    }
                    ImGui::BeginDisabled(as->clip.empty() && !playing);
                    if (ImGui::Button(playing ? "Stop##audiopreview" : "Preview##audiopreview",
                                      ImVec2(90, 0))) {
                        if (auto* b = audio->Backend()) {
                            if (previewVoice_) { b->stop(previewVoice_); previewVoice_ = 0; }
                            if (!playing && !as->clip.empty()) {
                                MyCoreEngine::SoundParams p;
                                p.spatial = false;     // audition 2D so it's always heard
                                p.loop    = false;     // one-shot: an orphan self-reaps
                                p.volume  = as->volume;
                                p.pitch   = as->pitch;
                                previewVoice_  = b->play(as->clip, p);
                                previewEntity_ = selected;
                            }
                        }
                    }
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::TextDisabled("Auditions the clip (2D) in the editor.");
                } else {
                    ImGui::TextDisabled("No audio backend available for preview.");
                }
            }
            if (!keep) {
                // Stop a preview owned by the component being removed.
                if (previewVoice_ && previewEntity_ == selected && audio && audio->Backend()) {
                    audio->Backend()->stop(previewVoice_);
                    previewVoice_ = 0; previewEntity_ = entt::null;
                }
                undo.record(reg, selected, "Remove audio source",
                            [&] { reg.remove<MyCoreEngine::AudioSourceComponent>(selected); });
            }
        }

        // ---- Audio Listener (tag: the "ears", usually the camera) ----------
        if (reg.any_of<MyCoreEngine::AudioListenerComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Audio Listener", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::TextDisabled("This entity's transform is the audio listener.");
                ImGui::TextDisabled("With none in the scene, the render camera is used.");
                ImGui::TextDisabled("The first listener found wins.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove audio listener",
                            [&] { reg.remove<MyCoreEngine::AudioListenerComponent>(selected); });
            }
        }

        // ---- UI Document (scene-attached in-game UI) -----------------------
        if (auto* ud = reg.try_get<MyCoreEngine::UIDocumentComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("UI Document", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                char markup[260]{};
                char style[260]{};
                std::snprintf(markup, sizeof(markup), "%s", ud->markup.c_str());
                std::snprintf(style, sizeof(style), "%s", ud->stylesheet.c_str());

                if (ImGui::InputText("Markup (.cxml)", markup, sizeof(markup))) {
                    undo.record(reg, selected, "Set UI markup", [&] { ud->markup = markup; });
                }
                if (ImGui::InputText("Stylesheet (.cstyle)", style, sizeof(style))) {
                    undo.record(reg, selected, "Set UI stylesheet",
                                [&] { ud->stylesheet = style; });
                }
                ImGui::TextDisabled("Project-relative, e.g. Exported/UI/hud.cxml");

                int order = ud->sortOrder;
                if (ImGui::DragInt("Sort Order", &order, 1.0f, -1000, 1000)) {
                    undo.record(reg, selected, "Set UI sort order",
                                [&] { ud->sortOrder = order; });
                }
                ImGui::SetItemTooltip("Higher draws on top. Ties break on entity order.");

                bool enabled = ud->enabled;
                if (ImGui::Checkbox("Enabled", &enabled)) {
                    undo.record(reg, selected, "Toggle UI document",
                                [&] { ud->enabled = enabled; });
                }
                bool interactive = ud->interactive;
                if (ImGui::Checkbox("Interactive", &interactive)) {
                    undo.record(reg, selected, "Toggle UI interactivity",
                                [&] { ud->interactive = interactive; });
                }
                ImGui::SetItemTooltip(
                    "Off for a decorative overlay, or it swallows clicks meant for\n"
                    "whatever is underneath it.");

                ImGui::SeparatorText("Scaling");
                // Authored pixels -> screen pixels. Without this a HUD written
                // against 1080p occupies a quarter of a 4K screen and overflows
                // a 720p one.
                const char* kModes[] = { "Constant", "Scale With Screen" };
                int mode = int(ud->scale.mode);
                if (ImGui::Combo("Scale Mode", &mode, kModes, IM_ARRAYSIZE(kModes))) {
                    undo.record(reg, selected, "Set UI scale mode",
                                [&] { ud->scale.mode = MyCoreEngine::ui::UIScaleMode(mode); });
                }
                ImGui::SetItemTooltip(
                    "Constant: authored pixels are screen pixels.\n"
                    "Scale With Screen: authored against the reference resolution\n"
                    "below, then scaled by how far the real surface departs from it.");

                const bool scaling = ud->scale.mode != MyCoreEngine::ui::UIScaleMode::Constant;
                // Say WHY the two fields below are dead. Constant ignores them
                // entirely -- ComputeUIScale returns 1.0 before it reads
                // either -- and a greyed-out slider with no explanation reads
                // as a broken feature rather than as an inactive mode. This is
                // also the state every scene saved before scaling existed loads
                // in, since a missing uiScaleMode key defaults to Constant.
                if (!scaling) {
                    ImGui::TextDisabled("Constant: authored pixels are screen pixels.");
                    ImGui::TextDisabled("Switch to Scale With Screen to use these.");
                }
                ImGui::BeginDisabled(!scaling);
                float ref[2] = { ud->scale.reference.x, ud->scale.reference.y };
                if (ImGui::DragFloat2("Reference", ref, 8.0f, 64.0f, 8192.0f, "%.0f")) {
                    undo.record(reg, selected, "Set UI reference resolution", [&] {
                        ud->scale.reference = { std::max(1.0f, ref[0]),
                                                std::max(1.0f, ref[1]) };
                    });
                }
                ImGui::SetItemTooltip("The resolution the stylesheet's pixels were written for.");

                float match = ud->scale.match;
                if (ImGui::SliderFloat("Match", &match, 0.0f, 1.0f, "%.2f")) {
                    undo.record(reg, selected, "Set UI scale match",
                                [&] { ud->scale.match = match; });
                }
                ImGui::SetItemTooltip(
                    "0 follows WIDTH, 1 follows HEIGHT, between blends the two.\n"
                    "Width is the usual choice: a HUD runs out of horizontal room\n"
                    "first, and an ultrawide should show more rather than bigger.");

                // What the settings RESOLVE TO. Without this the whole feature
                // is inferred from how big things look, and Match in particular
                // reads as broken whenever it is merely inert: it blends
                // fit-to-width against fit-to-height, so on a surface whose
                // ASPECT matches the reference the two endpoints are the same
                // number and the slider provably cannot do anything. That is
                // the common case, not an edge case -- a 16:9 Game view against
                // a 16:9 reference -- and it is invisible without the numbers.
                if (scaling && uiSurfaceW_ > 0.0f && uiSurfaceH_ > 0.0f) {
                    const MyCoreEngine::ui::UIScaleSettings& sc = ud->scale;
                    const glm::vec2 surf{ uiSurfaceW_, uiSurfaceH_ };
                    const float now = MyCoreEngine::ui::ComputeUIScale(sc, surf);

                    MyCoreEngine::ui::UIScaleSettings ends = sc;
                    ends.match = 0.0f;
                    const float byWidth = MyCoreEngine::ui::ComputeUIScale(ends, surf);
                    ends.match = 1.0f;
                    const float byHeight = MyCoreEngine::ui::ComputeUIScale(ends, surf);

                    ImGui::TextDisabled("Surface %.0fx%.0f  ->  scale %.3f",
                                        uiSurfaceW_, uiSurfaceH_, now);
                    ImGui::SetItemTooltip(
                        "The UI surface the document is laid out against -- the\n"
                        "Game view here, the window in the shipped player.");
                    const float spread = byWidth > 0.0f
                                             ? std::abs(byHeight - byWidth) / byWidth : 0.0f;
                    if (spread < 0.01f) {
                        ImGui::TextDisabled("Match does nothing here: %.3f..%.3f",
                                            byWidth, byHeight);
                        ImGui::SetItemTooltip(
                            "Match blends fit-to-WIDTH against fit-to-HEIGHT. This\n"
                            "surface has the same aspect as the Reference, so the\n"
                            "two agree and there is nothing to blend.\n\n"
                            "Change the Game view's aspect, or the Reference's, to\n"
                            "see it move.");
                    } else {
                        ImGui::TextDisabled("Match spans %.3f (width) .. %.3f (height)",
                                            byWidth, byHeight);
                    }
                }
                ImGui::EndDisabled();

                ImGui::SeparatorText("Region");
                float region[4] = { ud->regionX, ud->regionY, ud->regionW, ud->regionH };
                if (ImGui::DragFloat4("Region", region, 0.005f, 0.0f, 1.0f, "%.3f")) {
                    undo.record(reg, selected, "Set UI region", [&] {
                        ud->regionX = region[0]; ud->regionY = region[1];
                        ud->regionW = region[2]; ud->regionH = region[3];
                    });
                }
                ImGui::SetItemTooltip(
                    "x, y, width, height as FRACTIONS of the UI surface.\n"
                    "0,0,1,1 is the whole screen. Layout runs at the region's\n"
                    "size, so a 50% width inside it is half the REGION.");
                ImGui::TextDisabled("Both files hot-reload while the game runs.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove UI document",
                            [&] { reg.remove<MyCoreEngine::UIDocumentComponent>(selected); });
            }
        }

        // ---- Animator (State Machine + Crossfade + 1D Blend Trees) --------
        if (auto* ac = reg.try_get<MyCoreEngine::AnimatorComponent>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Animator", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                auto* mc = reg.try_get<ModelComponent>(selected);
                const MyCoreEngine::ClipSet* clips =
                    (mc && mc->model && mc->model->IsSkinned()) ? &mc->model->GetClips() : nullptr;

                ImGui::Checkbox("Enabled##anim", &ac->enabled);
                ImGui::SameLine();
                ImGui::Checkbox("Playing##anim", &ac->playing);
                ImGui::SameLine();
                ImGui::Checkbox("Edit Preview##anim", &ac->previewInEditMode);

                ImGui::SliderFloat("Speed##anim", &ac->globalSpeed, 0.0f, 3.0f, "%.2fx");
                static float inspectorCrossfade = 0.15f;
                ImGui::SliderFloat("Crossfade##anim", &inspectorCrossfade, 0.0f, 1.0f, "%.2f s");

                // Live playback bar + quick state/clip switcher
                const std::string activeName = ac->currentState.empty()
                    ? (ac->defaultState.empty() ? std::string("(none)") : ac->defaultState)
                    : ac->currentState;
                if (ImGui::BeginCombo("Active State##anim", activeName.c_str())) {
                    for (const auto& st : ac->states) {
                        const bool sel = (st.name == activeName);
                        const std::string label = st.IsBlendTree()
                            ? (st.name + " [BlendTree]")
                            : st.name;
                        if (ImGui::Selectable(label.c_str(), sel)) {
                            ac->Play(st.name, inspectorCrossfade);
                            ac->defaultState = st.name;
                        }
                        if (sel) ImGui::SetItemDefaultFocus();
                    }
                    if (clips && !clips->Empty()) {
                        bool anyExtra = false;
                        for (const auto& c : clips->clips) {
                            if (!ac->FindState(c.name)) {
                                if (!anyExtra) { ImGui::Separator(); anyExtra = true; }
                                if (ImGui::Selectable(c.name.c_str(), false)) {
                                    ac->Play(c.name, inspectorCrossfade);
                                    ac->defaultState = c.name;
                                }
                            }
                        }
                    }
                    ImGui::EndCombo();
                }

                if (clips && !clips->Empty()) {
                    const float norm = ac->NormalizedTime(*clips);
                    char overlay[128];
                    if (ac->IsBlending()) {
                        std::snprintf(overlay, sizeof(overlay), "Blend %s -> %s (%.0f%%)",
                                      ac->prevState.c_str(), activeName.c_str(), ac->BlendAlpha() * 100.0f);
                        ImGui::ProgressBar(ac->BlendAlpha(), ImVec2(-1.0f, 0.0f), overlay);
                    } else {
                        std::snprintf(overlay, sizeof(overlay), "%s (%.0f%%)", activeName.c_str(), norm * 100.0f);
                        ImGui::ProgressBar(norm, ImVec2(-1.0f, 0.0f), overlay);
                    }
                } else {
                    ImGui::TextDisabled("Attach a skinned glTF model with clips to animate.");
                }

                // Parameters (Float / Bool / Trigger)
                if (ImGui::TreeNodeEx("Parameters##anim", ImGuiTreeNodeFlags_DefaultOpen)) {
                    for (auto& [k, v] : ac->floatParams) {
                        ImGui::PushID(k.c_str());
                        ImGui::SliderFloat(k.c_str(), &v, 0.0f, 2.0f, "%.2f");
                        ImGui::PopID();
                    }
                    for (auto& [k, v] : ac->boolParams) {
                        ImGui::PushID(k.c_str());
                        ImGui::Checkbox(k.c_str(), &v);
                        ImGui::PopID();
                    }
                    static char newParamName[64] = "Speed";
                    ImGui::SetNextItemWidth(110.0f);
                    ImGui::InputText("##newParam", newParamName, sizeof(newParamName));
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+Float") && newParamName[0] != '\0') {
                        ac->SetFloat(newParamName, 0.0f);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+Bool") && newParamName[0] != '\0') {
                        ac->SetBool(newParamName, false);
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("Trigger") && newParamName[0] != '\0') {
                        ac->SetTrigger(newParamName);
                    }
                    ImGui::TreePop();
                }

                // States & 1D Blend Trees
                if (ImGui::TreeNode("States & Blend Trees##anim")) {
                    if (clips && !clips->Empty() && ImGui::SmallButton("Sync Clips")) {
                        for (const auto& c : clips->clips) {
                            if (!ac->FindState(c.name)) {
                                MyCoreEngine::AnimState st;
                                st.name = c.name;
                                st.clipName = c.name;
                                ac->states.push_back(std::move(st));
                            }
                        }
                        if (ac->defaultState.empty() && !ac->states.empty()) {
                            ac->defaultState = ac->states.front().name;
                        }
                    }
                    ImGui::SameLine();
                    if (ImGui::SmallButton("+ 1D Blend Tree")) {
                        MyCoreEngine::AnimState bt;
                        bt.name = "Locomotion";
                        bt.blendParam = "Speed";
                        if (clips && clips->clips.size() >= 2) {
                            bt.blendNodes.push_back({ 0.0f, clips->clips[0].name });
                            bt.blendNodes.push_back({ 1.0f, clips->clips[1].name });
                        } else if (clips && !clips->clips.empty()) {
                            bt.blendNodes.push_back({ 0.0f, clips->clips[0].name });
                        }
                        ac->SetFloat("Speed", 0.0f);
                        ac->states.push_back(std::move(bt));
                    }
                    for (std::size_t si = 0; si < ac->states.size(); ++si) {
                        auto& st = ac->states[si];
                        ImGui::PushID(static_cast<int>(si));
                        const std::string hdr = st.name + (st.IsBlendTree() ? " [1D Blend]" : (" -> " + st.clipName));
                        if (ImGui::TreeNode(hdr.c_str())) {
                            ImGui::Checkbox("Loop", &st.loop);
                            ImGui::SameLine();
                            ImGui::SetNextItemWidth(90.0f);
                            ImGui::DragFloat("Speed", &st.speed, 0.05f, 0.0f, 4.0f, "%.2fx");
                            if (st.IsBlendTree()) {
                                char pbuf[64]{};
                                std::snprintf(pbuf, sizeof(pbuf), "%s", st.blendParam.c_str());
                                if (ImGui::InputText("Blend Param", pbuf, sizeof(pbuf))) {
                                    st.blendParam = pbuf;
                                }
                                for (std::size_t ni = 0; ni < st.blendNodes.size(); ++ni) {
                                    ImGui::PushID(static_cast<int>(ni));
                                    ImGui::SetNextItemWidth(65.0f);
                                    ImGui::DragFloat("##thr", &st.blendNodes[ni].threshold, 0.05f);
                                    ImGui::SameLine();
                                    ImGui::TextUnformatted(st.blendNodes[ni].clipName.c_str());
                                    ImGui::PopID();
                                }
                            }
                            if (ImGui::SmallButton("Play Now")) {
                                ac->Play(st.name, inspectorCrossfade);
                            }
                            ImGui::TreePop();
                        }
                        ImGui::PopID();
                    }
                    ImGui::TreePop();
                }
            }
            if (!keep) {
                undo.record(reg, selected, "Remove animator",
                            [&] { reg.remove<MyCoreEngine::AnimatorComponent>(selected); });
            }
        }

        // ---- Rigid Body ---------------------------------------------------
        if (auto* rb = reg.try_get<RigidBody>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Rigid Body", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                const char* kTypes[] = { "Static", "Kinematic", "Dynamic" };
                int type = static_cast<int>(rb->type);
                if (ImGui::Combo("Body type", &type, kTypes, IM_ARRAYSIZE(kTypes))) {
                    undo.record(reg, selected, "Change body type", [&] {
                        reg.get<RigidBody>(selected).type = static_cast<BodyType>(type);
                    });
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("Static: never moves (level geometry)\n"
                                      "Kinematic: moved by code, pushes dynamics\n"
                                      "Dynamic: fully simulated");
                }

                // Dynamic-only tuning: mass/damping/velocity mean nothing on a
                // static body, so don't offer knobs that silently do nothing.
                if (rb->type == BodyType::Dynamic) {
                    ImGui::DragFloat("Mass", &rb->mass, 0.05f, 0.0f, 10000.f, "%.3f kg");
                    trackItem("Change mass");
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetTooltip("0 = let the backend compute it from the shape");
                    }
                    ImGui::DragFloat3("Initial velocity", &rb->initialLinearVelocity.x, 0.05f);
                    trackItem("Change initial velocity");
                    ImGui::DragFloat("Linear damping", &rb->linearDamping, 0.005f, 0.f, 10.f);
                    trackItem("Change linear damping");
                    ImGui::DragFloat("Angular damping", &rb->angularDamping, 0.005f, 0.f, 10.f);
                    trackItem("Change angular damping");
                }

                const float preFric = rb->friction;
                ImGui::SliderFloat("Friction", &rb->friction, 0.0f, 1.0f);
                trackSliderItem("Change friction", rb->friction, preFric);
                const float preRest = rb->restitution;
                ImGui::SliderFloat("Restitution", &rb->restitution, 0.0f, 1.0f);
                trackSliderItem("Change restitution", rb->restitution, preRest);

                bool trig = rb->isTrigger;
                if (ImGui::Checkbox("Is trigger", &trig)) {
                    undo.record(reg, selected, "Toggle trigger", [&] {
                        reg.get<RigidBody>(selected).isTrigger = trig;
                    });
                }

                if (!reg.any_of<BoxCollider, SphereCollider, CapsuleCollider, PlaneCollider>(selected)) {
                    ImGui::TextColored(ImVec4(1.f, 0.6f, 0.2f, 1.f),
                                       "No collider: this body will be skipped.");
                }
                ImGui::TextDisabled("Simulated on Play (edit mode is static).");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove rigid body", [&] {
                    reg.remove<RigidBody>(selected);
                });
            }
        }

        // ---- Colliders ----------------------------------------------------
        if (auto* c = reg.try_get<BoxCollider>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Box Collider", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::DragFloat3("Half extents", &c->halfExtents.x, 0.01f, 0.001f, 1000.f);
                trackItem("Change box extents");
                ImGui::DragFloat3("Offset##box", &c->offset.x, 0.01f);
                trackItem("Change box offset");
                ImGui::TextDisabled("Scaled by the entity's Transform scale.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove box collider",
                            [&] { reg.remove<BoxCollider>(selected); });
            }
        }
        if (auto* c = reg.try_get<SphereCollider>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Sphere Collider", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::DragFloat("Radius##sph", &c->radius, 0.01f, 0.001f, 1000.f);
                trackItem("Change sphere radius");
                ImGui::DragFloat3("Offset##sph", &c->offset.x, 0.01f);
                trackItem("Change sphere offset");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove sphere collider",
                            [&] { reg.remove<SphereCollider>(selected); });
            }
        }
        if (auto* c = reg.try_get<CapsuleCollider>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Capsule Collider", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::DragFloat("Radius##cap", &c->radius, 0.01f, 0.001f, 1000.f);
                trackItem("Change capsule radius");
                ImGui::DragFloat("Half height", &c->halfHeight, 0.01f, 0.0001f, 1000.f);
                trackItem("Change capsule half height");
                ImGui::DragFloat3("Offset##cap", &c->offset.x, 0.01f);
                trackItem("Change capsule offset");
                ImGui::TextDisabled("Y-up; half height excludes the caps.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove capsule collider",
                            [&] { reg.remove<CapsuleCollider>(selected); });
            }
        }
        if (auto* c = reg.try_get<PlaneCollider>(selected)) {
            bool keep = true;
            if (ImGui::CollapsingHeader("Plane Collider", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
                ImGui::DragFloat3("Offset##pln", &c->offset.x, 0.01f);
                trackItem("Change plane offset");
                ImGui::TextDisabled("Infinite ground plane; use on a Static body.");
            }
            if (!keep) {
                undo.record(reg, selected, "Remove plane collider",
                            [&] { reg.remove<PlaneCollider>(selected); });
            }
        }

        // ---- Reflected dynamic components (auto-generated from ComponentRegistry) ----
        for (const auto& cm : MyCoreEngine::ComponentRegistry::Instance().All()) {
            if (cm.builtinHandled || !cm.has || !cm.has(reg, selected)) continue;
            bool keep = true;
            bool* pKeep = cm.removable ? &keep : nullptr;
            std::string headerId = cm.displayName + "##refl_" + cm.name;
            if (ImGui::CollapsingHeader(headerId.c_str(), pKeep, ImGuiTreeNodeFlags_DefaultOpen)) {
                if (cm.isTag) {
                    ImGui::TextDisabled("(Tag component)");
                } else if (void* compPtr = cm.get ? cm.get(reg, selected) : nullptr) {
                    for (const auto& fm : cm.fields) {
                        if (!fm.getter || !fm.setter) continue;
                        ImGui::PushID(fm.name.c_str());
                        MyCoreEngine::PropertyValue val = fm.getter(compPtr);
                        const std::string editLabel = "Edit " + cm.displayName + "." + fm.displayName;
                        if (fm.readOnly) ImGui::BeginDisabled(true);
                        using FT = MyCoreEngine::FieldType;
                        switch (fm.type) {
                        case FT::Bool: {
                            bool b = std::get<bool>(val);
                            if (ImGui::Checkbox(fm.displayName.c_str(), &b)) {
                                undo.record(reg, selected, editLabel, [&] {
                                    if (void* p = cm.get(reg, selected)) fm.setter(p, b);
                                });
                            }
                            break;
                        }
                        case FT::Int: {
                            int iv = std::get<int>(val);
                            if (ImGui::DragInt(fm.displayName.c_str(), &iv)) {
                                fm.setter(compPtr, iv);
                            }
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Float: {
                            float fv = std::get<float>(val);
                            const bool clamped = (fm.maxVal > fm.minVal);
                            if (clamped) {
                                if (ImGui::DragFloat(fm.displayName.c_str(), &fv, fm.step, fm.minVal, fm.maxVal))
                                    fm.setter(compPtr, fv);
                            } else {
                                if (ImGui::DragFloat(fm.displayName.c_str(), &fv, fm.step))
                                    fm.setter(compPtr, fv);
                            }
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Vec2: {
                            glm::vec2 v = std::get<glm::vec2>(val);
                            if (ImGui::DragFloat2(fm.displayName.c_str(), &v.x, fm.step))
                                fm.setter(compPtr, v);
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Vec3: {
                            glm::vec3 v = std::get<glm::vec3>(val);
                            if (ImGui::DragFloat3(fm.displayName.c_str(), &v.x, fm.step))
                                fm.setter(compPtr, v);
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Vec4: {
                            glm::vec4 v = std::get<glm::vec4>(val);
                            if (ImGui::DragFloat4(fm.displayName.c_str(), &v.x, fm.step))
                                fm.setter(compPtr, v);
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Color3: {
                            glm::vec3 v = std::get<glm::vec3>(val);
                            if (ImGui::ColorEdit3(fm.displayName.c_str(), &v.x))
                                fm.setter(compPtr, v);
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Color4: {
                            glm::vec4 v = std::get<glm::vec4>(val);
                            if (ImGui::ColorEdit4(fm.displayName.c_str(), &v.x))
                                fm.setter(compPtr, v);
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::String:
                        case FT::AssetPath: {
                            std::string s = std::get<std::string>(val);
                            char buf[260];
                            std::snprintf(buf, sizeof(buf), "%s", s.c_str());
                            if (ImGui::InputText(fm.displayName.c_str(), buf, sizeof(buf))) {
                                fm.setter(compPtr, std::string(buf));
                            }
                            trackItem(editLabel.c_str());
                            break;
                        }
                        case FT::Enum: {
                            int cur = std::get<int>(val);
                            const char* preview = "(unknown)";
                            for (const auto& opt : fm.enumOptions) {
                                if (opt.second == cur) { preview = opt.first.c_str(); break; }
                            }
                            if (ImGui::BeginCombo(fm.displayName.c_str(), preview)) {
                                for (const auto& opt : fm.enumOptions) {
                                    const bool sel = (opt.second == cur);
                                    if (ImGui::Selectable(opt.first.c_str(), sel)) {
                                        undo.record(reg, selected, editLabel, [&] {
                                            if (void* p = cm.get(reg, selected)) fm.setter(p, opt.second);
                                        });
                                    }
                                    if (sel) ImGui::SetItemDefaultFocus();
                                }
                                ImGui::EndCombo();
                            }
                            break;
                        }
                        }
                        if (fm.readOnly) ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                }
            }
            if (cm.removable && !keep && cm.remove) {
                undo.record(reg, selected, "Remove " + cm.displayName, [&] {
                    cm.remove(reg, selected);
                });
            }
        }

        // ---- Add Component ------------------------------------------------
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        if (ImGui::Button("Add Component", ImVec2(ImGui::GetContentRegionAvail().x, 0))) {
            ImGui::OpenPopup("AddComponentPopup");
        }
        if (ImGui::BeginPopup("AddComponentPopup")) {
            // No "Name" item: the identity block at the top of the panel always
            // offers the field, so listing it here would be a second, worse
            // route to the same state — and would re-teach the exact "a name is
            // opt-in" model that made this panel confusing.
            int missing = 0;
            if (!reg.any_of<Transform>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Transform")) {
                    undo.record(reg, selected, "Add transform", [&] {
                        reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<ModelComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Model")) {
                    undo.record(reg, selected, "Add model component", [&] {
                        reg.emplace<ModelComponent>(selected); // empty; load via the section
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<CameraComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Camera")) {
                    undo.record(reg, selected, "Add camera", [&] {
                        reg.emplace<CameraComponent>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<LightComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Light")) {
                    undo.record(reg, selected, "Add light", [&] {
                        reg.emplace<LightComponent>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<MyCoreEngine::ScriptComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Script")) {
                    undo.record(reg, selected, "Add script", [&] {
                        reg.emplace<MyCoreEngine::ScriptComponent>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<MyCoreEngine::AnimatorComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Animator")) {
                    undo.record(reg, selected, "Add animator", [&] {
                        MyCoreEngine::AnimatorComponent ac;
                        if (auto* mc = reg.try_get<ModelComponent>(selected);
                            mc && mc->model && mc->model->IsSkinned()) {
                            for (const auto& c : mc->model->GetClips().clips) {
                                MyCoreEngine::AnimState st;
                                st.name = c.name;
                                st.clipName = c.name;
                                ac.states.push_back(std::move(st));
                            }
                            if (!ac.states.empty()) ac.defaultState = ac.states.front().name;
                        }
                        reg.emplace<MyCoreEngine::AnimatorComponent>(selected, std::move(ac));
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<MyCoreEngine::AudioSourceComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Audio Source")) {
                    undo.record(reg, selected, "Add audio source", [&] {
                        reg.emplace<MyCoreEngine::AudioSourceComponent>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<MyCoreEngine::AudioListenerComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Audio Listener")) {
                    undo.record(reg, selected, "Add audio listener", [&] {
                        reg.emplace<MyCoreEngine::AudioListenerComponent>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            if (!reg.any_of<MyCoreEngine::UIDocumentComponent>(selected)) {
                ++missing;
                if (ImGui::MenuItem("UI Document")) {
                    undo.record(reg, selected, "Add UI document", [&] {
                        MyCoreEngine::UIDocumentComponent ud;
                        // Seeded with the shipped sample, so the component does
                        // something the moment it is added rather than needing
                        // two paths typed before anything appears.
                        ud.markup = "Exported/UI/hud.cxml";
                        ud.stylesheet = "Exported/UI/hud.cstyle";
                        // Scaling on by default: a HUD authored in pixels
                        // against one resolution is wrong on every other, and
                        // discovering that after shipping is the expensive way.
                        ud.scale.mode = MyCoreEngine::ui::UIScaleMode::ScaleWithScreen;
                        reg.emplace<MyCoreEngine::UIDocumentComponent>(selected, ud);
                    });
                }
            }
            if (!reg.any_of<RigidBody>(selected)) {
                ++missing;
                if (ImGui::MenuItem("Rigid Body")) {
                    undo.record(reg, selected, "Add rigid body", [&] {
                        reg.emplace<RigidBody>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            // Colliders are mutually exclusive: PhysicsWorld uses the FIRST
            // shape it finds, so offering a second one would silently do
            // nothing. Only advertise them when the entity has none.
            if (!reg.any_of<BoxCollider, SphereCollider, CapsuleCollider, PlaneCollider>(selected)) {
                missing += 4;
                if (ImGui::MenuItem("Box Collider")) {
                    undo.record(reg, selected, "Add box collider", [&] {
                        reg.emplace<BoxCollider>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
                if (ImGui::MenuItem("Sphere Collider")) {
                    undo.record(reg, selected, "Add sphere collider", [&] {
                        reg.emplace<SphereCollider>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
                if (ImGui::MenuItem("Capsule Collider")) {
                    undo.record(reg, selected, "Add capsule collider", [&] {
                        reg.emplace<CapsuleCollider>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
                if (ImGui::MenuItem("Plane Collider")) {
                    undo.record(reg, selected, "Add plane collider", [&] {
                        reg.emplace<PlaneCollider>(selected);
                        if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                    });
                }
            }
            for (const auto& cm : MyCoreEngine::ComponentRegistry::Instance().All()) {
                if (cm.builtinHandled || !cm.has || !cm.emplaceDefault) continue;
                if (!cm.has(reg, selected)) {
                    ++missing;
                    if (ImGui::MenuItem(cm.displayName.c_str())) {
                        undo.record(reg, selected, "Add " + cm.displayName, [&] {
                            cm.emplaceDefault(reg, selected);
                        });
                    }
                }
            }
            // Reflected C# [ScriptComponent] behaviours (discovered via Roslyn
            // source-generated [ModuleInitializer] metadata — zero reflection!)
            if (scripts) {
                const auto csTypes = scripts->AvailableScriptTypes();
                if (!csTypes.empty()) {
                    ++missing;
                    ImGui::Separator();
                    if (ImGui::BeginMenu("C# Scripts")) {
                        for (const auto& td : csTypes) {
                            const std::string itemLabel = td.displayName + " (" + td.shortName + ")";
                            if (ImGui::MenuItem(itemLabel.c_str())) {
                                undo.record(reg, selected, "Add C# script " + td.shortName, [&] {
                                    auto& s = reg.get_or_emplace<MyCoreEngine::ScriptComponent>(selected);
                                    s.path = td.fullName;
                                    s.enabled = true;
                                    if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                                });
                                scripts->Rebuild(reg);
                            }
                        }
                        ImGui::EndMenu();
                    }
                }
            }
            if (missing == 0) ImGui::TextDisabled("(all components added)");
            ImGui::EndPopup();
        }

        // Unity-style Inspector drop target: drag any .cs / .csscript
        // from the Assets/Project View onto the Inspector to attach it as a component!
        const ImVec2 dropAvail = ImGui::GetContentRegionAvail();
        ImGui::Dummy(ImVec2(std::max(1.f, dropAvail.x), std::max(48.f, dropAvail.y)));
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* pl = ImGui::AcceptDragDropPayload(AssetBrowserPanel::kScriptPayload)) {
                const std::string dropped(static_cast<const char*>(pl->Data));
                undo.record(reg, selected, "Attach script " + dropped, [&] {
                    auto& s = reg.get_or_emplace<MyCoreEngine::ScriptComponent>(selected);
                    s.path = dropped;
                    s.enabled = true;
                    if (!reg.any_of<Transform>(selected)) reg.emplace<Transform>(selected);
                });
                if (scripts) scripts->Rebuild(reg);
            }
            ImGui::EndDragDropTarget();
        }
    }
    ImGui::End();
    return shadowsDirty;
};

void InspectorPanel::DrawAsset(const void* indexNode, bool* pOpen) {
    using MyCoreEngine::AssetIndex;
    const auto& node = *static_cast<const AssetIndex::Node*>(indexNode);

    if (node.relPath != assetPath_) {
        // highlighted asset changed: refresh the cached file info + settings
        assetPath_ = node.relPath;
        assetStatus_.clear();
        std::error_code ec;
        const auto sz = std::filesystem::file_size(node.relPath, ec);
        assetSize_ = ec ? 0 : sz;
        importMaxDim_ = MyCoreEngine::LoadImportSettings(node.relPath).maxDimension;
    }

    if (ImGui::Begin("Inspector", pOpen)) {
        ImGui::TextWrapped("%s", node.name.c_str());
        const char* kindLabel = "Asset";
        switch (node.kind) {
        case AssetIndex::Kind::Model:     kindLabel = "Model"; break;
        case AssetIndex::Kind::Texture:   kindLabel = "Texture"; break;
        case AssetIndex::Kind::SceneJson: kindLabel = "Scene"; break;
        case AssetIndex::Kind::Shader:    kindLabel = "Shader"; break;
        default: break;
        }
        if (assetSize_ >= 1024 * 1024) {
            ImGui::TextDisabled("%s - %.1f MB", kindLabel, (double)assetSize_ / (1024.0 * 1024.0));
        }
        else {
            ImGui::TextDisabled("%s - %.1f KB", kindLabel, (double)assetSize_ / 1024.0);
        }
        ImGui::TextDisabled("%s", node.relPath.c_str());
        if (ImGui::SmallButton("Copy Path")) ImGui::SetClipboardText(node.relPath.c_str());
        ImGui::Separator();

        if (node.kind == AssetIndex::Kind::Texture) {
            if (ImGui::CollapsingHeader("Import Settings", ImGuiTreeNodeFlags_DefaultOpen)) {
                // the sidecar seam (P4-3 phase 4): one real setting today,
                // enforced by AssetCooker validate; the P4-2 texture cook
                // will apply it. More settings land with the import
                // pipeline (see ImportSettings.h).
                static const int kDims[] = { 0, 512, 1024, 2048, 4096 };
                static const char* kLabels[] = { "Unlimited", "512", "1024", "2048", "4096" };
                int current = -1;
                for (int i = 0; i < 5; ++i) {
                    if (kDims[i] == importMaxDim_) { current = i; break; }
                }
                // a hand-edited sidecar can hold any value: show it honestly
                // instead of masquerading as "Unlimited"
                char preview[32];
                if (current >= 0) std::snprintf(preview, sizeof(preview), "%s", kLabels[current]);
                else std::snprintf(preview, sizeof(preview), "%d (custom)", importMaxDim_);
                if (ImGui::BeginCombo("Max Dimension", preview)) {
                    for (int i = 0; i < 5; ++i) {
                        if (ImGui::Selectable(kLabels[i], i == current)) {
                            MyCoreEngine::ImportSettings s;
                            s.maxDimension = kDims[i];
                            if (MyCoreEngine::SaveImportSettings(node.relPath, s)) {
                                importMaxDim_ = kDims[i];
                                assetStatus_ = "saved";
                            }
                            else {
                                // revert the UI to what's actually on disk
                                importMaxDim_ =
                                    MyCoreEngine::LoadImportSettings(node.relPath).maxDimension;
                                assetStatus_ = "save FAILED (file not writable?)";
                            }
                        }
                    }
                    ImGui::EndCombo();
                }
                ImGui::TextDisabled("Enforced by AssetCooker validate;");
                ImGui::TextDisabled("the texture cook (P4-2) will apply it.");
                if (!assetStatus_.empty()) ImGui::TextDisabled("%s", assetStatus_.c_str());
            }
        }
        else {
            ImGui::TextDisabled("No import settings for this asset type yet.");
        }
    }
    ImGui::End();
}
