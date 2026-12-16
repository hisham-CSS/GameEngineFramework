#include "MaterialEditorPanel.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
    std::vector<size_t> collectUsedMaterialSlots(const MyCoreEngine::Model* model) {
        std::vector<size_t> slots;
        if (!model) return slots;
        const size_t nMats = model->Materials().size();
        std::vector<bool> used(nMats, false);
        for (const auto& mesh : model->Meshes()) {
            const size_t s = mesh.MaterialIndex();
            if (s < used.size()) used[s] = true;
        }
        for (size_t i = 0; i < used.size(); ++i) {
            if (used[i]) slots.push_back(i);
        }
        if (slots.empty() && nMats > 0) slots.push_back(0);
        return slots;
    }
} // namespace

void MaterialEditorPanel::LoadFromPath(const std::string& path) {
    std::snprintf(pathBuf_, sizeof(pathBuf_), "%s", path.c_str());
    std::string err;
    if (MyCoreEngine::MaterialAsset::Load(path, asset_, &err)) {
        status_ = "Loaded " + path;
    } else {
        status_ = "Load failed: " + err;
    }
}

void MaterialEditorPanel::LoadFromMaterial(const MyCoreEngine::Material& mat, const std::string& label) {
    asset_ = MyCoreEngine::MaterialAsset::FromMaterial(mat, label);
    status_ = "Copied material from " + label;
}

bool MaterialEditorPanel::Draw(entt::registry& reg, entt::entity selected, bool* pOpen) {
    bool appliedToScene = false;
    if (!ImGui::Begin("Material Editor", pOpen)) {
        ImGui::End();
        return false;
    }

    ImGui::TextDisabled("Unified Material Workflow (applies live to OpenGL & Vulkan RT)");
    ImGui::InputText("Asset Path", pathBuf_, sizeof(pathBuf_));
    if (ImGui::Button("Load")) {
        LoadFromPath(pathBuf_);
    }
    ImGui::SameLine();
    if (ImGui::Button("Save")) {
        if (MyCoreEngine::MaterialAsset::Save(asset_, pathBuf_)) {
            status_ = std::string("Saved ") + pathBuf_;
        } else {
            status_ = std::string("Save failed: ") + pathBuf_;
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("New")) {
        asset_ = MyCoreEngine::MaterialAsset{};
        status_ = "Reset to default PBR material";
    }

    const bool hasEntityModel = (selected != entt::null && reg.valid(selected) &&
                                 reg.all_of<ModelComponent>(selected) &&
                                 reg.get<ModelComponent>(selected).model != nullptr);
    std::vector<size_t> usedSlots;
    if (hasEntityModel) {
        usedSlots = collectUsedMaterialSlots(reg.get<ModelComponent>(selected).model.get());
    }

    ImGui::SameLine();
    ImGui::BeginDisabled(!hasEntityModel || usedSlots.empty());
    if (ImGui::Button("Copy From Selected")) {
        const auto* model = reg.get<ModelComponent>(selected).model.get();
        const size_t srcSlot = (targetSlotChoice_ >= 0 &&
                                std::find(usedSlots.begin(), usedSlots.end(), static_cast<size_t>(targetSlotChoice_)) != usedSlots.end())
                                   ? static_cast<size_t>(targetSlotChoice_)
                                   : usedSlots.front();
        const MyCoreEngine::Material* srcMat = nullptr;
        if (auto* ov = reg.try_get<MaterialOverrides>(selected)) {
            auto it = ov->byIndex.find(srcSlot);
            if (it != ov->byIndex.end() && it->second) srcMat = it->second.get();
        }
        if (!srcMat && srcSlot < model->Materials().size() && model->Materials()[srcSlot]) {
            srcMat = model->Materials()[srcSlot].get();
        }
        if (srcMat) {
            LoadFromMaterial(*srcMat, "Slot " + std::to_string(srcSlot));
        }
    }
    ImGui::EndDisabled();

    if (!status_.empty()) {
        ImGui::TextDisabled("%s", status_.c_str());
    }
    ImGui::Separator();

    char nameBuf[128];
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", asset_.name.c_str());
    if (ImGui::InputText("Name", nameBuf, sizeof(nameBuf))) asset_.name = nameBuf;

    char shaderBuf[260];
    std::snprintf(shaderBuf, sizeof(shaderBuf), "%s", asset_.shaderPath.c_str());
    if (ImGui::InputText("Shader (.slang/.glsl)", shaderBuf, sizeof(shaderBuf))) {
        asset_.shaderPath = shaderBuf;
    }

    const char* kShading[] = { "PBR", "Toon (cel)" };
    int sm = static_cast<int>(asset_.shadingModel);
    if (ImGui::Combo("Shading Model", &sm, kShading, IM_ARRAYSIZE(kShading))) {
        asset_.shadingModel = static_cast<MyCoreEngine::ShadingModel>(sm);
    }

    ImGui::ColorEdit3("Base Color", &asset_.baseColor.x);
    ImGui::ColorEdit3("Emissive", &asset_.emissive.x);
    ImGui::SliderFloat("Metallic", &asset_.metallic, 0.0f, 1.0f);
    ImGui::SliderFloat("Roughness", &asset_.roughness, 0.045f, 1.0f);
    ImGui::SliderFloat("AO", &asset_.ao, 0.0f, 1.0f);

    const char* kAlpha[] = { "Opaque", "Mask (cutout)", "Blend" };
    int am = static_cast<int>(asset_.alphaMode);
    if (ImGui::Combo("Alpha Mode", &am, kAlpha, IM_ARRAYSIZE(kAlpha))) {
        asset_.alphaMode = static_cast<MyCoreEngine::AlphaMode>(am);
    }
    if (asset_.alphaMode == MyCoreEngine::AlphaMode::Blend) {
        ImGui::SliderFloat("Opacity", &asset_.opacity, 0.0f, 1.0f);
    } else if (asset_.alphaMode == MyCoreEngine::AlphaMode::Mask) {
        ImGui::SliderFloat("Alpha Cutoff", &asset_.alphaCutoff, 0.0f, 1.0f);
    }
    ImGui::Checkbox("Double Sided", &asset_.doubleSided);

    if (asset_.shadingModel == MyCoreEngine::ShadingModel::Toon) {
        ImGui::Separator();
        ImGui::SliderInt("Toon Bands", &asset_.toonBands, 2, 8);
        ImGui::SliderFloat("Toon Specular", &asset_.toonSpecStrength, 0.0f, 1.0f);
        ImGui::SliderFloat("Toon Spec Size", &asset_.toonSpecSize, 0.0f, 1.0f);
        ImGui::SliderFloat("Toon Rim", &asset_.toonRimStrength, 0.0f, 1.0f);
    }

    if (ImGui::CollapsingHeader("Texture Maps", ImGuiTreeNodeFlags_DefaultOpen)) {
        auto editSlot = [](const char* label, std::string& val) {
            char buf[260];
            std::snprintf(buf, sizeof(buf), "%s", val.c_str());
            if (ImGui::InputText(label, buf, sizeof(buf))) val = buf;
        };
        editSlot("Albedo",    asset_.albedoMap);
        editSlot("Normal",    asset_.normalMap);
        editSlot("Metallic",  asset_.metallicMap);
        editSlot("Roughness", asset_.roughnessMap);
        editSlot("AO",        asset_.aoMap);
        editSlot("Emissive",  asset_.emissiveMap);
    }

    ImGui::Separator();
    if (hasEntityModel && !usedSlots.empty()) {
        std::string preview = (targetSlotChoice_ < 0)
            ? ("All Used Slots (" + std::to_string(usedSlots.size()) + ")")
            : ("Slot " + std::to_string(targetSlotChoice_));
        if (ImGui::BeginCombo("Target Slot", preview.c_str())) {
            if (ImGui::Selectable("All Used Slots", targetSlotChoice_ < 0)) {
                targetSlotChoice_ = -1;
            }
            int shown = 0;
            for (size_t slot : usedSlots) {
                ++shown;
                std::string lbl = "Material " + std::to_string(shown) + " (slot " + std::to_string(slot) + ")";
                if (ImGui::Selectable(lbl.c_str(), targetSlotChoice_ == static_cast<int>(slot))) {
                    targetSlotChoice_ = static_cast<int>(slot);
                }
            }
            ImGui::EndCombo();
        }
    }

    ImGui::BeginDisabled(!hasEntityModel || usedSlots.empty());
    if (ImGui::Button("Apply to Selected Entity")) {
        const auto* model = reg.get<ModelComponent>(selected).model.get();
        auto& ov = reg.get_or_emplace<MaterialOverrides>(selected);

        auto applyToSlot = [&](size_t slot) {
            std::shared_ptr<MyCoreEngine::Material> mat;
            if (ov.byIndex[slot]) {
                mat = std::make_shared<MyCoreEngine::Material>(*ov.byIndex[slot]);
            } else if (slot < model->Materials().size() && model->Materials()[slot]) {
                mat = std::make_shared<MyCoreEngine::Material>(*model->Materials()[slot]);
            } else {
                mat = std::make_shared<MyCoreEngine::Material>();
            }
            asset_.ApplyScalarsTo(*mat);
            ov.byIndex[slot] = std::move(mat);
        };

        if (targetSlotChoice_ < 0) {
            for (size_t slot : usedSlots) applyToSlot(slot);
            status_ = "Applied '" + asset_.name + "' to " + std::to_string(usedSlots.size()) + " slot(s)";
        } else {
            applyToSlot(static_cast<size_t>(targetSlotChoice_));
            status_ = "Applied '" + asset_.name + "' to slot " + std::to_string(targetSlotChoice_);
        }
        appliedToScene = true;
    }
    ImGui::EndDisabled();

    ImGui::End();
    return appliedToScene;
}
