#include <algorithm>
#include "ScriptWorld.h"

#include "../assets/VFS.h"
#include "../core/Components.h"
#include "../core/InputMap.h"
#include "../core/Log.h"
#include "../core/PathSandbox.h"
#include "../core/Prefab.h"
#include "../core/Reflection.h"
#include "../core/Scene.h"
#include "../physics/PhysicsWorld.h"
#include "ScriptBackendRegistry.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace MyCoreEngine {

    namespace {
        inline ScriptEntity toScript(entt::entity e) {
            // Normalize the null handle to the script-side sentinel so a
            // missing entity never arrives as a plausible non-zero handle.
            if (e == entt::null) return kInvalidScriptEntity;
            return static_cast<ScriptEntity>(entt::to_integral(e));
        }
        // Round-trips the FULL handle including entt's version bits, so a
        // script holding an id across frames sees it correctly go invalid
        // when the entity is destroyed and the index is recycled.
        inline entt::entity fromScript(ScriptEntity s) {
            if (s == kInvalidScriptEntity) return entt::null;
            return static_cast<entt::entity>(static_cast<entt::id_type>(s));
        }
    } // namespace

    // ---------------------------------------------------------------------
    // EngineHost: the capability surface handed to every backend.
    // ---------------------------------------------------------------------
    class ScriptWorld::EngineHost final : public IScriptHost {
    public:
        entt::registry* reg = nullptr;
        Scene*          scene = nullptr;
        AssetManager*   assets = nullptr;
        PhysicsWorld*   physics = nullptr;
        // Non-const: consumePressed() clears the latch it reports, which is
        // what makes a press fire exactly once from the fixed tick.
        InputMap*       input = nullptr;
        std::vector<std::string>* messages = nullptr;
        float time = 0.f;
        mutable std::unordered_set<std::string> warned; // warn-once keys

        void log(ScriptEntity self, const char* level, const char* message) override {
            const char* who = getName(self);
            std::string body = std::string(who ? who : "<entity>") + ": " + (message ? message : "");
            std::string line = std::string("[script:") + (level ? level : "info") + "] " + body;
            if (messages) messages->push_back(line);
            LogLevel lvl = LogLevel::Info;
            if (level) {
                const std::string ls(level);
                if (ls == "warn" || ls == "warning") lvl = LogLevel::Warn;
                else if (ls == "error")              lvl = LogLevel::Error;
                else if (ls == "fatal")              lvl = LogLevel::Fatal;
                else if (ls == "debug")              lvl = LogLevel::Debug;
                else if (ls == "trace")              lvl = LogLevel::Trace;
            }
            const entt::entity ent = fromScript(self);
            const uint32_t entId = (ent == entt::null)
                ? LogEntry::kNoEntity
                : static_cast<uint32_t>(entt::to_integral(ent));
            LogSystem::Instance().Log(lvl, "Script", body, entId);
        }

        // Every accessor tolerates a stale handle: scripts keep entity ids
        // across frames and the referenced object may have been destroyed.
        Transform* xf(ScriptEntity e) const {
            if (!reg) return nullptr;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return nullptr;
            return reg->try_get<Transform>(h);
        }

        bool isValid(ScriptEntity e) const override {
            const entt::entity h = fromScript(e);
            return reg && h != entt::null && reg->valid(h);
        }

        const char* getName(ScriptEntity e) const override {
            if (!reg) return nullptr;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return nullptr;
            const Name* n = reg->try_get<Name>(h);
            return n ? n->value.c_str() : nullptr;
        }

        ScriptEntity findByName(const char* name) const override {
            if (!reg || !name) return kInvalidScriptEntity;
            for (auto [e, n] : reg->view<Name>().each()) {
                if (n.value == name) return toScript(e);
            }
            return kInvalidScriptEntity;
        }

        bool getPosition(ScriptEntity e, glm::vec3& out) const override {
            if (Transform* t = xf(e)) { out = t->position; return true; }
            return false;
        }
        bool setPosition(ScriptEntity e, const glm::vec3& v) override {
            if (Transform* t = xf(e)) { t->position = v; t->dirty = true; return true; }
            return false;
        }
        bool getEulerDegrees(ScriptEntity e, glm::vec3& out) const override {
            if (Transform* t = xf(e)) { out = t->rotation; return true; }
            return false;
        }
        bool setEulerDegrees(ScriptEntity e, const glm::vec3& v) override {
            if (Transform* t = xf(e)) { t->rotation = v; t->dirty = true; return true; }
            return false;
        }
        bool getScale(ScriptEntity e, glm::vec3& out) const override {
            if (Transform* t = xf(e)) { out = t->scale; return true; }
            return false;
        }
        bool setScale(ScriptEntity e, const glm::vec3& v) override {
            if (Transform* t = xf(e)) { t->scale = v; t->dirty = true; return true; }
            return false;
        }

        bool applyImpulse(ScriptEntity e, const glm::vec3& impulse) override {
            if (!physics || !reg) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            return physics->ApplyImpulse(h, impulse);
        }
        bool applyForce(ScriptEntity e, const glm::vec3& force) override {
            // Apply force integrated over a nominal 60 Hz fixed tick so scripts
            // calling AddForce from OnFixedUpdate / OnUpdate behave identically
            // across Simple, Jolt, and PhysX backends.
            return applyImpulse(e, force * (1.0f / 60.0f));
        }
        bool setLinearVelocity(ScriptEntity e, const glm::vec3& v) override {
            if (!physics || !reg) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            return physics->SetLinearVelocity(h, v);
        }
        bool getLinearVelocity(ScriptEntity e, glm::vec3& out) const override {
            if (!physics || !reg || !physics->Backend()) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            const BodyId body = physics->BodyFor(h);
            if (!body.valid()) return false;
            BodyState st{};
            if (!physics->Backend()->getBodyState(body, st)) return false;
            out = st.linearVelocity;
            return true;
        }
        bool raycast(const glm::vec3& origin, const glm::vec3& direction,
                     float maxDistance, ScriptRayHit& out) const override {
            if (!physics) return false;
            RayHit hit{};
            if (!physics->Raycast(origin, direction, maxDistance, hit)) return false;
            out.entity   = toScript(physics->EntityFromHit(hit));
            out.point    = hit.point;
            out.normal   = hit.normal;
            out.distance = hit.distance;
            return true;
        }

        // An unbound name reads as false/0 forever with no diagnostic, which
        // is right for the engine (unconfigured input must not kill a frame)
        // but terrible for script authoring: a typo or a binding nobody set
        // up looks exactly like "the key isn't pressed". Scripts get told,
        // once per name, so the failure is visible without becoming spam.
        // Capped: a data-driven script building names from entity ids
        // (`input.down('slot'..i)` in a loop) would otherwise grow this set
        // and the message log without bound, turning a diagnostic into a leak.
        static constexpr size_t kMaxWarned = 64;

        void warnUnbound_(const char* name, const char* kind) const {
            if (!name) return;
            if (warned.size() >= kMaxWarned) {
                if (warned.insert("__capped__").second) {
                    const char* m = "[script:warn] further unbound-input "
                                    "warnings suppressed";
                    if (messages) messages->push_back(m);
                    std::printf("%s\n", m);
                }
                return;
            }
            if (!warned.insert(std::string(kind) + ":" + name).second) return;
            std::string line = std::string("[script:warn] no ") + kind + " named '"
                             + name + "' is bound - it will always read as "
                             + (std::string(kind) == "axis" ? "0" : "false");
            if (messages) messages->push_back(line);
            std::printf("%s\n", line.c_str());
        }

        bool isActionDown(const char* action) const override {
            if (!input || !action) return false;
            if (!input->hasAction(action)) { warnUnbound_(action, "action"); return false; }
            return input->isDown(action);
        }
        bool wasActionPressed(const char* action) const override {
            if (!input || !action) return false;
            if (!input->hasAction(action)) { warnUnbound_(action, "action"); return false; }
            // consumePressed, NOT wasPressed: scripts read this from
            // OnFixedUpdate, where a frame-scoped edge is missed on frames
            // that run no tick and repeated on frames that run several.
            return input->consumePressed(action);
        }
        bool wasActionReleased(const char* action) const override {
            if (!input || !action) return false;
            if (!input->hasAction(action)) { warnUnbound_(action, "action"); return false; }
            return input->wasReleased(action);
        }
        float actionAxis(const char* axis) const override {
            if (!input || !axis) return 0.f;
            if (!input->hasAxis(axis)) { warnUnbound_(axis, "axis"); return 0.f; }
            return input->axis(axis);
        }

        float timeSeconds() const override { return time; }

        // ---- v2 ECS, hierarchy, prefabs & reflected properties -------------
        ScriptEntity createEntity(const char* name) override {
            if (!reg) return kInvalidScriptEntity;
            const entt::entity e = reg->create();
            reg->emplace<Transform>(e);
            reg->emplace<Name>(e, Name{ (name && name[0] != '\0') ? std::string(name) : std::string("Entity") });
            return toScript(e);
        }

        bool destroyEntity(ScriptEntity e) override {
            if (!reg) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            reg->destroy(h);
            return true;
        }

        ScriptEntity instantiatePrefab(const char* prefabPath, const glm::vec3& worldPos) override {
            if (!scene || !prefabPath || prefabPath[0] == '\0') return kInvalidScriptEntity;
            const entt::entity root = PrefabSystem::Instantiate(*scene, assets, prefabPath, &worldPos);
            return toScript(root);
        }

        bool setParent(ScriptEntity child, ScriptEntity parent) override {
            if (!reg) return false;
            const entt::entity c = fromScript(child);
            if (c == entt::null || !reg->valid(c)) return false;
            const entt::entity p = fromScript(parent);
            if (p == entt::null) {
                reg->remove<Parent>(c);
                return true;
            }
            if (!reg->valid(p) || IsSameOrDescendantOf(*reg, p, c)) return false;
            reg->emplace_or_replace<Parent>(c, Parent{ p });
            return true;
        }

        ScriptEntity getParent(ScriptEntity child) const override {
            if (!reg) return kInvalidScriptEntity;
            const entt::entity c = fromScript(child);
            if (c == entt::null || !reg->valid(c)) return kInvalidScriptEntity;
            const auto* p = reg->try_get<Parent>(c);
            return p ? toScript(p->value) : kInvalidScriptEntity;
        }

        bool hasComponent(ScriptEntity e, const char* compName) const override {
            if (!reg || !compName) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            const auto* cm = ComponentRegistry::Instance().Find(compName);
            return cm && cm->has && cm->has(*reg, h);
        }

        bool addComponent(ScriptEntity e, const char* compName) override {
            if (!reg || !compName) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            const auto* cm = ComponentRegistry::Instance().Find(compName);
            if (!cm || !cm->emplaceDefault) return false;
            cm->emplaceDefault(*reg, h);
            return true;
        }

        bool removeComponent(ScriptEntity e, const char* compName) override {
            if (!reg || !compName) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            const auto* cm = ComponentRegistry::Instance().Find(compName);
            if (!cm || !cm->removable || !cm->remove) return false;
            cm->remove(*reg, h);
            return true;
        }

        bool getFloatProperty(ScriptEntity e, const char* comp, const char* field, float& out) const override {
            if (!reg || !comp || !field) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            PropertyValue pv;
            if (!ComponentRegistry::Instance().GetFieldValue(*reg, h, comp, field, pv)) return false;
            if (const auto* f = std::get_if<float>(&pv)) { out = *f; return true; }
            return false;
        }

        bool setFloatProperty(ScriptEntity e, const char* comp, const char* field, float val) override {
            if (!reg || !comp || !field) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            return ComponentRegistry::Instance().SetFieldValue(*reg, h, comp, field, val);
        }

        bool getBoolProperty(ScriptEntity e, const char* comp, const char* field, bool& out) const override {
            if (!reg || !comp || !field) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            PropertyValue pv;
            if (!ComponentRegistry::Instance().GetFieldValue(*reg, h, comp, field, pv)) return false;
            if (const auto* b = std::get_if<bool>(&pv)) { out = *b; return true; }
            return false;
        }

        bool setBoolProperty(ScriptEntity e, const char* comp, const char* field, bool val) override {
            if (!reg || !comp || !field) return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            return ComponentRegistry::Instance().SetFieldValue(*reg, h, comp, field, val);
        }

        // ---- v3 Animation State Machine controls ----------------------------
        bool playAnimation(ScriptEntity e, const char* stateOrClip, float crossfadeSeconds) override {
            if (!reg || !stateOrClip || stateOrClip[0] == '\0') return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            auto& ac = reg->get_or_emplace<AnimatorComponent>(h);
            return ac.Play(stateOrClip, std::max(0.0f, crossfadeSeconds));
        }

        bool setAnimFloat(ScriptEntity e, const char* param, float value) override {
            if (!reg || !param || param[0] == '\0') return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            auto* ac = reg->try_get<AnimatorComponent>(h);
            if (!ac) return false;
            ac->SetFloat(param, value);
            return true;
        }

        bool getAnimFloat(ScriptEntity e, const char* param, float& out) const override {
            if (!reg || !param || param[0] == '\0') return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            const auto* ac = reg->try_get<AnimatorComponent>(h);
            if (!ac) return false;
            auto it = ac->floatParams.find(param);
            if (it == ac->floatParams.end()) return false;
            out = it->second;
            return true;
        }

        bool setAnimBool(ScriptEntity e, const char* param, bool value) override {
            if (!reg || !param || param[0] == '\0') return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            auto* ac = reg->try_get<AnimatorComponent>(h);
            if (!ac) return false;
            ac->SetBool(param, value);
            return true;
        }

        bool setAnimTrigger(ScriptEntity e, const char* param) override {
            if (!reg || !param || param[0] == '\0') return false;
            const entt::entity h = fromScript(e);
            if (h == entt::null || !reg->valid(h)) return false;
            auto* ac = reg->try_get<AnimatorComponent>(h);
            if (!ac) return false;
            ac->SetTrigger(param);
            return true;
        }
    };

    // ---------------------------------------------------------------------

    ScriptWorld::ScriptWorld() : host_(new EngineHost()) {
        host_->messages = &messages_;
    }

    ScriptWorld::~ScriptWorld() {
        // Sever the capability pointers BEFORE Clear() fires OnDestroy. The
        // Scene (and its registry) is typically a shorter-lived local than
        // this ScriptWorld member, so at process/app teardown it is already
        // gone. Every host accessor null-checks these, so an OnDestroy that
        // touches the world during teardown becomes a safe no-op instead of a
        // use-after-free. A normal play-stop still fires OnDestroy against a
        // live registry, because the host calls Clear() explicitly first.
        if (host_) {
            host_->reg = nullptr;
            host_->scene = nullptr;
            host_->assets = nullptr;
            host_->physics = nullptr;
            host_->input = nullptr;
        }
        Clear();
        if (backend_) backend_->shutdown();
    }

    bool ScriptWorld::SetBackend(const std::string& name, const ScriptSettings& settings) {
        Clear();
        if (backend_) {
            backend_->shutdown();
            backend_.reset();
        }
        backendName_.clear();

        auto b = ScriptBackendRegistry::Create(name);
        if (!b) {
            messages_.push_back("[script] unknown backend '" + name + "'");
            return false;
        }
        if (!b->initialize(settings, host_.get())) {
            messages_.push_back("[script] backend '" + name + "' failed to initialize");
            return false; // b destroyed here; world stays empty, not half-built
        }
        backend_  = std::move(b);
        backendName_ = name;
        settings_ = settings;
        return true;
    }

    void ScriptWorld::SetPhysics(PhysicsWorld* p) { host_->physics = p; }
    void ScriptWorld::SetInput(InputMap* i) { host_->input = i; }
    void ScriptWorld::SetScene(Scene* s, AssetManager* a) {
        if (host_) {
            host_->scene = s;
            host_->assets = a;
            if (s) host_->reg = &s->registry;
        }
    }
    void ScriptWorld::BindRegistry(entt::registry* r) {
        if (host_) host_->reg = r;
    }
    IScriptHost* ScriptWorld::Host() { return host_.get(); }
    void ScriptWorld::SetSourceResolver(SourceResolver r) { resolver_ = std::move(r); }

    bool ScriptWorld::defaultResolve_(const std::string& path, std::string& out) const {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path full;
        // The script path comes straight out of an untrusted scene file, so an
        // escaping path could otherwise read files outside the project.
        // PathIsContained (see PathSandbox.h) rejects absolute/root/".." paths before any filesystem read. Containment
        // failure returns false like any unreadable path; Build reports it to
        // the console as "could not read script '<path>'".
        if (!PathIsContained(settings_.scriptDirectory, path, full)) return false;
        if (fs::exists(full, ec)) {
            std::ifstream in(full, std::ios::binary);
            if (!in) return false;
            std::ostringstream ss;
            ss << in.rdbuf();
            out = ss.str();
            return true;
        }
        const std::string vpath = settings_.scriptDirectory.empty()
            ? path
            : (settings_.scriptDirectory + "/" + path);
        return VirtualFileSystem::Global().ReadText(vpath, out);
    }

    void ScriptWorld::Build(entt::registry& reg) {
        Clear();
        host_->reg = &reg;
        messages_.clear();
        if (!backend_) return;
        backend_->onReload();

        for (auto [e, sc] : reg.view<ScriptComponent>().each()) {
            Instance inst;
            inst.path = sc.path;

            if (sc.path.empty()) {
                inst.failed = true;
                inst.error  = "no script assigned";
                instances_[e] = std::move(inst);
                order_.push_back(e);
                continue;
            }

            std::string source;
            const bool got = resolver_ ? resolver_(sc.path, source)
                                       : defaultResolve_(sc.path, source);
            if (!got && !backend_->acceptsUnresolvedPath()) {
                inst.failed = true;
                inst.error  = "could not read script '" + sc.path + "'";
                messages_.push_back("[script:error] " + inst.error);
                instances_[e] = std::move(inst);
                order_.push_back(e);
                continue;
            }
            if (!got) {
                source = sc.path;
            }

            ScriptError err{};
            const ScriptId id = backend_->loadScript(sc.path, source, err);
            if (!IsValid(id)) {
                inst.failed = true;
                inst.error  = err.message.empty() ? "compile failed" : err.message;
                messages_.push_back("[script:error] " + sc.path + ": " + inst.error);
                instances_[e] = std::move(inst);
                order_.push_back(e);
                continue;
            }

            inst.id = id;
            // Apply any authored [SerializeField] overrides from Edit mode / scene.json
            // before OnStart runs so gameplay starts with the exact Inspector values.
            for (const auto& [fieldName, fieldVal] : sc.floatProps) {
                backend_->setFloatField(id, fieldName, fieldVal);
            }
            for (const auto& [fieldName, fieldVal] : sc.boolProps) {
                backend_->setBoolField(id, fieldName, fieldVal);
            }
            for (const auto& [fieldName, fieldVal] : sc.intProps) {
                backend_->setIntField(id, fieldName, fieldVal);
            }
            for (const auto& [fieldName, fieldVal] : sc.vec3Props) {
                backend_->setVec3Field(id, fieldName, fieldVal.data());
            }
            for (const auto& [fieldName, fieldVal] : sc.colorProps) {
                backend_->setColorField(id, fieldName, fieldVal.data());
            }
            for (const auto& [fieldName, fieldVal] : sc.stringProps) {
                backend_->setStringField(id, fieldName, fieldVal);
            }
            // Resolve hook presence ONCE, not per frame per entity.
            inst.has[int(ScriptCallback::Start)]       = backend_->hasCallback(id, ScriptCallback::Start);
            inst.has[int(ScriptCallback::Update)]      = backend_->hasCallback(id, ScriptCallback::Update);
            inst.has[int(ScriptCallback::FixedUpdate)] = backend_->hasCallback(id, ScriptCallback::FixedUpdate);
            inst.has[int(ScriptCallback::Destroy)]     = backend_->hasCallback(id, ScriptCallback::Destroy);
            inst.has[int(ScriptCallback::Collision)]   = backend_->hasCallback(id, ScriptCallback::Collision);
            instances_[e] = std::move(inst);
            order_.push_back(e);
        }

        // DETERMINISTIC EXECUTION ORDER. The loop above walks
        // reg.view<ScriptComponent>(), which yields EnTT POOL order -- and a
        // pool is permuted by swap_and_pop on every component removal, so the
        // same scene can execute its scripts in a different order depending on
        // what was deleted since it loaded. Script order IS gameplay order: two
        // scripts writing the same Transform, or one reading what another just
        // wrote, resolve differently under a different order, and nothing about
        // it is visible in the scene file.
        //
        // Sort by ENTITY INDEX, never the raw handle: the version bits sit above
        // the index and reset on load, so raw-handle ordering flips across a
        // save/reload. This is the same rule the renderer's sort keys and the
        // hierarchy display follow.
        std::sort(order_.begin(), order_.end(),
                  [](entt::entity a, entt::entity b) {
                      return entt::to_entity(a) < entt::to_entity(b);
                  });
        built_ = true;
    }

    void ScriptWorld::Clear() {
        if (backend_) {
            // Fire OnDestroy for anything that actually started, so scripts
            // can release what they acquired. A throwing finalizer is
            // swallowed: we are already tearing down.
            for (auto& [e, inst] : instances_) {
                if (inst.started && !inst.failed && IsValid(inst.id)
                    && inst.has[int(ScriptCallback::Destroy)]) {
                    ScriptError err{};
                    backend_->callDestroy(inst.id, toScript(e), err);
                }
            }
            backend_->destroyAllScripts();
        }
        instances_.clear();
        order_.clear();
        built_ = false;
        time_ = 0.f;
        if (host_) {
            host_->time = 0.f;
            // Per-session diagnostic: without this, fixing a misspelled action
            // and pressing Play again prints nothing, so there is no way to
            // confirm the fix took.
            host_->warned.clear();
        }
    }

    void ScriptWorld::fail_(entt::entity e, Instance& inst, const ScriptError& err,
                            const char* during) {
        inst.failed = true;
        inst.error  = err.message.empty() ? "script error" : err.message;
        // Reported ONCE. The instance is never called again, so a broken
        // script cannot spam the log every frame.
        std::string line = std::string("[script:error] ") + inst.path + " in "
                         + during + ": " + inst.error;
        messages_.push_back(line);
        std::printf("%s\n", line.c_str());
        (void)e;
    }

    // Runs OnStart on demand for an instance about to receive its first tick.
    //
    // Start() deliberately skips instances whose ScriptComponent is disabled
    // and leaves `started` false -- but the Inspector's Enabled checkbox is
    // live during Play. Ticking it mid-session used to run OnUpdate against
    // state OnStart never initialised, and Stop() then skipped OnDestroy too,
    // because Clear() gates teardown on `started`. So the script that never
    // started also never cleaned up.
    void ScriptWorld::ensureStarted_(entt::entity e, Instance& inst) {
        if (inst.started || inst.failed || !IsValid(inst.id)) return;
        inst.started = true;
        if (!inst.has[int(ScriptCallback::Start)]) return;
        ScriptError err{};
        if (!backend_->callStart(inst.id, toScript(e), err)) {
            fail_(e, inst, err, "OnStart");
        }
    }

    void ScriptWorld::Start(entt::registry& reg) {
        if (!backend_) return;
        host_->reg = &reg;
        for (entt::entity e : order_) {
            auto it = instances_.find(e);
            if (it == instances_.end()) continue;
            Instance& inst = it->second;
            if (inst.failed || inst.started || !IsValid(inst.id)) continue;
            // enabled==false still loads (so errors surface) but never runs.
            const ScriptComponent* sc = reg.try_get<ScriptComponent>(e);
            if (!sc || !sc->enabled) continue;

            inst.started = true;
            if (!inst.has[int(ScriptCallback::Start)]) continue;
            ScriptError err{};
            if (!backend_->callStart(inst.id, toScript(e), err)) {
                fail_(e, inst, err, "OnStart");
            }
        }
    }

    void ScriptWorld::Update(entt::registry& reg, float dt) {
        if (!backend_) return;
        host_->reg = &reg;
        time_ += dt;
        host_->time = time_;

        for (entt::entity e : order_) {
            auto it = instances_.find(e);
            if (it == instances_.end()) continue;
            Instance& inst = it->second;
            if (inst.failed || !IsValid(inst.id)) continue;
            const ScriptComponent* sc = reg.try_get<ScriptComponent>(e);
            if (!sc || !sc->enabled) continue;
            // A script whose entity died this frame is skipped rather than
            // handed a dangling self.
            if (!reg.valid(e)) continue;
            // BEFORE the has[Update] test on purpose: an instance enabled
            // mid-Play must start even if its only other hook is OnCollision.
            ensureStarted_(e, inst);
            if (inst.failed) continue;
            if (!inst.has[int(ScriptCallback::Update)]) continue;

            ScriptError err{};
            if (!backend_->callUpdate(inst.id, toScript(e), dt, err)) {
                fail_(e, inst, err, "OnUpdate");
            }
        }
    }

    void ScriptWorld::FixedUpdate(entt::registry& reg, float fixedDt) {
        if (!backend_) return;
        host_->reg = &reg;
        for (entt::entity e : order_) {
            auto it = instances_.find(e);
            if (it == instances_.end()) continue;
            Instance& inst = it->second;
            if (inst.failed || !IsValid(inst.id)) continue;
            const ScriptComponent* sc = reg.try_get<ScriptComponent>(e);
            if (!sc || !sc->enabled) continue;
            if (!reg.valid(e)) continue;
            ensureStarted_(e, inst);
            if (inst.failed) continue;
            if (!inst.has[int(ScriptCallback::FixedUpdate)]) continue;

            ScriptError err{};
            if (!backend_->callFixedUpdate(inst.id, toScript(e), fixedDt, err)) {
                fail_(e, inst, err, "OnFixedUpdate");
            }
        }
    }

    void ScriptWorld::DispatchCollision(entt::entity a, entt::entity b, const char* phase,
                                        bool isTrigger, const glm::vec3& point,
                                        const glm::vec3& normal, float impulse) {
        if (!backend_) return;
        // Build() sets this and ~ScriptWorld nulls it, so check rather than
        // assume. Without a registry the enabled gate below cannot be applied,
        // and dispatching to a script that may be disabled is the bug being
        // fixed -- so stand down instead of guessing.
        entt::registry* reg = host_ ? host_->reg : nullptr;
        if (!reg) return;

        // Both sides get the hook, each seeing the OTHER as `other`.
        const entt::entity pair[2][2] = { { a, b }, { b, a } };
        for (const auto& side : pair) {
            auto it = instances_.find(side[0]);
            if (it == instances_.end()) continue;
            Instance& inst = it->second;
            if (inst.failed || !IsValid(inst.id)) continue;
            // Same gate Update and FixedUpdate apply. Build() loads disabled
            // scripts on purpose (so their errors surface), so the instance is
            // fully live and callCollision would have run its body -- a
            // disabled script was the only thing in the engine that still
            // reacted to the world.
            if (!reg->valid(side[0])) continue;
            const ScriptComponent* sc = reg->try_get<ScriptComponent>(side[0]);
            if (!sc || !sc->enabled) continue;
            ensureStarted_(side[0], inst);
            if (inst.failed) continue;
            if (!inst.has[int(ScriptCallback::Collision)]) continue;

            ScriptCollision hit{};
            hit.other     = toScript(side[1]);
            hit.phase     = phase ? phase : "begin";
            hit.isTrigger = isTrigger;
            hit.point     = point;
            hit.normal    = normal;
            hit.impulse   = impulse;

            ScriptError err{};
            if (!backend_->callCollision(inst.id, toScript(side[0]), hit, err)) {
                fail_(side[0], inst, err, "OnCollision");
            }
        }
    }

    std::vector<ScriptWorld::ScriptStatus> ScriptWorld::Statuses() const {
        std::vector<ScriptStatus> out;
        out.reserve(order_.size());
        for (entt::entity e : order_) {
            const auto it = instances_.find(e);
            if (it == instances_.end()) continue;
            ScriptStatus s;
            s.entity = e;
            s.path   = it->second.path;
            s.loaded = IsValid(it->second.id);
            s.failed = it->second.failed;
            s.error  = it->second.error;
            out.push_back(std::move(s));
        }
        return out;
    }

    size_t ScriptWorld::FailedCount() const {
        size_t n = 0;
        for (const auto& [e, inst] : instances_) if (inst.failed) ++n;
        return n;
    }

    size_t ScriptWorld::InstanceCount() const { return instances_.size(); }

    std::vector<ScriptTypeDesc> ScriptWorld::AvailableScriptTypes() const {
        return backend_ ? backend_->listRegisteredTypes() : std::vector<ScriptTypeDesc>{};
    }

    std::vector<ScriptFieldDesc> ScriptWorld::GetEntityScriptFields(entt::entity e) const {
        if (!backend_) return {};
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return {};
        return backend_->getFields(it->second.id);
    }

    bool ScriptWorld::GetEntityScriptFloat(entt::entity e, const std::string& field, float& out) const {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->getFloatField(it->second.id, field, out);
    }

    bool ScriptWorld::SetEntityScriptFloat(entt::entity e, const std::string& field, float value) {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->setFloatField(it->second.id, field, value);
    }

    bool ScriptWorld::GetEntityScriptBool(entt::entity e, const std::string& field, bool& out) const {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->getBoolField(it->second.id, field, out);
    }

    bool ScriptWorld::SetEntityScriptBool(entt::entity e, const std::string& field, bool value) {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->setBoolField(it->second.id, field, value);
    }

    bool ScriptWorld::GetEntityScriptInt(entt::entity e, const std::string& field, int& out) const {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->getIntField(it->second.id, field, out);
    }

    bool ScriptWorld::SetEntityScriptInt(entt::entity e, const std::string& field, int value) {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->setIntField(it->second.id, field, value);
    }

    bool ScriptWorld::GetEntityScriptVec3(entt::entity e, const std::string& field, float out[3]) const {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->getVec3Field(it->second.id, field, out);
    }

    bool ScriptWorld::SetEntityScriptVec3(entt::entity e, const std::string& field, const float value[3]) {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->setVec3Field(it->second.id, field, value);
    }

    bool ScriptWorld::GetEntityScriptColor(entt::entity e, const std::string& field, float out[4]) const {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->getColorField(it->second.id, field, out);
    }

    bool ScriptWorld::SetEntityScriptColor(entt::entity e, const std::string& field, const float value[4]) {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->setColorField(it->second.id, field, value);
    }

    bool ScriptWorld::GetEntityScriptString(entt::entity e, const std::string& field, std::string& out) const {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->getStringField(it->second.id, field, out);
    }

    bool ScriptWorld::SetEntityScriptString(entt::entity e, const std::string& field, const std::string& value) {
        if (!backend_) return false;
        auto it = instances_.find(e);
        if (it == instances_.end() || it->second.failed || !IsValid(it->second.id)) return false;
        return backend_->setStringField(it->second.id, field, value);
    }

} // namespace MyCoreEngine
