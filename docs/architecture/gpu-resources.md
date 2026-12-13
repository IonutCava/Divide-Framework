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

### GPU selection

The engine lists every GPU the Vulkan instance can see, marks each one
supported or unsupported, and renders on one supported GPU. The user may
choose that GPU; the choice applies at the next start.

**Adapter list.** `GFXDevice::GetGPUSelection()` returns a `GPUSelectionState`
(`Source/Platform/Video/Headers/GPUAdapter.h`). It holds one `GPUAdapterInfo`
per physical device: name, device UUID (32 lowercase hex characters), type,
device-local memory, API version, and support status. The list stays empty for
backends that cannot enumerate GPUs (OpenGL, None). The state is filled once,
while the Vulkan device is created, and is read-only afterwards. It is shared
by the editor and, later, the in-game options, so it has no UI types.
`VKUtil::EnumerateComplete` builds the list and retries while
`vkEnumeratePhysicalDevices` returns `VK_INCOMPLETE` (an adapter appeared
between the count and fetch), up to
`Config::Vulkan::PHYSICAL_DEVICE_ENUMERATION_ATTEMPTS`. If the attempts run out
or the call returns an error, device creation fails with `ERROR_VK_INIT` naming
the `VkResult`, before the saved choice is resolved.
The list is enumerated before vk-bootstrap's `select_devices()`, so every listed
adapter is one vk-bootstrap also evaluated. An adapter that appears in between
is not offered until the next start.

**Support.** A GPU is supported when vk-bootstrap
(`vkb::PhysicalDeviceSelector::select_devices`) accepts it against the
engine's required API version, extensions, features, queues, and surface.
For every other GPU, `VKDevice` records the first failing requirement it can
name, in this order:

1. `API_VERSION`: API version below `1.Config::MINIMUM_VULKAN_MINOR_VERSION`.
2. `MISSING_EXTENSION`: a required device extension, by name.
3. `MISSING_FEATURES`: a required feature, by Vulkan version group (1.0 to 1.4).
4. `NO_PRESENTATION`: no queue family can present to the main window.
5. `OTHER_REQUIREMENT`: rejected by vk-bootstrap for a reason not listed above.

Support always comes from vk-bootstrap. The reason is only an explanation for
the user, so a gap in the reason checks can never make an unsupported GPU
selectable.

**Automatic choice.** `PickGPUAdapter` ranks supported GPUs by:

1. Device type: discrete, then integrated, virtual, CPU, and other.
2. The most device-local memory (the sum of `VK_MEMORY_HEAP_DEVICE_LOCAL_BIT`
   heaps).
3. The newest Vulkan API version. Two installed driver packages can expose
   the same GPU (same device UUID).
4. Enumeration order.

No vendor or device is named, so a desktop with an enabled integrated GPU runs
on its discrete card, and a machine with only an integrated GPU still starts.

**Saved choice.** `config.runtime.preferredGPU` (device UUID) and
`config.runtime.preferredGPUName` in `XML/config.xml` hold the user's choice.
Both empty means automatic. `PickGPUAdapter` resolves them as follows, and
reports the result as a `GPUPreferenceOutcome`:

| Outcome | When | GPU used |
|---|---|---|
| `AUTOMATIC` | No choice saved | Automatic choice |
| `MATCHED_UUID` | A supported GPU has the saved UUID (case-insensitive) | That GPU; the best-ranked one if several copies share the UUID |
| `MATCHED_NAME` | No supported UUID match, but a supported GPU has the saved name | The best-ranked GPU with that name |
| `UNSUPPORTED` | The saved GPU exists but is unsupported | Automatic choice |
| `NOT_FOUND` | No GPU has the saved UUID or name | Automatic choice |

The name fallback covers a UUID change, for example after moving a card to
another PCIe slot. With two identical GPUs it may pick either one.

On `UNSUPPORTED` or `NOT_FOUND`, the engine logs one warning and keeps
running on the automatic choice. It does not rewrite the saved choice, so the
GPU is used again once it returns. In smoke mode the same outcomes stop the
run instead (see below).

**Editor.** **File > Options > Render GPU** lists *Automatic* (with the GPU it
resolves to) and every GPU. Unsupported GPUs are greyed out and unselectable,
with the reason as a tooltip. The GPU in use is marked *active*, and a saved
choice that could not be honoured at startup is shown with its outcome until
the user picks another entry. Selecting an
entry calls `GFXDevice::SetPreferredGPU`, which updates both config fields and
marks the configuration changed; the change applies after a restart. The menu
reads only `GPUSelectionState`, so the in-game options can reuse it.

**Smoke.** The smoke run uses the saved choice; edit `XML/config.xml` before
launch to smoke a different GPU. `events.log` records:

- `GPU_CANDIDATE index=... selected=0|1 supported=0|1 type=... device_local_mib=... api=... reason=... uuid=... name=...`
  for every GPU, supported or not;
- `GPU_PREFERENCE outcome=... uuid=... name=...` for the saved choice;
- `GPU uuid=... name=...` for the GPU in use.

If a saved choice resolves to `UNSUPPORTED` or `NOT_FOUND`, the smoke attempt
fails with `kind=gpu_preference` (`RenderSmokeTest::GPU_PREFERENCE_FAILURE_EXIT`)
instead of silently running on another GPU. The runner prints every candidate,
the outcome, and the GPU in use in its timeline. When no GPU is
usable at all, device creation fails as usual and the preference is not
blamed.

**Budget.** Enumeration and selection run once during device creation, and
cost a few `vkGetPhysicalDevice*` queries per GPU. The adapter list holds one
small record per GPU for the lifetime of the process. Nothing runs per frame.

## OpenGL resources

`glMemoryManager` allocates persistently mapped chunks and suballocates buffer
ranges. `glBufferImpl` selects alignment and allocation based on the buffer's
usage and update pattern. `glLockManager` protects overlapping CPU/GPU access.
Do not treat a mapped pointer as proof that a range is safe to write.

OpenGL cannot bind an index buffer at an offset, so a suballocated index buffer
carries its start in indices. In Vulkan each buffer owns its `VkBuffer` and is
bound at its ring-slot offset, so `firstIndex` stays relative to the buffer's own
data and `GPUBuffer::firstIndexOffsetCount()` is 0. In OpenGL it is
`glBufferImpl::getDataOffset()` divided by the element size, and it is applied
exactly once:

- Direct draws: `GL_API::Draw` adds the suballocation and ring-slot offset to
  `firstIndex`. Callers such as `IMPrimitive` pass buffer-relative indices.
  `GLUtil::SubmitRenderCommand` turns the result into a byte offset, and the
  direct multi-draw path passes one pointer-sized byte offset per draw.
- Indirect draws: the GPU reads `firstIndex` from the indirect buffer, so the
  command writer adds `firstIndexOffsetCount()` (`RenderingComponent` does this
  through `setIndexBufferElementOffset`).

Adding it in both places draws the wrong indices whenever the suballocation
offset is not 0, which is the usual case for small buffers such as `IMPrimitive`
batches.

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

Immediate uploads go through `VKImmediateCmdContext::flushCommandBuffer`. It
holds the context's `_submitLock` across its fence waits and does not wait for
the GPU after submitting. No caller passes `waitForFinish = true` today.

### Sampler border colours

`SamplerDescriptor::_borderColour` picks the colour that `CLAMP_TO_BORDER`
returns outside the texture: transparent black, opaque black or opaque white,
each as integer or float, or `CUSTOM_INT`/`CUSTOM_F32` with
`_customBorderColour`. `CUSTOM_F32` reads the colour as unorm, so 255 is 1.0.

OpenGL passes the custom colour to `GL_TEXTURE_BORDER_COLOR`. Vulkan needs
`VK_EXT_custom_border_color`, a required device extension. `VKDevice` enables
its `customBorderColors` and `customBorderColorWithoutFormat` features when the
device has both, and reports that through `supportsCustomBorderColours()`.
`vkSamplerObject` then creates the sampler with
`VK_BORDER_COLOR_INT_CUSTOM_EXT` or `VK_BORDER_COLOR_FLOAT_CUSTOM_EXT` and
`VK_FORMAT_UNDEFINED`, because a sampler does not know the format of the
textures it will read. Undefined-format custom borders are only defined for
image views with the identity swizzle, which is what the engine creates.

Without those features, `NearestBuiltInBorderColour` in
`SamplerDescriptor.h` replaces the custom colour with the closest built-in one
of the same type, and the first such sampler logs a warning. A float colour
becomes transparent below half alpha, otherwise white when the average of its
RGB channels reaches half intensity. Integer built-ins are 0 or 1 per channel,
so a `CUSTOM_INT` colour is transparent at zero alpha, otherwise white when at
least two RGB channels are non-zero. Every other colour becomes opaque black.
Samplers are cached by their full descriptor hash, so each distinct
custom-border sampler descriptor, not each colour, counts once against the
device's `maxCustomBorderColorSamplers` limit.

### Transient deletion and immediate submit serials

`VK_API::RegisterCustomAPIDelete(..., true)` queues a resource on the transient
deletion queue (`VKDeletionQueue`). Each entry waits for two things before it
is destroyed:

- **Immediate work.** Each `VKImmediateCmdContext` keeps a submit serial that
  `flushCommandBuffer` advances under `_submitLock` before its callback
  records. An entry records every context's submit serial
  (`VKStateTracker::immediateSubmitSerials()`) when it is pushed, so a resource
  retired from inside a callback, such as a texture's staging buffer, is
  covered by the submission that uses it. A resource must be retired only after
  the last submission that uses it has been flushed.
- **Frame grace.** The entry then counts down `Config::MAX_FRAMES_IN_FLIGHT + 1`
  frame ends for graphics-queue use.

At frame end, `VK_API::frameEnded` calls
`VKStateTracker::pollImmediateCompletedSerials()`. Each context polls the
fences of its submissions made without waiting with `vkGetFenceStatus` and
reports the newest serial at or below which every submission is complete. An
entry's frame count advances only when `VKDeletionQueue::ImmediateWorkCompleted`
finds each context's completed serial at or above the recorded one. Entries
whose uploads finished age while newer uploads are still pending; entries
whose uploads are pending keep waiting. `VK_API::postFlushCommandBuffer`
destroys entries whose count reached zero.

The frame path never blocks on `_submitLock`: `pollCompletedSerial()` uses
`try_lock` and returns the last completed serial it computed while another
thread is inside `flushCommandBuffer`. `flushCommandBuffer` also refreshes the
completed serial before it releases the lock, so back-to-back uploads that hold
the lock at every frame end still advance it. A stale value is always lower
than the true one, so it only delays deletions.
`VKImmediateCmdContext::CompletedSerial` holds the pure computation (the
smallest pending slot serial minus one, capped at the submit serial). Loader threads push entries under
`VKDeletionQueue::_deletionLock`, and the serials are atomics.

Budget, the same on every hardware tier:

- Memory: each entry carries one `U64` serial per queue type (24 bytes) and
  the contexts add no allocations. Staging memory is held until the submissions
  recorded when it was retired complete, plus the frame grace. A buffer retired
  after `flushCommandBuffer` returns records the newest serials at that point,
  so it can also wait for later uploads from other threads; it is never held
  for the whole load.
- Frame time: frame end polls at most `VKImmediateCmdContext::BUFFER_COUNT`
  fences per context and compares three serials per queued entry. The target is
  under 0.05 ms for the few hundred entries a WarScene load queues; it is not
  measured by the smoke yet.

Smoke runs log `SCENE_LOAD_DEFERRED_DELETES` in `events.log` at the end of a
scene load: `peak` (largest transient backlog), `peakWaitingOnUploads` (largest
number of entries held by pending immediate submissions), `uploadBusyFrameEnds`
(frame ends with an immediate submission still pending) and `frameEnds`. On the
development machine (AMD GPU, Debug-instrumentation build) a cold texture cache
WarScene load recorded `peak=203 peakWaitingOnUploads=3 uploadBusyFrameEnds=4
frameEnds=1980`. The 203-entry peak is a burst within the frame grace, not
upload retention.

### Texture upload staging lifetime

Every `vkTexture::loadDataInternal` upload writes its pixels into staging
memory that nothing else writes until the GPU copy that reads it has
completed. Each upload creates its own `VMABuffer` with
`VKUtil::createStagingBuffer`, records its copies, and lets the buffer go out of
scope after `flushCommandBuffer` returns; `VMABuffer::~VMABuffer` retires it
through the transient deletion queue above. Textures keep no staging buffer
between uploads.

- The contiguous path (all selected mips fit under
  `DeviceInformation::_maxBufferSizeBytes`) and the `ImageTools::ImageData`
  path copy the payload into one buffer of exactly its size.
- The per-mip fallback (full data larger than the device limit) gives every
  mip and layer its own byte range. `vkTexture::PlanStagingBatches` packs the
  ranges, aligned to the texel size and to 4 bytes, into buffers no larger than
  the device limit, and each buffer gets its own submission. With no source
  data, one zeroed buffer sized to the largest mip and layer serves every copy.
- Region updates (`_allowRegionUpdates`) stage only the updated region.

Budget, the same on every hardware tier: an upload's transient staging peak is
its payload size (plus at most one texel-alignment pad per mip and layer in the
fallback; the largest mip and layer for a cleared image). The memory stays
allocated until the upload's submissions complete plus the frame grace, so
concurrent loads hold the sum of their in-flight payloads. Uploads add no
frame-time cost beyond the copy itself.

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
