#pragma once
// Higher-level Unity-style Animation State Machine, Crossfading, and 1D Blend Trees.
//
// ARCHITECTURAL INVARIANT:
//   Clip::frames (std::uint32_t) and ClipSampler::SampleWorld / SamplePalette stay
//   strictly integer-frame and clock-free for deterministic rollback fighting games.
//   This module sits cleanly BESIDE ClipSampler: it reads Skeleton + ClipSet, performs
//   smooth TRS interpolation, quaternion slerp crossfades, 1D blend-tree mixing, and
//   parameter-driven state transitions, and writes the standard SkinnedPose component
//   consumed by both OpenGL (ForwardOpaquePass) and Vulkan 1.3 RT (Skinned BLAS Refit).

#include "ClipSet.h"
#include "Skeleton.h"
#include "../core/Core.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct SkinnedPose;

namespace MyCoreEngine {

    struct LocalJointPose {
        glm::vec3 translation{ 0.0f };
        glm::quat rotation{ 1.0f, 0.0f, 0.0f, 0.0f };
        glm::vec3 scale{ 1.0f };
    };

    struct LocalPose {
        std::vector<LocalJointPose> joints;
    };

    // Pure TRS helpers & smooth pose evaluation (zero GPU dependency).
    ENGINE_API LocalJointPose DecomposeTRS(const glm::mat4& m);
    ENGINE_API glm::mat4      ComposeTRS(const LocalJointPose& j);

    // Evaluates `clip` at continuous `timeSec` (using `sampleRateHz`, default 60 Hz)
    // by decomposing adjacent integer frames and interpolating T/S (lerp) + R (slerp).
    ENGINE_API void SampleClipSmooth(const Skeleton& skel,
                                     const Clip& clip,
                                     float timeSec,
                                     float sampleRateHz,
                                     bool loop,
                                     LocalPose& outPose);

    // Rest-pose fallback into LocalPose.
    ENGINE_API void SampleRestPose(const Skeleton& skel, LocalPose& outPose);

    // Shortest-arc per-joint blend: weight 0 -> a, weight 1 -> b.
    ENGINE_API void BlendLocalPoses(const LocalPose& a,
                                    const LocalPose& b,
                                    float weight,
                                    LocalPose& outPose);

    // Composes parent-first world transforms * inverseBind into a skinning palette.
    ENGINE_API void ComposeSkinPalette(const Skeleton& skel,
                                       const LocalPose& localPose,
                                       std::vector<glm::mat4>& outPalette);

    // ---- Animation State Machine data model --------------------------------

    struct AnimBlendNode {
        float       threshold = 0.0f;
        std::string clipName;
    };

    struct AnimState {
        std::string name;
        std::string clipName;                  // single-clip state when blendNodes is empty
        std::string blendParam;                // float parameter driving 1D blend tree
        std::vector<AnimBlendNode> blendNodes; // sorted by threshold at evaluation
        float speed = 1.0f;
        bool  loop  = true;

        bool IsBlendTree() const { return !blendNodes.empty(); }
    };

    enum class AnimCompareOp : uint8_t {
        FloatGreater = 0,
        FloatLess    = 1,
        BoolTrue     = 2,
        BoolFalse    = 3,
        Trigger      = 4
    };

    struct AnimCondition {
        std::string   param;
        AnimCompareOp op        = AnimCompareOp::FloatGreater;
        float         threshold = 0.0f;
    };

    struct AnimTransition {
        std::string fromState; // exact state name, or "*" for AnyState
        std::string toState;
        float       crossfadeSeconds = 0.15f;
        bool        hasExitTime      = false;
        float       exitTime         = 0.9f; // normalized [0..1] of current state's duration
        std::vector<AnimCondition> conditions;
    };

    struct ENGINE_API AnimatorComponent {
        bool  enabled           = true;
        bool  playing           = true;
        bool  previewInEditMode = true;
        float sampleRateHz      = 60.0f;
        float globalSpeed       = 1.0f;

        std::string                 defaultState;
        std::vector<AnimState>      states;
        std::vector<AnimTransition> transitions;

        // Named parameters (authored defaults + live runtime values).
        std::unordered_map<std::string, float> floatParams;
        std::unordered_map<std::string, bool>  boolParams;
        std::unordered_set<std::string>        triggers;

        // Runtime playback state (not serialized).
        std::string currentState;
        float       stateTime     = 0.0f;
        std::string prevState;
        float       prevStateTime = 0.0f;
        float       blendElapsed  = 0.0f;
        float       blendDuration = 0.0f;
        bool        initialized   = false;

        void  SetFloat(const std::string& name, float value);
        float GetFloat(const std::string& name, float fallback = 0.0f) const;
        void  SetBool(const std::string& name, bool value);
        bool  GetBool(const std::string& name, bool fallback = false) const;
        void  SetTrigger(const std::string& name);
        void  ResetTrigger(const std::string& name);

        const AnimState* FindState(const std::string& name) const;
        AnimState*       FindState(const std::string& name);

        // Immediately transitions to `stateOrClipName` with a smooth crossfade.
        // If no state with that name exists yet, registers a looping single-clip
        // state on the fly so scripts can call Play("walk") without boilerplate.
        bool Play(const std::string& stateOrClipName, float crossfadeSeconds = 0.15f);

        bool  IsBlending() const {
            return blendDuration > 0.0f && blendElapsed < blendDuration && !prevState.empty();
        }
        float BlendAlpha() const;
        float StateDurationSeconds(const AnimState& state, const ClipSet& clips) const;
        float NormalizedTime(const ClipSet& clips) const;
        void  ResetRuntime();
    };

    // Steps AnimatorComponents and writes SkinnedPose palettes for OpenGL & Vulkan RT.
    class ENGINE_API AnimatorSystem {
    public:
        static void UpdateEntity(const Skeleton& skel,
                                 const ClipSet& clips,
                                 AnimatorComponent& anim,
                                 SkinnedPose& outPose,
                                 float dt);

        static void UpdateRegistry(entt::registry& reg, float dt, bool isPlayMode);
    };

} // namespace MyCoreEngine
