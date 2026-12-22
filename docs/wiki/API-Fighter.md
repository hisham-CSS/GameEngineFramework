# API: Fighter

Verified: 2026-12-21 @ 5a3a55d

The public headers of `Games/UntitledFighter/`, from the integer kernel up to the editor panels. The explanations are on the system pages: [Kernel](Fighter-Kernel.md), [Data and prover](Fighter-Data-and-Prover.md), [Session and netcode](Fighter-Session-and-Netcode.md), [Modes and presentation](Fighter-Modes-and-Presentation.md) and [Fighter Studio](Fighter-Studio.md).

Unless a section says otherwise, these types are not thread safe, need no GL context, and do not throw on bad input. Functions that can fail return `false` and fill an error string or a report.

| Library | Namespace | Sections |
|---|---|---|
| `CseKernel` | `cse::kernel` | GameState to StateReflection |
| `CseData` | `cse::data` | CharacterData to Versus config |
| `CseGame` | `cse::game` | Input sources to Desync |
| `UntitledFighterPresentation` | `cse::presentation` | Cycle frames to Fight presentation |
| `UntitledFighterModes` | `untitledfighter` | UntitledFighterMode to Fight scene |
| `UntitledFighterEditor` | global, `untitledfighter::studio` | Combo Prover panel to Studio maths |

# Kernel

## GameState

Everything that changes during a match. Plain data, 728 bytes, safe to copy with `memcpy`.

**Header:** `Games/UntitledFighter/Kernel/include/cse/kernel/GameState.h`

| Constant | Value and meaning |
|---|---|
| `kSubUnitsPerPixel` | 256 |
| `kStageHalfWidthSub` | 480 px in sub-units |
| `kMaxSeparationSub` | 374 px in sub-units |
| `kTicksPerSecond` | 60 |
| `kMaxFighters` | 8. Tied to the width of `alreadyHitBits` |
| `kMaxTeams` | 2 |
| `kMaxResources` | 4 |
| `kMaxEventsPerTick` | 16 |
| `kScalingFull` | 100, meaning no damage reduction |
| `kGuardNone`, `kGuardHigh`, `kGuardLow` | 0, 1, 2. Values of `Fighter::guard` |
| `kReactionLaunched`, `kReactionWallBounceArmed` | 1, 2. Values of `Fighter::reaction` |
| `kRoundFighting`, `kRoundOver`, `kMatchOver` | 0, 1, 2. Values of `GameState::roundState` |
| `kFlagsBlockedBits` | 0x00FF. The part of `Fighter::flags` that records blocked contact per slot |

`GameState` fields:

| Field | Meaning |
|---|---|
| `tick` | Ticks simulated so far |
| `rng` | Random number state. Never zero after a reset |
| `roundTimer` | Ticks left. 0 means untimed |
| `roundNumber`, `roundState`, `roundsWon`, `roundsToWin` | Round bookkeeping. `roundsToWin` 0 means the set never ends |
| `fighterCount` | Slots in use |
| `ev`, `evCount` | Reserved event ring. Nothing writes it |
| `p` | The fighters |

`Fighter` fields (76 bytes):

| Field | Meaning |
|---|---|
| `posX`, `posY` | Position in sub-units. Y is up, 0 is the floor |
| `velX`, `velY` | Velocity in sub-units per tick |
| `pushX` | Pushback still to be applied. Halves every tick |
| `health` | Hit points |
| `res` | Resource amounts, by index |
| `moveId`, `moveFrame` | Current move slot, 0 for none, and the frame within it from 0 |
| `hitstun`, `blockstun`, `hitstop`, `knockdown` | Clocks in ticks |
| `juggle`, `scaling`, `comboHits` | Per-combo values. Reset out of hitstun |
| `facing` | 0 faces +X, 1 faces -X. Not a sign multiplier |
| `airborne`, `crouching`, `guard`, `reaction`, `bounces` | Posture and reaction |
| `alreadyHitBits`, `flags` | Which slots this move has touched, and which of those blocked |
| `team`, `active` | Team index, and whether the fighter is in play |
| `prevButtons`, `bufferedButtons`, `bufferAge` | Input bookkeeping |

Inputs and setup:

| Type or constant | Meaning |
|---|---|
| `Input` | One fighter's 16 input bits |
| `InputPair` | One `Input` for each of the 8 slots, despite the name |
| `kInputUp`, `kInputDown`, `kInputLeft`, `kInputRight` | Direction bits 0 to 3. Left and right are stage directions, not forward and back |
| `kInputLP`, `kInputMP`, `kInputHP`, `kInputLK`, `kInputMK`, `kInputHK` | Button bits 4 to 9 |
| `Event` | One entry of the reserved ring |
| `FighterSetup` | Start position, health, team, active flag and facing |
| `MatchSetup` | Seed, `roundTicks`, `roundsToWin`, `fighterCount` and 8 `FighterSetup` |

## Simulate

The simulation step and its helpers.

**Header:** `Games/UntitledFighter/Kernel/include/cse/kernel/Simulate.h`

| Function | What it does |
|---|---|
| `void Simulate(GameState& state, const InputPair& inputs, const MatchData& data)` | Advances one tick. Never fails. The result depends only on the arguments |
| `void Simulate(GameState& state, const InputPair& inputs)` | The same with `kNoMoves`: walking and jumping only |
| `void ResetMatch(GameState& state, const MatchSetup& setup)` | Clears every byte and places the fighters |
| `void ResetMatch(GameState& state, std::uint32_t seed)` | Resets with `DefaultMatchSetup` |
| `MatchSetup DefaultMatchSetup(std::uint32_t seed)` | Two fighters, 100 px either side of centre, 1000 health, untimed |
| `std::uint32_t Checksum(const GameState& state)` | FNV-1a hash of every byte |

```cpp
#include "cse/kernel/Simulate.h"
using namespace cse::kernel;

GameState state{};
ResetMatch(state, 1234u);

InputPair in{};
in.p[0].bits = kInputRight;
for (int i = 0; i < 60; ++i) Simulate(state, in);   // walk right for a second

const GameState saved = state;                       // this is a rollback snapshot
```

## Combat

Move tables and hit rules. `MatchData` must be value-initialised, because replays and the online handshake hash its bytes.

**Header:** `Games/UntitledFighter/Kernel/include/cse/kernel/Combat.h`

| Constant | Value and meaning |
|---|---|
| `kMaxMovesPerFighter` | 32, with slot 0 reserved for "no move" |
| `kMaxCancelsPerFighter` | 256 |
| `kMaxInvulnWindows` | 4 per move |
| `kMaxMotionKeys` | 8 per move |
| `kMaxBoxCoord`, `kMaxWorldCoord` | 2^20 and 2^24. Limits that keep box arithmetic from overflowing |
| `kStanceAny`, `kStanceGround`, `kStanceStanding`, `kStanceCrouching`, `kStanceAir` | 0 to 4. Values of `MoveDef::stance` |
| `kBlockedAsMid`, `kBlockedAsHigh`, `kBlockedAsLow` | 0, 1, 2. Values of `MoveDef::blockedAs` |
| `kAttackHigh`, `kAttackMid`, `kAttackLow`, `kAttackAerial` | Attack kind bits |
| `kAttackThrow`, `kAttackProjectile` | Attack kind bits that no kernel move produces |
| `kOnHitNone`, `kOnHitWallBounce` | 0, 1. Values of `MoveDef::onHitReaction` |
| `kContactHit`, `kContactBlock`, `kContactWhiff` | 1, 2, 4. Bits of `CancelEdge::contactMask` |
| `kNoMoves` | An empty `MatchData` |

| Type | Meaning |
|---|---|
| `Box` | A half-open rectangle, `x0`, `y0`, `x1`, `y1`, in sub-units |
| `InvincibilityWindow` | `fromTick`, `ticks`, and `kinds` it protects from. 0 kinds means all |
| `MotionKey` | From `fromTick` on, the move sets this velocity |
| `ResourceDef` | `initial`, `floor`, `ceiling`, `hasCeiling` |
| `CancelEdge` | `from`, `to`, `earliestFrame`, `latestFrame`, `contactMask` |
| `MoveDef` | One move. Fields below |
| `FighterData` | One character's boxes, speeds, resources, `moves` and `cancels` |
| `MatchData` | `FighterData` for each of the 8 slots |
| `Intent` | One tick's input, decoded: `pressed`, `released`, `buffable`, `walkWish`, `jumpWish`, `crouchWish`, `frozen` |

`MoveDef` fields. For every optional field, zero means the feature is off.

| Field | Meaning |
|---|---|
| `startup`, `active`, `recovery` | Phase lengths in ticks |
| `damage`, `hitstun`, `blockstun`, `hitstop`, `airHitstun` | What a connecting hit deals |
| `chipDamage` | Damage through a block. Cannot kill |
| `hitbox`, `hurtboxOverride`, `hasHurtboxOverride` | Boxes, authored facing right |
| `pushbackHit`, `pushbackBlock`, `cornerPushHit` | Push on the target, and recoil on the attacker when the target is at a wall |
| `priority` | Higher wins when two fighters hit each other on one tick. Equal trades |
| `juggleCost`, `knockdownTicks`, `scalingReduction` | Combo costs |
| `airborneFromTick`, `hasAirborneFrom` | When a ground move counts as airborne |
| `button`, `negativeEdge` | Input bits that start it, and whether a release also does |
| `stance`, `blockedAs` | Who may use it, and which guard stops it |
| `invuln`, `invulnCount` | Invincibility windows |
| `effect`, `guard`, `guardMask` | Resource changes on contact, and required resource levels |
| `motion`, `motionCount` | Velocity keys |
| `counterHitstunBonus`, `counterDamageBonus` | Extra on a target still in startup |
| `launchVelXSub`, `launchVelYSub`, `onHitReaction` | Launch velocity and special reactions |

| Function | What it does |
|---|---|
| `bool BoxIsValid(const Box& b)` | False if inverted or beyond `kMaxBoxCoord` |
| `Box MirrorBox(const Box& local)` | Flips left to right |
| `Box PlaceBox(const Box& local, std::int32_t posX, std::int32_t posY, std::uint8_t facing)` | Moves a box into the world, mirrored if facing is 1 |
| `bool BoxesOverlap(const Box& a, const Box& b)` | Touching edges do not overlap |
| `std::int32_t WallLimitFor(const FighterData& data, const Fighter& f)` | How far from centre this body may stand |
| `const MoveDef* MoveAt(const FighterData& data, std::uint16_t moveId)` | Null for 0 or a slot past `moveCount` |
| `std::int32_t MoveDuration(const MoveDef& m)` | Startup + active + recovery |
| `bool ActiveHitbox(const FighterData& data, const Fighter& f, Box& out)` | True on active frames, with the placed box |
| `Box Hurtbox(const FighterData& data, const Fighter& f)` | The placed body box for the current posture |
| `bool AirborneNow(const FighterData& data, const Fighter& f)` | In the air, or in a move past its airborne tick |
| `bool StanceAllows(const MoveDef& m, const Fighter& f, bool crouchHeld)` | Whether the move may start. Unknown stances are allowed |
| `std::uint16_t AttackKinds(const FighterData& attackerData, const Fighter& attacker, const MoveDef& m)` | Kind bits of the attack now |
| `bool GuardStops(std::uint8_t guard, std::uint8_t blockedAs)` | The high, mid, low table |
| `bool InvulnerableTo(const FighterData& data, const Fighter& f, std::uint16_t kinds)` | Always true while knocked down |
| `bool CancelIsOpen(const Fighter& f, const CancelEdge& edge)` | Frame window and contact only |
| `const CancelEdge* FindCancel(const FighterData& data, const Fighter& f, Input in)` | The first usable edge, or null |
| `bool Actionable(const Fighter& f)` | No hitstun, blockstun or knockdown |
| `void StepAttack(Fighter& f, const FighterData& data, const Intent& it)` | A pipeline stage. Called by `Simulate` |
| `void ResolveHits(GameState& state, const MatchData& data)` | A pipeline stage. Called by `Simulate` |

## StateReflection

A compile-time table of every byte in `GameState`. Leaving a new field out of it is a compile error.

**Header:** `Games/UntitledFighter/Kernel/include/cse/kernel/StateReflection.h`

| Symbol | Meaning |
|---|---|
| `FieldType` | `U8`, `I16`, `U16`, `U32`, `I32`, `EventT`, `FighterT` |
| `FieldInfo` | `name`, `offset`, `elementSize`, `count`, `type` |
| `kEventFields`, `kFighterFields`, `kGameStateFields` | The tables, in declaration order |
| `CoveredBytes` | Bytes a table covers, or 0xFFFFFFFF if it has a gap |
| `FieldPath` | Where a byte lives: `top`, `topIndex`, `member`, `memberIndex`, `offset`, `width`, `type` |
| `bool LocateGameStateByte(std::uint32_t byte, FieldPath* out)` | False if the byte is past the end |

# Data

## CharacterData

A loaded character file, in integers.

**Header:** `Games/UntitledFighter/Data/include/cse/data/CharacterData.h`

| Function | What it does |
|---|---|
| `bool LoadCharacterFile(const std::string& baseDir, const std::string& relPath, const LoadOptions& options, CharacterData& out, LoadReport& report)` | Reads, validates and converts. The path must stay inside `baseDir` |
| `bool LoadCharacterJson(const std::string& sourceName, const std::string& jsonText, const LoadOptions& options, CharacterData& out, LoadReport& report)` | The same from memory. `sourceName` is used in messages |
| `bool LoadCharacterVariant(const std::string& baseDir, const std::string& baseRelPath, const std::string& variantRelPath, const LoadOptions& options, CharacterData& out, LoadReport& report, std::string* description)` | A base file with a patch applied. `description` is optional |
| `bool SaveCharacterFilePatch(const std::string& baseDir, const std::string& relPath, const CharacterData& character, const LoadOptions& options, LoadReport& report)` | Writes the editable fields back. Validates first and leaves the file alone if that fails |

| `CharacterData` member | Meaning |
|---|---|
| `id`, `name`, `stage` | Identity, and the stage the file was analysed for |
| `walkSpeedSub`, `jumpImpulseSub`, `gravitySub` | Movement. 0 means the kernel's fallback |
| `inputBufferFrames` | 0 means no buffer |
| `crouchHeightSub` | 0 means crouching does not shrink the body |
| `scalingPermille`, `decay` | Combo reductions. Used by the prover, not by the match |
| `resources`, `gapActions`, `moves`, `cancels`, `starters` | The file's lists. Empty `starters` means any move |
| `cancelsFrom`, `moveIndexById` | Lookups. Call `RebuildIndices` after editing the lists |
| `anim3dModel`, `anim3dClips` | The model path, and clip names with lengths |
| `MoveIndex FindMove(std::string_view moveId) const` | `kInvalidMove` if absent |
| `void RebuildIndices()` | Rebuilds the lookups |

`Move` fields:

| Field | Default and meaning |
|---|---|
| `id`, `label` | Unique id, and a display name |
| `startup`, `active`, `recovery` | 0, 1, 0 ticks |
| `hitstun`, `blockstunTicks`, `airHitstunTicks`, `hitstopTicks`, `fallRecoverTicks` | 0 ticks |
| `damageHundredths` | 0 |
| `reachSub`, `pushbackSub`, `cornerPushSub` | `kNoReach`, 0, 0 sub-units |
| `stance`, `blockedAs` | `Any`, `Mid` |
| `priority`, `invincibility` | 0 and empty. Loaded, but not passed to the kernel |
| `airborneFromTick`, `hasHurtboxOverride`, `hurtboxOverride` | Never, false, empty. Loaded, but not passed to the kernel |
| `causesKnockdown` | false |
| `counterHitstunBonus`, `counterDamageBonusHundredths` | 0 |
| `launchVelXSub`, `launchVelYSub`, `onHitReaction` | 0 |
| `effect`, `guard` | Resource amounts |
| `hits`, `hitsProjection`, `motion` | Multi-hit records and motion keys |
| `hasCancelWindow`, `cancelWindowOpen`, `cancelWindowClose` | false, 0, 0 |
| `stateId`, `animId`, `variant` | -1. Provenance |
| `escapeHatchNeeded`, `escapeHatchKind`, `hitConditionProse` | Notes on what the file could not express |
| `anim3dClip` | Clip name. Empty means the move's id |

| Type or constant | Meaning |
|---|---|
| `MoveIndex`, `CancelIndex`, `ResourceIndex` | Index types: 16, 16 and 8 bits |
| `kInvalidMove`, `kNoReach`, `kNeverAirborne` | 0xFFFF, -1, -1 |
| `Stance` | `Any`, `Ground`, `Air`, `Standing`, `Crouching` |
| `constexpr bool StanceIsGrounded(Stance s)` | True for the three ground stances |
| `BlockHeight` | `High`, `Mid`, `Low` |
| `AttackKind`, `AttackKindMask`, `kAllAttackKinds` | Attack kinds, and a bit mask of them |
| `constexpr AttackKindMask AttackKindBit(AttackKind k)` | The mask bit for one kind |
| `Contact` | `Hit`, `Block`, `Whiff`, `Always` |
| `DecayKind` | `None`, `Linear`, `Table` |
| `HitsProjection` | `Single`, `First`, `FirstDamageSummed`. How several hits became one |
| `ResourceDef`, `ResourceAmount` | A resource's limits, and one amount of one resource |
| `HitRecord`, `MotionKey`, `BoxSub`, `InvincibilityWindow` | Parts of a `Move` |
| `Cancel` | `from`, `to`, `delay`, `on`, `effect`, `guard`, `label`, `certain` and notes |
| `GapAction` | Something done between hits: `frames`, `maxUses`, resource and distance changes |
| `Decay` | `kind`, `step`, `floor`, `tablePermille` |
| `ClipLength`, `kReservedCycleNames` | A clip and its frame count, and the 14 body cycles a model must have |
| `LoadOptions` | `expectedResources` (empty skips rule A03), `maxFileBytes` (64 MiB), `contentRoot`, `fileDir` |
| `LoadReport` | `error`, `rule` and `warnings` |

## MatchBuilder

Turns characters into kernel tables and records what was lost.

**Header:** `Games/UntitledFighter/Data/include/cse/data/MatchBuilder.h`

| Symbol | Meaning |
|---|---|
| `bool BuildMatchData(const CharacterData& p0, const BuildOptions& options0, const CharacterData& p1, const BuildOptions& options1, MatchBuild& out)` | Builds both fighters. False if either fails, with the reason in that side's report |
| `bool BuildFighterData(const CharacterData& character, const BuildOptions& options, cse::kernel::FighterData& out, MoveIndexMap& moves, BuildReport& report)` | Builds one |
| `const char* BuildLossDirectionName(BuildLossDirection direction)` | A printable name |
| `kMaxBuildableMoves`, `kMaxBuildableCancels` | 31 and 256 |
| `kDefaultBodyHalfWidthSub`, `kDefaultBodyHeightSub` | 13 px and 60 px, used when `BodySpec` is zero |
| `BodySpec` | `halfWidthSub`, `heightSub` |
| `MoveBinding` | `moveId` and the `button` bits that start it |
| `BuildOptions` | `body` and `bindings` |
| `BuildLossDirection` | `Exact`, `KernelPermits`, `KernelOmits` |
| `BuildLoss` | `field`, `direction`, `count`, `note` |
| `BuildReport` | `error`, `warnings`, `losses`, `lossesThatBite`, `playsAsAnalysed` |
| `MatchBuild` | `data`, and `moves` and `report` for each side |

| `MoveIndexMap` member | Meaning |
|---|---|
| `std::uint16_t Find(std::string_view moveId) const` | Kernel slot, or 0 if absent |
| `std::string_view IdOf(std::uint16_t kernelMoveId) const` | The file's id for a slot |
| `static std::uint16_t KernelMoveIdOf(MoveIndex characterMove)` | File index + 1 |
| `static MoveIndex CharacterMoveOf(std::uint16_t kernelMoveId)` | The reverse |
| `characterId`, `moveCount`, `idByMoveId`, `byId` | The underlying tables |
| `cancelCount`, `fileCancelByEdge` | Which file cancel each kernel edge came from |

## ProverAdapter

Asks whether a character has an endless combo in the corner.

**Header:** `Games/UntitledFighter/Data/include/cse/data/ProverAdapter.h`

| Function | What it does |
|---|---|
| `bool AnalyseCharacter(const CharacterData& character, const ProverOptions& options, ProverResult& out, ProverReport& report)` | Runs the prover for all three openings. False means it could not run, not that the character is unsafe |
| `std::string DescribeVerdict(const CharacterData& character, const ProverResult& result)` | A readable summary of several lines |
| `const char* ProverStatusName(ProverStatus status)` | A printable name |
| `const char* ProverOpeningName(ProverOpening opening)` | A printable name |
| `const char* RankingAbsenceName(RankingAbsence absence)` | A printable name |
| `const char* LossDirectionName(LossDirection direction)` | A printable name |

| Type | Values or fields |
|---|---|
| `ProverStatus` | `Terminating`, `Infinite`, `Unknown` |
| `ProverStage` | `Corner` only |
| `ProverOpening` | `Neutral` 0, `Counter` 1, `Air` 2 |
| `kProverOpeningCount` | 3 |
| `LossDirection` | `Exact`, `Permissive`, `Conservative` |
| `RankingAbsence` | Why there is no resource ranking: `Present`, `NoResources`, `CharacterGainsAResource`, `NothingLoops`, `NoDescendingOrder` |
| `ProjectionLoss` | `field`, `direction`, `count`, `note` |
| `ProverDeadCancel` | `cancel`, `from`, `to`, `advantage`, `startup`, and `shortfall` in frames |
| `ProverOptions` | `expectedResources`, `limit` (200000), `ceilingReplayRounds` (64), `ceilingReplayFrontier` (64) |
| `ProverReport` | `error`, `rule`, `warnings` |

| `ProverResult` field | Meaning |
|---|---|
| `status`, `reason` | The verdict, and one sentence about it |
| `prefix`, `loop` | For `Infinite`: the opening moves and the repeating part |
| `loopEntryKnown` | Whether `prefix` is known |
| `loopHoldsUnderCeilings`, `ceilingReplayRan` | Whether the loop survives resource ceilings, and whether that was checked |
| `maxHits`, `maxFrames`, `maxDamageHundredths` | For `Terminating`: the worst case |
| `deadCancels`, `deadCancelsPreDecay` | Cancels too slow to connect, with and without decay |
| `unreachableMoves` | Moves no combo can contain |
| `rankingOrder`, `hasRanking`, `rankingAbsence` | The resources that run out, in order |
| `usableCancels`, `settlingIndex`, `explored`, `capped`, `spendOnly` | Search statistics. `capped` means the limit was hit |
| `losses`, `soundnessAlarm` | What the model could not carry, and whether that could hide a loop |
| `stage`, `fileStage` | Stage analysed, and the one named in the file |
| `opening`, `openings` | Which opening this is, and one result for each |

## Cancel graph

**Header:** `Games/UntitledFighter/Data/include/cse/data/CancelGraphDot.h`

| Function | What it does |
|---|---|
| `std::string WriteCancelGraphDot(const CharacterData& character, const ProverResult& verdict)` | The cancel graph as Graphviz DOT text, marked with the verdict |

## Character file watch

Notices that a file changed, by polling its time and size.

**Header:** `Games/UntitledFighter/Data/include/cse/data/CharacterFileWatch.h`

| `CharacterFileWatch` method | What it does |
|---|---|
| `bool Bind(const std::string& baseDir, const std::string& relPath, std::string& error)` | Starts watching. The path must stay inside `baseDir` |
| `bool Update(float dt)` | Call every step. True once per change |
| `void SetPollInterval(float seconds)` | Default 0.25 |
| `bool Bound() const` | Whether a file is being watched |

## Authoring telemetry

A local log with one JSON line per prover run.

**Header:** `Games/UntitledFighter/Data/include/cse/data/AuthoringTelemetry.h`

| Symbol | Meaning |
|---|---|
| `ProverRunRecord` | One run: `unixTimeSeconds`, `file`, `character`, `contentHash`, `changedSinceLast`, counts, timings and three verdicts |
| `ProverRunResource` | `name`, `initial`, `floor` |
| `bool AppendProverRun(const std::string& baseDir, const std::string& relPath, const ProverRunRecord& record, std::string& error)` | Adds a line |
| `bool ReadProverRuns(const std::string& baseDir, const std::string& relPath, std::vector<ProverRunRecord>& out, std::int32_t& skippedLines, std::string& error)` | Reads all lines. Damaged ones are skipped and counted |

## Catalogue manifest

**Header:** `Games/UntitledFighter/Data/include/cse/data/CatalogueManifest.h`

| Symbol | Meaning |
|---|---|
| `CatalogueManifest` | `baseFile` and `entries` |
| `CatalogueEntry` | `name`, `variantRel` (empty for the base), `soloBindingMove`, `extraBindings` |
| `CatalogueBinding` | `moveId` and `buttons` |
| `bool LoadCatalogueManifest(const std::string& charactersDir, const std::string& relPath, CatalogueManifest& out, std::string& error)` | Reads `catalogue.json` |

## Versus config

**Header:** `Games/UntitledFighter/Data/include/cse/data/VersusConfig.h`

| Symbol | Meaning |
|---|---|
| `VersusConfig` | `slot` 0, `port` 47011, `peer` `127.0.0.1:47012` |
| `bool ParseVersusConfig(const std::string& jsonText, VersusConfig& out, std::string& error)` | From text |
| `bool LoadVersusConfig(const std::string& contentRoot, const std::string& relPath, VersusConfig& out, std::string& error)` | From a file |
| `bool ApplyVersusOverrides(const std::vector<std::string>& args, VersusConfig& io, std::string& error)` | Applies `--slot`, `--port` and `--peer`. Changes nothing if any is bad |

# Game

## Input sources

**Header:** `Games/UntitledFighter/Game/include/cse/game/InputSource.h`

| `IInputSource` method | What it does |
|---|---|
| `virtual InputSample At(std::uint32_t tick) const = 0` | The input for a tick. Must give the same answer every time |
| `virtual std::uint32_t AuthoredEndTick() const = 0` | First tick with nothing to say, or `kUnboundedTick` |
| `virtual const char* Name() const = 0` | A label for the HUD |
| `bool Exhausted(std::uint32_t tick) const` | True when `At(tick)` is not authored |

| Symbol | Meaning |
|---|---|
| `InputSample` | `input`, and `authored`: false means "no opinion", not "nothing pressed" |
| `ScriptedInputSource` | A fixed list starting at a tick. `Truncated` tells whether it exceeded `kMaxMatchTicks` |
| `LatchedInputSource` | Live input, stored per tick |
| `bool Latch(std::uint32_t tick, cse::kernel::Input in)` | Records the next tick. False if out of order. The past is never rewritten |
| `NextTick`, `FirstTick`, `Reset` | The latch's range, and starting over |
| `FallbackInputSource` | Uses the first source while it is authored, else the second. Borrows both |
| `Active` | Which source answers for a tick, or null |
| `PressAccumulator` | Keeps presses that happen between ticks |
| `void Note(std::uint16_t pressedBits)` | Adds press edges |
| `std::uint16_t Spend(std::uint16_t levelBits)` | Returns held bits plus stored presses, and clears the store |
| `Pending`, `Clear` | Looks at the store, or drops it |
| `kMaxMatchTicks` | 216000, one hour |
| `kUnboundedTick` | 0xFFFFFFFF |

## FightSession

Runs one match.

**Header:** `Games/UntitledFighter/Game/include/cse/game/FightSession.h`

| `FightSession` method | What it does |
|---|---|
| `bool Begin(const FightSetup& setup, std::string& error)` | Resets to tick 0. Borrows `setup.data`, which must outlive the session |
| `bool Started() const` | Whether `Begin` has succeeded |
| `void Tick()` | One tick from the input sources. A missing source means no input |
| `void Tick(const cse::kernel::InputPair& inputs)` | One tick with given inputs. Used online |
| `const cse::kernel::GameState& State() const` | The current state |
| `const cse::kernel::MatchData& Data() const` | The move tables |
| `std::uint32_t CurrentTick() const` | The tick about to run |
| `std::uint32_t HighWaterTick() const` | The highest tick reached. Not lowered by `Restore` |
| `std::uint32_t Checksum() const` | Hash of the state |
| `void Snapshot(cse::kernel::GameState& out) const` | Copies the state out |
| `void Restore(const cse::kernel::GameState& in)` | Copies a state in. Observers are not told |
| `void SetInputSource(int player, const IInputSource* source)` | Borrowed. Null clears it |
| `const IInputSource* InputSourceFor(int player) const` | The current source |
| `bool AddObserver(ITickObserver* observer)` | Borrowed. False if null, already added, or full |
| `bool RemoveObserver(ITickObserver* observer)` | False if it was not there |
| `void ClearObservers()` | Removes all |
| `int ObserverCount() const` | How many are attached |

| Symbol | Meaning |
|---|---|
| `MatchStart` | `seed` and `startPosX` for two players |
| `FightSetup` | `start` and a borrowed `data` pointer |
| `bool ValidateSetup(const FightSetup& setup, std::string& error)` | The checks `Begin` makes |
| `ITickObserver` | Implement `OnTick`. Must not call back into the session |
| `TickView` | `tick`, `inputs`, `state`, `data`, and `resimulated` for replayed ticks |
| `kMaxTickObservers` | 8 |
| `DemonstrationRequest` | A state, moves to perform, `loopStart`, `turns` and `maxTicks` (600) |
| `Demonstration` | The `inputs` found, `complete`, and where it stalled if not |
| `bool BuildDemonstration(const DemonstrationRequest& request, Demonstration& out)` | Rehearses a combo on a private copy of the state |

```cpp
#include "cse/game/FightSession.h"
#include "cse/game/Replay.h"
using namespace cse::game;

FightSetup setup;
setup.data = &match.data;              // a cse::data::MatchBuild you keep alive

FightSession fight;
std::string error;
if (!fight.Begin(setup, error)) return report(error);

ReplayRecorder recorder;
recorder.Begin(setup.start, HashMatchData(match.data), "fighter_a", "fighter_a", error);
fight.AddObserver(&recorder);

LatchedInputSource pad;
fight.SetInputSource(0, &pad);
for (int i = 0; i < 300; ++i) {
    pad.Latch(fight.CurrentTick(), readPad());
    fight.Tick();
}
recorder.Write(outputDir, "match.csrp", error);
```

## Replay

**Header:** `Games/UntitledFighter/Game/include/cse/game/Replay.h`

| Function | What it does |
|---|---|
| `bool ReadReplayFile(const std::string& baseDir, const std::string& relPath, const ReplayReadOptions& options, ReplayData& out, ReplayReport& report)` | Reads and checks a file |
| `bool DecodeReplay(std::string_view sourceName, const std::uint8_t* bytes, std::size_t byteCount, const ReplayReadOptions& options, ReplayData& out, ReplayReport& report)` | The same from memory |
| `bool ReplayMatchesData(const ReplayData& replay, const cse::kernel::MatchData& data, std::string& error)` | Whether it was recorded with these tables |
| `std::uint32_t HashMatchData(const cse::kernel::MatchData& data)` | The hash stored in a replay and sent in the handshake |
| `const char* ReplayRefusalName(ReplayRefusal refusal)` | A printable name |

| Symbol | Meaning |
|---|---|
| `ReplayData` | `version`, `matchDataHash`, `characterId`, `start`, `inputs`, `checkpoints`, `checkpointInterval`, `TickCount` |
| `ReplayCheckpoint` | `tick` and `checksum` |
| `ReplayRefusal` | `None`, `PathRefused`, `Unreadable`, `NotAReplay`, `Version`, `StateLayout`, `CharacterChanged`, `Malformed`, `TooLarge` |
| `ReplayReport` | `error`, `refusal`, `warnings` |
| `ReplayReadOptions` | `maxFileBytes` (8 MiB), `maxTicks`, `expectedMatchDataHash` (0 skips the check with a warning) |
| `ReplayRecorder` | Observer that records. `Begin`, `Recording`, `TickCount`, `Error`, `Encode`, `Write` |
| `ReplayRecorderOptions` | `checkpointInterval` (60), `maxTicks` |
| `ReplayInputSource` | Plays one player's inputs. Borrows the `ReplayData` |
| `ReplayVerifier` | Observer that compares checkpoints. `Result`, `CheckpointsCompared`, `CheckpointsAgreed`, `ShouldStop`, `Reset` |
| `ReplayDivergence` | `diverged`, `tick`, `previousAgreeingTick`, both checksums, and any input mismatch |
| `kReplayMagic`, `kReplayVersion` | `CSRP`, 1 |
| `kReplayHeaderBytes`, `kReplayRunBytes`, `kReplayCheckpointBytes`, `kReplayCharacterIdBytes` | 104, 6, 8, 32 |
| `kDefaultCheckpointInterval` | 60 ticks |

## ComboWatcher

Follows the current combo in a live match and compares it with the prover's loop.

**Header:** `Games/UntitledFighter/Game/include/cse/game/ComboWatcher.h`

| Symbol | Meaning |
|---|---|
| `ComboWatcher` | Built from an attacker slot, a borrowed `MoveIndexMap` and a borrowed `ProverResult` |
| `void OnTick(const TickView& view)` | The observer call |
| `const ComboReport& Current() const` | The combo in progress |
| `const ComboReport& Previous() const` | The last finished one |
| `std::int32_t CompletedCombos() const` | Finished combos since `Reset` |
| `bool Stale() const` | True after a rollback. Reports nothing more until `Reset` |
| `std::string Describe() const` | A readable summary |
| `ComboReport` | `hits`, `damage`, `sequence`, `edges`, `gapTicks`, loop counters and witness flags |
| `TrueCombo` | Method of `ComboReport`: hits landed and the defender was never free |
| `PerformedEdge` | One move-to-move step, whether it was a `cancel`, and whether the prover called it `dead` |
| `kMaxComboSequence`, `kMaxCycleLength` | 256 and 32 |

## WitnessCursor

Turns a list of moves into button presses, waiting for each move to start before asking for the next.

**Header:** `Games/UntitledFighter/Game/include/cse/game/WitnessCursor.h`

| Symbol | Meaning |
|---|---|
| `static WitnessCursor FromSlots(const std::vector<std::uint16_t>& slots, std::size_t loopStart, const cse::kernel::FighterData& data)` | From kernel slots |
| `static WitnessCursor FromIds(const std::vector<std::string>& ids, std::size_t loopStart, const cse::data::MoveIndexMap& map, const cse::kernel::FighterData& data)` | From move ids |
| `bool Usable(std::string& why) const` | False if a move has no button |
| `std::uint16_t Bits(const State& s) const` | Buttons to hold this tick |
| `StepResult Step(const State& s, std::uint16_t moveId, std::uint16_t moveFrame) const` | The next cursor state, given what the fighter did |
| `StanceHold` | Direction bits needed for a move's stance |
| `LoopStart`, `LoopLength`, `Slots`, `size`, `empty` | The sequence |
| `IsMacro`, `MacroTickCount` | Whether an entry is a walk or wait, and for how many ticks |
| `kMacroBase`, `kMacroWalkLeft`, `kMacroWalkRight`, `kMacroWait` | Codes for walks and waits |
| `kRepressAfter` | 2 stalled ticks before pressing again |
| `WitnessDriver` | A cursor plus its own state: `Bits`, then `Observe` |

## ComboSearch

**Header:** `Games/UntitledFighter/Game/include/cse/game/ComboSearch.h`

| Symbol | Meaning |
|---|---|
| `ComboSearchResult RunComboSearch(const ComboSearchRequest& request)` | Searches by playing the kernel. Same request, same result |
| `ComboVerdict` | `Unresolved` (budget spent), `Terminating`, `Infinite` |
| `ComboSearchRequest` | `data`, `from`, `attackerSlot`, `maxTicks` (20,000,000), `maxNodes` (200,000), `maxMacroTicks` (120) |
| `ComboSearchResult` | `verdict`, `witness`, `loopStart`, `maxHits`, `longestString`, `ticksUsed`, `nodesExpanded`, `note` |

## Catalogue

**Header:** `Games/UntitledFighter/Game/include/cse/game/Catalogue.h`

| Symbol | Meaning |
|---|---|
| `bool CookCatalogue(const std::string& charactersDir, const std::string& manifestRel, const std::string& outDir, CatalogueReport& report)` | Writes a verified replay and a graph per entry, plus `catalogue.txt` |
| `cse::data::BuildOptions CatalogueNormalBindings(const cse::data::CharacterData& character)` | The button table every entry starts from |
| `CookedEntry` | `proverStatus`, `searchVerdict`, `verdictsAgree`, `maxHits`, `replayRel`, `dotRel`, `error` |
| `CatalogueReport` | `entries`, `error`, and `ok` |

## PoseSelect

**Header:** `Games/UntitledFighter/Game/include/cse/game/PoseSelect.h`

| Symbol | Meaning |
|---|---|
| `PoseRequest SelectPose(const cse::kernel::MatchData& data, const cse::kernel::GameState& state, std::uint8_t slot)` | The pose for one fighter. Not visible if the slot is unused |
| `const char* PoseKindName(PoseKind kind)` | Matches the reserved cycle names |
| `PoseKind` | `None`, `Move`, `Idle`, `WalkFwd`, `WalkBack`, `CrouchIdle`, `CrouchWalk`, `JumpRise`, `JumpFall`, `HitstunStand`, `HitstunAir`, `BlockstunStand`, `BlockstunCrouch`, `Knockdown`, `Ko`, `Win` |
| `kPoseKindCount` | 16 |
| `PoseRequest` | `tick`, `posXSub`, `posYSub`, `moveSlot`, `frame`, `remaining`, `kind`, `mirror`, `visible` |

## Desync

**Header:** `Games/UntitledFighter/Game/include/cse/game/Desync.h`

| Symbol | Meaning |
|---|---|
| `bool FirstDivergence(const cse::kernel::GameState& local, const cse::kernel::GameState& remote, Divergence* out)` | Finds the first field that differs. False if none does |
| `std::string DesyncArtifactJson(std::uint32_t reportedFrame, std::uint32_t localChecksum, std::uint32_t remoteChecksum, int remotePlayer, const Divergence* divergenceOrNull)` | The report text |
| `bool WriteDesyncArtifact(const std::string& path, const std::string& json, std::string* error)` | Writes it, creating folders |
| `Divergence` | `found`, `tick`, `field`, `offset`, `width`, `local`, `remote` |
| `StateHistory` | A ring of recent states. `Push`, and `Find`, which returns null if the tick is gone |
| `kCapacity` | 128 ticks |

# Presentation

## Cycle frames

**Header:** `Games/UntitledFighter/Presentation/include/cse/presentation/CycleFrame.h`

| Function | What it does |
|---|---|
| `std::int64_t FloorDiv(std::int64_t a, std::int64_t b)` | Division rounding down |
| `std::uint32_t CycleFrame(std::int64_t phase, std::uint32_t n)` | A phase wrapped into `n` frames, correct for negative phases |
| `std::uint32_t WalkCycleFrame(std::int32_t posXSub, std::int32_t strideSub, std::uint32_t n)` | A walk frame from position |

## Fighter clips

**Header:** `Games/UntitledFighter/Presentation/include/cse/presentation/FighterClips.h`

| Symbol | Meaning |
|---|---|
| `FighterClips` | Maps poses and moves to animation clips |
| `void Rebuild(const cse::data::CharacterData& character, const std::vector<MoveSlot>& slots)` | Call after loading a character |
| `const ClipRef* Find(cse::game::PoseKind kind, std::uint16_t moveSlot) const` | Null if there is no clip |
| `Empty`, `MoveClipCount` | Whether anything is mapped, and how many moves are |
| `ClipRef` | `name` and `frames` |
| `MoveSlot` | A kernel `slot` and its move `id` |

## Fight presentation

From a state to transforms and a camera. Pure functions, floating point allowed.

**Header:** `Games/UntitledFighter/Presentation/include/cse/presentation/FightPresentation.h`

| Function | What it does |
|---|---|
| `FrameComposition ComposeFrame(const cse::kernel::MatchData& data, const cse::kernel::GameState& state, const FighterClips& clips, const FightLook& look, std::int32_t stageHalfWidthSub, float previousCentrePx, int viewportW, int viewportH)` | Everything needed to draw one frame |
| `CameraFraming FightCameraFraming(const cse::kernel::GameState& state, std::int32_t stageHalfWidthSub, float previousCentrePx)` | The camera's centre. Pass the previous centre for the scroll margin |
| `std::uint32_t ClipFrameFor(const cse::game::PoseRequest& request, const ClipRef& clip, std::int32_t walkSpeedSub)` | Which frame of the clip to show |
| `bool ParseFightLook(const std::string& jsonText, FightLook& out, std::string& error)` | Reads `fight_look.json` |
| `bool FightLookIsConsistent(const FightLook& look, std::string* why)` | Checks depths against the clip planes |
| `glm::mat4 SceneCameraProjection(const CameraFrame& cam, int viewportW, int viewportH)` | The 3D camera's projection |
| `glm::mat4 SceneCameraView(const CameraFrame& cam)` | The 3D camera's view |
| `glm::mat4 OverlayProjection(const CameraFraming& framing, int viewportW, int viewportH)` | The 2D overlay's projection |
| `glm::mat4 OverlayView(const CameraFraming& framing)` | The 2D overlay's view |
| `inline float WorldPx(std::int32_t subUnits)` | Sub-units to pixels |
| `OverlayMode NextOverlayMode(OverlayMode mode)` | The next one in the cycle |
| `const char* OverlayModeName(OverlayMode mode)` | A printable name |
| `OverlayLook OverlayLookFor(OverlayMode mode, bool modelOnScreen)` | What to draw. Boxes stay visible when there is no model |

| Symbol | Meaning |
|---|---|
| `FrameComposition` | `fighter` for each slot, and `camera` |
| `FighterFrame` | `visible`, `kind`, `clip`, `frame`, `position`, `yawDeg`, `model`, `tint`, `z`, `toon` |
| `CameraFrame` | `framing`, `position`, `orthoHalfHeight`, `nearClip`, `farClip`, `priority` |
| `CameraFraming` | `centreX`, `heightPx`, `halfWidthPx` |
| `FightLook` | Sun, exposure, outline, IBL, camera and shadow distances, tint and depth per slot |
| `OverlayMode` | `BoxesOverMesh`, `BoxesOverTranslucentMesh`, `MeshOnly` |
| `OverlayLook` | `drawBoxes`, `meshOpacity`, `drawRuler` |
| `kDefaultOverlayMode`, `kTranslucentMeshOpacity` | `BoxesOverMesh`, 0.35 |
| `kViewHalfWidthPx`, `kCameraMarginPx`, `kCameraHeightPx` | 200, 34, 42 |

# Modes

These use the engine. `Draw` calls and entity creation belong on the main thread with the GL context current.

## UntitledFighterMode

The title's `IGameMode`.

**Header:** `Games/UntitledFighter/Modes/src/UntitledFighterMode.h`

| Method | What it does |
|---|---|
| `explicit UntitledFighterMode(ModeIntent intent)` | Defaults to `Training` |
| `bool Enter(const MyCoreEngine::GameModeContext& ctx, std::string& error)` | Loads and starts. Returns true even when the character is broken, so the error can be shown |
| `void Exit()` | Releases everything. Safe after a failed `Enter` |
| `void FixedTick(float dt)` | One fixed step. May run no simulation tick, one, or several online |
| `void Update(float dt)` | Once per frame |
| `void Draw(MyCoreEngine::Renderer2D& r2d, int widthPx, int heightPx, float dt)` | Boxes and HUD |
| `ModeIntent Mode() const` | `Training`, `Replay` or `Versus` |
| `bool AttachSession(cse::net::ISession* session, int padSlot, std::uint8_t localSlots, std::string& error)` | Plays on a session you own. Restarts at tick 0 |
| `void DetachSession()` | Stops using it. Does not destroy it |
| `SessionLive`, `Driver`, `InLobby` | Online status |
| `SetTransport`, `SetCommandLine`, `SetPeerAddress`, `SetDisconnectTimeoutMs`, `SetArtifactDirectory`, `SetInputMap` | Overrides, mostly for tests. Set before `Enter` |
| `MatchReady`, `SetupError`, `Fatal` | Whether a match is running, and why not |
| `CurrentTick`, `State`, `Paused`, `PendingSteps`, `SlowDivisor` | The match now |
| `ReplayOver`, `ReplayVerdict` | Replay progress. The verdict is null outside replay mode |
| `LastDesync`, `StateAtDesync` | The last desync. The state is null if it was not kept |
| `static cse::data::BuildOptions MatchBuildOptions()` | The button table |
| `FightHudModel HudModel() const` | What the HUD will draw |

## Session driver

Carries out an `ISession`'s events on a `FightSession`.

**Header:** `Games/UntitledFighter/Modes/src/SessionDriver.h`

| Symbol | Meaning |
|---|---|
| `static cse::net::SessionConfig WireConfig(int playerCount)` | The settings a session must be created with |
| `void Bind(cse::net::ISession* session, cse::game::FightSession* fight, std::uint8_t localSlots, int padSlot)` | Borrows both. `localSlots` is a bit mask |
| `Unbind`, `Bound` | Lets go, and whether anything is bound |
| `bool AcceptsInput() const` | False if input for this frame was already given |
| `void Offer(int slot, cse::kernel::Input in)` | Gives one player's input |
| `int Pump()` | Runs the session's events. Returns ticks run, which may be 0 |
| `int Frame(cse::kernel::Input pad)` | Offers for every local slot, then pumps |
| `CurrentFrame`, `Counts`, `Fatal` | Progress, statistics, and an error that stops the match |
| `WireInput` | The 2 bytes sent per player |
| `DriverCounts` | `framesPumped`, `offers`, `advances`, `ticksRun`, `rollbackTicks`, `saves`, `loads` |

## Fight HUD

**Header:** `Games/UntitledFighter/Modes/src/FightHud.h`

| Symbol | Meaning |
|---|---|
| `void DrawFightHud(MyCoreEngine::Renderer2D& r2d, const MyCoreEngine::Font& font, int widthPx, int heightPx, const FightHudModel& model)` | Draws inside an open screen batch |
| `FightHudModel` | Everything the HUD reads. Pointers are borrowed for the call, and null hides that part |
| `Actionable TicksUntilActionable(const cse::kernel::FighterData& data, const cse::kernel::Fighter& fighter)` | When this fighter can next act, and by which route |
| `Advantage FrameAdvantage(const cse::kernel::MatchData& data, const cse::kernel::GameState& state, int attackerSlot)` | Ticks the attacker gains, from the live state. Not `known` if the defender is not in stun |
| `Actionable` | `ticks`, `route`, `cancelTo` |
| `ActRoute` | `Free`, `Stun`, `Recovery`, `Cancel` |
| `Advantage` | `known`, `ticks`, and both sides' numbers |
| `LatchedAdvantage` | The value kept from the last hit |
| `BindingRow` | One line of the button list |

## Fight view

**Header:** `Games/UntitledFighter/Modes/src/FightView.h`

| Symbol | Meaning |
|---|---|
| `void DrawFightWorld(MyCoreEngine::Renderer2D& r2d, const cse::kernel::GameState& state, const cse::kernel::MatchData& data, std::int32_t stageHalfWidthSub, bool boxesOnly, bool drawBoxes)` | Draws bodies and boxes inside an open world batch |
| `MyCoreEngine::Camera2D FightCamera(const cse::kernel::GameState& state, int viewportW, int viewportH, std::int32_t stageHalfWidthSub, float previousCentrePx)` | The 2D camera |
| `Phase PhaseOf(const cse::kernel::MatchData& data, const cse::kernel::GameState& state, std::uint8_t slot)` | What a fighter is doing |
| `Phase` | `Idle`, `Startup`, `Active`, `Spent`, `Recovery`, `Hitstun`, `Knockdown` |
| `PhaseName`, `PhaseColour`, `SlotColour` | Labels and colours |
| `bool WindowHasConnected(const cse::kernel::Fighter& f)` | Whether the current move has touched anyone |
| `std::int32_t ProbeStageHalfWidthSub()` | Measures the stage limit by running the kernel |

## Fight scene

Engine entities for the 3D fighters.

**Header:** `Games/UntitledFighter/Modes/src/FightScene.h`

| Symbol | Meaning |
|---|---|
| `bool Create(MyCoreEngine::Scene& scene, const std::shared_ptr<MyCoreEngine::Model>& model, const cse::presentation::FightLook& look, std::string& error)` | Method of `FightScene`. Spawns fighters and a camera |
| `void Apply(MyCoreEngine::Scene& scene, const cse::presentation::FrameComposition& frame)` | Writes poses and transforms |
| `void Destroy(MyCoreEngine::Scene& scene)` | Removes the entities |
| `bool Valid(const MyCoreEngine::Scene& scene) const` | False if a scene change deleted them |
| `Active`, `SetOpacity`, `CameraEntity`, `FighterEntity`, `ModelHandle` | State and access |
| `LookSnapshot ApplyFightLook(MyCoreEngine::Scene& scene, MyCoreEngine::Renderer* renderer, const cse::presentation::FightLook& look)` | Applies the look and returns the old settings |
| `void RestoreLook(MyCoreEngine::Scene& scene, MyCoreEngine::Renderer* renderer, const LookSnapshot& snapshot)` | Puts them back |
| `CreateFightCamera`, `FightCameraPriorityFor` | The camera entity, and a priority above any in the scene |
| `FillPalette` | Samples a clip frame into a `SkinnedPose` |

# Editor panels

These draw with ImGui, on the main thread, during the editor's frame.

## Combo Prover panel

**Header:** `Games/UntitledFighter/Editor/src/ComboProverPanel.h`

| Symbol | Meaning |
|---|---|
| `ComboProverActions Draw(const cse::data::CharacterData* character, bool* pOpen)` | Analyses `character`, or a file of its own if null |
| `void SetContentRoot(std::string baseDir)` | Where its own files load from |
| `void SetExpectedResources(std::vector<std::string> names)` | Turns on rule A03. The editor does not call it |
| `const cse::data::CharacterData* loadedCharacter() const` | Its own loaded character, or null |
| `ComboProverActions` | `jumpToMoveId`: the move the user clicked |

## Fighter Studio panel

**Header:** `Games/UntitledFighter/Editor/src/FighterStudioPanel.h`

| Symbol | Meaning |
|---|---|
| `void Draw(const editor::PanelContext& ctx, FighterAuthoringSession& session, bool* pOpen)` | Method of `FighterStudioPanel`. Draws the panel and fills the preview requests |
| `FighterAuthoringSession` | The character being edited, shared by both panels |
| `bool LoadFromDisk(const std::string& root, const std::string& newRelPath)` | Keeps the old character if loading fails |
| `bool SaveToDisk()` | Writes through `SaveCharacterFilePatch` |
| `dirty`, `selectedMoveId`, `pendingJumpMoveId`, `statusMessage`, `statusIsError` | Session state shown in the UI |

## Studio maths

Box and frame arithmetic with no ImGui, so tests can use it.

**Header:** `Games/UntitledFighter/Editor/src/FighterStudioMath.h`

| Symbol | Meaning |
|---|---|
| `EvaluateFrameBoxes` | Every box for one frame of a move, for both fighters |
| `FrameBoxSnapshot` | The result: `phase`, boxes, `gapSub`, `wouldConnect`, `inCancelWindow`, `isInvincible` |
| `FramePhase ClassifyFrame(const cse::data::Move& m, std::int32_t frame0)` | Startup, active or recovery, from frame 0 |
| `std::int32_t MoveTotalFrames(const cse::data::Move& m)` | At least 1 |
| `std::int32_t MoveOnHitAdvantage(const cse::data::Move& m)` | Hitstun minus (active + recovery - 1), the character file's convention |
| `std::int32_t MoveOnBlockAdvantage(const cse::data::Move& m)` | The same with blockstun |
| `SubBox`, `BoxesOverlap`, `PlaceLocalBox` | Box helpers. Facing here is a sign, unlike the kernel's 0 and 1 |
| `kSubPerPx`, `SubToWorldPx` | Unit conversion |

The panels are registered by `Games/UntitledFighter/Editor/src/UntitledFighterPanels.cpp` through the editor's own seam, described in [Editor extension API](API-Editor.md).
