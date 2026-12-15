#include <gtest/gtest.h>
#include "Engine.h"

#include <atomic>
#include <thread>
#include <vector>

using namespace MyCoreEngine;

namespace {
    struct LogTestGuard {
        LogTestGuard()  { LogSystem::Instance().ResetForTest(); }
        ~LogTestGuard() { LogSystem::Instance().ResetForTest(); }
    };
}

TEST(LogSystem, CapturesEntriesWithMonotonicSeqAndLevels) {
    LogTestGuard guard;
    auto& log = LogSystem::Instance();

    CSE_LOG_INFO("Core", "hello");
    CSE_LOG_WARN("Render", "low vram");
    CSE_LOG_ERROR("Script", "nil deref");

    const auto snap = log.Snapshot();
    ASSERT_EQ(snap.size(), 3u);
    EXPECT_LT(snap[0].seq, snap[1].seq);
    EXPECT_LT(snap[1].seq, snap[2].seq);
    EXPECT_EQ(snap[0].level, LogLevel::Info);
    EXPECT_EQ(snap[0].category, "Core");
    EXPECT_EQ(snap[0].message, "hello");
    EXPECT_EQ(snap[1].level, LogLevel::Warn);
    EXPECT_EQ(snap[2].level, LogLevel::Error);

    EXPECT_EQ(log.CountByLevel(LogLevel::Info), 1u);
    EXPECT_EQ(log.CountByLevel(LogLevel::Warn), 1u);
    EXPECT_EQ(log.CountByLevel(LogLevel::Error), 1u);
}

TEST(LogSystem, RingBufferEvictsOldestWhenCapacityExceeded) {
    LogTestGuard guard;
    auto& log = LogSystem::Instance();
    log.SetCapacity(3);

    for (int i = 0; i < 5; ++i) {
        log.Log(LogLevel::Info, "Test", "msg_" + std::to_string(i));
    }

    const auto snap = log.Snapshot();
    ASSERT_EQ(snap.size(), 3u);
    EXPECT_EQ(snap[0].message, "msg_2");
    EXPECT_EQ(snap[1].message, "msg_3");
    EXPECT_EQ(snap[2].message, "msg_4");
}

TEST(LogSystem, MinLevelFiltersLowerSeverityEntries) {
    LogTestGuard guard;
    auto& log = LogSystem::Instance();
    log.SetMinLevel(LogLevel::Warn);

    CSE_LOG_TRACE("A", "t");
    CSE_LOG_DEBUG("A", "d");
    CSE_LOG_INFO("A", "i");
    CSE_LOG_WARN("A", "w");
    CSE_LOG_ERROR("A", "e");

    const auto snap = log.Snapshot();
    ASSERT_EQ(snap.size(), 2u);
    EXPECT_EQ(snap[0].level, LogLevel::Warn);
    EXPECT_EQ(snap[1].level, LogLevel::Error);
}

TEST(LogSystem, CustomSinkReceivesAndCanBeRemoved) {
    LogTestGuard guard;
    auto& log = LogSystem::Instance();

    int hits = 0;
    const uint64_t sinkId = log.AddSink([&](const LogEntry& e) {
        if (e.category == "Ping") ++hits;
    });

    log.Log(LogLevel::Info, "Ping", "1");
    log.Log(LogLevel::Info, "Other", "2");
    log.RemoveSink(sinkId);
    log.Log(LogLevel::Info, "Ping", "3");

    EXPECT_EQ(hits, 1);
}

TEST(LogSystem, PreservesEntityIdAndSinceSeqFilter) {
    LogTestGuard guard;
    auto& log = LogSystem::Instance();

    CSE_LOG_ENTITY(LogLevel::Warn, "Script", 42u, "bad velocity");
    const uint64_t afterFirst = log.LatestSeq();
    CSE_LOG_INFO("Script", "recovered");

    const auto all = log.Snapshot(0);
    ASSERT_EQ(all.size(), 2u);
    EXPECT_EQ(all[0].entityId, 42u);
    EXPECT_EQ(all[1].entityId, LogEntry::kNoEntity);

    const auto delta = log.Snapshot(afterFirst);
    ASSERT_EQ(delta.size(), 1u);
    EXPECT_EQ(delta[0].message, "recovered");
}

TEST(LogSystem, ThreadSafeConcurrentLogging) {
    LogTestGuard guard;
    auto& log = LogSystem::Instance();
    log.SetCapacity(512);

    constexpr int kThreads = 4;
    constexpr int kPerThread = 50;
    std::vector<std::thread> workers;
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&, t]() {
            for (int i = 0; i < kPerThread; ++i) {
                log.Log(LogLevel::Info, "Worker", std::to_string(t) + ":" + std::to_string(i));
            }
        });
    }
    for (auto& w : workers) w.join();

    EXPECT_EQ(log.Size(), static_cast<std::size_t>(kThreads * kPerThread));
}
