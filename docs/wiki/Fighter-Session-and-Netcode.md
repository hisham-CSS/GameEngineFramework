# Fighter: session and netcode

Verified: 2026-12-21 @ 5a3a55d

This page covers how a match is driven one tick at a time: where inputs come from, how matches are recorded and replayed, and how two machines play together over rollback. The match loop is in `Games/UntitledFighter/Game/`. The networking is in `Net/`, which knows nothing about fighting games.

## The whole picture

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    subgraph Local["Local play"]
        Pad["Pad or keyboard"] --> Acc["PressAccumulator"]
        Acc --> Latch["LatchedInputSource"]
        Script["ScriptedInputSource"] --> Src["Inputs for tick N"]
        Rep["ReplayInputSource"] --> Src
        Latch --> Src
    end
    subgraph Online["Online play"]
        Acc --> Drv["SessionDriver"]
        Drv <--> Ses["ISession over GekkoNet"]
        Ses <--> Wire["ITransport: UDP or loopback"]
    end
    Src --> FS["FightSession::Tick()"]
    Drv -->|"Tick, Snapshot, Restore"| FS
    FS --> Obs["Observers: recorder,<br/>verifier, combo watcher,<br/>history"]
```

`FightSession` is the same object in both cases. Online, the session decides which ticks run. Offline, the mode does.

## Where the code is

| File | Role |
|---|---|
| `Games/UntitledFighter/Game/src/FightSession.cpp` | Owns the `GameState`, runs ticks, notifies observers |
| `Games/UntitledFighter/Game/src/InputSource.cpp` | Input sources |
| `Games/UntitledFighter/Game/src/Replay.cpp` | Recording, reading and verifying replays |
| `Games/UntitledFighter/Game/src/Desync.cpp` | Finds the first field two states disagree on |
| `Games/UntitledFighter/Modes/src/SessionDriver.cpp` | Connects an `ISession` to a `FightSession` |
| `Net/include/cse/net/ISession.h` | The rollback seam |
| `Net/src/GekkoSession.cpp` | The only file that includes GekkoNet |
| `Net/src/Handshake.cpp` | Checks that both sides run the same game |
| `Net/src/UdpTransport.cpp`, `Net/src/LoopbackTransport.cpp` | Real and in-memory networks |
| `Net/src/BlobExchange.cpp` | Swaps full states after a desync |

## FightSession

`FightSession` holds one `GameState` and borrows one `MatchData`. Each call to `Tick` reads the inputs, calls the kernel once, then tells each observer.

```mermaid
sequenceDiagram
    participant M as Mode
    participant F as FightSession
    participant S as Input sources
    participant K as Simulate
    participant O as Observers
    M->>F: Tick()
    F->>S: At(tick) for each player
    S-->>F: input bits
    F->>K: state, inputs, match data
    K-->>F: next state
    F->>O: OnTick(view), in the order they were added
```

Observers must not call back into the session. Up to 8 can be attached (`kMaxTickObservers`).

The session remembers the highest tick it has reached. If a rollback replays an earlier tick, `TickView::resimulated` is true. Each observer handles that in its own way: the replay recorder overwrites the old inputs, and `ComboWatcher` stops reporting, because its history describes a timeline that no longer exists.

## Input sources

An input source answers one question: what were the inputs on tick N? The answer must not change when asked twice, because a rollback will ask again.

| Source | Answers with |
|---|---|
| `LatchedInputSource` | What the pad held when that tick was first run |
| `ScriptedInputSource` | A fixed list, used for demonstrations |
| `ReplayInputSource` | One player's column of a replay |
| `FallbackInputSource` | The first source while it has something to say, then the second |

A sample carries an `authored` flag. "Nothing pressed" and "no opinion" are different answers, and `FallbackInputSource` depends on the difference.

### Presses between ticks

The screen can refresh faster than the simulation. A tap that starts and ends between two ticks would be missed. `PressAccumulator` collects every press edge as it happens, and the next tick spends them once.

```mermaid
sequenceDiagram
    participant P as Player
    participant A as PressAccumulator
    participant T as Fixed tick
    P->>A: LP goes down, Note(LP)
    P->>A: LP goes up
    T->>A: Spend(held buttons, now none)
    A-->>T: LP
    Note over T: the tap reaches the simulation
    T->>A: Spend on the next tick
    A-->>T: nothing
```

## Replays

A replay stores inputs, not positions. Playing it back means simulating again, which is only right if the game is deterministic. So the file also stores checksums to prove it.

| Part | Size | Contents |
|---|---|---|
| Header | 104 bytes | Magic `CSRP`, version, size of `GameState`, hash of the move tables, seed, start positions, counts, both character ids |
| Runs | 6 bytes each | Both players' input bits and how many ticks they lasted |
| Checkpoints | 8 bytes each | A tick and the state checksum after it. Every 60 ticks by default |

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 1000}}}%%
flowchart TD
    R["ReadReplayFile"] --> V{"Magic, version, state<br/>size, table hash, sizes"}
    V -->|"any mismatch"| X["Refused, with a<br/>ReplayRefusal reason"]
    V -->|ok| B["FightSession::Begin<br/>with the stored start"]
    B --> T["Tick from two<br/>ReplayInputSource<br/>objects"]
    T --> C{"Checkpoint on this tick?"}
    C -->|no| T
    C -->|"yes, equal"| T
    C -->|"yes, different"| D["ReplayDivergence: this<br/>tick, and the last one<br/>that agreed"]
```

The table hash means a replay refuses to play after its character is edited. A refused replay is better than a match that quietly plays differently. The shipped example is `Games/UntitledFighter/Assets/UntitledFighter/Replays/base.csrp`.

## Rollback online

Each machine runs its own copy of the match. It plays its own input after a short delay and guesses the opponent's. When the real input arrives and the guess was wrong, it restores an old state and runs the missed ticks again.

`ISession` hides the rollback library behind three kinds of event. The game never decides when to save or load. It obeys.

```mermaid
sequenceDiagram
    participant D as SessionDriver
    participant S as ISession
    participant F as FightSession
    D->>S: AddLocalInput(player, bits)
    D->>S: Update()
    S-->>D: a list of events
    loop each event, in order
        alt Save
            D->>F: Snapshot, copy into the session's buffer
        else Load
            D->>F: Restore from the session's buffer
        else Advance
            D->>F: Tick(inputs in the event)
        end
    end
```

One `Update` may contain no ticks, one, or several. All three are normal. A mode must never skip an `Advance` or add one of its own.

| Setting | Value in a match | Where |
|---|---|---|
| Frames it may predict ahead | 8 | `SessionDriver::WireConfig` |
| Local input delay | 2 frames | `goLive_` in `Games/UntitledFighter/Modes/src/UntitledFighterMode.cpp` |
| Input size on the wire | 2 bytes per player | `WireInput` |
| Snapshot size | `sizeof(GameState)` | `SessionDriver::WireConfig` |
| Peer timeout | 5000 ms | `SetDisconnectTimeoutMs` |

### Session kinds

| Factory | Use |
|---|---|
| `CreateGekkoOnlineSession` | Two machines over an `ITransport` |
| `CreateGekkoStressSession` | One machine that rolls back constantly, to test determinism |
| `CreateGekkoLocalSession` | One machine, no rollback |

At most four online sessions exist per process, because the bridge to GekkoNet's C callbacks uses four fixed slots.

### Transports

`ITransport` is two functions: `Send` and `Receive`. `UdpTransport` is a non-blocking IPv4 socket. `LoopbackNetwork` connects endpoints in memory and can add latency and drop packets, so tests can create a bad network on purpose. Why UDP with no relay or lobby server: [ADR-021](../adr/ADR-021-transport.md).

## The handshake

Two copies with different characters would drift apart at once. So before any session exists, each side sends an offer and compares.

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Waiting
    Waiting --> Agreed : their offer matches ours
    Waiting --> Refused : something differs
    Agreed --> [*]
    Refused --> [*]
```

They compare, in this order: protocol version, player count, state size, input size, seed, hash of the move tables, and slots. The first difference is named in `HandshakeResult::reason`.

`Handshake` is itself an `ITransport`. Once both sides agree, the session is created on top of it. That way a session packet that arrived early is queued and not lost, and late handshake packets do not reach the session.

## Versus: from the menu to a match

```mermaid
%%{init: {"state": {"wrappingWidth": 1000}}}%%
stateDiagram-v2
    [*] --> Handshaking : config read, port bound
    [*] --> Ended : config or bind failed
    Handshaking --> Live : agreed
    Handshaking --> Ended : refused, or 30<br/>seconds of silence
    Live --> Ended : peer lost
    Live --> Exchanging : states disagree
    Live --> Ended : states disagree, but<br/>too old to compare
    Exchanging --> Ended : report written
```

There is no matchmaking. Each side needs the other's address, from `Games/UntitledFighter/Assets/UntitledFighter/versus.json` or from the command line, which wins:

```
PlayerDebug.exe --slot 0 --port 47011 --peer 127.0.0.1:47012
PlayerDebug.exe --slot 1 --port 47012 --peer 127.0.0.1:47011
```

Then pick VERSUS in both windows. Addresses must be IPv4 numbers with a port, not host names.

## When two peers disagree

The session compares checksums as it goes. A mismatch means the simulations have split, and playing on is pointless. The mode turns it into a report a developer can use:

```mermaid
sequenceDiagram
    participant A as Peer A
    participant B as Peer B
    Note over A,B: checksums for one frame differ
    A->>A: find that frame's state in StateHistory
    B->>B: find that frame's state in StateHistory
    A->>B: BlobExchange: my 728 bytes
    B->>A: BlobExchange: my 728 bytes
    A->>A: FirstDivergence
    B->>B: FirstDivergence
    Note over A,B: each writes desync_slotN.json
```

`FirstDivergence` walks `StateReflection.h` and names the first field that differs, such as `p[1].hitstun`, with both values. `StateHistory` keeps 128 ticks. If the frame is older, or the peer never answers, the report is written without the field.

## Example: a local rollback test

```cpp
#include "cse/net/ISession.h"
#include "SessionDriver.h"

using namespace untitledfighter;

cse::net::SessionConfig cfg = SessionDriver::WireConfig(2);
cse::net::ISession* session = cse::net::CreateGekkoStressSession(cfg);

SessionDriver driver;
driver.Bind(session, &fight, 0b11, 0);   // both slots local, the pad is player 0
for (int i = 0; i < 600; ++i)
    driver.Frame(cse::kernel::Input{ cse::kernel::kInputRight });

driver.Unbind();
cse::net::DestroySession(session);
```

`fight` is a `FightSession` on which `Begin` has succeeded.

## Limits and gotchas

- Hold one input per player per session frame. Check `AcceptsInput()` before spending presses, or a tap offered twice is lost.
- Pause, single step and slow motion are ignored while a session is live. The session owns time.
- `UdpTransport` has no encryption and no authentication, and it listens on every network interface.
- `FightSession::Begin` keeps a pointer to `MatchData`. It must outlive the session.
- A versus match does not hot-reload characters.
- In `ComboWatcher`, a rollback sets `Stale()`. An online match therefore stops reporting combos once a rollback has replayed ticks the watcher had already judged.
- `ReplayReadOptions::expectedMatchDataHash` left at 0 skips the character check and only adds a warning.

## Changing this system

| Change | Tests |
|---|---|
| Session events or GekkoNet | `test_session`, `test_session_driver` |
| Handshake fields | `test_handshake`. Raise `kHandshakeProtocol` |
| Replay format | `test_game_core`, `test_catalogue`. Raise `kReplayVersion` |
| Desync reports | `test_desync` |
| The versus lobby | `test_fight_mode`, `test_online_two_peers` |

Keep these true:

- GekkoNet stays inside `Net/src/GekkoSession.cpp`.
- `Net/` never mentions a fighter, a move or a hitbox.
- Every field the simulation reads is in `GameState`, or a rollback will not restore it.
- Inputs for a tick never change once the tick has run locally.

## Related pages

- [Net API](API-Net.md), [Fighter API](API-Fighter.md), [Kernel](Fighter-Kernel.md)
- Rules: [DETERMINISM.md](../DETERMINISM.md)
- Decisions: [ADR-021](../adr/ADR-021-transport.md), [ADR-022](../adr/ADR-022-versus-one-mode-three-sources.md)
