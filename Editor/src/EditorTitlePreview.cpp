// What a title's panel asks the Scene view to show: preview entities and the
// overlay drawn over them. The seam is EditorPanel.h.
#include "EditorApplication.h"

#include "Engine.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>

void EditorApplication::clearTitlePreview_(MyCoreEngine::Scene& scene)
{
    for (entt::entity e : titlePreviewEntities_) {
        if (e != entt::null && scene.registry.valid(e)) {
            if (selected_ == e) selected_ = entt::null;
            scene.registry.destroy(e);
        }
    }
    titlePreviewEntities_.clear();
    titlePreviewMaterials_.clear();
}

void EditorApplication::syncTitlePreview_(MyCoreEngine::Scene& scene,
                                          const editor::PreviewSceneRequest& preview)
{
    if (!preview.Active() || !assets_) {
        if (!titlePreviewEntities_.empty()) clearTitlePreview_(scene);
        return;
    }

    const std::size_t want = preview.actors.size();
    while (titlePreviewEntities_.size() > want) {
        entt::entity e = titlePreviewEntities_.back();
        titlePreviewEntities_.pop_back();
        if (e != entt::null && scene.registry.valid(e)) {
            if (selected_ == e) selected_ = entt::null;
            scene.registry.destroy(e);
        }
    }
    titlePreviewEntities_.resize(want, entt::null);
    titlePreviewMaterials_.resize(want);

    for (std::size_t i = 0; i < want; ++i) {
        const editor::PreviewActorDesc& desc = preview.actors[i];
        entt::entity& ent = titlePreviewEntities_[i];
        if (ent == entt::null || !scene.registry.valid(ent)) {
            ent = static_cast<entt::entity>(scene.createEntity());
        }

        const std::string displayName = desc.name.empty()
            ? ("[Preview] Actor " + std::to_string(i))
            : desc.name;
        scene.registry.emplace_or_replace<Name>(ent, Name{ displayName });

        Transform& tf = scene.registry.get_or_emplace<Transform>(ent);
        tf.position = { desc.position[0], desc.position[1], desc.position[2] };
        tf.rotation = { desc.rotationDeg[0], desc.rotationDeg[1], desc.rotationDeg[2] };
        tf.scale    = { desc.scale[0], desc.scale[1], desc.scale[2] };
        tf.dirty    = true;

        if (!desc.castsShadow) {
            if (!scene.registry.all_of<NoShadow>(ent)) scene.registry.emplace<NoShadow>(ent);
        } else {
            if (scene.registry.all_of<NoShadow>(ent)) scene.registry.remove<NoShadow>(ent);
        }

        std::shared_ptr<Model> model;
        if (!desc.modelPath.empty()) {
            model = assets_->GetModel(desc.modelPath);
        }

        if (model) {
            auto* existingMc = scene.registry.try_get<ModelComponent>(ent);
            if (!existingMc || existingMc->model.get() != model.get()) {
                scene.registry.emplace_or_replace<ModelComponent>(ent, ModelComponent{ model });
                scene.registry.emplace_or_replace<AABB>(ent, generateAABB(*model));
            }

            if (desc.overrideMaterial) {
                if (!titlePreviewMaterials_[i]) {
                    titlePreviewMaterials_[i] = std::make_shared<Material>();
                }
                Material& mat = *titlePreviewMaterials_[i];
                mat.shadingModel = desc.toonShading ? ShadingModel::Toon : ShadingModel::PBR;
                mat.baseColor    = { desc.baseColor[0], desc.baseColor[1], desc.baseColor[2] };
                mat.metallic     = std::clamp(desc.metallic, 0.0f, 1.0f);
                mat.roughness    = std::clamp(desc.roughness, 0.04f, 1.0f);
                mat.emissive     = { desc.emissive[0], desc.emissive[1], desc.emissive[2] };

                auto& ov = scene.registry.get_or_emplace<MaterialOverrides>(ent);
                for (const Mesh& mesh : model->Meshes()) {
                    ov.byIndex[mesh.MaterialIndex()] = titlePreviewMaterials_[i];
                }
            } else {
                if (scene.registry.all_of<MaterialOverrides>(ent)) {
                    scene.registry.remove<MaterialOverrides>(ent);
                }
            }

            if (model->IsSkinned() && !desc.clipName.empty()) {
                auto& pose = scene.registry.get_or_emplace<SkinnedPose>(ent);
                const Skeleton& skel = model->GetSkeleton();
                const Clip* clip = model->GetClips().Find(desc.clipName);
                if (clip && !skel.joints.empty()) {
                    pose.palette.resize(skel.joints.size());
                    MyCoreEngine::SamplePalette(skel, *clip, desc.frameIndex, pose.palette.data());
                    pose.valid = true;
                } else {
                    pose.valid = false;
                }
            } else if (auto* pose = scene.registry.try_get<SkinnedPose>(ent)) {
                pose->valid = false;
            }
        }
    }

    if (preview.camera.focusRequested) {
        Camera& cam = camera();
        cam.Position = {
            preview.camera.position[0],
            preview.camera.position[1],
            preview.camera.position[2]
        };
        const glm::vec3 target(
            preview.camera.target[0],
            preview.camera.target[1],
            preview.camera.target[2]);
        const glm::vec3 dir = target - cam.Position;
        const float len = glm::length(dir);
        if (len > 1e-4f) {
            const glm::vec3 n = dir / len;
            cam.Yaw   = glm::degrees(std::atan2(n.z, n.x));
            cam.Pitch = std::clamp(glm::degrees(std::asin(std::clamp(n.y, -1.0f, 1.0f))), -89.0f, 89.0f);
            cam.ProcessMouseMovement(0.0f, 0.0f, true);
        }
        if (preview.camera.farClip > cam.FarClip) {
            cam.FarClip = preview.camera.farClip;
        }
        vkRtRenderer_.ResetTemporalHistory();
    }
}

void EditorApplication::drawViewportOverlay_(const editor::ViewportOverlay& overlay,
                                             const glm::mat4& view, const glm::mat4& proj,
                                             float rectX, float rectY, float rectW, float rectH)
{
    if (overlay.Empty() || rectW <= 1.0f || rectH <= 1.0f) return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!dl) return;

    const glm::mat4 vp = proj * view;

    auto projectClipToScreen = [&](const glm::vec4& c, ImVec2& out) -> bool {
        if (c.w <= 1e-4f) return false;
        const float invW = 1.0f / c.w;
        const float ndcX = c.x * invW;
        const float ndcY = c.y * invW;
        out.x = rectX + (ndcX * 0.5f + 0.5f) * rectW;
        out.y = rectY + (0.5f - ndcY * 0.5f) * rectH;
        return true;
    };

    auto drawClippedSegment = [&](const glm::vec3& a, const glm::vec3& b, ImU32 col, float thickness) {
        glm::vec4 ca = vp * glm::vec4(a, 1.0f);
        glm::vec4 cb = vp * glm::vec4(b, 1.0f);
        constexpr float kNearW = 0.05f;
        if (ca.w <= kNearW && cb.w <= kNearW) return;
        if (ca.w <= kNearW) {
            const float t = (kNearW - ca.w) / (cb.w - ca.w);
            ca = glm::mix(ca, cb, t);
        } else if (cb.w <= kNearW) {
            const float t = (kNearW - cb.w) / (ca.w - cb.w);
            cb = glm::mix(cb, ca, t);
        }
        ImVec2 sa, sb;
        if (projectClipToScreen(ca, sa) && projectClipToScreen(cb, sb)) {
            dl->AddLine(sa, sb, col, thickness);
        }
    };

    auto toCol = [](const float rgba[4], float alphaOverride = -1.0f) -> ImU32 {
        const float a = (alphaOverride >= 0.0f) ? alphaOverride : rgba[3];
        return ImGui::ColorConvertFloat4ToU32(ImVec4(rgba[0], rgba[1], rgba[2], std::clamp(a, 0.0f, 1.0f)));
    };

    dl->PushClipRect(ImVec2(rectX, rectY), ImVec2(rectX + rectW, rectY + rectH), true);

    static constexpr int kBoxEdges[12][2] = {
        {0,1},{1,2},{2,3},{3,0}, // bottom
        {4,5},{5,6},{6,7},{7,4}, // top
        {0,4},{1,5},{2,6},{3,7}  // verticals
    };
    static constexpr int kBoxFaces[6][4] = {
        {0,1,2,3}, {4,5,6,7},
        {0,1,5,4}, {2,3,7,6},
        {1,2,6,5}, {3,0,4,7}
    };

    for (const editor::WireBox3D& box : overlay.boxes) {
        const glm::vec3 corners[8] = {
            { box.min[0], box.min[1], box.min[2] },
            { box.max[0], box.min[1], box.min[2] },
            { box.max[0], box.min[1], box.max[2] },
            { box.min[0], box.min[1], box.max[2] },
            { box.min[0], box.max[1], box.min[2] },
            { box.max[0], box.max[1], box.min[2] },
            { box.max[0], box.max[1], box.max[2] },
            { box.min[0], box.max[1], box.max[2] },
        };

        if (box.fillAlpha > 0.005f) {
            glm::vec4 cc[8];
            ImVec2    sc[8];
            bool      ok[8];
            for (int k = 0; k < 8; ++k) {
                cc[k] = vp * glm::vec4(corners[k], 1.0f);
                ok[k] = (cc[k].w > 0.05f) && projectClipToScreen(cc[k], sc[k]);
            }
            const ImU32 fillCol = toCol(box.color, box.fillAlpha);
            for (int f = 0; f < 6; ++f) {
                const int i0 = kBoxFaces[f][0], i1 = kBoxFaces[f][1],
                          i2 = kBoxFaces[f][2], i3 = kBoxFaces[f][3];
                if (ok[i0] && ok[i1] && ok[i2] && ok[i3]) {
                    dl->AddQuadFilled(sc[i0], sc[i1], sc[i2], sc[i3], fillCol);
                }
            }
        }

        const ImU32 edgeCol = toCol(box.color);
        for (int e = 0; e < 12; ++e) {
            drawClippedSegment(corners[kBoxEdges[e][0]], corners[kBoxEdges[e][1]], edgeCol, box.thickness);
        }

        if (!box.label.empty()) {
            const glm::vec3 topCenter(
                0.5f * (box.min[0] + box.max[0]),
                box.max[1] + 1.5f,
                0.5f * (box.min[2] + box.max[2]));
            const glm::vec4 c = vp * glm::vec4(topCenter, 1.0f);
            ImVec2 s;
            if (c.w > 0.05f && projectClipToScreen(c, s)) {
                const ImVec2 ts = ImGui::CalcTextSize(box.label.c_str());
                const ImVec2 p0(s.x - ts.x * 0.5f - 4.0f, s.y - ts.y - 2.0f);
                const ImVec2 p1(s.x + ts.x * 0.5f + 4.0f, s.y + 2.0f);
                dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 22, 200), 3.0f);
                dl->AddRect(p0, p1, edgeCol, 3.0f);
                dl->AddText(ImVec2(p0.x + 4.0f, p0.y + 1.0f), edgeCol, box.label.c_str());
            }
        }
    }

    for (const editor::Line3D& line : overlay.lines) {
        drawClippedSegment(
            glm::vec3(line.a[0], line.a[1], line.a[2]),
            glm::vec3(line.b[0], line.b[1], line.b[2]),
            toCol(line.color), line.thickness);
    }

    for (const editor::Label3D& lbl : overlay.labels) {
        if (lbl.text.empty()) continue;
        const glm::vec4 c = vp * glm::vec4(lbl.pos[0], lbl.pos[1], lbl.pos[2], 1.0f);
        ImVec2 s;
        if (c.w > 0.05f && projectClipToScreen(c, s)) {
            const ImU32 col = toCol(lbl.color);
            const ImVec2 ts = ImGui::CalcTextSize(lbl.text.c_str());
            const ImVec2 p0(s.x - ts.x * 0.5f - 5.0f, s.y - ts.y * 0.5f - 2.0f);
            const ImVec2 p1(s.x + ts.x * 0.5f + 5.0f, s.y + ts.y * 0.5f + 2.0f);
            dl->AddRectFilled(p0, p1, IM_COL32(14, 16, 22, 215), 3.0f);
            dl->AddRect(p0, p1, col, 3.0f);
            dl->AddText(ImVec2(p0.x + 5.0f, p0.y + 2.0f), col, lbl.text.c_str());
        }
    }

    dl->PopClipRect();
}
