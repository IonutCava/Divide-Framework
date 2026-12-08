# GPU resources and backend conventions

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points

- `Source/Platform/Video/RenderBackend/Vulkan/vkDevice.cpp` selects the device and queues.
- `Source/Platform/Video/RenderBackend/Vulkan/VKWrapper.cpp` owns Vulkan execution and VMA setup.
- Vulkan buffer and texture implementations own allocations, uploads, and transitions.
- OpenGL `glMemoryManager.cpp`, `glBufferImpl.cpp`, and `glLockManager.cpp` manage mapped storage and synchronization.
- OpenGL `glTexture.cpp` owns immutable texture storage and uploads.

## Resource lifetime

The CPU finishing a write or recording a command does not mean the GPU has
finished using the resource. Keep allocations, descriptors, upload data, and
command payloads alive until every consuming frame has completed.

Use the existing allocators, upload arenas, and deferred-destruction paths when
their ownership model fits. When adding a resource type or pool, define who
owns it, when it can be reused, and how teardown proves GPU completion. A
timeout or failed fence does not establish completion.

Frame-slot rings must advance at the frame boundary they represent, not once per
pass or view. Every consumer must capture the same slot and range selected by
the producer. Do not infer completion from elapsed frames alone when multiple
windows or queues can submit work.

## Device capabilities

Device selection must validate the feature bits an operation needs. Extension
presence alone does not establish support. Required capabilities fail device
initialization when unavailable; optional capabilities need a tested fallback.

Keep capability checks, feature enablement, and the code that uses a feature in
sync. Vulkan queue types also do not prove that a resource is transferred or
synchronized on that queue. Check queue ownership, barriers, and completion
before adding asynchronous work.

### Vulkan physical device selection

`VKDevice` asks vk-bootstrap for every device that meets the engine's required
version, extensions, features, and surface support
(`vkb::PhysicalDeviceSelector::select_devices`). It then picks one with
`VKUtil::PickPhysicalDevice` in
`Source/Platform/Video/RenderBackend/Vulkan/Headers/vkDeviceSelection.h`:

1. Device type: discrete, then integrated, virtual, CPU, and other.
2. The most device-local memory (the sum of `VK_MEMORY_HEAP_DEVICE_LOCAL_BIT`
   heaps).
3. The newest Vulkan API version. Two installed driver packages can expose
   the same GPU (same device UUID), for example when an integrated GPU keeps
   an older driver package that also enumerates the discrete card.
4. Enumeration order.

The rule names no vendor or device, so a desktop with an enabled integrated
GPU runs on its discrete card, and a laptop or handheld with only an
integrated GPU still starts. The console logs every suitable device with
`VK_DEVICE_CANDIDATE` and marks the selected one. In smoke mode each device is
also written to `events.log` as a `GPU_CANDIDATE` record, followed by the
`GPU uuid=... name=...` record for the device in use; the runner prints both
in its timeline. There is no device override option yet.

## OpenGL resources

`glMemoryManager` allocates persistently mapped chunks and suballocates buffer
ranges. `glBufferImpl` selects alignment and allocation based on the buffer's
usage and update pattern. `glLockManager` protects overlapping CPU/GPU access.
Do not treat a mapped pointer as proof that a range is safe to write.

OpenGL fence objects belong to the fence pool and must be destroyed before the
shared GL context pool. `GL_API::closeRenderingAPI()` clears `glLockManager`
first; `glSyncObject::reset()` and destruction destroy a live fence only when
present and leave an absent fence safe to reuse or destroy. A sync object with
no live fence is expected during pool reuse and shutdown.

Worker contexts share GL objects with the main context. A worker must publish
completed uploads with the synchronization required by the consumer before the
resource becomes visible. Buffer waits require a current context; a failed wait
must stop the write rather than mark the range available.

Textures use immutable storage and direct uploads. The GL state tracker owns
texture and sampler binding state. Invalidate tracked bindings before deleting
or reusing a texture name, and preserve the tracker state when adding queued
bind updates.

## Vulkan resources

`VKWrapper.cpp` creates the shared VMA allocator. Buffers and images use
device-preferred allocations where appropriate. Host reads or writes require
the matching VMA host-access flags; otherwise, use staging buffers and explicit
transfer commands. Flush non-coherent mapped ranges before GPU reads and
invalidate them before CPU reads.

Texture uploads use staging storage and explicit layout transitions. Keep image
usage flags, current layouts, barriers, and consumers consistent. A resource's
creation usage does not describe its current layout.

The uniform upload arena uses persistent host-visible memory and retains each
snapshot until all consuming frame slots complete. Align allocations and flush
ranges to backend requirements. Its lifetime rules are separate from
write-time buffer locks.

Descriptor and pipeline caches may hold non-owning native handles. Their keys
must identify the resource revision they describe, and they must be cleared or
invalidated before the underlying resources are destroyed.

## Readback and recovery

Readback paths must wait for the GPU work that produces the image before
accessing mapped data. The supervised smoke runner uses dedicated readback
paths and validates the captured image after a successful present. See
[Rendering smoke diagnosis](rendering.md#framework-smoke-diagnosis) for the
runner's safety contract.

### Vulkan validation advisory exclusions

`Config::Vulkan::VALIDATION_ADVISORY_EXCLUSIONS` in `Source/EngineConfig.h`
lists message ID and text pairs. The callback in `VKWrapper.cpp` drops a
warning only when both fields match exactly. The filter runs before console
logging, smoke failure recording, and device-loss follow-up logging. Every
error and every other warning follows the normal reporting path, and stops
an active smoke attempt or is recorded with its pending device-loss failure.

The two entries cover the D3D and OpenGL emulation advisories for
`VK_EXT_custom_border_color` during `vkCreateDevice`. If a validation layer
changes the wording, review the new message before adding an exact pair.
The callback uses a fixed table and allocates no memory for matching.

### Vulkan loader warnings

The Vulkan loader reports its own diagnostics through the same debug
messenger, with the message ID `Loader Message` and only the general message
type. These describe the installed drivers and layers, not the engine's API
usage. One example: after a driver update, two AMD driver packages can both
register `VK_LAYER_AMD_switchable_graphics`, and the loader warns that it
removed the duplicate.

`VKUtil::IsVulkanLoaderWarning` in `vkValidationAdvisory.h` matches a warning
with that ID and exactly the general type. The callback logs it to the console
as a warning and, in smoke mode, writes a `VULKAN_LOADER_WARNING` record to
`events.log`; the attempt continues. Loader errors, loader messages with the
validation or performance type, and every validation layer message keep the
normal path and still fail a smoke attempt. `Tools/VulkanRecoveryProbe.cpp`
applies the same rule through `vkLoaderMessages.h` and prints
`PROBE_LOADER_WARNING` instead of failing. When several devices report the
requested UUID, the probe breaks the tie in the same order as
`VKUtil::PickPhysicalDevice`: most device-local memory, then newest API
version, then enumeration order. The probe does not apply the engine's
feature and version requirements, so if a requirement filters out the copy the
probe prefers, it checks a different copy than the renderer used.

The filter is by source rather than by exact text because the loader's wording
includes machine-specific driver store paths. The trade-off is that a new
loader warning about a broken driver or layer installation no longer stops a
smoke run. It stays visible in the console, `events.log`, and the runner
timeline, and the device actually used is recorded separately, so a wrong-GPU
outcome is still caught.

### Vulkan smoke readback and recovery

Vulkan smoke readback transitions and copies the requested image, waits for its
completion fence, invalidates mapped memory when required, then saves the
pixels. Do not use a readback path that copies mapped memory before its recorded
commands complete.

After device loss or a suspected GPU hang, retain local evidence and verify
that a fresh device on the same GPU can submit work and complete a fence before
starting another renderer attempt. Device enumeration alone does not prove
recovery.

### OpenGL smoke readback

OpenGL smoke readback runs after command replay and before buffer swap. Restore
pixel-pack and framebuffer state after reading. A successful swap and clean
shutdown are required before accepting the capture.

## Coordinate convention

OpenGL is the reference for client coordinate behavior. Clip space is Y-up,
texture origin is bottom-left, and client shaders share the same NDC-to-UV
math. Loaders convert image origin during import.

Vulkan offscreen targets use the same texture orientation and depth convention.
Only the swapchain presentation path converts to the platform's presentation
origin. Keep flips and winding changes in the backend rather than adding
API-specific branches to client rendering code.

Both APIs use zero-to-one depth. Depth reconstruction must not apply the
OpenGL-style `0.5 * z + 0.5` remapping.

## Colour-space convention

Lighting uses linear HDR values. The final back buffer may use sRGB encoding;
the backend reports whether that encoding is available. If it is unavailable,
the final presentation path performs the required encoding.

Keep UI blending and texture sampling consistent with the target's encoding.
Render targets, sRGB textures, and floating-point textures have different
sampling behavior. Do not add gamma corrections to individual client systems
to compensate for a backend mismatch.

Scene View displays the composed game image, including the in-game GUI. See
[Editor windows](editor.md) for its ownership and sampling path.
