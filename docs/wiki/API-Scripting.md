# API: scripting (C++)

Verified: 2026-12-21 @ 5a3a55d

The C++ side of scripting: the component on an entity, the world that runs scripts, the interfaces between engine and language runtime, and the C# project helper. Everything is in namespace `MyCoreEngine` unless noted. For how the parts work together, read [Scripting-Overview](Scripting-Overview.md). For the classes a C# script uses, read [API-CSharp-SDK](API-CSharp-SDK.md).

All of it is single-threaded: call it from the thread that runs the application loop.

## Script types

Ids, errors and settings shared by every part of the seam.

**Header:** `Engine/src/script/ScriptTypes.h`

| Symbol | Meaning |
|---|---|
| `ScriptId` | Handle to one loaded script inside a backend. `Invalid` is 0 |
| `IsValid(ScriptId id)` | True for anything but `Invalid` |
| `ScriptEntity` | `uint64_t`. An entity as scripts see it; opaque |
| `kInvalidScriptEntity` | All bits set. "No entity" |

### ScriptError

Filled in by a backend when a load or a callback fails.

| Field | Default | Meaning |
|---|---|---|
| `message` | empty | Description. Empty means no error |
| `line` | `-1` | Source line, or -1 when unknown |
| `ok()` | - | True when `message` is empty |

### ScriptFieldDesc

One Inspector-editable field of a script.

| Field | Default | Meaning |
|---|---|---|
| `name` | empty | Field name in the script |
| `displayName` | empty | Label to show |
| `type` | empty | `float`, `bool`, `int`, `vec3`, `color` or `string` |
| `minVal` | `0` | Slider minimum. Equal limits mean no limit |
| `maxVal` | `0` | Slider maximum |

### ScriptTypeDesc

One script class a backend knows.

| Field | Meaning |
|---|---|
| `fullName` | Name with namespace |
| `shortName` | Class name alone |
| `displayName` | Label for menus |

### ScriptSettings

Passed to a backend when it starts.

| Field | Default | Used by |
|---|---|---|
| `scriptDirectory` | empty | `ScriptWorld`, to resolve script paths |
| `defaultAssemblyPath` | empty | CSharp: the assembly that holds the project's scripts |
| `instructionLimit` | `2'000'000` | Wasm: fuel per call |

## ScriptComponent

Attaches one script to an entity. Pure data; adding it does nothing until the next `ScriptWorld::Build`.

**Header:** `Engine/src/script/ScriptComponent.h`

| Field | Default | Meaning |
|---|---|---|
| `path` | empty | Path relative to `scriptDirectory`, or a class name for C# |
| `enabled` | `true` | When false, the script loads but gets no callbacks |
| `floatProps` | empty | Saved values by field name, applied before `OnStart` |
| `boolProps` | empty | Same, for `bool` |
| `intProps` | empty | Same, for `int` |
| `vec3Props` | empty | Same, as `std::array<float, 3>` |
| `colorProps` | empty | Same, as `std::array<float, 4>` |
| `stringProps` | empty | Same, for strings |

```c++
ScriptComponent sc;
sc.path = "SpinnerBehaviour.cs";
scene.registry.emplace<ScriptComponent>(entity, sc);
scripts.Rebuild(scene.registry);
scripts.Start(scene.registry);
```

## ScriptWorld

Owns the active backend and every script instance of one scene.

**Header:** `Engine/src/script/ScriptWorld.h`

### Setup

| Member | Does |
|---|---|
| `SetBackend(const std::string& name, const ScriptSettings& settings = {})` | Discards all instances and starts another backend. False if it is unknown or refuses to start; the world then has no backend |
| `BackendName()` | Name of the active backend, or empty |
| `Backend()` | The backend, or `nullptr`. Owned by the world |
| `HasBackend()` | True when a backend is active |
| `SetPhysics(PhysicsWorld* physics)` | Enables physics calls from scripts. Not owned |
| `SetInput(InputMap* input)` | Enables input queries. Not owned |
| `SetScene(Scene* scene, AssetManager* assets = nullptr)` | Enables prefab spawning, and binds the scene's registry. Not owned |
| `BindRegistry(entt::registry* reg)` | Points the host at a registry without building |
| `Host()` | The `IScriptHost` scripts call |
| `SourceResolver` | `bool(const std::string& path, std::string& outSource)` |
| `SetSourceResolver(SourceResolver r)` | Replaces reading from disk |

### Lifecycle

| Member | Does |
|---|---|
| `Build(entt::registry& reg)` | Loads a script for every `ScriptComponent` and applies saved values |
| `Clear()` | Sends `OnDestroy` to started instances and drops them all |
| `Rebuild(entt::registry& reg)` | `Clear`, then `Build`. Does not start |
| `IsBuilt()` | True after `Build` |
| `Start(entt::registry& reg)` | Runs `OnStart` on enabled instances |
| `Update(entt::registry& reg, float dt)` | Runs `OnUpdate`. Call once per frame |
| `FixedUpdate(entt::registry& reg, float fixedDt)` | Runs `OnFixedUpdate`. Call once per fixed tick |
| `DispatchCollision(entt::entity a, entt::entity b, const char* phase, bool isTrigger, const glm::vec3& point, const glm::vec3& normal, float impulse)` | Sends `OnCollision` to both sides. `phase` is `"begin"` or `"end"` |

### Status and messages

| Member | Does |
|---|---|
| `Statuses()` | One `ScriptStatus` per instance |
| `FailedCount()` | Instances that stopped with an error |
| `InstanceCount()` | All instances |
| `DrainMessages()` | The messages since the last build. Does not remove them |
| `ClearMessages()` | Empties the list |

| ScriptStatus field | Meaning |
|---|---|
| `entity` | The owner |
| `path` | Its script path |
| `loaded` | The backend accepted the script |
| `failed` | It hit an error and is no longer called |
| `error` | The error text |

### Reflection

Reads and writes a live instance's fields. Each returns false when the entity has no instance, or the field does not exist or has another type. Setters change the instance only, not the `ScriptComponent`. Only the CSharp backend reports fields.

| Member | Value type |
|---|---|
| `AvailableScriptTypes()` | List of `ScriptTypeDesc` for menus |
| `GetEntityScriptFields(entt::entity e)` | List of `ScriptFieldDesc` |
| `GetEntityScriptFloat(entt::entity e, const std::string& field, float& out)`, `SetEntityScriptFloat` | `float` |
| `GetEntityScriptBool`, `SetEntityScriptBool` | `bool` |
| `GetEntityScriptInt`, `SetEntityScriptInt` | `int` |
| `GetEntityScriptVec3`, `SetEntityScriptVec3` | `float[3]` |
| `GetEntityScriptColor`, `SetEntityScriptColor` | `float[4]` |
| `GetEntityScriptString`, `SetEntityScriptString` | `std::string` |

## InstallScripting

Wires a `ScriptWorld` into an application: picks a backend, connects physics and input, and subscribes to the frame and fixed ticks and to scene loads.

**Header:** `Engine/src/script/ScriptInstall.h`

| Symbol | Does |
|---|---|
| `InstallScripting(Application& app, Scene& scene, ScriptWorld& world, PhysicsWorld* physics = nullptr, InputMap* input = nullptr, const std::string& backendName = {}, const ScriptSettings& settings = {})` | Returns the fixed-tick handle. Falls back to the default backend, then to `Null` |

- `world`, `scene`, `physics` and `input` must outlive the run loop.
- Call it after `InstallPhysics`, so collisions arrive before `OnFixedUpdate`.
- It does not call `SetScene`, `Build` or `Start`. On a later scene load it does rebuild and start, if gameplay is enabled.

## IScriptBackend

What a language runtime implements. `ScriptWorld` is its only regular caller.

**Header:** `Engine/src/script/IScriptBackend.h`

### Identity and lifetime

| Method | Contract |
|---|---|
| `name()` | Registry name, such as `"CSharp"` |
| `language()` | Name for people |
| `initialize(const ScriptSettings& settings, IScriptHost* host)` | False leaves the world without a backend. `host` outlives the backend |
| `shutdown()` | Frees everything. Safe to call twice |
| `loadScript(const std::string& debugName, const std::string& source, ScriptError& err)` | Creates one instance. Returns `ScriptId::Invalid` and fills `err` on failure |
| `destroyScript(ScriptId id)` | Drops one instance |
| `destroyAllScripts()` | Drops all |
| `scriptCount()` | Live instances |

### Callbacks

Each returns false and fills `err` when the script fails.

| Method | Script hook |
|---|---|
| `hasCallback(ScriptId id, ScriptCallback cb)` | Asked once after loading; the result is cached |
| `callStart(ScriptId id, ScriptEntity self, ScriptError& err)` | `OnStart` |
| `callUpdate(ScriptId id, ScriptEntity self, float dt, ScriptError& err)` | `OnUpdate` |
| `callFixedUpdate(ScriptId id, ScriptEntity self, float fixedDt, ScriptError& err)` | `OnFixedUpdate` |
| `callDestroy(ScriptId id, ScriptEntity self, ScriptError& err)` | `OnDestroy` |
| `callCollision(ScriptId id, ScriptEntity self, const ScriptCollision& hit, ScriptError& err)` | `OnCollision` |

### Optional features

The defaults report "not supported", so a small backend can leave them out.

| Method | Default | Purpose |
|---|---|---|
| `supportsInstructionLimit()` | `false` | Informational |
| `supportsHotReload()` | `false` | Informational |
| `acceptsUnresolvedPath()` | `false` | True if a path need not be a readable file |
| `onReload()` | nothing | Called at the start of every `Build` |
| `listRegisteredTypes()` | empty | Script classes known to the runtime |
| `getFields(ScriptId id)` | empty | Editable fields of an instance |
| `getFloatField`, `setFloatField` | `false` | Field access |
| `getBoolField`, `setBoolField` | `false` | Field access |
| `getIntField`, `setIntField` | `false` | Field access |
| `getVec3Field`, `setVec3Field` | `false` | Field access, `float[3]` |
| `getColorField`, `setColorField` | `false` | Field access, `float[4]` |
| `getStringField`, `setStringField` | `false` | Field access |

### ScriptCallback

| Value | `ScriptCallbackName` returns |
|---|---|
| `Start` | `OnStart` |
| `Update` | `OnUpdate` |
| `FixedUpdate` | `OnFixedUpdate` |
| `Destroy` | `OnDestroy` |
| `Collision` | `OnCollision` |

### ScriptCollision

| Field | Default | Meaning |
|---|---|---|
| `other` | invalid | The other entity |
| `phase` | `"begin"` | `"begin"` or `"end"` |
| `isTrigger` | `false` | One side is a trigger |
| `point` | zero | World position |
| `normal` | zero | Contact normal |
| `impulse` | `0` | Strength, as the physics backend reports it |

## ScriptBackendRegistry

Maps names to backend factories.

**Header:** `Engine/src/script/ScriptBackendRegistry.h`

| Symbol | Does |
|---|---|
| `Factory` | Function that returns a `std::unique_ptr<IScriptBackend>` |
| `Register(const std::string& name, Factory factory)` | Adds or replaces an entry |
| `Create(const std::string& name)` | A new backend, or `nullptr` for an unknown name |
| `IsRegistered(const std::string& name)` | True if the name is known |
| `Available()` | All names, in registration order |
| `Clear()` | Removes all entries. For tests |
| `RegisterBuiltinScriptBackends()` | Registers Null, then CSharp and Wasm if they were compiled in |
| `DefaultScriptBackendName()` | `"CSharp"` if compiled in, otherwise `"Null"` |

```c++
RegisterBuiltinScriptBackends();
for (const std::string& name : ScriptBackendRegistry::Available())
    CSE_LOG_INFO("Script", name);
```

## IScriptHost

Everything a script can ask of the engine. `ScriptWorld` implements it; tests can supply their own. Every call checks the entity id, and returns false or an invalid id when it cannot be done.

**Header:** `Engine/src/script/IScriptHost.h`

### Identity, transform, hierarchy

| Method | Does |
|---|---|
| `log(ScriptEntity self, const char* level, const char* message)` | Writes to the engine log, channel "Script" |
| `getName(ScriptEntity e)` | The entity's name |
| `isValid(ScriptEntity e)` | True if the entity exists |
| `findByName(const char* name)` | First entity with that name |
| `getPosition(ScriptEntity e, glm::vec3& out)`, `setPosition` | Position, local to the parent |
| `getEulerDegrees`, `setEulerDegrees` | Rotation in degrees |
| `getScale`, `setScale` | Scale |
| `createEntity(const char* name)` | New entity with a name and a transform |
| `destroyEntity(ScriptEntity e)` | Removes the entity at once. Children and physics body stay |
| `instantiatePrefab` | Spawns a prefab file at a world position. Needs `SetScene` |
| `setParent(ScriptEntity child, ScriptEntity parent)` | Sets the parent; an invalid parent detaches. Refuses cycles |
| `getParent(ScriptEntity child)` | The parent, or an invalid id |

### Components

Names are those in `ComponentRegistry`. See [API-Scene](API-Scene.md).

| Method | Does |
|---|---|
| `hasComponent`, `addComponent`, `removeComponent` | By component name |
| `getFloatProperty`, `setFloatProperty` | A float field, by component and field name |
| `getBoolProperty`, `setBoolProperty` | A bool field |

### Physics

| Method | Does |
|---|---|
| `applyImpulse(ScriptEntity e, const glm::vec3& impulse)` | Changes a dynamic body's velocity at once |
| `applyForce` | Same as an impulse of `force / 60` |
| `setLinearVelocity(ScriptEntity e, const glm::vec3& v)`, `getLinearVelocity` | Body velocity |
| `raycast(const glm::vec3& origin, const glm::vec3& direction, float maxDistance, ScriptRayHit& out)` | Nearest hit |

| ScriptRayHit field | Default |
|---|---|
| `entity` | invalid |
| `point` | zero |
| `normal` | zero |
| `distance` | `0` |

### Input and time

| Method | Does |
|---|---|
| `isActionDown(const char* action)` | Held now |
| `wasActionPressed(const char* action)` | Pressed since the last tick of this kind. Safe in fixed ticks |
| `wasActionReleased(const char* action)` | Released this rendered frame. Can be missed in fixed ticks |
| `actionAxis(const char* axis)` | From -1 to 1 |
| `timeSeconds()` | Game time since the last build |

### Animation

| Method | Does |
|---|---|
| `playAnimation(ScriptEntity e, const char* stateOrClip, float crossfadeSeconds)` | Adds an `AnimatorComponent` if there is none |
| `setAnimFloat`, `getAnimFloat` | Controller parameter. Needs an animator |
| `setAnimBool`, `setAnimTrigger` | Controller parameter. Needs an animator |

## Script C ABI

The host as a flat C table, used by the CSharp backend. `userData` is the first argument of every function. Functions return 1 or 0 instead of `bool`.

**Header:** `Engine/src/script/ScriptCAbi.h`

| Symbol | Meaning |
|---|---|
| `CSE_SCRIPT_ABI_VERSION` | `3u`. Raise it whenever the table changes |
| `CseEntityId` | 64-bit entity id |
| `CSE_INVALID_ENTITY` | "No entity" |
| `CseVec3` | Three floats: `x`, `y`, `z` |
| `CseRayHit` | `entity`, `point`, `normal`, `distance` |
| `CseScriptHostVTable` | The table |
| `MakeScriptHostCAbi(IScriptHost* host)` | Builds a table that calls `host`, which must outlive it |

| Table entries, in order | Group |
|---|---|
| `abiVersion`, `userData` | Header |
| `log`, `createEntity`, `destroyEntity`, `isValid`, `findByName`, `instantiatePrefab` | Entities |
| `setParent`, `getParent` | Hierarchy |
| `getPosition`, `setPosition`, `getEulerDegrees`, `setEulerDegrees`, `getScale`, `setScale` | Transform |
| `hasComponent`, `addComponent`, `removeComponent` | Components |
| `getFloatProp`, `setFloatProp`, `getBoolProp`, `setBoolProp` | Component fields |
| `isActionDown`, `wasActionPressed`, `wasActionReleased`, `actionAxis`, `timeSeconds` | Input and time |
| `applyImpulse`, `applyForce`, `setLinearVelocity`, `getLinearVelocity`, `raycast` | Physics |
| `playAnimation`, `setAnimFloat`, `getAnimFloat`, `setAnimBool`, `setAnimTrigger` | Animation |

## CSharpProject

Finds the C# SDK and works out where a project's C# files live. All members are static. The process is described in [CSharp-Scripting](CSharp-Scripting.md#how-the-project-is-built).

**Header:** `Engine/src/script/CSharpProject.h`

| Method | Does |
|---|---|
| `FindSdk(const std::string& engineBinDir = "", const std::string& sourceRootHint = "")` | Looks for SDK assemblies and SDK projects |
| `IsRepoDemoWorkspace(const std::string& projectRoot, const std::string& engineBinDir = "", const std::string& sourceRootHint = "")` | True for the demo project inside the engine repository |
| `ResolveLayout(const std::string& projectRoot, const std::string& engineBinDir = "", const std::string& sourceRootHint = "")` | The paths to use. Writes nothing |
| `GenerateCsprojXml(const std::string& assemblyName, const CSharpSdkPaths& sdk, const std::string& targetFramework = "net10.0")` | Project file text (imports `CatSplat.SDK.props`, excludes `bin/`/`obj/`) |
| `GenerateSdkPropsXml(const CSharpSdkPaths& sdk)` | Auto-refreshed `CatSplat.SDK.props` text carrying SDK and Roslyn analyzer references |
| `GenerateSolutionText(const std::string& projectName, const std::string& csprojRelPath = "GameScripts.csproj")` | Visual Studio / Rider / Roslyn LSP `.sln` file text |
| `SyncIdeFiles(const std::string& projectRoot, const std::string& engineBinDir, const std::string& sourceRootHint, CSharpProjectLayout& outLayout, std::string& outError, bool forceRewriteCsproj = false)` | Refreshes `CatSplat.SDK.props` and `<Project>.sln`, creates `GameScripts.csproj` if missing (or forced), and seeds `.vscode/*` and `.editorconfig` |
| `EnsureProjectFile(const std::string& projectRoot, const std::string& engineBinDir, const std::string& sourceRootHint, CSharpProjectLayout& outLayout, std::string& outError)` | Calls `SyncIdeFiles(..., false)`: keeps an existing user-edited `.csproj` while refreshing `CatSplat.SDK.props` and `.sln` |
| `ResolveDefaultAssemblyPath(const std::string& projectRoot, const std::string& engineBinDir = "", const std::string& sourceRootHint = "")` | Value for `ScriptSettings::defaultAssemblyPath` |
| `HasCSharpSourceFiles(const std::string& projectRoot)` | True if the project has `.cs` scripts |
| `ComputeScriptsFingerprint(const std::string& scriptsDir)` | Deterministic 64-bit hash over sorted `.cs` relative paths, sizes and mtimes (skips `bin/` and `obj/`; 0 if empty) |
| `StarterBehaviourSource(const std::string& className, const std::string& namespaceName = "GameScripts")` | Text of a new script |

### CSharpSdkPaths

| Member | Meaning |
|---|---|
| `sdkDll`, `generatorsDll` | Built assemblies, or empty |
| `sdkProject`, `generatorsProject` | Project files, or empty |
| `hasBinaryRefs()` | Both assemblies were found |
| `hasProjectRefs()` | Both projects were found |
| `isValid()` | At least one pair was found |

### CSharpProjectLayout

| Field | Default | Meaning |
|---|---|---|
| `projectRoot` | empty | Game project folder |
| `csprojPath` | empty | Project file to build |
| `slnPath` | empty | Solution file (`.sln`) for external IDEs and Roslyn LSPs |
| `sdkPropsPath` | empty | Auto-refreshed `CatSplat.SDK.props` path (isolated projects only) |
| `scriptsDir` | empty | Folder with `.cs` files |
| `assemblyPath` | empty | Where the built assembly appears |
| `isIsolatedProject` | `true` | False for the repository demo workspace |

## Related pages

- [Scripting-Overview](Scripting-Overview.md)
- [CSharp-Scripting](CSharp-Scripting.md)
- [API-CSharp-SDK](API-CSharp-SDK.md)
- [API-Physics-Audio](API-Physics-Audio.md)
