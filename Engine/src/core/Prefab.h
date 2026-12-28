#pragma once
// Prefabs & Nested Prefabs with sparse property overrides.
//
// Built directly on ComponentRegistry so every built-in and custom reflected
// component participates automatically in Prefab capture, instantiation,
// nested-prefab diffs, Apply, and Revert.

#include "Core.h"
#include "Reflection.h"
#include "../anim/AnimationStateMachine.h"
#include "../script/ScriptComponent.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <string>
#include <vector>

namespace MyCoreEngine {

    class Scene;
    class AssetManager;

    // Attached to entities spawned from a .prefab asset. Registered in
    // ComponentRegistry (dynamic) so it automatically appears in the Inspector,
    // round-trips through SceneSerializer, and survives Undo/Play-Stop.
    struct PrefabInstance {
        std::string prefabPath;
        std::string nodeId = "root";
        bool        isRoot = true;
    };

    struct ENGINE_API PrefabNode {
        std::string           nodeId;
        int                   parentIndex = -1; // -1 = root node
        bool                  hasModelComponent = false;
        std::string           modelPath;
        // When non-empty, this node instantiates another .prefab asset and
        // `components` holds sparse overrides applied on top of its root.
        std::string           nestedPrefabPath;
        ReflectedComponentMap components;
        // Non-reflected authored payloads preserved alongside reflected fields (EV2.5):
        // ScriptComponent [SerializeField] maps and AnimatorComponent state/transition graph.
        bool                  hasScriptProps = false;
        ScriptComponent       scriptProps;
        bool                  hasAnimatorGraph = false;
        AnimatorComponent     animatorGraph;
    };

    struct ENGINE_API PrefabAsset {
        static constexpr int kVersion = 1;

        int                     version = kVersion;
        std::string             name;
        std::vector<PrefabNode> nodes;

        const PrefabNode* FindNode(const std::string& nodeId) const;
    };

    class ENGINE_API PrefabSystem {
    public:
        // Registers PrefabInstance in ComponentRegistry (idempotent; also called
        // by ComponentRegistry's builtin registration).
        static void RegisterPrefabComponent();

        // Captures `root` and all Parent-linked descendants into a PrefabAsset.
        // Descendants that are themselves roots of another PrefabInstance are
        // captured as nested prefab references with sparse override diffs.
        static PrefabAsset CaptureFromEntity(const entt::registry& reg, entt::entity root);

        static bool Save(const PrefabAsset& prefab, const std::string& path);
        static bool Load(const std::string& path, PrefabAsset& out, std::string* err = nullptr);

        // Instantiates a prefab (resolving nested prefabs recursively with
        // cycle detection). Returns the spawned root entity, or entt::null on
        // error. `assets` may be null for headless/unit-test instantiation.
        static entt::entity Instantiate(Scene& scene, AssetManager* assets,
                                        const std::string& prefabPath,
                                        const glm::vec3* worldPos = nullptr,
                                        const ReflectedComponentMap* rootOverrides = nullptr,
                                        int maxDepth = 8);

        // Computes sparse property overrides on `instanceEntity` relative to
        // its matching node in `prefab`.
        static ReflectedComponentMap ComputeNodeOverrides(const entt::registry& reg,
                                                          entt::entity instanceEntity,
                                                          const PrefabAsset& prefab);

        // Restores `instanceEntity`'s reflected components to the prefab node
        // defaults (optionally preserving the root entity's world position).
        static bool RevertNode(entt::registry& reg, AssetManager* assets,
                               entt::entity instanceEntity, const PrefabAsset& prefab,
                               bool preserveRootPosition = true);

        // Re-captures the live instance subtree and writes it back to `prefabPath`.
        static bool ApplyToPrefab(const entt::registry& reg, entt::entity instanceRoot,
                                  const std::string& prefabPath);

        // Suggests a unique, sanitized `<targetDir>/<EntityName>.prefab` path
        // (appending `_1`, `_2`, ... if a file already exists at that path).
        static std::string SuggestPrefabPath(const entt::registry& reg, entt::entity root,
                                             const std::string& targetDir = "Exported/Prefabs");

        // Captures `root` (and its Parent-linked subtree) and writes it to `path`.
        // When `linkInstance` is true, stamps PrefabInstance links onto `root` and
        // its non-nested descendants so Revert/Apply/Overrides work immediately.
        static bool SaveAsPrefab(entt::registry& reg, entt::entity root,
                                 const std::string& path, bool linkInstance = true);
    };

} // namespace MyCoreEngine
