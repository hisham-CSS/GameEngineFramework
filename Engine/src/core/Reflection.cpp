#include "Reflection.h"

#include "Components.h"
#include "Scene.h"
#include "../physics/PhysicsComponents.h"
#include "../script/ScriptComponent.h"
#include "../audio/AudioComponents.h"
#include "../ui/UIComponent.h"

#include <cmath>

namespace MyCoreEngine {

    namespace {
        bool floatEq(float a, float b) {
            return std::fabs(a - b) <= 1e-6f;
        }
    }

    bool PropertyValuesEqual(const PropertyValue& a, const PropertyValue& b) {
        if (a.index() != b.index()) return false;
        if (const auto* av = std::get_if<bool>(&a))        return *av == std::get<bool>(b);
        if (const auto* av = std::get_if<int>(&a))         return *av == std::get<int>(b);
        if (const auto* av = std::get_if<float>(&a))       return floatEq(*av, std::get<float>(b));
        if (const auto* av = std::get_if<glm::vec2>(&a)) {
            const auto& bv = std::get<glm::vec2>(b);
            return floatEq(av->x, bv.x) && floatEq(av->y, bv.y);
        }
        if (const auto* av = std::get_if<glm::vec3>(&a)) {
            const auto& bv = std::get<glm::vec3>(b);
            return floatEq(av->x, bv.x) && floatEq(av->y, bv.y) && floatEq(av->z, bv.z);
        }
        if (const auto* av = std::get_if<glm::vec4>(&a)) {
            const auto& bv = std::get<glm::vec4>(b);
            return floatEq(av->x, bv.x) && floatEq(av->y, bv.y) &&
                   floatEq(av->z, bv.z) && floatEq(av->w, bv.w);
        }
        if (const auto* av = std::get_if<std::string>(&a)) return *av == std::get<std::string>(b);
        return false;
    }

    const FieldMeta* ComponentMeta::FindField(const std::string& fieldName) const {
        for (const auto& f : fields) {
            if (f.name == fieldName) return &f;
        }
        return nullptr;
    }

    ComponentRegistry& ComponentRegistry::Instance() {
        static ComponentRegistry instance;
        return instance;
    }

    ComponentRegistry::ComponentRegistry() {
        registerBuiltins_();
    }

    void ComponentRegistry::Register(ComponentMeta meta) {
        auto it = byName_.find(meta.name);
        if (it != byName_.end()) {
            components_[it->second] = std::move(meta);
        } else {
            const std::size_t idx = components_.size();
            byName_.emplace(meta.name, idx);
            components_.push_back(std::move(meta));
        }
    }

    void ComponentRegistry::Unregister(const std::string& name) {
        auto it = byName_.find(name);
        if (it == byName_.end()) return;
        const std::size_t idx = it->second;
        components_.erase(components_.begin() + static_cast<std::ptrdiff_t>(idx));
        byName_.clear();
        for (std::size_t i = 0; i < components_.size(); ++i) {
            byName_.emplace(components_[i].name, i);
        }
    }

    const ComponentMeta* ComponentRegistry::Find(const std::string& name) const {
        auto it = byName_.find(name);
        if (it == byName_.end()) return nullptr;
        return &components_[it->second];
    }

    bool ComponentRegistry::GetFieldValue(const entt::registry& reg, entt::entity e,
                                          const std::string& compName, const std::string& fieldName,
                                          PropertyValue& out) const {
        const ComponentMeta* cm = Find(compName);
        if (!cm || !cm->has || !cm->has(reg, e) || !cm->getConst) return false;
        const FieldMeta* fm = cm->FindField(fieldName);
        if (!fm || !fm->getter) return false;
        const void* ptr = cm->getConst(reg, e);
        if (!ptr) return false;
        out = fm->getter(ptr);
        return true;
    }

    bool ComponentRegistry::SetFieldValue(entt::registry& reg, entt::entity e,
                                          const std::string& compName, const std::string& fieldName,
                                          const PropertyValue& value) const {
        const ComponentMeta* cm = Find(compName);
        if (!cm || !cm->has || !cm->has(reg, e) || !cm->get) return false;
        const FieldMeta* fm = cm->FindField(fieldName);
        if (!fm || !fm->setter || fm->readOnly) return false;
        void* ptr = cm->get(reg, e);
        if (!ptr) return false;
        fm->setter(ptr, value);
        // Any reflected edit to Transform marks its cached world matrix dirty.
        if (compName == "Transform") {
            if (auto* xf = reg.try_get<Transform>(e)) xf->dirty = true;
        }
        return true;
    }

    ReflectedComponentMap ComponentRegistry::CaptureEntity(const entt::registry& reg, entt::entity e,
                                                           bool onlyDynamic) const {
        ReflectedComponentMap out;
        if (!reg.valid(e)) return out;
        for (const auto& cm : components_) {
            if (onlyDynamic && cm.builtinHandled) continue;
            if (!cm.has || !cm.has(reg, e)) continue;
            ReflectedFieldMap fields;
            if (!cm.isTag && cm.getConst) {
                const void* ptr = cm.getConst(reg, e);
                if (ptr) {
                    for (const auto& fm : cm.fields) {
                        if (!fm.serializable || !fm.getter) continue;
                        fields.emplace(fm.name, fm.getter(ptr));
                    }
                }
            }
            out.emplace(cm.name, std::move(fields));
        }
        return out;
    }

    void ComponentRegistry::ApplyEntity(entt::registry& reg, entt::entity e,
                                        const ReflectedComponentMap& data,
                                        bool onlyDynamic) const {
        if (!reg.valid(e)) return;
        for (const auto& cm : components_) {
            if (onlyDynamic && cm.builtinHandled) continue;
            auto it = data.find(cm.name);
            if (it == data.end()) {
                if (cm.removable && cm.has && cm.has(reg, e) && cm.remove) {
                    cm.remove(reg, e);
                }
                continue;
            }
            if (!cm.emplaceDefault) continue;
            void* ptr = cm.emplaceDefault(reg, e);
            if (!cm.isTag && ptr) {
                for (const auto& fm : cm.fields) {
                    if (!fm.serializable || !fm.setter) continue;
                    auto fit = it->second.find(fm.name);
                    if (fit != it->second.end()) {
                        fm.setter(ptr, fit->second);
                    }
                }
            }
            if (cm.name == "Transform") {
                if (auto* xf = reg.try_get<Transform>(e)) xf->dirty = true;
            }
        }
    }

    ReflectedComponentMap ComponentRegistry::DiffComponents(const ReflectedComponentMap& base,
                                                            const ReflectedComponentMap& instance) {
        ReflectedComponentMap diff;
        for (const auto& [compName, instFields] : instance) {
            auto bit = base.find(compName);
            if (bit == base.end()) {
                // Entire component added on instance.
                diff.emplace(compName, instFields);
                continue;
            }
            ReflectedFieldMap changed;
            for (const auto& [fieldName, instVal] : instFields) {
                auto bfit = bit->second.find(fieldName);
                if (bfit == bit->second.end() || !PropertyValuesEqual(bfit->second, instVal)) {
                    changed.emplace(fieldName, instVal);
                }
            }
            if (!changed.empty()) {
                diff.emplace(compName, std::move(changed));
            }
        }
        return diff;
    }

    void ComponentRegistry::ApplyOverrides(entt::registry& reg, entt::entity e,
                                           const ReflectedComponentMap& overrides) const {
        if (!reg.valid(e)) return;
        for (const auto& [compName, fieldMap] : overrides) {
            const ComponentMeta* cm = Find(compName);
            if (!cm || !cm->emplaceDefault) continue;
            void* ptr = cm->emplaceDefault(reg, e);
            if (!cm->isTag && ptr) {
                for (const auto& [fieldName, val] : fieldMap) {
                    const FieldMeta* fm = cm->FindField(fieldName);
                    if (fm && fm->setter && !fm->readOnly) {
                        fm->setter(ptr, val);
                    }
                }
            }
            if (compName == "Transform") {
                if (auto* xf = reg.try_get<Transform>(e)) xf->dirty = true;
            }
        }
    }

    bool ComponentRegistry::MapsEqual(const ReflectedComponentMap& a, const ReflectedComponentMap& b) {
        if (a.size() != b.size()) return false;
        for (const auto& [compName, aFields] : a) {
            auto bit = b.find(compName);
            if (bit == b.end()) return false;
            if (aFields.size() != bit->second.size()) return false;
            for (const auto& [fieldName, aVal] : aFields) {
                auto bfit = bit->second.find(fieldName);
                if (bfit == bit->second.end() || !PropertyValuesEqual(aVal, bfit->second)) {
                    return false;
                }
            }
        }
        return true;
    }

    void ComponentRegistry::registerBuiltins_() {
        Register(ComponentBuilder<Name>("Name", "Name", "Core", true, true)
            .Field("value", "Name", &Name::value, FieldType::String)
            .Build());

        Register(ComponentBuilder<Transform>("Transform", "Transform", "Core", false, true)
            .Field("position", "Position", &Transform::position, FieldType::Vec3, 0.f, 0.f, 0.1f)
            .Field("rotation", "Rotation", &Transform::rotation, FieldType::Vec3, 0.f, 0.f, 0.5f)
            .Field("scale",    "Scale",    &Transform::scale,    FieldType::Vec3, 0.f, 0.f, 0.05f)
            .Build());

        Register(ComponentBuilder<CameraComponent>("CameraComponent", "Camera", "Rendering", true, true)
            .Field("fovDeg",          "FOV (deg)",         &CameraComponent::fovDeg,          FieldType::Float, 5.f, 170.f, 0.5f)
            .Field("nearClip",        "Near Clip",         &CameraComponent::nearClip,        FieldType::Float, 0.001f, 100.f, 0.01f)
            .Field("farClip",         "Far Clip",          &CameraComponent::farClip,         FieldType::Float, 0.1f, 100000.f, 1.f)
            .Field("priority",        "Priority",          &CameraComponent::priority,        FieldType::Int)
            .Field("enabled",         "Enabled",           &CameraComponent::enabled,         FieldType::Bool)
            .EnumField("projection",  "Projection",        &CameraComponent::projection,
                       { { "Perspective", static_cast<int>(CameraProjection::Perspective) },
                         { "Orthographic", static_cast<int>(CameraProjection::Orthographic) } })
            .Field("orthoHalfHeight", "Ortho Half-Height", &CameraComponent::orthoHalfHeight, FieldType::Float, 0.05f, 10000.f, 0.1f)
            .Build());

        Register(ComponentBuilder<LightComponent>("LightComponent", "Light", "Rendering", true, true)
            .EnumField("type", "Type", &LightComponent::type,
                       { { "Point", static_cast<int>(LightType::Point) },
                         { "Spot",  static_cast<int>(LightType::Spot) } })
            .Field("color",         "Color",          &LightComponent::color,         FieldType::Color3)
            .Field("intensity",     "Intensity",      &LightComponent::intensity,     FieldType::Float, 0.f, 1000.f, 0.2f)
            .Field("range",         "Range",          &LightComponent::range,         FieldType::Float, 0.1f, 500.f, 0.2f)
            .Field("innerAngleDeg", "Inner Cone",     &LightComponent::innerAngleDeg, FieldType::Float, 0.f, 89.f, 0.5f)
            .Field("outerAngleDeg", "Outer Cone",     &LightComponent::outerAngleDeg, FieldType::Float, 0.f, 89.5f, 0.5f)
            .Field("enabled",       "Enabled",        &LightComponent::enabled,       FieldType::Bool)
            .Build());

        Register(ComponentBuilder<NoShadow>("NoShadow", "No Shadow", "Rendering", true, true)
            .Build());

        Register(ComponentBuilder<ScriptComponent>("ScriptComponent", "Script", "Scripting", true, true)
            .Field("path",    "Script Path", &ScriptComponent::path,    FieldType::AssetPath)
            .Field("enabled", "Enabled",     &ScriptComponent::enabled, FieldType::Bool)
            .Build());

        Register(ComponentBuilder<RigidBody>("RigidBody", "RigidBody", "Physics", true, true)
            .EnumField("type", "Body Type", &RigidBody::type,
                       { { "Static",    static_cast<int>(BodyType::Static) },
                         { "Kinematic", static_cast<int>(BodyType::Kinematic) },
                         { "Dynamic",   static_cast<int>(BodyType::Dynamic) } })
            .Field("mass",                  "Mass",             &RigidBody::mass,                  FieldType::Float, 0.f, 10000.f, 0.1f)
            .Field("friction",              "Friction",         &RigidBody::friction,              FieldType::Float, 0.f, 2.f, 0.02f)
            .Field("restitution",           "Restitution",      &RigidBody::restitution,           FieldType::Float, 0.f, 1.f, 0.02f)
            .Field("linearDamping",         "Linear Damping",   &RigidBody::linearDamping,         FieldType::Float, 0.f, 10.f, 0.01f)
            .Field("angularDamping",        "Angular Damping",  &RigidBody::angularDamping,        FieldType::Float, 0.f, 10.f, 0.01f)
            .Field("isTrigger",             "Is Trigger",       &RigidBody::isTrigger,             FieldType::Bool)
            .Field("initialLinearVelocity", "Initial Velocity", &RigidBody::initialLinearVelocity, FieldType::Vec3)
            .Build());

        Register(ComponentBuilder<BoxCollider>("BoxCollider", "Box Collider", "Physics", true, true)
            .Field("halfExtents", "Half Extents", &BoxCollider::halfExtents, FieldType::Vec3, 0.01f, 1000.f, 0.05f)
            .Field("offset",      "Offset",       &BoxCollider::offset,      FieldType::Vec3)
            .Build());

        Register(ComponentBuilder<SphereCollider>("SphereCollider", "Sphere Collider", "Physics", true, true)
            .Field("radius", "Radius", &SphereCollider::radius, FieldType::Float, 0.01f, 1000.f, 0.05f)
            .Field("offset", "Offset", &SphereCollider::offset, FieldType::Vec3)
            .Build());

        Register(ComponentBuilder<CapsuleCollider>("CapsuleCollider", "Capsule Collider", "Physics", true, true)
            .Field("radius",     "Radius",      &CapsuleCollider::radius,     FieldType::Float, 0.01f, 1000.f, 0.05f)
            .Field("halfHeight", "Half Height", &CapsuleCollider::halfHeight, FieldType::Float, 0.01f, 1000.f, 0.05f)
            .Field("offset",     "Offset",      &CapsuleCollider::offset,     FieldType::Vec3)
            .Build());

        Register(ComponentBuilder<PlaneCollider>("PlaneCollider", "Plane Collider", "Physics", true, true)
            .Field("offset", "Offset", &PlaneCollider::offset, FieldType::Vec3)
            .Build());

        Register(ComponentBuilder<AudioSourceComponent>("AudioSourceComponent", "Audio Source", "Audio", true, true)
            .Field("clip",        "Audio Clip",    &AudioSourceComponent::clip,        FieldType::AssetPath)
            .Field("volume",      "Volume",        &AudioSourceComponent::volume,      FieldType::Float, 0.f, 2.f, 0.02f)
            .Field("pitch",       "Pitch",         &AudioSourceComponent::pitch,       FieldType::Float, 0.1f, 4.f, 0.02f)
            .Field("loop",        "Loop",          &AudioSourceComponent::loop,        FieldType::Bool)
            .Field("spatial",     "Spatial (3D)",  &AudioSourceComponent::spatial,     FieldType::Bool)
            .Field("playOnStart", "Play On Start", &AudioSourceComponent::playOnStart, FieldType::Bool)
            .Field("minDistance", "Min Distance",  &AudioSourceComponent::minDistance, FieldType::Float, 0.01f, 500.f, 0.1f)
            .Field("maxDistance", "Max Distance",  &AudioSourceComponent::maxDistance, FieldType::Float, 0.1f, 2000.f, 1.f)
            .Build());

        Register(ComponentBuilder<AudioListenerComponent>("AudioListenerComponent", "Audio Listener", "Audio", true, true)
            .Build());

        Register(ComponentBuilder<UIDocumentComponent>("UIDocumentComponent", "UI Document", "UI", true, true)
            .Field("markup",      "Markup (.cxml)",      &UIDocumentComponent::markup,      FieldType::AssetPath)
            .Field("stylesheet",  "Stylesheet (.cstyle)",&UIDocumentComponent::stylesheet,  FieldType::AssetPath)
            .Field("sortOrder",   "Sort Order",          &UIDocumentComponent::sortOrder,   FieldType::Int)
            .Field("enabled",     "Enabled",             &UIDocumentComponent::enabled,     FieldType::Bool)
            .Field("interactive", "Interactive",         &UIDocumentComponent::interactive, FieldType::Bool)
            .Field("regionX",     "Region X",            &UIDocumentComponent::regionX,     FieldType::Float, 0.f, 1.f, 0.01f)
            .Field("regionY",     "Region Y",            &UIDocumentComponent::regionY,     FieldType::Float, 0.f, 1.f, 0.01f)
            .Field("regionW",     "Region W",            &UIDocumentComponent::regionW,     FieldType::Float, 0.f, 1.f, 0.01f)
            .Field("regionH",     "Region H",            &UIDocumentComponent::regionH,     FieldType::Float, 0.f, 1.f, 0.01f)
            .Build());

        Register(ComponentBuilder<AnimatorComponent>("AnimatorComponent", "Animator", "Animation", true, true)
            .Field("enabled",           "Enabled",             &AnimatorComponent::enabled,           FieldType::Bool)
            .Field("playing",           "Playing",             &AnimatorComponent::playing,           FieldType::Bool)
            .Field("previewInEditMode", "Preview In Edit Mode",&AnimatorComponent::previewInEditMode, FieldType::Bool)
            .Field("globalSpeed",       "Global Speed",        &AnimatorComponent::globalSpeed,       FieldType::Float, 0.f, 4.f, 0.05f)
            .Field("sampleRateHz",      "Sample Rate (Hz)",    &AnimatorComponent::sampleRateHz,      FieldType::Float, 1.f, 240.f, 1.f)
            .Field("defaultState",      "Default State",       &AnimatorComponent::defaultState,      FieldType::String)
            .Build());
    }

} // namespace MyCoreEngine
