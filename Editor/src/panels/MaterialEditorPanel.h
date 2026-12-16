#pragma once
// Unified Cross-Renderer Material & Shader Asset Editor (.mat files).
// Lets authors create, inspect, copy from an entity, edit, save, and apply
// MaterialAsset files across BOTH OpenGL and Vulkan RT seamlessly.

#include "Engine.h"

#include <string>

class MaterialEditorPanel {
public:
    bool Draw(entt::registry& reg, entt::entity selected, bool* pOpen = nullptr);

    void LoadFromPath(const std::string& path);
    void LoadFromMaterial(const MyCoreEngine::Material& mat, const std::string& label = "Material");

private:
    char pathBuf_[260] = "Exported/Materials/default.mat";
    MyCoreEngine::MaterialAsset asset_{};
    int targetSlotChoice_ = -1; // -1 = All Used Slots, >= 0 = specific model material index
    std::string status_;
};
