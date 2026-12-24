# The Fighting-Game Core

Verified: 2026-09-06 @ 8414a7b

Cat Splat Engine is being built toward a deterministic, rollback-capable fighting game. That work does not live in `Engine/`. It is a **title** — `Games/UntitledFighter/` — and the engine does not depend on any of it. The link direction is a configure-time error, not a convention.

These are the libraries, and the order of this table is the dependency order. For the architecture with diagrams, read the wiki: [Fighter overview](../wiki/Fighter-Overview.md), and the [Fighter](../wiki/API-Fighter.md) and [Net](../wiki/API-Net.md) API references.

| Piece | Directory | Links | What it does |
|---|---|---|---|
| **`CseKernel`** | `Games/UntitledFighter/Kernel/` | **nothing at all** | The authoritative simulation. One function advances one tick. |
| **`CseData`** | `Games/UntitledFighter/Data/` | nlohmann_json, comboprover | Loads a character file; projects it into the combo prover; bridges it into the kernel. |
| **`CseGame`** | `Games/UntitledFighter/Game/` | `CseKernel`, `CseData` — and nothing else, by an exact whitelist | The headless game layer: the session, tick-indexed input sources, the replay format and its verifier, and the live combo judge. No GL, no window, so its claims are testable without a context. |
| **`CseNet`** | `Net/` | GekkoNet (`PRIVATE`) | The rollback session seam. General-purpose, so it sits outside the title. |
| **`UntitledFighterPresentation`** | `Games/UntitledFighter/Presentation/` | `CseGame`, glm, nlohmann_json — and nothing else, by an exact whitelist | The GL-free half of the picture: camera framing, clip lookup, cycle phases, the look file. Headless, so DETERMINISM P4 stays a test. |
| **`UntitledFighterModes`** | `Games/UntitledFighter/Modes/` | `Engine`, `CseGame`, `CseNet`, `UntitledFighterPresentation` | The one game mode the Player and the editor's Game view both run, registered three times by intent — training, replay, versus — plus the box overlay and the HUD the three share. |
| **`UntitledFighterEditor`** | `Games/UntitledFighter/Editor/` | `CseData`, ImGui | Two editor panels: the Combo Prover, which shows the verdict, and the Fighter Authoring Studio, which edits frame data with a live viewport preview ([Fighter Studio](../wiki/Fighter-Studio.md)). |
| **`UntitledFighterFrontEnd`** | `Games/UntitledFighter/FrontEnd/` | `Engine` | Names the title's menu scene for the player to boot. |
| **`UntitledFighterCatalogue`** | `Games/UntitledFighter/Catalogue/` | `CseGame`, `CseData`, `CseKernel` | A command-line tool that cooks the showcase characters. |

This page explains how to use them. It is not the design rationale — that lives in [`docs/ARCHITECTURE.md`](../ARCHITECTURE.md) (decisions D1–D9) and in the [ADRs](../adr/README.md), and this page links to them rather than restating them.

It is also not the rules. What may not appear inside a tick, what the build refuses, what an authored file must promise and — for each — what actually stops you breaking it, is [DETERMINISM.md](../DETERMINISM.md). Rules are cited below by id (`K2`, `T1`) so you can read the enforcement rather than take this page's word for it.

---

## Before you build on it

**What is built, what is in flight and what is missing is [ROADMAP.md](../ROADMAP.md), and only there.** This page used to keep its own "Not there yet" table; two lists of gaps disagree within a week, and the one nobody edits is the one people read. If a mechanism you need is absent, the roadmap says which work package adds it and what test will prove it.

What this page can usefully tell you is the shape of the evidence, because it decides how much of the manual to trust:

- Cross-toolchain bit-identity is **proven**, not argued: a golden state hash recorded under MSVC on Windows is reproduced exactly by gcc on Linux (`tests/test_determinism_crossplat.cpp`), on every CI run.
- Two of this project's own characters ship in `Games/UntitledFighter/Assets/Characters/`, staged as `Exported/Characters` beside the executables — the source moved and the staged path did not. The three transcribed MUGEN characters are *evidence* rather than content: they live in `tests/fixtures/characters/` and are deliberately unstaged, because this project holds no licence to ship them. One of them drives 400 deterministic ticks with snapshot/restore round-trips (`MatchBridgeSimulation.ARealCharacterDrivesTheKernelDeterministically` and `.SnapshotRestoreAndResimulateReproducesTheStraightRun`, `tests/test_match_bridge.cpp`).
- **A printed loop has been executed.** The prover's witness for `fighter_a_infinite`, turned into an input trace by walking `ProverResult::loop` rather than by hand, performs 26 hits in 160 ticks with the defender out of hitstun on none of them (`tests/test_ground_truth.cpp`). It returned **both** of the outcomes that experiment could return — see [What a verdict promises](#what-a-verdict-promises-and-what-it-does-not), which is the most important section on this page.

The kernel is **not** wired into `Application`'s fixed tick, deliberately and permanently — [DETERMINISM.md](../DETERMINISM.md) T1 and T2, and the note at the top of `Games/UntitledFighter/Kernel/include/cse/kernel/GameState.h` that says why. You drive the kernel from a session, or from a loop you own.

---

## The gameplay kernel

### Why it links nothing

This is [DETERMINISM.md](../DETERMINISM.md) K2, and it is a configure-time build failure rather than a convention — read the rule and its enforcement there.

The practical consequence for you: **you cannot reach the physics world, the ECS, GLM, or the standard library's floating-point machinery from inside a tick.** If you try, the build stops at configure time with a message explaining what you are about to break. That is the intended experience. The plan itself names "just ask the physics world for the hitbox" as the standing temptation, and against a separate target it is an unresolved symbol rather than a bad idea somebody has to talk you out of.

The same discipline shows up inside the source: `Games/UntitledFighter/Kernel/src/Simulate.cpp` includes `<cstring>` and nothing else, and it does not use `std::clamp` or `std::max` — because reaching for either is how a `double` overload gets selected by accident (`Games/UntitledFighter/Kernel/src/Simulate.cpp`).

### Units and rates

| Constant | Value | Meaning |
|---|---|---|
| `kSubUnitsPerPixel` (`GameState.h`) | `256` | Every position, velocity and box coordinate is `int32` sub-units. 1 pixel = 256. |
| `kTicksPerSecond` (`GameState.h`) | `60` | Every duration is ticks. |

256 was chosen so halving a velocity is exact — friction and knockback are authored as halvings, and a rounding difference is a desync.

There is **no general fixed-point type** and no fixed-point multiply: a 2D fighter adds velocity to position and compares rectangles, and an operator-overloaded `Fixed` buys an overflow surface for nothing. What you scale by, you scale through the one rounding rule — [DETERMINISM.md](../DETERMINISM.md) K8, which names the rule, the tests that pin it, and why `>>` is not division here.

### The state

```c++
// Kernel/include/cse/kernel/GameState.h -- the shape, abridged
struct Fighter {
    std::int32_t  posX, posY, velX, velY;   // sub-units; posY 0 is grounded
    std::int32_t  health;
    std::int32_t  res[kMaxResources];       // meter, juggle, ... in file order
    std::int32_t  pushX;                    // pushback still to apply
    std::uint16_t moveId;                   // index into FighterData::moves; 0 = idle
    std::uint16_t moveFrame;                // ticks since the move started; it starts on 0
    std::uint16_t hitstun, blockstun, hitstop, knockdown;
    // ... juggle, scaling, facing, airborne, crouching, guard, reaction,
    //     alreadyHitBits, team, active, and the input buffer
};

struct GameState {
    std::uint32_t tick;
    std::uint32_t rng;      // the PRNG lives INSIDE the snapshot
    // ... round bookkeeping and a reserved event ring
    Fighter       p[kMaxFighters];   // 8 slots; fighterCount says how many are live
};
```

`facing` is a flag, not a sign multiplier. A sign would invite `pos * facing`, which is the mirror-asymmetry bug the whole design is arranged to avoid.

`rng` being a member is load-bearing: rolling the state back rolls the random stream back, which is the only way a re-simulated tick can reproduce its first run.

> **Gotcha — any new field in `Fighter` is a wire-format change.** The struct has no indeterminate padding, which is what makes hashing the object representation sound; where a hole would fall there is an explicit `pad_` member. Break that and the desync checksum starts comparing two machines' uninitialised memory. `GameState.h` refuses to compile when padding appears (`std::has_unique_object_representations_v`) or when the size changes unaccounted for, and `StateReflection.h` refuses a field it does not list.

### Input

```c++
// Kernel/include/cse/kernel/GameState.h
struct Input     { std::uint16_t bits; };
struct InputPair { Input p[kMaxFighters]; };
```

Ten bits: `kInputUp`, `kInputDown`, `kInputLeft`, `kInputRight`, `kInputLP`, `kInputMP`, `kInputHP`, `kInputLK`, `kInputMK`, `kInputHK`.

Input is a **value parameter**; `Simulate` never queries `InputMap` ([DETERMINISM.md](../DETERMINISM.md) N1–N2). D6 is the reason and the [gameplay page](gameplay-scripting.md)'s `consumePressed` latch is the hazard it is avoiding: that latch is hidden, order-dependent, consuming state living outside the snapshot.

### Running a tick

```c++
#include "cse/kernel/Simulate.h"

using namespace cse::kernel;

GameState s{};
ResetMatch(s, 0xC0FFEEu);            // Simulate.h — opens the two fighters
                                     // 200 px apart with 1000 health each

InputPair in{};
in.p[0].bits = kInputRight | kInputLP;
in.p[1].bits = kInputLeft;

Simulate(s, in, match);              // Simulate.h — `match` is a MatchData
const std::uint32_t h = Checksum(s); // Simulate.h — FNV-1a over the bytes
```

There are two overloads:

| Call | When |
|---|---|
| `Simulate(state, inputs, data)` (`Simulate.h`) | The real one. `data` is the read-only `MatchData` both fighters are fought with. |
| `Simulate(state, inputs)` (`Simulate.h`) | No characters loaded. Delegates to `kNoMoves` (`Combat.h`), which has `moveCount 0` and a degenerate hurtbox, so nothing can start, no box can be live, and nothing can hit. This is **exactly** the pre-hitbox kernel, not approximately — the cross-toolchain golden hashes were recorded against it, and since the jump move is opt-in ([ADR-018](../adr/ADR-018-the-jump-move-is-opt-in.md)) the golden also pins the *fallback* jump: `kNoMoves` authors none. |

`ResetMatch` is a free function rather than a constructor because `GameState` must stay an aggregate with no user-provided constructors; that is what keeps it trivially copyable, and trivially copyable is what makes the snapshot a `memcpy`.

> **Important — `Simulate` is a pure function of `(state, inputs, data)`.** It reads no clock, no filesystem, no globals, and no RNG other than the one inside `GameState`. If you add anything to the kernel that breaks that, rollback stops working — and it stops working *silently*, on the remote peer, several minutes into a match.

### What one tick actually does

The tick is a **pipeline of fixed stages** ([ADR-012](../adr/ADR-012-the-tick-is-a-pipeline.md)), each run for every fighter in fixed slot order — never over a container whose order can vary, the hash-ordering hazard that has already bitten `SimplePhysicsBackend` and `ScriptWorld` in this repository. From `Games/UntitledFighter/Kernel/src/Simulate.cpp`:

1. **`ReadIntent`** — pure. What this input *means*: press and release edges against the latched `prevButtons`, the walk/jump/crouch wish, the buffer-eligible bits, and whether hitstop froze this fighter. Computed once, so no two stages can disagree about what was pressed.
2. **`StepPhysics`** — the freeze (a frozen fighter only counts its `hitstop` down), the stun clocks, then movement: the walk wish lands in `velX`, up sets `velY` and `airborne` when grounded **for a character that authors no jump move** (`jumpMoveSlot == 0`; an opting-in character's Up press reaches `StepAttack` still grounded and starts the authored jump on its edge — see *How a fighter moves*), gravity applies while airborne, position integrates, `posX` clamps the **body** to the stage, landing at `posY <= 0` zeroes `posY`, `velY` and `airborne`. Since M1.3(b2), a committed fighter whose move authors **motion keys** (`MoveDef::motion`) flies them instead: the active key owns both velocity components, an upward key leaves the ground, and gravity is skipped while a key owns the arc — the lunge, the hop kick and the divekick are authored fields, exactly as ADR-011 demands.
3. **`StepAttack`** (declared in `Combat.h`, implemented in `Games/UntitledFighter/Kernel/src/Combat.cpp`) ends a move that has run out and starts one the fighter is asking for. It runs *after* movement so a move started this tick sees the position the fighter reached.
4. **Resolve** — everything that needs more than one fighter, plus the input latch. `LatchInputs` (the one writer of `prevButtons` and the buffer, and it records **during hitstop** — see the buffer note below) · the invisible wall and the push boxes, read off top-of-tick positions · **facing** derived from relative position, after everyone moved so it cannot depend on step order · guard · **`ResolveHits`** · the round rule · the RNG advances every tick whether or not anything consumed it, so its position is a function of the tick count alone · `++state.tick`.

Each field of `Fighter` has **one writing stage** — the audit table is in `Simulate.h`, with the two named exceptions (imposed facts like `hitstun`, written by physics as a clock and by `ResolveHits` as a consequence; and ADR-012's own two-writer rule for `crouching`).

Movement numbers follow one doctrine: **an authored number displaces a placeholder fallback.** `Simulate.cpp`'s tuning block declares the fallbacks — gravity 0.25 px/tick², jump impulse 5 px/tick, walk 2 px/tick — and the exported `kStageHalfWidthSub` of 480 px. Walk speed authors through `walk_speed`; gravity and jump impulse through `engine.movement { jump_impulse_sub, gravity_sub }` — kernel semantics at the boundary, +Y up, both positive, **an explicit 0 refused by name** because 0 is the kernel's unauthored sentinel (M1.3(b1), ADR-014). Base fighter_a authors none of it (the `floaty_jump` variant does); its MUGEN-provenance numbers stay recorded in `engine.constants`, Y-down, cited and deliberately unread.

### How a fighter moves

The genre's movement rules, each landed 2026-08-20/30 with the test that owns it.

- **Selection reads the input; posture follows the move** ([ADR-012](../adr/ADR-012-the-tick-is-a-pipeline.md) rule 3, ROADMAP M1.3e). Which stance variant a press asks for is decided by what is **held now** — Down for a crouching normal, the takeoff Up provides for an aerial — never by the posture commitment froze, so an ordinary gatling like `stand_mp → crouch_hp` works mid-move. Starting a crouching move makes the fighter crouching and a standing move stands them up (the frame data was authored against that body); a move that states no posture imposes none. `P2Stance.*`, and end-to-end on the shipped file `MatchBridgeMechanics.ADirectionEstablishesTheStanceOnTheTickItIsPressed` and `.EveryAuthoredNormalIsReachableThroughItsButtonAndStance`.

- **Commitment.** A fighter whose move was already running at the top of the tick does not walk, does not jump and does not change posture — the frames were given up on the press. The one-tick edge matters: `Up`+button on a single tick still takes off and attacks, because `StepPhysics` runs before `StepAttack`, so no aerial needs a scripted jump. Per-move exceptions (a lunge, a hop kick) are authored motion keys — `MoveDef::motion`, the stage-2 rule above — never a kernel rule. `P2Commitment.*` in `tests/test_p2_mechanics.cpp`.
- **The jump is ballistic.** Horizontal velocity is decided at takeoff from the direction held on the jump tick, and nothing in the air recomputes it — not an air normal (it rides the arc), not a held direction (no air steering). Being hit zeroes it **unless the hit authors a launch**: `engine.reaction.launch` gives the defender its own arc and `Fighter::reaction` keeps it through stun, while an un-launched air hit still drops straight — recorded golden behaviour, not a pending placeholder. The fallback arc is ~38 ticks against `air_mp`'s 22, which is why an air self-cancel yields repetitions per jump rather than an infinite. `P2Ballistic.*`.
- **The jump move is opt-in** ([ADR-018](../adr/ADR-018-the-jump-move-is-opt-in.md)). A character may author its jump as a move: the move bound to **exactly Up** becomes `FighterData::jumpMoveSlot` (two are refused by name — the button scan would race them) and gates off the built-in jump. It starts on the **press edge** like every move since M1.1d — held Up does not re-jump on landing, a grounded stance makes the mid-air re-press refuse itself through `StanceAllows` (the double jump is authored data, not a kernel concept), prejump is the move's own startup frames on the ground, and a launching key with no authored X takes the direction held on the takeoff tick, ballistic from there. A jump cancel is an ordinary on-hit edge into the jump move. Characters authoring none keep the fallback — the same doctrine as walk speed. `P3Movement.AJumpIsAMoveAndAJumpCancelIsAnEdge`.
- **The invisible wall.** Two fighters are never further apart than `kMaxSeparationSub` (374 px), anchored to where the opponent stood at the top of the tick — so retreat resumes for exactly as long as the chaser advances, and stops when they stop. Simulation, not camera: it decides whether a move reaches. It is currently a kernel constant, named as a debt in ROADMAP M1.1g. `P2Stage.*`.
- **Push boxes.** Fighters cannot occupy the same ground: the overlap splits equally, rounds up (an odd overlap must resolve), and is an exact mirror. Airborne fighters pass over — that is what a cross-up is. The wall clamps the **body**, not the origin, so nobody stands half inside a corner; `wallLimitFor` is shared by the walk clamp and the separation pass so neither can undo the other. `P3Pushbox.*`.
- **Knockdown.** A downed fighter cannot act, cannot be hit (`InvulnerableTo` answers before the move lookup, because a downed fighter has no move), and **is lying down** — the kernel's own `Hurtbox` returns the standing box tipped over, floor edge at zero, so the state reads in silhouette and not just in the overlay's colour. OTG will arrive as an authored per-move field, not a loosening. `P2Knockdown.*`.
- **Crouching.** The body is the authored `crouch_height_px` (34 px against `fighter_a`'s 60) at the standing width; a move's own `hurtboxOverride` outranks the posture, because the move is the more specific statement; a character authoring nothing keeps one body. One ordering fact worth knowing: a crouching move cannot start on the exact tick of landing, because `crouching` is computed before the landing clamp. `P2Crouch.*`, `P2Movement.ACrouchingMoveCannotStartOnTheTickOfLanding`.

The training keys: punches on **U/I/O**, kicks on **J/K/L** (the arcade rows read off a keyboard), **V** toggles corner/midscreen, **R** resets, **B** cycles the overlay (boxes over mesh, boxes over translucent mesh, mesh only — M3.4e), and the floor's checkerboard is a ruler — 20 px squares, a heavier line every reach unit (100 px), so an authored `reach: 0.42` is four squares and a bit, counted off the floor.

### Boxes

Boxes are integer rectangles in sub-units, authored **relative to the fighter's origin and as if the fighter faced +X**, and **half-open on both axes**: `x ∈ [x0, x1)`, `y ∈ [y0, y1)`.

Half-open removes the off-by-one that inclusive bounds smuggle into every width calculation, and it makes two boxes that merely touch *not* overlap — so a hit at exactly maximum range is a clean miss rather than a value that depends on which end you measured.

| Function | Header | What it does |
|---|---|---|
| `BoxIsValid` | `Combat.h` | Well-formed, non-empty, within bounds. For the **data loader** — the simulation is total and never needs to ask. |
| `MirrorBox` | `Combat.h` | Reflect across x = 0: `{x0,y0,x1,y1}` → `{-x1, y0, -x0, y1}`. Negate **and swap**. |
| `PlaceBox` | `Combat.h` | Mirror by facing, then translate by the origin. Inputs clamped symmetrically about zero. |
| `BoxesOverlap` | `Combat.h` | Half-open overlap; shared edges do not overlap. |
| `ActiveHitbox` | `Combat.h` | The fighter's live hitbox in stage coordinates, or `false`. |
| `Hurtbox` | `Combat.h` | The fighter's body in stage coordinates. Always exists. |

> **Important — mirroring is negate-and-swap, never a multiply.** Negating each edge *without* the swap is also exact and also wrong: it produces `x0 > x1`, an inside-out rectangle that every overlap test reports as empty, so a mirrored character would simply never hit anything. And any construction that *scales* (reflecting about a pivot, multiplying by a signed facing, halving a width to find a centre) goes through a division, where `>>` and `/` round differently — costing a left-facing character one sub-unit of reach that its right-facing twin keeps. One sub-unit is 1/256th of a pixel, and it decides whether a combo connects. `MatchBridgeReach.ReachIsExactlyMirroredForALeftFacingFighter` pins this to the sub-unit on a real character.

### Hit resolution

`ResolveHits` (`Games/UntitledFighter/Kernel/src/Combat.cpp`) is **three loops**, and the shape matters:

1. Decide every overlap from the same pre-hit state.
2. Apply damage and hitstun.
3. Interrupt the defenders.

If p0's hit were applied before p1's overlap were tested, a trade would stop being a trade — p1 would already be in hitstun, and whether it landed its own blow would depend on which slot was checked first. That is worse than a rounding bug, because it is *stable*: it never looks like nondeterminism locally, it just makes player 1 lose trades.

The default is the **symmetric** one: both fighters land. `MoveDef::priority` breaks it when two moves meet on one tick and one is higher, but `MatchBuilder` does not carry a file's `priority`, so every trade in a real match is symmetric.

**A hit's consequences beyond stun are opt-in `engine.reaction` fields** — per move, off by default, a hit authoring none behaves exactly as before (ADR-011's rule, cited as history):

- **`counter_hit { hitstun_bonus, damage_bonus }`** — charged by `ResolveHits` only when the defender is caught **mid-startup** of the move it committed to. Startup only, deliberately: active is a trade (a counter there would hand both sides a bonus for the same instant) and recovery is a punish, already its own reward. The stun bonus lands on the base and decay applies to the sum; the damage bonus is added before scaling so it prorates with its hit. Negative values refused. `P3Reactions.CounterHitAddsTheAuthoredStun`.
- **`launch { vel_x_sub, vel_y_sub }`** — +Y up, X a magnitude the kernel points *away from the attacker*; a non-positive Y refused (a launch that does not rise is a knockdown, already authorable). A clean hit takes the defender off the ground, `Fighter::reaction` marks the launched body so its arc survives stun, and `StepPhysics` owns the arc from there like a jump's.
- **`air_hitstun_ticks`** — the base stun against an **airborne** defender, falling back to the ground number where unauthored. What makes a juggle last; the launcher is what makes it reachable. `P3Reactions.ALauncherPutsTheDefenderInTheAirAndAirHitstunTakesOver`.
- **`on_hit: "wall_bounce"`** — arms the defender so the wall that stops the stunned body gives it back: velocity reversed whole, the spend recorded in `Fighter::bounces` (cleared on landing), the reaction dropped to plain launched so a second wall does nothing without a fresh arming hit. The loop bound is the **juggle budget's**, never a bounce constant a file cannot set. `wall_splat` is enumerated in the schema and refused at load until it is simulated — a key that loads and does nothing is the coin-flip trap. `P3Reactions.AWallBounceReturnsTheDefenderIntoRange`.

**Every cancel is one mechanism.** `CancelEdge` — from, to, window, delay, a contact mask (`on: hit | block | whiff | always`; 0 is ungated, and whiff edges anchor their delay at frame 0, there being no contact to count from) and resource guards/effects. Chain, link, special, kara, whiff, jump and empty cancels are the same edge with different data; a new cancel *kind* is new data, never new code. `P3Cancels.*`.

Three behaviours to design against:

- **The multi-hit guard.** `Fighter::alreadyHitBits` records which slots this active window has already connected on. Without it a 3-frame jab deals its damage three times and every string in the game is an infinite for a reason that has nothing to do with the character. It is cleared when a move starts and when it ends (`StepAttack`, in `Games/UntitledFighter/Kernel/src/Combat.cpp`) — the bug on the other side of that line is a jab that connects once per match. `tests/test_combat.cpp` holds the pair.
- **Hitstun is set, not added.** A fresh hit refreshes stun rather than stacking it. Stacking is how a two-hit string becomes inescapable.
- **Being hit interrupts the defender's move** (`moveId = 0`). Hitstun gates *starting* a move and nothing else, so without this a fighter would go on swinging while being hit.

**Moves start on the PRESS, and a press is an edge.** `StepAttack` (`Games/UntitledFighter/Kernel/src/Combat.cpp`) scans move slots in ascending order and takes the first whose `button` mask is entirely down *and* newly down this tick — `bits & ~prevButtons`. `Fighter::prevButtons` is where last tick's buttons live, and it is in `GameState` rather than in the input producer because a rollback hands `Simulate` only the current tick's bits, so an edge computed anywhere else replays a press as a hold ([DETERMINISM.md](../DETERMINISM.md) D6). Holding a button therefore starts a move **once**.

Two routes reach a move besides that press, both opt-in per character or per move:

- **A buffered press.** `FighterData::inputBufferFrames` — zero, and so off, unless a file asks for it — remembers a press made while the fighter could not act, and **consumes** it the tick they can. It feeds the button scan *and* the cancel scan: a buffered press takes a cancel the tick its window opens, which is what makes a two-frame link something a human can hit. Consumed rather than aged, or one press would walk a fighter down a chain. Only bits some move can use are recorded, so a direction tap cannot clobber a buffered reversal — with one deliberate admission: a character that binds Up (a jump move, ADR-018) admits Up to that union, so an Up tap in hitstun buffers the *jump* and may replace a buffered attack. Replace-on-write with a real input is a choice the player made, not the clobber bug the mask fixed. **Hitstop does not eat it**: recording runs during the freeze, aging is suspended (frozen ticks are not time), and the `prevButtons` latch is withheld so a release inside the freeze still fires a negative edge on thaw — the three `P3Input` freeze tests in `tests/test_p2_mechanics.cpp` pin all of this.
- **A release.** `MoveDef::negativeEdge`, off by default, lets a move fire on `~bits & prevButtons` — the SF-lineage hold-motion-release special. Nothing distinguishes a "normal" from a "special" in the schema, so the rule *no normal fires on release* holds by construction: a normal that opts in is an authoring error, not a kernel one.

> **Gotcha — a move whose mask is a superset of an earlier slot's can never start.** Slot order still decides, so `{LP, MP}` in a later slot is unreachable if `{LP}` sits in an earlier one that the same stance allows; see the binding warning below. A test that wants a single hit now simply presses, but a test that wants the *same* move twice must release between the two presses — two presses on consecutive ticks is one hold.

### Snapshot, restore, checksum

There is no serializer. `GameState` is trivially copyable, so a snapshot is an assignment or a `memcpy`, and a restore is the same thing backwards:

```c++
const GameState snapshot = live;   // save
// ... predict forward ...
live = snapshot;                   // restore
for (std::size_t t = from; t < to; ++t)
    Simulate(live, inputs[t], match);   // re-simulate
```

`Checksum` (`Simulate.h`) is FNV-1a over the raw bytes — ADR-002 CHOICE C's desync checksum, which an online session compares on every confirmed frame (`ISession.h`). Hashing the object representation is only sound because the struct has no padding holes and no pointers; `tests/test_kernel.cpp` asserts `sizeof`, `alignof` and trivial-copyability **before** any hash, so a padding change reports itself as a padding change rather than as an arithmetic divergence.

Properties the suite pins down, so you know what you may rely on:

| Property | Test |
|---|---|
| Same inputs → byte-identical state | `tests/test_kernel.cpp` |
| Re-simulating from a snapshot reproduces the straight run | `tests/test_kernel.cpp` |
| Every rewind depth 1–8 is exact | `tests/test_kernel.cpp`; with real character data, `MatchBridgeSimulation.EveryRewindDepthUpToTheBudgetIsExact` |
| The checksum catches a single flipped bit | `tests/test_kernel.cpp` |
| Walking left and right are exact mirrors through `Simulate` | `tests/test_determinism_crossplat.cpp` |
| A recorded hash reproduces across MSVC and GCC | `tests/test_determinism_crossplat.cpp` |

---

## Character data

### Where the files live

`Games/UntitledFighter/Assets/Characters/` — inside the title's asset root, so it is staged
next to every executable — holds:

| File | What it is |
|---|---|
| `fighter_a.json` | **This project's own character**, authored with the engine's own numbers in front of the author. 22 moves, 94 cancels, TERMINATING in the corner, and the first character here to carry a ranking certificate |
| `fighter_a_infinite.json` | A second character of the same family carrying **one deliberate bug**: `cancels[0]` is `stand_lp` cancelling into itself after 2 ticks. INFINITE, and the printed loop executes. (It is not `fighter_a` plus an edge — the move lists differ — so read it as its own character) |
| `schema.v2.json` | The current schema, including its `x-load-assertions` block |

`cmake/stage_runtime_assets.cmake` copies every subdirectory of `Editor/src/Exported` next to each executable, so a path like `Characters/fighter_a.json` resolves against `Exported` with no configuration.

> **Gotcha — the three MUGEN characters are not here and are not staged.** `kung_fu_girl.json`, `kung_fu_man.json`, `aof2_strength_training.json` and `schema.v1.json` live in `tests/fixtures/characters/`: they are Phase-0 *evidence*, they are somebody else's characters, and staging them would put them in front of a designer as though they were content. Tests reach them by fixture path. Anything else — the Combo Prover panel included — will not find them, and that is the intent.

### Variants — a character diff is a patch

`Characters/fighter_a/variants/` holds the showcase exhibits: each is an RFC 7386
merge patch with a **required one-line `description`**, and `LoadCharacterVariant`
treats base + patch as an ordinary character — the *diff* is the exhibit.

- `patch.moves` is an **object keyed by move id** — merge patch treats arrays as
  atomic, so a standard array patch would restate every move and stop being a
  diff. An id the base does not author is refused (a patch that patches nothing
  is the worst kind of green), and so is a **move-level key the loader does not
  read** — the move level is a closed 17-key set, unlike the annotation-tolerant
  `engine.*` namespace, and a typo'd key merging silently is how an exhibit once
  measured the base character while its caption claimed a diff.
- `patch.moves_append` adds **whole new moves** (the jump-cancel exhibit's
  route to the opt-in jump move), same key validation, an existing id refused —
  that is an edit wearing an append's clothes.
- `patch.cancels` supports exactly `{ "append": [edge, ...] }` — edges have no
  natural merge key.

The catalogue's rows, order, captions and per-row bindings live in
`variants/catalogue.json`; `UntitledFighterCatalogue` cooks them, and **every
cooked replay is verified bit-identical by `ReplayVerifier` before it is
written**.

### Adding a mechanic — the five parts

A mechanic lands only as its five parts together (ADR-011 decision 5, as
history): a **schema field** (appended, never inserted), a **kernel slot**
(`MoveDef`/`FighterData` — hashed wire, so growth batches into planned
expansions with bytes reserved for undecided neighbours), a **loss-ledger row**
in `MatchBuilder` (zero-count rows included — the zero records that somebody
looked), a **kernel property test**, and — when the mechanic can create or kill
an infinite — a **showcase variant** that demonstrates it. Everything defaults
off: an unpatched character must hash as before.

### What is in a character

`Games/UntitledFighter/Data/include/cse/data/CharacterData.h` is the whole in-memory model. It is a plain vector-of-struct: no hash containers anywhere, because this repository has twice had iteration order over a hash container leak into a simulation.

| Type | Carries |
|---|---|
| `CharacterData` | id, name, `stage`, walk speed, scaling table, decay, resources, gap actions, moves, cancels, starters, plus prebuilt `cancelsFrom` and `moveIndexById` |
| `Move` | The prover-read subset (`startup`, `active`, `recovery`, `hitstun`, damage, `reachSub`, `pushbackSub`, stance, `effect`, `guard`) plus engine-only extras |
| `Cancel` | `from`, `to`, `delay`, `on`, effects, guards, and `certain` |
| `GapAction` | Frames, max uses, effects, guards, and the `__space` displacement only gap actions may author |
| `Decay` | `kind` (None / Linear / Table), `step`, `floor`, permille table |
| `ResourceDef` | Name, initial, floor, optional ceiling |
| `HitRecord` | One HitDef of a move that registers several |
| `MotionKey` | One keyframe of the attacker's own displacement |

**Every field is an integer.** The authored files carry damage, reach, pushback, walk speed and the scaling table as JSON floats; the loader converts once, at load. Distances are sub-units (1 px = 256), durations are ticks, damage is **hundredths** of a point, meter is in units of 10 MUGEN power, and scaling/decay tables are permille (`CharacterData.h`). Where a file ships a pre-quantized integer beside the float — `engine.quantized_sources` — the **integer wins**, because it is the number the author actually derived.

Two things are deliberately **not** loaded (`CharacterData.h`): the structured predicate form of `hit_condition` / `engine.condition` (every file in the tree authors prose instead, and evaluating one needs an opponent namespace that the trigger expression language would have owned -- and that language is deliberately not being built; see [ARCHITECTURE.md](../ARCHITECTURE.md) section 2), and the remaining unread `engine.*` sub-objects — the header note in `CharacterData.h` is their one list, and it has been shrinking: `engine.movement` loads since M1.3(b1) and `engine.reaction`'s counter/launch/air/on_hit fields since (c)/(d). `engine.constants` is read for `crouch_height_px` alone, which is why you have to supply a body to the bridge yourself.

### Loading one

```c++
#include "cse/data/CharacterData.h"

using namespace cse::data;

LoadOptions options;                                    // CharacterData.h
options.expectedResources = { "meter", "juggle" };      // the BUILD's order
// options.maxFileBytes defaults to 64 MiB

CharacterData character;
LoadReport    report;                                   // CharacterData.h

if (!LoadCharacterFile("Exported/Characters", "fighter_a.json",  // as staged, next to the exe
                       options, character, report)) {   // CharacterData.h
    // report.error is non-empty; report.rule names the load assertion ("A01",
    // "A21") when one is what refused it, and is empty for an ordinary check.
    log(report.error);
    return;
}
for (const std::string& w : report.warnings) log(w);    // non-fatal
```

`LoadCharacterJson` (`CharacterData.h`) takes JSON already in memory. It exists so a test can construct a character that violates a load assertion without writing a hostile file to disk — an assertion nobody has watched fail is not an assertion.

**A rejected file is a normal outcome.** There is no `throw`, no `abort` and no `exit` anywhere in the loader: authored content is untrusted, and a hostile or merely broken character must not be able to take a match-start path down.

Three untrusted-content rules apply to every load:

- `relPath` goes through `MyCoreEngine::PathIsContained` **before** the file is opened (`readAuthoredFile` in `Games/UntitledFighter/Data/src/CharacterData.cpp`). Absolute paths, drive/UNC roots and any `..` component are refused lexically, before any filesystem access.
- The file is refused above `LoadOptions::maxFileBytes` before it is read (`readAuthoredFile` again, after the containment check). A 4 GB "character" costs nothing to author.
- The JSON is parsed with exceptions off, and every field is type-checked before it is read.

### The load assertions, and what each one prevents

These are ADR-001's assertions, and they run at load because load time is where they were always meant to run. Each one refuses the file and sets `LoadReport::rule`.

| Rule | Site | Refuses | Because |
|---|---|---|---|
| **A01** | `CharacterData.cpp` | `decay.floor` greater than the smallest **nonzero** hitstun in the file | Both implementations compute `max(floor, base − step·n)`, so a floor *above* a move's authored hitstun **raises** it and invents frame advantage. This is not hypothetical: the project's own draft house rule (linear, step 2, floor 10) exceeded Kung Fu Girl's `stand_lp` hitstun of 9 and **fabricated an infinite combo**. Minimised over moves that actually deal hitstun, because a dash or a taunt would otherwise drag the minimum to zero and fail every file with a nonzero floor. |
| **A02** | `CharacterData.cpp` | `decay.kind: "multiplicative"` | Both reference implementations compute it as a chain of float multiplies then a truncating cast, and an integer kernel reproduces neither. For a decision that turns on `hitstun >= startup − advantage`, a one-frame disagreement is the whole difference between TERMINATING and INFINITE. Banning the kind removes a divergence class instead of bounding it. Use `linear`, or `table` with integer permille multipliers. |
| **A03** | `CharacterData.cpp` | A resource order that disagrees with `LoadOptions::expectedResources` | The prover keys its resource vector **positionally**, so a character whose index 0 is `juggle` compares juggle against meter and says nothing about it. This is a cross-file rule no single file can check, so the caller supplies the build's order. Leaving `expectedResources` empty **skips** the check and records a warning — it never passes silently. |
| **A04** | `CharacterData.cpp` | `__space` in a move's or a cancel's effect/guard map | `__space` is the prover's spatial resource. On a gap action it is the only way to express displacement and every character in the tree authors it, so gap actions are exempt. |
| **A05** | `CharacterData.cpp` | `hits[0]` disagreeing with the move's own `startup` / `hitstun` scalars | A cancel delay is measured from first contact, and `startup` is what that arithmetic subtracts. The scalars must **be** the first hit, not an average of the hits. |
| **A06** | `CharacterData.cpp` | A multi-hit move whose last *unconditional* hit changes the hitstun, with no `engine.hits_projection_caveat` naming the direction of the error | Only unconditional records count as sequels. Kung Fu Girl's chop registers its second HitDef only when the first **whiffed**, so the two can never both land — a draft of this check without the exclusion fired on it. |
| **A07** | `CharacterData.cpp` | `engine.hits[]` ticks that do not strictly increase | Out-of-order hits make "the first hit" ambiguous. |
| **A08** | `CharacterData.cpp` | `engine.motion[]` ticks that do not strictly increase, or a non-integer velocity | Two keyframes on one tick means the result depends on which the loader applied last; a float velocity is a float in the simulation. |
| **A21** | `checkAnim3d` in `CharacterData.cpp` | With `engine.anim3d.model` authored: a move whose clip (its id, or `engine.anim3d.clip`) is missing from the model's `<stem>.clips.json`, or has any length but `startup + active + recovery` (each clamped at zero) | Blender frame *k* is move frame *k* ([ADR-019](../adr/ADR-019-placeholders-through-blender.md) D2), so a clip one frame short shows the wrong pose on the last active frame and nothing downstream can tell. The message names the move, the clip, expected and actual, and shows the sum. `scripts/check_clips.py` spells the same sum from the glTF itself. |
| **A22** | `checkAnim3d` in `CharacterData.cpp` | A presentation model whose sidecar lacks any of the fourteen reserved cycles (`idle` … `win`, `kReservedCycleNames`) | A missing cycle is a pose the selector will ask for and the artist never keyed; refusing at load names it instead of showing a rest pose mid-match. `test_pose_select` pins the list against `PoseKindName`. |

A14–A20 are the schema-v3 assertions (airborne tick, boxes, priority, invincibility). A09–A13 are written in the schema, but the loader does not check them. The register is `x-load-assertions` in `Games/UntitledFighter/Assets/Characters/schema.v2.json`, which is the one place every rule id is listed. A21 and A22 are off by default: a character with no `engine.anim3d.model` checks neither, and the model itself is never opened by the loader — only its sidecar, read with nlohmann. The model path is authored relative to the character file, the way a glTF's own URIs are, resolved from `LoadOptions::fileDir` and contained against `LoadOptions::contentRoot` like every authored path, then stored root-relative for the presentation (`CharacterData.PresentationModelIsOptionalAndSandboxed`, `CharacterData.TheModelPathResolvesFromTheCharacterFilesDirectory`). Both assertions run on a variant's MERGED document too, so a variant that adds a move needs a clip of that move's duration or drops the model: `fighter_a/variants/jump_cancel.json` drops it and fights in 2D. An unknown key under `engine.anim3d` at either level is an ordinary load error naming the key (`CharacterData.AnAnim3dKeyOutsideTheContractIsALoadErrorNamingTheKey`).

The corresponding tests are the `LoadAssertions.*` suite in `tests/test_character_data.cpp`: `A01RejectsTheDraftHouseRuleThatFabricatedAnInfinite`, `A02RejectsMultiplicativeDecayByName`, and `A03FiresWhenAFileDisagreesWithTheBuild` with `A03IsSkippedLOUDLYWhenTheCallerNamesNoOrder` for A03's two halves.

### Talking about moves

```c++
const MoveIndex i = character.FindMove("stand_lp");   // CharacterData.h
if (i == kInvalidMove) { /* CharacterData.h — 0xFFFF, NOT 0 */ }
```

`FindMove` is a binary search over a sorted vector. The sentinel is `0xFFFF` rather than `0` because 0 is a perfectly good move index here — a sentinel that collides with a real value is how "not found" becomes "the first move in the file".

If you assemble a `CharacterData` by hand rather than loading one, call `RebuildIndices()` (`CharacterData.h`) afterwards. It rebuilds `moveIndexById` and `cancelsFrom`; without it `FindMove` finds nothing.

---

## MatchBuilder: two characters into one `MatchData`

`Games/UntitledFighter/Data/include/cse/data/MatchBuilder.h` is the bridge. On one side is a loaded `CharacterData` with `std::string` and `std::vector` in it; on the other are the bytes a tick reads.

The dependency runs **one way only**. `CseData` includes `cse/kernel/Combat.h` for the struct definitions and calls no function declared in it — not even `BoxIsValid`, which would be the natural thing to reuse, because calling it would put `CseKernel` into `CseData`'s link line and `Games/UntitledFighter/Data/CMakeLists.txt` asserts that never happens. The one bound check the bridge needs is written out again against the kernel's own constant.

### Building

```c++
#include "cse/data/MatchBuilder.h"
#include "cse/kernel/Simulate.h"

using namespace cse::data;

BuildOptions options;                                   // MatchBuilder.h
options.body.halfWidthSub = 13 * cse::kernel::kSubUnitsPerPixel;
options.body.heightSub    = 60 * cse::kernel::kSubUnitsPerPixel;
options.bindings = {                                    // MatchBuilder.h
    { "stand_lp", cse::kernel::kInputLP },
    { "stand_mk", cse::kernel::kInputMK },
};

MatchBuild build;                                       // MatchBuilder.h
if (!BuildMatchData(p0Character, options,
                    p1Character, options, build)) {     // MatchBuilder.h
    log(build.report[0].error);                         // both sides are reported
    log(build.report[1].error);
    return;
}

cse::kernel::Simulate(state, inputs, build.data);
```

`BuildFighterData` (`MatchBuilder.h`) builds one side, if that is all you need.

### Two things you must supply, because the schema has neither

**The body.** `CharacterData` carries no hurtbox at all — the files put it in `engine.constants`, of which the loader reads only the crouch height. So `BodySpec` (`MatchBuilder.h`) is the caller's. Leave it at zero and you get `kDefaultBodyHalfWidthSub` / `kDefaultBodyHeightSub` (13 px and 60 px, `MatchBuilder.h`) **plus a warning naming them** — so a mystery number never looks like the character's own. The box is symmetric about the origin and stands on the floor: `x ∈ [-halfWidth, +halfWidth)`, `y ∈ [0, height)`.

**The button bindings.** The schema has no input notation — not a command list, not a motion, not a button name. Move ids like `stand_lp` carry it only in the English of their spelling, and reading a button out of a string suffix is exactly the heuristic import D7 rejects. So bindings come from the caller, where they are visible. A move nobody binds gets `button = 0`, which the kernel reads as "not startable from a button".

Three binding diagnostics, all warnings rather than errors:

| Situation | What you get | Why it is not fatal |
|---|---|---|
| A binding names a move this character lacks | Warning naming the id (`MatchBridgeOptions.ABindingForAMoveThisCharacterLacksIsAWarningNotAFailure`) | One binding table shared by two characters with different movesets is a reasonable thing to write |
| The same move bound twice | Warning; **first wins** (`MatchBridgeOptions.ADuplicateBindingKeepsTheFirstAndSaysSo`) | "The last one in the list" is a rule nobody reading the call site can see |
| A binding that can never start | Warning saying `can never start` (`MatchBridgeOptions.ABindingThatCanNeverStartIsReportedAndReallyNeverStarts`) | See below |

> **Gotcha — a binding that can never start.** `StepAttack` takes the first move in slot order whose buttons are all asked for and whose stance allows it. Two moves on the same button are fine when their stances cannot both hold: `stand_lp`, `crouch_lp` and `air_lp` all sit on LP, and what is held selects between them, so bind the button and not a Down+LP chord. When stances cannot tell two moves apart, the earlier slot always wins and the builder warns; `MatchBridgeOptions.ABindingThatCanNeverStartIsReportedAndReallyNeverStarts` checks the warning *against the kernel* rather than merely believing it.

### Capacity: a refusal, not a truncation

`FighterData` has 32 move slots (`kMaxMovesPerFighter`, `Combat.h`), slot 0 reserved for idle, so 31 are usable — `kMaxBuildableMoves` (`MatchBuilder.h`) is derived from the kernel's constant rather than written as 31.

A character with more moves is **refused**. `BuildFighterData` returns `false`, the message names the character, the count and the cap, and nothing is left behind — no half-built `FighterData`, no half-built `MatchData` (`MatchBridgeCapacity.OneMoveOverTheCapIsRefusedRatherThanTruncated` and `MatchBridgeCapacity.AFailedSideLeavesNoHalfBuiltMatch`).

Truncating would be worse than it sounds. A truncated build is not a smaller character, it is a *different* one: the moves that fell off the end are the ones a designer added last, every cancel into them becomes a cancel into nothing, and — fatally — the verdict the prover computed was computed over the whole file. A truncating bridge would let the editor certify a character that terminates and then ship a game playing a character nobody analysed.

### `MoveIndexMap`: naming moves after the build

`MoveIndexMap` (`MatchBuilder.h`) is the mapping between a character's move ids and the kernel's slots. **It is one addition**: character move `i` becomes kernel slot `i + 1`. File order is preserved rather than sorted or compacted, which is what lets a live match and a prover verdict name the same move.

```c++
const std::uint16_t slot = build.moves[0].Find("stand_lp");   // 0 if absent
const std::string_view id = build.moves[0].IdOf(slot);        // "" for idle
MoveIndexMap::CharacterMoveOf(slot);                          // back to MoveIndex
MoveIndexMap::KernelMoveIdOf(moveIndex);                      // and forward again
```

Note the sentinel asymmetry with `CharacterData::FindMove`: here `0` **is** safe, because slot 0 is reserved and can never name a move, so "0", "idle" and "no such move" are the same statement — a caller who forgets to check gets a fighter that stays idle rather than one that performs the first move in the file.

### Reading `BuildReport` — the part that matters most

```c++
// MatchBuilder.h
struct BuildReport {
    std::string              error;            // empty iff the build succeeded
    std::vector<std::string> warnings;
    std::vector<BuildLoss>   losses;
    std::int32_t             lossesThatBite  = 0;
    bool                     playsAsAnalysed = false;
};
```

A `BuildLoss` (`MatchBuilder.h`) is one named thing the projection could not carry, with a **count** scoped to this character and a **direction** (`MatchBuilder.h`):

| Direction | Meaning |
|---|---|
| `Exact` | The kernel reproduces what the file says. |
| `KernelPermits` | The kernel lets the character do something the file does not — a move with no stance restriction, an attack that costs meter the fighter never earned. **More** is possible in the game than in the file. |
| `KernelOmits` | The kernel does not do something the file authors — a cancel, a pushback, a scaling curve. **Less** is possible in the game than in the file. |

Neither direction is "the safe one". The prover's verdict was computed over the file; either direction means the verdict is about a character nobody is playing.

**A loss with count 0 is still listed.** That is deliberate: knowing a check ran and found nothing is what tells "this character has no decay" apart from "nobody looked". Kung Fu Girl's `decay` entry has count 0 with a note containing the word `inert`, and `MatchBridgeLosses.TheDecayEntryRecordsThatItCheckedRatherThanThatItSkipped` asserts exactly that.

Here is the full table for Kung Fu Girl; `MatchBridgeLosses.EveryDropIsCountedAgainstKungFuGirlsActualFile` (`tests/test_match_bridge.cpp`) counts every row of it out of her actual file, and asserts the row *count* as well, so an entry that appears or disappears has to be recorded here:

| Field | Count | Direction |
|---|---:|---|
| `cancels (dropped)` | 0 | KernelOmits |
| `cancels (link, not cancel)` | 0 | KernelPermits |
| `cancel.contact_frame` | 132 | KernelPermits |
| `cancel.on` | 4 | Exact |
| `cancel.certain` | 103 | KernelPermits |
| `cancel.guard` | 41 | KernelPermits |
| `cancel.effect` | 0 | KernelOmits |
| `move.cancel_window (absent)` | 8 | KernelPermits |
| `character.walk_speed` | 1 | Exact |
| `character.movement` | 0 | Exact |
| `resource.juggle (gate)` | 0 | Exact |
| `character.input_buffer_frames` | 0 | Exact |
| `move.pushback` | 24 | Exact |
| `move.corner_push` | 0 | Exact |
| `move.counter_hit` | 0 | Exact |
| `move.air_hitstun` | 0 | Exact |
| `move.launch` | 0 | Exact |
| `move.on_hit` | 0 | Exact |
| `move.hitstop` | 0 | Exact |
| `move.blockstun` | 0 | Exact |
| `move.stance` | 25 | Exact |
| `move.blocked_as` | 0 | Exact |
| `move.guard` | 2 | Exact |
| `move.effect` | 24 | Exact |
| `resources` | 2 | Exact |
| `move.hit_condition` | 17 | KernelPermits |
| `move.escape_hatch` | 15 | KernelPermits |
| `scaling` | 6 | KernelOmits |
| `decay` | 0 | KernelOmits |
| `gap_actions` | 1 | KernelOmits |
| `starters` | 21 | KernelOmits |
| `move.engine.hits` | 0 | KernelOmits |
| `move.engine.motion` | 0 | Exact |
| `move.engine.motion (pos_add)` | 0 | KernelOmits |
| `move.reach (absent)` | 0 | KernelOmits |
| `move.reach (provenance)` | 25 | KernelPermits |
| `move.hitbox.y` | 25 | KernelPermits |
| `hurtbox` | 1 | KernelPermits |

Nineteen entries bite, so `lossesThatBite == 19` — nonzero `Exact` rows count too, because a nonzero row of any direction is a place somebody has to have looked. Her twelve zero-count `Exact` rows (juggle gate, input buffer, hitstop, blockstun, blocked_as, movement, motion keys, corner push, and since M1.3(c)/(d) counter-hit, air hitstun, launch and on_hit) are the why-zero exhibits: her converted file authors none of those mechanics, and the row is the proof a check ran.

The first eight rows replaced what used to be a single `cancels` entry with a count of 134. **All 134 of her edges are now carried**; what remains listed is the part of each edge the kernel cannot yet honour, and every row still short errs `KernelPermits` — the game chains in situations the file does not allow. A combo system uniformly more permissive than the analysed one is exactly how a `TERMINATING` verdict becomes a game with an infinite in it, which is the next section. `cancel.on` left that list at M1.3 slice (a): the contact mask carries the file's `on` whole — `on: hit` no longer fires off a blocked contact, `on: block` no longer off a clean hit, and `on: whiff` (the kara) is expressible at all — so its row reads `Exact`, with the count recording how many edges the old one-bit collapse used to move.

**Four authored facts have no row at all.** `invincibility`, `priority`, `engine.hurtbox_sub` and `engine.airborne_from_tick` load and validate, the kernel has a slot for each, and `BuildFighterData` copies none of them. In a match they do nothing, and this report does not say so. The table is on the wiki, [Data and prover](../wiki/Fighter-Data-and-Prover.md).

### `playsAsAnalysed`

> **This is the field to read, and today it is `false` for every character the schema can express.**

`playsAsAnalysed` is true only when `lossesThatBite == 0` — when the kernel plays the character the file describes, and therefore the character the prover analysed. It is **computed, not hardcoded**, and it has already been through the event it was written for: the kernel grew cancels, the `cancels` row with 134 against it disappeared, and the flag did not move, because plenty else still bites. A remembered flag would have flipped and been wrong.

Two entries are nonzero for structural reasons no file can avoid — the schema authors no vertical extent for an attack (`move.hitbox.y`) and no body at all (`hurtbox`) — so this is a goal-post rather than a discriminator today. What it buys you right now is that **a green build cannot be mistaken for a faithful one**. If you are building tooling on top of this, surface `lossesThatBite` next to any successful build, and never let a UI imply that a verdict describes the running game while this flag is false.

The next section is what happens when somebody does.

### What the bridge converts, and what it does not

Exactly one conversion happens here, because D8 says a quantization happens once, at load, by one documented rule:

| Quantity | Conversion |
|---|---|
| Frame data (startup / active / recovery / hitstun / blockstun / hitstop) | **Identity.** Schema v2 authors ticks at 60 Hz already. Blockstun crosses since M3.0b, which found it authored on every move, applied by the kernel, and carried by nothing (`BlockstunIsCarriedAndCountedInTheLedger`). |
| Distances | **Identity.** The loader already produced sub-units. |
| Damage | **hundredths → points**, rounded half away from zero, matching D2's `scaleBy`. Exact for every character in the tree (and the counter-hit `damage_bonus` crosses through the same rule, proven by authoring it equal to a move's damage and asserting the two kernel fields agree). |
| Motion keys | **One sign flip**: the file's MUGEN-provenance Y-down velocities become the kernel's +Y-up at load, sorted by tick (`TheAuthoredMotionKeysCrossWithTheirOneSignFlip`); `pos_add` teleports are not carried and get their own KernelOmits row. The *new* fields (`engine.movement`, `launch`) author +Y-up directly and cross with no flip. |

The hitbox is built so that `Move::reachSub` — documented as "maximum gap at which the move connects" — is literally true: the box starts at the front of the body and extends the authored reach, plus one sub-unit converting the file's inclusive maximum into the kernel's half-open bound. `MatchBridgeReach.TheAuthoredReachIsTheExactMaximumGap` tests that boundary to the sub-unit, and `MatchBridgeReach.ReachIsExactlyMirroredForALeftFacingFighter` tests it again mirrored.

A move whose file authors `reach: null` (Kung Fu Man's two projectiles) gets a **zero-width box** rather than a guess. Its frame data still survives; it just cannot connect (`MatchBridgeReach.AMoveWhoseFileDeclinesToStateAReachConnectsWithNothing`).

---

## The rollback session seam

`Net/include/cse/net/ISession.h` is the interface. GekkoNet is the only implementation, and `Net/src/GekkoSession.cpp` is the only translation unit in the project that includes `gekkonet.h` — `Net/CMakeLists.txt` links GekkoNet `PRIVATE` to make that structural rather than aspirational.

### It is an event pump, not a "call me to roll back" API

**The session drives the loop.** It decides when to advance, when to save and when to load, and it tells you. This shape was found in GekkoNet during the spike and named as a constraint the plan had missed; it lives in the seam rather than in one implementation of it, so a replacement must emit the same stream.

```c++
// ISession.h
enum class SessionEventType { Advance, Save, Load };
```

The pump, in full:

```c++
#include "cse/net/ISession.h"
#include "cse/kernel/Simulate.h"

using namespace cse::net;

// The wire input type is deliberately NOT cse::kernel::Input: input size is a
// network concern and the kernel's input type is a simulation concern.
struct WireInput { std::uint16_t bits; };

SessionConfig cfg;                                    // ISession.h
cfg.playerCount         = 2;
cfg.inputBytesPerPlayer = sizeof(WireInput);
cfg.stateBytes          = sizeof(cse::kernel::GameState);
cfg.predictionWindow    = 8;                          // D4 budgets 8
cfg.desyncDetection     = true;
cfg.desyncCheckInterval = 8;                          // the stress session's cadence; online checks every confirmed frame (ISession.h)

ISession* session = CreateGekkoLocalSession(cfg);     // ISession.h — null on failure

cse::kernel::GameState live{};
cse::kernel::ResetMatch(live, 0xC0FFEEu);

// once per frame:
WireInput a{ localBits0 }, b{ localBits1 };
session->AddLocalInput(0, &a);                        // ISession.h
session->AddLocalInput(1, &b);

int n = 0;
const SessionEvent* ev = session->Update(&n);         // ISession.h
for (int i = 0; i < n; ++i) {
    switch (ev[i].type) {
    case SessionEventType::Save:
        std::memcpy(ev[i].saveBuffer, &live, sizeof(live));
        *ev[i].saveLength   = sizeof(live);
        *ev[i].saveChecksum = cse::kernel::Checksum(live);
        break;
    case SessionEventType::Load:
        std::memcpy(&live, ev[i].loadBuffer, sizeof(live));
        break;
    case SessionEventType::Advance: {
        const auto* w = reinterpret_cast<const WireInput*>(ev[i].inputs);
        cse::kernel::InputPair in{};
        in.p[0].bits = w[0].bits;
        in.p[1].bits = w[1].bits;
        cse::kernel::Simulate(live, in, match);
        break;
    }
    }
}

DestroySession(session);                              // ISession.h
```

> **Important — handle the events IN ORDER.** A `Load` followed by `Advance`s *is* the rollback. Reordering them silently corrupts the state. The event array is owned by the session and valid only until the next `Update`.

> **Important — suppress player-visible effects while `rollingBack` or `runningAhead` is set** (`SessionEvent::rollingBack` and `runningAhead` in `ISession.h`). Sound, particles, screen shake, haptics. Getting this wrong is the classic rollback bug where a 7-frame correction plays the same hit sound eight times.

### Three rules the seam enforces

1. **No `GameState`, anywhere.** Not in a parameter, not in a template argument, not behind a typedef. The session moves **bytes and a length** ([DETERMINISM.md](../DETERMINISM.md) N3). The snapshot is a `memcpy` of a POD, so bytes is all it needs — and letting the state's *type* into the session layer is how game #2 ends up forking the netcode.
2. **No float crosses the boundary.** `FramesAhead()` (`ISession.h`) returns an `int`. GekkoNet computes a frame-advantage average in `f32`; the adapter rounds it with `std::lround` (a cast would truncate toward zero, so a client that is 0.6 frames behind would be told it is level). Positive means you are ahead and should slow down slightly. Ignoring it still works; you just drift into deeper rollbacks.
3. **Desyncs are reported, never corrected** ([DETERMINISM.md](../DETERMINISM.md) T6). `PollDesync` (`ISession.h`) fills a `DesyncReport` (`ISession.h`) with the frame, both checksums and the remote player. Once it returns true the match is over. In 2-player P2P there is no authority to resync from, and a silently corrected position is worse than a stop because the player cannot tell it from a lost interaction.

### The three factories, and the transport

| Factory | Header | What it is for |
|---|---|---|
| `CreateGekkoLocalSession` | `ISession.h` | An ordinary local session. |
| `CreateGekkoStressSession` | `ISession.h` | Rolls back **continuously** to hunt state divergence. This is how you test a simulation's determinism with no network at all. |
| `CreateGekkoOnlineSession` | `ISession.h` | Two people, one match (ROADMAP M2.1, [ADR-021](../adr/ADR-021-transport.md)): `SessionConfig::peerAddresses` names every slot local (empty) or remote (an address), and packets travel through an `ITransport` the caller owns — `UdpTransport` (`Net/include/cse/net/UdpTransport.h`, UDP over the platform's sockets, the one of record) or a `LoopbackNetwork` endpoint (`LoopbackTransport.h`, in-process, deterministic, with frame latency and drop-every-n for tests). `ConnectedPeers()` says when the other side is there; Advance events do not start before it is. |

> **What the transport proves, and where.** `Session.TwoPeersOverALoopbackTransportAgreeOnEveryChecksum`, `.LatencyForcesRollbacksAndBothPeersConverge` and `.LossIsSurvivedByTheSessionsOwnRedundancy` in `tests/test_session.cpp` run two online sessions in one process through a `LoopbackNetwork` and hold every confirmed frame to one checksum on both sides; `.ADivergentPeerIsReportedAndNamed` makes one kernel drift and sees the desync named with its frame and both checksums ([DETERMINISM.md](../DETERMINISM.md) T4, T6). `tests/two_peers.py` runs two `online_peer` processes over `UdpTransport` on 127.0.0.1 and requires the same checksum at the same frame (`test_online_two_peers`). GekkoNet's own asio adapter is not compiled in this tree, on purpose (`ThirdParty/CMakeLists.txt`); the bridge from `ITransport` to its adapter lives in `GekkoSession.cpp` and nowhere else. The connect handshake, the desync artifact and the tick count are the three paragraphs below.

**The connect handshake** (`Net/include/cse/net/Handshake.h`, ROADMAP M2.2) hashes the **loaded POD arrays** — `HashMatchData` over the built `MatchData`, not the canonicalized text — and puts it in a `HandshakeOffer` with the state and input sizes, the seed, the player count and the slot; each peer sends its offer on every pump over the session's own transport and the two are compared in one fixed order, so the first disagreement is the lobby error, naming the field and both values, never "desync at tick 3" ([DETERMINISM.md](../DETERMINISM.md) A4–A5). A peer that refuses sends its offer once more, so the other side can name the reason too; that one packet is not resent if the network loses it. The `Handshake` is itself an `ITransport` wrapping the real one: create the session on it once it reports `Agreed`, keep pumping it for its grace resends, and it peels the peer's late offers off while handing the session everything else. The reason it is the `MatchData` and not the state: a `GameState` alone no longer describes a match. It is meaningless without the data it was simulated against, and proving both peers hold the same one is the handshake's job. `tests/test_handshake.cpp` holds all of it; `tests/two_peers.py` sees a mismatch refused by name over UDP before it agrees a real match.

**A desync, named** (`Games/UntitledFighter/Game/include/cse/game/Desync.h`, ROADMAP M2.3). The session reports the frame whose advance produced the differing state and nothing more; the host holds its last frames in a `StateHistory`, keeps the session pumping a little longer so the other side detects too, then ends it and swaps the two states at tick frame + 1 through `cse::net::BlobExchange` on the same transport. `FirstDivergence` names the first field they disagree about through the kernel's reflection table (`cse/kernel/StateReflection.h`, whose `static_assert` is [DETERMINISM.md](../DETERMINISM.md) S8), and `DesyncArtifactJson` is the artifact: the frame, both checksums, the field, the offset and both values. A desync is never corrected ([DETERMINISM.md](../DETERMINISM.md) T6). `tests/test_desync.cpp` holds it between two kernels; `tests/two_peers.py` sees both peers write the artifact over UDP.

**The session owns the tick count** (`Games/UntitledFighter/Modes/src/SessionDriver.h`, ROADMAP M2.4). `SessionDriver` turns the session's events into the fight's calls — Save is `Snapshot`, Load is `Restore`, Advance is `Tick(inputs)` with the wire's two bytes per player — and decides nothing: the kernel runs exactly as many ticks as the session advances, zero on a frame the peer has not answered and several when it rolls back ([DETERMINISM.md](../DETERMINISM.md) T1, T2). It lives in the Modes library because `CseGame`'s link whitelist keeps the session seam out of the simulation libraries. `UntitledFighterMode::AttachSession` puts the mode on it: from then until `DetachSession` the mode pumps once per fixed step and takes the tick count from the return; its pause, frame step, slow motion, reset, character swap, stage position, Demonstrate and hot reload are inert; and the Application's pause, time scale and pad suppression stand down through `Application::setSessionLive` and `Engine/src/core/FrameGate.h` (T3, N5). One input per session frame: the session ignores a re-offer for a frame it has not advanced (`ISession.h` rule 5), so the mode offers the pad — and spends its tap accumulator — only when `SessionDriver::AcceptsInput` says the frame will take it. The mode runs without a window through `SetInputMap`, which is how `tests/test_fight_mode.cpp` holds it; `tests/test_session_driver.cpp` holds the driver and `tests/test_frame_gate.cpp` the Application's half. The Versus intent attaches one from its lobby (the modes section below, ROADMAP M2.5).

---

## The game layer: `CseGame`

Between the kernel (which advances one tick) and a host (which owns a window)
sits `Games/UntitledFighter/Game/` — a **headless** library that links `CseKernel`
and `CseData` and nothing else. That whitelist is a configure-time error, and it
is what makes this layer's claims cheap to prove: every test over it runs with no
GL context, no window and no engine.

### `FightSession` — the thing that owns a match

`FightSession` (`Games/UntitledFighter/Game/include/cse/game/FightSession.h`)
holds the `GameState`, the `MatchData` it was built against, and the tick count.
It owns **no clock**: `Tick()` advances exactly one tick, and deciding how many
ticks to run is the caller's job, which is the whole of
[DETERMINISM.md](../DETERMINISM.md) T1.

- `Begin(const FightSetup&, std::string& error)` — validate and start. `ValidateSetup` is separately callable, so a host can reject a bad setup before it has committed to anything.
- `Tick()` pulls each player's input from its **input source**; `Tick(const InputPair&)` takes the inputs directly, which is what a network session does.
- `State()`, `Data()`, `CurrentTick()`, `Checksum()` for reading; `Snapshot(GameState&)` and `Restore(const GameState&)` for rolling back. `HighWaterTick()` is the furthest tick ever reached, which is how a rolled-back session knows it has been here before.
- `SetInputSource(int player, const IInputSource*)` — the seam that makes a human, a script and a replay interchangeable.
- `AddObserver(ITickObserver*)` — up to `kMaxTickObservers` (8). An observer sees every tick after it happens. The recorder, the verifier and the combo judge are all observers, which is why none of them can influence a tick.

### Input sources — "what did the player press on tick T" is a pure function of T

`InputSource.h` has three implementations (`ReplayInputSource` in `Replay.h` is a
fourth) and the difference between them is the whole design:

| Source | What it is | Why it exists |
|---|---|---|
| `ScriptedInputSource` | a tick-indexed, immutable list of `InputSample` | a tool-assisted player. Frame-perfect timing is free, because nothing about it is live |
| `LatchedInputSource` | the local pad, **made pure by writing it down** — `Latch(tick, input)` records what was pressed, and every later read of that tick returns the same bytes | re-simulation must see the same input it saw the first time. A source that asked the pad again would answer differently |
| `FallbackInputSource` | a primary with a secondary behind it | how a scripted demonstration hands control back to the human when it runs out |

`kMaxMatchTicks` is one hour at 60 Hz, and a source that would run past it is
truncated rather than trusted.

### Replay — `CSRP`, and a verifier that refuses to be optimistic

`Replay.h` is a file format and three classes.

- `ReplayRecorder` is an observer. It records the input stream as runs, plus a **state checksum every `kDefaultCheckpointInterval` (60) ticks**, and the hash of the `MatchData` the match was built from (`HashMatchData`) so a replay cannot be played back against different frame data by accident.
- `ReplayInputSource` turns a recorded replay back into an input source. Playing a replay is therefore *the same code path* as playing the match, not a second implementation.
- `ReplayVerifier` is an observer that re-runs a replay and compares every checkpoint. It reports a `ReplayDivergence` naming the **first** tick that disagreed — not the last, and not "the end states differ", which is the failure mode a final-state hash has.

A replay that cannot be read is refused **by name**: `ReplayRefusal` distinguishes a wrong magic number from a wrong version from a content-hash mismatch, and `ReplayRefusalName` turns it into a sentence. A silently-empty replay is the bug this exists to prevent.

### `ComboWatcher` — the live judge

An observer that watches the state and reports what actually happened: which
cancel edges were *performed*, how long the combo ran, and whether the sequence
repeated. `ComboReport` carries the performed edges up to `kMaxComboSequence`
(256), and `Describe()` renders it for a HUD. Its arithmetic never reaches
`GameState` — which is exactly why the determinism gate holds this module to the
same integer rules as the kernel ([DETERMINISM.md](../DETERMINISM.md) §1): a float
here would leave the simulation bit-identical and make the *verdict* drift.

### `WitnessCursor` — one implementation of "perform this witness"

An immutable entry table read off the built `MoveDef`s plus a pure step
`(state, observed) → (bits, state')`. `BuildDemonstration`, `ComboSearch` and
every test driver sit on the **same step** — a second cursor is the drift
ADR-012 rule 4 exists to stop. The driver rules (a stance hold is pressed with
the button and kept through releases; for a fallback character an aerial's hold
is Up, while a character with a jump move holds nothing and carries the jump as
an ordinary entry; a stall re-presses after two waiting ticks; movement macros
are counted in **free ticks only**) have their one detailed home in
`WitnessCursor.h`'s header essay.

### `ComboSearch` — verdicts by execution

The second prover ([ADR-013](../adr/ADR-013-verdicts-by-execution.md) as
history): a bounded depth-first search over **macro-actions performed the way a
player performs them** — a one-entry `WitnessCursor` per ask, the silent dummy
on the other side — executed on the real kernel. One implementation answers
tests, the cooker, the showcase and the panel; the budget is the caller's, and
the default keeps the shipped roster resolvable in test time.

- **Induction, not resemblance.** States de-duplicate on a masked `Checksum()`
  — tick, the never-consulted RNG, both healths and the round fields excluded —
  so a key that repeats along a live path proves an infinite: identical bytes
  meet identical rules and continue identically. A visited key is never
  re-expanded.
- **A string lives while the defender is never actionable** — in hitstun at
  the end of the previous tick, `ComboWatcher`'s own rule — and a macro-action
  that frees the defender ends it.
- **The movement menu.** Walks of 1/2/4/8 ticks in each absolute direction and
  waits of 1/2/4, encoded above the move-slot range and replayed by the same
  cursor; only **free ticks** count toward a walk, and a movement entry scores
  no hit — `maxHits` keeps meaning hits. The approach walks at most eight
  entries, only toward the opponent; a live string at most two per **link**
  (the genre's microwalk is one or two), the counter reset on every connect. A
  character's **jump move** spends the same movement allowance: it connects
  nothing and succeeds by completing at the first airborne actionable tick,
  where an aerial can be asked (ADR-018).
- **Expansion order is a pure function of the node** — moves in slot order,
  walks toward longest-first, away, then waits — and a repeat is a verdict
  only while the string is live: approach movement restarts the key chain, so
  walking in place at neutral proves nothing.
- **Deterministic by construction** — fixed order, integer state, no clock, no
  randomness — so the same character and budget reproduce the same verdict,
  witness and counts on any machine ([DETERMINISM.md](../DETERMINISM.md) §1);
  a verdict can be a golden the way a hash can. `UNRESOLVED` is a budget
  statement and never becomes a verdict.

### `BuildDemonstration` — the tool-assisted attacker, headless

`BuildDemonstration(const DemonstrationRequest&, Demonstration&)` takes a move
sequence — typically the prover's own printed loop — and rehearses it against the
real kernel until it finds the frame-perfect input trace that performs it, or
reports that it cannot. It runs with no window and no host. This is the mechanism
the showcase catalogue is built on ([ROADMAP.md](../ROADMAP.md) M1.6): a verdict
becomes a replay anyone can watch, and the replay is verified bit-identical
before it is written.

---

### `PoseSelect` — the pose is a kind and an integer

`SelectPose(const MatchData&, const GameState&, slot)`
(`Games/UntitledFighter/Game/include/cse/game/PoseSelect.h`) decides which clip a
fighter wears and at which frame, from the state alone, and returns kinds and
integers — `{kind, moveSlot, frame, remaining, tick, posXSub, posYSub, mirror,
visible}` — never a clip name, never a float. The mode maps `(kind, moveSlot)`
to a clip; the selector never learns that clips exist. It is the second reader
of the decision `FightView::PhaseOf` makes for the box colours, placed in the
library held to the sim's arithmetic rules; since ROADMAP M3.4c `PhaseOf` reads
`SelectPose` for the knockdown-over-stun ordering, so the decision has one home.

The precedence is the kernel's own, and each step names the kernel fact behind
it: an inactive slot is `None`; `knockdown` outranks stun; `hitstun` reads as
air or standing by `AirborneNow` and there is deliberately **no crouching hit
reaction**, because `StepPhysics` clears `crouching` on the first unfrozen tick a
fighter cannot act; `blockstun` reads crouching while `guard == kGuardLow`, which
the kernel recomputes from held input on every unfrozen tick — release Down
mid-blockstun and the pose stands up with the guard — and, on a frozen tick,
where the kernel zeroes `guard` without reading the pad, from the preserved
`crouching` byte instead, so a crouch-blocked hit does not flicker inside its
own hitstop; a described `moveId` is `Move` at `frame == moveFrame` exactly, so
hitstop freezes the pose for free and a move start is never a frame late; `Ko`
and `Win` dress only a fighter doing **nothing** after `roundState` leaves
`kRoundFighting` — `Win` on a KO'd opposing team or on a time-out with strictly
more team health, summed as `stepRound` sums it — because the training host
keeps simulating past a KO and a winner who walks must be posed by the walk;
then air by the sign of `velY`, crouch, walk by the sign of `velX` against
`facing`, idle. Countdown kinds carry `remaining` so a clip is indexed **from
the end** (`frame = N − remaining`), the only pure function of a ticks-remaining
counter that lands a getup on counter 0 whatever the authored length.

What is pinned, headless, against the shipped `fighter_a`
(`tests/test_pose_select.cpp`): a `Restore` followed by a re-run reproduces every
pose byte for byte; the frame is `moveFrame` from 0 on the move's first tick;
hitstop freezes both fighters' poses; the precedence, the released guard and the
acting-after-KO cases; and asking never changes the state's bytes or its
checksum. The GL-free composition layer above it — cycle phases
(`cse::presentation::CycleFrame`, floor-mod so half a stage of negative `posX`
never yields a negative frame), the clip table (`FighterClips`, M3.4b) and the
matrices, camera and look (`FightPresentation`, M3.4c, next section) — is
`UntitledFighterPresentation` under `Games/UntitledFighter/Presentation/`, which
links `CseGame`, glm and nlohmann and nothing else by configure-time assertion.

### The reconciler — the 3D presentation (M3.4c)

When a character authors `engine.anim3d.model`, the mode wears it in every intent
— Training, Replay, and Versus once LIVE; the lobby screen draws no fighter. Two
libraries share the work and the split is the point ([ADR-019](../adr/ADR-019-placeholders-through-blender.md) D9):

- **`cse::presentation`** (`Games/UntitledFighter/Presentation/`, GL-free; links `CseGame`, glm and nlohmann, nothing else) does the arithmetic. `ComposeFrame(data, state, clips, look, stageHalfWidthSub, previousCentrePx, viewportW, viewportH)` runs `SelectPose` for each slot, looks the pose up in the `FighterClips` table, picks the clip frame (`ClipFrameFor`: the move frame for a move; `frames − remaining`, clamped at zero, for the countdown cycles so they land on their last frame as the counter reaches zero; the tick for a cycle; `posX / walkSpeed` for the walk), and builds the model matrix `translate(posX/256, posY/256, slotZ) × yaw(180° when facing == 1)` — a rotation with determinant +1, never a negative scale. It also frames the camera (`FightCameraFraming`: the 200 px half-width, 34 px deadzone, 42 px height and wall clamp that used to live in `FightView.cpp`) and derives the orthographic half-height the scene camera needs so that the scene camera and the 2D box overlay project a fighter's origin to the same pixel within half a pixel. It reads its inputs and writes only the result (`FightPresentation.ReconcilingAFrameLeavesTheGameStateBytesUntouched`).
- **`FightScene`** (`Games/UntitledFighter/Modes/src/FightScene.h`) owns the entities: two fighters with `ModelComponent`, `SkinnedPose`, `Transform`, `AABB` and a per-slot toon `MaterialOverrides` tint, and an orthographic `CameraComponent` whose priority is the look's or one above the highest enabled host camera, whichever is higher, so it outranks every camera in the host scene (`FightPresentation.TheFightCameraOutranksEveryCameraInTheHostScene`). Every frame the mode writes the composition into them in `Update` — before the host's `UpdateTransforms` and camera director run, so nothing is a frame late — and the palette is `SamplePalette`'s bytes at the selected frame (`FightPresentation.ThePaletteBytesEqualSamplePaletteAtTheSelectedFrame`). No clip means the rest pose. The entities are destroyed on teardown and on `Exit`, and rebuilt if a scene swap cleared the registry.

The committed look is `Games/UntitledFighter/Assets/UntitledFighter/fight_look.json` (staged to `Exported/UntitledFighter/`), applied on adopt to both suns (the scene's shading sun and the renderer's shadow sun), exposure, IBL, the outline and the shadow range, and restored when the mode leaves. Its numbers are in world pixels and must satisfy ADR-019 D5: shadow distance ≥ camera distance + room depth, far plane past the back wall, near plane in front of the fighters (`FightPresentation.TheBackWallIsInsideTheShadowRange` proves the committed file; an unknown key is refused by name like the character file). With a model on screen the 2D backdrop and floor are not drawn; the kernel's Hurtbox outline, the ActiveHitbox and the origin stay on top, because judging the fist against the box is what the pass is for. **B** cycles three overlay modes (`cse::presentation::OverlayMode`, M3.4e): boxes over the mesh (default), boxes over a translucent mesh — the per-slot materials switch to the renderer's Blend alpha mode at 35 % opacity so the box edge reads through the limb — and mesh only. The 2D ruler draws only with the boxes on and no model on screen, because the room's grid is the ruler (`FightPresentation.OverlayModeCyclesThreeStatesAndStartsWithBoxes`). `PhaseOf` now reads `SelectPose` for the knockdown-over-stun ordering and adds only the frame split, so that decision has one home.

## The modes: three intents, one presentation

`Games/UntitledFighter/Modes/` is the title's drawing layer, and it is a
`MyCoreEngine::IGameMode` — so the **shipped Player and the editor's Game view
enter the same object**, which is the "Play == Player" property in one sentence.
`RegisterTitleGameModes` (`Games/UntitledFighter/Modes/src/UntitledFighterModes.cpp`)
is the seam: the engine never names a title, the title pushes itself in — and it
pushes **one class three times** ([ADR-022](../adr/ADR-022-versus-one-mode-three-sources.md) D1).
`UntitledFighterMode` is constructed with a `ModeIntent` — `Training`, `Replay`,
`Versus` — and the intent decides where the second slot's bits come from and
nothing else: a silent dummy, a replay file, or a peer over `CseNet`.
Registration order is menu order: the engine's demo menu reads the three
`DisplayName`s ("Untitled Fighting Game", "Replay", "Versus (online)") and the
title's own front end (`Games/UntitledFighter/Assets/UntitledFighter/UI/menu.cxml`)
types TRAINING, REPLAY and VERSUS wired to slots 0, 1 and 2.
`FightMode.ThreeRegistryEntriesShareOneModeAndOnePresentation` pins the count,
the order, and that all three enter headlessly into one `FightHudModel` drawn by
one `DrawFightHud`: the word after the title (TRAINING / REPLAY / VERSUS) and the
two slot labels (YOU / TRAINING DUMMY, P1 / P2, YOU / PEER) are fields the mode
fills, not a second screen. The headless seams beside `SetInputMap` are
`SetCommandLine`, `SetTransport`, `SetPeerAddress`, `SetArtifactDirectory` and
`SetDisconnectTimeoutMs`, which is how `tests/test_fight_mode.cpp` enters every
intent without a window, a socket, the working directory or a five-second wait.

**Training** (`ModeIntent::Training`) loads a character, starts a `FightSession`
with the dummy in the corner, binds the local pad through a `LatchedInputSource`,
and draws the box overlay (`FightView`) and the frame-data HUD (`FightHud`).
Demonstrate, hot reload and the verdict panels are Training's; the other two
intents are this fight re-sourced.

**Replay** (`ModeIntent::Replay`; ADR-022 D3, D4) drives **both** slots from a
`ReplayInputSource` over one committed file,
`Games/UntitledFighter/Assets/UntitledFighter/Replays/base.csrp` (staged to
`Exported/UntitledFighter/Replays/`, its licence in the `CREDITS.md` beside it;
`C` cycles the table of shipped replays, one entry today). The file is read
against the hash of the match the mode builds (`ReplayReadOptions::expectedMatchDataHash`),
so a stale recording is the honest-error screen — `replay <file>: <the reader's
reason> -- regenerate it: ...` with the catalogue command — and never a match
played against different data ([DETERMINISM.md](../DETERMINISM.md) S9). The
`MatchStart` is the file's (seed and both start positions, so `V` is inert), a
`ReplayVerifier` rides along as an observer, and a checkpoint that disagrees
stops the match with a red banner naming the tick and both checksums — never a
correction. Pause, frame step and slow motion still work, because nothing else
is simulating: the mode still decides whether to call `Tick()`. At the file's
last tick the mode pauses itself — `replay over at tick N of M; R restarts it` —
and `R` re-Begins from tick 0 on the same two sources. The speaking chip reads
REPLAY (the source's own `Name()`), and the chips add `replay N / M`, the
checkpoints compared and agreed, and `(resimulated)` off the session's own flag.
`FightMode.AReplayDrivesBothSlotsAndTheTrainingClockStillWorks` holds all of it,
including that the end state is byte-identical to a straight two-source
`FightSession` over the same file (T5), and again after `R`. **The shipped
file's hash is two hand-kept tables agreeing** — the catalogue's
`normalBindings` (`Games/UntitledFighter/Game/src/Catalogue.cpp`, reachable as
`CatalogueNormalBindings`) and the mode's `UntitledFighterMode::MatchBuildOptions`
— pinned by `FightMode.TheCatalogueAndTheModeBuildTheSameMatchData`. Any
frame-data edit to `fighter_a.json`, either binding table, or a kernel or
`GameState` change makes `base.csrp` stale: from the binaries directory run
`UntitledFighterCatalogue Exported/Characters <scratch dir>` and re-commit
`<scratch dir>/base.csrp` in the same commit (the `CREDITS.md` beside it says
the same, and the test's failure message carries the command).

**Versus** (`ModeIntent::Versus`; ADR-022 D2, D5) enters a **lobby** the mode
draws with the HUD's own tools instead of the match. Slot, port and peer come
from `Games/UntitledFighter/Assets/UntitledFighter/versus.json` (staged beside
`fight_look.json`; `cse::data::LoadVersusConfig` in
`Games/UntitledFighter/Data/include/cse/data/VersusConfig.h`, a closed key list
— `slot`, `port`, `peer` — refused by name like the character file), overridden
by `--slot N --port P --peer ip:port` on the command line (`ApplyVersusOverrides`;
a bad value names its flag; the Player leaves every `--key value` pair on
`Application::commandLine()` — [scenes-and-shipping.md](scenes-and-shipping.md)).
The mode forces the corner opening (both peers must `Begin` identical, and the
offer carries no start position), loads the character, binds a `UdpTransport` on
the port (IPv4 literals only) and runs the `Handshake` with an offer built from
`HashMatchData` over the built data, the wire sizes, the seed and the slot. Every
sentence on the lobby screen is the mode's, the loader's or the transport's,
verbatim: `waiting for <peer> as slot N on port P (IPv4 literals only)`;
`refused: <the handshake's reason>` — the first disagreeing field with both
values, so two peers claiming slot 0 are told so by name; `the peer never
offered: nothing from <peer> in 30 s` after 30 s of fixed steps; a character that
did not load shows the loader's error and opens no socket. On `Agreed` the mode
creates the online session and `AttachSession`s it — the attach `Begin`s the
match at tick 0 structurally, so the session's frame F is the kernel's tick F —
and says `LIVE against <peer> as slot N`; from then on the M2.4 rules apply (*The
session owns the tick count*, above), the slot labels read YOU / PEER off the
local slot, the speaking chip reads NET, and the chips add the session frame,
connected peers, frames ahead and rollback ticks. A peer that stops answering
ends the match too: the session drops it after its disconnect timeout
(`SessionConfig::disconnectTimeoutMs`, a wall clock; the mode's
`SetDisconnectTimeoutMs` shortens it, which is how the test below holds the drop
in well under the default) and then keeps advancing with neutral inputs for the
empty slot — so the mode watches the connected-peer count and, once it has been 1
and falls to 0, detaches, destroys the session it owns and says `the peer at
<peer> stopped answering and the session dropped it at frame N; the match
stopped` on the lobby screen and the red banner, never a match ticking on alone
under a HUD that says LIVE. Ended is sticky within the visit: after a refusal, a
timeout, a peer that stopped answering, the host detaching the owned session or a
desync verdict the local match does not tick and the match controls — reset,
pause, step, slow motion, stage position, character swap, Demonstrate — are
inert; `B` still cycles the overlay and Escape leaves. Hot reload never runs in Versus, because a landed edit would change the
hash under a sent offer. `FightMode.VersusReachesLiveThroughTheHandshakeOverALoopback`
(two Versus modes over one `LoopbackNetwork`) and
`FightMode.ALobbyRefusalIsNamedAndTheMatchIsStillReady` hold the lobby;
`FightMode.APeerThatLeavesEndsTheMatchAndSaysSo` holds the drop — of two LIVE
modes one Exits, and the other ends its match and says so, on a timeout the test
shortened through `SetDisconnectTimeoutMs`;
`VersusConfig.ParsesTheCommittedFileAndRefusesAnUnknownKeyByName` and
`VersusConfig.CommandLineOverridesTheFileAndNamesABadFlag` hold the file and the
flags; `Assets.VersusJsonShipsBesideFightLook` holds that the Player's install
carries the file. No test runs two processes over UDP through the mode — that is
ROADMAP review point R7, the human's.

**A desync is the match's last act** (ADR-022 D3; [DETERMINISM.md](../DETERMINISM.md) T4, T6).
The mode keeps the last 128 states in a `StateHistory` tick observer — every
tick, resimulated ones included, the opposite of the combo watcher. When the
session reports a desync the mode does not stop at once: it says `desync
reported at frame N; the match is lost and stops in <grace> steps, once the peer
has the checksums to see it too` and keeps ticking under the session for that
grace so the peer detects too; then it detaches, destroys the
session it owns, and swaps the state at tick frame + 1 with the peer through
`BlobExchange` on the raw transport. `FirstDivergence` names the first field; the
verdict — `desync at frame N: field <path> local A remote B (artifact
<dir>/desync_slot<slot>.json)` — is the lobby screen's sentence and the red THE
MATCH STOPPED banner, and the artifact is `DesyncArtifactJson` written beside the
executable (the hosts run from it), named by the local slot. Never a correction:
after the verdict the match does not tick and the controls are inert. The combo
judge, the loud line, Demonstrate and the corner note are hidden for the whole
of a Versus visit (`FightHudModel::verdictPanels`): a rollback flips the watcher
`Stale` for the rest of the match, and a panel that read STALE all evening would
be a statement about the match rather than about the watcher.
`FightMode.ADesyncReportEndsTheMatchAndNamesTheFieldOnTheHud` holds it: two
modes, two online sessions over a loopback, one stage position different, both
notes name `posX`, both ticks stop, both artifacts parse, and
`Checksum(*StateAtDesync()) == LastDesync().localChecksum` on both sides.

**Pause, slow motion and frame step cost about six lines between them**, and the
reason is the session's design rather than cleverness: with no online session
attached, the mode decides how many times to call `Tick()`. Paused is "do not
call it", slow motion is "call it every Nth step", frame step is "call it exactly
once". Nothing about time is stored inside the simulation, so there is nothing
to keep consistent.

**Demonstrate** (Training's: `TAB` is inert in Replay and while a session is
live, and its panel is hidden in Versus) runs the prover's verdict. The mode asks
for the analysis, hands the printed loop to `BuildDemonstration`, and swaps the
attacker's input source for the resulting script through a
`FallbackInputSource` — so when the demonstration ends, the pad takes over
mid-match with no seam.

**Hot reload** is the authoring loop ([ADR-016](../adr/ADR-016-a-reload-restarts-the-match.md)),
and it is Training's alone — a replay plays one hash and a Versus offer has
already sent one, so the poll does not run for either:
the mode polls the loaded character file's (mtime, size) stamp every 0.25 s and
a change **restarts the match with the freshly built data** — health, position
and combo history do not survive, because after a frame-data edit they describe
a match that no longer exists. A broken save (the normal state while typing)
keeps the last good match running and puts the loader's own error on the HUD's
`hot reload:` line; the save that fixes it lands like any other edit. Pause and
slow motion survive a reload — the person saving the file is usually
frame-stepping the move they are editing. Two things to know when it seems not
to work: the watch reads the **staged** copy under the content root beside the
executable, so an edit to the source under `Games/UntitledFighter/Assets/`
lands when a build restages it (or copy it by hand); and `C` still swaps
characters while `R` still restarts without re-reading — hot reload replaces
neither. The property test is `tests/test_character_hotreload.cpp`; the mode's
poll is its mirror.

---

## What a verdict promises, and what it does not

**A `TERMINATING` verdict is a statement about the file.** The decision procedure reads the moves, cancels and resources of a `CharacterData` and decides a question about that graph. It is right about that graph by construction, and the [projection-loss table](#the-projection-loss-table-and-the-soundness-alarm) tells you where the *graph* might not describe your character.

Neither of those is the question a designer is actually asking. That question is **"is the game I am shipping free of infinites"**, and between the file and the game sits `BuildMatchData`. The kernel does not play the file; it plays the projection. **Wherever the file's termination argument uses a mechanism the projection drops, the verdict is about a character nobody is playing.**

| The build reports | In the running game | A `TERMINATING` verdict |
|---|---|---|
| `KernelOmits` | **less** is possible than the file describes | is **not** safe: if the file terminates *because of* the omitted mechanism, nothing in the game reproduces that |
| `KernelPermits` | **more** is possible than the file describes | is **not** safe: a chain the file forbids is available at a real controller |
| `Exact` | the two agree on this field | is unaffected by this field |

`BuildReport::losses` is that list per character with a count; `playsAsAnalysed` is the one-bit summary, and it is **false for every character the schema can currently express**. So the honest reading of any verdict on this page today is: *proved about the file, unproved about the game except where somebody has executed it.*

### The gap that has been measured rather than suspected: resources

> **The kernel simulates resources, and since M1.1f the bound binds.** Since ROADMAP M1.1b, `FighterData::resources` carries each declared slot's initial, floor and ceiling in file order; `Fighter::res` is primed on the match's first tick; `MoveDef::effect` is applied on contact and clamped; and both routes into a move refuse one whose `MoveDef::guard` minimum is unmet. `super_beam` is no longer startable on an empty bar. **And the juggle BUDGET is wired** (M1.1f): `MatchBuilder` sets `FighterData::juggleMax` from the resource the file calls `juggle` and each spending move's `MoveDef::juggleCost` from its authored delta, so the gate in `Games/UntitledFighter/Kernel/src/Combat.cpp` REFUSES the overspending hit — the one thing the clamped effect path never could. `Fighter::juggle` is the mirror of the authored slot: same numbers, gating where `ApplyEffects` only clamps. On `fighter_a` the wire moved no measured number — the arc and the budget both stop the aerial string at four — it aligned the reason, which is what a certificate needs.

That is not a prediction. It was executed on 2026-08-13, on this project's own character, and it is the second half of the ground-truth validation [ARCHITECTURE.md](../ARCHITECTURE.md)'s research section asks for (ADR-001 section 6.1 records both halves).

#### The worked example: `fighter_a`

**What the file says**, all of it checkable in `Games/UntitledFighter/Assets/Characters/fighter_a.json`:

| | |
|---|---|
| `air_mp` | 6 startup / 4 active / 12 recovery, 22 hitstun, `stance: air`, and `effect: { "juggle": -1 }` |
| its cancel into **itself** | `delay: 5`, `on: hit`, `certain: true` |
| so the edge is comfortably live on frames | advantage `22 − 5 = 17` against a startup of `6`. Frame data is **not** what stops it |
| `juggle` | `initial: 4`, `floor: 0` — and nothing anywhere in the file returns a point |
| therefore | the model permits that self-cancel exactly **4 times**, and `nonNegative` refuses the fifth |

The verdict is `TERMINATING` over 88 usable cancels of 94 (6 are printed dead), with a worst case of 21 hits, and it carries a **ranking certificate** — the first in this repository. The certificate is the whole termination argument: a resource strictly runs down.

It names both resources, in order, `meter, juggle`. Only juggle can actually run down inside a cycle: the other two spenders are `air_hk` (2 juggle) and `super_beam` (100 meter behind a `guard` of 100), and **neither has a single outgoing cancel**, so no cycle passes through either. Juggle is what ends them.

> `fighter_a`'s verdict is *already* qualified once before any of this: `soundnessAlarm` is true, raised by one `Conservative` loss — `projectile contact frame, outgoing ×1`. That alarm is about the **model** possibly being wrong about the file. What follows is a different axis entirely: the model being right about the file, and the **game** being a different character. Two qualifications, neither implying the other.

**What the game does with it.** `air_mp` → `air_mp` crosses into the kernel with a window it can match, and then:

| Mechanism | Where it went |
|---|---|
| `resources` ×2 | `Exact` since M1.1b — initial, floor and ceiling all carried, in file order |
| `move.effect` ×3 | `Exact` since M1.1b — the delta is applied on contact and clamped |
| `resource.juggle (gate)` ×6 | `Exact` since M1.1f — the budget refuses the overspending hit, the certificate's own mechanism executed |
| `move.guard` ×1 | `Exact` since M1.1b — the minimum is checked on both start routes, so `super_beam` is no longer startable on an empty bar |
| `move.stance` ×22 | `Exact` since M1.3e — mapped by name into `MoveDef::stance` and enforced by `StanceAllows` on both start routes. Selection reads the held **input** (is Down held now) and the posture then follows the started move, so a cross-posture gatling works and an air move needs the takeoff Up provides |
| `move.blocked_as` ×9 | `Exact` since M1.3e — a low goes through a standing block and an overhead through a crouching one, on the shipped file |
| `move.hitstop` ×22 | `Exact` since M1.3i — the authored freeze reaches `MoveDef::hitstop` and ResolveHits imposes it on BOTH fighters, so every clock stops together: no frame-data relationship moves, only wall-clock periods stretch (the air loop's hit period is now 23 = the 11-tick cancel plus 12 of freeze) |

`tests/test_ground_truth.cpp` then hands the kernel a trace derived from the prover's own witness — nothing hardcodes a button; the trace is built by walking `ProverResult`, so the claim is that *the engine* can read the verdict, not that a human can. Before M1.3e the kernel performed `air_mp` into itself 18 times in 200 ticks — a cancel the model permits four of. **Since M1.3e the loop must jump, and the arc ends every string at exactly the model's count: four hits per jump at a fixed period, then a landing on which the defender is genuinely free.** The count agrees, and since M1.1f the reason does too: the ballistic arc runs out of air at four, and the wired juggle budget — `FighterData::juggleMax` mirroring the resource the certificate ranks — would refuse the fifth aerial in the same breath. `GroundTruthGap.TheArcEndsEveryStringAtTheCountTheModelChargesToJuggle` is that sentence as a test. `BuildReport::playsAsAnalysed` is still `false` (priority, invincibility, hurtbox overrides and scaling are still dropped, and the carried cancel conditions are honoured only in part), and the tests are what the flag costs.

The model agrees, once you ask it the right question. Hand the *same* character to `AnalyseCharacter` with every move and cancel `effect` and `guard` emptied — the resource declarations left in place, because the pool existing and nothing moving it is exactly the kernel's state — and the verdict is **`INFINITE COMBO`, with the loop `air_mp`**. That is the panel's third question, and it names the very loop whose infinite the movement rules then close on the stage.

The same test file also carries the *positive* result, which is why the pair is worth reading together: `fighter_a_infinite` carries **one deliberate bug** — `cancels[0]` is `stand_lp` cancelling into itself after 2 ticks — the prover calls it `INFINITE`, and its printed loop executes as written: 26 hits in 160 ticks, one every 6, first on tick 4, 30 damage a turn from 1000 down to 220, defender out of hitstun on **0** ticks, bit-identical on replay. Run the *same* derived trace against `fighter_a` and the defender gets out: 12 hits, one every 14, free on 22 ticks and starting a move on 11 of them. The analysis is validated end to end **and** the gap is a number, from one test file.

#### What this does not say

The claim is precise, and overstating it would cost the page its usefulness:

- **The prover is not wrong.** It is sound about the file it was given. What fails is the projection from that file to the running game — the *conservative* direction in `ProverAdapter.h`'s vocabulary, moved one layer down.
- **It does not mean every model cycle is performable in the game.** The kernel differs in both directions at once, and the model's loop is one question while the kernel performing it is another. Before M1.3e and M1.1f the safe character's certified bound was gone in the kernel; since both landed, the arc and the wired juggle budget both end the aerial string at four and zero of the 121 cycles run forever.
- **A loop being inert in the kernel is not a safety property.** An edge whose authored delay outlives its source resolves to an empty window, so the kernel can never take it *as a cancel* — but the file's requirement was **contact**, and the ordinary button start permits the follow-up whether or not the source connected. `MatchBuilder` records that case as `cancels (link, not cancel)`, direction **`KernelPermits`**. What closed the gap was never that inertness: it was the genre's own movement rules landing one by one — the press edge (M1.1d) killed the hold-repeat chain, and M1.3e's stance wire plus commitment, the ballistic jump and posture-following-the-move killed the ground route. The execution gap went **97 → 77 → 0 of 121**: `GapExtentKernel.ZeroOfThe121RunForever` measures that every cycle must now take a real jump each turn and the landing hands the defender their turn. The standing account lives in [ROADMAP.md](../ROADMAP.md) § Where this stands; the attempt-by-attempt history lives in git, not here.
- **And the question is now asked of the game by searching the game.** `ComboSearch` ([ADR-013](../adr/ADR-013-verdicts-by-execution.md), `Games/UntitledFighter/Game/include/cse/game/ComboSearch.h`) performs macro-actions on the real kernel — each "ask for move M" pressed the way a player presses it — and returns INFINITE with a replayable witness, TERMINATING with the executed worst case, or UNRESOLVED when the budget ran out (a budget is never a verdict). On the shipped pair: `fighter_a_infinite` comes back **INFINITE** and the test replays the witness; `fighter_a` comes back **TERMINATING with an executed worst case of 7 hits** against the model's stated 21 — the sound half is loose by 14 on this character, and the bound held. `tests/test_combo_search.cpp` and `GapExtentSearch.TheExecutedWorstCaseIsInsideTheModels`.
- **Frame arithmetic survives the projection far better than resources do**, and for a structural reason: the kernel counts `hitstun` down every tick, so a follow-up that arrives after the defender is free meets a defender who can act. Termination that rests on a resource is carried only as far as the bridge carries that resource. Move effects, guards, limits and the juggle budget cross; a cancel's own `guard` and `effect` do not (`cancel.guard`, `cancel.effect`).

#### What to do about it today

1. **Read the block the Combo Prover panel draws under the verdict.** It computes this check for the character on screen — see [The resource warning under the verdict](#the-resource-warning-under-the-verdict).
2. **Read `lossesThatBite` and `playsAsAnalysed` on any build you make yourself**, and never let a UI you write imply that a verdict describes the running game while that flag is false.
3. **Prefer a termination argument the kernel can carry.** If the only thing standing between your character and a loop is a resource guard on a cancel, you have a design that is proved safe and ships unsafe. Make the frame arithmetic do the work, or accept the loop knowingly and write it in the file's `notes`.
4. **Re-run after any change to the kernel or the bridge.** The panel's warning and the loss table are both computed rather than remembered, so they turn themselves off when a mechanism is carried.

#### Where this is measured

| Test | What it establishes |
|---|---|
| `tests/test_ground_truth.cpp` | The printed loop executes on `fighter_a_infinite`; and on `fighter_a` the arc and wired juggle budget end the aerial string at the model's count of four. Both numbers above come from here |
| `tests/test_gap_extent.cpp` | How **wide** the gap is: how many of `fighter_a`'s cycles are ended by a resource in the model, and how many of those the kernel will execute forever |
| `tests/test_one_frame.cpp` | How **close** an authoring mistake is to the edge of it: one integer moved on one cancel delay, and what the prover and the kernel each do across the sweep |
| `tests/test_match_bridge.cpp` | The loss table itself, counted out of a real file, row by row |

---

## The Combo Prover panel

**Window → Combo Prover** in the editor. It is **off by default**: it is a fighting-game authoring tool, and an editor session that is not authoring a character should not have it in the way. The title registers it through the editor's panel seam, in `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp`, beside the **Fighter Authoring Studio** ([Fighter Studio](../wiki/Fighter-Studio.md)).

When the Studio has a character loaded, the panel analyses that one, unsaved edits included, and clicking a move selects it there. Otherwise it owns the character it is inspecting, with a path field and a Load button. It never follows the scene selection, because nothing in the ECS represents a character.

### The verdict answers the CORNER, whatever the file says

The banner at the top of the panel is not collapsible, and this is why:

**The corner and midscreen are two different questions, and the same character gets two different answers.** The in-engine decision procedure scopes itself to a defender pinned against the wall: no distance between the players, therefore no walking forward to stay in range. Phase 0 ran Kung Fu Man both ways and measured **TERMINATING midscreen and INFINITE in the corner** — both correct.

The three MUGEN fixtures declare `"stage": "midscreen"` in their files while the in-engine answer is the corner one (`fighter_a` declares `corner` and agrees), so `ProverResult` carries **both** the stage it answered (`stage`, `ProverAdapter.h`) and the stage the file claims (`fileStage`, `:125`). A panel that prints "the" verdict without saying which question it answered is showing a coin flip.

How to read the corner answer: it is the attacker's best case. **A combo that dies here dies everywhere, and one that loops here need not loop midscreen.** Away from the wall the verdict is an under-approximation. Midscreen is not available in-engine — that model lives in Python, and its pushback constant is *estimated* rather than derived (MUGEN records a velocity and a friction and never a displacement), so a 20% error in the estimate flips one of the three Phase-0 verdicts.

### The three verdicts

`ProverStatus` (`ProverAdapter.h`) has three members, and the panel gives them equal weight (`Games/UntitledFighter/Editor/src/ComboProverPanel.cpp`):

| Verdict | What it means | What to do |
|---|---|---|
| **INFINITE COMBO** | A loop exists in the corner. `result.prefix` then `result.loop` is the sequence, and `loop` ends on the move it returns to. Every move is a clickable button. | Break one link in the loop. |
| **TERMINATING** | No loop **in the file**. `maxHits`, `maxFrames` and `maxDamageHundredths` bound the worst case. | Read the two qualifications drawn with it: the soundness alarm, which changes the verdict's colour rather than adding small print, and [the resource warning](#the-resource-warning-under-the-verdict) directly beneath it. Absent both, nothing. |
| **UNRESOLVED** | The search hit `ProverOptions::limit` (`ProverAdapter.h`, default 200 000). | Raise the budget with the control the panel provides. An unfinished search dressed up as a clean bill of health is worse than no answer at all. |

**And since ADR-015 (accepted 2026-09-01, option 3), every analysis answers PER OPENING.** `ProverOpening` (`ProverAdapter.h`) names the three ways a string can start — **neutral** (the grounded hit every verdict above describes), **counter**, and **air** — and `ProverResult::openings` carries a complete result for each; the top-level fields stay the *neutral* answer verbatim, so nothing that reads the single-verdict surface changed meaning. Which numbers differ: **counter charges each move's authored `counter_hit` bonus** (M1.3(c), authored as `engine.reaction.counter_hit { hitstun_bonus, damage_bonus }` and simulated by `ResolveHits` when the defender is caught mid-startup — startup only, a trade is a trade; the *model* charges the bonus on every hit of that opening's search while the game grants it on the opening hit only, the Permissive direction, named in the opening's own loss row; a character authoring no bonus restates neutral exactly, and the tests pin that identity); **air substitutes each move's authored `air_hitstun_ticks`** — simulated since M1.3(d): `ResolveHits` charges the air number as the base stun against an airborne defender (falling back to ground where unauthored), a launcher (`engine.reaction.launch { vel_x_sub, vel_y_sub }`, +Y up, X pointed away from the attacker) is what puts one there, and a launched body keeps its arc through stun (`Fighter::reaction` marks it; an un-launched air hit still drops straight — recorded golden behaviour). The air opening's own loss rows name the charge rule: air for the whole string in the model, only while airborne in the game, split Permissive/Conservative by which number is larger — a move whose air stun is *shorter* than ground raises the alarm on that opening. `AnalyseCharacter` runs the model once per opening — three runs cost well under a millisecond.

Two caveats the panel surfaces for INFINITE:

- **`loopEntryKnown`** (`ProverAdapter.h`). When the loop is not entered on the very first move, the prover omits the opening move from both lists.
- **`loopHoldsUnderCeilings`** / **`ceilingReplayRan`** (`ProverAdapter.h`). The prover carries no resource ceilings, so it searches a state space in which meter grows past three bars forever. That over-approximates the attacker — the *safe* direction — but an INFINITE verdict may rest on meter the game would never have handed out. The adapter replays the reported loop through its own clamped loop; if the replay fails, the verdict stands (you cannot conclude TERMINATING from a failed replay) but the loop was not reproducible under the character's declared ceilings.

For reference, the corner verdicts: `fighter_a` TERMINATING **with a ranking certificate over `meter, juggle`** and the soundness alarm up, `fighter_a_infinite` INFINITE (the loop is `stand_lp` into itself) — `tests/test_ground_truth.cpp`. On the three MUGEN fixtures: `kung_fu_girl` INFINITE (again `stand_lp` into itself), `kung_fu_man` INFINITE, `aof2_strength_training` TERMINATING with a worst case of exactly one hit — `tests/test_prover_adapter.cpp`, `:245`, `:265`.

### The part designers use daily

Drawn directly under the verdict with no collapsing header in front of it (`ComboProverPanel.cpp`), because these land before anyone cares about the theorem.

**Dead cancels** (`ProverAdapter.h`). A cancel you authored that can never connect: by the time the follow-up becomes dangerous, the defender is already free. Each row reads `from -> to  leaves N, needs M, short by K`, where `shortfall() == startup - advantage` (`ProverAdapter.h`). That number tells you exactly how many frames you need to find.

> **Important — the panel shows the PRE-DECAY list by default, and you need to know why.** Both implementations evaluate every edge at the **settled** hitstun, so a decay rule reports real cancels as dead. Under this project's own draft house rule, **128 of Kung Fu Girl's 134 cancels** collapsed to dead. `deadCancelsPreDecay` (`ProverAdapter.h`) is the list that blames you only for what you actually authored; `deadCancels` is the model's own. The checkbox switches between them (`ComboProverPanel.h`). If the two lists differ wildly, that is a statement about your decay curve, not about your character.

**Unreachable moves** (`ProverAdapter.h`). No combo can produce these.

> **Gotcha — an empty unreachable list means nothing unless the file declares starters.** The prover reads an empty `starters` list as "any move may open a combo", under which almost nothing can be unreachable. **`fighter_a` declares none** — so on the panel's own default character the list is empty for a reason that says nothing about the character, and the panel prints a warning rather than a green "none" (`ComboProverPanel.cpp`). The other files do declare them (`fighter_a_infinite` 17, `kung_fu_girl` 21, `kung_fu_man` 23, `aof2_strength_training` 10), and there the answer means something. Author starters.

**Usable cancels** and the **settling index** sit above both lists. Every cancel is judged at the hitstun the decay curve has settled to by that hit, which is how the prover judges them too — so the two lists cannot drift apart.

### The missing certificate means four different things

`RankingAbsence` (`ProverAdapter.h`) exists because "no certificate" is bad news in one case and the best possible news in another:

| Value | Meaning |
|---|---|
| `Present` | `rankingOrder` is populated. |
| `NoResources` | The character declares no resources at all. |
| `CharacterGainsAResource` | Some reachable cancel **adds** a resource, clearing `spendOnly`. **This is the common case** — any character that builds meter on hit lands here. Do not build tooling around the certificate. |
| `NothingLoops` | No usable cancel between two reachable moves. **The strongest termination result the tool can produce**: nothing can loop at all. |
| `NoDescendingOrder` | Spend-only, edges exist, but no resource strictly runs down across all of them. |

`tests/test_prover_adapter.cpp` pins the distinction: `aof2_strength_training` is `NothingLoops` with 0 usable cancels, `kung_fu_man` is `CharacterGainsAResource` because `stand_lp` carries `effect.meter = +5`.

### The resource warning under the verdict

Drawn **inside** the verdict block, under the certificate, with nothing collapsible between them — because a green TERMINATING carrying a certificate is the most trustworthy-looking thing the page can print and today it is the least trustworthy thing the page can print, and those two sentences have to arrive together. It appears only for TERMINATING: an INFINITE verdict is not made worse by an engine more permissive than the model, and UNRESOLVED never proved a bound for a resource to be holding up.

It is **not** the soundness alarm, and the difference is worth holding on to. The alarm is about the *model* being wrong about the file (a `Conservative` projection loss). This is about the model being right about the file and the *game* being a different character. Both can qualify the same verdict, and neither implies the other.

Three questions, each answered from a different thing the panel can honestly reach — none of them from a memory of what the kernel implements:

| Question | Source |
|---|---|
| **What does this verdict rest on?** | `ProverResult::rankingOrder` — the certificate names resource indices, so the panel spells them with the character's own names and lists the moves that spend them as clickable buttons. With no certificate it falls back to the weaker true statement: *these resources were in play while the search decided, and how much of the bound they were carrying is not something this panel can tell you.* |
| **Does the running game carry it?** | `BuildFighterData`'s loss table, read for five entries by name: `resources`, `move.effect`, `move.guard`, `cancel.effect`, `cancel.guard`. That is `MatchBuilder`'s own account of its own projection, so **the day the kernel grows resources the warning turns itself off** rather than waiting for somebody to delete it. |
| **Does it reach *this* character?** | `AnalyseCharacter`, run a **second** time over a copy of the character with every move and cancel `effect` and `guard` emptied and the resource declarations left alone — which is exactly "the pool exists and nothing moves it", the kernel's actual state. Still TERMINATING and the panel says so quietly. INFINITE and it prints the loop the certificate was paying for. |

What it says instead of guessing:

- The second run is **the same decision procedure asked a second question, not a simulation of the kernel.** Whether the game can perform that particular loop is a separate question, and the game differs in both directions at once.
- The loss table counts **objects, not resources**, so the panel cannot claim "juggle specifically did not cross" — only that no resource delta crosses and juggle is one of them. It says the weaker sentence.
- If the bridge **refuses** the character (over 31 moves), that is reported in its own right: a verdict about a character that can never reach a tick is worth less than the refusal.
- If **none** of the five loss entries is found by name, the panel says the check is *broken*, not clear. Reading a renamed field as "nothing was dropped" would put a green light on the most dangerous claim on the page.

The cost is a second `AnalyseCharacter` plus a bridge build, and it runs only when the fingerprint moves. The footer reports it **beside** the run figures rather than inside them (`+ 0.0xx ms resource check`), because those four numbers are the `analyse` latency distribution [ARCHITECTURE.md](../ARCHITECTURE.md)'s research section asks the paper to harvest and have to stay comparable with every other measurement of that call.

### The projection-loss table and the soundness alarm

The panel's one collapsible section (`ComboProverPanel.cpp`) is about the **tool** rather than about the character. Each `ProjectionLoss` (`ProverAdapter.h`) carries a direction (`ProverAdapter.h`):

| Direction | What it costs you |
|---|---|
| `Permissive` | The model can say INFINITE where the game is safe. You investigate a combo that turns out not to exist, are annoyed, and ship a correct character. **Safe.** |
| `Conservative` | The model can say TERMINATING where the game has a real infinite. You are told the character is fine and it is not. **This is a soundness bug.** |
| `Exact` | The projection loses nothing this question can observe. |

The asymmetry is not a preference: a tool whose failure mode is "you have work you did not know about" costs an afternoon; one whose failure mode is "you are finished" costs the shipped game.

Any `Conservative` loss with a nonzero count raises **`soundnessAlarm`** (`ProverAdapter.h`), which is drawn *outside* the collapsing header so that collapsing the section cannot hide it, and which changes the colour of a TERMINATING verdict rather than qualifying it in small print. On all three Phase-0 characters it is false (`tests/test_prover_adapter.cpp`).

Losses with count 0 are hidden behind a checkbox but kept, because a check that ran and found nothing is not the same as a check that does not exist.

### It re-runs on data changes, not on frames

The panel takes no change notification from the editor and does not want one. Every draw it folds the character into a 64-bit fingerprint — one pass over moves, cancels, resources and gap actions, integer mixing, no allocation — and re-runs only when the fingerprint moves (`ComboProverPanel.cpp`). The options are folded in too, which is what makes "raise the budget" work through the ordinary path with no second code path to rot.

The road not taken is a dirty flag set by whoever edits the character. It is cheaper per frame and it is wrong the first time somebody adds a second edit path and forgets to set it — and the failure is *silent*, a stale verdict that looks live.

The footer (`ComboProverPanel.cpp`) shows run count, last / worst / mean milliseconds, and a **Copy verdict** button that produces `DescribeVerdict` text (`ProverAdapter.h`) — the same text the tests assert on, so a bug report and a test can never describe the character differently.

**And every real run is recorded** ([ADR-017](../adr/ADR-017-one-line-per-prover-run.md)): one JSON line — wall time, the file read, character, nonce-free content hash, changed-since-last (`false` for a Re-run on unchanged bytes), move/cancel counts, resource ranges, `explored`, run ms with the resource-check ms as its own field, verdict — appended to `telemetry/prover_runs.jsonl` beside the content root, through the sandboxed writer/reader pair in `cse::data::AuthoringTelemetry.h`. The footer says `recorded:` or shows the writer's error; a failed append never blocks the analysis. The reader skips-and-counts torn lines, and `tests/test_prover_telemetry.cpp` pins the round trip. The log lives with the working directory and dies with a build-tree wipe — copy it out before cleaning if you mean to keep it; the honest limits on harvesting it (the recording began 2026-09-01, and lines bucket by machine) are in [ARCHITECTURE.md](../ARCHITECTURE.md)'s research section.

### Two wiring caveats

`UntitledFighterPanels.cpp` passes the editor's content root to the panel each frame and never calls `SetExpectedResources`. Two consequences:

- **The content root is the editor's**, and the default path is `Characters/fighter_a.json` — this project's own character, chosen because a default path is a promise that something is there and the MUGEN corpus stopped being staged. The characters live in `Games/UntitledFighter/Assets/Characters`, which the asset staging copies next to the executable as `Exported/Characters`, so the default finds them with no configuration. A `..` in the path field is refused lexically before anything opens a file, so you cannot climb out. A wrong root is visible rather than silent — the panel prints the loader's own error, which names the file.
- **A03 is skipped**, not passed. With no expected resource order supplied, the loader records a warning and the panel shows it in the same colour as everything else that could make the verdict meaningless. Call `SetExpectedResources({"meter", "juggle"})` (`ComboProverPanel.h`) if you wire this up yourself.

### Running the analysis outside the editor

The panel is a view. `AnalyseCharacter` (`ProverAdapter.h`) is the API, and `comboprover.hpp` appears nowhere in its header — not in a member, not in a signature, not in a forward declaration:

```c++
#include "cse/data/ProverAdapter.h"

ProverOptions options;                              // ProverAdapter.h
options.expectedResources = { "meter", "juggle" };
// options.limit                 = 200000
// options.ceilingReplayRounds   = 64
// options.ceilingReplayFrontier = 64

ProverResult result;
ProverReport report;
if (!AnalyseCharacter(character, options, result, report)) {
    // The character could not be PROJECTED at all — an empty move list, a
    // resource index that does not exist, a resource order contradicting the
    // build. report.rule is "A03" when a load assertion is what refused it.
    return;
}
// A projected character the search could not decide returns TRUE with
// status == ProverStatus::Unknown: "I ran and could not tell you" is an
// answer; "I could not run" is not.
```

`ProverStage` (`ProverAdapter.h`) has exactly one member, `Corner`, and that is deliberate — the day the midscreen model is ported, every `switch` over it stops compiling until it is handled. That is also the moment to add an async worker, and not before: corner runs measure 0.033–0.041 ms, and an async path with nothing slow behind it is a race condition with no benefit.

---

## Where to read more

| Document | What it decides |
|---|---|
| [`docs/ARCHITECTURE.md`](../ARCHITECTURE.md) | D1–D9, the determinism contract, the phased build order, and the table of rejected ideas with the condition under which each comes back |
| [`docs/adr/ADR-001-fighting-core.md`](../adr/ADR-001-fighting-core.md) | Phase 0's measured result: three transcribed characters, the nine missing schema fields, and the two instructions ARCHITECTURE.md originally gave that would have fabricated an infinite combo |
| [`docs/adr/ADR-002-open-decisions.md`](../adr/ADR-002-open-decisions.md) | CHOICES A–D: adopt GekkoNet, data-only first, abort-and-name-the-frame on desync, and make the D2 boundary a link error |
| [`docs/adr/ADR-003-gekkonet-spike.md`](../adr/ADR-003-gekkonet-spike.md) | The building spike, all three gates, and the event-pump shape the plan had missed |
| [`docs/adr/ADR-004-choronos-considered.md`](../adr/ADR-004-choronos-considered.md) | The alternative weighed against GekkoNet, and not taken |
| [`docs/NORTHSTAR.md`](../NORTHSTAR.md) | What the game is for and what crossplay has to mean |
| [`docs/MAINTENANCE.md`](../MAINTENANCE.md) | How this repository audits its own documentation for drift — including the drift a page of stale line numbers is |
