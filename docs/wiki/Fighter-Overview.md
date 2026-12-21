# Fighter: overview

Verified: 2026-12-21 @ 5a3a55d

Untitled Fighting Game is the engine's first title: a 2D fighter whose rules run in a small integer simulation, whose characters are JSON files, and whose combos are checked by a prover. It lives in `Games/UntitledFighter/`. The rollback layer it plays over, `Net/`, is general and sits outside the title.

![The title's main menu](images/fighter-menu.jpg)

## The whole picture

Each box is a CMake target. An arrow means "links". The four libraries on the left know nothing about a window; the ones on the right plug the game into a host program.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    subgraph Headless["The game, no window needed"]
        Kernel["CseKernel"]
        Data["CseData"]
        Game["CseGame"]
        Pres["UntitledFighterPresentation"]
    end
    subgraph Seams["How it reaches a host"]
        Modes["UntitledFighterModes"]
        Panels["UntitledFighterEditor"]
        Front["UntitledFighterFrontEnd"]
        Cat["UntitledFighterCatalogue"]
    end
    Game --> Kernel
    Game --> Data
    Pres --> Game
    Modes --> Pres
    Modes --> Game
    Modes --> Net["CseNet"]
    Modes --> Engine["Engine"]
    Front --> Engine
    Panels --> Data
    Cat --> Game
    Data --> Prover["ComboProver"]
    Net --> Gekko["GekkoNet"]
```

## Where the code is

| Path | What it holds |
|---|---|
| `Games/UntitledFighter/Kernel/` | The simulation: state, movement, combat. See [Kernel](Fighter-Kernel.md). |
| `Games/UntitledFighter/Data/` | Character JSON, validation, the prover adapter, the bridge to kernel tables. See [Data and prover](Fighter-Data-and-Prover.md). |
| `Games/UntitledFighter/Game/` | The match session, input sources, replays, combo watching and searching, pose selection. |
| `Games/UntitledFighter/Presentation/` | Pure arithmetic from simulation state to camera, clips and transforms. No GL. |
| `Games/UntitledFighter/Modes/` | The playable game modes: training, replay, versus. |
| `Games/UntitledFighter/Editor/` | Two editor panels: Combo Prover and Fighter Authoring Studio. See [Fighter Studio](Fighter-Studio.md). |
| `Games/UntitledFighter/FrontEnd/` | One function that names the title's menu scene. |
| `Games/UntitledFighter/Catalogue/` | A command-line tool that cooks the showcase characters. |
| `Games/UntitledFighter/Assets/` | Characters, replays, stage, menu, look settings. |
| `Net/` | The session seam over GekkoNet, transports, handshake. See [Session and netcode](Fighter-Session-and-Netcode.md). |

## Why it is split this way

A rollback game replays the past. When a late input arrives, the game restores an old state and simulates forward again. That only works if the same inputs always give the same bytes, on every machine and compiler. The rules that make it so are in [DETERMINISM.md](../DETERMINISM.md). The library split exists to make those rules easy to keep:

| Library | Kept free of | What enforces it |
|---|---|---|
| `CseKernel` | Every other library | `Games/UntitledFighter/Kernel/CMakeLists.txt` stops the configure if the target links anything |
| `CseData` | The kernel library. It includes kernel headers for the table types but calls no kernel function | `Games/UntitledFighter/Data/CMakeLists.txt` stops the configure if it links `CseKernel` |
| `CseGame` | Everything except `CseKernel` and `CseData` | An exact link list check in `Games/UntitledFighter/Game/CMakeLists.txt` |
| `UntitledFighterPresentation` | Everything except `CseGame`, glm and nlohmann_json | An exact link list check in `Games/UntitledFighter/Presentation/CMakeLists.txt` |
| `CseNet` | Public exposure of GekkoNet | `Net/CMakeLists.txt` stops the configure if a GekkoNet include directory or link dependency becomes public |

The payoff is testing. Everything up to `UntitledFighterPresentation` runs in a unit test with no window, no GPU and no audio device.

The other direction matters as much. A title may depend on the engine; the engine may not depend on a title. `Engine/`, `Editor/`, `Player/` and `Cooker/` contain no fighter code. That rule is written at the top of `Games/UntitledFighter/CMakeLists.txt`.

## How the title plugs into a host

The host declares a function and never defines it. The title's library defines it, and carries a compile definition that switches on the host's call. So linking the library is the registration.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    Root["Root CMakeLists.txt links<br/>title libraries into hosts"]
    Root --> Ed["Editor"]
    Root --> Pl["PlayerDebug and<br/>PlayerShipping"]
    Ed -->|"CSE_EDITOR_TITLE_PANELS"| RP["editor::RegisterTitlePanels"]
    Ed -->|"CSE_HOST_TITLE_MODES"| RM["MyCoreEngine::RegisterTitleGameModes"]
    Pl -->|"CSE_HOST_TITLE_MODES"| RM
    Pl -->|"CSE_HOST_TITLE_FRONT_END"| FE["MyCoreEngine::TitleFrontEndScene"]
    RP --> P1["Fighter Authoring<br/>Studio, Combo Prover"]
    RM --> P2["Training, Replay, Versus"]
    FE --> P3["UntitledFighter/menu.json"]
```

| Seam | Declared in | Defined in |
|---|---|---|
| Editor panels | `Editor/src/EditorPanel.h` | `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp` |
| Game modes | `Engine/src/core/GameMode.h` | `Games/UntitledFighter/Modes/src/UntitledFighterModes.cpp` |
| Front end scene | `Engine/src/core/TitleFrontEnd.h` | `Games/UntitledFighter/FrontEnd/src/TitleFrontEnd.cpp` |

A second title copies this pattern. See [Backend seams](Backend-Seams.md) for the engine's other seams.

## From character JSON to a running match

This is the path one character takes. Note that the prover and the game read the same file but get separate translations of it. Each translation keeps a list of what it could not carry.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    File["fighter_a.json"] --> Load["LoadCharacterFile"]
    Load --> CD["CharacterData"]
    CD --> Prove["AnalyseCharacter"]
    Prove --> PR["ProverResult plus its losses"]
    CD --> Build["BuildMatchData"]
    Build --> MD["MatchData plus its losses"]
    MD --> Sess["FightSession"]
    Pad["Input sources"] --> Sess
    Sess -->|"Simulate, 60<br/>times a second"| GS["GameState"]
    GS --> Compose["ComposeFrame"]
    Compose --> Screen["Fighters, camera, HUD"]
    GS --> Watch["ComboWatcher"]
    PR --> Watch
    Watch --> Screen
```

1. `LoadCharacterFile` parses and validates the JSON. A file that breaks a rule is refused with the rule's name.
2. `AnalyseCharacter` asks the prover whether any combo can run forever in the corner.
3. `BuildMatchData` turns the moves into fixed-size integer tables.
4. `FightSession` calls `Simulate` once per tick with the inputs for that tick.
5. The presentation code reads the resulting state and decides what to draw. It never writes to the state.

## Limits and gotchas

- The authored fields the bridge does not carry have no effect in a match, even though the kernel supports them. Invincibility, move priority and hurtbox overrides are in this group. The table is on [Data and prover](Fighter-Data-and-Prover.md).
- The menu, the HUD and the fight itself need the OpenGL renderer. The title draws nothing under the native Vulkan paths. The details are on [Modes and presentation](Fighter-Modes-and-Presentation.md).
- Two playable characters ship: `Games/UntitledFighter/Assets/Characters/fighter_a.json` and `Games/UntitledFighter/Assets/Characters/fighter_a_infinite.json`. The second one has a deliberate endless combo, so the tools have something to find.

## Changing this system

| If you want to | Start at | Run |
|---|---|---|
| Add a mechanic | `Games/UntitledFighter/Kernel/` and [ADR-011](../adr/ADR-011-mechanics-are-fields.md) | `test_kernel`, `test_combat`, `test_p2_mechanics` |
| Add a field to character files | `Games/UntitledFighter/Data/src/CharacterData.cpp` | `test_character_data`, `test_match_bridge` |
| Add a game mode | `Games/UntitledFighter/Modes/src/UntitledFighterModes.cpp` | `test_fight_mode` |
| Add an editor panel | `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp` | `test_fighter_studio` |

Two invariants cover the whole title. No floating point, clock, allocation or unordered container may enter `Games/UntitledFighter/Kernel/` or `Games/UntitledFighter/Game/`'s simulation path. And every mechanic is a field in a character file, off by default, never a constant in the kernel.

## Related pages

- [Kernel](Fighter-Kernel.md), [Data and prover](Fighter-Data-and-Prover.md), [Session and netcode](Fighter-Session-and-Netcode.md)
- [Modes and presentation](Fighter-Modes-and-Presentation.md), [Fighter Studio](Fighter-Studio.md)
- [Fighter API](API-Fighter.md), [Net API](API-Net.md)
- Manual: [the fighting core](../manual/fighting-core.md)
- Background: [NORTHSTAR.md](../NORTHSTAR.md)
