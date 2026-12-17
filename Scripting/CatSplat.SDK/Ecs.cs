using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;

namespace CatSplat.SDK;

[AttributeUsage(AttributeTargets.Class, Inherited = false)]
public sealed class ScriptComponentAttribute : Attribute
{
    public string? DisplayName { get; set; }
}

[AttributeUsage(AttributeTargets.Field)]
public sealed class SerializeFieldAttribute : Attribute
{
    public string? DisplayName { get; set; }
    public float Min { get; set; }
    public float Max { get; set; }
}

public interface IComponent { }

public interface ISystem
{
    void OnUpdate(World world, float dt) { }
    void OnFixedUpdate(World world, float fixedDt) { }
}

public struct Color
{
    public float R;
    public float G;
    public float B;
    public float A;

    public Color(float r, float g, float b, float a = 1f) { R = r; G = g; B = b; A = a; }

    public static Color White  => new(1f, 1f, 1f, 1f);
    public static Color Black  => new(0f, 0f, 0f, 1f);
    public static Color Red    => new(1f, 0f, 0f, 1f);
    public static Color Green  => new(0f, 1f, 0f, 1f);
    public static Color Blue   => new(0f, 0f, 1f, 1f);
    public static Color Yellow => new(1f, 1f, 0f, 1f);
}

public readonly struct RaycastHit
{
    public Entity Entity { get; }
    public Vector3 Point { get; }
    public Vector3 Normal { get; }
    public float Distance { get; }

    public RaycastHit(Entity entity, Vector3 point, Vector3 normal, float distance)
    {
        Entity = entity;
        Point = point;
        Normal = normal;
        Distance = distance;
    }
}

public readonly struct CollisionInfo
{
    public Entity Other { get; }
    public bool IsBegin { get; }
    public bool IsTrigger { get; }
    public Vector3 Point { get; }
    public Vector3 Normal { get; }
    public float Impulse { get; }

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

public abstract class EntityBehaviour
{
    public Entity Self { get; internal set; } = null!;
    public World World { get; internal set; } = null!;

    public virtual void OnStart() { }
    public virtual void OnUpdate(float dt) { }
    public virtual void OnFixedUpdate(float fixedDt) { }
    public virtual void OnCollision(CollisionInfo collision) { }
    public virtual void OnDestroy() { }
}

public sealed unsafe class Entity
{
    private readonly CseScriptHostVTable* _vtable;
    public ulong Id { get; }

    internal Entity(CseScriptHostVTable* vtable, ulong id)
    {
        _vtable = vtable;
        Id = id;
    }

    public bool IsValid =>
        _vtable != null && Id != CseScriptHostVTable.InvalidEntity &&
        _vtable->IsValid(_vtable->UserData, Id) != 0;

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

    public bool HasComponent(string name)
    {
        if (_vtable == null) return false;
        byte[] bytes = ToUtf8Z(name);
        fixed (byte* p = bytes) return _vtable->HasComponent(_vtable->UserData, Id, p) != 0;
    }

    public bool AddComponent(string name)
    {
        if (_vtable == null) return false;
        byte[] bytes = ToUtf8Z(name);
        fixed (byte* p = bytes) return _vtable->AddComponent(_vtable->UserData, Id, p) != 0;
    }

    public bool SetFloat(string component, string field, float value)
    {
        if (_vtable == null) return false;
        byte[] c = ToUtf8Z(component);
        byte[] f = ToUtf8Z(field);
        fixed (byte* pc = c)
        fixed (byte* pf = f)
            return _vtable->SetFloatProp(_vtable->UserData, Id, pc, pf, value) != 0;
    }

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

    public void Log(string message, string level = "info")
    {
        if (_vtable == null) return;
        byte[] l = ToUtf8Z(level);
        byte[] m = ToUtf8Z(message);
        fixed (byte* pl = l)
        fixed (byte* pm = m)
            _vtable->Log(_vtable->UserData, Id, pl, pm);
    }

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

    public bool AddImpulse(Vector3 impulse) =>
        _vtable != null && _vtable->ApplyImpulse(_vtable->UserData, Id, CseVec3.FromVector3(impulse)) != 0;

    public bool AddForce(Vector3 force) =>
        _vtable != null && _vtable->ApplyForce(_vtable->UserData, Id, CseVec3.FromVector3(force)) != 0;

    public bool PlayAnimation(string stateOrClip, float crossfadeSeconds = 0.15f)
    {
        if (_vtable == null || _vtable->PlayAnimation == null) return false;
        byte[] s = ToUtf8Z(stateOrClip);
        fixed (byte* ps = s)
            return _vtable->PlayAnimation(_vtable->UserData, Id, ps, crossfadeSeconds) != 0;
    }

    public bool SetAnimFloat(string param, float value)
    {
        if (_vtable == null || _vtable->SetAnimFloat == null) return false;
        byte[] p = ToUtf8Z(param);
        fixed (byte* pp = p)
            return _vtable->SetAnimFloat(_vtable->UserData, Id, pp, value) != 0;
    }

    public float GetAnimFloat(string param, float fallback = 0f)
    {
        if (_vtable == null || _vtable->GetAnimFloat == null) return fallback;
        byte[] p = ToUtf8Z(param);
        float outVal = fallback;
        fixed (byte* pp = p)
            return _vtable->GetAnimFloat(_vtable->UserData, Id, pp, &outVal) != 0 ? outVal : fallback;
    }

    public bool SetAnimBool(string param, bool value)
    {
        if (_vtable == null || _vtable->SetAnimBool == null) return false;
        byte[] p = ToUtf8Z(param);
        fixed (byte* pp = p)
            return _vtable->SetAnimBool(_vtable->UserData, Id, pp, value ? (byte)1 : (byte)0) != 0;
    }

    public bool SetAnimTrigger(string param)
    {
        if (_vtable == null || _vtable->SetAnimTrigger == null) return false;
        byte[] p = ToUtf8Z(param);
        fixed (byte* pp = p)
            return _vtable->SetAnimTrigger(_vtable->UserData, Id, pp) != 0;
    }

    public bool Destroy() => _vtable != null && _vtable->DestroyEntity(_vtable->UserData, Id) != 0;

    internal static byte[] ToUtf8Z(string s)
    {
        int len = Encoding.UTF8.GetByteCount(s);
        byte[] buf = new byte[len + 1];
        Encoding.UTF8.GetBytes(s, 0, s.Length, buf, 0);
        return buf;
    }
}

public sealed unsafe class World
{
    private readonly CseScriptHostVTable* _vtable;

    internal World(CseScriptHostVTable* vtable) => _vtable = vtable;

    public Entity Wrap(ulong entityId) => new(_vtable, entityId);

    public Entity CreateEntity(string name)
    {
        byte[] n = Entity.ToUtf8Z(name);
        fixed (byte* pn = n)
            return new Entity(_vtable, _vtable->CreateEntity(_vtable->UserData, pn));
    }

    public Entity FindByName(string name)
    {
        byte[] n = Entity.ToUtf8Z(name);
        fixed (byte* pn = n)
            return new Entity(_vtable, _vtable->FindByName(_vtable->UserData, pn));
    }

    public Entity InstantiatePrefab(string prefabPath, Vector3 worldPos)
    {
        byte[] p = Entity.ToUtf8Z(prefabPath);
        fixed (byte* pp = p)
            return new Entity(_vtable, _vtable->InstantiatePrefab(_vtable->UserData, pp, CseVec3.FromVector3(worldPos)));
    }

    public bool IsActionDown(string action)
    {
        byte[] a = Entity.ToUtf8Z(action);
        fixed (byte* pa = a) return _vtable->IsActionDown(_vtable->UserData, pa) != 0;
    }

    public bool WasActionPressed(string action)
    {
        byte[] a = Entity.ToUtf8Z(action);
        fixed (byte* pa = a) return _vtable->WasActionPressed(_vtable->UserData, pa) != 0;
    }

    public bool WasActionReleased(string action)
    {
        byte[] a = Entity.ToUtf8Z(action);
        fixed (byte* pa = a) return _vtable->WasActionReleased(_vtable->UserData, pa) != 0;
    }

    public float ActionAxis(string axis)
    {
        byte[] a = Entity.ToUtf8Z(axis);
        fixed (byte* pa = a) return _vtable->ActionAxis(_vtable->UserData, pa);
    }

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

    public float TimeSeconds => _vtable->TimeSeconds(_vtable->UserData);
}

// Unity-style static gameplay helpers backed by the active World.
public static class Input
{
    public static bool IsActionDown(string action) =>
        RuntimeBridge.ActiveWorld?.IsActionDown(action) ?? false;

    public static bool WasActionPressed(string action) =>
        RuntimeBridge.ActiveWorld?.WasActionPressed(action) ?? false;

    public static bool WasActionReleased(string action) =>
        RuntimeBridge.ActiveWorld?.WasActionReleased(action) ?? false;

    public static float GetAxis(string axis) =>
        RuntimeBridge.ActiveWorld?.ActionAxis(axis) ?? 0f;
}

public static class Physics
{
    public static bool AddImpulse(Entity entity, Vector3 impulse) =>
        entity != null && entity.AddImpulse(impulse);

    public static bool AddForce(Entity entity, Vector3 force) =>
        entity != null && entity.AddForce(force);

    public static void SetVelocity(Entity entity, Vector3 velocity)
    {
        if (entity != null) entity.Velocity = velocity;
    }

    public static Vector3 GetVelocity(Entity entity) =>
        entity != null ? entity.Velocity : Vector3.Zero;

    public static bool Raycast(Vector3 origin, Vector3 direction, float maxDistance, out RaycastHit hit)
    {
        var w = RuntimeBridge.ActiveWorld;
        if (w != null) return w.Raycast(origin, direction, maxDistance, out hit);
        hit = default;
        return false;
    }
}
