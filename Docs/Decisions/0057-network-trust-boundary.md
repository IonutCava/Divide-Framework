# 0057 · Network trust boundary

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Joining a stranger's game must be safe for both machines. A server could once write any file on a joining client's disk, a peer could make the other side reserve any amount of memory, and every run accepted connections from the whole network, single player included.

## Decision

Treat every byte from the network as untrusted, on the client as much as on the server.

- **Files.** [File transfer](../../Source/Networking/FileTransfer.cpp) stays inside the active scene's folder and carries only listed data formats, never programs or scripts. Both sides use one path check that gives the same answer on every platform, then follow links before touching a file. A client stores only what it asked for, once, apart from the project's own files. A server keeps node saves and received files private.
- **Packets.** Every opcode has a [rule](../../Source/Networking/NetworkPacket.cpp) naming who may send it and its largest body. A [connection](../../Source/Networking/Connection.cpp) checks both before it reserves memory and closes on anything else. Games register their own opcodes above the engine's range. Only a file the client asked for may exceed the ordinary limit.
- **Contents.** [ByteBuffer](../../Source/Core/Headers/ByteBuffer.inl) reads past the end give empty values and mark the buffer, in every build. Handlers check the mark before they use a value.
- **Reach.** A [server](../../Source/Networking/Server.cpp) accepts connections from its own machine only, unless the host sets `allowRemoteConnections` in [Config.xml](../../Config/Config.xml). It limits connections, the bytes it sends to each address and the disk work per update.

The limits live under `Config::Networking` in [EngineConfig.h](../../Source/EngineConfig.h).

## Consequences

Plain ASCII file names are the price of one answer on every platform. Players behind one shared address also share its transfer limit. A new packet needs a rule, and a new file format needs an entry in the list. Closing the connection is the only answer to a bad header, because the stream has no marker to continue from.

This protects each machine from the other. It does not make a session private or prove who is on the other end.

Known gaps, open until a decision covers them:

- An idle peer, or one that sends a packet body very slowly, keeps its connection slot. There are no timeouts besides the one at shutdown.
- Most packets write a line to the log, so a peer can fill it.
- Traffic is neither encrypted nor authenticated.
