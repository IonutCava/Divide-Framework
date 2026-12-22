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

## Consequences

Packets have no field names or lengths, so both sides need the same version of every list, and a changed list is a new protocol version. A capture is unreadable without the lists.

The writer limits a value to its range and counts it instead of failing. Such a value reaches the other side wrong, so a count above 0 is a bug in the ranges.

Packing costs processor time for every value. General compression afterwards would find little and hide the size of a message from tests.
