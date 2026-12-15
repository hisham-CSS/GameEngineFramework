#include "SceneRuntime.h"

#include "Application.h"
#include "Scene.h"
#include "SceneLoader.h"
#include "../physics/PhysicsWorld.h"
#include "../script/ScriptWorld.h"
#include "../audio/AudioWorld.h"
#include "../ui/UIWorld.h"

#include <algorithm>
#include <cstring>

namespace MyCoreEngine {

    void SceneRuntime::AddSubsystem(std::unique_ptr<IWorldSubsystem> sys) {
        if (!sys) return;
        const int prio = sys->Priority();
        auto it = std::upper_bound(
            subsystems_.begin(), subsystems_.end(), prio,
            [](int p, const std::unique_ptr<IWorldSubsystem>& existing) {
                return p < existing->Priority();
            });
        subsystems_.insert(it, std::move(sys));
    }

    IWorldSubsystem* SceneRuntime::Find(const char* name) const {
        if (!name) return nullptr;
        for (const auto& s : subsystems_) {
            if (s && s->Name() && std::strcmp(s->Name(), name) == 0) {
                return s.get();
            }
        }
        return nullptr;
    }

    void SceneRuntime::NotifySceneLoad(Scene& scene) {
        for (auto& s : subsystems_) {
            s->OnSceneLoad(scene);
        }
        if (playing_) {
            for (auto& s : subsystems_) {
                s->OnPlayStart(scene);
            }
        }
    }

    void SceneRuntime::NotifySceneUnload(Scene& scene) {
        if (playing_) {
            for (auto it = subsystems_.rbegin(); it != subsystems_.rend(); ++it) {
                (*it)->OnPlayStop(scene);
            }
        }
        for (auto it = subsystems_.rbegin(); it != subsystems_.rend(); ++it) {
            (*it)->OnSceneUnload(scene);
        }
    }

    void SceneRuntime::StartPlay(Scene& scene) {
        if (playing_) return;
        playing_ = true;
        for (auto& s : subsystems_) {
            s->OnPlayStart(scene);
        }
    }

    void SceneRuntime::StopPlay(Scene& scene) {
        if (!playing_) return;
        for (auto it = subsystems_.rbegin(); it != subsystems_.rend(); ++it) {
            (*it)->OnPlayStop(scene);
        }
        playing_ = false;
    }

    void SceneRuntime::FixedUpdate(Scene& scene, float fixedDt) {
        if (!playing_) return;
        for (auto& s : subsystems_) {
            s->OnFixedUpdate(scene, fixedDt);
        }
    }

    void SceneRuntime::Update(Scene& scene, float dt) {
        if (!playing_) return;
        for (auto& s : subsystems_) {
            s->OnUpdate(scene, dt);
        }
    }

    void SceneRuntime::AttachToApplication(Application& app, Scene& scene) {
        if (SceneLoader* loader = app.sceneLoader()) {
            loader->AddObserver(
                [this](Scene& s) { NotifySceneUnload(s); },
                [this](Scene& s) { NotifySceneLoad(s); });
        }
        app.AddFixedUpdate([this, &scene](float fixedDt) {
            FixedUpdate(scene, fixedDt);
        });
        app.AddUpdate([this, &scene](float dt) {
            Update(scene, dt);
        });
    }

    // ---- Built-in adapters ------------------------------------------------

    namespace {
        class PhysicsSubsystemAdapter final : public IWorldSubsystem {
        public:
            explicit PhysicsSubsystemAdapter(PhysicsWorld& w) : world_(w) {}
            const char* Name() const override { return "Physics"; }
            int Priority() const override { return SubsystemPriority::kPhysics; }
            void OnPlayStart(Scene& s) override { world_.Rebuild(s.registry); }
            void OnPlayStop(Scene&) override    { world_.Clear(); }
            void OnSceneUnload(Scene&) override { world_.Clear(); }
            void OnFixedUpdate(Scene& s, float dt) override { world_.Step(s.registry, dt); }
        private:
            PhysicsWorld& world_;
        };

        class ScriptSubsystemAdapter final : public IWorldSubsystem {
        public:
            explicit ScriptSubsystemAdapter(ScriptWorld& w) : world_(w) {}
            const char* Name() const override { return "Scripting"; }
            int Priority() const override { return SubsystemPriority::kScripting; }
            void OnPlayStart(Scene& s) override {
                world_.Rebuild(s.registry);
                world_.Start(s.registry);
            }
            void OnPlayStop(Scene&) override    { world_.Clear(); }
            void OnSceneUnload(Scene&) override { world_.Clear(); }
            void OnFixedUpdate(Scene& s, float dt) override { world_.FixedUpdate(s.registry, dt); }
            void OnUpdate(Scene& s, float dt) override      { world_.Update(s.registry, dt); }
        private:
            ScriptWorld& world_;
        };

        class AudioSubsystemAdapter final : public IWorldSubsystem {
        public:
            AudioSubsystemAdapter(AudioWorld& w, std::function<const ::Camera&()> camFn)
                : world_(w), camFn_(std::move(camFn)) {}
            const char* Name() const override { return "Audio"; }
            int Priority() const override { return SubsystemPriority::kAudio; }
            void OnPlayStart(Scene& s) override { world_.Start(s.registry); }
            void OnPlayStop(Scene&) override    { world_.Clear(); }
            void OnSceneUnload(Scene&) override { world_.Clear(); }
            void OnUpdate(Scene& s, float) override {
                if (camFn_) world_.Update(s.registry, camFn_());
            }
        private:
            AudioWorld& world_;
            std::function<const ::Camera&()> camFn_;
        };

        class UISubsystemAdapter final : public IWorldSubsystem {
        public:
            explicit UISubsystemAdapter(UIWorld& w) : world_(w) {}
            const char* Name() const override { return "UI"; }
            int Priority() const override { return SubsystemPriority::kUI; }
            void OnSceneUnload(Scene&) override { world_.Clear(); }
        private:
            UIWorld& world_;
        };
    } // namespace

    std::unique_ptr<IWorldSubsystem> SceneRuntime::MakePhysicsAdapter(PhysicsWorld& world) {
        return std::make_unique<PhysicsSubsystemAdapter>(world);
    }

    std::unique_ptr<IWorldSubsystem> SceneRuntime::MakeScriptAdapter(ScriptWorld& world) {
        return std::make_unique<ScriptSubsystemAdapter>(world);
    }

    std::unique_ptr<IWorldSubsystem> SceneRuntime::MakeAudioAdapter(
        AudioWorld& world, std::function<const ::Camera&()> listenerCamFn) {
        return std::make_unique<AudioSubsystemAdapter>(world, std::move(listenerCamFn));
    }

    std::unique_ptr<IWorldSubsystem> SceneRuntime::MakeUIAdapter(UIWorld& world) {
        return std::make_unique<UISubsystemAdapter>(world);
    }

} // namespace MyCoreEngine
