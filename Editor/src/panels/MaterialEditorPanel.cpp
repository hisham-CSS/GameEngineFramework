#include "MaterialEditorPanel.h"

#include <imgui.h>

#include <cstdio>
#include <memory>

void MaterialEditorPanel::LoadFromPath(const std::string& path) {
    std::snprintf(pathBuf_, sizeof(pathBuf_), "%s", path.c_str());
    std::string err;
    if (MyCoreEngine::MaterialAsset::Load(path, asset_, &err)) {
        status_ = "Loaded " + path;
    } else {
        status_ = "Load failed: " + err;
    }
}

bool MaterialEditorPanel::Draw(entt::registry& reg, entt::entity selected, bool* pOpen) {
    bool appliedToScene = false;
    if (!ImGui::Begin("Material Editor", pOpen)) {
        ImGui::End();
        return false;
    }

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

    const char* kShading[] = { "PBR", "Toon" };
    int sm = static_cast<int>(asset_.shadingModel);
    if (ImGui::Combo("Shading Model", &sm, kShading, IM_ARRAYSIZE(kShading))) {
        asset_.shadingModel = static_cast<MyCoreEngine::ShadingModel>(sm);
    }

    ImGui::ColorEdit3("Base Color", &asset_.baseColor.x);
    ImGui::ColorEdit3("Emissive", &asset_.emissive.x);
    ImGui::SliderFloat("Metallic", &asset_.metallic, 0.0f, 1.0f);
    ImGui::SliderFloat("Roughness", &asset_.roughness, 0.045f, 1.0f);
    ImGui::SliderFloat("AO", &asset_.ao, 0.0f, 1.0f);

    const char* kAlpha[] = { "Opaque", "Mask", "Blend" };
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

    if (ImGui::CollapsingHeader("Texture Maps")) {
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
    const bool canApply = (selected != entt::null && reg.valid(selected) &&
                           reg.all_of<ModelComponent>(selected));
    ImGui::BeginDisabled(!canApply);
    if (ImGui::Button("Apply to Selected Entity (Slot 0)")) {
        auto& ov = reg.get_or_emplace<MaterialOverrides>(selected);
        auto mat = ov.byIndex[0] ? std::make_shared<MyCoreEngine::Material>(*ov.byIndex[0])
                                 : std::make_shared<MyCoreEngine::Material>();
        asset_.ApplyScalarsTo(*mat);
        ov.byIndex[0] = std::move(mat);
        appliedToScene = true;
        status_ = "Applied material scalars to selected entity slot 0";
    }
    ImGui::EndDisabled();

    ImGui::End();
    return appliedToScene;
}
