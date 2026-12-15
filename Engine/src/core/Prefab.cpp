#include "Prefab.h"

#include "AssetManager.h"
#include "Components.h"
#include "Log.h"
#include "Model.h"
#include "Scene.h"

#include <nlohmann/json.hpp>

#include <algorithm>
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

        entt::entity instantiateRecursive(Scene& scene, AssetManager* assets,
                                          const std::string& prefabPath,
                                          const glm::vec3* worldPos,
                                          const ReflectedComponentMap* rootOverrides,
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
                                               nullptr, &node.components, activeStack, maxDepth);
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
                    if (node.hasModelComponent) {
                        ModelComponent mc{};
                        if (!node.modelPath.empty() && assets) {
                            if (auto m = assets->GetModel(node.modelPath); m && !m->Meshes().empty()) {
                                mc.model = m;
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
                    } else {
                        node.components = std::move(captured);
                    }
                    asset.nodes.push_back(std::move(node));
                    return; // nested prefab owns its own subtree
                }

                node.components = std::move(captured);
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
            std::ifstream in(path);
            if (!in) {
                if (err) *err = "cannot open file";
                return false;
            }
            json root = json::parse(in);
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
                                                 worldPos, rootOverrides, stack, maxDepth);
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

        if (hadPi) {
            reg.emplace_or_replace<PrefabInstance>(instanceEntity, preservedPi);
        }
        if (baseNode->hasModelComponent) {
            ModelComponent mc{};
            if (!baseNode->modelPath.empty() && assets) {
                if (auto m = assets->GetModel(baseNode->modelPath); m && !m->Meshes().empty()) {
                    mc.model = m;
                }
            }
            reg.emplace_or_replace<ModelComponent>(instanceEntity, std::move(mc));
        } else {
            reg.remove<ModelComponent>(instanceEntity);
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

} // namespace MyCoreEngine
