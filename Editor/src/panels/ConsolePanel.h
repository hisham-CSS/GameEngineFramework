#pragma once
// Unity-style Editor Console panel backed by MyCoreEngine::LogSystem.
// Supports severity toggles with live counts, text search, duplicate collapse,
// auto-scroll, copy-to-clipboard, and clicking an entity-tagged entry to select
// it in the editor.

#include "Engine.h"

#include <cstdint>
#include <string>
#include <vector>

class ConsolePanel {
public:
    struct Actions {
        bool hasSelectEntity = false;
        entt::entity selectEntity = entt::null;
    };

    Actions Draw(entt::registry& reg, bool* pOpen = nullptr);

private:
    bool showTrace_   = false;
    bool showDebug_   = true;
    bool showInfo_    = true;
    bool showWarn_    = true;
    bool showError_   = true;
    bool collapse_    = false;
    bool autoScroll_  = true;
    char filterBuf_[128] = "";

    uint64_t lastObservedSeq_ = 0;
    uint64_t selectedSeq_     = 0;
};
