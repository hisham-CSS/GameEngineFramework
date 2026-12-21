# API: Net

Verified: 2026-12-21 @ 5a3a55d

The headers of `Net/include/cse/net/`, library `CseNet`, namespace `cse::net`. This is the engine's rollback layer. It moves opaque bytes and knows nothing about any game. For how the fighter uses it, read [Session and netcode](Fighter-Session-and-Netcode.md).

Everything here is single threaded: call it from one thread. Nothing needs a GL context. GekkoNet types never appear in these headers.

```mermaid
classDiagram
    class ITransport {
        <<interface>>
        Send(to, bytes, length)
        Receive()
    }
    class ISession {
        <<interface>>
        AddLocalInput(player, input)
        Update(count)
        FramesAhead()
        PollDesync(out)
        ConnectedPeers()
    }
    ITransport <|.. UdpTransport
    ITransport <|.. Handshake
    LoopbackNetwork ..> ITransport : Endpoint
    Handshake --> ITransport : wraps
    BlobExchange --> ITransport : uses
    ISession ..> ITransport : online sessions send through it
```

## ISession

A rollback session. Your game offers inputs, asks what to do, and obeys.

**Header:** `Net/include/cse/net/ISession.h`

| Method | What it does |
|---|---|
| `virtual void AddLocalInput(int player, const void* input) = 0` | Gives one local player's input for the current frame. Copies `inputBytesPerPlayer` bytes. Give one per player per frame |
| `virtual const SessionEvent* Update(int* count) = 0` | Advances the session and returns events to carry out in order. The array is valid until the next call |
| `virtual int FramesAhead() const = 0` | How far this side runs ahead of its peers, rounded |
| `virtual bool PollDesync(DesyncReport* out) = 0` | True once for each detected mismatch |
| `virtual int ConnectedPeers() const = 0` | Remote players connected now |

### Creating a session

| Function | What it does |
|---|---|
| `ISession* CreateGekkoOnlineSession(const SessionConfig& cfg, ITransport* transport)` | Play over a network. Borrows `transport`, which must outlive the session |
| `ISession* CreateGekkoStressSession(const SessionConfig& cfg)` | One process, rolling back all the time, to test determinism |
| `ISession* CreateGekkoLocalSession(const SessionConfig& cfg)` | One process, no rollback |
| `void DestroySession(ISession* session)` | The only correct way to free one |

A factory returns null when the configuration is incomplete. The online factory also returns null when `peerAddresses` does not have one entry per player, when no entry is empty (no local player), when the transport is null, or when four online sessions already exist in the process.

### SessionConfig

| Field | Default and meaning |
|---|---|
| `playerCount` | 2 |
| `inputBytesPerPlayer` | 0. Required |
| `stateBytes` | 0. Required. The size of your snapshot |
| `predictionWindow` | 8 frames it may guess ahead |
| `desyncDetection` | true |
| `desyncCheckInterval` | 8. Used by stress sessions only |
| `peerAddresses` | Online only. One per player, with an empty string for a local player |
| `localDelay` | 2 frames of input delay. Online only |
| `disconnectTimeoutMs` | 5000. 0 is treated as 1 |

### SessionEvent

| `SessionEventType` value | What you must do |
|---|---|
| `Advance` | Run one tick with `inputs` |
| `Save` | Write your state to `saveBuffer`, then set `saveLength` and `saveChecksum` |
| `Load` | Replace your state with `loadBuffer` |

| `SessionEvent` field | Meaning |
|---|---|
| `type`, `frame` | Which event, and for which frame |
| `inputs`, `inputBytes` | All players' inputs, back to back. `Advance` only |
| `rollingBack`, `runningAhead` | Whether this tick replays the past, or is speculative |
| `saveBuffer`, `saveCapacity` | Where to write. `Save` only |
| `saveLength`, `saveChecksum` | Set through these pointers. `Save` only |
| `loadBuffer`, `loadBytes` | What to restore. `Load` only |

### DesyncReport

| Field | Meaning |
|---|---|
| `frame` | The frame whose checksums differ |
| `localChecksum`, `remoteChecksum` | The two values |
| `remotePlayer` | Who disagreed |

### Example

```cpp
#include "cse/net/ISession.h"
#include <cstring>

struct State { int tick; int x; };           // plain data
struct PlayerInput { std::uint16_t bits; };

cse::net::SessionConfig cfg;
cfg.inputBytesPerPlayer = sizeof(PlayerInput);
cfg.stateBytes          = sizeof(State);
cse::net::ISession* session = cse::net::CreateGekkoStressSession(cfg);

State state{};
for (int frame = 0; frame < 600; ++frame) {
    for (int p = 0; p < 2; ++p) {
        PlayerInput in{ readBits(p) };
        session->AddLocalInput(p, &in);
    }
    int count = 0;
    const cse::net::SessionEvent* events = session->Update(&count);
    for (int i = 0; i < count; ++i) {
        const cse::net::SessionEvent& e = events[i];
        switch (e.type) {
        case cse::net::SessionEventType::Save:
            std::memcpy(e.saveBuffer, &state, sizeof(state));
            *e.saveLength   = sizeof(state);
            *e.saveChecksum = hashOf(state);
            break;
        case cse::net::SessionEventType::Load:
            std::memcpy(&state, e.loadBuffer, sizeof(state));
            break;
        case cse::net::SessionEventType::Advance:
            step(state, e.inputs);
            break;
        }
    }
}
cse::net::DestroySession(session);
```

`readBits`, `hashOf` and `step` are your game. A pad may be read once per frame only.

## ITransport

How packets travel. Implement it to use your own network layer.

**Header:** `Net/include/cse/net/ISession.h`

| Method | What it does |
|---|---|
| `virtual void Send(const std::string& to, const std::uint8_t* bytes, std::uint32_t length) = 0` | Sends one packet. May lose it. Must not block |
| `virtual std::vector<TransportPacket> Receive() = 0` | Returns everything that arrived since the last call. Must not block |

| `TransportPacket` field | Meaning |
|---|---|
| `from` | The sender's address, spelled the same way as in `peerAddresses` |
| `bytes` | The packet |

## UdpTransport

A non-blocking IPv4 socket. Addresses are written `a.b.c.d:port`. Host names are not resolved.

**Header:** `Net/include/cse/net/UdpTransport.h`

| Method | What it does |
|---|---|
| `static std::unique_ptr<UdpTransport> Bind(std::uint16_t port, std::string* error)` | Opens the port on every interface. Null on failure, with the reason in `error` |
| `void Send(const std::string& to, const std::uint8_t* bytes, std::uint32_t length)` | One datagram |
| `std::vector<TransportPacket> Receive()` | Drains the socket |
| `std::uint16_t Port() const` | The bound port |
| `std::uint64_t PacketsSent() const` | Counter |
| `std::uint64_t PacketsReceived() const` | Counter |

## LoopbackNetwork

An in-memory network for tests, with latency and packet loss you control.

**Header:** `Net/include/cse/net/LoopbackTransport.h`

| Method | What it does |
|---|---|
| `ITransport& Endpoint(const std::string& name)` | The endpoint with that address, created on first use. Owned by the network |
| `void SetLatencyFrames(int frames)` | Delay in calls to `Tick`. Negative counts as 0 |
| `void SetDropEvery(int n)` | Drops every nth packet. 0 drops none |
| `void Tick()` | Moves the network's clock by one frame |
| `std::uint64_t PacketsSent() const` | Counter |
| `std::uint64_t PacketsDropped() const` | Counter |

```cpp
#include "cse/net/LoopbackTransport.h"

cse::net::LoopbackNetwork net;
net.SetLatencyFrames(3);
net.SetDropEvery(10);
cse::net::ITransport& a = net.Endpoint("a");
cse::net::ITransport& b = net.Endpoint("b");
```

## Handshake

Makes sure both sides run the same game before a session starts. It wraps a transport and is one itself, so pass the `Handshake` to `CreateGekkoOnlineSession`.

**Header:** `Net/include/cse/net/Handshake.h`

| Method | What it does |
|---|---|
| `Handshake(ITransport& transport, std::string peer, const HandshakeOffer& mine)` | Borrows the transport |
| `const HandshakeResult& Pump()` | Call every step. Sends our offer, reads theirs. Keep calling after `Agreed` so a peer that missed the last offer still gets one |
| `const HandshakeResult& Result() const` | The last result |
| `static HandshakeResult Compare(const HandshakeOffer& mine, const HandshakeOffer& theirs)` | The decision on its own |
| `static void Encode(const HandshakeOffer& offer, std::uint8_t out[kWireBytes])` | To bytes |
| `static bool Decode(const std::uint8_t* bytes, std::uint32_t length, HandshakeOffer* out)` | From bytes. False if it is not an offer |
| `void Send(const std::string& to, const std::uint8_t* bytes, std::uint32_t length)` | Passes a session packet through |
| `std::vector<TransportPacket> Receive()` | Session packets only, including ones that arrived early |
| `std::uint32_t OffersSent() const` | Counter |
| `std::uint32_t PacketsQueued() const` | Session packets held so far |

| Symbol | Meaning |
|---|---|
| `HandshakeState` | `Waiting`, `Agreed`, `Refused` |
| `HandshakeResult` | `state`, `reason` naming the first difference, and `theirs` |
| `kHandshakeProtocol` | 1. Raise it when the offer changes |
| `kWireBytes` | 28 |

| `HandshakeOffer` field | Must match? |
|---|---|
| `protocol`, `playerCount`, `stateBytes`, `inputBytes`, `seed`, `contentHash` | Yes, compared in this order |
| `slot` | Must differ, and be below `playerCount` |

## BlobExchange

Swaps one block of bytes in each direction over a lossy transport. The fighter uses it to compare states after a desync.

**Header:** `Net/include/cse/net/BlobExchange.h`

| Method | What it does |
|---|---|
| `BlobExchange(ITransport& transport, std::string peer, std::uint32_t tag, const std::uint8_t* bytes, std::uint32_t length)` | Copies the bytes. `tag` says what they are, for example a tick |
| `bool Pump()` | Call every step. Sends every chunk again and collects theirs. True once their block is complete |
| `bool Complete() const` | Whether theirs has fully arrived |
| `std::uint32_t TheirTag() const` | Their tag. Check that it matches yours |
| `const std::vector<std::uint8_t>& Theirs() const` | Their bytes |
| `kChunkBytes` | 1000 bytes per packet, small enough for one datagram |

Keep pumping for a few steps after `Pump` returns true. The peer may still be missing one of your chunks. Meant for small blocks: every chunk is sent again on every step.

## Tests

| Behaviour | Test |
|---|---|
| Sessions, both kinds of transport | `tests/test_session.cpp` |
| Handshake rules | `tests/test_handshake.cpp` |
| Blob exchange and desync reports | `tests/test_desync.cpp` |
| Two real processes over UDP | `tests/two_peers.py` with `tests/online_peer.cpp` |

## Related pages

- [Session and netcode](Fighter-Session-and-Netcode.md)
- [Fighter API](API-Fighter.md)
- [Glossary](Glossary.md)
- Decisions: [ADR-003](../adr/ADR-003-gekkonet-spike.md), [ADR-021](../adr/ADR-021-transport.md)
