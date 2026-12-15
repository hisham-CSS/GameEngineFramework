#include "Log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace MyCoreEngine {

    namespace {
        double steadySecondsNow() {
            using clock = std::chrono::steady_clock;
            return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
        }
    }

    const char* LogLevelName(LogLevel level) {
        switch (level) {
        case LogLevel::Trace: return "TRACE";
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Fatal: return "FATAL";
        }
        return "INFO";
    }

    LogSystem::LogSystem()
        : startTimeSec_(steadySecondsNow()) {}

    LogSystem& LogSystem::Instance() {
        static LogSystem instance;
        return instance;
    }

    void LogSystem::Log(LogLevel level, const char* category, const std::string& message,
                        uint32_t entityId) {
        LogEntry entry;
        std::vector<LogSinkFn> sinksCopy;
        bool writeStdio = false;

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (static_cast<uint8_t>(level) < static_cast<uint8_t>(minLevel_)) {
                return;
            }
            entry.seq = nextSeq_++;
            entry.timestampSec = std::max(0.0, steadySecondsNow() - startTimeSec_);
            entry.level = level;
            entry.category = (category && category[0] != '\0') ? category : "Engine";
            entry.message = message;
            entry.entityId = entityId;

            if (entries_.size() >= capacity_) {
                entries_.pop_front();
            }
            entries_.push_back(entry);

            writeStdio = stdioEnabled_;
            if (!sinks_.empty()) {
                sinksCopy.reserve(sinks_.size());
                for (const auto& slot : sinks_) {
                    if (slot.fn) sinksCopy.push_back(slot.fn);
                }
            }
        }

        if (writeStdio) {
            // Single fprintf call per line keeps concurrent worker logs from
            // interleaving mid-line.
            FILE* out = (level >= LogLevel::Warn) ? stderr : stdout;
            std::fprintf(out, "[%s][%s] %s\n",
                         LogLevelName(entry.level),
                         entry.category.c_str(),
                         entry.message.c_str());
        }

        for (const auto& fn : sinksCopy) {
            try {
                fn(entry);
            } catch (...) {
                // Never allow a faulty UI/user sink to break engine logging.
            }
        }
    }

    void LogSystem::SetMinLevel(LogLevel level) {
        std::lock_guard<std::mutex> lock(mutex_);
        minLevel_ = level;
    }

    LogLevel LogSystem::MinLevel() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return minLevel_;
    }

    void LogSystem::SetStdioEnabled(bool enabled) {
        std::lock_guard<std::mutex> lock(mutex_);
        stdioEnabled_ = enabled;
    }

    bool LogSystem::StdioEnabled() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return stdioEnabled_;
    }

    void LogSystem::SetCapacity(std::size_t maxEntries) {
        std::lock_guard<std::mutex> lock(mutex_);
        capacity_ = std::max<std::size_t>(1, maxEntries);
        while (entries_.size() > capacity_) {
            entries_.pop_front();
        }
    }

    std::size_t LogSystem::Capacity() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return capacity_;
    }

    uint64_t LogSystem::AddSink(LogSinkFn fn) {
        std::lock_guard<std::mutex> lock(mutex_);
        const uint64_t id = nextSinkId_++;
        sinks_.push_back(SinkSlot{ id, std::move(fn) });
        return id;
    }

    void LogSystem::RemoveSink(uint64_t sinkId) {
        std::lock_guard<std::mutex> lock(mutex_);
        sinks_.erase(std::remove_if(sinks_.begin(), sinks_.end(),
                                    [sinkId](const SinkSlot& s) { return s.id == sinkId; }),
                     sinks_.end());
    }

    std::vector<LogEntry> LogSystem::Snapshot(uint64_t sinceSeq) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<LogEntry> out;
        out.reserve(entries_.size());
        for (const auto& e : entries_) {
            if (e.seq > sinceSeq) {
                out.push_back(e);
            }
        }
        return out;
    }

    void LogSystem::Clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
    }

    std::size_t LogSystem::Size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.size();
    }

    std::size_t LogSystem::CountByLevel(LogLevel level) const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t count = 0;
        for (const auto& e : entries_) {
            if (e.level == level) ++count;
        }
        return count;
    }

    uint64_t LogSystem::LatestSeq() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return entries_.empty() ? 0 : entries_.back().seq;
    }

    void LogSystem::ResetForTest() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        sinks_.clear();
        capacity_ = kDefaultCapacity;
        minLevel_ = LogLevel::Trace;
        stdioEnabled_ = false;
        nextSeq_ = 1;
        nextSinkId_ = 1;
        startTimeSec_ = steadySecondsNow();
    }

} // namespace MyCoreEngine
