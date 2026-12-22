# Fighter Studio

Verified: 2026-12-21 @ 5a3a55d

The title adds two panels to the editor. The Fighter Authoring Studio edits a character's frame data and shows its boxes in the 3D viewport. The Combo Prover says whether the character has an endless combo, and re-runs as you edit. This page explains how they work together and where their preview differs from the game.

## The whole picture

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    J["Character JSON, staged copy"] -->|load| S["FighterAuthoringSession"]
    Studio["Fighter Authoring Studio"] <-->|"edits CharacterData"| S
    S -->|"live, unsaved data"| Prover["Combo Prover"]
    Prover -->|"click a move: jump to it"| S
    Studio -->|"PreviewSceneRequest"| Ed["Editor"]
    Studio -->|"ViewportOverlay"| Ed
    Ed --> VP["Scene viewport: posed<br/>fighters and boxes"]
    S -->|"Save"| J
    J -->|"polled every<br/>quarter second"| Mode["Training mode<br/>restarts the match"]
```

The two panels share one `FighterAuthoringSession`. That is why the prover sees an edit before you save it.

## Where the code is

| File | Role |
|---|---|
| `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp` | Registers both panels and creates the shared session |
| `Games/UntitledFighter/Editor/src/FighterStudioPanel.cpp` | The studio: loading, editing, saving, preview |
| `Games/UntitledFighter/Editor/src/FighterStudioMath.h` | Box and phase arithmetic, testable without an editor |
| `Games/UntitledFighter/Editor/src/ComboProverPanel.cpp` | The prover panel |
| `Games/UntitledFighter/Data/src/AuthoringTelemetry.cpp` | One log line per prover run |
| `Editor/src/EditorPanel.h` | The editor's general panel, overlay and preview types |
| `Editor/src/EditorTitlePreview.cpp` | Draws the overlay and spawns the preview entities |

The editor side is general. It knows about wire boxes, lines, labels and posed models, not about fighters. Any title can use it.

## Using it

1. Open the project in the editor. In the Window menu, switch on **Fighter Authoring Studio** and **Combo Prover**. Both are off by default.
2. Press **Load**, or one of the two shortcut buttons for the shipped characters.
3. Pick a move from the list. The preview shows both fighters in the Scene viewport.
4. Step through frames with the slider, **-1f**, **+1f** or **Active**.
5. Change a number. The prover's verdict updates.
6. Press **Save JSON**, or **Revert** to reload from disk.

### What you can edit

| Group | Fields |
|---|---|
| Frame data | Startup, active, recovery, hitstun, blockstun, hitstop |
| Contact | Damage, reach, pushback, stance, how it is blocked |
| Windows | Cancel window, invincibility windows, hurtbox override |
| Cancels | Add, remove, change delay and contact condition |

Not editable here: motion keys, launch, counter-hit bonuses, on-hit reactions, resource effects and guards, decay, movement and priority. Edit those in the JSON.

**Lock Total Frames to 3D Clip** keeps startup + active + recovery equal to the length of the move's animation. The loader requires that (rule `A21`), and a save that breaks it is refused.

## The preview

Each frame, the visible studio fills in two requests. The editor carries them out.

```mermaid
sequenceDiagram
    participant St as FighterStudioPanel
    participant Ed as EditorApplication
    participant Sc as Scene
    participant Vp as Scene viewport
    St->>St: EvaluateFrameBoxes for the selected frame
    St->>Ed: PreviewSceneRequest with two fighters and the stage
    St->>Ed: ViewportOverlay with boxes, lines and labels
    Ed->>Sc: create or update temporary entities
    Ed->>Sc: sample the clip at this frame into the pose
    Vp->>Vp: render with OpenGL or Vulkan ray tracing
    Ed->>Vp: draw the overlay on top
```

| Colour | Box |
|---|---|
| Yellow | Push box |
| Green | Hurtbox. Cyan when the move overrides it |
| Red | Hitbox, solid on active frames, faint on others when **Ghost Hitbox** is on |

A ruler between the fighters shows the gap. **Exact Reach** and **Whiff (+1px)** place the dummy at the edge of the move's range, which is the quickest way to check a reach value.

The preview fighters are real entities in the open scene. They have names starting with `[Preview]`, and the editor removes them before it saves, loads, clears or plays a scene. The overlay is drawn in 2D over the picture, so boxes are visible through the models.

The preview does nothing while the editor is playing.

## The Combo Prover panel

The panel hashes the character each frame and runs the prover only when the hash changes. From top to bottom it shows:

| Section | Answers |
|---|---|
| Verdict | Can any combo loop in the corner, and what is the loop |
| Openings | The same question for normal, counter-hit and airborne starts |
| Resource gap | Does the verdict rest on a resource, and does the game carry it |
| Dead cancels | Which cancels are written but too slow to work, and by how much |
| Projection | What the prover's model could not represent |

Clicking a move selects it in the studio and opens that panel.

### Telemetry

Every prover run appends one JSON line to `telemetry/prover_runs.jsonl` beside the content folder: time, file, a content hash, whether the data changed, the run time and the verdicts. It is a local file and nothing is sent anywhere. Why it exists: [ADR-017](../adr/ADR-017-one-line-per-prover-run.md).

## Save, then play

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Src["Games/UntitledFighter/Assets"] -->|"build stages a copy"| St["Exported, beside<br/>the executable"]
    Studio["Studio: Save JSON"] --> St
    St -->|"polled"| Game["Training mode"]
    St -.->|"you must copy it back"| Src
```

**The studio saves to the staged copy, not to the repository.** That makes hot reload work, but a later build can overwrite your edit with the source file. When you are happy with a change, copy the file back into `Games/UntitledFighter/Assets/Characters/` yourself.

## Where the preview and the game disagree

The studio computes boxes itself, using the same formula as `BuildFighterData`. `FighterStudio.HitboxReachBoundaryMatchesKernelContract` pins the reach edge. These are the known differences:

| Preview shows | The match does |
|---|---|
| Invincible frames glow | Nothing. Invincibility windows are not passed to the kernel |
| Hurtbox override in cyan | Uses the ordinary standing or crouching box |
| Cancel window, counted from tick 1 | Reads the same numbers as frames counted from 0, so the real window runs one frame later than the highlight |
| Fighters standing at a fixed gap | Pushback, walls and movement all apply |

The first two are gaps in the bridge, described on [Data and prover](Fighter-Data-and-Prover.md).

The preview also turns the models by plus and minus 90 degrees, while the game uses 0 and 180. The model files already face along the X axis, so preview fighters face into or out of the screen rather than each other. The boxes are unaffected.

## Limits and gotchas

- There is no undo in the studio. **Revert** goes back to the last save.
- Saving sorts the JSON keys, so the first save of a hand-ordered file makes a large diff.
- Removing a cancel and adding it again, or changing its contact condition, drops the notes stored on that edge.
- In `fighter_a_infinite.json`, saved changes to reach, pushback and damage are ignored on reload. The reason is on [Data and prover](Fighter-Data-and-Prover.md).
- The prover panel never receives an expected resource list, so rule `A03` is not checked. The load report carries a warning instead.
- The body size in the preview is the default 13 by 60 px, not a value from the file.

## Changing this system

| Change | Files | Tests |
|---|---|---|
| Box or phase arithmetic | `FighterStudioMath.h`, and `MatchBuilder.cpp` to match | `test_fighter_studio`, `test_match_bridge` |
| What a save writes | `SaveCharacterFilePatch` in `Games/UntitledFighter/Data/src/CharacterData.cpp` | `test_fighter_studio`, `test_character_data` |
| Telemetry fields | `Games/UntitledFighter/Data/src/AuthoringTelemetry.cpp` | `test_prover_telemetry` |
| Hot reload | `Games/UntitledFighter/Data/src/CharacterFileWatch.cpp` | `test_character_hotreload` |

To add an editable field, change `CharacterData`, add the widget and set `dirty`, then write it in `SaveCharacterFilePatch`. Forgetting the last step loses the edit without an error.

The editor must stay free of fighter code. If a panel needs something new from the viewport, add a general type to `Editor/src/EditorPanel.h`.

## Related pages

- [Editor](Editor.md), [Data and prover](Fighter-Data-and-Prover.md), [Modes and presentation](Fighter-Modes-and-Presentation.md)
- [Fighter API](API-Fighter.md), [Editor extension API](API-Editor.md)
- Manual: [the fighting core](../manual/fighting-core.md)
