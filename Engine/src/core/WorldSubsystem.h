#pragma once
// Unified lifecycle seam for ECS runtime subsystems (Physics, Scripting, Audio,
// UI, Animation, future Particles/Navigation).
//
// Installing subsystems through SceneRuntime rather than per-host ad-hoc hooks
// guarantees that Editor Play mode and the standalone Player run the exact same
// ordered tick and scene-swap lifecycle with zero drift.

#include "Core.h"

namespace MyCoreEngine {

    class Scene;

    namespace SubsystemPriority {
        constexpr int kPhysics   = 100;
        constexpr int kScripting = 200;
        constexpr int kAudio     = 300;
        constexpr int kUI        = 400;
        constexpr int kDefault   = 500;
    }

    class ENGINE_API IWorldSubsystem {
    public:
        virtual ~IWorldSubsystem() = default;

        virtual const char* Name() const = 0;

        // Lower numbers start/tick earlier and stop/unload later (reverse order
        // teardown preserves dependency invariants: Scripts stop before Physics).
        virtual int Priority() const { return SubsystemPriority::kDefault; }

        virtual void OnSceneLoad(Scene&) {}
        virtual void OnSceneUnload(Scene&) {}

        virtual void OnPlayStart(Scene&) {}
        virtual void OnPlayStop(Scene&) {}

        virtual void OnFixedUpdate(Scene&, float /*fixedDt*/) {}
        virtual void OnUpdate(Scene&, float /*dt*/) {}
    };

} // namespace MyCoreEngine
