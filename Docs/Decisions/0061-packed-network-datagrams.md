# 0061 · Packed network datagrams

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

A game that sends its state many times per second pays for every bit, on every tick. `NetworkPacket` writes whole bytes, repeats each length and leaves the range of a value to whoever reads it. A width written by hand in two places drifts apart, and the reader then finds nonsense that still looks valid.

## Decision

Datagrams are written bit by bit with [BitWriter and BitReader](../../Source/Networking/Headers/BitPacket.h). Each value passes through a [wire type](../../Source/Networking/Headers/WireTypes.h) that owns its range, step and size.

- **One list.** A message names its members once, in `Fields`, each with its wire type. Writing, reading, rounding and the largest size at compile time all walk that list. A plain number does not compile, so nobody can forget to choose a size.
- **Plain structs.** Game code keeps ordinary numbers in game units. Only the list knows the wire.
- **Rounding is stable.** Encoding a decoded value gives the same code, so `RoundToWire` twice equals once. A simulation can round its own state at the end of a step and continue from exactly what the other side has.
- **Differences use codes.** [WireDelta](../../Source/Networking/Headers/WireDelta.h) subtracts the integers of the wire types, never floats. Compilers may fuse float operations differently, integers give the same result everywhere.
- **Reading never trusts.** A read past the end or a value no writer makes fails the packet for good, and every later read gives 0. The caller reads everything, checks `isComplete`, and only then uses the values. The [trust boundary](0057-network-trust-boundary.md) applies unchanged.

A [channel](../../Source/Networking/Headers/NetChannel.h) turns datagrams into messages. State goes out once and the next one replaces it. Reliable messages are sent again until the peer confirms them and arrive once, in order. Its header is 38 bits, and a message starts with 5 bits that name its place among those the sender may send. A datagram is checked to its end before any of it is used, and a broken one is dropped whole.

Streams, files and tools keep `NetworkPacket` and `ByteBuffer`.

Between machines, datagrams travel over [UDP](../../Source/Networking/Headers/UdpLink.h):

- **No socket thread.** The game thread empties the socket at the start of each tick, up to a limit, so a flood cannot hold a frame. In between, the operating system keeps what arrives in a buffer sized for a stall of several seconds. A thread would only move datagrams from one queue to another, and add locks.
- **Prove the address first.** A joining machine knocks. The host answers with a token that only the owner of the address receives, and lets the machine in when a knock brings the token back. Until then the host stores nothing about it: the token is a keyed hash of the address, and the key comes from the system's secure random source at start-up. A knock fills a whole datagram and the answer is tiny, so flooding somebody else through a host costs far more than it delivers. Answers have no limit of their own: a few forged knocks would use it up and keep real players out.
- **The token stays with the connection.** Both ends drop every datagram without it. For a short time the host also remembers connections that have ended, so a late or repeated knock brings none of them back. They count what they drop and log the first one on each socket.
- **This machine only** is the default, as for the TCP server. Listening to others is an explicit choice of the game.

## Consequences

Packets have no field names or lengths, so both sides need the same version of every list, and a changed list is a new protocol version. A capture is unreadable without the lists.

The writer limits a value to its range and counts it instead of failing. Such a value reaches the other side wrong, so a count above 0 is a bug in the ranges.

The token stops forged addresses, not somebody on the path between the machines, who can read and change everything. Nothing is encrypted.

Packing costs processor time for every value. General compression afterwards would find little and hide the size of a message from tests.
