#include "ScriptCAbi.h"
#include "IScriptHost.h"

namespace MyCoreEngine {

    namespace {
        inline IScriptHost* asHost(void* ud) { return static_cast<IScriptHost*>(ud); }

        void c_log(void* ud, CseEntityId self, const char* level, const char* msg) {
            if (auto* h = asHost(ud)) h->log(self, level, msg);
        }
        CseEntityId c_createEntity(void* ud, const char* name) {
            auto* h = asHost(ud);
            return h ? h->createEntity(name) : CSE_INVALID_ENTITY;
        }
        uint8_t c_destroyEntity(void* ud, CseEntityId e) {
            auto* h = asHost(ud);
            return (h && h->destroyEntity(e)) ? 1u : 0u;
        }
        uint8_t c_isValid(void* ud, CseEntityId e) {
            auto* h = asHost(ud);
            return (h && h->isValid(e)) ? 1u : 0u;
        }
        CseEntityId c_findByName(void* ud, const char* name) {
            auto* h = asHost(ud);
            return h ? h->findByName(name) : CSE_INVALID_ENTITY;
        }
        CseEntityId c_instantiatePrefab(void* ud, const char* prefabPath, CseVec3 worldPos) {
            auto* h = asHost(ud);
            return h ? h->instantiatePrefab(prefabPath, { worldPos.x, worldPos.y, worldPos.z })
                     : CSE_INVALID_ENTITY;
        }
        uint8_t c_setParent(void* ud, CseEntityId child, CseEntityId parent) {
            auto* h = asHost(ud);
            return (h && h->setParent(child, parent)) ? 1u : 0u;
        }
        CseEntityId c_getParent(void* ud, CseEntityId child) {
            auto* h = asHost(ud);
            return h ? h->getParent(child) : CSE_INVALID_ENTITY;
        }
        uint8_t c_getPosition(void* ud, CseEntityId e, CseVec3* out) {
            auto* h = asHost(ud);
            glm::vec3 v{};
            if (!h || !out || !h->getPosition(e, v)) return 0u;
            *out = { v.x, v.y, v.z };
            return 1u;
        }
        uint8_t c_setPosition(void* ud, CseEntityId e, CseVec3 p) {
            auto* h = asHost(ud);
            return (h && h->setPosition(e, { p.x, p.y, p.z })) ? 1u : 0u;
        }
        uint8_t c_getEuler(void* ud, CseEntityId e, CseVec3* out) {
            auto* h = asHost(ud);
            glm::vec3 v{};
            if (!h || !out || !h->getEulerDegrees(e, v)) return 0u;
            *out = { v.x, v.y, v.z };
            return 1u;
        }
        uint8_t c_setEuler(void* ud, CseEntityId e, CseVec3 r) {
            auto* h = asHost(ud);
            return (h && h->setEulerDegrees(e, { r.x, r.y, r.z })) ? 1u : 0u;
        }
        uint8_t c_getScale(void* ud, CseEntityId e, CseVec3* out) {
            auto* h = asHost(ud);
            glm::vec3 v{};
            if (!h || !out || !h->getScale(e, v)) return 0u;
            *out = { v.x, v.y, v.z };
            return 1u;
        }
        uint8_t c_setScale(void* ud, CseEntityId e, CseVec3 s) {
            auto* h = asHost(ud);
            return (h && h->setScale(e, { s.x, s.y, s.z })) ? 1u : 0u;
        }
        uint8_t c_hasComp(void* ud, CseEntityId e, const char* c) {
            auto* h = asHost(ud);
            return (h && h->hasComponent(e, c)) ? 1u : 0u;
        }
        uint8_t c_addComp(void* ud, CseEntityId e, const char* c) {
            auto* h = asHost(ud);
            return (h && h->addComponent(e, c)) ? 1u : 0u;
        }
        uint8_t c_remComp(void* ud, CseEntityId e, const char* c) {
            auto* h = asHost(ud);
            return (h && h->removeComponent(e, c)) ? 1u : 0u;
        }
        uint8_t c_getFloat(void* ud, CseEntityId e, const char* c, const char* f, float* out) {
            auto* h = asHost(ud);
            return (h && out && h->getFloatProperty(e, c, f, *out)) ? 1u : 0u;
        }
        uint8_t c_setFloat(void* ud, CseEntityId e, const char* c, const char* f, float v) {
            auto* h = asHost(ud);
            return (h && h->setFloatProperty(e, c, f, v)) ? 1u : 0u;
        }
        uint8_t c_getBool(void* ud, CseEntityId e, const char* c, const char* f, uint8_t* out) {
            auto* h = asHost(ud);
            bool b = false;
            if (!h || !out || !h->getBoolProperty(e, c, f, b)) return 0u;
            *out = b ? 1u : 0u;
            return 1u;
        }
        uint8_t c_setBool(void* ud, CseEntityId e, const char* c, const char* f, uint8_t v) {
            auto* h = asHost(ud);
            return (h && h->setBoolProperty(e, c, f, v != 0)) ? 1u : 0u;
        }
        uint8_t c_isDown(void* ud, const char* a) {
            auto* h = asHost(ud);
            return (h && h->isActionDown(a)) ? 1u : 0u;
        }
        uint8_t c_wasPressed(void* ud, const char* a) {
            auto* h = asHost(ud);
            return (h && h->wasActionPressed(a)) ? 1u : 0u;
        }
        uint8_t c_wasReleased(void* ud, const char* a) {
            auto* h = asHost(ud);
            return (h && h->wasActionReleased(a)) ? 1u : 0u;
        }
        float c_axis(void* ud, const char* a) {
            auto* h = asHost(ud);
            return h ? h->actionAxis(a) : 0.0f;
        }
        float c_time(void* ud) {
            auto* h = asHost(ud);
            return h ? h->timeSeconds() : 0.0f;
        }
        uint8_t c_applyImpulse(void* ud, CseEntityId e, CseVec3 imp) {
            auto* h = asHost(ud);
            return (h && h->applyImpulse(e, { imp.x, imp.y, imp.z })) ? 1u : 0u;
        }
        uint8_t c_applyForce(void* ud, CseEntityId e, CseVec3 f) {
            auto* h = asHost(ud);
            return (h && h->applyForce(e, { f.x, f.y, f.z })) ? 1u : 0u;
        }
        uint8_t c_setLinVel(void* ud, CseEntityId e, CseVec3 v) {
            auto* h = asHost(ud);
            return (h && h->setLinearVelocity(e, { v.x, v.y, v.z })) ? 1u : 0u;
        }
        uint8_t c_getLinVel(void* ud, CseEntityId e, CseVec3* out) {
            auto* h = asHost(ud);
            glm::vec3 v{};
            if (!h || !out || !h->getLinearVelocity(e, v)) return 0u;
            *out = { v.x, v.y, v.z };
            return 1u;
        }
        uint8_t c_raycast(void* ud, CseVec3 origin, CseVec3 dir, float maxDistance, CseRayHit* out) {
            auto* h = asHost(ud);
            ScriptRayHit hit{};
            if (!h || !out || !h->raycast({ origin.x, origin.y, origin.z },
                                          { dir.x, dir.y, dir.z }, maxDistance, hit)) {
                return 0u;
            }
            out->entity   = hit.entity;
            out->point    = { hit.point.x, hit.point.y, hit.point.z };
            out->normal   = { hit.normal.x, hit.normal.y, hit.normal.z };
            out->distance = hit.distance;
            return 1u;
        }
        uint8_t c_playAnimation(void* ud, CseEntityId e, const char* stateOrClip, float crossfadeSeconds) {
            auto* h = asHost(ud);
            return (h && h->playAnimation(e, stateOrClip, crossfadeSeconds)) ? 1u : 0u;
        }
        uint8_t c_setAnimFloat(void* ud, CseEntityId e, const char* param, float value) {
            auto* h = asHost(ud);
            return (h && h->setAnimFloat(e, param, value)) ? 1u : 0u;
        }
        uint8_t c_getAnimFloat(void* ud, CseEntityId e, const char* param, float* outVal) {
            auto* h = asHost(ud);
            return (h && outVal && h->getAnimFloat(e, param, *outVal)) ? 1u : 0u;
        }
        uint8_t c_setAnimBool(void* ud, CseEntityId e, const char* param, uint8_t value) {
            auto* h = asHost(ud);
            return (h && h->setAnimBool(e, param, value != 0)) ? 1u : 0u;
        }
        uint8_t c_setAnimTrigger(void* ud, CseEntityId e, const char* param) {
            auto* h = asHost(ud);
            return (h && h->setAnimTrigger(e, param)) ? 1u : 0u;
        }
    } // namespace

    CseScriptHostVTable MakeScriptHostCAbi(IScriptHost* host) {
        CseScriptHostVTable t{};
        t.abiVersion        = CSE_SCRIPT_ABI_VERSION;
        t.userData          = host;
        t.log               = &c_log;
        t.createEntity      = &c_createEntity;
        t.destroyEntity     = &c_destroyEntity;
        t.isValid           = &c_isValid;
        t.findByName        = &c_findByName;
        t.instantiatePrefab = &c_instantiatePrefab;
        t.setParent         = &c_setParent;
        t.getParent         = &c_getParent;
        t.getPosition       = &c_getPosition;
        t.setPosition       = &c_setPosition;
        t.getEulerDegrees   = &c_getEuler;
        t.setEulerDegrees   = &c_setEuler;
        t.getScale          = &c_getScale;
        t.setScale          = &c_setScale;
        t.hasComponent      = &c_hasComp;
        t.addComponent      = &c_addComp;
        t.removeComponent   = &c_remComp;
        t.getFloatProp      = &c_getFloat;
        t.setFloatProp      = &c_setFloat;
        t.getBoolProp       = &c_getBool;
        t.setBoolProp       = &c_setBool;
        t.isActionDown      = &c_isDown;
        t.wasActionPressed  = &c_wasPressed;
        t.wasActionReleased = &c_wasReleased;
        t.actionAxis        = &c_axis;
        t.timeSeconds       = &c_time;
        t.applyImpulse      = &c_applyImpulse;
        t.applyForce        = &c_applyForce;
        t.setLinearVelocity = &c_setLinVel;
        t.getLinearVelocity = &c_getLinVel;
        t.raycast           = &c_raycast;
        t.playAnimation     = &c_playAnimation;
        t.setAnimFloat      = &c_setAnimFloat;
        t.getAnimFloat      = &c_getAnimFloat;
        t.setAnimBool       = &c_setAnimBool;
        t.setAnimTrigger    = &c_setAnimTrigger;
        return t;
    }

} // namespace MyCoreEngine
