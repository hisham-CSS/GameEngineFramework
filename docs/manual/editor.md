# Using the Editor

Verified: 2026-08-17 @ e2f08bd

The Cat Splat Engine editor is the authoring tool for scenes: you place and parent entities, add components, tune rendering and physics, and press Play to run the game inside the editor. It is a Dear ImGui application built on top of the same `MyCoreEngine::Application` the shipped player uses, so what you see in the **Game** panel is what the player renders.

This page is the how-to. For how the editor is built, read [Editor](../wiki/Editor.md) in the wiki; for its classes, [the editor API](../wiki/API-Editor.md).

Source of truth for everything on this page: `Editor/src/EditorApplication.h` and the files that implement it ([which file does what](../wiki/Editor.md#where-the-code-is)), `Editor/src/EditorImGuiLayer.cpp`, `Editor/src/ImGuiInputMap.h`, `Editor/src/UndoHistory.h`, and `Editor/src/panels/`.

---

## The window and its panels

The editor opens a 1280x720 window titled "Cat Splat Engine" (`EditorApplication.h`). A single dockspace covers the whole window, so **every panel is dockable**. In OpenGL mode multi-viewports are enabled too, so a panel dragged outside the main window becomes a real OS window that can live on another monitor (`EditorImGuiLayer.cpp`). In native Vulkan mode panels stay inside the main window.

Every executable carries the Cat Splat Studios splat-cat icon. On Windows it is compiled in as a resource (`resources/app.rc` → `resources/CatSplat.ico`, named `GLFW_ICON` so GLFW also uses it as the window-class icon); on Linux the engine sets the window-manager icon at runtime from the staged `Exported/Icon/icon.png` (`TrySetWindowIconFromFile`, called in `Application::InitGL`, best-effort). To change the icon, regenerate both assets with `scripts/make_icon.py` — its header documents the exact command; no code changes needed.

Two ImGui settings are deliberately non-default:

| Setting | Effect |
| --- | --- |
| `ConfigFlags \|= ImGuiConfigFlags_ViewportsEnable` | Panels detach into real OS windows on any monitor. OpenGL mode only. |
| `ConfigWindowsMoveFromTitleBarOnly = true` | Windows move/undock only when dragged by tab or title bar. Dragging inside a panel body never yanks it around — essential for gizmo dragging in the Scene view. |

The panels are:

| Panel (window name) | Purpose |
| --- | --- |
| **Scene** | The editor "god camera" view. Gizmos, click-picking, asset drops, Play/Stop. |
| **Game** | What the game shows — rendered through the scene's camera entities. |
| **Scene Hierarchy** | Entity tree: create, delete, drag-to-parent. |
| **Inspector** | Components of the selected entity, or import settings of the selected asset. |
| **Assets** | Browser over `Exported/`: folder tree, contents, drag-to-spawn. |
| **Settings** | Four tabs — **Rendering** (quality tier, lighting/shadows, environment/IBL, post-processing, physics), **Editor** (time, input, layouts), **Audio** (backend + master volume), and **Engine v2** (script backend, C# build, renderer choice, ray tracing). Scene file I/O is in the title-bar **File** menu. |
| **Console** | Log messages. Clicking one that names an entity selects it. |
| **Profiler** | Frame-time graph and render counters. |
| **Material Editor** | Edit a `.mat` file or a live material and apply it to the selection. Applying is not undoable. |
| **Information** | Rendering statistics and the per-frame CPU breakdown. |
| **Edit** | Undo/redo buttons and the clickable command history. |
| **Asset Validation** | Output of an `AssetCooker validate` run (opens on demand). |
| **Build Settings** | Produces the shipped player from what is open. See below. |
| **Fighter Authoring Studio** | The title's own panel: character data and frame authoring. Registered by the game, not the editor. |
| **Combo Prover** | The title's own panel: the combo-termination verdict for a character file. Registered by the game, not the editor. |

### Two of those panels are not the editor's

**`Combo Prover` and `Fighter Authoring Studio` belong to the title**, and the
mechanism matters more than the panel: `editor::RegisterTitlePanels` is a seam the
*game* pushes itself through (`Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp`),
so `Editor/` contains no mention of a fighting game and the boundary is a
configure-time error rather than a habit. A second title adds its panels the same
way, and neither title needs the other. The seam is documented under
[Panel extension seam](../wiki/API-Editor.md#panel-extension-seam).

---

## Build Settings — the editor produces the player

Shipping used to be a separate executable and a dropdown, which made no sense:
the thing that knows what a build contains is the thing you authored it in. So
the editor produces the player ([ADR-008](../adr/ADR-008-editor-produces-the-player.md)).

Open it with **File > Build Settings...** or from the **Window** menu. The window
offers two routes. **Export Build**, under **Target & Export**, copies the
player that already sits beside the editor, adds the project's `Exported/`, and
does no compiling or checking. **Build**, under the collapsed header **Advanced:
Rebuild C++ Player from Source (CMake)**, compiles the player, installs a bundle
and checks it. [Build and export](../wiki/Build-and-Export.md) compares them and
says which targets run. The settings themselves live in
`Engine/src/core/BuildSettings.h` and the mechanism in
`Engine/src/core/BuildPipeline.h`, so the Player and the editor agree about what a
build *is* rather than each having an opinion.

Three things worth knowing before you ship something:

- **Build checks its result; Export Build does not.** The pipeline checks that the
  DLLs arrived, that every listed scene loads and that the first one has an enabled
  camera. It does not start the player.
- **Put `Exported/UntitledFighter/menu.json` first in the scene list.** The players
  built here open the title's front end before `project.json`'s scene, so a bundle
  without that file stops at startup, and neither route warns you.
  Ship that game with the OpenGL renderer: its menu does not draw in Vulkan.
- **A camera-less scene is a real hazard.** The shipped player must mirror the
  Game view; a saved scene with no camera entity silently falls back to free-fly,
  which looks like a working build and is not the one you authored.

---

## Combo Prover — the decision procedure, in the editor

The panel that makes the research visible: it loads a character file, runs the
*published* prover over it unmodified, and shows the verdict beside the things a
designer uses daily — dead cancels, unreachable moves, the settling index.

It is documented in full on the [fighting-core page](fighting-core.md#the-combo-prover-panel),
including the four different reasons a ranking certificate can be missing and the
projection-loss table that says what the verdict cannot see. Three things are
worth repeating here because they change how you read the panel:

- **The verdict answers the CORNER**, whatever the file says. A combo that dies
  there dies everywhere; one that loops there need not loop midscreen. The panel
  says so on its face, because a green tick it cannot back is worse than no tick.
- **`UNRESOLVED` is a budget statement, not an error.** It means the search hit
  its cap, and it never becomes a verdict.
- **The panel re-runs on data changes, not on frames.** Editing a character file
  is what makes it think; scrubbing the timeline is not.

---

## Game modes in the Game view

The Game panel does not only render the scene's cameras. A title can register
**game modes** through `MyCoreEngine::RegisterTitleGameModes`, and the editor
enters the same mode object the shipped Player does — which is the "Play ==
Player" property stated as a mechanism rather than a hope.

For this repository that means the fighting game's one mode, in its three
intents — **training**, **replay** and **versus** — is the object the editor
enters: box overlay, frame-data HUD, pause, slow motion and frame step; the
shipped replay on both slots; and the Versus lobby, the same object the Player
enters, which the tests take to LIVE over a loopback
(`FightMode.VersusReachesLiveThroughTheHandshakeOverALoopback`). A live online
match through the editor is review point R7's
([ROADMAP](../ROADMAP.md#r7--after-m25-two-people-one-match)) — no test enters
the mode through the editor host. The mode reads its slot, port and peer from
`Application::commandLine()`, which `Main.h` fills for every host, so pass
`--slot`/`--port`/`--peer` to the editor executable or edit `versus.json`. How
it works, and why frame step costs about six lines, is on the
[fighting-core page](fighting-core.md#the-modes-three-intents-one-presentation).

---

## Startup: the editor opens a scene file

The editor **does not build content in code**. At boot it reads `Exported/project.json` via `MyCoreEngine::ProjectSettings`, takes `startupScene` (default `"Exported/scene.json"`), and loads it with `SceneSerializer` (`EditorApplication.cpp`, in `Run()`).

* A scene on the command line wins: `Editor.exe Exported/scene.json` or `--scene <path>`. `--project <dir>` picks the project folder, and `--vulkan` or `--opengl` the renderer.
* The Scene camera starts at the scene's first enabled camera.
* If the load succeeds, the status line reads `Loaded startup scene: <path>`.
* If it fails, `createDefaultScene_` builds minimal content — a **Main Camera** entity and a **Ground** plane (visual plane + `RigidBody{Static}` + `PlaneCollider`) — and the status reads `No scene at '<path>' — created a default scene`.

Either way the status string is printed to the console and shown at the top of the **Settings > Editor** tab, under `Startup`.

> **Why this matters.** This used to be a hardcoded demo scene built on every launch, which made the editor lie about what a scene contained: your saved file was never what you saw at startup, so authored components (physics especially) looked like they "didn't save". They saved fine — the hardcoded scene replaced them before you ever saw them. The editor and the shipped player now open the same file, so they agree by construction.

> **Gotcha: never leave a scene camera-less.** Both the Game panel and the shipped player render through a `CameraComponent`. With no usable camera the Game panel renders nothing and prints "No camera in the scene.", and the shipped player reports the problem (a console message, plus a message box in shipping builds) before dropping to a free-fly diagnostic camera. Left unreported, that fallback reads as "the build ignored my camera" — which is why it is reported, and why `New Scene` seeds a Main Camera instead of giving you a truly empty registry.

---

## Scene panel — the god camera

The **Scene** window renders the offscreen scene target and resizes it to the panel's content region each frame.

### Camera controls

The editor drives the camera itself through ImGui input (`installInput(std::make_unique<ImGuiInputMap>())` + `setInternalCameraInput(false)`), so camera control keeps working even when the Scene panel is a detached window on another monitor.

| Input | Action |
| --- | --- |
| `W` / `S`, `Up` / `Down` | Move along `MoveForward` |
| `A` / `D`, `Left` / `Right` | Move along `MoveRight` |
| Gamepad left stick | Move; right stick looks |
| Right mouse button + drag | Free look (cursor is hidden and unbounded, so one drag can turn 360°) |
| Mouse wheel | Zoom — adjusts `Camera::Zoom` (the FOV), clamped to 1–45 degrees |
| `Esc` / gamepad Back | Quit ("Quit" binding in `Application::bindDefaultInput_`) |

Default movement speed is `Camera::SPEED_DEFAULT = 20.0f` and mouse sensitivity `0.1f` (`Engine/src/core/Camera.h`). Bindings can be changed via `Application::input()`.

> **Important — the input rule.** Camera keys and `Esc` act **only when the Scene viewport is focused, hovered, or you are mid-right-button look — and nothing in the game's own UI holds focus**. Everything else (typing in a field, scrolling the Assets panel, keyboarding in a detached panel on another monitor, a focused widget in the Game panel's UI) is treated as UI input and never moves the camera or quits the app. Text editing blocks camera keys regardless, in ImGui *or* in the game. The rule lives in the `SetUICaptureProvider` lambda in `EditorApplication::Run()`:
>
> ```c++
> const bool inViewport = viewportFocused_ || viewportHovered_ || camLooking_;
> MyCoreEngine::Application::UICapture caps;
> // The GAME's UI counts too, not just ImGui's.
> // A mode that owns the screen takes the keys as well.
> caps.keyboard = modes_.activeOwnsScreen() || ui_.WantTextInput() ||
>                 (!modes_.activeOwnsScreen() && uiWorld_.wantsKeyboard()) ||
>                 !inViewport;
> // the viewport is an ImGui window too — camera controls
> // must keep working while the mouse is over it
> caps.mouse = ui_.WantCaptureMouse() && !viewportHovered_;
> // Reported separately because `keyboard` above is mostly about
> // WHERE the pointer is, not about typing. Gameplay input keys off
> // this narrow flag alone.
> caps.textInput = ui_.WantTextInput() ||
>                  (!modes_.activeOwnsScreen() && uiWorld_.wantsTextInput());
> return caps;
> ```
>
> Both halves are widened by the game document deliberately. `inViewport` follows *hover* of the Scene image, while the game UI keeps receiving input for as long as the Game surface holds focus — so moving the cursor from the Game panel across the Scene viewport once made `keyboard` false while a game `TextField` still had focus, and `Esc` then reached the quit path and closed the editor. And a space typed into a game field is content: without the `textInput` half it also fired whatever gameplay action is bound to Space (`InputMap` binds `Jump` there by default).
>
> The old rule was "fly unless typing", which predates multi-viewports: with input aggregated across detached OS windows it moved the camera while you scrolled a panel on another screen.

Note that look/zoom are applied *after* this frame's scene render, so the image reflects a look one frame later. Gizmo and pick math use the current camera and stay self-consistent.

### Toolbar

`Translate` / `Rotate` / `Scale` radio buttons choose the gizmo operation, followed by **Play** (or a red **Stop** while playing) and the `(Ctrl+P)` hint.

**Vulkan RT** draws the view with the ray tracer instead of OpenGL. It is greyed out without the Slang compiler or a registered Vulkan backend. While it is on, the toolbar shows the GPU time, and **RT Opts** holds the denoiser, ambient occlusion, soft shadows, reflections, exposure and resolution scale. See [Vulkan ray tracing](../wiki/Vulkan-Ray-Tracing.md).

### Transform gizmo

When the selected entity has a `Transform`, an ImGuizmo handle is drawn in `LOCAL` space using the chosen operation. Two behaviours are worth knowing:

* **Parented entities are handled correctly.** The gizmo edits a *world* matrix; a parented entity stores *local* TRS, so the result is converted through the parent's world matrix before being decomposed.
* **Decomposition uses `MyCoreEngine::DecomposeTRS`, not ImGuizmo's.** ImGuizmo's Euler convention differs from `Transform::localMatrix()`'s `Y*X*Z` rebuild, which visibly re-oriented compound-rotated entities on any drag.

One drag produces exactly one undo entry ("Move (gizmo)" / "Rotate (gizmo)" / "Scale (gizmo)"), pushed on release.

### Click-picking

A left click inside the viewport that is not on the gizmo casts a ray from the cursor and tests it against every entity with `Transform` + `AABB`, using a conservative world-space box built from the transformed local AABB corners. The nearest hit is selected; a miss deselects (`pickEntity_`). Entities without an `AABB` cannot be picked this way — select them in the Scene Hierarchy.

### Dropping assets

Dragging a model out of the **Assets** panel and dropping it on the viewport spawns it where the drag lands: a ray is cast through the drop point and intersected with the ground plane `y = 0`; if the ray does not hit it (or hits farther than 500 units), the entity lands 10 units out along the ray.

---

## Game panel — what the game shows

The **Game** window renders the scene through the *camera entities*, using its own `RenderTarget` and its own `MyCoreEngine::Renderer`. Sharing the Scene view's renderer would thrash CSM cascades between two frusta every frame.

If the panel is closed or collapsed, the whole second render is skipped.

> **Note:** In native Vulkan (`Editor --vulkan`), the ray-traced Game view composites in-game UI documents and active game modes directly onto the Vulkan texture. In an **OpenGL** Editor window with the Game panel's **Vulkan RT** box ticked, HUDs pause while Vulkan RT replaces the OpenGL pass (run `Editor --vulkan` or untick **Vulkan RT** to preview HUDs).

### Who owns the keyboard

This panel is the one window in the editor holding **two** UIs: the editor's own toolbar widgets, and the *game's* UI inside the image. So "the panel is focused" is not enough to decide where a keystroke goes, and the editor tracks two things:

| State | Means |
| --- | --- |
| panel focused | this is the active window — but on its own it decides *nothing* about the keyboard |
| **surface focused** | and the thing holding the keyboard *inside* it is the game |

**Click the image to give the game the keyboard**; click the camera picker, the `Blend` field, or any other panel to take it back. While the game holds it the image is drawn with a highlight border, because otherwise "why does Tab not reach my HUD" has no visible answer.

Panel focus really is inert here. The Scene view keeps its keys while
`viewportFocused_ || viewportHovered_ || camLooking_`, and *hovering* the Scene
image is enough — so the fly camera and `Esc` keep working while the Game panel
is the active window, as long as the cursor is over the Scene view. The two
never fire on one press because the game's gate is the same expression,
negated, not because of panel focus.

The status readout on the toolbar reports **surface** focus, the flag that
actually gates things — not panel focus, which any click on the toolbar sets.

Only surface focus routes keys to the game, and only surface focus enables gameplay input. Both matter:

* ImGui keyboard navigation is enabled globally, so with the panel merely focused a single **Tab** was consumed twice — ImGui moved its own focus to the `Blend` field *and* the same keystroke moved focus inside the game's HUD. While the surface is focused the window carries `ImGuiWindowFlags_NoNavInputs`, which `io.NavActive` documents as exactly this off switch, so Tab belongs to the game alone.
* Typing `0.5` into `Blend` no longer also drives the player.

> **Gotcha:** the window flags are chosen at `ImGui::Begin`, before the frame's clicks are known, so ownership is sampled from the previous frame — the same one-frame delay the focus flag has always used, and imperceptible in practice.

### Camera selection and the override picker

Selection is driven by a `MyCoreEngine::CameraDirector` (`Engine/src/core/CameraDirector.h`):

* Automatically, it picks the **highest-priority enabled** `CameraComponent` that also has a `Transform`; ties break on the lowest entity **index** (not the raw handle — versions reset on scene load, so index ordering is what stays save/load-stable).
* When the winner changes, the view **blends** from the previous *output* pose to the new camera (position lerp, orientation slerp, fov/near/far/ortho-half-height lerp, smoothstep eased). The projection mode is discrete: the outgoing mode holds until the blend's midpoint and the incoming one takes over from there (`OrthoCamera.TheDirectorSwitchesModeAtTheBlendMidpoint`).

The toolbar has three controls and a readout:

| Control | Meaning |
| --- | --- |
| Camera combo | `Auto (director)` or a specific camera entity. Cameras with `enabled == false` are listed with a ` (disabled)` suffix and can still be previewed. |
| `Blend` | `defaultBlendSeconds`, 0–10 s. `0 = hard cut`. |
| Aspect lock | `Free`, `16:9`, `16:10`, `4:3`, `21:9`. **Defaults to `16:9`**, so the panel letterboxes from the first frame — the black bars are the control doing its job, not a broken render. |
| `<w>x<h>` | The **surface** resolution in pixels, dimmed. Last frame's number: this frame's panel size is not known until after the toolbar is drawn. |

The aspect lock constrains the **preview only** — the shipped player uses its
real window. It exists because a dockable panel's shape is an accident of your
layout, and a HUD authored against this panel at 2.3:1 reads quite differently
in a 16:9 window. The surface resolution beside it is the number that actually
decides how a HUD lays out, which is why it is shown rather than inferred.

While playing, a fourth item appears: an input-routing label saying whether the
game currently has the keyboard. See [Who owns the keyboard](#who-owns-the-keyboard).

If the overridden camera stops being valid (deleted, or its `CameraComponent` removed), the override is dropped rather than left armed — an undo could otherwise resurrect an entity under the same handle and silently hijack the Game view.

With no usable camera the panel shows:

```
No camera in the scene.
Select an entity and use Inspector > Add Component > Camera.
```

### What is shared with the Scene view

Scene-level state (lights, materials, rendering toggles) lives on the `Scene` and is shared automatically. The values that live on the renderer are mirrored each frame: sun direction, exposure, and — through `Renderer::CopyShadowSettingsFrom` — **every** CSM/shadow setting, not just the enable flag: cascade count, base resolution, max shadow distance, padding, depth margin, the slope/constant depth biases, front-face culling, the shadow biases, the per-cascade PCF kernels, the update policy, the cascade budget and the dynamic interval cap. Mirroring only the enable flag left the Game view on its construction defaults (4 cascades at 2048) while the quality tier and every Sun & Shadows slider moved the Scene view alone — the panel whose whole job is to preview the shipped build was showing better, longer-range shadows than the build.

The Game renderer is forced out of yaw/pitch sun mode first (`setUseSunYawPitch(false)`) — otherwise its own yaw/pitch default would overwrite the mirrored direction and your sun edits would never reach the Game view. The **split lambda** is deliberately *not* copied: setting a lambda also switches the pass into Lambda split mode, so mirroring it would silently change how the Game view splits its cascades.

> **Gotcha:** because the Game view keeps its **own** CSM state, any operation that invalidates shadows must rebuild **both** renderers. The editor does this through `forceAllCSMUpdate_()`, which calls `forceCSMUpdate()` on `renderer()` and `gameRenderer_`.

---

## Scene Hierarchy

`Editor/src/panels/SceneHierarchyPanel.cpp`. The tree is derived from `Parent` links: entities with a valid `Parent` become children, everything else is a root. Rows read `<Name> [<entity id>]`. An entity with no name reads `Unnamed [<id>]` and is dimmed unless it is the selected row (the row you are looking at stays legible against the highlight), so a placeholder never looks like a name someone chose — select it and type into the Inspector's Name field to give it one. The search box at the top filters by name.

| Action | How |
| --- | --- |
| Create an entity | `+ Create Entity` — makes an entity with `Name{"Entity"}` + `Transform`, selects it, records "Create entity". |
| Create a child | Right-click a row > **Create Child**. Adds `Parent{clicked entity}`. |
| Delete | Right-click > **Delete Entity** (leaf) or **Delete Entity (with children)**. One undo entry restores the whole subtree. |
| Unparent | Right-click > **Unparent**, or drag the row onto the empty space below the tree. |
| Re-parent | Drag one row onto another. |

Re-parenting goes through `MyCoreEngine::SetParentKeepWorld`, which refuses cycles and missing transforms and preserves the entity's world pose. Dropping onto the entity's *current* parent is a no-op, not a re-decompose.

All tree mutations are deferred to after the walk (the tree iteration must never mutate the registry mid-walk) and are validity-checked first: a drag payload holds a handle copied at drag *start*, and undo/redo can destroy it before the drop lands.

---

## Inspector

`Editor/src/panels/InspectorPanel.cpp`. The Inspector shows **only the components actually attached** to the selected entity, each in its own collapsible header with a native ✕ to remove it, plus an **Add Component** popup for everything missing. This mirrors the ECS truth underneath: an absent component occupies zero memory, so what the panel shows is exactly what is stored.

At the top, outside any component section: the editable **Name** and a disabled `Entity ID: <n>`.

The Name field is **always** there, whether or not the entity has a `Name` component — a name is identity, not a capability an entity opts into, and it is the one thing in this panel that is not a component section. Storage stays sparse: an empty field means unnamed and carries no component, so clearing the field removes it and the scene file writes no `"name"` key. That matters because the loader only creates a `Name` for entities the file names, so a scene like the shipped sample — 4 named entities out of 403 — would otherwise leave almost everything unrenameable.

### Transform

Not removable — everything positional depends on it (the Unity convention). Position / Rotation / Scale are `DragFloat3`s. If the entity has a parent, a hint reads `Local to parent '<name>'`, because a parented entity's TRS is local.

### Camera

| Field | Widget | Notes |
| --- | --- | --- |
| `projection` | Combo Perspective / Orthographic | Default Perspective. Undoable as one record; switching refits the shadow cascades. |
| `fovDeg` | Slider 20–120, `AlwaysClamp` (perspective only) | Default `60.0f`. Ctrl+Click typing cannot escape the range — a FOV outside (0,180) degenerates the projection. |
| `orthoHalfHeight` | Drag 0.001–100000 (orthographic only) | Default `10.0f`. World units from the view centre to the top edge. |
| `nearClip` | Drag, 0.001–100000 | Default `0.1f`. |
| `farClip` | Drag, 0.002–200000 | Default `1000.0f`. |
| `priority` | `DragInt` | Default `0`. Highest priority among enabled cameras wins. |
| `enabled` | Checkbox | Default `true`. Disabled cameras are never auto-selected. |

> **Important — the near/far invariant.** Widget bounds are **fixed constants**, and `near < far` is enforced in code right after each widget via `MinFarClipFor(nearClip)` (`Engine/src/core/Components.h`):
>
> ```c++
> inline float MinFarClipFor(float nearClip) {
>     return std::max(nearClip + 1e-3f, nearClip * 1.0001f);
> }
> ```
>
> Dynamic widget bounds can collapse to `v_min == v_max`, which this ImGui version treats as *unbounded* — clamping silently off — and a plain absolute epsilon is absorbed by float rounding at large depths, letting `near == far` reach `glm::perspective` as a division by zero (NaN projection, black render). Editing near past far pushes far along, Unity-style. Changing any lens value also refits the CSM cascades.

### Model

Shows the model's source path, or `(no model loaded — set a path or use the Assets panel)` for an empty `ModelComponent`. A path field plus a `Load` / `Replace` button assigns a model (which also refreshes the `AABB` and adds a `Transform` if missing).

* **Skinned models** also show their joint and clip counts, a debug scrub that poses the model at one frame of a clip, and **+ Animator**, which adds an animator with one state per clip.
* **Casts Shadows** — a checkbox over the `NoShadow` tag. Shadow casting is a property of rendered geometry, so it lives with the model.
* **Materials** — one sub-node per material slot **that a mesh actually uses**. The panel builds a used-slot mask from every mesh's `MaterialIndex()` and skips any slot nothing references, then numbers the survivors from 1 — so **Material 1** is the first *used* slot, not necessarily import slot 1. Import routinely leaves a spurious default material behind (Assimp adds one for OBJ) that no mesh renders with; listing it would offer a **Make unique** button whose every edit is invisible. Expect fewer sub-nodes here than the material count your DCC tool or the importer log reports: a slot missing from this list is unreferenced geometry-side, not a broken material. Slots start **(shared)** and are shown read-only: editing the shared material would silently change every entity using that model and bypass undo. Press **Make unique for this entity** to clone it into a `MaterialOverrides` entry — base colour, emissive, metallic, roughness and AO become editable, alongside a **Shading** model picker (`PBR` / `Toon (cel)`, with Bands 2–8 / Specular / Spec size / Rim when Toon is chosen) and an **Alpha mode** picker (`Opaque` / `Mask (cutout)` / `Blend`, adding `Opacity` under Blend, `Cutoff` under Mask, and a `Double sided` checkbox for either non-opaque mode) — and **Revert to shared** to drop the override again. A **Textures** summary lists which maps the material has. On a unique material the map paths can be edited, but the scene file does not store them: a changed texture path is lost when the scene is saved and reloaded.

> **Gotcha:** changing the caster set without moving anything — swapping a model, removing a model, toggling **Casts Shadows** — leaves stale shadows baked into far cascades, because the normal dirty-caster flow only reacts to transforms. The Inspector reports this back to the editor (its `Draw` returns `true`), which then calls `forceAllCSMUpdate_()`.

### Light

A point or spot light. Aim a spot with the entity's rotation: it points down the local -Z axis. Fields: type, enabled, colour, intensity, range in metres, and inner and outer angles for spots. These lights cast shadows only in the ray-traced view.

### Script

The script file, an enabled switch and, on the C# backend, a picker of the behaviours found in the compiled assembly. Public fields of the chosen behaviour appear as editable properties. Drop a script from **Assets** onto the field to assign it. See [C# scripting](../wiki/CSharp-Scripting.md).

### Animator

States, transitions, blend trees and parameters. Edits here are not recorded for undo. See [Animation](../wiki/Animation.md).

### Rigid Body

| Field | Default | Notes |
| --- | --- | --- |
| `type` | `Dynamic` | `Static` (never moves), `Kinematic` (moved by code, pushes dynamics), `Dynamic` (fully simulated). |
| `mass` | `1.0f` | Dynamic only. `0` = let the backend compute it from the shape. |
| `initialLinearVelocity` | `(0,0,0)` | Dynamic only. |
| `linearDamping` | `0.05f` | Dynamic only. |
| `angularDamping` | `0.05f` | Dynamic only. |
| `friction` | `0.5f` | Slider 0–1. |
| `restitution` | `0.0f` | Slider 0–1. |
| `isTrigger` | `false` | |

Mass/damping/velocity are hidden on non-dynamic bodies — they mean nothing there, so the editor does not offer knobs that silently do nothing. The section warns `No collider: this body will be skipped.` when no collider component is present, and reminds you `Simulated on Play (edit mode is static).`

### Colliders

| Component | Fields | Defaults |
| --- | --- | --- |
| `BoxCollider` | `halfExtents`, `offset` | `0.5` each, `(0,0,0)`. Scaled by the entity's Transform scale. |
| `SphereCollider` | `radius`, `offset` | `0.5f`, `(0,0,0)` |
| `CapsuleCollider` | `radius`, `halfHeight`, `offset` | `0.5f`, `0.5f`, `(0,0,0)`. Y-up; half height excludes the caps. |
| `PlaneCollider` | `offset` | `(0,0,0)`. Infinite ground plane; use on a Static body. |

> **Gotcha:** colliders are effectively **mutually exclusive**. `PhysicsWorld` uses the first shape it finds (Box, Sphere, Capsule, Plane in that order), so the Add Component menu only offers colliders when the entity has none — a second one would silently do nothing.

### Audio Source

| Field | Default | Notes |
| --- | --- | --- |
| `clip` | `""` | sound file path relative to the working dir (WAV/MP3/FLAC — `miniaudio_impl.cpp` does not enable Vorbis/OGG). |
| `volume` | `1.0f` | Slider 0–1. |
| `pitch` | `1.0f` | Slider 0.25–4×; also scales playback speed. |
| `loop` | `false` | |
| `playOnStart` | `true` | begins on Play / when the shipped game boots. |
| `spatial` | `true` | 3D: attenuates with distance from the listener. 2D: constant volume (music/UI). |
| `minDistance` / `maxDistance` | `1` / `100` m | 3D only: full volume within min, falling **linearly** to silence at max. Shown only when **Spatial** is on; min is kept strictly positive and max above min. |

Attenuation is linear, so `maxDistance` means what it says: gain reaches zero there, and raising it makes a source carry *further*. `minDistance` must stay above zero — every attenuation model divides by it, so `0` would silence the source at every distance instead of making it loud everywhere. The editor, the serializer and the backend all clamp to the same `kMinAudibleDistance` floor, so they cannot disagree.

The **Preview** button auditions the clip through the editor's always-on audio backend, so no Play press is needed. It plays **2D and one-shot** (so it is always audible and a stray audition self-stops even if you click away); **Stop** cuts a long one short.

### Audio Listener

A tag component (no fields): it marks the entity whose transform is the audio "ears". The first listener in the scene wins; with none, the fallback listener is used.

In the editor that fallback is the **Game** camera, not the Scene view's fly camera. Mixing for wherever you had flown to made distance-attenuated sources behave differently in Play than in the shipped player — the same scene could be quiet in the build and loud in the editor.

### Add Component

The popup lists only what the entity is missing: `Transform`, `Model`, `Camera`, `Light`, `Script`, `Audio Source`, `Animator`, `Audio Listener`, `Rigid Body`, `UI Document`, the four colliders, components registered through `ComponentRegistry`, and a **C# Scripts** submenu of compiled behaviours. Every component that needs a transform adds one if it is absent. When nothing is left it shows `(all components added)`.

`Name` is deliberately **not** in the list: the identity field at the top of the panel always offers it, so a menu item would be a second, worse route to the same state.

### Asset view

Clicking a file in the **Assets** panel hands the Inspector over to an asset view (`InspectorPanel::DrawAsset`) showing name, kind (Model / Texture / Scene / Shader), file size, relative path, and a **Copy Path** button. Textures additionally get **Import Settings** with a `Max Dimension` combo (`Unlimited`, 512, 1024, 2048, 4096) written to a sidecar; a hand-edited sidecar with some other value is shown honestly as `<n> (custom)` rather than masquerading as Unlimited. Other asset kinds show `No import settings for this asset type yet.`

Arbitration rule: an asset click gives the Inspector to the asset view, but the **entity selection itself is never cleared** — "Assign to Selected Entity" depends on it surviving. An entity newly selected this frame (hierarchy click, viewport pick, spawn landing) takes the Inspector back. Last selection wins.

---

## Assets

`Editor/src/panels/AssetBrowserPanel.cpp`. A view over the engine-owned `MyCoreEngine::AssetIndex`, rooted at `Exported`. Disk walking and rescan throttling for that root live in the index. A second root, **Scripting**, lists the C# sources.

Layout: a toolbar with **Up**, **+ New** (C# behaviour or folder), **Build C#**, **Refresh**, **Explorer**, **Validate**, an icon/list switch and a search box, then clickable breadcrumbs. Below that a folder tree on the left, a draggable splitter, and the selected folder's contents on the right.

| Item | Interaction |
| --- | --- |
| Folder | Single-click in the tree selects it; double-click in the contents pane drills in. |
| Model | Double-click spawns it in front of the camera; drag onto the Scene viewport spawns it where the drop lands; right-click for **Spawn in Scene** and **Assign to Selected Entity**. |
| Scene `.json` | Double-click loads it; right-click for **Load Scene** and **Set as Startup Scene**. Loading is disabled during Play. |
| Script | Drag onto the Inspector's Script field, or right-click for **Attach to Selected Entity** and **Open in Code Editor**. |
| Any file | Right-click for **Show in File Explorer**, **Copy Relative Path** and **Copy Full Path**. Double-clicking a file the editor does not handle opens it in its default program. |

Model loads are asynchronous: spawn/assign *request* the model and return immediately, and the toolbar shows `loading N...` while requests are in flight. The entity appears (undo-recorded) when the decode lands, at the position or target captured at request time. Cache hits complete inline in the same frame.

> **Gotcha — asset ops across Play.** The pending-op poll is gated off during Play. An op requested in edit mode that lands mid-play is deferred and applied to the *restored* edit scene afterwards. An op requested **during** Play is dropped at Stop — its intent died with the session.

**Validate** launches `AssetCooker.exe validate Exported` as a child process (crash and hang isolation: hostile assets take down the cooker, not the editor) and streams its stdout into the **Asset Validation** window, which reopens with the report and an exit-code line when the run finishes.

---

## Scene file operations (File menu)

Scene file I/O lives in the **File** menu on the custom title bar (Unity-style),
not in Settings: **New Scene**, **Open Scene…**, **Save Scene** (`Ctrl+S`),
**Save Scene As…**, **Save All** (`Ctrl+Shift+S`, scene + editor layout), and
**Set Current Scene as Player Startup** (writes `Exported/project.json`, the file
the Player reads at boot). All the scene-changing items are disabled during Play,
and so is the whole **Edit** menu — Undo/Redo/Clear History included, for the
same reason: recording is off during a session, so every history entry describes
the *pre-play* registry, and applying one to the live one resurrects entities
under handles that physics and scripts still hold. `doUndo_`/`doRedo_` refuse
outright as well, so no future caller can route around the menu.
The **Edit** menu holds Undo/Redo (with the entry labels) and Clear History; the
**Window** menu toggles each panel's visibility.

**Open Scene…** and **Save Scene As…** edit a scratch buffer, not the save
target while the popup is open, so typing a path and pressing Cancel changes
nothing. For **Open Scene…**, the target only moves when the load succeeds; for
**Save Scene As…**, pressing Save moves `currentScenePath_` to the typed path
before writing (`Editor/src/EditorApplication.cpp`), so a failed write still
retargets the open path (see [Editor](../wiki/Editor.md#limits-and-gotchas)).

**New Scene** re-seeds a default Main Camera + Ground and clears the selection,
undo history, Game-view director, in-flight model ops, and the physics, script
and audio worlds, then forces a CSM rebuild. It also leaves the scene
**untitled**: it has never been saved anywhere, so `Ctrl+S` and **Save Scene**
open **Save Scene As** rather than writing to whatever file happened to be open
before. **Set Current Scene as Player Startup** is disabled until it has a
file. Loading a scene (File menu or the Assets panel) does the
same clearing through `loadSceneFromFile_`.

> **Important:** wholesale scene replacement bypasses the departure-sphere
> dirty-caster flow. Without the forced rebuild, the old scene's shadows stay
> baked in cascades the new content never touches.

## Settings

A dockable window split into four tabs — **Rendering** (everything visual),
**Editor** (the tool itself), **Audio** (the global mix), and **Engine v2**
(scripting runtime and renderer).

### Rendering tab

**Quality** — a `Low` / `Medium` / `High` / `Custom` preset combo at the top.
Picking a tier calls `Renderer::ApplyQualityTier`, which fans out across AA, mesh
LOD + distance, projected-size culling, the depth pre-pass, shadow
cascades/resolution, and bloom. `Custom` leaves the individual controls below
untouched. Editing any control the tier owns flips the combo to `Custom` — the
value you set stands, only the label changes, so the box never claims "High"
while showing settings High would not produce. The tier is re-applied when the
editor boots a scene and whenever you load one. See
**[Post-processing & Quality Tiers](post-processing.md)**.

**Lighting** (collapsing header) merges the sun and the scene's direct light:

- *Direct Light*: `Dir` (drag), `Color`, `Intensity` (0–10).
- *Sun & Shadows*: a `Rotate Sun (Yaw/Pitch)` toggle (yaw −180–180 / pitch −89–89) or a direct `Sun dir` drag, plus `Use Sun Dir for Shading Light`; then the **Cascaded Shadows** controls — `CSM Enabled`, `Cascades` (1–4), `Base Resolution` (512–4096), `Split Lambda`, `Max Shadow Distance`, padding/margin/stability epsilons, `Update Budget`, dynamic-caster interval, acne biases + `Cull Front Faces`, per-cascade `PCF Radius`, **Force Rebuild CSM**, and a **CSM Debug** mode picker.

**Environment** — the sky/IBL source: a `Procedural sky` vs `HDRi file` picker
(an unreadable HDRi path falls back to the procedural sky, reported inline),
`Enable IBL`, `IBL Intensity` (0–4), `Exposure`, `Draw skybox`, `Sky brightness`,
and the procedural sky colours when that source is chosen.

**Post & Toggles** — anti-aliasing (FXAA), VSync, instancing, depth prepass, mesh
LOD + distance, the projected-size **Cull tiny objects** control, and the
scene-wide **Enable normal mapping** / **Enable PBR (Cook-Torrance)** switches,
plus a **Post-process** tree with a **Tone Mapper** picker, **Volumetric Fog**,
**Bloom**, **Ink outline**, **Colour grade**, and **Vignette** (each with its own sliders when enabled). A **Physics** section
follows: a **Backend** combo (only what this build registered), `Gravity`, a live
`Bodies: N` count, and a warning for collider-less bodies; switching backend is
refused during Play.

> **Tip from the code:** the projected-size cull is the lever that actually
> speeds up wide/bird's-eye views — those are vertex/instance-bound, and
> shadows/fill are effectively free there.

> The old scene-wide **Materials** sliders were removed: they were overridden
> per-draw by each material's own values. Materials — including **PBR/Toon
> shading** — are authored per-object in the Inspector's Model section.

### Editor tab

**Time** — `Paused`, `Time Scale` (0–4), `Fixed Tick (Hz)` (15–240); gameplay
time only (the editor camera ignores pause/time scale, and so does a mode's live rollback session — [DETERMINISM.md](../DETERMINISM.md) T3). **Input** — read-only
gamepad + axis diagnostics. **Layouts** — save/load named `.ini` window layouts.

### Audio tab

Shows the active **Backend** (`Miniaudio`, or `Null` when no device could be
opened — headless / no sound card, in which case everything runs but stays
silent) and a **Master volume** slider (0–1) scaling the whole mix. The change
applies live and is saved to `Exported/project.json` once the drag settles, so
the shipped player boots at the same volume. Per-source volume is separate — it
lives on the Audio Source component.

### Engine v2 tab

**Scripting Runtime** — pick the script backend, hot-reload scripts, rebuild the C#
project in the background, and create a new C# behaviour. The backend cannot change
during Play.

**RHI & Hardware Ray Tracing** — pick the renderer saved to `Exported/project.json`,
switch second-bounce ray-traced reflections on or off, and read what the GPU
supports. Changing the renderer needs a restart. **Restart Editor Now** works on
Windows only and starts the editor without its command-line arguments.

### Layouts

Type a name and press **Save Layout** to write `Layouts/<name>.ini` (the name is filtered to alphanumerics, `-`, `_`, and spaces). Saved layouts are listed with **Load** and **Delete** buttons. The session layout keeps auto-saving to `imgui.ini` on top of named ones.

A **default docking layout ships with the editor** (`Exported/Layouts/DefaultLayout.ini`). On a fresh install — no `imgui.ini` yet — it is copied to `imgui.ini` so the editor opens in the intended docked arrangement instead of every panel floating stacked on top of each other. Delete `imgui.ini` (next to the executable) and relaunch to return to it.

Separately, and **on every launch regardless of install age**, the shipped default is published into `Layouts/DefaultLayout.ini` (if it is not already there) so it always appears in the list above and you can re-apply it after moving things around. This step used to sit inside the fresh-install branch, which meant anyone who had ever run the editor before saw `(no saved layouts)` and had no way back to the default short of deleting `imgui.ini`.

> **Note:** loading a layout is deferred to *between* frames. `LoadIniSettingsFromDisk` re-applies settings to live windows through the settings handlers, which must run outside `NewFrame`/`Render`. The first-run default is an exception — it is *copied* to `imgui.ini` at startup and picked up by ImGui's normal load, because pre-loading settings before the first `NewFrame` trips an ImGui assert.

---

## Information

An auto-resizing window with a **Rendering Stats** header:

```
dt: 16.700 ms (59.9 FPS)
GPU: <GL_RENDERER string>
  3D submit:  x.xx ms
  editor UI:  x.xx ms
  swap/wait:  x.xx ms  (vsync ON)
Cascades: N, res: M
Draws / Instanced draws / Instances
Texture binds / VAO binds
Built items / Culled (frustum) / Culled (size) / Submitted
Lights (act/cull): N / M
LOD 0/1/2
GPU draw calls
```

Two lines earn their place:

* **GPU** — the `GL_RENDERER` string, queried once. In native Vulkan mode, the Vulkan device name. A hybrid laptop silently running on the Intel iGPU is roughly 4–5× slower than the dGPU, and this line is the fastest way to spot that.
* **The 3D submit / editor UI / swap breakdown** — which *third* of the frame is slow. GL is asynchronous, so 3D submission is usually small and the GPU wait (plus any vsync block) lands in **swap/wait**. A large **editor UI** number means the panels own the frame, not the renderer.

The panel deliberately reads the **Scene** view's render stats and is drawn *before* the Game view renders and overwrites them.

---

## Edit — undo and redo

The **Edit** window (`DrawEditHistory`) has **Undo** / **Redo** buttons, the `Ctrl+Z / Ctrl+Y` hint, and the full command list. Clicking a row rewinds or replays history to just after that entry; rows past the cursor are dimmed. `(initial state)` at the top rewinds everything. History is capped at `UndoHistory::kMaxEntries = 100`.

Keyboard: `Ctrl+Z` undo, `Ctrl+Shift+Z` and `Ctrl+Y` redo. They are deliberately inert in several situations:

* while typing in a text field (ImGui's own text-edit undo owns `Ctrl+Z` there),
* while a gizmo drag or a tracked widget edit is in flight (rewinding mid-manipulation corrupts history — ImGuizmo would stomp the undone transform from its drag-start anchors),
* while a drag-drop payload is in flight (undo could destroy the entity whose handle is mid-flight),
* while a popup or modal is open,
* during Play.

Continuous edits coalesce: a whole gizmo drag or `DragFloat` interaction becomes one entry, and edits that end up changing nothing are dropped. There is also a liveness protocol — `tickFrame` commits any edit whose widget stopped being submitted (entity deselected while a field was focused, dock tab switched, header collapsed), because its deactivation event can never be observed.

> **Gotcha:** undo/redo restore snapshots that overwrite transform matrices wholesale, so the departure pose never reaches the dirty-caster flow. Every undo, redo, and history jump therefore forces a full CSM rebuild on both renderers.

---

## Play mode

Press **Play** in the Scene toolbar or **Ctrl+P**. The toolbar turns into a red **Stop** button with the banner:

```
PLAYING — entity changes revert on Stop
```

(`PLAYING (paused) — ...` when the Time section's Paused box is ticked.)

What Play does (`startPlay_`):

1. cancels any half-open widget edit,
2. **snapshots the whole registry** into `playSnapshot_`,
3. disables undo recording,
4. resets the game clock so every session's first tick is deterministic,
5. builds native physics bodies from the **current edit-mode poses**, so play starts from exactly what you see,
6. compiles and starts the scripts — the script world is handed the editor's input map, then `Rebuild` compiles (a broken file is reported here, and a failed script is skipped) and `Start` runs `OnStart` — and starts the audio voices (`playOnStart` sources begin now),
7. enables the gameplay hooks (`FixedUpdate` / `Update`), which are off in edit mode.

What Stop does (`stopPlay_`), in this order: **leaves the active game mode** (`modes_.Leave()` runs first, so a mode's `Exit` sees a live scene), disables gameplay and gameplay input, re-enables undo recording, then — *before* the restore — destroys every physics body, clears the scripts (which fires `OnDestroy` while the entities still exist), and stops every audio voice; then restores the snapshot, cuts the Game view's director back to the edit-mode camera, drops play-requested asset ops, and forces a CSM rebuild.

> **If the game swapped scenes while playing**, Stop does not restore the snapshot at all — it reloads the scene you pressed Play in, from its file. The snapshot describes a scene that is no longer in the registry, so restoring it would resurrect entities from a different level. If that reload fails, the editor says so in the scene status line rather than leaving you in the played scene silently.

> ### IMPORTANT — Play snapshots, Stop restores
>
> **Anything you change to an entity during Play is discarded when you press Stop.** Play captures the registry and Stop rebuilds it from that capture, under the original entity handles. Moving something, editing a component, or spawning an entity mid-play does not survive. Undo cannot recover it either — play-mode changes are *discarded*, not undone, which is exactly why undo/redo is disabled while playing.
>
> The snapshot is a **closed list** of components (`EntitySnapshot` in `Editor/src/UndoHistory.h`): a component not tracked there is removed by the restore and never resurrected. Today it covers `Name`, `Transform`, `ModelComponent` (by asset path, presence tracked separately so an empty component survives), `AABB`, `MaterialOverrides`, `NoShadow`, `Parent`, `CameraComponent`, `LightComponent`, `ScriptComponent`, `RigidBody`, the four colliders, `AudioSourceComponent`, the `AudioListenerComponent` tag (an empty type, so its presence is the whole state), `UIDocumentComponent`, `AnimatorComponent`, and any other component registered in `ComponentRegistry` — so a scene-attached UI document survives Play/Stop and undo rather than being stripped.
>
> Scene-*level* settings are **outside** the snapshot and do stick: lights, materials, rendering toggles, sun/shadow settings. Only registry contents revert.
>
> Because handles are restored, your selection and the entire undo history stay valid across a play session. The selection only drops if you had a play-created entity selected at Stop.

Physics bodies exist only for the duration of a play session, so the solver never disturbs your edit-mode poses. Physics steps on the fixed tick as a *subscriber*, so a game's own `Application::SetFixedUpdate` hook still composes with it.

> **Gotcha:** the `Ctrl+P` handler shares the same gates as undo/redo. It is deliberately blocked while a drag is in flight — toggling play mid-drag would snapshot/restore around a half-applied manipulation and leak play-pose transforms into the edit scene and history — and while a modal popup is open, since starting play with a modal up would soft-lock it (modal buttons inherit the play-mode disabled flag, modals cannot be Escape-closed, and the modal blocks clicking Stop).

---

## A typical session

1. The editor opens your startup scene. Check **Settings > Editor** for the boot status if you are unsure what loaded.
2. Frame the shot in the **Scene** panel: hold RMB to look, `WASD` to fly, wheel to zoom. Remember the viewport must be focused or hovered.
3. Drag a model from **Assets** onto the viewport, or `+ Create Entity` in **Scene Hierarchy**.
4. Position it with the gizmo, or type exact numbers into the **Inspector**'s Transform.
5. Add a `Rigid Body` and one collider from **Add Component**. Watch for the `No collider: this body will be skipped.` warning.
6. Give the scene a camera if it has none, and check the framing in the **Game** panel.
7. **Ctrl+P** to play, **Ctrl+P** again to stop — and remember Stop throws away everything the session did to entities.
8. **File > Save Scene** (`Ctrl+S`), then **File > Set Current Scene as Player Startup** so the player boots into it.
