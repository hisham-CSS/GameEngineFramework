using System.Collections.Concurrent;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;

namespace CatSplat.SDK;

// Native host bridge invoked by EngineScriptCoreClr (via HostFXR) or
// NativeAOT-LLVM / NetWasm. Holds per-entity EntityBehaviour instances keyed
// by integer ScriptId so zero managed references cross the native boundary.
public static unsafe class RuntimeBridge
{
    private static CseScriptHostVTable* _vtablePtr;
    private static World? _world;
    private static readonly ConcurrentDictionary<string, Func<EntityBehaviour>> _factories = new(StringComparer.Ordinal);
    private static readonly ConcurrentDictionary<ulong, EntityBehaviour> _instances = new();
    private static ulong _nextId = 1;

    public static void RegisterFactory(string name, Func<EntityBehaviour> factory)
    {
        _factories[name] = factory;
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
        _instances[id] = inst;
        return id;
    }

    [UnmanagedCallersOnly]
    public static int NativeCallStart(ulong scriptId, ulong entityId)
    {
        if (!_instances.TryGetValue(scriptId, out var inst) || _world == null) return 0;
        try
        {
            if (inst.Self.Id != entityId) inst.Self = _world.Wrap(entityId);
            inst.OnStart();
            return 1;
        }
        catch (Exception ex)
        {
            inst.Self?.Log($"Unhandled C# exception in OnStart: {ex.Message}", "error");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeCallUpdate(ulong scriptId, ulong entityId, float dt)
    {
        if (!_instances.TryGetValue(scriptId, out var inst) || _world == null) return 0;
        try
        {
            if (inst.Self.Id != entityId) inst.Self = _world.Wrap(entityId);
            inst.OnUpdate(dt);
            return 1;
        }
        catch (Exception ex)
        {
            inst.Self?.Log($"Unhandled C# exception in OnUpdate: {ex.Message}", "error");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeCallFixedUpdate(ulong scriptId, ulong entityId, float fixedDt)
    {
        if (!_instances.TryGetValue(scriptId, out var inst) || _world == null) return 0;
        try
        {
            if (inst.Self.Id != entityId) inst.Self = _world.Wrap(entityId);
            inst.OnFixedUpdate(fixedDt);
            return 1;
        }
        catch (Exception ex)
        {
            inst.Self?.Log($"Unhandled C# exception in OnFixedUpdate: {ex.Message}", "error");
            return 0;
        }
    }

    [UnmanagedCallersOnly]
    public static int NativeDestroyInstance(ulong scriptId)
    {
        if (!_instances.TryRemove(scriptId, out var inst)) return 0;
        inst.OnDestroy();
        return 1;
    }

    [UnmanagedCallersOnly]
    public static void NativeDestroyAll()
    {
        foreach (var kv in _instances.ToArray())
        {
            if (_instances.TryRemove(kv.Key, out var inst))
                inst.OnDestroy();
        }
    }
}
