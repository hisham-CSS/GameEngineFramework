using System.Runtime.InteropServices;
using System.Text;

namespace CatSplat.WasmExport;

// Host imports provided by EngineScriptWasm (WasmScriptBackend.cpp) in module "env".
internal static unsafe class WasmHostImports
{
    [DllImport("env", EntryPoint = "cse_log_str")]
    public static extern void LogStr(long entityId, byte* utf8Ptr, int len);

    [DllImport("env", EntryPoint = "cse_get_rot_y")]
    public static extern float GetRotY(long entityId);

    [DllImport("env", EntryPoint = "cse_set_rot")]
    public static extern int SetRot(long entityId, float x, float y, float z);

    [DllImport("env", EntryPoint = "cse_add_component")]
    public static extern int AddComponent(long entityId, byte* namePtr, int len);

    [DllImport("env", EntryPoint = "cse_set_float_prop")]
    public static extern int SetFloatProp(long entityId,
                                          byte* compPtr, int compLen,
                                          byte* fieldPtr, int fieldLen,
                                          float value);
}

// Guest exports invoked by WasmScriptBackend per entity instance.
public static unsafe class WasmEntrypoints
{
    [UnmanagedCallersOnly(EntryPoint = "on_start")]
    public static void OnStart(long entityId)
    {
        ReadOnlySpan<byte> msg   = "NetWasm C# on_start!"u8;
        ReadOnlySpan<byte> comp  = "LightComponent"u8;
        ReadOnlySpan<byte> field = "intensity"u8;

        fixed (byte* pMsg = msg)
            WasmHostImports.LogStr(entityId, pMsg, msg.Length);

        fixed (byte* pComp = comp)
        fixed (byte* pField = field)
        {
            WasmHostImports.AddComponent(entityId, pComp, comp.Length);
            WasmHostImports.SetFloatProp(entityId, pComp, comp.Length, pField, field.Length, 88.0f);
        }
    }

    [UnmanagedCallersOnly(EntryPoint = "on_update")]
    public static void OnUpdate(long entityId, float dt)
    {
        float y = WasmHostImports.GetRotY(entityId);
        WasmHostImports.SetRot(entityId, 0f, y + 90.0f * dt, 0f);
    }

    [UnmanagedCallersOnly(EntryPoint = "on_fixed_update")]
    public static void OnFixedUpdate(long entityId, float fixedDt)
    {
        _ = entityId;
        _ = fixedDt;
    }

    [UnmanagedCallersOnly(EntryPoint = "on_destroy")]
    public static void OnDestroy(long entityId)
    {
        _ = entityId;
    }
}
