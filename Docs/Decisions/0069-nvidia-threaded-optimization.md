# 0069 · NVIDIA threaded optimization off for OpenGL

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted as a workaround.

## Context

On Windows, the engine crashes at start-up with OpenGL on the NVIDIA machine it was tested on (GeForce RTX 3070, driver 621.47). The access violation is always at the same instruction of `nvoglv64.dll`, on one of the worker threads that the driver starts for its "Threaded optimization" setting. Our own threads are then in different places: waiting for a fence, reading a query, creating a texture or buffer, or outside OpenGL.

Most starts of WarScene with the driver's default setting end in this crash. With the setting off, none did. The driver reports no OpenGL error with error checking on.

This avoids the crash. It does not explain it. The cause is either the driver's threaded mode, or a mistake of ours that only shows there.

## Decision

[`GLUtil::PrepareDriver`](../../Source/Platform/Video/RenderBackend/OpenGL/Headers/glDriverProfile.h) turns the setting off before the first OpenGL window loads the driver. Windows offers no switch for it inside OpenGL, so the engine writes it to the NVIDIA driver settings through NVAPI, which [NRI already brings](../Dependencies.md#nvapi).

- **Only OpenGL on NVIDIA.** The call sits on the OpenGL path of [window creation](../../Source/Core/WindowManager.cpp). Vulkan and the other backends never reach it. Without an NVIDIA driver, NVAPI does not load and nothing happens. Other systems, and Windows on arm64, build without it.
- **Only this program.** The engine creates a driver profile that names the full path of its own executable. It never touches the global settings, or a profile that also covers other programs, such as one that names only the file.
- **A person's choice wins.** A value already stored for the executable stays, whatever it is.
- **A failed driver call is harmless.** It is logged once, and the engine starts as it would have without the workaround. The value is read back after saving, so a value that the driver did not keep is logged too.
- **It can be switched off.** `runtime.useNvidiaThreadingWorkaround` in [`Config.xml`](../../Config/Config.xml) also removes what the engine wrote into its own profile, because the driver would otherwise keep it. A value that the engine added to a person's own profile stays there, because it cannot be told apart from that person's choice.

## Consequences

The profile outlives the engine: it stays in the driver settings after Divide is deleted or moved, and each path gets its own. The change already applies to the start that makes it. The driver's shader cache starts over once, so that start can take longer.

The driver no longer moves OpenGL work to its own threads, so the engine's threads carry all of it. What that costs is not measured: no start with the driver default got as far as the scene.

Remove the workaround when the cause is found and fixed, or when a newer driver runs repeated starts without the crash while `runtime.useNvidiaThreadingWorkaround` is off. Keep the switch for one more release after that, so profiles that the engine wrote can still be removed.
