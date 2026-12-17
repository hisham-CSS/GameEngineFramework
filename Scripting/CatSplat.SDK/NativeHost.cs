using System.Numerics;
using System.Runtime.InteropServices;

namespace CatSplat.SDK;

[StructLayout(LayoutKind.Sequential)]
public struct CseVec3
{
    public float X;
    public float Y;
    public float Z;

    public CseVec3(float x, float y, float z) { X = x; Y = y; Z = z; }
    public Vector3 ToVector3() => new(X, Y, Z);
    public static CseVec3 FromVector3(Vector3 v) => new(v.X, v.Y, v.Z);
}

[StructLayout(LayoutKind.Sequential)]
public struct CseRayHit
{
    public ulong Entity;
    public CseVec3 Point;
    public CseVec3 Normal;
    public float Distance;
}

// Byte-for-byte mirror of Engine/src/script/ScriptCAbi.h (CseScriptHostVTable).
// Uses unmanaged Cdecl function pointers so calls work identically under
// CoreCLR JIT (Editor) and NativeAOT / NativeAOT-LLVM (Shipping / WASM).
[StructLayout(LayoutKind.Sequential)]
public unsafe struct CseScriptHostVTable
{
    public const uint ExpectedAbiVersion = 3u;
    public const ulong InvalidEntity = ulong.MaxValue;

    public uint AbiVersion;
    public nint UserData;

    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, void> Log;
    public delegate* unmanaged[Cdecl]<nint, byte*, ulong> CreateEntity;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte> DestroyEntity;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte> IsValid;
    public delegate* unmanaged[Cdecl]<nint, byte*, ulong> FindByName;
    public delegate* unmanaged[Cdecl]<nint, byte*, CseVec3, ulong> InstantiatePrefab;

    public delegate* unmanaged[Cdecl]<nint, ulong, ulong, byte> SetParent;
    public delegate* unmanaged[Cdecl]<nint, ulong, ulong> GetParent;

    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetPosition;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetPosition;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetEulerDegrees;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetEulerDegrees;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetScale;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetScale;

    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> HasComponent;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> AddComponent;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> RemoveComponent;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, float*, byte> GetFloatProp;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, float, byte> SetFloatProp;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, byte*, byte> GetBoolProp;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte*, byte, byte> SetBoolProp;

    public delegate* unmanaged[Cdecl]<nint, byte*, byte> IsActionDown;
    public delegate* unmanaged[Cdecl]<nint, byte*, byte> WasActionPressed;
    public delegate* unmanaged[Cdecl]<nint, byte*, byte> WasActionReleased;
    public delegate* unmanaged[Cdecl]<nint, byte*, float> ActionAxis;
    public delegate* unmanaged[Cdecl]<nint, float> TimeSeconds;

    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> ApplyImpulse;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> ApplyForce;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3, byte> SetLinearVelocity;
    public delegate* unmanaged[Cdecl]<nint, ulong, CseVec3*, byte> GetLinearVelocity;
    public delegate* unmanaged[Cdecl]<nint, CseVec3, CseVec3, float, CseRayHit*, byte> Raycast;

    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, float, byte> PlayAnimation;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, float, byte> SetAnimFloat;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, float*, byte> GetAnimFloat;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte, byte> SetAnimBool;
    public delegate* unmanaged[Cdecl]<nint, ulong, byte*, byte> SetAnimTrigger;
}
