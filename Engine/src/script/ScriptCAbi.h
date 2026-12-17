#pragma once
// Flat C ABI host table for C# scripting runtimes (CoreCLR P/Invoke in Editor,
// NetWasm / NativeAOT-LLVM via Wasmtime on Desktop/Steam Deck, and browser-native
// WASM on Web).
//
// Plain C types only: no std::string, no glm, no entt, no exceptions across the
// boundary. Every C# SDK call targets this exact ABI so user code behaves
// identically across CoreCLR JIT and NativeAOT-LLVM WebAssembly builds.

#include "../core/Core.h"

#include <cstdint>

extern "C" {

    typedef uint64_t CseEntityId;
    // Must match MyCoreEngine::kInvalidScriptEntity (~uint64_t(0)) because
    // EnTT's first created entity has integral value 0.
    static const CseEntityId CSE_INVALID_ENTITY = ~((CseEntityId)0);

    typedef struct CseVec3 {
        float x;
        float y;
        float z;
    } CseVec3;

    typedef struct CseRayHit {
        CseEntityId entity;
        CseVec3     point;
        CseVec3     normal;
        float       distance;
    } CseRayHit;

    typedef struct CseScriptHostVTable {
        uint32_t abiVersion; // must equal CSE_SCRIPT_ABI_VERSION
        void*    userData;   // opaque IScriptHost*

        void        (*log)(void* ud, CseEntityId self, const char* level, const char* msg);
        CseEntityId (*createEntity)(void* ud, const char* name);
        uint8_t     (*destroyEntity)(void* ud, CseEntityId e);
        uint8_t     (*isValid)(void* ud, CseEntityId e);
        CseEntityId (*findByName)(void* ud, const char* name);
        CseEntityId (*instantiatePrefab)(void* ud, const char* prefabPath, CseVec3 worldPos);

        uint8_t     (*setParent)(void* ud, CseEntityId child, CseEntityId parent);
        CseEntityId (*getParent)(void* ud, CseEntityId child);

        uint8_t     (*getPosition)(void* ud, CseEntityId e, CseVec3* outPos);
        uint8_t     (*setPosition)(void* ud, CseEntityId e, CseVec3 pos);
        uint8_t     (*getEulerDegrees)(void* ud, CseEntityId e, CseVec3* outRot);
        uint8_t     (*setEulerDegrees)(void* ud, CseEntityId e, CseVec3 rot);
        uint8_t     (*getScale)(void* ud, CseEntityId e, CseVec3* outScale);
        uint8_t     (*setScale)(void* ud, CseEntityId e, CseVec3 scale);

        uint8_t     (*hasComponent)(void* ud, CseEntityId e, const char* compName);
        uint8_t     (*addComponent)(void* ud, CseEntityId e, const char* compName);
        uint8_t     (*removeComponent)(void* ud, CseEntityId e, const char* compName);
        uint8_t     (*getFloatProp)(void* ud, CseEntityId e, const char* comp, const char* field, float* outVal);
        uint8_t     (*setFloatProp)(void* ud, CseEntityId e, const char* comp, const char* field, float val);
        uint8_t     (*getBoolProp)(void* ud, CseEntityId e, const char* comp, const char* field, uint8_t* outVal);
        uint8_t     (*setBoolProp)(void* ud, CseEntityId e, const char* comp, const char* field, uint8_t val);

        uint8_t     (*isActionDown)(void* ud, const char* action);
        uint8_t     (*wasActionPressed)(void* ud, const char* action);
        uint8_t     (*wasActionReleased)(void* ud, const char* action);
        float       (*actionAxis)(void* ud, const char* axis);
        float       (*timeSeconds)(void* ud);

        uint8_t     (*applyImpulse)(void* ud, CseEntityId e, CseVec3 impulse);
        uint8_t     (*applyForce)(void* ud, CseEntityId e, CseVec3 force);
        uint8_t     (*setLinearVelocity)(void* ud, CseEntityId e, CseVec3 vel);
        uint8_t     (*getLinearVelocity)(void* ud, CseEntityId e, CseVec3* outVel);
        uint8_t     (*raycast)(void* ud, CseVec3 origin, CseVec3 dir, float maxDistance, CseRayHit* outHit);

        uint8_t     (*playAnimation)(void* ud, CseEntityId e, const char* stateOrClip, float crossfadeSeconds);
        uint8_t     (*setAnimFloat)(void* ud, CseEntityId e, const char* param, float value);
        uint8_t     (*getAnimFloat)(void* ud, CseEntityId e, const char* param, float* outValue);
        uint8_t     (*setAnimBool)(void* ud, CseEntityId e, const char* param, uint8_t value);
        uint8_t     (*setAnimTrigger)(void* ud, CseEntityId e, const char* param);
    } CseScriptHostVTable;

    static const uint32_t CSE_SCRIPT_ABI_VERSION = 3u;

} // extern "C"

namespace MyCoreEngine {
    class IScriptHost;
    // Builds a populated C ABI table forwarding every call into `host`.
    ENGINE_API CseScriptHostVTable MakeScriptHostCAbi(IScriptHost* host);
} // namespace MyCoreEngine
