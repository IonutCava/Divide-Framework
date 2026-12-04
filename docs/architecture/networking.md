# Networking

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Scope and ownership

- `Source/Networking/Client.cpp` and `Headers/Client.h`: client context, context
  thread, connection ownership and heartbeat scheduling.
- `Source/Networking/Connection.cpp`: asynchronous socket reads and queued writes.
- `Source/UnitTests/Test-Platform/NetworkingTests.cpp`: loopback heartbeat tests.

## Invariants and safe changes

Heartbeat resets and sends run on the client's Asio context. Timer cancellation
and generation checks prevent obsolete waits from rearming the heartbeat.
Disconnect is graceful and runs on the context thread: `Connection::disconnect()`
flushes queued writes, sends FIN (`shutdown_send`), keeps reading to drain unread
peer data, and closes only on peer EOF. `Client::disconnect()` marks the client
stopping, waits (bounded by `_disconnectTimeout`, error logged on expiry) for the
connection to close, then stops and joins its context thread, cancels the timer,
force-closes anything left and releases the connection. Stopping the context before
the close ran, or closing with unread data, makes the OS reset the peer
(`WSAECONNRESET`) and was the source of the logged shutdown error. Both endpoints
treat peer EOF between packets as a normal disconnect. Both report EOF mid-packet
as an error, including while draining during shutdown. The server logs a clean
peer disconnect at info level.
An abort caused by local shutdown is expected. Resets and other socket
errors still go to the error log. The server context
thread closes the acceptor and queues graceful disconnects for all accepted
connections. The server owner waits against one deadline for the entire
graceful phase, including the handoff to the context thread. It then stops and
joins the context before force-closing remaining sockets. Server connection
handlers retain their connection until the pending operation completes or Asio
discards it during teardown. Call `Server::stop()` from the server owner's
thread, outside the context thread, and serialize it with the other owner
operations. An executing context callback must return before the join can finish.

Tests that exercise client sends must initialize the platform and localization
services explicitly, then destroy clients before clearing localization.
CTest runs each case in a separate process, so fixtures must own their setup.
Use loopback fixtures, asynchronous reads and bounded deadlines; avoid fixed
sleep-based timing assumptions.

## Known limitations

`Client::connect()` does not restart a stopped context or reset stopping/startup
state. Do not assume reconnecting a disconnected client is supported; a reconnect
change must cover context, connection and heartbeat lifecycle together.
