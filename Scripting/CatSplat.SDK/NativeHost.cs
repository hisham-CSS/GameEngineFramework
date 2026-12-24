using System.Numerics;
using System.Runtime.InteropServices;

namespace CatSplat.SDK;

/// <summary>
/// Native C ABI 3D vector matching <c>CseVec3</c> in <c>Engine/src/script/ScriptCAbi.h</c>.
/// Intended for internal engine interop; gameplay scripts should use <see cref="Vector3"/>.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct CseVec3
{
    /// <summary>X component.</summary>
    public float X;
    /// <summary>Y component.</summary>
    public float Y;
    /// <summary>Z component.</summary>
    public float Z;

    /// <summary>Creates a native 3D vector.</summary>
    public CseVec3(float x, float y, float z) { X = x; Y = y; Z = z; }
    /// <summary>Converts to a managed <see cref="Vector3"/>.</summary>
    public Vector3 ToVector3() => new(X, Y, Z);
    /// <summary>Converts from a managed <see cref="Vector3"/>.</summary>
    public static CseVec3 FromVector3(Vector3 v) => new(v.X, v.Y, v.Z);
}

/// <summary>
/// Native C ABI raycast hit matching <c>CseRayHit</c> in <c>Engine/src/script/ScriptCAbi.h</c>.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public struct CseRayHit
{
    /// <summary>Hit entity id.</summary>
    public ulong Entity;
    /// <summary>World-space hit position.</summary>
    public CseVec3 Point;
    /// <summary>World-space hit surface normal.</summary>
    public CseVec3 Normal;
    /// <summary>Distance from ray origin to hit point.</summary>
    public float Distance;
}

/// <summary>
/// Byte-for-byte mirror of <c>CseScriptHostVTable</c> in <c>Engine/src/script/ScriptCAbi.h</c>.
/// Uses unmanaged Cdecl function pointers so calls work identically under CoreCLR JIT and NativeAOT.
/// </summary>
[StructLayout(LayoutKind.Sequential)]
public unsafe struct CseScriptHostVTable
{
    /// <summary>Expected C ABI version verified at runtime initialization.</summary>
    public const uint ExpectedAbiVersion = 3u;
    /// <summary>Sentinel value representing no entity.</summary>
    public const ulong InvalidEntity = ulong.MaxValue;

    /// <summary>ABI version populated by the native host.</summary>
    public uint AbiVersion;
    /// <summary>Opaque native host pointer passed as the first parameter to every function pointer.</summary>
    public nint UserData;

    /// <summary>Native host log callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, void> Log;
    /// <summary>Native host entity creation callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, ulong> CreateEntity;
    /// <summary>Native host entity destruction callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte> DestroyEntity;
    /// <summary>Native host entity validity callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte> IsValid;
    /// <summary>Native host find-by-name callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, ulong> FindByName;
    /// <summary>Native host prefab instantiation callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, CseVec3, ulong> InstantiatePrefab;

    /// <summary>Native host set-parent callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, ulong, byte> SetParent;
    /// <summary>Native host get-parent callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, ulong> GetParent;

    /// <summary>Native host get-position callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetPosition;
    /// <summary>Native host set-position callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetPosition;
    /// <summary>Native host get-Euler-degrees callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetEulerDegrees;
    /// <summary>Native host set-Euler-degrees callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetEulerDegrees;
    /// <summary>Native host get-scale callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetScale;
    /// <summary>Native host set-scale callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetScale;

    /// <summary>Native host has-component callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> HasComponent;
    /// <summary>Native host add-component callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> AddComponent;
    /// <summary>Native host remove-component callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> RemoveComponent;
    /// <summary>Native host get-float-property callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, float*, byte> GetFloatProp;
    /// <summary>Native host set-float-property callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, float, byte> SetFloatProp;
    /// <summary>Native host get-bool-property callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, byte*, byte> GetBoolProp;
    /// <summary>Native host set-bool-property callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, byte, byte> SetBoolProp;

    /// <summary>Native host action-down callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, byte> IsActionDown;
    /// <summary>Native host action-pressed callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, byte> WasActionPressed;
    /// <summary>Native host action-released callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, byte> WasActionReleased;
    /// <summary>Native host action-axis callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, byte*, float> ActionAxis;
    /// <summary>Native host elapsed-time callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, float> TimeSeconds;

    /// <summary>Native host apply-impulse callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> ApplyImpulse;
    /// <summary>Native host apply-force callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> ApplyForce;
    /// <summary>Native host set-linear-velocity callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetLinearVelocity;
    /// <summary>Native host get-linear-velocity callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetLinearVelocity;
    /// <summary>Native host raycast callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, CseVec3, CseVec3, float, CseRayHit*, byte> Raycast;

    /// <summary>Native host play-animation callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, float, byte> PlayAnimation;
    /// <summary>Native host set-animator-float callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, float, byte> SetAnimFloat;
    /// <summary>Native host get-animator-float callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, float*, byte> GetAnimFloat;
    /// <summary>Native host set-animator-bool callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte, byte> SetAnimBool;
    /// <summary>Native host set-animator-trigger callback.</summary>
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> SetAnimTrigger;
}
