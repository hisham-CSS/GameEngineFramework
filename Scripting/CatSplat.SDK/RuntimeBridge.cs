using System.Collections.Concurrent;
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Text;

namespace CatSplat.SDK;

/// <summary>
/// Native host bridge invoked by <c>EngineScriptCoreClr</c> (via HostFXR) and by
/// source-generated <c>CatSplat.Generated.ScriptRegistry</c> module initializers.
/// Holds per-entity <see cref="EntityBehaviour"/> instances keyed by integer <c>ScriptId</c>.
/// </summary>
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
        public Func<EntityBehaviour, int>? GetInt;
        public Action<EntityBehaviour, int>? SetInt;
        public Func<EntityBehaviour, Vector3>? GetVec3;
        public Action<EntityBehaviour, Vector3>? SetVec3;
        public Func<EntityBehaviour, Color>? GetColor;
        public Action<EntityBehaviour, Color>? SetColor;
        public Func<EntityBehaviour, string>? GetString;
        public Action<EntityBehaviour, string>? SetString;
    }

    private sealed class BehaviourMeta
    {
        public string FullName = "";
        public string ShortName = "";
        public string DisplayName = "";
    }

    private sealed class InstanceRecord
    {
        public string TypeName = "";
        public EntityBehaviour Behaviour = null!;
    }

    private sealed class ScriptAssemblyLoadContext : AssemblyLoadContext
    {
        private readonly string _baseDir;

        public ScriptAssemblyLoadContext(string baseDir) : base(isCollectible: true)
        {
            _baseDir = baseDir;
        }

        [System.Diagnostics.CodeAnalysis.UnconditionalSuppressMessage(
            "Trimming",
            "IL2026",
            Justification = "Dynamic script assembly loading is only invoked by the CoreCLR host; NativeAOT/WASM link scripts statically.")]
        protected override Assembly? Load(AssemblyName assemblyName)
        {
            // Share CatSplat.SDK with the host ALC so EntityBehaviour, RuntimeBridge,
            // and attributes keep identical type identity across hot-reloads.
            if (string.Equals(assemblyName.Name, typeof(RuntimeBridge).Assembly.GetName().Name, StringComparison.OrdinalIgnoreCase))
                return typeof(RuntimeBridge).Assembly;
            if (!string.IsNullOrEmpty(assemblyName.Name) && !string.IsNullOrEmpty(_baseDir))
            {
                string candidate = Path.Combine(_baseDir, assemblyName.Name + ".dll");
                if (File.Exists(candidate))
                {
                    using var ms = new MemoryStream(File.ReadAllBytes(candidate));
                    return LoadFromStream(ms);
                }
            }
            return null;
        }
    }

    private static CseScriptHostVTable* _vtablePtr;
    private static World? _world;
    internal static World? ActiveWorld => _world;
    private static readonly ConcurrentDictionary<string, AssemblyLoadContext> _loadedContexts = new(StringComparer.OrdinalIgnoreCase);
    private static readonly ConcurrentDictionary<string, Func<EntityBehaviour>> _factories = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<string, BehaviourMeta> _behaviourMeta = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<string, ConcurrentDictionary<string, FieldAccessor>> _fields = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<ulong, InstanceRecord> _instances = new();
    private static ulong _nextId = 1;

    /// <summary>Registers a parameterless factory for a script behaviour name.</summary>
    public static void RegisterFactory(string name, Func<EntityBehaviour> factory)
    {
        _factories[name] = factory;
    }

    /// <summary>Registers Inspector display metadata for a script behaviour class.</summary>
    public static void RegisterBehaviourInfo(string fullName, string shortName, string displayName)
    {
        _behaviourMeta[fullName] = new BehaviourMeta
        {
            FullName = fullName,
            ShortName = shortName,
            DisplayName = string.IsNullOrEmpty(displayName) ? shortName : displayName
        };
    }

    /// <summary>Registers compiled getter/setter delegates for a serialized <see cref="float"/> field.</summary>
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

    /// <summary>Registers compiled getter/setter delegates for a serialized <see cref="bool"/> field.</summary>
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

    /// <summary>Registers compiled getter/setter delegates for a serialized <see cref="int"/> field.</summary>
    public static void RegisterIntField(string typeName, string fieldName, string displayName,
                                        float min, float max,
                                        Func<EntityBehaviour, int> getter,
                                        Action<EntityBehaviour, int> setter)
    {
        var map = _fields.GetOrAdd(typeName, static _ => new ConcurrentDictionary<string, FieldAccessor>(StringComparer.Ordinal));
        map[fieldName] = new FieldAccessor
        {
            Name = fieldName,
            DisplayName = string.IsNullOrEmpty(displayName) ? fieldName : displayName,
            Type = "int",
            Min = min,
            Max = max,
            GetInt = getter,
            SetInt = setter
        };
    }

    /// <summary>Registers compiled getter/setter delegates for a serialized <see cref="Vector3"/> field.</summary>
    public static void RegisterVec3Field(string typeName, string fieldName, string displayName,
                                         Func<EntityBehaviour, Vector3> getter,
                                         Action<EntityBehaviour, Vector3> setter)
    {
        var map = _fields.GetOrAdd(typeName, static _ => new ConcurrentDictionary<string, FieldAccessor>(StringComparer.Ordinal));
        map[fieldName] = new FieldAccessor
        {
            Name = fieldName,
            DisplayName = string.IsNullOrEmpty(displayName) ? fieldName : displayName,
            Type = "vec3",
            GetVec3 = getter,
            SetVec3 = setter
        };
    }

    /// <summary>Registers compiled getter/setter delegates for a serialized <see cref="Color"/> field.</summary>
    public static void RegisterColorField(string typeName, string fieldName, string displayName,
                                          Func<EntityBehaviour, Color> getter,
                                          Action<EntityBehaviour, Color> setter)
    {
        var map = _fields.GetOrAdd(typeName, static _ => new ConcurrentDictionary<string, FieldAccessor>(StringComparer.Ordinal));
        map[fieldName] = new FieldAccessor
        {
            Name = fieldName,
            DisplayName = string.IsNullOrEmpty(displayName) ? fieldName : displayName,
            Type = "color",
            GetColor = getter,
            SetColor = setter
        };
    }

    /// <summary>Registers compiled getter/setter delegates for a serialized <see cref="string"/> field.</summary>
    public static void RegisterStringField(string typeName, string fieldName, string displayName,
                                           Func<EntityBehaviour, string> getter,
                                           Action<EntityBehaviour, string> setter)
    {
        var map = _fields.GetOrAdd(typeName, static _ => new ConcurrentDictionary<string, FieldAccessor>(StringComparer.Ordinal));
        map[fieldName] = new FieldAccessor
        {
            Name = fieldName,
            DisplayName = string.IsNullOrEmpty(displayName) ? fieldName : displayName,
            Type = "string",
            GetString = getter,
            SetString = setter
        };
    }

    /// <summary>Total number of registered behaviour factory keys (each class registers both short and full names).</summary>
    public static int RegisteredFactoryCount => _factories.Count;

    /// <summary>Binds the native host vtable after validating <see cref="CseScriptHostVTable.ExpectedAbiVersion"/>.</summary>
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

    /// <summary>Unmanaged entry point invoked by C++ to bind the host vtable.</summary>
    [UnmanagedCallersOnly]
    public static int NativeInitialize(nint vtablePtr)
    {
        return Initialize((CseScriptHostVTable*)vtablePtr);
    }

    /// <summary>Unmanaged entry point that loads a compiled script assembly into a collectible load context.</summary>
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
            string baseDir = Path.GetDirectoryName(fullPath) ?? "";

            // Load from an in-memory byte copy into a collectible ALC so Windows
            // never locks the DLL file on disk during background `dotnet build`
            // and hot-reloading newly compiled scripts works live in-editor.
            byte[] dllBytes = File.ReadAllBytes(fullPath);
            string pdbPath = Path.ChangeExtension(fullPath, ".pdb");
            byte[]? pdbBytes = File.Exists(pdbPath) ? File.ReadAllBytes(pdbPath) : null;

            var alc = new ScriptAssemblyLoadContext(baseDir);
            Assembly asm;
            using (var dllStream = new MemoryStream(dllBytes))
            {
                if (pdbBytes != null)
                {
                    using var pdbStream = new MemoryStream(pdbBytes);
                    asm = alc.LoadFromStream(dllStream, pdbStream);
                }
                else
                {
                    asm = alc.LoadFromStream(dllStream);
                }
            }
            RuntimeHelpers.RunModuleConstructor(asm.ManifestModule.ModuleHandle);

            if (_loadedContexts.TryGetValue(fullPath, out var oldAlc))
            {
                try { oldAlc.Unload(); } catch { /* best-effort GC unload */ }
            }
            _loadedContexts[fullPath] = alc;
            return 1;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine($"[CatSplat.SDK] NativeLoadAssembly failed: {ex}");
            return 0;
        }
    }

    /// <summary>Unmanaged entry point returning <see cref="RegisteredFactoryCount"/>.</summary>
    [UnmanagedCallersOnly]
    public static int NativeGetFactoryCount() => _factories.Count;

    /// <summary>Unmanaged entry point serializing registered behaviour metadata to UTF-8 JSON.</summary>
    [UnmanagedCallersOnly]
    public static int NativeGetRegisteredTypesJson(byte* outUtf8, int capacity)
    {
        if (outUtf8 == null || capacity <= 2) return 0;
        var sb = new StringBuilder();
        sb.Append('[');
        bool first = true;
        foreach (var kv in _behaviourMeta.OrderBy(k => k.Value.DisplayName, StringComparer.OrdinalIgnoreCase))
        {
            if (!first) sb.Append(',');
            first = false;
            var m = kv.Value;
            sb.Append("{\"type\":\"").Append(m.FullName)
              .Append("\",\"shortName\":\"").Append(m.ShortName)
              .Append("\",\"displayName\":\"").Append(m.DisplayName.Replace("\"", "\\\""))
              .Append("\"}");
        }
        sb.Append(']');
        byte[] utf8 = Encoding.UTF8.GetBytes(sb.ToString());
        int n = Math.Min(utf8.Length, capacity - 1);
        Marshal.Copy(utf8, 0, (nint)outUtf8, n);
        outUtf8[n] = 0;
        return n;
    }

    /// <summary>Unmanaged entry point that constructs a script instance for an entity.</summary>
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

    /// <summary>Unmanaged entry point dispatching <see cref="EntityBehaviour.OnStart"/>.</summary>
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

    /// <summary>Unmanaged entry point dispatching <see cref="EntityBehaviour.OnUpdate"/>.</summary>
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

    /// <summary>Unmanaged entry point dispatching <see cref="EntityBehaviour.OnFixedUpdate"/>.</summary>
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

    /// <summary>Unmanaged entry point dispatching <see cref="EntityBehaviour.OnCollision"/>.</summary>
    [UnmanagedCallersOnly]
    public static int NativeCallCollision(ulong scriptId, ulong selfId, ulong otherId,
                                          byte isBegin, byte isTrigger,
                                          float px, float py, float pz,
                                          float nx, float ny, float nz,
                                          float impulse)
    {
        if (!_instances.TryGetValue(scriptId, out var rec) || _world == null) return 0;
        try
        {
            if (rec.Behaviour.Self.Id != selfId) rec.Behaviour.Self = _world.Wrap(selfId);
            var info = new CollisionInfo(
                _world.Wrap(otherId),
                isBegin != 0,
                isTrigger != 0,
                new Vector3(px, py, pz),
                new Vector3(nx, ny, nz),
                impulse);
            rec.Behaviour.OnCollision(info);
            return 1;
        }
        catch (Exception ex)
        {
            rec.Behaviour.Self?.Log($"Unhandled C# exception in OnCollision: {ex.Message}", "error");
            return 0;
        }
    }

    /// <summary>Unmanaged entry point serializing an instance's <c>[SerializeField]</c> descriptors to UTF-8 JSON.</summary>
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

    /// <summary>Unmanaged entry point reading a serialized <see cref="float"/> field.</summary>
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

    /// <summary>Unmanaged entry point writing a serialized <see cref="float"/> field.</summary>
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

    /// <summary>Unmanaged entry point reading a serialized <see cref="bool"/> field.</summary>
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

    /// <summary>Unmanaged entry point writing a serialized <see cref="bool"/> field.</summary>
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

    /// <summary>Unmanaged entry point reading a serialized <see cref="int"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeGetIntField(ulong scriptId, byte* fieldNameUtf8, int* outVal)
    {
        if (fieldNameUtf8 == null || outVal == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.GetInt == null)
            return 0;
        *outVal = acc.GetInt(rec.Behaviour);
        return 1;
    }

    /// <summary>Unmanaged entry point writing a serialized <see cref="int"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeSetIntField(ulong scriptId, byte* fieldNameUtf8, int val)
    {
        if (fieldNameUtf8 == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.SetInt == null)
            return 0;
        acc.SetInt(rec.Behaviour, val);
        return 1;
    }

    /// <summary>Unmanaged entry point reading a serialized <see cref="Vector3"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeGetVec3Field(ulong scriptId, byte* fieldNameUtf8, float* outX, float* outY, float* outZ)
    {
        if (fieldNameUtf8 == null || outX == null || outY == null || outZ == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.GetVec3 == null)
            return 0;
        Vector3 v = acc.GetVec3(rec.Behaviour);
        *outX = v.X; *outY = v.Y; *outZ = v.Z;
        return 1;
    }

    /// <summary>Unmanaged entry point writing a serialized <see cref="Vector3"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeSetVec3Field(ulong scriptId, byte* fieldNameUtf8, float x, float y, float z)
    {
        if (fieldNameUtf8 == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.SetVec3 == null)
            return 0;
        acc.SetVec3(rec.Behaviour, new Vector3(x, y, z));
        return 1;
    }

    /// <summary>Unmanaged entry point reading a serialized <see cref="Color"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeGetColorField(ulong scriptId, byte* fieldNameUtf8, float* outR, float* outG, float* outB, float* outA)
    {
        if (fieldNameUtf8 == null || outR == null || outG == null || outB == null || outA == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.GetColor == null)
            return 0;
        Color c = acc.GetColor(rec.Behaviour);
        *outR = c.R; *outG = c.G; *outB = c.B; *outA = c.A;
        return 1;
    }

    /// <summary>Unmanaged entry point writing a serialized <see cref="Color"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeSetColorField(ulong scriptId, byte* fieldNameUtf8, float r, float g, float b, float a)
    {
        if (fieldNameUtf8 == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.SetColor == null)
            return 0;
        acc.SetColor(rec.Behaviour, new Color(r, g, b, a));
        return 1;
    }

    /// <summary>Unmanaged entry point reading a serialized <see cref="string"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeGetStringField(ulong scriptId, byte* fieldNameUtf8, byte* outUtf8, int capacity)
    {
        if (fieldNameUtf8 == null || outUtf8 == null || capacity <= 1) return -1;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.GetString == null)
            return -1;
        string val = acc.GetString(rec.Behaviour) ?? "";
        byte[] utf8 = Encoding.UTF8.GetBytes(val);
        int n = Math.Min(utf8.Length, capacity - 1);
        Marshal.Copy(utf8, 0, (nint)outUtf8, n);
        outUtf8[n] = 0;
        return n;
    }

    /// <summary>Unmanaged entry point writing a serialized <see cref="string"/> field.</summary>
    [UnmanagedCallersOnly]
    public static int NativeSetStringField(ulong scriptId, byte* fieldNameUtf8, byte* valUtf8)
    {
        if (fieldNameUtf8 == null) return 0;
        string? name = Marshal.PtrToStringUTF8((nint)fieldNameUtf8);
        if (string.IsNullOrEmpty(name) ||
            !_instances.TryGetValue(scriptId, out var rec) ||
            !_fields.TryGetValue(rec.TypeName, out var map) ||
            !map.TryGetValue(name, out var acc) ||
            acc.SetString == null)
            return 0;
        string val = valUtf8 != null ? (Marshal.PtrToStringUTF8((nint)valUtf8) ?? "") : "";
        acc.SetString(rec.Behaviour, val);
        return 1;
    }

    /// <summary>Unmanaged entry point dispatching <see cref="EntityBehaviour.OnDestroy"/> and releasing one instance.</summary>
    [UnmanagedCallersOnly]
    public static int NativeDestroyInstance(ulong scriptId)
    {
        if (!_instances.TryRemove(scriptId, out var rec)) return 0;
        rec.Behaviour.OnDestroy();
        return 1;
    }

    /// <summary>Unmanaged entry point destroying and releasing all live instances.</summary>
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
