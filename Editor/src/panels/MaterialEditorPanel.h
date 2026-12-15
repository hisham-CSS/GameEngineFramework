#pragma once
// Standalone Material & Shader Asset Editor (.mat files).
// Lets authors create, load, edit, and save MaterialAsset files and apply
// them directly onto the currently selected entity's MaterialOverrides.

#include "Engine.h"

#include <string>

class MaterialEditorPanel {
public:
    bool Draw(entt::registry& reg, entt::entity selected, bool* pOpen = nullptr);

    void LoadFromPath(const std::string& path);

private:
    char pathBuf_[260] = "Exported/Materials/default.mat";
    MyCoreEngine::MaterialAsset asset_{};
    std::string status_;
};
