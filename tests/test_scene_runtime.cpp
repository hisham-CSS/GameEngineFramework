#include <gtest/gtest.h>
#include "Engine.h"

#include <string>
#include <vector>

using namespace MyCoreEngine;

namespace {
    class RecordingSubsystem final : public IWorldSubsystem {
    public:
        RecordingSubsystem(std::string name, int prio, std::vector<std::string>& log)
            : name_(std::move(name)), prio_(prio), log_(log) {}

        const char* Name() const override { return name_.c_str(); }
        int Priority() const override { return prio_; }

        void OnSceneLoad(Scene&) override          { log_.push_back(name_ + ":load"); }
        void OnSceneUnload(Scene&) override        { log_.push_back(name_ + ":unload"); }
        void OnPlayStart(Scene&) override          { log_.push_back(name_ + ":start"); }
        void OnPlayStop(Scene&) override           { log_.push_back(name_ + ":stop"); }
        void OnFixedUpdate(Scene&, float) override { log_.push_back(name_ + ":fixed"); }
        void OnUpdate(Scene&, float) override      { log_.push_back(name_ + ":update"); }

    private:
        std::string name_;
        int prio_;
        std::vector<std::string>& log_;
    };
} // namespace

TEST(SceneRuntime, OrdersByPriorityAndTearsDownInReverse) {
    std::vector<std::string> log;
    SceneRuntime rt;
    // Deliberately add out of order
    rt.AddSubsystem(std::make_unique<RecordingSubsystem>("Audio", 300, log));
    rt.AddSubsystem(std::make_unique<RecordingSubsystem>("Physics", 100, log));
    rt.AddSubsystem(std::make_unique<RecordingSubsystem>("Script", 200, log));
    rt.AddSubsystem(nullptr); // safely ignored

    EXPECT_EQ(rt.Count(), 3u);
    EXPECT_NE(rt.Find("Physics"), nullptr);
    EXPECT_EQ(rt.Find("Missing"), nullptr);

    Scene scene;
    // Ticks while stopped are no-ops
    rt.FixedUpdate(scene, 0.016f);
    rt.Update(scene, 0.016f);
    EXPECT_TRUE(log.empty());

    rt.StartPlay(scene);
    rt.FixedUpdate(scene, 0.016f);
    rt.Update(scene, 0.016f);
    rt.StopPlay(scene);

    const std::vector<std::string> expected = {
        "Physics:start",  "Script:start",  "Audio:start",
        "Physics:fixed",  "Script:fixed",  "Audio:fixed",
        "Physics:update", "Script:update", "Audio:update",
        "Audio:stop",     "Script:stop",   "Physics:stop",
    };
    EXPECT_EQ(log, expected);
}

TEST(SceneRuntime, SceneSwapWhilePlayingStopsUnloadsLoadsAndRestarts) {
    std::vector<std::string> log;
    SceneRuntime rt;
    rt.AddSubsystem(std::make_unique<RecordingSubsystem>("Physics", 100, log));
    rt.AddSubsystem(std::make_unique<RecordingSubsystem>("Script", 200, log));

    Scene scene;
    rt.StartPlay(scene);
    log.clear();

    rt.NotifySceneUnload(scene);
    rt.NotifySceneLoad(scene);

    const std::vector<std::string> expected = {
        "Script:stop", "Physics:stop",
        "Script:unload", "Physics:unload",
        "Physics:load", "Script:load",
        "Physics:start", "Script:start",
    };
    EXPECT_EQ(log, expected);
}
