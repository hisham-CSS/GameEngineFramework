# API: C# SDK

Verified: 2026-12-21 @ 5a3a55d

`CatSplat.SDK` is the assembly every C# script references. It builds with `<GenerateDocumentationFile>true</GenerateDocumentationFile>`, emitting `CatSplat.SDK.xml` beside `CatSplat.SDK.dll` for full IDE hover and signature help. Script authors need only the first part of this page, in namespace `CatSplat.SDK`. The rest covers the bridge to the engine and the source generator, for people who maintain them. The guide is [CSharp-Scripting](CSharp-Scripting.md).

Call the SDK only from script callbacks, on the engine's thread. Nothing in it is safe to use from another thread.

## EntityBehaviour

The base class of every script.

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

| Member | Description |
|---|---|
| `Self` | The `Entity` this script is attached to |
| `World` | Access to other entities, prefabs, input and time |
| `OnStart()` | Before the first other callback |
| `OnUpdate(float dt)` | Once per rendered frame, in seconds of game time |
| `OnFixedUpdate(float fixedDt)` | Every fixed tick |
| `OnCollision(CollisionInfo collision)` | A contact began or ended |
| `OnDestroy()` | The instance is going away. Can run without `OnStart`. Must not throw |

```csharp
public sealed class Door : EntityBehaviour
{
    [SerializeField(DisplayName = "Open Angle", Min = 0f, Max = 180f)]
    public float OpenAngle = 90f;

    public override void OnCollision(CollisionInfo hit)
    {
        if (hit.IsTrigger && hit.IsBegin)
            Self.EulerDegrees = new Vector3(0f, OpenAngle, 0f);
    }
}
```

## Attributes and marker interfaces

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

| Symbol | Description |
|---|---|
| `ScriptComponentAttribute` | Optional, on a class. Sets the name shown in the editor |
| `SerializeFieldAttribute` | On a public field. Shows it in the Inspector and saves it |
| `IComponent` | Empty interface. Nothing in the engine uses it |
| `ISystem` | Has `OnUpdate` and `OnFixedUpdate`. Nothing in the engine calls it |

| Attribute property | On | Description |
|---|---|---|
| `DisplayName` | Both | Label. Defaults to the class or field name |
| `Min` | `SerializeField` | Slider minimum, for `float` and `int` |
| `Max` | `SerializeField` | Slider maximum. Used when it is greater than `Min` |

## Entity

A handle to one entity. Creating or copying it is cheap, and it may refer to an entity that no longer exists; check `IsValid`. Methods that return `bool` return false when the call had no effect.

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

### Identity and transform

| Member | Description |
|---|---|
| `Id` | The 64-bit id |
| `IsValid` | True if the entity exists |
| `Position` | Get or set, local to the parent |
| `EulerDegrees` | Get or set rotation in degrees |
| `Scale` | Get or set |
| `Destroy()` | Removes the entity at once. Its children and physics body stay |
| `Log(string message, string level = "info")` | Writes to the engine log |

### Components

| Member | Description |
|---|---|
| `HasComponent(string name)` | By registered name, such as `"LightComponent"` |
| `AddComponent(string name)` | Adds a component with default values |
| `SetFloat(string component, string field, float value)` | Writes a float field |
| `GetFloat(string component, string field, float fallback = 0f)` | Reads a float field, or returns `fallback` |

### Physics

The entity needs a Dynamic `RigidBody` that existed when the physics world was built.

| Member | Description |
|---|---|
| `Velocity` | Get or set linear velocity |
| `AddImpulse(Vector3 impulse)` | Changes velocity at once |
| `AddForce(Vector3 force)` | One 60 Hz tick of force. Call it from `OnFixedUpdate` |

### Animation

| Member | Description |
|---|---|
| `PlayAnimation(string stateOrClip, float crossfadeSeconds = 0.15f)` | Blends to a state or clip. Adds an animator if there is none |
| `SetAnimFloat(string param, float value)` | Controller parameter |
| `GetAnimFloat(string param, float fallback = 0f)` | Reads it, or returns `fallback` |
| `SetAnimBool(string param, bool value)` | Controller parameter |
| `SetAnimTrigger(string param)` | Fires a trigger |

## World

Reached through `EntityBehaviour.World`.

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

| Member | Description |
|---|---|
| `Wrap(ulong entityId)` | An `Entity` for an id, unchecked |
| `CreateEntity(string name)` | New entity with a name and transform |
| `FindByName(string name)` | Never null. Check `IsValid` |
| `InstantiatePrefab(string prefabPath, Vector3 worldPos)` | Spawns a prefab. Scripts and bodies in it stay inactive |
| `IsActionDown(string action)` | Same as `Input.IsActionDown` |
| `WasActionPressed(string action)` | Same as `Input.WasActionPressed` |
| `WasActionReleased(string action)` | Same as `Input.WasActionReleased` |
| `ActionAxis(string axis)` | Same as `Input.GetAxis` |
| `Raycast(Vector3 origin, Vector3 direction, float maxDistance, out RaycastHit hit)` | Same as `Physics.Raycast` |
| `TimeSeconds` | Game time since scripts were last built |

## Input and Physics

Static shortcuts to the same calls. Action names are those bound in the engine's `InputMap`. An unknown name reads as not pressed and is logged once.

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

| Member | Description |
|---|---|
| `Input.IsActionDown(string action)` | Held now |
| `Input.WasActionPressed(string action)` | Newly pressed. Works in both kinds of tick |
| `Input.WasActionReleased(string action)` | Newly released. Use it in `OnUpdate` only |
| `Input.GetAxis(string axis)` | From -1 to 1 |
| `Physics.AddImpulse(Entity entity, Vector3 impulse)` | See `Entity.AddImpulse` |
| `Physics.AddForce(Entity entity, Vector3 force)` | See `Entity.AddForce` |
| `Physics.SetVelocity(Entity entity, Vector3 velocity)` | Sets linear velocity |
| `Physics.GetVelocity(Entity entity)` | Reads linear velocity |
| `Physics.Raycast(Vector3 origin, Vector3 direction, float maxDistance, out RaycastHit hit)` | Nearest hit. Can hit the caller's own body |

## Value types

**Header:** `Scripting/CatSplat.SDK/Ecs.cs`

| RaycastHit member | Description |
|---|---|
| `Entity` | What was hit |
| `Point` | World position |
| `Normal` | Surface normal |
| `Distance` | From the origin |

| CollisionInfo member | Description |
|---|---|
| `Other` | The other entity |
| `IsBegin` | True when contact starts, false when it ends |
| `IsTrigger` | One side is a trigger |
| `Point` | World position |
| `Normal` | Contact normal |
| `Impulse` | Strength. How it is computed depends on the physics backend |

| Color member | Description |
|---|---|
| `R`, `G`, `B`, `A` | Channels as floats |
| `Color(float r, float g, float b, float a = 1f)` | Constructor |
| `White`, `Black`, `Red`, `Green`, `Blue`, `Yellow` | Presets |

## Native interop types

C# copies of the structs in the engine's C header. Field order and size must match `Engine/src/script/ScriptCAbi.h`. Script code has no reason to use them.

**Header:** `Scripting/CatSplat.SDK/NativeHost.cs`

| Symbol | Description |
|---|---|
| `CseVec3` | `X`, `Y`, `Z` as floats |
| `ToVector3()`, `FromVector3(Vector3 v)` | Conversions |
| `CseRayHit` | `Entity`, `Point`, `Normal`, `Distance` |
| `CseScriptHostVTable` | The host function table |
| `ExpectedAbiVersion` | `3u`. Compared with the engine's table at startup |
| `InvalidEntity` | `ulong.MaxValue` |
| `AbiVersion`, `UserData` | First two fields of the table |

The function pointers, in table order:

| Fields | Group |
|---|---|
| `Log`, `CreateEntity`, `DestroyEntity`, `IsValid`, `FindByName`, `InstantiatePrefab` | Entities |
| `SetParent`, `GetParent` | Hierarchy. No SDK method uses them |
| `GetPosition`, `SetPosition`, `GetEulerDegrees`, `SetEulerDegrees`, `GetScale`, `SetScale` | Transform |
| `HasComponent`, `AddComponent`, `RemoveComponent` | Components. No SDK method uses `RemoveComponent` |
| `GetFloatProp`, `SetFloatProp`, `GetBoolProp`, `SetBoolProp` | Component fields. No SDK method uses the bool pair |
| `IsActionDown`, `WasActionPressed`, `WasActionReleased`, `ActionAxis`, `TimeSeconds` | Input and time |
| `ApplyImpulse`, `ApplyForce`, `SetLinearVelocity`, `GetLinearVelocity`, `Raycast` | Physics |
| `PlayAnimation`, `SetAnimFloat`, `GetAnimFloat`, `SetAnimBool`, `SetAnimTrigger` | Animation |

## RuntimeBridge

The static class that the C++ backend and the generated code both talk to. It holds the class factories, the field accessors and the live instances.

**Header:** `Scripting/CatSplat.SDK/RuntimeBridge.cs`

### Called by generated code

| Method | Registers |
|---|---|
| `RegisterFactory(string name, Func<EntityBehaviour> factory)` | How to create a class |
| `RegisterBehaviourInfo(string fullName, string shortName, string displayName)` | Its names |
| `RegisterFloatField`, `RegisterIntField` | A numeric field, with limits and get and set functions |
| `RegisterBoolField`, `RegisterVec3Field`, `RegisterColorField`, `RegisterStringField` | A field, with get and set functions |
| `RegisteredFactoryCount` | Number of names registered. A class has two |
| `Initialize(CseScriptHostVTable* vtable)` | Binds the host table. Rejects a wrong version |

### Called by the engine

These are `[UnmanagedCallersOnly]`: C++ holds pointers to them and C# code cannot call them. Those that return `int` return 1 for success and 0 for failure, except the count and the ones that fill a buffer, which return the number of bytes.

| Method | Does |
|---|---|
| `NativeInitialize` | Calls `Initialize` |
| `NativeLoadAssembly` | Loads a script assembly into a fresh collectible context and unloads the previous one |
| `NativeGetFactoryCount` | Returns `RegisteredFactoryCount` |
| `NativeGetRegisteredTypesJson` | Writes the class list into a buffer |
| `NativeCreateInstance` | Creates a script object and returns its id, or 0 |
| `NativeCallStart`, `NativeCallUpdate`, `NativeCallFixedUpdate`, `NativeCallCollision` | Runs a callback. Catches and logs exceptions |
| `NativeGetInstanceFieldsJson` | Writes the field list into a buffer |
| `NativeGetFloatField`, `NativeSetFloatField` | Field access |
| `NativeGetBoolField`, `NativeSetBoolField` | Field access |
| `NativeGetIntField`, `NativeSetIntField` | Field access |
| `NativeGetVec3Field`, `NativeSetVec3Field` | Field access |
| `NativeGetColorField`, `NativeSetColorField` | Field access |
| `NativeGetStringField`, `NativeSetStringField` | Field access |
| `NativeDestroyInstance` | Runs `OnDestroy` and drops the object. Does not catch exceptions |
| `NativeDestroyAll` | The same for all objects. The engine looks it up but never calls it |

## Source generator

A Roslyn incremental generator that runs during `dotnet build` and inside Roslyn-based IDEs/LSPs. It writes `CatSplatGeneratedRegistry.g.cs` and reports diagnostics `CSE001`–`CSE006` for invalid `[SerializeField]` declarations, non-public behaviours, missing parameterless constructors, and duplicate short class names.

**Header:** `Scripting/CatSplat.Generators/ScriptRegistryGenerator.cs`

| Symbol | Description |
|---|---|
| `ScriptRegistryGenerator` | The generator class |
| `ScriptRegistry` | The generated static class, in namespace `CatSplat.Generated` |
| `RegisterAll()` | Generated module initializer that calls `RuntimeBridge` for every class |
| `MetadataJson` | Generated constant listing classes and fields. Nothing reads it |

Which classes and fields it picks up is described in [CSharp-Scripting](CSharp-Scripting.md#how-a-class-is-found-the-source-generator).

## Related pages

- [CSharp-Scripting](CSharp-Scripting.md)
- [Scripting-Overview](Scripting-Overview.md)
- [API-Scripting](API-Scripting.md)
