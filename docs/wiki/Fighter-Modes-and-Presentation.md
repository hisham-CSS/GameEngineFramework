# Fighter: modes and presentation

Verified: 2026-12-21 @ 5a3a55d

This page covers how the fight becomes something you can play and see. A game mode connects the simulation to the engine's input, update and draw calls. A small presentation library turns each simulation state into camera, animation and transforms, without ever changing that state.

![The title menu, where the modes are started](images/fighter-menu.jpg)

## The whole picture

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Host["Player or editor Game view"] --> Reg["GameModeRegistry"]
    Reg --> Mode["UntitledFighterMode"]
    Mode --> Sess["FightSession"]
    Sess --> State["GameState"]
    State --> Pose["SelectPose"]
    Pose --> Comp["ComposeFrame"]
    Clips["FighterClips"] --> Comp
    Look["FightLook"] --> Comp
    Comp --> Scene3D["FightScene: 3D<br/>entities and camera"]
    State --> View["DrawFightWorld: boxes in 2D"]
    Mode --> Hud["DrawFightHud"]
```

## Where the code is

| File | Role |
|---|---|
| `Games/UntitledFighter/Modes/src/UntitledFighterModes.cpp` | Registers the three modes |
| `Games/UntitledFighter/Modes/src/UntitledFighterMode.cpp` | The mode: setup, ticks, controls, lobby, hot reload |
| `Games/UntitledFighter/Modes/src/FightScene.cpp` | Creates the fighter and camera entities in the engine scene |
| `Games/UntitledFighter/Modes/src/FightView.cpp` | Draws boxes, stage lines and body colours with `Renderer2D` |
| `Games/UntitledFighter/Modes/src/FightHud.cpp` | Draws the text and bars |
| `Games/UntitledFighter/Game/src/PoseSelect.cpp` | Chooses a pose from a state |
| `Games/UntitledFighter/Presentation/src/` | Camera framing, clip frames, look settings. No GL |
| `Games/UntitledFighter/Assets/UntitledFighter/` | Menu, stage, replay, `fight_look.json`, `versus.json` |

## The modes

One class serves three modes. The constructor argument decides which.

| Menu slot | `ModeIntent` | What drives the fighters |
|---|---|---|
| 0 | `Training` | You, against a dummy that stands still |
| 1 | `Replay` | The recorded inputs in `base.csrp` |
| 2 | `Versus` | You, and a peer over the network |

The registration order is the menu order. `menu.cxml` refers to modes by number, so reordering the calls changes what each button does.

`MyCoreEngine::IGameMode` is the engine's interface. The host calls it like this:

```mermaid
sequenceDiagram
    participant H as Host
    participant M as UntitledFighterMode
    participant S as FightSession
    H->>M: Enter(context)
    M->>M: load character, prove, build tables, create entities
    loop every frame
        loop zero or more fixed steps
            H->>M: FixedTick(dt)
            M->>S: Tick, if one is due
        end
        H->>M: Update(dt)
        M->>M: place the 3D entities for the current state
        H->>M: Draw(renderer2D, width, height)
    end
    H->>M: Exit()
```

`Enter` always tries to show something. If the character file is broken, the mode still opens and the HUD prints the loader's own message.

### Which ticks run

Offline, a fixed step runs a tick unless the match is paused, stepping, slowed or finished. With a session live, those controls are ignored and the session decides. See [Session and netcode](Fighter-Session-and-Netcode.md).

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["FixedTick"] --> L{"In the versus lobby?"}
    L -->|yes| LS["Advance the lobby"]
    L -->|no| S{"Session live?"}
    S -->|yes| D["SessionDriver::Frame runs<br/>what the session asks for"]
    S -->|no| P{"Paused, slowed, or<br/>replay over?"}
    P -->|"no tick due"| X["Do nothing"]
    P -->|"tick due"| R{"Mode"}
    R -->|Replay| RT["Tick from the recording"]
    R -->|Training| TT["Latch the pad, then tick"]
```

## Controls

| Key | Does | | Key | Does |
|---|---|---|---|---|
| A, D | Walk | | SPACE | Pause |
| W, S | Jump, crouch | | `.` | One tick while paused |
| U, I, O | Light, medium, heavy punch | | `,` | Slow motion: 1, 1/2, 1/4, 1/8 |
| J, K, L | Light, medium, heavy kick | | R | Reset |
| TAB | Play the prover's combo | | C | Next character |
| V | Corner or midscreen | | B | Box overlay |
| ESC | Leave | | | |

A gamepad works too: X, Y and RB punch, A, B and LB kick, and the d-pad moves.

The table that maps buttons to moves is `MatchBuildOptions` in `UntitledFighterMode.cpp`. One button is bound to several moves, and the stance decides between them. LP gives the standing, crouching or air light punch.

### The demonstration

TAB plays the loop the prover found. The mode first rehearses it on a private copy of the state. If the rehearsal fails, nothing plays and the HUD says at which move it stopped. If it succeeds, a scripted input source takes over for 24 turns of the loop, then the pad gets control back.

### Hot reload

In training, the mode checks the character file, the model and the model's clip list every quarter second. After an edit it reloads and restarts the match. If the new file is broken, the old match continues and the HUD shows the error. It watches the staged copy beside the executable, not the source copy. Why a restart: [ADR-016](../adr/ADR-016-a-reload-restarts-the-match.md).

## From state to picture

The pose is a pure function of the state. `SelectPose` checks these in order, and the first match wins:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    K{"Knocked down?"} -->|yes| P1["knockdown"]
    K -->|no| H{"In hitstun?"}
    H -->|yes| P2["hitstun_stand or hitstun_air"]
    H -->|no| B{"In blockstun?"}
    B -->|yes| P3["blockstun_stand or<br/>blockstun_crouch"]
    B -->|no| M{"In a move?"}
    M -->|yes| P4["The move's clip, at<br/>frame moveFrame"]
    M -->|no| R{"Round over and<br/>standing still?"}
    R -->|yes| P5["ko or win"]
    R -->|no| J{"Airborne,<br/>crouching or<br/>walking?"}
    J -->|yes| P6["jump, crouch or walk"]
    J -->|no| P7["idle"]
```

A move's clip has exactly as many frames as the move, so the animation frame is the move frame. That is loader rule `A21`. The walk cycle is chosen from position, not from time, so feet do not slide and a rewind shows the same picture.

`ComposeFrame` then produces a `FrameComposition`: for each fighter a clip, a frame, a position, a yaw and a tint, plus a camera. Yaw is 0 facing right and 180 facing left. Models are turned, never mirrored with a negative scale.

`FightScene::Apply` writes that into ordinary engine entities. It writes the bone palette directly for the chosen frame, so the engine's animator does not run on these fighters.

### The camera

The scene camera is orthographic. It stays still until a fighter comes within 34 px of the edge of the view, then scrolls just enough, and stops at the stage walls. Its half width is 200 px, which is half the farthest separation plus a body. The 2D overlay uses the same framing, so boxes line up with the models.

### Overlay modes

| B cycles through | Models | Boxes |
|---|---|---|
| `BoxesOverMesh` (default) | Solid | Shown |
| `BoxesOverTranslucentMesh` | 35% opacity | Shown |
| `MeshOnly` | Solid | Hidden |

With no 3D model (for example `fighter_a_infinite`, which declares none), the mode draws a flat backdrop and the fighters as coloured 2D bodies.

### The HUD

`HudModel()` collects pointers and numbers into a `FightHudModel`, and `DrawFightHud` draws them. It shows health, the bindings, frame advantage on the last hit, the prover's verdict, the current combo, the ledger's losses, and a line for whatever has gone wrong. The frame advantage is measured from the kernel state when the hit lands, not read from the file.

## The look

`fight_look.json` sets the sun, exposure, outline, camera distance and per-slot tint. `ApplyFightLook` records the scene's old settings before changing them, and `RestoreLook` puts them back on exit. `ParseFightLook` refuses values that would clip the fighters or the room.

## The front end

The menu is an ordinary scene, `Games/UntitledFighter/Assets/UntitledFighter/menu.json`, whose UI document is `UI/menu.cxml`. The player boots it because the title answers `TitleFrontEndScene`. The menu's buttons call engine verbs, so it needs no C++ of its own. See [UI toolkit](UI-Toolkit.md).

## Under the Vulkan renderer

The title's screen is made of 2D drawing and UI, and both belong to the OpenGL renderer. This is what happens in each case:

| Where | What you see |
|---|---|
| Player, OpenGL | Everything. A player with a title front end uses OpenGL unless told otherwise |
| Player, `--vulkan` | The scene is ray traced. No menu, HUD or boxes are drawn, and no mode can be started, because modes start from the menu |
| Editor on OpenGL, Vulkan Game view on | While a mode owns the screen, the Game view uses OpenGL. The fight looks normal |
| Native Vulkan editor | The Game view is blank while a mode owns the screen. Neither path draws it |
| Editor Scene view, Vulkan ray tracing | The fighters appear, because they are ordinary entities. No boxes or HUD |

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Draw the Game view"] --> B{"Does a mode own the screen?"}
    B -->|no| V["Vulkan ray<br/>tracing, if<br/>enabled"]
    B -->|yes| C{"Native Vulkan editor?"}
    C -->|no| G["OpenGL renderer draws<br/>the fight and the HUD"]
    C -->|yes| N["Nothing is drawn"]
```

The code is in `Player/src/PlayerMain.cpp` (the `nativeVulkanMode_` branch) and `DrawGameViewport` in `Editor/src/EditorApplication.cpp`. The ray tracer does support orthographic cameras, which the [Fighter Studio](Fighter-Studio.md) preview and the Scene view can use.

## Limits and gotchas

- The dummy in training does nothing. There is no AI opponent.
- `Draw` skips the HUD if the context has no font, and the rest still draws.
- The mode's default match has no round timer and no round limit, so a knockout ends the round and nothing starts the next. Press R.
- `fight_look.json` is not watched on its own. It is read again when a character is loaded or reloaded, or when you enter the mode again.
- A scene swap during a mode deletes the 3D entities. The mode notices and builds them again on the next update.

## Changing this system

| Change | Tests |
|---|---|
| Mode behaviour, lobby, replay | `test_fight_mode`, `test_training_mode` |
| Pose choice | `test_pose_select` |
| Camera, clips, look, overlay | `test_fight_presentation` |
| Entities in the scene | `test_fight_reconciler` (needs a GL context) |
| Tap handling | `test_press_delivery` |

Rules to keep:

- Presentation reads the state and never writes it. It keeps no state of its own that affects what the fighters do.
- An animation never delays the simulation, and never moves a box.
- The fixed step, pause and slow motion never decide how many ticks run while a session is live.

To add a mode, write an `IGameMode`, add it at the end of `RegisterTitleGameModes`, and add a menu button with its index. See [ADR-023](../adr/ADR-023-one-game-mode-host.md).

## Related pages

- [Session and netcode](Fighter-Session-and-Netcode.md), [Fighter Studio](Fighter-Studio.md), [Fighter API](API-Fighter.md)
- [Rendering (OpenGL)](Rendering-OpenGL.md), [Vulkan ray tracing](Vulkan-Ray-Tracing.md), [Animation](Animation.md)
- Manual: [the fighting core](../manual/fighting-core.md)
