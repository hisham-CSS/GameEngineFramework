#pragma once
// Ordered host for IWorldSubsystem instances shared identically by Editor Play
// and the standalone Player.

#include "Core.h"
#include "WorldSubsystem.h"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Camera;

namespace MyCoreEngine {

    class Application;
    class Scene;
    class PhysicsWorld;
    class ScriptWorld;
    class AudioWorld;
    class UIWorld;

    class ENGINE_API SceneRuntime {
    public:
        SceneRuntime() = default;
        ~SceneRuntime() = default;

        SceneRuntime(const SceneRuntime&) = delete;
        SceneRuntime& operator=(const SceneRuntime&) = delete;

        // Takes ownership and maintains stable ascending Priority() order.
        // Null pointers are ignored safely.
        void AddSubsystem(std::unique_ptr<IWorldSubsystem> sys);

        IWorldSubsystem* Find(const char* name) const;
        std::size_t      Count() const { return subsystems_.size(); }

        // Scene lifecycle: Load runs in ascending Priority() order; Unload runs
        // in reverse order so higher-level systems (Scripts/Audio) tear down
        // before foundational ones (Physics).
        void NotifySceneLoad(Scene& scene);
        void NotifySceneUnload(Scene& scene);

        // Play lifecycle: StartPlay runs in ascending order; StopPlay runs in
        // reverse order. Both are idempotent.
        void StartPlay(Scene& scene);
        void StopPlay(Scene& scene);
        bool IsPlaying() const { return playing_; }

        // Per-tick dispatch (no-ops while not playing).
        void FixedUpdate(Scene& scene, float fixedDt);
        void Update(Scene& scene, float dt);

        // Wires this runtime to Application's fixed/variable ticks and
        // SceneLoader observers so a host installs everything in one call.
        void AttachToApplication(Application& app, Scene& scene);

        // Built-in non-owning adapters over the existing engine worlds so hosts
        // can adopt SceneRuntime incrementally without changing world ownership.
        static std::unique_ptr<IWorldSubsystem> MakePhysicsAdapter(PhysicsWorld& world);
        static std::unique_ptr<IWorldSubsystem> MakeScriptAdapter(ScriptWorld& world);
        static std::unique_ptr<IWorldSubsystem> MakeAudioAdapter(
            AudioWorld& world, std::function<const ::Camera&()> listenerCamFn);
        static std::unique_ptr<IWorldSubsystem> MakeUIAdapter(UIWorld& world);

    private:
        std::vector<std::unique_ptr<IWorldSubsystem>> subsystems_;
        bool playing_ = false;
    };

} // namespace MyCoreEngine
