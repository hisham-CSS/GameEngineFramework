using System.Collections.Concurrent;
using System.Globalization;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;

namespace CatSplat.SDK;

// Native host bridge invoked by EngineScriptCoreClr (via HostFXR) or
// NativeAOT-LLVM / NetWasm. Holds per-entity EntityBehaviour instances keyed
// by integer ScriptId so zero managed references cross the native boundary.
public static unsafe class RuntimeBridge
{
    private sealed class FieldAccessor
    {
        public string Name = "";
        public string DisplayName = "";
        public string Type = "float";
        public float Min;
        public float Max;
        public Func<EntityBehaviour, float>? GetFloat;
        public Action<EntityBehaviour, float>? SetFloat;
        public Func<EntityBehaviour, bool>? GetBool;
        public Action<EntityBehaviour, bool>? SetBool;
    }

    private sealed class InstanceRecord
    {
        public string TypeName = "";
        public EntityBehaviour Behaviour = null!;
    }

    private static CseScriptHostVTable* _vtablePtr;
    private static World? _world;
    private static readonly ConcurrentDictionary<string, Func<EntityBehaviour>> _factories = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<string, ConcurrentDictionary<string, FieldAccessor>> _fields = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<ulong, InstanceRecord> _instances = new();
    private static ulong _nextId = 1;

    public static void RegisterFactory(string name, Func<EntityBehaviour> factory)
    {
        _factories[name] = factory;
    }

    public static void RegisterFloatField(string typeName, string fieldName, string displayName,
                                          float min, float max,
                                          Func<EntityBehaviour, float> getter,
                                          Action<EntityBehaviour, float> setter)
    {
        var map = _fields.GetOrAdd(typeName, static _ => new ConcurrentDictionary<string, FieldAccessor>(StringComparer.Ordinal));
        map[fieldName] = new FieldAccessor
        {
            Name = fieldName,
            DisplayName = string.IsNullOrEmpty(displayName) ? fieldName : displayName,
            Type = "float",
            Min = min,
            Max = max,
            GetFloat = getter,
            SetFloat = setter
        };
    }

    public static void RegisterBoolField(string typeName, string fieldName, string displayName,
                                         Func<EntityBehaviour, bool> getter,
                                         Action<EntityBehaviour, bool> setter)
    {
        var map = _fields.GetOrAdd(typeName, static _ => new ConcurrentDictionary<string, FieldAccessor>(StringComparer.Ordinal));
        map[fieldName] = new FieldAccessor
        {
            Name = fieldName,
            DisplayName = string.IsNullOrEmpty(displayName) ? fieldName : displayName,
            Type = "bool",
            GetBool = getter,
            SetBool = setter
        };
    }

    public static int RegisteredFactoryCount => _factories.Count;

    public static int Initialize(CseScriptHostVTable* vtable)
    {
        if (vtable == null || vtable->AbiVersion != CseScriptHostVTable.ExpectedAbiVersion)
            return 0;
        if (_vtablePtr == null)
        {
            _vtablePtr = (CseScriptHostVTable*)NativeMemory.Alloc((nuint)sizeof(CseScriptHostVTable));
        }
        *_vtablePtr = *vtable;
        _world = new World(_vtablePtr);
        return 1;
    }

    [UnmanagedCallersOnly]
    public static int NativeInitialize(nint vtablePtr)
    {
        return Initialize((CseScriptHostVTable*)vtablePtr);
    }

    [UnmanagedCallersOnly]
    [System.Diagnostics.CodeAnalysis.UnconditionalSuppressMessage(
        "Trimming",
        "IL2026",
        Justification = "Dynamic assembly loading is only invoked by the CoreCLR host; NativeAOT/WASM builds link scripts statically and use source-generated ModuleInitializers.")]
    public static int NativeLoadAssembly(byte* assemblyPathUtf8)
    {
        if (assemblyPathUtf8 == null) return 0;
        string? path = Marshal.PtrToStringUTF8((nint)assemblyPathUtf8);
        if (string.IsNullOrEmpty(path) || !File.Exists(path)) return 0;
        try
        {
            string fullPath = Path.GetFullPath(path);
            AssemblyLoadContext alc = AssemblyLoadContext.GetLoadContext(typeof(RuntimeBridge).Assembly)
                                      ?? AssemblyLoadContext.Default;
            Assembly asm = alc.LoadFromAssemblyPath(fullPath);
            RuntimeHelpers.RunModuleConstructor(asm.ManifestModule.ModuleHandle);
            return 1;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine($"[CatSplat.SDK] NativeLoadAssembly failed: {ex}");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeGetFactoryCount() => _factories.Count;

    [UnmanagedCallersOnly]
    public static ulong NativeCreateInstance(byte* typeNameUtf8, ulong entityId)
    {
        if (typeNameUtf8 == null || _world == null) return 0;
        string? typeName = Marshal.PtrToStringUTF8((nint)typeNameUtf8);
        if (string.IsNullOrEmpty(typeName) || !_factories.TryGetValue(typeName, out var factory))
            return 0;

        EntityBehaviour inst = factory();
        inst.World = _world;
        inst.Self = _world.Wrap(entityId);
        ulong id = Interlocked.Increment(ref _nextId);
        _instances[id] = new InstanceRecord { TypeName = typeName, Behaviour = inst };
        return id;
    }

    [UnmanagedCallersOnly]
    public static int NativeCallStart(ulong scriptId, ulong entityId)
    {
        if (!_instances.TryGetValue(scriptId, out var rec) || _world == null) return 0;
        try
        {
            if (rec.Behaviour.Self.Id != entityId) rec.Behaviour.Self = _world.Wrap(entityId);
            rec.Behaviour.OnStart();
            return 1;
        }
        catch (Exception ex)
        {
            rec.Behaviour.Self?.Log($"Unhandled C# exception in OnStart: {ex.Message}", "error");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeCallUpdate(ulong scriptId, ulong entityId, float dt)
    {
        if (!_instances.TryGetValue(scriptId, out var rec) || _world == null) return 0;
        try
        {
            if (rec.Behaviour.Self.Id != entityId) rec.Behaviour.Self = _world.Wrap(entityId);
            rec.Behaviour.OnUpdate(dt);
            return 1;
        }
        catch (Exception ex)
        {
            rec.Behaviour.Self?.Log($"Unhandled C# exception in OnUpdate: {ex.Message}", "error");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeCallFixedUpdate(ulong scriptId, ulong entityId, float fixedDt)
    {
        if (!_instances.TryGetValue(scriptId, out var rec) || _world == null) return 0;
        try
        {
            if (rec.Behaviour.Self.Id != entityId) rec.Behaviour.Self = _world.Wrap(entityId);
            rec.Behaviour.OnFixedUpdate(fixedDt);
            return 1;
        }
        catch (Exception ex)
        {
            rec.Behaviour.Self?.Log($"Unhandled C# exception in OnFixedUpdate: {ex.Message}", "error");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeGetInstanceFieldsJson(ulong scriptId, byte* outUtf8, int capacity)
    {
        if (outUtf8 == null || capacity <= 2) return 0;
        if (!_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) || map.IsEmpty)
        {
            outUtf8[0] = (byte)'[';
            outUtf8[1] = (byte)']';
            outUtf8[2] = 0;
            return 2;
        }

        var sb = new StringBuilder();
        sb.Append('[');
        bool first = true;
        foreach (var kv in map)
        {
            if (!first) sb.Append(',');
            first = false;
            var f = kv.Value;
            sb.Append("{\"name\":\"").Append(f.Name)
              .Append("\",\"displayName\":\"").Append(f.DisplayName.Replace("\"", "\\\""))
              .Append("\",\"type\":\"").Append(f.Type)
              .Append("\",\"min\":").Append(f.Min.ToString("R", CultureInfo.InvariantCulture))
              .Append(",\"max\":").Append(f.Max.ToString("R", CultureInfo.InvariantCulture))
              .Append('}');
        }
        sb.Append(']');
        byte[] utf8 = Encoding.UTF8.GetBytes(sb.ToString());
        int n = Math.Min(utf8.Length, capacity - 1);
        Marshal.Copy(utf8, 0, (nint)outUtf8, n);
        outUtf8[n] = 0;
        return n;
    }

    [UnmanagedCallersOnly]
    public static int NativeGetFloatField(ulong scriptId, byte* fieldNameUtf8, float* outVal)
    {
        if (fieldNameUtf8 == null || outVal == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.GetFloat == null)
            return 0;
        *outVal = acc.GetFloat(rec.Behaviour);
        return 1;
    }

    [UnmanagedCallersOnly]
    public static int NativeSetFloatField(ulong scriptId, byte* fieldNameUtf8, float val)
    {
        if (fieldNameUtf8 == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.SetFloat == null)
            return 0;
        acc.SetFloat(rec.Behaviour, val);
        return 1;
    }

    [UnmanagedCallersOnly]
    public static int NativeGetBoolField(ulong scriptId, byte* fieldNameUtf8, byte* outVal)
    {
        if (fieldNameUtf8 == null || outVal == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.GetBool == null)
            return 0;
        *outVal = acc.GetBool(rec.Behaviour) ? (byte)1 : (byte)0;
        return 1;
    }

    [UnmanagedCallersOnly]
    public static int NativeSetBoolField(ulong scriptId, byte* fieldNameUtf8, byte val)
    {
        if (fieldNameUtf8 == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.SetBool == null)
            return 0;
        acc.SetBool(rec.Behaviour, val != 0);
        return 1;
    }

    [UnmanagedCallersOnly]
    public static int NativeDestroyInstance(ulong scriptId)
    {
        if (!_instances.TryRemove(scriptId, out var rec)) return 0;
        rec.Behaviour.OnDestroy();
        return 1;
    }

    [UnmanagedCallersOnly]
    public static void NativeDestroyAll()
    {
        foreach (var kv in _instances.ToArray())
        {
            if (_instances.TryRemove(kv.Key, out var rec))
                rec.Behaviour.OnDestroy();
        }
    }
}
