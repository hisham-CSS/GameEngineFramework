#include "Prefab.h"

#include "AssetManager.h"
#include "Components.h"
#include "Log.h"
#include "Model.h"
#include "Scene.h"
#include "../assets/VFS.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <unordered_map>

using json = nlohmann::json;

namespace MyCoreEngine {

    namespace {
        json propToJson(const PropertyValue& v) {
            if (const auto* b = std::get_if<bool>(&v))        return *b;
            if (const auto* i = std::get_if<int>(&v))         return *i;
            if (const auto* f = std::get_if<float>(&v))       return *f;
            if (const auto* g = std::get_if<glm::vec2>(&v))   return json::array({ g->x, g->y });
            if (const auto* g = std::get_if<glm::vec3>(&v))   return json::array({ g->x, g->y, g->z });
            if (const auto* g = std::get_if<glm::vec4>(&v))   return json::array({ g->x, g->y, g->z, g->w });
            if (const auto* s = std::get_if<std::string>(&v)) return *s;
            return nullptr;
        }

        bool jsonToProp(const json& j, FieldType type, PropertyValue& out) {
            switch (type) {
            case FieldType::Bool:
                if (!j.is_boolean()) return false;
                out = j.get<bool>();
                return true;
            case FieldType::Int:
            case FieldType::Enum:
                if (!j.is_number_integer()) return false;
                out = j.get<int>();
                return true;
            case FieldType::Float:
                if (!j.is_number()) return false;
                out = j.get<float>();
                return true;
            case FieldType::Vec2:
                if (!j.is_array() || j.size() != 2) return false;
                out = glm::vec2(j[0].get<float>(), j[1].get<float>());
                return true;
            case FieldType::Vec3:
            case FieldType::Color3:
                if (!j.is_array() || j.size() != 3) return false;
                out = glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
                return true;
            case FieldType::Vec4:
            case FieldType::Color4:
                if (!j.is_array() || j.size() != 4) return false;
                out = glm::vec4(j[0].get<float>(), j[1].get<float>(), j[2].get<float>(), j[3].get<float>());
                return true;
            case FieldType::String:
            case FieldType::AssetPath:
                if (!j.is_string()) return false;
                out = j.get<std::string>();
                return true;
            }
            return false;
        }

        std::vector<entt::entity> childrenOf(const entt::registry& reg, entt::entity parent) {
            std::vector<entt::entity> out;
            auto view = reg.view<const Parent>();
            for (auto e : view) {
                if (view.get<const Parent>(e).value == parent) {
                    out.push_back(e);
                }
            }
            // Stable creation order (lowest entt index first) so saved prefab
            // node order is deterministic across captures.
            std::sort(out.begin(), out.end(), [](entt::entity a, entt::entity b) {
                return entt::to_integral(a) < entt::to_integral(b);
            });
            return out;
        }

        bool floatsEqual(float a, float b) {
            return std::abs(a - b) <= 1e-6f;
        }

        bool hasAnyScriptProps(const ScriptComponent& sc) {
            return !sc.floatProps.empty() || !sc.boolProps.empty() || !sc.intProps.empty() ||
                   !sc.vec3Props.empty() || !sc.colorProps.empty() || !sc.stringProps.empty();
        }

        void clearScriptProps(ScriptComponent& dst) {
            dst.floatProps.clear();
            dst.boolProps.clear();
            dst.intProps.clear();
            dst.vec3Props.clear();
            dst.colorProps.clear();
            dst.stringProps.clear();
        }

        void copyScriptProps(const ScriptComponent& src, ScriptComponent& dst) {
            dst.floatProps  = src.floatProps;
            dst.boolProps   = src.boolProps;
            dst.intProps    = src.intProps;
            dst.vec3Props   = src.vec3Props;
            dst.colorProps  = src.colorProps;
            dst.stringProps = src.stringProps;
        }

        void mergeScriptProps(const ScriptComponent& overrides, ScriptComponent& dst) {
            for (const auto& [k, v] : overrides.floatProps)  dst.floatProps[k]  = v;
            for (const auto& [k, v] : overrides.boolProps)   dst.boolProps[k]   = v;
            for (const auto& [k, v] : overrides.intProps)    dst.intProps[k]    = v;
            for (const auto& [k, v] : overrides.vec3Props)   dst.vec3Props[k]   = v;
            for (const auto& [k, v] : overrides.colorProps)  dst.colorProps[k]  = v;
            for (const auto& [k, v] : overrides.stringProps) dst.stringProps[k] = v;
        }

        bool diffScriptProps(const ScriptComponent& base, const ScriptComponent& live, ScriptComponent& outDiff) {
            clearScriptProps(outDiff);
            for (const auto& [k, v] : live.floatProps) {
                auto it = base.floatProps.find(k);
                if (it == base.floatProps.end() || !floatsEqual(it->second, v)) outDiff.floatProps[k] = v;
            }
            for (const auto& [k, v] : live.boolProps) {
                auto it = base.boolProps.find(k);
                if (it == base.boolProps.end() || it->second != v) outDiff.boolProps[k] = v;
            }
            for (const auto& [k, v] : live.intProps) {
                auto it = base.intProps.find(k);
                if (it == base.intProps.end() || it->second != v) outDiff.intProps[k] = v;
            }
            for (const auto& [k, v] : live.vec3Props) {
                auto it = base.vec3Props.find(k);
                if (it == base.vec3Props.end() ||
                    !floatsEqual(it->second[0], v[0]) ||
                    !floatsEqual(it->second[1], v[1]) ||
                    !floatsEqual(it->second[2], v[2])) {
                    outDiff.vec3Props[k] = v;
                }
            }
            for (const auto& [k, v] : live.colorProps) {
                auto it = base.colorProps.find(k);
                if (it == base.colorProps.end() ||
                    !floatsEqual(it->second[0], v[0]) ||
                    !floatsEqual(it->second[1], v[1]) ||
                    !floatsEqual(it->second[2], v[2]) ||
                    !floatsEqual(it->second[3], v[3])) {
                    outDiff.colorProps[k] = v;
                }
            }
            for (const auto& [k, v] : live.stringProps) {
                auto it = base.stringProps.find(k);
                if (it == base.stringProps.end() || it->second != v) outDiff.stringProps[k] = v;
            }
            return hasAnyScriptProps(outDiff);
        }

        json scriptPropsToJson(const ScriptComponent& sc) {
            json js = json::object();
            if (!sc.floatProps.empty()) {
                json fp = json::object();
                for (const auto& [k, v] : sc.floatProps) fp[k] = v;
                js["floatProps"] = std::move(fp);
            }
            if (!sc.boolProps.empty()) {
                json bp = json::object();
                for (const auto& [k, v] : sc.boolProps) bp[k] = v;
                js["boolProps"] = std::move(bp);
            }
            if (!sc.intProps.empty()) {
                json ip = json::object();
                for (const auto& [k, v] : sc.intProps) ip[k] = v;
                js["intProps"] = std::move(ip);
            }
            if (!sc.vec3Props.empty()) {
                json vp = json::object();
                for (const auto& [k, v] : sc.vec3Props) vp[k] = json::array({ v[0], v[1], v[2] });
                js["vec3Props"] = std::move(vp);
            }
            if (!sc.colorProps.empty()) {
                json cp = json::object();
                for (const auto& [k, v] : sc.colorProps) cp[k] = json::array({ v[0], v[1], v[2], v[3] });
                js["colorProps"] = std::move(cp);
            }
            if (!sc.stringProps.empty()) {
                json sp = json::object();
                for (const auto& [k, v] : sc.stringProps) sp[k] = v;
                js["stringProps"] = std::move(sp);
            }
            return js;
        }

        void jsonToScriptProps(const json& js, ScriptComponent& out) {
            clearScriptProps(out);
            if (!js.is_object()) return;
            if (js.contains("floatProps") && js["floatProps"].is_object()) {
                for (auto it = js["floatProps"].begin(); it != js["floatProps"].end(); ++it) {
                    if (it.value().is_number()) out.floatProps[it.key()] = it.value().get<float>();
                }
            }
            if (js.contains("boolProps") && js["boolProps"].is_object()) {
                for (auto it = js["boolProps"].begin(); it != js["boolProps"].end(); ++it) {
                    if (it.value().is_boolean()) out.boolProps[it.key()] = it.value().get<bool>();
                }
            }
            if (js.contains("intProps") && js["intProps"].is_object()) {
                for (auto it = js["intProps"].begin(); it != js["intProps"].end(); ++it) {
                    if (it.value().is_number_integer()) out.intProps[it.key()] = it.value().get<int>();
                }
            }
            if (js.contains("vec3Props") && js["vec3Props"].is_object()) {
                for (auto it = js["vec3Props"].begin(); it != js["vec3Props"].end(); ++it) {
                    if (it.value().is_array() && it.value().size() == 3) {
                        out.vec3Props[it.key()] = {
                            it.value()[0].get<float>(),
                            it.value()[1].get<float>(),
                            it.value()[2].get<float>()
                        };
                    }
                }
            }
            if (js.contains("colorProps") && js["colorProps"].is_object()) {
                for (auto it = js["colorProps"].begin(); it != js["colorProps"].end(); ++it) {
                    if (it.value().is_array() && it.value().size() == 4) {
                        out.colorProps[it.key()] = {
                            it.value()[0].get<float>(),
                            it.value()[1].get<float>(),
                            it.value()[2].get<float>(),
                            it.value()[3].get<float>()
                        };
                    }
                }
            }
            if (js.contains("stringProps") && js["stringProps"].is_object()) {
                for (auto it = js["stringProps"].begin(); it != js["stringProps"].end(); ++it) {
                    if (it.value().is_string()) out.stringProps[it.key()] = it.value().get<std::string>();
                }
            }
        }

        bool hasAnyAnimatorGraph(const AnimatorComponent& ac) {
            return !ac.states.empty() || !ac.transitions.empty() ||
                   !ac.floatParams.empty() || !ac.boolParams.empty();
        }

        void clearAnimatorGraph(AnimatorComponent& dst) {
            dst.states.clear();
            dst.transitions.clear();
            dst.floatParams.clear();
            dst.boolParams.clear();
            dst.ResetRuntime();
        }

        void copyAnimatorGraph(const AnimatorComponent& src, AnimatorComponent& dst) {
            dst.states      = src.states;
            dst.transitions = src.transitions;
            dst.floatParams = src.floatParams;
            dst.boolParams  = src.boolParams;
            dst.ResetRuntime();
        }

        void mergeAnimatorGraph(const AnimatorComponent& overrides, AnimatorComponent& dst) {
            if (!overrides.states.empty())      dst.states      = overrides.states;
            if (!overrides.transitions.empty()) dst.transitions = overrides.transitions;
            for (const auto& [k, v] : overrides.floatParams) dst.floatParams[k] = v;
            for (const auto& [k, v] : overrides.boolParams)  dst.boolParams[k]  = v;
            dst.ResetRuntime();
        }

        bool animStatesEqual(const std::vector<AnimState>& a, const std::vector<AnimState>& b) {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (a[i].name != b[i].name || a[i].clipName != b[i].clipName ||
                    a[i].blendParam != b[i].blendParam || !floatsEqual(a[i].speed, b[i].speed) ||
                    a[i].loop != b[i].loop || a[i].blendNodes.size() != b[i].blendNodes.size()) {
                    return false;
                }
                for (std::size_t j = 0; j < a[i].blendNodes.size(); ++j) {
                    if (!floatsEqual(a[i].blendNodes[j].threshold, b[i].blendNodes[j].threshold) ||
                        a[i].blendNodes[j].clipName != b[i].blendNodes[j].clipName) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool animTransitionsEqual(const std::vector<AnimTransition>& a, const std::vector<AnimTransition>& b) {
            if (a.size() != b.size()) return false;
            for (std::size_t i = 0; i < a.size(); ++i) {
                if (a[i].fromState != b[i].fromState || a[i].toState != b[i].toState ||
                    !floatsEqual(a[i].crossfadeSeconds, b[i].crossfadeSeconds) ||
                    a[i].hasExitTime != b[i].hasExitTime ||
                    !floatsEqual(a[i].exitTime, b[i].exitTime) ||
                    a[i].conditions.size() != b[i].conditions.size()) {
                    return false;
                }
                for (std::size_t j = 0; j < a[i].conditions.size(); ++j) {
                    if (a[i].conditions[j].param != b[i].conditions[j].param ||
                        a[i].conditions[j].op != b[i].conditions[j].op ||
                        !floatsEqual(a[i].conditions[j].threshold, b[i].conditions[j].threshold)) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool diffAnimatorGraph(const AnimatorComponent& base, const AnimatorComponent& live, AnimatorComponent& outDiff) {
            clearAnimatorGraph(outDiff);
            if (!animStatesEqual(base.states, live.states)) {
                outDiff.states = live.states;
            }
            if (!animTransitionsEqual(base.transitions, live.transitions)) {
                outDiff.transitions = live.transitions;
            }
            for (const auto& [k, v] : live.floatParams) {
                auto it = base.floatParams.find(k);
                if (it == base.floatParams.end() || !floatsEqual(it->second, v)) {
                    outDiff.floatParams[k] = v;
                }
            }
            for (const auto& [k, v] : live.boolParams) {
                auto it = base.boolParams.find(k);
                if (it == base.boolParams.end() || it->second != v) {
                    outDiff.boolParams[k] = v;
                }
            }
            return hasAnyAnimatorGraph(outDiff);
        }

        json animatorGraphToJson(const AnimatorComponent& ac) {
            json ja = json::object();
            if (!ac.states.empty()) {
                json jstates = json::array();
                for (const auto& st : ac.states) {
                    json jst = {
                        { "name",       st.name },
                        { "clipName",   st.clipName },
                        { "blendParam", st.blendParam },
                        { "speed",      st.speed },
                        { "loop",       st.loop },
                    };
                    if (!st.blendNodes.empty()) {
                        json jnodes = json::array();
                        for (const auto& bn : st.blendNodes) {
                            jnodes.push_back({
                                { "threshold", bn.threshold },
                                { "clipName",  bn.clipName },
                            });
                        }
                        jst["blendNodes"] = std::move(jnodes);
                    }
                    jstates.push_back(std::move(jst));
                }
                ja["states"] = std::move(jstates);
            }
            if (!ac.transitions.empty()) {
                json jtrs = json::array();
                for (const auto& tr : ac.transitions) {
                    json jtr = {
                        { "fromState",        tr.fromState },
                        { "toState",          tr.toState },
                        { "crossfadeSeconds", tr.crossfadeSeconds },
                        { "hasExitTime",      tr.hasExitTime },
                        { "exitTime",         tr.exitTime },
                    };
                    if (!tr.conditions.empty()) {
                        json jconds = json::array();
                        for (const auto& cond : tr.conditions) {
                            jconds.push_back({
                                { "param",     cond.param },
                                { "op",        static_cast<int>(cond.op) },
                                { "threshold", cond.threshold },
                            });
                        }
                        jtr["conditions"] = std::move(jconds);
                    }
                    jtrs.push_back(std::move(jtr));
                }
                ja["transitions"] = std::move(jtrs);
            }
            if (!ac.floatParams.empty()) {
                json fp = json::object();
                for (const auto& [k, v] : ac.floatParams) fp[k] = v;
                ja["floatParams"] = std::move(fp);
            }
            if (!ac.boolParams.empty()) {
                json bp = json::object();
                for (const auto& [k, v] : ac.boolParams) bp[k] = v;
                ja["boolParams"] = std::move(bp);
            }
            return ja;
        }

        void jsonToAnimatorGraph(const json& ja, AnimatorComponent& out) {
            clearAnimatorGraph(out);
            if (!ja.is_object()) return;
            if (ja.contains("states") && ja["states"].is_array()) {
                for (const json& jst : ja["states"]) {
                    if (!jst.is_object()) continue;
                    AnimState st;
                    st.name       = jst.value("name", st.name);
                    st.clipName   = jst.value("clipName", st.clipName);
                    st.blendParam = jst.value("blendParam", st.blendParam);
                    st.speed      = jst.value("speed", st.speed);
                    st.loop       = jst.value("loop", st.loop);
                    if (jst.contains("blendNodes") && jst["blendNodes"].is_array()) {
                        for (const json& jbn : jst["blendNodes"]) {
                            if (!jbn.is_object()) continue;
                            AnimBlendNode bn;
                            bn.threshold = jbn.value("threshold", 0.0f);
                            bn.clipName  = jbn.value("clipName", std::string());
                            st.blendNodes.push_back(std::move(bn));
                        }
                    }
                    out.states.push_back(std::move(st));
                }
            }
            if (ja.contains("transitions") && ja["transitions"].is_array()) {
                for (const json& jtr : ja["transitions"]) {
                    if (!jtr.is_object()) continue;
                    AnimTransition tr;
                    tr.fromState        = jtr.value("fromState", tr.fromState);
                    tr.toState          = jtr.value("toState", tr.toState);
                    tr.crossfadeSeconds = std::max(0.0f, jtr.value("crossfadeSeconds", tr.crossfadeSeconds));
                    tr.hasExitTime      = jtr.value("hasExitTime", tr.hasExitTime);
                    tr.exitTime         = std::clamp(jtr.value("exitTime", tr.exitTime), 0.0f, 1.0f);
                    if (jtr.contains("conditions") && jtr["conditions"].is_array()) {
                        for (const json& jcond : jtr["conditions"]) {
                            if (!jcond.is_object()) continue;
                            AnimCondition cond;
                            cond.param = jcond.value("param", std::string());
                            const int op = jcond.value("op", 0);
                            cond.op = (op >= 0 && op <= static_cast<int>(AnimCompareOp::Trigger))
                                ? static_cast<AnimCompareOp>(op) : AnimCompareOp::FloatGreater;
                            cond.threshold = jcond.value("threshold", 0.0f);
                            tr.conditions.push_back(std::move(cond));
                        }
                    }
                    out.transitions.push_back(std::move(tr));
                }
            }
            if (ja.contains("floatParams") && ja["floatParams"].is_object()) {
                for (auto it = ja["floatParams"].begin(); it != ja["floatParams"].end(); ++it) {
                    if (it.value().is_number()) out.floatParams[it.key()] = it.value().get<float>();
                }
            }
            if (ja.contains("boolParams") && ja["boolParams"].is_object()) {
                for (auto it = ja["boolParams"].begin(); it != ja["boolParams"].end(); ++it) {
                    if (it.value().is_boolean()) out.boolParams[it.key()] = it.value().get<bool>();
                }
            }
        }

        entt::entity instantiateRecursive(Scene& scene, AssetManager* assets,
                                          const std::string& prefabPath,
                                          const glm::vec3* worldPos,
                                          const ReflectedComponentMap* rootOverrides,
                                          const PrefabNode* nestedNodeOverrides,
                                          std::vector<std::string>& activeStack,
                                          int maxDepth) {
            if (static_cast<int>(activeStack.size()) >= maxDepth) {
                CSE_LOG_ERROR("Prefab", "Max nesting depth exceeded while instantiating '" + prefabPath + "'");
                return entt::null;
            }
            for (const auto& active : activeStack) {
                if (active == prefabPath) {
                    CSE_LOG_ERROR("Prefab", "Cyclic nested prefab reference detected: '" + prefabPath + "'");
                    return entt::null;
                }
            }

            PrefabAsset asset;
            std::string err;
            if (!PrefabSystem::Load(prefabPath, asset, &err)) {
                CSE_LOG_ERROR("Prefab", "Failed to load prefab '" + prefabPath + "': " + err);
                return entt::null;
            }
            if (asset.nodes.empty()) {
                CSE_LOG_ERROR("Prefab", "Prefab '" + prefabPath + "' contains no nodes");
                return entt::null;
            }

            activeStack.push_back(prefabPath);

            auto& reg = scene.registry;
            const auto& cr = ComponentRegistry::Instance();
            std::vector<entt::entity> spawned(asset.nodes.size(), static_cast<entt::entity>(entt::null));

            for (std::size_t i = 0; i < asset.nodes.size(); ++i) {
                const PrefabNode& node = asset.nodes[i];
                entt::entity ent = entt::null;

                if (!node.nestedPrefabPath.empty()) {
                    ent = instantiateRecursive(scene, assets, node.nestedPrefabPath,
                                               nullptr, &node.components, &node, activeStack, maxDepth);
                    if (ent == entt::null) {
                        // Clean up already-spawned entities on nested failure.
                        for (auto prev : spawned) {
                            if (prev != entt::null && reg.valid(prev)) reg.destroy(prev);
                        }
                        activeStack.pop_back();
                        return entt::null;
                    }
                } else {
                    ent = reg.create();
                    cr.ApplyEntity(reg, ent, node.components, /*onlyDynamic=*/false);
                    if (!reg.all_of<Transform>(ent)) {
                        reg.emplace<Transform>(ent);
                    }
                    if (node.hasScriptProps) {
                        copyScriptProps(node.scriptProps, reg.get_or_emplace<ScriptComponent>(ent));
                    }
                    if (node.hasAnimatorGraph) {
                        copyAnimatorGraph(node.animatorGraph, reg.get_or_emplace<AnimatorComponent>(ent));
                    }
                    if (node.hasModelComponent) {
                        ModelComponent mc{};
                        if (!node.modelPath.empty() && assets) {
                            if (auto m = assets->GetModel(node.modelPath); m && !m->Meshes().empty()) {
                                mc.model = m;
                                // EV2.5: OpenGL ForwardOpaquePass views <Transform, ModelComponent, AABB>.
                                // Generate bounds from the loaded model exactly as SceneSerializer does.
                                reg.emplace_or_replace<AABB>(ent, generateAABB(*m));
                            }
                        }
                        reg.emplace_or_replace<ModelComponent>(ent, std::move(mc));
                    }
                    PrefabInstance pi;
                    pi.prefabPath = prefabPath;
                    pi.nodeId = node.nodeId;
                    pi.isRoot = (i == 0);
                    reg.emplace_or_replace<PrefabInstance>(ent, std::move(pi));
                }

                if (node.parentIndex >= 0 &&
                    static_cast<std::size_t>(node.parentIndex) < i &&
                    spawned[static_cast<std::size_t>(node.parentIndex)] != entt::null) {
                    reg.emplace_or_replace<Parent>(
                        ent, Parent{ spawned[static_cast<std::size_t>(node.parentIndex)] });
                }

                spawned[i] = ent;
            }

            entt::entity rootEnt = spawned[0];
            if (rootOverrides && !rootOverrides->empty()) {
                cr.ApplyOverrides(reg, rootEnt, *rootOverrides);
            }
            if (nestedNodeOverrides) {
                if (nestedNodeOverrides->hasScriptProps) {
                    mergeScriptProps(nestedNodeOverrides->scriptProps,
                                     reg.get_or_emplace<ScriptComponent>(rootEnt));
                }
                if (nestedNodeOverrides->hasAnimatorGraph) {
                    mergeAnimatorGraph(nestedNodeOverrides->animatorGraph,
                                       reg.get_or_emplace<AnimatorComponent>(rootEnt));
                }
            }
            if (worldPos) {
                auto& xf = reg.get_or_emplace<Transform>(rootEnt);
                xf.position = *worldPos;
                xf.dirty = true;
            }

            activeStack.pop_back();
            return rootEnt;
        }
    } // namespace

    const PrefabNode* PrefabAsset::FindNode(const std::string& nodeId) const {
        for (const auto& n : nodes) {
            if (n.nodeId == nodeId) return &n;
        }
        return nullptr;
    }

    void PrefabSystem::RegisterPrefabComponent() {
        auto& cr = ComponentRegistry::Instance();
        if (cr.Find("PrefabInstance")) return;
        ComponentBuilder<PrefabInstance>("PrefabInstance", "Prefab Instance", "Core", true, false)
            .Field("prefabPath", "Prefab Asset", &PrefabInstance::prefabPath, FieldType::AssetPath, 0.f, 0.f, 0.1f, true)
            .Field("nodeId",     "Node ID",      &PrefabInstance::nodeId,     FieldType::String,    0.f, 0.f, 0.1f, true)
            .Field("isRoot",     "Is Root",      &PrefabInstance::isRoot,     FieldType::Bool,      0.f, 0.f, 0.1f, true)
            .Register();
    }

    PrefabAsset PrefabSystem::CaptureFromEntity(const entt::registry& reg, entt::entity root) {
        RegisterPrefabComponent();
        PrefabAsset asset;
        if (!reg.valid(root)) return asset;

        if (const auto* n = reg.try_get<Name>(root)) {
            asset.name = n->value;
        } else {
            asset.name = "Prefab";
        }

        const auto& cr = ComponentRegistry::Instance();

        std::function<void(entt::entity, int, const std::string&)> captureNode =
            [&](entt::entity e, int parentIdx, const std::string& nodeId) {
                PrefabNode node;
                node.nodeId = nodeId;
                node.parentIndex = parentIdx;

                const auto* pi = reg.try_get<PrefabInstance>(e);
                const bool isNestedRoot = (parentIdx >= 0 && pi && pi->isRoot && !pi->prefabPath.empty());

                auto captured = cr.CaptureEntity(reg, e, /*onlyDynamic=*/false);
                captured.erase("PrefabInstance");

                if (isNestedRoot) {
                    node.nestedPrefabPath = pi->prefabPath;
                    PrefabAsset nestedAsset;
                    if (Load(pi->prefabPath, nestedAsset) && !nestedAsset.nodes.empty()) {
                        node.components = ComponentRegistry::DiffComponents(nestedAsset.nodes[0].components, captured);
                        if (const auto* sc = reg.try_get<ScriptComponent>(e)) {
                            node.hasScriptProps = diffScriptProps(nestedAsset.nodes[0].scriptProps, *sc, node.scriptProps);
                        }
                        if (const auto* ac = reg.try_get<AnimatorComponent>(e)) {
                            node.hasAnimatorGraph = diffAnimatorGraph(nestedAsset.nodes[0].animatorGraph, *ac, node.animatorGraph);
                        }
                    } else {
                        node.components = std::move(captured);
                        if (const auto* sc = reg.try_get<ScriptComponent>(e); sc && hasAnyScriptProps(*sc)) {
                            node.hasScriptProps = true;
                            copyScriptProps(*sc, node.scriptProps);
                        }
                        if (const auto* ac = reg.try_get<AnimatorComponent>(e); ac && hasAnyAnimatorGraph(*ac)) {
                            node.hasAnimatorGraph = true;
                            copyAnimatorGraph(*ac, node.animatorGraph);
                        }
                    }
                    asset.nodes.push_back(std::move(node));
                    return; // nested prefab owns its own subtree
                }

                node.components = std::move(captured);
                if (const auto* sc = reg.try_get<ScriptComponent>(e); sc && hasAnyScriptProps(*sc)) {
                    node.hasScriptProps = true;
                    copyScriptProps(*sc, node.scriptProps);
                }
                if (const auto* ac = reg.try_get<AnimatorComponent>(e); ac && hasAnyAnimatorGraph(*ac)) {
                    node.hasAnimatorGraph = true;
                    copyAnimatorGraph(*ac, node.animatorGraph);
                }
                if (const auto* mc = reg.try_get<ModelComponent>(e)) {
                    node.hasModelComponent = true;
                    if (mc->model) node.modelPath = mc->model->SourcePath();
                }

                const int myIdx = static_cast<int>(asset.nodes.size());
                asset.nodes.push_back(std::move(node));

                const auto kids = childrenOf(reg, e);
                for (std::size_t ci = 0; ci < kids.size(); ++ci) {
                    std::string childId = nodeId + "/" + std::to_string(ci);
                    if (const auto* cn = reg.try_get<Name>(kids[ci]); cn && !cn->value.empty()) {
                        childId = nodeId + "/" + cn->value + "#" + std::to_string(ci);
                    }
                    captureNode(kids[ci], myIdx, childId);
                }
            };

        captureNode(root, -1, "root");
        return asset;
    }

    bool PrefabSystem::Save(const PrefabAsset& prefab, const std::string& path) {
        try {
            const std::filesystem::path p(path);
            if (p.has_parent_path()) {
                std::error_code ec;
                std::filesystem::create_directories(p.parent_path(), ec);
            }

            json root;
            root["version"] = prefab.version;
            root["name"] = prefab.name;

            json jnodes = json::array();
            for (const auto& n : prefab.nodes) {
                json jn;
                jn["nodeId"] = n.nodeId;
                jn["parentIndex"] = n.parentIndex;
                if (n.hasModelComponent) {
                    jn["modelPath"] = n.modelPath;
                }
                if (!n.nestedPrefabPath.empty()) {
                    jn["nestedPrefab"] = n.nestedPrefabPath;
                }
                if (n.hasScriptProps && hasAnyScriptProps(n.scriptProps)) {
                    jn["scriptProps"] = scriptPropsToJson(n.scriptProps);
                }
                if (n.hasAnimatorGraph && hasAnyAnimatorGraph(n.animatorGraph)) {
                    jn["animatorGraph"] = animatorGraphToJson(n.animatorGraph);
                }
                json jcomps = json::object();
                for (const auto& [compName, fields] : n.components) {
                    json jf = json::object();
                    for (const auto& [fieldName, val] : fields) {
                        jf[fieldName] = propToJson(val);
                    }
                    jcomps[compName] = std::move(jf);
                }
                jn["components"] = std::move(jcomps);
                jnodes.push_back(std::move(jn));
            }
            root["nodes"] = std::move(jnodes);

            std::ofstream out(path);
            if (!out) return false;
            out << root.dump(2) << "\n";
            return static_cast<bool>(out);
        } catch (const std::exception& ex) {
            CSE_LOG_ERROR("Prefab", std::string("Save failed for '") + path + "': " + ex.what());
            return false;
        }
    }

    bool PrefabSystem::Load(const std::string& path, PrefabAsset& out, std::string* err) {
        RegisterPrefabComponent();
        try {
            std::string text;
            std::ifstream in(path);
            if (in) {
                text.assign((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
            } else if (!VirtualFileSystem::Global().ReadText(path, text)) {
                if (err) *err = "cannot open file";
                return false;
            }
            json root = json::parse(text);
            if (!root.is_object() || !root.contains("nodes") || !root["nodes"].is_array()) {
                if (err) *err = "missing 'nodes' array";
                return false;
            }

            PrefabAsset parsed;
            parsed.version = root.value("version", PrefabAsset::kVersion);
            parsed.name = root.value("name", std::string("Prefab"));

            const auto& cr = ComponentRegistry::Instance();
            for (const auto& jn : root["nodes"]) {
                if (!jn.is_object()) continue;
                PrefabNode node;
                node.nodeId = jn.value("nodeId", std::string("root"));
                node.parentIndex = jn.value("parentIndex", -1);
                if (jn.contains("modelPath") && jn["modelPath"].is_string()) {
                    node.hasModelComponent = true;
                    node.modelPath = jn["modelPath"].get<std::string>();
                }
                if (jn.contains("nestedPrefab") && jn["nestedPrefab"].is_string()) {
                    node.nestedPrefabPath = jn["nestedPrefab"].get<std::string>();
                }
                if (jn.contains("scriptProps") && jn["scriptProps"].is_object()) {
                    jsonToScriptProps(jn["scriptProps"], node.scriptProps);
                    node.hasScriptProps = hasAnyScriptProps(node.scriptProps);
                }
                if (jn.contains("animatorGraph") && jn["animatorGraph"].is_object()) {
                    jsonToAnimatorGraph(jn["animatorGraph"], node.animatorGraph);
                    node.hasAnimatorGraph = hasAnyAnimatorGraph(node.animatorGraph);
                }
                if (jn.contains("components") && jn["components"].is_object()) {
                    for (auto cit = jn["components"].begin(); cit != jn["components"].end(); ++cit) {
                        const ComponentMeta* cm = cr.Find(cit.key());
                        if (!cm || !cit.value().is_object()) continue;
                        ReflectedFieldMap fmap;
                        for (auto fit = cit.value().begin(); fit != cit.value().end(); ++fit) {
                            const FieldMeta* fm = cm->FindField(fit.key());
                            if (!fm || !fm->serializable) continue;
                            PropertyValue pv;
                            if (jsonToProp(fit.value(), fm->type, pv)) {
                                fmap.emplace(fit.key(), std::move(pv));
                            }
                        }
                        node.components.emplace(cm->name, std::move(fmap));
                    }
                }
                parsed.nodes.push_back(std::move(node));
            }

            out = std::move(parsed);
            return true;
        } catch (const std::exception& ex) {
            if (err) *err = ex.what();
            return false;
        }
    }

    entt::entity PrefabSystem::Instantiate(Scene& scene, AssetManager* assets,
                                           const std::string& prefabPath,
                                           const glm::vec3* worldPos,
                                           const ReflectedComponentMap* rootOverrides,
                                           int maxDepth) {
        RegisterPrefabComponent();
        std::vector<std::string> stack;
        entt::entity root = instantiateRecursive(scene, assets, prefabPath,
                                                 worldPos, rootOverrides, nullptr, stack, maxDepth);
        if (root != entt::null) {
            scene.UpdateTransforms();
        }
        return root;
    }

    ReflectedComponentMap PrefabSystem::ComputeNodeOverrides(const entt::registry& reg,
                                                             entt::entity instanceEntity,
                                                             const PrefabAsset& prefab) {
        if (!reg.valid(instanceEntity)) return {};
        std::string nodeId = "root";
        if (const auto* pi = reg.try_get<PrefabInstance>(instanceEntity)) {
            nodeId = pi->nodeId;
        }
        const PrefabNode* baseNode = prefab.FindNode(nodeId);
        if (!baseNode) return {};

        auto live = ComponentRegistry::Instance().CaptureEntity(reg, instanceEntity, /*onlyDynamic=*/false);
        live.erase("PrefabInstance");
        return ComponentRegistry::DiffComponents(baseNode->components, live);
    }

    bool PrefabSystem::RevertNode(entt::registry& reg, AssetManager* assets,
                                  entt::entity instanceEntity, const PrefabAsset& prefab,
                                  bool preserveRootPosition) {
        if (!reg.valid(instanceEntity)) return false;
        const auto* pi = reg.try_get<PrefabInstance>(instanceEntity);
        const std::string nodeId = pi ? pi->nodeId : std::string("root");
        const bool isRoot = pi ? pi->isRoot : true;
        const PrefabNode* baseNode = prefab.FindNode(nodeId);
        if (!baseNode) return false;

        glm::vec3 savedPos{ 0.f };
        bool hadPos = false;
        if (preserveRootPosition && isRoot) {
            if (const auto* xf = reg.try_get<Transform>(instanceEntity)) {
                savedPos = xf->position;
                hadPos = true;
            }
        }

        PrefabInstance preservedPi = pi ? *pi : PrefabInstance{};
        const bool hadPi = (pi != nullptr);

        ComponentRegistry::Instance().ApplyEntity(reg, instanceEntity, baseNode->components, /*onlyDynamic=*/false);

        if (auto* sc = reg.try_get<ScriptComponent>(instanceEntity)) {
            if (baseNode->hasScriptProps) {
                copyScriptProps(baseNode->scriptProps, *sc);
            } else {
                clearScriptProps(*sc);
            }
        } else if (baseNode->hasScriptProps) {
            copyScriptProps(baseNode->scriptProps, reg.emplace<ScriptComponent>(instanceEntity));
        }

        if (auto* ac = reg.try_get<AnimatorComponent>(instanceEntity)) {
            if (baseNode->hasAnimatorGraph) {
                copyAnimatorGraph(baseNode->animatorGraph, *ac);
            } else {
                clearAnimatorGraph(*ac);
            }
        } else if (baseNode->hasAnimatorGraph) {
            copyAnimatorGraph(baseNode->animatorGraph, reg.emplace<AnimatorComponent>(instanceEntity));
        }

        if (hadPi) {
            reg.emplace_or_replace<PrefabInstance>(instanceEntity, preservedPi);
        }
        if (baseNode->hasModelComponent) {
            ModelComponent mc{};
            if (!baseNode->modelPath.empty() && assets) {
                if (auto m = assets->GetModel(baseNode->modelPath); m && !m->Meshes().empty()) {
                    mc.model = m;
                    reg.emplace_or_replace<AABB>(instanceEntity, generateAABB(*m));
                } else {
                    reg.remove<AABB>(instanceEntity);
                }
            } else {
                reg.remove<AABB>(instanceEntity);
            }
            reg.emplace_or_replace<ModelComponent>(instanceEntity, std::move(mc));
        } else {
            reg.remove<ModelComponent>(instanceEntity);
            reg.remove<AABB>(instanceEntity);
        }

        if (hadPos) {
            auto& xf = reg.get_or_emplace<Transform>(instanceEntity);
            xf.position = savedPos;
            xf.dirty = true;
        }
        return true;
    }

    bool PrefabSystem::ApplyToPrefab(const entt::registry& reg, entt::entity instanceRoot,
                                     const std::string& prefabPath) {
        if (!reg.valid(instanceRoot) || prefabPath.empty()) return false;
        PrefabAsset updated = CaptureFromEntity(reg, instanceRoot);
        return Save(updated, prefabPath);
    }

    std::string PrefabSystem::SuggestPrefabPath(const entt::registry& reg, entt::entity root,
                                                const std::string& targetDir) {
        std::string rawName = "Prefab";
        if (reg.valid(root)) {
            if (const auto* n = reg.try_get<Name>(root); n && !n->value.empty()) {
                rawName = n->value;
            }
        }

        std::string stem;
        stem.reserve(rawName.size());
        bool prevUnderscore = false;
        for (unsigned char ch : rawName) {
            if (std::isalnum(ch) || ch == '-') {
                stem.push_back(static_cast<char>(ch));
                prevUnderscore = false;
            } else if (!prevUnderscore && !stem.empty()) {
                stem.push_back('_');
                prevUnderscore = true;
            }
        }
        while (!stem.empty() && stem.back() == '_') stem.pop_back();
        if (stem.empty()) stem = "Prefab";

        std::string dir = targetDir.empty() ? std::string("Exported/Prefabs") : targetDir;
        std::replace(dir.begin(), dir.end(), '\\', '/');
        while (dir.size() > 1 && dir.back() == '/') dir.pop_back();

        auto makeCandidate = [&](int suffix) -> std::string {
            std::string file = (suffix == 0) ? (stem + ".prefab")
                                             : (stem + "_" + std::to_string(suffix) + ".prefab");
            return dir.empty() ? file : (dir + "/" + file);
        };

        std::error_code ec;
        for (int i = 0; i < 10000; ++i) {
            const std::string cand = makeCandidate(i);
            if (!std::filesystem::exists(std::filesystem::path(cand), ec)) {
                return cand;
            }
        }
        return makeCandidate(0);
    }

    bool PrefabSystem::SaveAsPrefab(entt::registry& reg, entt::entity root,
                                    const std::string& path, bool linkInstance) {
        RegisterPrefabComponent();
        if (!reg.valid(root) || path.empty()) return false;

        PrefabAsset asset = CaptureFromEntity(reg, root);
        if (asset.nodes.empty() || !Save(asset, path)) return false;

        if (linkInstance) {
            const std::string normPath = std::filesystem::path(path).generic_string();
            std::function<void(entt::entity, int, const std::string&)> stampLinks =
                [&](entt::entity e, int depth, const std::string& nodeId) {
                    if (depth > 0) {
                        if (const auto* pi = reg.try_get<PrefabInstance>(e);
                            pi && pi->isRoot && !pi->prefabPath.empty()) {
                            return; // nested prefab keeps ownership of its own subtree
                        }
                    }
                    reg.emplace_or_replace<PrefabInstance>(
                        e, PrefabInstance{ normPath, nodeId, depth == 0 });

                    const auto kids = childrenOf(reg, e);
                    for (std::size_t ci = 0; ci < kids.size(); ++ci) {
                        std::string childId = nodeId + "/" + std::to_string(ci);
                        if (const auto* cn = reg.try_get<Name>(kids[ci]); cn && !cn->value.empty()) {
                            childId = nodeId + "/" + cn->value + "#" + std::to_string(ci);
                        }
                        stampLinks(kids[ci], depth + 1, childId);
                    }
                };
            stampLinks(root, 0, "root");
        }
        return true;
    }

} // namespace MyCoreEngine
