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

public abstract class EntityBehaviour
{
    public Entity Self { get; internal set; } = null!;
    public World World { get; internal set; } = null!;

    public virtual void OnStart() { }
    public virtual void OnUpdate(float dt) { }
    public virtual void OnFixedUpdate(float fixedDt) { }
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

    public float ActionAxis(string axis)
    {
        byte[] a = Entity.ToUtf8Z(axis);
        fixed (byte* pa = a) return _vtable->ActionAxis(_vtable->UserData, pa);
    }

    public float TimeSeconds => _vtable->TimeSeconds(_vtable->UserData);
}
