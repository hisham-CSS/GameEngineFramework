#include "ConsolePanel.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <unordered_map>

namespace {

    ImVec4 levelColor(MyCoreEngine::LogLevel lvl) {
        using L = MyCoreEngine::LogLevel;
        switch (lvl) {
        case L::Trace: return ImVec4(0.55f, 0.58f, 0.62f, 1.0f);
        case L::Debug: return ImVec4(0.68f, 0.78f, 0.88f, 1.0f);
        case L::Info:  return ImVec4(0.92f, 0.93f, 0.95f, 1.0f);
        case L::Warn:  return ImVec4(0.98f, 0.78f, 0.25f, 1.0f);
        case L::Error: return ImVec4(0.96f, 0.36f, 0.36f, 1.0f);
        case L::Fatal: return ImVec4(1.00f, 0.20f, 0.55f, 1.0f);
        }
        return ImVec4(1.f, 1.f, 1.f, 1.f);
    }

    bool icontains(const std::string& hay, const char* needle) {
        if (!needle || needle[0] == '\0') return true;
        std::string h = hay;
        std::string n = needle;
        std::transform(h.begin(), h.end(), h.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::transform(n.begin(), n.end(), n.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return h.find(n) != std::string::npos;
    }

} // namespace

ConsolePanel::Actions ConsolePanel::Draw(entt::registry& reg, bool* pOpen) {
    Actions actions;
    if (!ImGui::Begin("Console", pOpen)) {
        ImGui::End();
        return actions;
    }

    auto& logSys = MyCoreEngine::LogSystem::Instance();
    const auto entries = logSys.Snapshot(0);

    std::size_t nInfo = 0, nWarn = 0, nErr = 0, nDbg = 0;
    for (const auto& e : entries) {
        using L = MyCoreEngine::LogLevel;
        switch (e.level) {
        case L::Trace:
        case L::Debug: ++nDbg;  break;
        case L::Info:  ++nInfo; break;
        case L::Warn:  ++nWarn; break;
        case L::Error:
        case L::Fatal: ++nErr;  break;
        }
    }

    // Toolbar
    if (ImGui::Button("Clear")) {
        logSys.Clear();
        selectedSeq_ = 0;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Collapse", &collapse_);
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &autoScroll_);
    ImGui::SameLine();

    auto levelToggle = [](const char* label, std::size_t count, bool& flag, ImVec4 col) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s (%zu)", label, count);
        ImGui::PushStyleColor(ImGuiCol_Text, flag ? col : ImVec4(0.45f, 0.45f, 0.48f, 1.0f));
        if (ImGui::SmallButton(buf)) flag = !flag;
        ImGui::PopStyleColor();
    };

    levelToggle("Info", nInfo, showInfo_, levelColor(MyCoreEngine::LogLevel::Info));
    ImGui::SameLine();
    levelToggle("Warn", nWarn, showWarn_, levelColor(MyCoreEngine::LogLevel::Warn));
    ImGui::SameLine();
    levelToggle("Err", nErr, showError_, levelColor(MyCoreEngine::LogLevel::Error));
    ImGui::SameLine();
    levelToggle("Dbg", nDbg, showDebug_, levelColor(MyCoreEngine::LogLevel::Debug));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(160.0f);
    ImGui::InputTextWithHint("##console_filter", "Filter...", filterBuf_, sizeof(filterBuf_));

    ImGui::Separator();

    // Build filtered (and optionally collapsed) display list
    struct Row {
        MyCoreEngine::LogEntry entry;
        int count = 1;
    };
    std::vector<Row> rows;
    rows.reserve(entries.size());
    std::unordered_map<std::string, std::size_t> collapseIndex;

    auto passes = [&](const MyCoreEngine::LogEntry& e) {
        using L = MyCoreEngine::LogLevel;
        switch (e.level) {
        case L::Trace: if (!showTrace_) return false; break;
        case L::Debug: if (!showDebug_) return false; break;
        case L::Info:  if (!showInfo_)  return false; break;
        case L::Warn:  if (!showWarn_)  return false; break;
        case L::Error:
        case L::Fatal: if (!showError_) return false; break;
        }
        if (filterBuf_[0] != '\0') {
            if (!icontains(e.message, filterBuf_) && !icontains(e.category, filterBuf_)) {
                return false;
            }
        }
        return true;
    };

    for (const auto& e : entries) {
        if (!passes(e)) continue;
        if (collapse_) {
            std::string key = std::to_string(static_cast<int>(e.level)) + "|" + e.category + "|" + e.message;
            auto it = collapseIndex.find(key);
            if (it != collapseIndex.end()) {
                rows[it->second].count++;
                rows[it->second].entry = e; // keep most recent seq/timestamp
                continue;
            }
            collapseIndex.emplace(std::move(key), rows.size());
        }
        rows.push_back(Row{ e, 1 });
    }

    const float footerH = ImGui::GetFrameHeightWithSpacing() * 2.2f;
    if (ImGui::BeginChild("##console_scroll", ImVec2(0, -footerH), false,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        for (const auto& row : rows) {
            const auto& e = row.entry;
            ImGui::PushID(static_cast<int>(e.seq));
            const bool selected = (selectedSeq_ == e.seq);
            char lineBuf[512];
            if (collapse_ && row.count > 1) {
                std::snprintf(lineBuf, sizeof(lineBuf), "[%.2f][%s][%s] (x%d) %s",
                              e.timestampSec, MyCoreEngine::LogLevelName(e.level),
                              e.category.c_str(), row.count, e.message.c_str());
            } else {
                std::snprintf(lineBuf, sizeof(lineBuf), "[%.2f][%s][%s] %s",
                              e.timestampSec, MyCoreEngine::LogLevelName(e.level),
                              e.category.c_str(), e.message.c_str());
            }
            ImGui::PushStyleColor(ImGuiCol_Text, levelColor(e.level));
            if (ImGui::Selectable(lineBuf, selected)) {
                selectedSeq_ = e.seq;
                if (e.entityId != MyCoreEngine::LogEntry::kNoEntity) {
                    const auto ent = static_cast<entt::entity>(e.entityId);
                    if (reg.valid(ent)) {
                        actions.hasSelectEntity = true;
                        actions.selectEntity = ent;
                    }
                }
            }
            ImGui::PopStyleColor();
            ImGui::PopID();
        }

        const uint64_t latest = logSys.LatestSeq();
        if (autoScroll_ && latest != lastObservedSeq_) {
            ImGui::SetScrollHereY(1.0f);
        }
        lastObservedSeq_ = latest;
    }
    ImGui::EndChild();

    // Detail footer for the selected entry
    ImGui::Separator();
    const MyCoreEngine::LogEntry* sel = nullptr;
    for (const auto& row : rows) {
        if (row.entry.seq == selectedSeq_) {
            sel = &row.entry;
            break;
        }
    }
    if (sel) {
        if (ImGui::SmallButton("Copy")) {
            ImGui::SetClipboardText(sel->message.c_str());
        }
        ImGui::SameLine();
        ImGui::TextWrapped("[%s] %s", sel->category.c_str(), sel->message.c_str());
    } else {
        ImGui::TextDisabled("Select a log entry to inspect or copy.");
    }

    ImGui::End();
    return actions;
}
