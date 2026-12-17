#include "AnimationStateMachine.h"
#include "../core/Components.h"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cmath>

namespace MyCoreEngine {

    LocalJointPose DecomposeTRS(const glm::mat4& m) {
        LocalJointPose out;
        out.translation = glm::vec3(m[3]);

        glm::vec3 col0(m[0]);
        glm::vec3 col1(m[1]);
        glm::vec3 col2(m[2]);

        float sx = glm::length(col0);
        float sy = glm::length(col1);
        float sz = glm::length(col2);

        // Detect reflection (negative determinant of upper 3x3).
        if (glm::determinant(glm::mat3(m)) < 0.0f) {
            sx = -sx;
        }
        out.scale = { sx, sy, sz };

        glm::mat3 rot(1.0f);
        if (std::fabs(sx) > 1e-6f) rot[0] = col0 / sx;
        if (std::fabs(sy) > 1e-6f) rot[1] = col1 / sy;
        if (std::fabs(sz) > 1e-6f) rot[2] = col2 / sz;

        out.rotation = glm::normalize(glm::quat_cast(rot));
        return out;
    }

    glm::mat4 ComposeTRS(const LocalJointPose& j) {
        const glm::mat4 T = glm::translate(glm::mat4(1.0f), j.translation);
        const glm::mat4 R = glm::mat4_cast(glm::normalize(j.rotation));
        const glm::mat4 S = glm::scale(glm::mat4(1.0f), j.scale);
        return T * R * S;
    }

    void SampleRestPose(const Skeleton& skel, LocalPose& outPose) {
        const std::size_t n = skel.joints.size();
        outPose.joints.resize(n);
        for (std::size_t j = 0; j < n; ++j) {
            outPose.joints[j] = DecomposeTRS(skel.joints[j].localBind);
        }
    }

    void SampleClipSmooth(const Skeleton& skel,
                          const Clip& clip,
                          float timeSec,
                          float sampleRateHz,
                          bool loop,
                          LocalPose& outPose) {
        const std::size_t n = skel.joints.size();
        outPose.joints.resize(n);
        if (n == 0) return;

        if (clip.frames == 0 || clip.joints != static_cast<std::uint32_t>(n)) {
            SampleRestPose(skel, outPose);
            return;
        }
        if (clip.frames == 1) {
            for (std::size_t j = 0; j < n; ++j) {
                outPose.joints[j] = DecomposeTRS(clip.LocalAt(0, static_cast<std::uint32_t>(j)));
            }
            return;
        }

        const float hz = (sampleRateHz > 1e-3f) ? sampleRateHz : 60.0f;
        const float rawFrame = timeSec * hz;
        const float maxF = static_cast<float>(clip.frames);

        std::uint32_t k0 = 0;
        std::uint32_t k1 = 0;
        float alpha = 0.0f;

        if (loop) {
            float wrapped = std::fmod(rawFrame, maxF);
            if (wrapped < 0.0f) wrapped += maxF;
            const float fl = std::floor(wrapped);
            k0 = static_cast<std::uint32_t>(fl) % clip.frames;
            k1 = (k0 + 1u) % clip.frames;
            alpha = wrapped - fl;
        } else {
            const float lastF = static_cast<float>(clip.frames - 1u);
            const float clamped = std::clamp(rawFrame, 0.0f, lastF);
            const float fl = std::floor(clamped);
            k0 = static_cast<std::uint32_t>(fl);
            k1 = std::min(k0 + 1u, clip.frames - 1u);
            alpha = clamped - fl;
        }

        for (std::size_t j = 0; j < n; ++j) {
            const std::uint32_t ji = static_cast<std::uint32_t>(j);
            const LocalJointPose p0 = DecomposeTRS(clip.LocalAt(k0, ji));
            if (k0 == k1 || alpha <= 1e-5f) {
                outPose.joints[j] = p0;
                continue;
            }
            LocalJointPose p1 = DecomposeTRS(clip.LocalAt(k1, ji));
            if (glm::dot(p0.rotation, p1.rotation) < 0.0f) {
                p1.rotation = -p1.rotation;
            }
            LocalJointPose blended;
            blended.translation = glm::mix(p0.translation, p1.translation, alpha);
            blended.rotation    = glm::normalize(glm::slerp(p0.rotation, p1.rotation, alpha));
            blended.scale       = glm::mix(p0.scale, p1.scale, alpha);
            outPose.joints[j]   = blended;
        }
    }

    void BlendLocalPoses(const LocalPose& a,
                         const LocalPose& b,
                         float weight,
                         LocalPose& outPose) {
        const float w = std::clamp(weight, 0.0f, 1.0f);
        const std::size_t n = std::min(a.joints.size(), b.joints.size());
        outPose.joints.resize(n);
        if (w <= 1e-5f) {
            for (std::size_t i = 0; i < n; ++i) outPose.joints[i] = a.joints[i];
            return;
        }
        if (w >= 1.0f - 1e-5f) {
            for (std::size_t i = 0; i < n; ++i) outPose.joints[i] = b.joints[i];
            return;
        }
        for (std::size_t i = 0; i < n; ++i) {
            const LocalJointPose& ja = a.joints[i];
            glm::quat qb = b.joints[i].rotation;
            if (glm::dot(ja.rotation, qb) < 0.0f) {
                qb = -qb;
            }
            LocalJointPose dst;
            dst.translation = glm::mix(ja.translation, b.joints[i].translation, w);
            dst.rotation    = glm::normalize(glm::slerp(ja.rotation, qb, w));
            dst.scale       = glm::mix(ja.scale, b.joints[i].scale, w);
            outPose.joints[i] = dst;
        }
    }

    void ComposeSkinPalette(const Skeleton& skel,
                            const LocalPose& localPose,
                            std::vector<glm::mat4>& outPalette) {
        const std::size_t n = skel.joints.size();
        outPalette.resize(n);
        if (n == 0) return;

        std::vector<glm::mat4> world(n);
        for (std::size_t j = 0; j < n; ++j) {
            const glm::mat4 local = (j < localPose.joints.size())
                ? ComposeTRS(localPose.joints[j])
                : skel.joints[j].localBind;
            const int parent = skel.joints[j].parent;
            world[j] = (parent >= 0 && static_cast<std::size_t>(parent) < j)
                ? (world[static_cast<std::size_t>(parent)] * local)
                : local;
            outPalette[j] = world[j] * skel.joints[j].inverseBind;
        }
    }

    // ---- AnimatorComponent -------------------------------------------------

    void AnimatorComponent::SetFloat(const std::string& name, float value) {
        floatParams[name] = value;
    }

    float AnimatorComponent::GetFloat(const std::string& name, float fallback) const {
        auto it = floatParams.find(name);
        return (it != floatParams.end()) ? it->second : fallback;
    }

    void AnimatorComponent::SetBool(const std::string& name, bool value) {
        boolParams[name] = value;
    }

    bool AnimatorComponent::GetBool(const std::string& name, bool fallback) const {
        auto it = boolParams.find(name);
        return (it != boolParams.end()) ? it->second : fallback;
    }

    void AnimatorComponent::SetTrigger(const std::string& name) {
        triggers.insert(name);
    }

    void AnimatorComponent::ResetTrigger(const std::string& name) {
        triggers.erase(name);
    }

    const AnimState* AnimatorComponent::FindState(const std::string& name) const {
        for (const auto& s : states) {
            if (s.name == name) return &s;
        }
        return nullptr;
    }

    AnimState* AnimatorComponent::FindState(const std::string& name) {
        for (auto& s : states) {
            if (s.name == name) return &s;
        }
        return nullptr;
    }

    bool AnimatorComponent::Play(const std::string& stateOrClipName, float crossfadeSeconds) {
        if (stateOrClipName.empty()) return false;
        if (!FindState(stateOrClipName)) {
            AnimState st;
            st.name     = stateOrClipName;
            st.clipName = stateOrClipName;
            st.speed    = 1.0f;
            st.loop     = true;
            states.push_back(std::move(st));
        }

        if (initialized && !currentState.empty() && currentState != stateOrClipName && crossfadeSeconds > 1e-4f) {
            prevState     = currentState;
            prevStateTime = stateTime;
            blendElapsed  = 0.0f;
            blendDuration = crossfadeSeconds;
        } else {
            prevState.clear();
            prevStateTime = 0.0f;
            blendElapsed  = 0.0f;
            blendDuration = 0.0f;
        }

        currentState = stateOrClipName;
        stateTime    = 0.0f;
        initialized  = true;
        return true;
    }

    float AnimatorComponent::BlendAlpha() const {
        if (!IsBlending()) return 1.0f;
        return std::clamp(blendElapsed / blendDuration, 0.0f, 1.0f);
    }

    float AnimatorComponent::StateDurationSeconds(const AnimState& state, const ClipSet& clips) const {
        const float hz = (sampleRateHz > 1e-3f) ? sampleRateHz : 60.0f;
        if (!state.IsBlendTree()) {
            const Clip* c = clips.Find(state.clipName);
            if (c && c->frames > 0) return static_cast<float>(c->frames) / hz;
            return 0.0f;
        }
        // Weighted effective duration of the active 1D blend pair so each clip
        // plays at its true authored speed (e.g. 0.4s run plays at 1.0x, not 0.4x!).
        std::vector<AnimBlendNode> nodes = state.blendNodes;
        std::sort(nodes.begin(), nodes.end(),
                  [](const AnimBlendNode& a, const AnimBlendNode& b) {
                      return a.threshold < b.threshold;
                  });
        auto clipDur = [&](const std::string& name) -> float {
            const Clip* c = clips.Find(name);
            return (c && c->frames > 0) ? (static_cast<float>(c->frames) / hz) : 0.0f;
        };
        if (nodes.empty()) return 0.0f;
        const float p = GetFloat(state.blendParam, 0.0f);
        if (nodes.size() == 1 || p <= nodes.front().threshold) return clipDur(nodes.front().clipName);
        if (p >= nodes.back().threshold) return clipDur(nodes.back().clipName);
        for (std::size_t i = 0; i + 1 < nodes.size(); ++i) {
            if (p >= nodes[i].threshold && p <= nodes[i + 1].threshold) {
                const float span = nodes[i + 1].threshold - nodes[i].threshold;
                const float w = (span > 1e-6f) ? ((p - nodes[i].threshold) / span) : 0.0f;
                const float dA = clipDur(nodes[i].clipName);
                const float dB = clipDur(nodes[i + 1].clipName);
                if (dA > 0.0f && dB > 0.0f) return dA + (dB - dA) * w;
                return std::max(dA, dB);
            }
        }
        return clipDur(nodes.back().clipName);
    }

    float AnimatorComponent::NormalizedTime(const ClipSet& clips) const {
        const AnimState* st = FindState(currentState);
        if (!st) return 0.0f;
        const float dur = StateDurationSeconds(*st, clips);
        if (dur <= 1e-5f) return 0.0f;
        if (st->loop) {
            float n = std::fmod(stateTime / dur, 1.0f);
            if (n < 0.0f) n += 1.0f;
            return n;
        }
        return std::clamp(stateTime / dur, 0.0f, 1.0f);
    }

    void AnimatorComponent::ResetRuntime() {
        currentState.clear();
        stateTime = 0.0f;
        prevState.clear();
        prevStateTime = 0.0f;
        blendElapsed = 0.0f;
        blendDuration = 0.0f;
        triggers.clear();
        initialized = false;
    }

    // ---- Internal state evaluation & transitions ---------------------------

    namespace {

        void evaluateStatePose(const Skeleton& skel,
                               const ClipSet& clips,
                               const AnimatorComponent& anim,
                               const AnimState& state,
                               float stateTimeSec,
                               LocalPose& outPose) {
            if (!state.IsBlendTree()) {
                const Clip* clip = clips.Find(state.clipName);
                if (!clip && !clips.clips.empty()) {
                    // Fallback: try matching by state name if clipName left blank.
                    clip = clips.Find(state.name);
                }
                if (!clip) {
                    SampleRestPose(skel, outPose);
                    return;
                }
                SampleClipSmooth(skel, *clip, stateTimeSec, anim.sampleRateHz, state.loop, outPose);
                return;
            }

            // 1D Blend Tree: sort copy of valid nodes by threshold, find enclosing pair.
            std::vector<AnimBlendNode> nodes = state.blendNodes;
            std::sort(nodes.begin(), nodes.end(),
                      [](const AnimBlendNode& a, const AnimBlendNode& b) {
                          return a.threshold < b.threshold;
                      });

            const float paramVal = anim.GetFloat(state.blendParam, 0.0f);
            const float hz = (anim.sampleRateHz > 1e-3f) ? anim.sampleRateHz : 60.0f;

            auto sampleClipDirect = [&](const AnimBlendNode& node, LocalPose& dst) {
                const Clip* c = clips.Find(node.clipName);
                if (!c) {
                    SampleRestPose(skel, dst);
                    return;
                }
                SampleClipSmooth(skel, *c, stateTimeSec, anim.sampleRateHz, state.loop, dst);
            };

            if (nodes.size() == 1 || paramVal <= nodes.front().threshold) {
                sampleClipDirect(nodes.front(), outPose);
                return;
            }
            if (paramVal >= nodes.back().threshold) {
                sampleClipDirect(nodes.back(), outPose);
                return;
            }

            const float effDur = anim.StateDurationSeconds(state, clips);
            const float normPhase = (effDur > 1e-5f) ? (stateTimeSec / effDur) : 0.0f;
            auto sampleNodeSynced = [&](const AnimBlendNode& node, LocalPose& dst) {
                const Clip* c = clips.Find(node.clipName);
                if (!c) {
                    SampleRestPose(skel, dst);
                    return;
                }
                const float nodeDur = static_cast<float>(c->frames) / hz;
                const float syncedTime = (effDur > 1e-5f && nodeDur > 1e-5f)
                    ? (normPhase * nodeDur)
                    : stateTimeSec;
                SampleClipSmooth(skel, *c, syncedTime, anim.sampleRateHz, state.loop, dst);
            };

            for (std::size_t i = 0; i + 1 < nodes.size(); ++i) {
                if (paramVal >= nodes[i].threshold && paramVal <= nodes[i + 1].threshold) {
                    const float span = nodes[i + 1].threshold - nodes[i].threshold;
                    const float w = (span > 1e-6f) ? ((paramVal - nodes[i].threshold) / span) : 0.0f;
                    LocalPose poseA, poseB;
                    sampleNodeSynced(nodes[i], poseA);
                    sampleNodeSynced(nodes[i + 1], poseB);
                    BlendLocalPoses(poseA, poseB, w, outPose);
                    return;
                }
            }
            sampleClipDirect(nodes.back(), outPose);
        }

        bool conditionSatisfied(const AnimatorComponent& anim, const AnimCondition& cond) {
            switch (cond.op) {
                case AnimCompareOp::FloatGreater:
                    return anim.GetFloat(cond.param, 0.0f) > cond.threshold;
                case AnimCompareOp::FloatLess:
                    return anim.GetFloat(cond.param, 0.0f) < cond.threshold;
                case AnimCompareOp::BoolTrue:
                    return anim.GetBool(cond.param, false) == true;
                case AnimCompareOp::BoolFalse:
                    return anim.GetBool(cond.param, false) == false;
                case AnimCompareOp::Trigger:
                    return anim.triggers.count(cond.param) > 0;
            }
            return false;
        }

        bool transitionMatches(const AnimatorComponent& anim,
                               const ClipSet& clips,
                               const AnimTransition& tr) {
            if (tr.toState.empty() || tr.toState == anim.currentState) return false;
            if (!anim.FindState(tr.toState)) return false;

            const bool isAny = (tr.fromState == "*");
            if (!isAny && tr.fromState != anim.currentState) return false;

            if (tr.hasExitTime) {
                const AnimState* cur = anim.FindState(anim.currentState);
                if (!cur) return false;
                const float dur = anim.StateDurationSeconds(*cur, clips);
                if (dur <= 1e-5f) return false;
                const float progress = anim.stateTime / dur;
                if (progress < tr.exitTime) return false;
            }

            if (tr.conditions.empty() && !tr.hasExitTime) return false;

            for (const auto& c : tr.conditions) {
                if (!conditionSatisfied(anim, c)) return false;
            }
            return true;
        }

    } // namespace

    void AnimatorSystem::UpdateEntity(const Skeleton& skel,
                                      const ClipSet& clips,
                                      AnimatorComponent& anim,
                                      SkinnedPose& outPose,
                                      float dt) {
        if (skel.Empty()) {
            outPose.valid = false;
            return;
        }

        // Auto-initialize default state on first tick.
        if (!anim.initialized || anim.currentState.empty()) {
            if (anim.states.empty() && !clips.clips.empty()) {
                AnimState st;
                st.name     = clips.clips.front().name;
                st.clipName = clips.clips.front().name;
                st.speed    = 1.0f;
                st.loop     = true;
                anim.states.push_back(std::move(st));
                if (anim.defaultState.empty()) anim.defaultState = anim.states.front().name;
            }
            if (!anim.defaultState.empty() && anim.FindState(anim.defaultState)) {
                anim.currentState = anim.defaultState;
            } else if (!anim.states.empty()) {
                anim.currentState = anim.states.front().name;
            }
            anim.stateTime = 0.0f;
            anim.initialized = true;
        }

        const AnimState* curState = anim.FindState(anim.currentState);
        if (!curState) {
            LocalPose rest;
            SampleRestPose(skel, rest);
            ComposeSkinPalette(skel, rest, outPose.palette);
            outPose.valid = !outPose.palette.empty();
            return;
        }

        const float stepDt = (anim.playing && dt > 0.0f) ? (dt * anim.globalSpeed) : 0.0f;
        if (stepDt > 0.0f) {
            anim.stateTime += stepDt * curState->speed;
            if (anim.IsBlending()) {
                if (const AnimState* prev = anim.FindState(anim.prevState)) {
                    anim.prevStateTime += stepDt * prev->speed;
                }
                anim.blendElapsed += stepDt;
                if (anim.blendElapsed >= anim.blendDuration) {
                    anim.prevState.clear();
                    anim.blendElapsed  = 0.0f;
                    anim.blendDuration = 0.0f;
                }
            }
        }

        // Evaluate outgoing transitions (first matching transition fires).
        for (const auto& tr : anim.transitions) {
            if (transitionMatches(anim, clips, tr)) {
                // Consume any Trigger conditions that fired this transition.
                for (const auto& c : tr.conditions) {
                    if (c.op == AnimCompareOp::Trigger) {
                        anim.triggers.erase(c.param);
                    }
                }
                anim.Play(tr.toState, tr.crossfadeSeconds);
                curState = anim.FindState(anim.currentState);
                break;
            }
        }

        LocalPose finalPose;
        if (curState) {
            evaluateStatePose(skel, clips, anim, *curState, anim.stateTime, finalPose);
            if (anim.IsBlending()) {
                if (const AnimState* prev = anim.FindState(anim.prevState)) {
                    LocalPose prevPose;
                    evaluateStatePose(skel, clips, anim, *prev, anim.prevStateTime, prevPose);
                    LocalPose mixed;
                    BlendLocalPoses(prevPose, finalPose, anim.BlendAlpha(), mixed);
                    finalPose = std::move(mixed);
                }
            }
        } else {
            SampleRestPose(skel, finalPose);
        }

        ComposeSkinPalette(skel, finalPose, outPose.palette);
        outPose.valid = !outPose.palette.empty();
    }

    void AnimatorSystem::UpdateRegistry(entt::registry& reg, float dt, bool isPlayMode) {
        auto view = reg.view<ModelComponent, AnimatorComponent>();
        for (auto e : view) {
            auto& mc   = view.get<ModelComponent>(e);
            auto& anim = view.get<AnimatorComponent>(e);
            if (!anim.enabled || !mc.model || !mc.model->IsSkinned()) continue;
            if (!isPlayMode && !anim.previewInEditMode) continue;

            auto& pose = reg.get_or_emplace<SkinnedPose>(e);
            UpdateEntity(mc.model->GetSkeleton(), mc.model->GetClips(), anim, pose, dt);
        }
    }

} // namespace MyCoreEngine
