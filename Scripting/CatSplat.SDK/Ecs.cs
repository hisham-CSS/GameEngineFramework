using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;

namespace CatSplat.SDK;

/// <summary>
/// Optional metadata attribute on an <see cref="EntityBehaviour"/> class to customize
/// its display label in the Cat Splat Editor Inspector and behaviour picker.
/// </summary>
[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class ScriptComponentAttribute : Attribute
{
    /// <summary>
    /// Human-readable label shown in the Editor Inspector and script picker.
    /// Defaults to the C# class short name when omitted or empty.
    /// </summary>
    public string? DisplayName { get; set; }
}

/// <summary>
/// Exposes a public, mutable instance field on an <see cref="EntityBehaviour"/> to the
/// Cat Splat Editor Inspector and persists authored overrides in scene files.
/// </summary>
/// <remarks>
/// Supported field types: <see cref="float"/>, <see cref="int"/>, <see cref="bool"/>,
/// <see cref="string"/>, <see cref="Vector3"/>, and <see cref="Color"/>.
/// Applying this attribute to non-public, <c>static</c>, <c>readonly</c>, or unsupported
/// field types triggers Roslyn warnings (<c>CSE001</c>–<c>CSE003</c>) and is ignored at runtime.
/// </remarks>
[AttributeUsage(AttributeTargets.Field)]
public sealed class SerializeFieldAttribute : Attribute
{
    /// <summary>
    /// Optional label shown next to the field in the Editor Inspector.
    /// </summary>
    public string? DisplayName { get; set; }

    /// <summary>
    /// Optional minimum slider/drag bound for <see cref="float"/> and <see cref="int"/> fields.
    /// Active only when <see cref="Max"/> is greater than <see cref="Min"/>.
    /// </summary>
    public float Min { get; set; }

    /// <summary>
    /// Optional maximum slider/drag bound for <see cref="float"/> and <see cref="int"/> fields.
    /// Active only when <see cref="Max"/> is greater than <see cref="Min"/>.
    /// </summary>
    public float Max { get; set; }
}

/// <summary>
/// Marker interface reserved for future managed ECS data components.
/// Currently not discovered or instantiated automatically by the engine.
/// </summary>
public interface IComponent { }

/// <summary>
/// Interface reserved for future managed ECS world systems.
/// Currently not discovered or invoked automatically by the engine.
/// </summary>
public interface ISystem
{
    /// <summary>Called once per rendered frame when game time advances.</summary>
    /// <param name="world">Active script world.</param>
    /// <param name="dt">Scaled frame delta time in seconds.</param>
    void OnUpdate(World world, float dt) { }

    /// <summary>Called once per fixed simulation tick after physics integration.</summary>
    /// <param name="world">Active script world.</param>
    /// <param name="fixedDt">Fixed timestep duration in seconds.</param>
    void OnFixedUpdate(World world, float fixedDt) { }
}

/// <summary>
/// Linear or display RGBA color value with float channels typically in the range [0, 1].
/// </summary>
public struct Color
{
    /// <summary>Red channel.</summary>
    public float R;
    /// <summary>Green channel.</summary>
    public float G;
    /// <summary>Blue channel.</summary>
    public float B;
    /// <summary>Alpha (opacity) channel.</summary>
    public float A;

    /// <summary>Creates a color from RGBA float channels.</summary>
    /// <param name="r">Red channel.</param>
    /// <param name="g">Green channel.</param>
    /// <param name="b">Blue channel.</param>
    /// <param name="a">Alpha channel (defaults to 1).</param>
    public Color(float r, float g, float b, float a = 1f) { R = r; G = g; B = b; A = a; }

    /// <summary>Opaque white (1, 1, 1, 1).</summary>
    public static Color White  => new(1f, 1f, 1f, 1f);
    /// <summary>Opaque black (0, 0, 0, 1).</summary>
    public static Color Black  => new(0f, 0f, 0f, 1f);
    /// <summary>Opaque red (1, 0, 0, 1).</summary>
    public static Color Red    => new(1f, 0f, 0f, 1f);
    /// <summary>Opaque green (0, 1, 0, 1).</summary>
    public static Color Green  => new(0f, 1f, 0f, 1f);
    /// <summary>Opaque blue (0, 0, 1, 1).</summary>
    public static Color Blue   => new(0f, 0f, 1f, 1f);
    /// <summary>Opaque yellow (1, 1, 0, 1).</summary>
    public static Color Yellow => new(1f, 1f, 0f, 1f);
}

/// <summary>
/// Result of a successful physics raycast returned by <see cref="Physics.Raycast"/> or <see cref="World.Raycast"/>.
/// </summary>
public readonly struct RaycastHit
{
    /// <summary>The entity whose collider was hit.</summary>
    public Entity Entity { get; }
    /// <summary>World-space impact position.</summary>
    public Vector3 Point { get; }
    /// <summary>World-space surface normal at the impact point.</summary>
    public Vector3 Normal { get; }
    /// <summary>Distance from the ray origin to the hit point.</summary>
    public float Distance { get; }

    /// <summary>Constructs a raycast hit result.</summary>
    public RaycastHit(Entity entity, Vector3 point, Vector3 normal, float distance)
    {
        Entity = entity;
        Point = point;
        Normal = normal;
        Distance = distance;
    }
}

/// <summary>
/// Contact event payload delivered to <see cref="EntityBehaviour.OnCollision"/> when
/// two physics bodies begin or end touching.
/// </summary>
public readonly struct CollisionInfo
{
    /// <summary>The other entity involved in the contact.</summary>
    public Entity Other { get; }
    /// <summary><c>true</c> when the contact starts; <c>false</c> when it ends.</summary>
    public bool IsBegin { get; }
    /// <summary><c>true</c> if either collider is a trigger volume.</summary>
    public bool IsTrigger { get; }
    /// <summary>World-space contact point (meaningful on <see cref="IsBegin"/>).</summary>
    public Vector3 Point { get; }
    /// <summary>World-space contact normal (meaningful on <see cref="IsBegin"/>).</summary>
    public Vector3 Normal { get; }
    /// <summary>Contact impulse strength in newton-seconds (0 on contact end).</summary>
    public float Impulse { get; }

    /// <summary>Constructs a collision contact notification.</summary>
    public CollisionInfo(Entity other, bool isBegin, bool isTrigger, Vector3 point, Vector3 normal, float impulse)
    {
        Other = other;
        IsBegin = isBegin;
        IsTrigger = isTrigger;
        Point = point;
        Normal = normal;
        Impulse = impulse;
    }
}

/// <summary>
/// Base class for every per-entity C# script in Cat Splat Engine.
/// </summary>
/// <remarks>
/// Subclasses must be <c>public</c>, non-abstract, and expose a public parameterless constructor
/// so the Roslyn source generator (<c>CatSplat.Generators</c>) can register them without reflection.
/// <para>
/// <b>Lifecycle notes:</b>
/// Do not access <see cref="Self"/> or <see cref="World"/> inside a constructor or field initializer
/// (they are assigned after construction). <see cref="OnDestroy"/> can run without <see cref="OnStart"/>
/// when the Editor inspects edit-mode instances, and must not throw.
/// </para>
/// </remarks>
public abstract class EntityBehaviour
{
    /// <summary>Handle to the ECS entity this behaviour is attached to.</summary>
    public Entity Self { get; internal set; } = null!;

    /// <summary>Handle to the active scene world for entity lookup, spawning, raycasts, and input.</summary>
    public World World { get; internal set; } = null!;

    /// <summary>
    /// Called once before the first update or collision callback after saved
    /// <see cref="SerializeFieldAttribute"/> overrides have been applied.
    /// </summary>
    public virtual void OnStart() { }

    /// <summary>
    /// Called once per rendered frame while gameplay is active and game time advances.
    /// </summary>
    /// <param name="dt">Scaled frame delta time in seconds.</param>
    public virtual void OnUpdate(float dt) { }

    /// <summary>
    /// Called on every fixed simulation tick, immediately after the physics step.
    /// Put movement forces, impulses, velocity edits, and grounded checks here.
    /// </summary>
    /// <param name="fixedDt">Fixed timestep duration in seconds.</param>
    public virtual void OnFixedUpdate(float fixedDt) { }

    /// <summary>
    /// Called when a physics contact involving <see cref="Self"/> begins or ends,
    /// delivered on the fixed tick before <see cref="OnFixedUpdate"/>.
    /// </summary>
    /// <param name="collision">Contact details including the other entity, normal, and impulse.</param>
    public virtual void OnCollision(CollisionInfo collision) { }

    /// <summary>
    /// Called when the script instance is discarded (on scene unload, hot reload, or Stop).
    /// May be called without a prior <see cref="OnStart"/> call and must not throw.
    /// </summary>
    public virtual void OnDestroy() { }
}

/// <summary>
/// Lightweight handle to a single ECS entity in the native Cat Splat Engine scene.
/// </summary>
/// <remarks>
/// An <see cref="Entity"/> handle may outlive the underlying ECS entity; check <see cref="IsValid"/>
/// before assuming an entity still exists. Call only on the main engine thread.
/// </remarks>
public sealed unsafe class Entity
{
    private readonly CseScriptHostVTable* _vtable;

    /// <summary>Opaque 64-bit native entity identifier.</summary>
    public ulong Id { get; }

    internal Entity(CseScriptHostVTable* vtable, ulong id)
    {
        _vtable = vtable;
        Id = id;
    }

    /// <summary><c>true</c> if this handle refers to a live entity in the active registry.</summary>
    public bool IsValid =>
        _vtable != null && Id != CseScriptHostVTable.InvalidEntity &&
        _vtable->IsValid(_vtable->UserData, Id) != 0;

    /// <summary>
    /// Gets or sets the entity's transform position, local to its parent (or world-space if unparented).
    /// </summary>
    /// <remarks>
    /// Writing <see cref="Position"/> on a Dynamic <c>RigidBody</c> is overwritten by the physics solver
    /// on the next fixed tick; use <see cref="Velocity"/> or <see cref="AddImpulse"/> instead, or switch
    /// the body to Kinematic.
    /// </remarks>
    public Vector3 Position
    {
        get
        {
            if (_vtable == null) return Vector3.Zero;
            CseVec3 v = default;
            return _vtable->GetPosition(_vtable->UserData, Id, &v) != 0 ? v.ToVector3() : Vector3.Zero;
        }
        set
        {
            if (_vtable != null)
                _vtable->SetPosition(_vtable->UserData, Id, CseVec3.FromVector3(value));
        }
    }

    /// <summary>
    /// Gets or sets the entity's local Euler rotation in degrees (Y * X * Z order).
    /// </summary>
    public Vector3 EulerDegrees
    {
        get
        {
            if (_vtable == null) return Vector3.Zero;
            CseVec3 v = default;
            return _vtable->GetEulerDegrees(_vtable->UserData, Id, &v) != 0 ? v.ToVector3() : Vector3.Zero;
        }
        set
        {
            if (_vtable != null)
                _vtable->SetEulerDegrees(_vtable->UserData, Id, CseVec3.FromVector3(value));
        }
    }

    /// <summary>
    /// Gets or sets the entity's local scale.
    /// </summary>
    public Vector3 Scale
    {
        get
        {
            if (_vtable == null) return Vector3.One;
            CseVec3 v = default;
            return _vtable->GetScale(_vtable->UserData, Id, &v) != 0 ? v.ToVector3() : Vector3.One;
        }
        set
        {
            if (_vtable != null)
                _vtable->SetScale(_vtable->UserData, Id, CseVec3.FromVector3(value));
        }
    }

    /// <summary>Returns <c>true</c> if the entity has a reflected component registered under <paramref name="name"/>.</summary>
    /// <param name="name">Registered component name (for example <c>"LightComponent"</c>).</param>
    public bool HasComponent(string name)
    {
        if (_vtable == null) return false;
        byte[] bytes = ToUtf8Z(name);
        fixed (byte* p = bytes) return _vtable->HasComponent(_vtable->UserData, Id, p) != 0;
    }

    /// <summary>Adds a default-constructed reflected component by name.</summary>
    /// <param name="name">Registered component name in the engine's <c>ComponentRegistry</c>.</param>
    /// <returns><c>true</c> if the component was added.</returns>
    public bool AddComponent(string name)
    {
        if (_vtable == null) return false;
        byte[] bytes = ToUtf8Z(name);
        fixed (byte* p = bytes) return _vtable->AddComponent(_vtable->UserData, Id, p) != 0;
    }

    /// <summary>Writes a reflected float property on one of this entity's components.</summary>
    /// <param name="component">Registered component name (for example <c>"LightComponent"</c>).</param>
    /// <param name="field">Reflected float field name (for example <c>"intensity"</c>).</param>
    /// <param name="value">New float value.</param>
    /// <returns><c>true</c> if the component and field existed and were updated.</returns>
    public bool SetFloat(string component, string field, float value)
    {
        if (_vtable == null) return false;
        byte[] c = ToUtf8Z(component);
        byte[] f = ToUtf8Z(field);
        fixed (byte* pc = c)
        fixed (byte* pf = f)
            return _vtable->SetFloatProp(_vtable->UserData, Id, pc, pf, value) != 0;
    }

    /// <summary>Reads a reflected float property on one of this entity's components.</summary>
    /// <param name="component">Registered component name.</param>
    /// <param name="field">Reflected float field name.</param>
    /// <param name="fallback">Value returned if the component or field is missing.</param>
    public float GetFloat(string component, string field, float fallback = 0f)
    {
        if (_vtable == null) return fallback;
        byte[] c = ToUtf8Z(component);
        byte[] f = ToUtf8Z(field);
        float outVal = fallback;
        fixed (byte* pc = c)
        fixed (byte* pf = f)
            return _vtable->GetFloatProp(_vtable->UserData, Id, pc, pf, &outVal) != 0 ? outVal : fallback;
    }

    /// <summary>Writes a message attributed to this entity into the engine log (<c>Script</c> channel).</summary>
    /// <param name="message">Text to log.</param>
    /// <param name="level">Severity level: <c>"info"</c>, <c>"warn"</c>, or <c>"error"</c>.</param>
    public void Log(string message, string level = "info")
    {
        if (_vtable == null) return;
        byte[] l = ToUtf8Z(level);
        byte[] m = ToUtf8Z(message);
        fixed (byte* pl = l)
        fixed (byte* pm = m)
            _vtable->Log(_vtable->UserData, Id, pl, pm);
    }

    /// <summary>
    /// Gets or sets the linear velocity of this entity's dynamic <c>RigidBody</c> in world units per second.
    /// Setting velocity wakes a sleeping body.
    /// </summary>
    public Vector3 Velocity
    {
        get
        {
            if (_vtable == null) return Vector3.Zero;
            CseVec3 v = default;
            return _vtable->GetLinearVelocity(_vtable->UserData, Id, &v) != 0 ? v.ToVector3() : Vector3.Zero;
        }
        set
        {
            if (_vtable != null)
                _vtable->SetLinearVelocity(_vtable->UserData, Id, CseVec3.FromVector3(value));
        }
    }

    /// <summary>Applies an instantaneous linear impulse to this entity's dynamic <c>RigidBody</c> and wakes it.</summary>
    /// <param name="impulse">Impulse vector in world space.</param>
    /// <returns><c>true</c> if the entity had a physics body and received the impulse.</returns>
    public bool AddImpulse(Vector3 impulse) =>
        _vtable != null && _vtable->ApplyImpulse(_vtable->UserData, Id, CseVec3.FromVector3(impulse)) != 0;

    /// <summary>Applies a force scaled for one 60 Hz tick (<c>force / 60</c> impulse) and wakes the body.</summary>
    /// <remarks>
    /// Assumes a 60 Hz fixed tick regardless of the configured fixed timestep rate. Call from
    /// <see cref="EntityBehaviour.OnFixedUpdate"/>.
    /// </remarks>
    /// <param name="force">Force vector in world space.</param>
    /// <returns><c>true</c> if the entity had a physics body and received the force.</returns>
    public bool AddForce(Vector3 force) =>
        _vtable != null && _vtable->ApplyForce(_vtable->UserData, Id, CseVec3.FromVector3(force)) != 0;

    /// <summary>Crossfades this entity's <c>AnimatorComponent</c> to a named state or clip.</summary>
    /// <remarks>Adds an <c>AnimatorComponent</c> if the entity does not already have one.</remarks>
    /// <param name="stateOrClip">Target state name or clip name.</param>
    /// <param name="crossfadeSeconds">Blend duration in seconds.</param>
    /// <returns><c>true</c> if playback transitioned.</returns>
    public bool PlayAnimation(string stateOrClip, float crossfadeSeconds = 0.15f)
    {
        if (_vtable == null || _vtable->PlayAnimation == null) return false;
        byte[] s = ToUtf8Z(stateOrClip);
        fixed (byte* ps = s)
            return _vtable->PlayAnimation(_vtable->UserData, Id, ps, crossfadeSeconds) != 0;
    }

    /// <summary>Sets a float parameter on this entity's <c>AnimatorComponent</c> (for blend trees and transitions).</summary>
    /// <param name="param">Parameter name.</param>
    /// <param name="value">Float value.</param>
    /// <returns><c>true</c> if the entity has an animator and the parameter was set.</returns>
    public bool SetAnimFloat(string param, float value)
    {
        if (_vtable == null || _vtable->SetAnimFloat == null) return false;
        byte[] p = ToUtf8Z(param);
        fixed (byte* pp = p)
            return _vtable->SetAnimFloat(_vtable->UserData, Id, pp, value) != 0;
    }

    /// <summary>Reads a float parameter from this entity's <c>AnimatorComponent</c>.</summary>
    /// <param name="param">Parameter name.</param>
    /// <param name="fallback">Value returned when the entity has no animator or parameter.</param>
    public float GetAnimFloat(string param, float fallback = 0f)
    {
        if (_vtable == null || _vtable->GetAnimFloat == null) return fallback;
        byte[] p = ToUtf8Z(param);
        float outVal = fallback;
        fixed (byte* pp = p)
            return _vtable->GetAnimFloat(_vtable->UserData, Id, pp, &outVal) != 0 ? outVal : fallback;
    }

    /// <summary>Sets a boolean parameter on this entity's <c>AnimatorComponent</c>.</summary>
    /// <param name="param">Parameter name.</param>
    /// <param name="value">Boolean value.</param>
    /// <returns><c>true</c> if the entity has an animator and the parameter was set.</returns>
    public bool SetAnimBool(string param, bool value)
    {
        if (_vtable == null || _vtable->SetAnimBool == null) return false;
        byte[] p = ToUtf8Z(param);
        fixed (byte* pp = p)
            return _vtable->SetAnimBool(_vtable->UserData, Id, pp, value ? (byte)1 : (byte)0) != 0;
    }

    /// <summary>Fires a trigger parameter on this entity's <c>AnimatorComponent</c>.</summary>
    /// <param name="param">Trigger parameter name.</param>
    /// <returns><c>true</c> if the entity has an animator and the trigger was raised.</returns>
    public bool SetAnimTrigger(string param)
    {
        if (_vtable == null || _vtable->SetAnimTrigger == null) return false;
        byte[] p = ToUtf8Z(param);
        fixed (byte* pp = p)
            return _vtable->SetAnimTrigger(_vtable->UserData, Id, pp) != 0;
    }

    /// <summary>Destroys this ECS entity immediately.</summary>
    /// <remarks>
    /// Removes only this entity; child entities and any existing physics body remain until the next world rebuild.
    /// </remarks>
    /// <returns><c>true</c> if the entity existed and was destroyed.</returns>
    public bool Destroy() => _vtable != null && _vtable->DestroyEntity(_vtable->UserData, Id) != 0;

    internal static byte[] ToUtf8Z(string s)
    {
        int len = Encoding.UTF8.GetByteCount(s);
        byte[] buf = new byte[len + 1];
        Encoding.UTF8.GetBytes(s, 0, s.Length, buf, 0);
        return buf;
    }
}

/// <summary>
/// Scene-level facade passed to every <see cref="EntityBehaviour"/> via <see cref="EntityBehaviour.World"/>.
/// </summary>
public sealed unsafe class World
{
    private readonly CseScriptHostVTable* _vtable;

    internal World(CseScriptHostVTable* vtable) => _vtable = vtable;

    /// <summary>Wraps a raw 64-bit native entity id into an <see cref="Entity"/> handle without validating it.</summary>
    /// <param name="entityId">Native entity id.</param>
    public Entity Wrap(ulong entityId) => new(_vtable, entityId);

    /// <summary>Creates a new entity with a <c>Name</c> and default <c>Transform</c>.</summary>
    /// <param name="name">Display name for the new entity.</param>
    public Entity CreateEntity(string name)
    {
        byte[] n = Entity.ToUtf8Z(name);
        fixed (byte* pn = n)
            return new Entity(_vtable, _vtable->CreateEntity(_vtable->UserData, pn));
    }

    /// <summary>Finds the first entity whose <c>Name</c> component matches <paramref name="name"/>.</summary>
    /// <remarks>Never returns <c>null</c>; check <see cref="Entity.IsValid"/> on the returned handle.</remarks>
    /// <param name="name">Exact entity name to search for.</param>
    public Entity FindByName(string name)
    {
        byte[] n = Entity.ToUtf8Z(name);
        fixed (byte* pn = n)
            return new Entity(_vtable, _vtable->FindByName(_vtable->UserData, pn));
    }

    /// <summary>Instantiates a <c>.prefab</c> file at <paramref name="worldPos"/>.</summary>
    /// <remarks>
    /// Visuals spawn immediately, but any scripts or rigid bodies inside the prefab do not become
    /// active until the next world rebuild. Returns an invalid <see cref="Entity"/> if the prefab
    /// cannot be loaded.
    /// </remarks>
    /// <param name="prefabPath">Path to the prefab asset.</param>
    /// <param name="worldPos">World-space spawn position.</param>
    public Entity InstantiatePrefab(string prefabPath, Vector3 worldPos)
    {
        byte[] p = Entity.ToUtf8Z(prefabPath);
        fixed (byte* pp = p)
            return new Entity(_vtable, _vtable->InstantiatePrefab(_vtable->UserData, pp, CseVec3.FromVector3(worldPos)));
    }

    /// <summary>Returns <c>true</c> while the named input action is currently held down.</summary>
    /// <param name="action">Action name registered in <c>InputMap</c> (for example <c>"Jump"</c>).</param>
    public bool IsActionDown(string action)
    {
        byte[] a = Entity.ToUtf8Z(action);
        fixed (byte* pa = a) return _vtable->IsActionDown(_vtable->UserData, pa) != 0;
    }

    /// <summary>Returns <c>true</c> on the tick an input action was newly pressed (latched; safe in <see cref="EntityBehaviour.OnFixedUpdate"/>).</summary>
    /// <param name="action">Action name registered in <c>InputMap</c>.</param>
    public bool WasActionPressed(string action)
    {
        byte[] a = Entity.ToUtf8Z(action);
        fixed (byte* pa = a) return _vtable->WasActionPressed(_vtable->UserData, pa) != 0;
    }

    /// <summary>Returns <c>true</c> on the rendered frame an input action was released.</summary>
    /// <remarks>Frame-scoped; call from <see cref="EntityBehaviour.OnUpdate"/> rather than <see cref="EntityBehaviour.OnFixedUpdate"/>.</remarks>
    /// <param name="action">Action name registered in <c>InputMap</c>.</param>
    public bool WasActionReleased(string action)
    {
        byte[] a = Entity.ToUtf8Z(action);
        fixed (byte* pa = a) return _vtable->WasActionReleased(_vtable->UserData, pa) != 0;
    }

    /// <summary>Reads a named analog input axis in the range [-1, 1] (for example <c>"MoveForward"</c> or <c>"MoveRight"</c>).</summary>
    /// <param name="axis">Axis name registered in <c>InputMap</c>.</param>
    public float ActionAxis(string axis)
    {
        byte[] a = Entity.ToUtf8Z(axis);
        fixed (byte* pa = a) return _vtable->ActionAxis(_vtable->UserData, pa);
    }

    /// <summary>Casts a physics ray and returns the nearest collider hit within <paramref name="maxDistance"/>.</summary>
    /// <remarks>Start the ray outside your own collider if you do not want to hit yourself.</remarks>
    /// <param name="origin">World-space ray origin.</param>
    /// <param name="direction">Ray direction (need not be unit length).</param>
    /// <param name="maxDistance">Maximum hit distance in world units.</param>
    /// <param name="hit">Populated with hit entity, point, normal, and distance when this method returns <c>true</c>.</param>
    /// <returns><c>true</c> if any collider was hit.</returns>
    public bool Raycast(Vector3 origin, Vector3 direction, float maxDistance, out RaycastHit hit)
    {
        CseRayHit raw = default;
        if (_vtable != null &&
            _vtable->Raycast(_vtable->UserData,
                             CseVec3.FromVector3(origin),
                             CseVec3.FromVector3(direction),
                             maxDistance, &raw) != 0)
        {
            hit = new RaycastHit(new Entity(_vtable, raw.Entity),
                                 raw.Point.ToVector3(),
                                 raw.Normal.ToVector3(),
                                 raw.Distance);
            return true;
        }
        hit = default;
        return false;
    }

    /// <summary>Elapsed game time in seconds since scripts were last built.</summary>
    public float TimeSeconds => _vtable->TimeSeconds(_vtable->UserData);
}

/// <summary>
/// Unity-style static input shortcuts backed by the active <see cref="World"/>.
/// </summary>
public static class Input
{
    /// <summary>Returns <c>true</c> while the named input action is held down.</summary>
    /// <param name="action">Action name registered in <c>InputMap</c> (for example <c>"Jump"</c>).</param>
    public static bool IsActionDown(string action) =>
        RuntimeBridge.ActiveWorld?.IsActionDown(action) ?? false;

    /// <summary>Returns <c>true</c> on the tick the named action was newly pressed (latched; safe in <see cref="EntityBehaviour.OnFixedUpdate"/>).</summary>
    /// <param name="action">Action name registered in <c>InputMap</c>.</param>
    public static bool WasActionPressed(string action) =>
        RuntimeBridge.ActiveWorld?.WasActionPressed(action) ?? false;

    /// <summary>Returns <c>true</c> on the rendered frame the named action was released (check in <see cref="EntityBehaviour.OnUpdate"/>).</summary>
    /// <param name="action">Action name registered in <c>InputMap</c>.</param>
    public static bool WasActionReleased(string action) =>
        RuntimeBridge.ActiveWorld?.WasActionReleased(action) ?? false;

    /// <summary>Reads a named analog axis in [-1, 1] (for example <c>"MoveForward"</c>, <c>"MoveRight"</c>).</summary>
    /// <param name="axis">Axis name registered in <c>InputMap</c>.</param>
    public static float GetAxis(string axis) =>
        RuntimeBridge.ActiveWorld?.ActionAxis(axis) ?? 0f;
}

/// <summary>
/// Unity-style static physics shortcuts backed by the active <see cref="World"/>.
/// </summary>
public static class Physics
{
    /// <summary>Applies an instantaneous linear impulse to <paramref name="entity"/> and wakes its dynamic body.</summary>
    public static bool AddImpulse(Entity entity, Vector3 impulse) =>
        entity != null && entity.AddImpulse(impulse);

    /// <summary>Applies a force scaled for one 60 Hz tick (<c>force / 60</c> impulse) to <paramref name="entity"/>.</summary>
    public static bool AddForce(Entity entity, Vector3 force) =>
        entity != null && entity.AddForce(force);

    /// <summary>Sets the linear velocity of <paramref name="entity"/> and wakes its dynamic body.</summary>
    public static void SetVelocity(Entity entity, Vector3 velocity)
    {
        if (entity != null) entity.Velocity = velocity;
    }

    /// <summary>Returns the current linear velocity of <paramref name="entity"/>.</summary>
    public static Vector3 GetVelocity(Entity entity) =>
        entity != null ? entity.Velocity : Vector3.Zero;

    /// <summary>Casts a ray in the active physics world and returns the nearest collider hit.</summary>
    /// <param name="origin">World-space ray origin.</param>
    /// <param name="direction">Ray direction (need not be normalized).</param>
    /// <param name="maxDistance">Maximum ray distance in world units.</param>
    /// <param name="hit">Populated with hit details when this method returns <c>true</c>.</param>
    public static bool Raycast(Vector3 origin, Vector3 direction, float maxDistance, out RaycastHit hit)
    {
        var w = RuntimeBridge.ActiveWorld;
        if (w != null) return w.Raycast(origin, direction, maxDistance, out hit);
        hit = default;
        return false;
    }
}
