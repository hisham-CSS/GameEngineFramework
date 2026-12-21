# Fighter: data and prover

Verified: 2026-12-21 @ 5a3a55d

A character is one JSON file. The code on this page loads it, checks it, asks a prover whether any of its combos can run forever, and builds the integer tables the kernel plays. It also keeps a written record of every fact that got lost along the way.

## The whole picture

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    J["Character JSON"] --> L["LoadCharacterFile:<br/>parse and validate"]
    V["Variant patch"] --> LV["LoadCharacterVariant"]
    J --> LV
    L --> C["CharacterData"]
    LV --> C
    C --> A["AnalyseCharacter"]
    A --> P["Model of the character<br/>for comboprover"]
    P --> R["ProverResult: a<br/>verdict per opening"]
    A --> PL["Projection losses:<br/>file versus model"]
    C --> B["BuildMatchData"]
    B --> M["MatchData and MoveIndexMap"]
    B --> BL["Build losses: file<br/>versus kernel"]
    M --> S["RunComboSearch:<br/>play it and see"]
    S --> SV["ComboVerdict and a witness"]
    R -.->|"compared in tests<br/>and the catalogue"| SV
```

There are two answers to "can this combo loop?". The prover reasons about the file. The search plays the game. Having both is the point, because each can be checked against the other.

## Where the code is

| File | Role |
|---|---|
| `Games/UntitledFighter/Assets/Characters/schema.v2.json` | JSON Schema for a character file, plus `x-load-assertions`, the rules a schema cannot express |
| `Games/UntitledFighter/Data/src/CharacterData.cpp` | Loader, validation, variants, saving |
| `Games/UntitledFighter/Data/src/ProverAdapter.cpp` | Translation into the prover's model and back |
| `Games/UntitledFighter/Data/src/MatchBuilder.cpp` | Translation into kernel tables, and the loss ledger |
| `Games/UntitledFighter/Data/src/CancelGraphDot.cpp` | Cancel graph as Graphviz text |
| `Games/UntitledFighter/Game/src/ComboSearch.cpp` | Search by playing the kernel |
| `Games/UntitledFighter/Game/src/Catalogue.cpp` | Cooks the showcase characters |
| `ThirdParty/comboprover/` | The vendored prover library |

## The character file

| Section | Meaning |
|---|---|
| `moves` | Frame data: startup, active, recovery, hitstun, damage, reach, pushback, stance, how it is blocked |
| `cancels` | Which move may interrupt which, after how long, on hit, block or whiff |
| `resources` | Meters with a start, a floor and an optional ceiling. `meter` and `juggle` in the shipped files |
| `gap_actions` | Things done between hits, such as a short walk |
| `starters` | Moves that may open a combo. Empty means any move |
| `decay`, `scaling` | How stun and damage shrink over a combo |
| `engine` | Data beyond the prover's needs: clips, hit records, motion keys, hitstop, notes |

Distances are written as fractions of 100 px and stored as sub-units. Damage is stored in hundredths. All conversion happens once, in the loader, so nothing after it uses floating point.

### Loading and validation

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    A["Path inside the<br/>content root?"] --> B["File size within the limit?"]
    B --> C["Valid JSON, right types?"]
    C --> D["Load assertions"]
    D --> E["Build the id and<br/>cancel indices"]
    A -->|no| X["LoadReport: error,<br/>and the rule id"]
    B -->|no| X
    C -->|no| X
    D -->|broken| X
    E --> OK["CharacterData, plus warnings"]
```

A broken rule sets `LoadReport::rule`, for example `A21`. The rules most often met:

| Rule | Says |
|---|---|
| `A01` | The decay floor may not be above the smallest hitstun |
| `A03` | Every character declares the same resources in the same order. Checked only when the caller passes `expectedResources`, otherwise it is a warning |
| `A05` | The first hit record agrees with the move's startup and hitstun |
| `A15` | A hurtbox override is a well-formed box |
| `A18` | An invincibility window lies inside the move |
| `A21` | A move's animation clip has exactly startup + active + recovery frames |
| `A22` | All 14 reserved body cycles exist |

`A09` to `A13` are written in the schema file but the loader does not check them.

### Variants

A variant is a small patch over a base character. The showcase uses them to change one number and show what that does to the verdict. Twelve ship in `Games/UntitledFighter/Assets/Characters/fighter_a/variants/`, listed by `catalogue.json` in the same folder.

## The prover

`AnalyseCharacter` hands a model of the character to the comboprover library. The model is the corner: neither fighter moves apart, which is the best case for a combo. So `ProverStage` has one value.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    G["Moves become nodes,<br/>cancels become edges"] --> D["Drop dead edges: the<br/>next move is too slow<br/>for the stun left"]
    D --> Q{"Does any cycle survive?"}
    Q -->|no| T["Terminating, with<br/>the longest combo"]
    Q -->|yes| R{"Does every cycle spend<br/>something finite?"}
    R -->|yes| T
    R -->|no| I["Infinite, with the<br/>opening moves and the<br/>loop"]
    Q -->|"search limit reached"| U["Unknown"]
```

A dead cancel is an edge the file allows but the numbers do not. `ProverDeadCancel::shortfall()` says by how many frames it misses.

### One verdict per opening

How much stun a move gives can depend on how the combo starts. So the result holds one answer for each opening:

| Opening | Uses |
|---|---|
| `Neutral` | The move's normal hitstun. The top-level result is always this one |
| `Counter` | Adds the counter-hit bonus |
| `Air` | Uses the move's air hitstun when it has one |

`ProverResult::openings` holds all three, indexed by `ProverOpening`.

### Losses in the model

The model is simpler than the file. Each difference is a `ProjectionLoss` with a direction:

| Direction | Meaning |
|---|---|
| `Exact` | Carried faithfully |
| `Permissive` | The model allows more than the game. It may report a loop that cannot be played |
| `Conservative` | The model allows less. It may miss a loop, so a "Terminating" verdict needs care |

`soundnessAlarm` is set when any `Conservative` row has a nonzero count. Read it before you trust a "Terminating" verdict.

## The bridge to the kernel

`BuildMatchData` fills the fixed-size tables. Kernel slot = file index + 1, because slot 0 means "no move". It refuses a character with more than 31 moves or 256 cancels.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Mv["Move in the file"] --> Slot["Slot = index + 1"]
    Mv --> Hit["Hitbox from the body<br/>edge out to reach"]
    Mv --> Btn["Button from<br/>BuildOptions::bindings"]
    Ca["Cancel in the file"] --> Win["Frame window"]
    Win --> Edge["CancelEdge"]
    Slot --> FD["FighterData"]
    Hit --> FD
    Btn --> FD
    Edge --> FD
```

Files do not say which button starts a move. The caller supplies `MoveBinding` rows. A move with no binding cannot be started at all, not even through a cancel, because a cancel also waits for its target's button.

The hitbox is a derived rectangle: from the front of the body, `reach` far, and as tall as the body. The body is 13 px each side and 60 px tall unless the caller says otherwise. A move with no `reach` gets a zero-width box that never hits.

A cancel's frame window starts at the move's startup plus the cancel's `delay`, ends on the move's last frame, and is then cut to the move's own cancel window. A whiff cancel starts from frame 0 instead of startup.

### The loss ledger

`BuildReport::losses` has 38 rows, always all of them, in a fixed order. Each says how many times the character uses a fact and what became of it.

| Direction | Meaning |
|---|---|
| `Exact` | The kernel plays what the file says |
| `KernelPermits` | The kernel allows something the file forbids |
| `KernelOmits` | The kernel cannot do something the file asks for |

| Group | Rows |
|---|---|
| Carried exactly | `cancel.on`, `character.walk_speed`, `character.movement`, `character.input_buffer_frames`, `resource.juggle (gate)`, `resources`, `move.pushback`, `move.corner_push`, `move.counter_hit`, `move.air_hitstun`, `move.launch`, `move.on_hit`, `move.hitstop`, `move.blockstun`, `move.stance`, `move.blocked_as`, `move.guard`, `move.effect`, `move.engine.motion` |
| Kernel is looser | `cancels (link, not cancel)`, `cancel.contact_frame`, `cancel.certain`, `cancel.guard`, `move.cancel_window (absent)`, `move.hit_condition`, `move.escape_hatch`, `move.reach (provenance)`, `move.hitbox.y`, `hurtbox` |
| Kernel cannot | `cancels (dropped)`, `cancel.effect`, `scaling`, `decay`, `gap_actions`, `starters`, `move.engine.hits`, `move.engine.motion (pos_add)`, `move.reach (absent)` |

`playsAsAnalysed` is true only when no row has a count. The `hurtbox` row always counts one, so in practice it is never true. Read the rows, not the flag.

### Fields that are loaded and then dropped

These load, validate and can be edited in the [Fighter Studio](Fighter-Studio.md), but `BuildFighterData` never copies them. The kernel supports each one, and tests drive them with hand-built tables. In a real match they do nothing. **No ledger row reports them.**

| Field in `Move` | Kernel field left at zero |
|---|---|
| `invincibility` | `MoveDef::invuln`, `invulnCount` |
| `priority` | `MoveDef::priority` |
| `hurtboxOverride` | `MoveDef::hurtboxOverride`, `hasHurtboxOverride` |
| `airborneFromTick` | `MoveDef::airborneFromTick`, `hasAirborneFrom` |

The file format has no source for `chipDamage`, `pushbackBlock` or `negativeEdge`, so those are zero as well. `scaling` and `decay` are also not applied, but they do have ledger rows.

In `fighter_a.json`, three crouching moves carry a hurtbox override and one move carries an airborne tick, so this affects a shipped character.

## Searching by playing

`RunComboSearch` starts from a given state and tries to extend combos on the real kernel. It performs each move the way a player would, pressing and releasing buttons, plus short walks and waits. A combo lives as long as the defender never gets to act.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    S["Start state"] --> A["Try each move, walk or wait"]
    A --> P["Play it on the kernel"]
    P --> F{"Did the defender get to act?"}
    F -->|yes| E["The string ends here"]
    F -->|no| K{"Same state as<br/>earlier on this<br/>path?"}
    K -->|yes| I["Infinite: the moves in<br/>between are the loop"]
    K -->|no| A
    E --> D{"Anything left to try?"}
    D -->|yes| A
    D -->|no| T["Terminating"]
    A -->|"tick or node<br/>budget spent"| U["Unresolved"]
```

"Same state" ignores the tick, the random number, health and round fields. Everything else must match, so repeating the inputs must repeat the result. Running out of budget is reported as `Unresolved`, never as a verdict.

What tests assert about the two shipped characters:

| Claim | Test |
|---|---|
| The deliberate endless combo is found, and its witness replays | `ComboSearchVerdicts.TheAuthoredInfiniteIsFoundAsAReplayableWitness` |
| The safe character terminates | `ComboSearchVerdicts.TheSafeCharacterTerminatesAndTheWorstCaseIsMeasured` |
| The loop the prover prints runs in the kernel | `GroundTruthPayoff.ThePrintedLoopExecutesInTheKernel` |
| The longest combo played stays within the model's bound | `GapExtentSearch.TheExecutedWorstCaseIsInsideTheModels` |

These cover those characters in the setups those tests build. They are not a general statement about every character file.

## The catalogue

`UntitledFighterCatalogue <charactersDir> <outDir>` runs the whole argument for each showcase entry. It loads the variant, gets both verdicts, records the combo as a replay, plays the replay back to verify it, and writes a `.csrp`, a `.dot` graph and a line in `catalogue.txt`. A row that fails any step fails the cook.

## Example

```cpp
#include "cse/data/CharacterData.h"
#include "cse/data/MatchBuilder.h"
#include "cse/data/ProverAdapter.h"

using namespace cse::data;

CharacterData fighter;
LoadReport load;
if (!LoadCharacterFile("Exported", "Characters/fighter_a.json", LoadOptions{}, fighter, load))
    return fail(load.rule + ": " + load.error);

ProverResult verdict;
ProverReport proof;
if (AnalyseCharacter(fighter, ProverOptions{}, verdict, proof))
    print(DescribeVerdict(fighter, verdict));

BuildOptions options;
options.bindings = { { "stand_lp", cse::kernel::kInputLP } };
MatchBuild match;
if (!BuildMatchData(fighter, options, fighter, options, match))
    return fail(match.report[0].error + match.report[1].error);
```

`fail` and `print` stand for your own code. `MatchBuild` is large, so keep it on the heap or as a member rather than deep in a call stack.

## Limits and gotchas

- `lossesThatBite` counts every row with a nonzero count, whatever its direction. It is not a severity score.
- More than 8 motion keys on a move are dropped with a warning (`kMaxMotionKeys`).
- Vertical motion in the file is positive downwards. The bridge flips the sign.
- A binding of exactly Up makes that move the character's jump. Two such bindings are an error.
- Two moves on overlapping buttons draw a shadowing warning, unless their stances keep them apart.
- `SaveCharacterFilePatch` validates the result before writing, but it writes the file in place, not through a temporary file. It also sorts object keys, so the first save of a hand-ordered file produces a large diff.
- `SaveCharacterFilePatch` writes `reach`, `pushback` and `damage` on the move. The loader prefers the per-move integers in the document's `engine.quantized_sources` block when they exist. `fighter_a_infinite.json` has them, so a saved change to those three numbers is ignored on the next load. `fighter_a.json` does not list moves there and is unaffected.

## Changing this system

To carry a new fact from file to kernel:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    A["Field in schema.v2.json"] --> B["Parse in CharacterData.cpp"]
    B --> C["Field in MoveDef,<br/>zero means off"]
    C --> D["Copy in BuildFighterData"]
    D --> E["Row in the loss ledger"]
    E --> F["Property test and a<br/>showcase variant"]
```

| Change | Tests |
|---|---|
| Loader or a rule | `test_character_data` |
| Bridge or ledger | `test_match_bridge` |
| Prover translation | `test_prover_adapter`, `test_ground_truth`, `test_gap_extent` |
| Search | `test_combo_search` |
| Variants and catalogue | `test_variants`, `test_catalogue` |

Never drop a field silently. The ledger is what lets a reader compare a verdict with the game.

## Related pages

- [Kernel](Fighter-Kernel.md), [Fighter Studio](Fighter-Studio.md), [Fighter API](API-Fighter.md)
- Manual: [the fighting core](../manual/fighting-core.md)
- Decisions: [ADR-011](../adr/ADR-011-mechanics-are-fields.md), [ADR-013](../adr/ADR-013-verdicts-by-execution.md), [ADR-015](../adr/ADR-015-what-a-verdict-claims-about-hitstun.md)
