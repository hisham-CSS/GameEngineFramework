# Fighter: kernel

Verified: 2026-12-21 @ 5a3a55d

The kernel is the fighting game with everything else removed. It is one function, `Simulate(state, inputs, data)`, that turns the state of tick N into the state of tick N+1. It uses only integers and links no library, so a rollback can replay any tick and get the same bytes.

## The whole kernel

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    I["InputPair: 16 bits<br/>per fighter"] --> S["Simulate()"]
    D["MatchData:<br/>read-only move<br/>tables"] --> S
    G0["GameState at tick N"] --> S
    S --> G1["GameState at tick N+1"]
    G1 --> C["Checksum()"]
    G1 -->|"plain memory copy"| Snap["Rollback snapshot"]
    Snap -->|"copy back"| G0
```

State goes in and out by reference. There are no globals, no clock and no hidden caches. `KernelPurity.SimulationReadsNothingOutsideTheState` in `tests/test_kernel.cpp` holds that.

## Where the code is

| File | Role |
|---|---|
| `Games/UntitledFighter/Kernel/include/cse/kernel/GameState.h` | The state, the input bits and the match setup |
| `Games/UntitledFighter/Kernel/include/cse/kernel/Combat.h` | Move tables, boxes, cancels, guards, and the combat functions |
| `Games/UntitledFighter/Kernel/include/cse/kernel/Simulate.h` | `Simulate`, `ResetMatch`, `Checksum` |
| `Games/UntitledFighter/Kernel/include/cse/kernel/StateReflection.h` | A table naming every byte of the state, for desync reports |
| `Games/UntitledFighter/Kernel/src/Simulate.cpp` | The pipeline, movement, walls, rounds |
| `Games/UntitledFighter/Kernel/src/Combat.cpp` | Hit tests, cancels, resolving hits |

## Units

| Quantity | Value | Constant |
|---|---|---|
| Position unit | 1/256 pixel, called a sub-unit | `kSubUnitsPerPixel` |
| Tick rate | 60 per second | `kTicksPerSecond` |
| Stage half width | 480 px | `kStageHalfWidthSub` |
| Farthest two fighters can stand apart | 374 px | `kMaxSeparationSub` |
| Fighter slots | 8, on 2 teams | `kMaxFighters`, `kMaxTeams` |
| Resource slots per fighter | 4 | `kMaxResources` |

Sub-units exist because the kernel has no floating point. A speed of a quarter pixel per tick is the whole number 64.

## The state

`GameState` is 728 bytes and one `Fighter` is 76. Both numbers are pinned by `CrossPlatformLayout.TheBytesTheGoldenHashIsTakenOver`. A `static_assert` in the header refuses the struct if the compiler inserts padding, because padding bytes are undefined and would break the checksum.

```mermaid
classDiagram
    class GameState {
        tick, rng, roundTimer
        roundNumber, roundState
        roundsWon, roundsToWin
        fighterCount
        ev[16], evCount
        p[8]
    }
    class Fighter {
        posX, posY, velX, velY, pushX
        health, res[4], juggle, scaling
        moveId, moveFrame, alreadyHitBits
        hitstun, blockstun, hitstop, knockdown
        facing, airborne, crouching, guard
        reaction, bounces, comboHits, flags
        prevButtons, bufferedButtons, bufferAge
        team, active
    }
    class MatchData {
        p[8]
    }
    class FighterData {
        hurtbox, crouchHurtbox, pushbox
        walkSpeedSub, gravitySub, jumpImpulseSub
        resources[4], juggleMax
        moves[32], cancels[256]
    }
    GameState "1" *-- "8" Fighter
    MatchData "1" *-- "8" FighterData
    Fighter ..> FighterData : moveId indexes moves
```

`GameState` changes every tick and is copied for every rollback. `MatchData` is fixed for the whole match and is never copied. That is why anything constant belongs in `MatchData`.

The event ring (`ev`, `evCount`) is reserved space. No code writes it yet, so do not wait for events from it.

## One tick, stage by stage

Every stage runs for all fighters before the next stage starts. If fighter 0 ran its whole tick before fighter 1, slot order would decide who wins a trade.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    A["Tick 0 only: load<br/>starting resources"] --> B["Remember where<br/>everyone stood"]
    B --> C["ReadIntent: turn raw bits<br/>into presses and wishes"]
    C --> D["StepPhysics: stun clocks,<br/>movement, gravity, walls"]
    D --> E["StepAttack: advance the<br/>move, then cancel or start<br/>one"]
    E --> F["LatchInputs: buffer<br/>unused presses"]
    F --> G["Two fighters only: distance<br/>limit, push boxes apart"]
    G --> H["resolveFacing: turn to<br/>the nearest opponent"]
    H --> I["resolveGuard: is this<br/>fighter blocking"]
    I --> J["ResolveHits: decide, compare<br/>priority, apply, interrupt"]
    J --> K["stepRound: knockouts<br/>and the timer"]
    K --> L["Advance the random<br/>number, then ++tick"]
```

The order is a design decision, recorded in [ADR-012](../adr/ADR-012-the-tick-is-a-pipeline.md). Some consequences you will meet:

- Movement happens before attacks. A move that starts this tick sees the position after this tick's walk.
- `LatchInputs` runs before `ResolveHits`. A hit clears the current move, and running it later would make a spent press look unused.
- Facing and guard are computed after everybody has moved, so nobody blocks in the wrong direction after a cross-up.
- The distance limit is measured from where the opponent stood at the top of the tick, so neither fighter gets an advantage from slot order.

### Hitstop

Hitstop freezes both fighters for a few ticks on contact. While `hitstop` is above zero, that fighter's stun clocks, move and gravity all stand still. Only presses are still recorded, so a button tapped during the freeze is not lost if the character has an input buffer.

## What a fighter can be doing

There is no `state` enum. What a fighter is doing follows from its counters. A fighter can act when `hitstun`, `blockstun` and `knockdown` are all zero (`Actionable` in `Games/UntitledFighter/Kernel/src/Combat.cpp`).

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Free
    Free --> InMove : button pressed, stance<br/>and guards allow it
    InMove --> InMove : a cancel edge is open
    InMove --> Free : startup + active +<br/>recovery elapsed
    Free --> Blockstun : contact while guarding
    Blockstun --> Blockstun : guards the next hit
    Blockstun --> Free : clock runs out
    Free --> Hitstun : hit
    InMove --> Hitstun : hit, the move is lost
    Blockstun --> Hitstun : hit at the<br/>unguarded height
    Hitstun --> Hitstun : combo continues
    Hitstun --> Free : clock runs out
    Hitstun --> Down : the move also<br/>knocks down
    Down --> Free : both clocks run out
```

`Down` cannot be hit again. Knockdown grants full invincibility until its clock ends. Hitstun and knockdown count down side by side, so the fighter rises when the longer one ends.

## Moves

A move is a row in `FighterData::moves`. Slot 0 means "no move", which leaves 31 usable slots out of `kMaxMovesPerFighter`. `moveFrame` counts from 0:

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    S["Startup: frames 0<br/>to startup-1"] --> A["Active: hitbox exists"]
    A --> R["Recovery: no hitbox,<br/>still committed"]
    R --> E["Move ends, fighter is free"]
```

### Starting a move

`StepAttack` looks for a new move only when the fighter can act:

1. If a move is running, `FindCancel` scans the cancel edges in table order. The first edge that is open, whose target button is asked for, and whose resource guard and stance pass, wins.
2. If no move is running, the move table is scanned from slot 1. The first row whose whole button combination is asked for, and whose stance and guards pass, starts.

"Asked for" means one of three things: a new press this tick, a press still in the input buffer, or a release if the move sets `negativeEdge`. Holding a button is not enough. The buffer lasts `inputBufferFrames` ticks and is off at 0.

Because the scan takes the first match, order matters. If a move on LP sits in an earlier slot than one on LP+MP, pressing both gives the LP move.

### Cancel edges

A cancel edge lets one move interrupt another. An edge has a frame window and a contact rule:

| Contact bit | Edge is open when |
|---|---|
| `kContactHit` | This move has hit someone who did not block it |
| `kContactBlock` | This move was blocked |
| `kContactWhiff` | This move has touched nobody yet |
| None set | Contact does not matter |

Hits resolve after attacks step, so the earliest hit cancel is one tick after contact.

## Resolving hits

`ResolveHits` works in passes so that slot order never decides a result.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    P1["Decide: for each<br/>attacker, find one<br/>target"] --> Q1{"Active hitbox overlaps<br/>an opposing hurtbox?"}
    Q1 -->|no| N["No contact"]
    Q1 -->|yes| Q2{"Already hit by this<br/>move, invulnerable, or<br/>out of juggle budget?"}
    Q2 -->|yes| N
    Q2 -->|no| T["Record the target, and<br/>whether it is blocked"]
    T --> P2["Priority: if two fighters<br/>hit each other, higher<br/>priority wins, equal trades"]
    P2 --> P3{"Blocked?"}
    P3 -->|yes| B["Blockstun, chip that<br/>cannot kill, pushback"]
    P3 -->|no| H["Hitstun, scaled<br/>damage, juggle,<br/>knockdown, pushback,<br/>launch"]
    H --> P4["Interrupt: the target<br/>loses its move"]
```

Points that surprise people:

- An attacker hits one target per tick, the lowest slot it overlaps. On later active ticks it can still reach others.
- `hitstun` is set, not added. A new hit replaces the clock.
- A hit on a fighter still in startup is a counter hit and adds the move's bonus stun and damage.
- Damage is multiplied by the defender's `scaling` percentage. The move's own reduction applies to the next hit.
- Resource gains and costs apply on contact, including blocked contact.
- `comboHits`, `scaling` and `juggle` reset once the defender leaves hitstun.

### Blocking

A fighter guards by holding away from the opponent. It must be on the ground, not in a move, and not in hitstun, hitstop or knockdown. Holding Down as well guards low.

| Guard | Stops `mid` | Stops `high` | Stops `low` |
|---|---|---|---|
| `kGuardHigh` | Yes | Yes | No |
| `kGuardLow` | Yes | No | Yes |

### Boxes

| Box | Used for | Which one applies |
|---|---|---|
| Hitbox | Dealing hits | The move's, on active frames only |
| Hurtbox | Being hit | A lying box when down, else the move's override, else the crouch box, else the standing box |
| Pushbox | Keeping bodies apart | The character's, on the ground only |

Boxes are authored facing right and mirrored for a fighter facing left. Touching edges do not count as overlap. A box with zero width never touches anything.

## Rounds

A round ends when a whole team is at zero health, or when `roundTimer` reaches zero. The kernel only reports that the round is over. Starting the next one is the host's job. No mode currently does this, because the default match has no timer and no round limit.

## Checksums and the golden test

`Checksum` hashes all 728 bytes. Two peers compare it to find out whether they still agree. `tests/test_determinism_crossplat.cpp` plays a scripted match and compares the result with a value stored in the test. CI runs it with more than one compiler, so a rule that depends on the compiler shows up as a different hash. See [DETERMINISM.md](../DETERMINISM.md) for the rules and how each is enforced.

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart LR
    Script["Scripted inputs"] --> Sim["Simulate every tick"]
    Sim --> Roll["Rolling hash of<br/>each checksum"]
    Sim --> Check["Checkpoints along the way"]
    Roll --> Cmp{"Equal to the<br/>recorded values?"}
    Check --> Cmp
    Cmp -->|no| Where["The first bad checkpoint<br/>narrows down where"]
```

## Limits and gotchas

- `Simulate(state, inputs)` without a data argument uses `kNoMoves`, an empty table. Fighters walk and jump but cannot attack.
- If both teams reach zero health on the same tick, team 1 gets the round. `stepRound` in `Games/UntitledFighter/Kernel/src/Simulate.cpp` takes the first defeated team it finds, which is team 0. A timeout with equal health is a real draw.
- Push boxes and the distance limit run only when `fighterCount` is 2.
- `kAttackThrow` and `kAttackProjectile` are defined as bits, but no kernel move ever produces them.
- The kernel supports several fields that no shipped character reaches, because the data bridge does not fill them. See the table on [Data and prover](Fighter-Data-and-Prover.md).
- An unknown `stance` value allows the move. The loader is the place that rejects bad values.

## Changing this system

| Change | Also touch | Tests |
|---|---|---|
| Add a state field | `StateReflection.h`, the size asserts, the golden values | `test_kernel`, `test_determinism_crossplat`, `test_desync` |
| Add a move field | `MoveDef` and its size assert, then `MatchBuilder.cpp` | `test_p2_mechanics`, `test_match_bridge` |
| Change hit rules | `Combat.cpp` | `test_combat`, `test_p2_mechanics` |

Rules to keep:

- Changing `GameState` changes what peers exchange and what the golden test stores. Batch such changes and re-record once.
- A new move field's zero value must mean "no change". Every existing character has zero there.
- Do not turn a mechanic into a constant. Make it a field ([ADR-011](../adr/ADR-011-mechanics-are-fields.md)).
- Each state field has a small set of authorised writers, listed in `Games/UntitledFighter/Kernel/include/cse/kernel/Simulate.h`.

## Related pages

- [Fighter API](API-Fighter.md) for every type and function
- [Data and prover](Fighter-Data-and-Prover.md) for where `MatchData` comes from
- [Session and netcode](Fighter-Session-and-Netcode.md) for snapshots and rollback
- Manual: [the fighting core](../manual/fighting-core.md)
