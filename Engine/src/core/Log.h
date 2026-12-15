#pragma once
// Unified, thread-safe structured logging for Engine, Editor, Player, and Cooker.
//
// Lives inside Engine.dll so every host and subsystem shares one LogSystem
// instance across the DLL boundary. Captures messages into a bounded ring
// buffer (consumed by the Editor Console panel), forwards to registered sinks,
// and optionally mirrors to stdout/stderr as single atomic writes.

#include "Core.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace MyCoreEngine {

    enum class LogLevel : uint8_t {
        Trace = 0,
        Debug = 1,
        Info  = 2,
        Warn  = 3,
        Error = 4,
        Fatal = 5
    };

    ENGINE_API const char* LogLevelName(LogLevel level);

    struct ENGINE_API LogEntry {
        static constexpr uint32_t kNoEntity = 0xFFFFFFFFu;

        uint64_t    seq = 0;
        double      timestampSec = 0.0;
        LogLevel    level = LogLevel::Info;
        std::string category;
        std::string message;
        uint32_t    entityId = kNoEntity;
    };

    using LogSinkFn = std::function<void(const LogEntry&)>;

    class ENGINE_API LogSystem {
    public:
        static constexpr std::size_t kDefaultCapacity = 4096;

        // Shared singleton owned by Engine.dll so Editor, Player, and tests all
        // observe the exact same log stream.
        static LogSystem& Instance();

        void Log(LogLevel level, const char* category, const std::string& message,
                 uint32_t entityId = LogEntry::kNoEntity);

        void     SetMinLevel(LogLevel level);
        LogLevel MinLevel() const;

        void SetStdioEnabled(bool enabled);
        bool StdioEnabled() const;

        // Resizes the retained ring buffer (clamped to >= 1) and evicts oldest
        // entries immediately if the current count exceeds the new cap.
        void        SetCapacity(std::size_t maxEntries);
        std::size_t Capacity() const;

        // Sinks are invoked outside the internal lock so a sink may safely
        // query LogSystem or emit diagnostics without deadlocking.
        uint64_t AddSink(LogSinkFn fn);
        void     RemoveSink(uint64_t sinkId);

        // Returns entries with seq > sinceSeq in chronological order.
        std::vector<LogEntry> Snapshot(uint64_t sinceSeq = 0) const;

        void        Clear();
        std::size_t Size() const;
        std::size_t CountByLevel(LogLevel level) const;
        uint64_t    LatestSeq() const;

        // Clears entries, removes custom sinks, and restores default capacity
        // and min-level. Intended for unit tests.
        void ResetForTest();

    private:
        LogSystem();

        struct SinkSlot {
            uint64_t  id = 0;
            LogSinkFn fn;
        };

        mutable std::mutex     mutex_;
        std::deque<LogEntry>   entries_;
        std::vector<SinkSlot>  sinks_;
        std::size_t            capacity_ = kDefaultCapacity;
        LogLevel               minLevel_ = LogLevel::Trace;
        bool                   stdioEnabled_ = true;
        uint64_t               nextSeq_ = 1;
        uint64_t               nextSinkId_ = 1;
        double                 startTimeSec_ = 0.0;
    };

} // namespace MyCoreEngine

#define CSE_LOG_TRACE(cat, msg) ::MyCoreEngine::LogSystem::Instance().Log(::MyCoreEngine::LogLevel::Trace, (cat), (msg))
#define CSE_LOG_DEBUG(cat, msg) ::MyCoreEngine::LogSystem::Instance().Log(::MyCoreEngine::LogLevel::Debug, (cat), (msg))
#define CSE_LOG_INFO(cat, msg)  ::MyCoreEngine::LogSystem::Instance().Log(::MyCoreEngine::LogLevel::Info,  (cat), (msg))
#define CSE_LOG_WARN(cat, msg)  ::MyCoreEngine::LogSystem::Instance().Log(::MyCoreEngine::LogLevel::Warn,  (cat), (msg))
#define CSE_LOG_ERROR(cat, msg) ::MyCoreEngine::LogSystem::Instance().Log(::MyCoreEngine::LogLevel::Error, (cat), (msg))
#define CSE_LOG_FATAL(cat, msg) ::MyCoreEngine::LogSystem::Instance().Log(::MyCoreEngine::LogLevel::Fatal, (cat), (msg))
#define CSE_LOG_ENTITY(lvl, cat, ent, msg) \
    ::MyCoreEngine::LogSystem::Instance().Log((lvl), (cat), (msg), static_cast<uint32_t>(ent))
