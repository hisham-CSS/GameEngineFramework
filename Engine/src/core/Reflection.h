#pragma once
// Single-source ECS Component Reflection Registry.
//
// Each component declares its fields ONCE via ComponentRegistry::Instance().
// Inspector UI, SceneSerializer (generic/custom components), UndoHistory
// snapshots, Prefab property-override diffs, and IScriptHost v2 property access
// all read this same metadata table — eliminating the 5-file manual wiring
// previously required for every new component.
//
// Public surface is nlohmann_json-free (uses std::variant PropertyValue) so
// Engine.h stays lightweight and keeps JSON private to Engine.dll.

#include "Core.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace MyCoreEngine {

    enum class FieldType : uint8_t {
        Bool = 0,
        Int,
        Float,
        Vec2,
        Vec3,
        Vec4,
        Color3,
        Color4,
        String,
        Enum,
        AssetPath
    };

    using PropertyValue = std::variant<
        bool,
        int,
        float,
        glm::vec2,
        glm::vec3,
        glm::vec4,
        std::string
    >;

    ENGINE_API bool PropertyValuesEqual(const PropertyValue& a, const PropertyValue& b);

    struct ENGINE_API FieldMeta {
        std::string name;         // stable serialization / script key
        std::string displayName;  // human-facing Inspector label
        FieldType   type = FieldType::Float;
        float       minVal = 0.0f;
        float       maxVal = 0.0f; // minVal == maxVal => unclamped drag
        float       step   = 0.1f;
        bool        readOnly = false;
        bool        serializable = true;
        std::vector<std::pair<std::string, int>> enumOptions;

        std::function<PropertyValue(const void*)> getter;
        std::function<void(void*, const PropertyValue&)> setter;
    };

    struct ENGINE_API ComponentMeta {
        std::string name;         // canonical key (e.g. "LightComponent")
        std::string displayName;  // Inspector heading (e.g. "Light")
        std::string category = "General";
        bool        removable = true;
        bool        isTag = false;
        // Built-in components with dedicated v1 JSON/Inspector paths set
        // `builtinHandled = true` so generic Inspector/Serializer loops don't
        // draw or serialize them twice while still exposing full field reflection
        // to Prefabs, Scripts, and tooling.
        bool        builtinHandled = false;

        std::vector<FieldMeta> fields;

        std::function<bool(const entt::registry&, entt::entity)>             has;
        std::function<void*(entt::registry&, entt::entity)>                  get;
        std::function<const void*(const entt::registry&, entt::entity)>      getConst;
        std::function<void*(entt::registry&, entt::entity)>                  emplaceDefault;
        std::function<void(entt::registry&, entt::entity)>                   remove;

        const FieldMeta* FindField(const std::string& fieldName) const;
    };

    // Captured field-value map for one reflected component: fieldName -> value.
    using ReflectedFieldMap = std::unordered_map<std::string, PropertyValue>;
    // Captured component set for one entity: componentName -> field map.
    using ReflectedComponentMap = std::unordered_map<std::string, ReflectedFieldMap>;

    class ENGINE_API ComponentRegistry {
    public:
        // Shared singleton owned by Engine.dll, pre-populated with all built-in
        // engine components on first access.
        static ComponentRegistry& Instance();

        // Registers or replaces a component descriptor by canonical name.
        void Register(ComponentMeta meta);

        // Removes a descriptor (useful for hot-reloaded script/plugin types).
        void Unregister(const std::string& name);

        const ComponentMeta* Find(const std::string& name) const;
        const std::vector<ComponentMeta>& All() const { return components_; }

        // ---- Reflection helpers over an entity ----
        bool GetFieldValue(const entt::registry& reg, entt::entity e,
                           const std::string& compName, const std::string& fieldName,
                           PropertyValue& out) const;
        bool SetFieldValue(entt::registry& reg, entt::entity e,
                           const std::string& compName, const std::string& fieldName,
                           const PropertyValue& value) const;

        // Captures all present registered components (optionally skipping
        // `builtinHandled` ones when only dynamic/extension components are needed).
        ReflectedComponentMap CaptureEntity(const entt::registry& reg, entt::entity e,
                                            bool onlyDynamic = false) const;

        // Restores captured components onto `e` (removing any registered
        // component in the same scope that is absent from `data`).
        void ApplyEntity(entt::registry& reg, entt::entity e,
                         const ReflectedComponentMap& data,
                         bool onlyDynamic = false) const;

        // Computes sparse overrides: components/fields in `instance` that differ
        // from `base` (plus components added on `instance`).
        static ReflectedComponentMap DiffComponents(const ReflectedComponentMap& base,
                                                    const ReflectedComponentMap& instance);

        // Applies sparse overrides on top of an entity without removing
        // unmentioned components.
        void ApplyOverrides(entt::registry& reg, entt::entity e,
                            const ReflectedComponentMap& overrides) const;

        // Compares two captured component maps for value equality.
        static bool MapsEqual(const ReflectedComponentMap& a, const ReflectedComponentMap& b);

    private:
        ComponentRegistry();
        void registerBuiltins_();

        std::vector<ComponentMeta> components_;
        std::unordered_map<std::string, std::size_t> byName_;
    };

    // Ergonomic builder for registering any C++ component struct with one line per field.
    template <typename T>
    class ComponentBuilder {
    public:
        ComponentBuilder(std::string name, std::string displayName,
                         std::string category = "General",
                         bool removable = true,
                         bool builtinHandled = false) {
            meta_.name = std::move(name);
            meta_.displayName = std::move(displayName);
            meta_.category = std::move(category);
            meta_.removable = removable;
            meta_.builtinHandled = builtinHandled;
            meta_.isTag = std::is_empty_v<T>;

            meta_.has = [](const entt::registry& r, entt::entity e) {
                return r.valid(e) && r.all_of<T>(e);
            };
            if constexpr (!std::is_empty_v<T>) {
                meta_.get = [](entt::registry& r, entt::entity e) -> void* {
                    return r.try_get<T>(e);
                };
                meta_.getConst = [](const entt::registry& r, entt::entity e) -> const void* {
                    return r.try_get<T>(e);
                };
                meta_.emplaceDefault = [](entt::registry& r, entt::entity e) -> void* {
                    return &r.get_or_emplace<T>(e);
                };
            } else {
                meta_.get = [](entt::registry&, entt::entity) -> void* { return nullptr; };
                meta_.getConst = [](const entt::registry&, entt::entity) -> const void* { return nullptr; };
                meta_.emplaceDefault = [](entt::registry& r, entt::entity e) -> void* {
                    r.emplace_or_replace<T>(e);
                    return nullptr;
                };
            }
            meta_.remove = [](entt::registry& r, entt::entity e) {
                if (r.valid(e)) r.remove<T>(e);
            };
        }

        template <typename MemberT>
        ComponentBuilder& Field(std::string name, std::string displayName,
                                MemberT T::* member, FieldType type,
                                float minVal = 0.0f, float maxVal = 0.0f, float step = 0.1f,
                                bool readOnly = false) {
            FieldMeta f;
            f.name = std::move(name);
            f.displayName = std::move(displayName);
            f.type = type;
            f.minVal = minVal;
            f.maxVal = maxVal;
            f.step = step;
            f.readOnly = readOnly;
            f.getter = [member](const void* p) -> PropertyValue {
                const T& obj = *static_cast<const T*>(p);
                if constexpr (std::is_enum_v<MemberT>) {
                    return static_cast<int>(obj.*member);
                } else {
                    return obj.*member;
                }
            };
            f.setter = [member](void* p, const PropertyValue& v) {
                T& obj = *static_cast<T*>(p);
                if constexpr (std::is_enum_v<MemberT>) {
                    if (const auto* iv = std::get_if<int>(&v)) {
                        obj.*member = static_cast<MemberT>(*iv);
                    }
                } else {
                    if (const auto* mv = std::get_if<MemberT>(&v)) {
                        obj.*member = *mv;
                    }
                }
            };
            meta_.fields.push_back(std::move(f));
            return *this;
        }

        template <typename EnumT>
        ComponentBuilder& EnumField(std::string name, std::string displayName,
                                    EnumT T::* member,
                                    std::vector<std::pair<std::string, int>> options) {
            Field(std::move(name), std::move(displayName), member, FieldType::Enum);
            meta_.fields.back().enumOptions = std::move(options);
            return *this;
        }

        ComponentMeta Build() { return std::move(meta_); }
        void Register() { ComponentRegistry::Instance().Register(std::move(meta_)); }

    private:
        ComponentMeta meta_;
    };

} // namespace MyCoreEngine
