# Cameras and camera tracks

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Scope and ownership

- `Source/Rendering/Camera/Camera.cpp` and `Headers/Camera.h`: the camera pool
  (`Camera::CreateCamera`, `FindCamera`, `ForEachCamera`), modes and projection
  state. `Kernel::mainLoopScene` calls `Camera::Update` once per frame on app time.
- `Source/Core/Math/Headers/Easing.h`: `EaseType`, `EaseCurve`, `Ease`,
  `CubicBezierEase` and centripetal `CatmullRom`. The `IN_*` to `IN_OUT_BOUNCE`
  curves mirror the easing macros in `assets/shaders/glsl/common/utility.cmn`;
  change both together.
- `Source/Rendering/Camera/Headers/CameraTrack.h`: keyframe data and evaluation.
- `Source/Rendering/Camera/Headers/CameraAnimator.h`: playbacks that drive
  pooled cameras with tracks.
- `ProjectManager::updateCameraAnimations`: the per-frame owner. It resolves
  look-at node targets through the active scene graph and drives depth of field.
- `Source/UnitTests/Test-Engine/CameraTrackTests.cpp`: easing, track and
  animator tests.
- Starting views: a player camera starts from the `DEFAULT` utility camera,
  which a scene may pose in its `load()`, then takes any `camera.Player_Cam_N`
  values from the scene XML (`ProjectManager::addPlayerInternal`). After a scene
  switch, `Editor::update` copies the first player camera to the editor camera
  once that player exists, so the editor opens on the scene's own view.

- `Source/Core/Headers/SmokeCameraScript.h`: the smoke `-CameraScript` hook's
  `.camtrack` parser, built-in tracks and per-present timing; see
  [Smoke camera tracks](#smoke-camera-tracks).

Luau script bindings, scene startup scripts and editor track controls are
planned and not implemented yet.

## Gameplay and display cameras

The scene owns each player's gameplay override. `Scene::playerCamera()` resolves
that override, and `skipOverride` requests the underlying player camera for
persistence and reset. Opening or closing the editor,
playing, pausing, stepping and stopping never install or clear a gameplay override.

`ProjectManager::displayCamera` and `Scene::displayCamera` select the view for
rendering, picking, camera controls and viewport tools. While stopped or paused,
including during a step, Scene View renders one editor view regardless of local
player count. Play and standalone execution render the gameplay
views with their normal split-screen layout. Player cameras never resolve to the
editor camera. The renderer still needs a loaded player for scene passes.
A focused node preview takes navigation input only. Its camera never
becomes the display camera. The underwater filter follows the displayed eye,
while the player underwater flag follows gameplay. Camera selection uses constant
time and no allocations or extra render passes.

The [Scene View controls](editor.md#scene-view-cameras) transfer poses without
changing camera ownership. Copies made while stopped become part of the next
Play baseline. During a simulation, saving and resetting use the captured
player camera pose, not a transient linked view or a running track.

## Rotation convention

People author rotations as yaw, pitch and roll in degrees, or as look-at
targets; quaternions stay internal. This matches
[world conventions](../decisions/0001-world-conventions.md). The camera's view
matrix rotates by `R( orientation )`, so the orientation quaternion is the
world-to-camera rotation. `CameraOrientation` turns the camera by yaw about
world up (positive turns right, towards +X), then tilts it by pitch about its
right axis (positive looks down) and banks it by roll about its view axis.
`CameraEuler` is its inverse, returning yaw and roll in [-180, 180] and pitch
in [-90, 90].

The signs match `Camera::setRotation`, and so do the results when only one
angle is set. With several angles, `Camera::setRotation` composes them in GLM
order and applies yaw after pitch, so yaw 90 with pitch 30 turns the pitch into
a roll. `Quaternion::getEuler` and `Camera::euler()` use the same order and
limit yaw to [-90, 90]. Do not use them for values people read.

`quatf::normalize()` uses an approximate reciprocal square root, which moves
an already unit-length quaternion by about 1e-4. `Camera::setOrientation` and
track evaluation normalize with an exact square root, and only when needed.

## Tracks

A `CameraTrack` holds independent channels: eye, rotation, vertical FoV, clip
planes and depth of field (focal depth in metres, aperture as an f-number).
Each channel is a list of keys sorted by time in seconds. A key's `EaseCurve`
shapes the move from the previous key into it, and two keys at the same time
form a cut. Channels without keys leave the camera's value alone.

- The eye follows a straight line or a centripetal Catmull-Rom path
  (`CameraTrack::eyePath`). Repeating a position holds the camera still.
  A Catmull-Rom segment only uses a neighbouring key as its control point when
  that key is on the same side of a cut: the predecessor must be earlier than
  the segment's start key and the successor later than its end key. Across a
  cut (two keys at one time) the control point is the phantom mirrored through
  the segment's end key, so the incoming path never bends towards the key after
  the cut and the outgoing path never bends towards the key before it.
- Rotation keys are Euler, look-at point or look-at node keys. Look-at keys are
  resolved each frame from the evaluated eye, so moving into or between look-at
  keys blends smoothly. Rotation takes the shortest arc by default. A spin key
  interpolates the authored angles instead, so yaw 0 to 720 turns twice.
- Look-at node keys aim at the node's interpolated world position, the same one
  rendering uses. If the node disappears, the camera keeps the last resolved
  point, or the key's fallback target if the node never resolved.
- Evaluation clamps FoV to [1, 179] degrees, keeps the near plane at or above
  `Camera::s_minNearZ` and the far plane beyond it, and keeps the aperture
  within the `FStops` range.

## Playback

`CameraAnimator::Play` attaches a track to any pooled camera, one playback per
camera. Options set a duration that rescales the whole track, a speed, a mode
(once, loop or ping-pong), an end action (hold the final pose or restore the
start pose) and an owner ID for stopping related playbacks together. Track
timing and key values are data on the `CameraTrack` (and later scripts or scene
XML); the animator does not embed scene-specific keyframes.

- Requests may come from any thread. They are handed off through a
  `moodycamel::ConcurrentQueue`; the only lock is the short `g_pendingLock`,
  which guards the lists of pending play and stop IDs so that a `Stop` and the
  `Play` it cancels can be matched across threads. `Update` applies requests at
  the next frame. `Update` and the queries are main-thread only and reflect the
  last update.
- `CameraAnimator::ResetCamera( Camera& )` is the synchronous, main-thread
  counterpart of `StopCamera`, used by the simulation reset. It first applies
  every queued request (so a `Play` requested before the reset cannot start
  after it), then drops only that camera's playbacks without applying their
  end action, so `RESTORE` cannot overwrite the pose the caller sets next, and
  hands back the camera mode. Playbacks on other cameras, such as the editor
  camera, keep running.
- Request values are validated at the public boundary, before any numeric
  conversion. Non-finite (NaN or infinite) `_speed`, `_duration` or `Seek`
  seconds are rejected and logged: `Play` returns `INVALID_CAMERA_PLAYBACK` and
  `Seek` is dropped. Finite values beyond the limits are clamped and logged:
  speed to `CameraAnimator::MAX_SPEED` (1000), duration and seek seconds to
  `CameraTrack::MAX_KEY_TIME`. Negative speed and seek clamp to zero and a
  non-positive duration means the track's own duration, as before; these
  compatible cases are not logged. Logging happens once per request, never per
  frame.
- Timing runs in `D64` seconds. `_elapsedUS` accumulates unscaled fixed ticks
  (or app time) as integer microseconds and saturates instead of wrapping.
  Speed multiplies the `D64` elapsed seconds, and `CameraPlaybackTrackTime`
  takes `D64` elapsed seconds and applies the once, loop and ping-pong mapping
  in `D64`. Only the bounded final track time is converted to `F32`, so a loop
  that has run for months keeps its sub-second phase.
- `Kernel::mainLoopScene` calls `ProjectManager::updateCameraAnimations` after
  the fixed simulation loop and editor update, once `FrameInterpolationFactor`
  is set, so look-at node targets match what rendering will use. Pose writes
  happen there; they do not change simulation state.
- Cameras with `followsSimulationPause()` (player and scene cameras) advance by
  `updateLoops * FIXED_UPDATE_RATE_US`, stored as integer microseconds so one frame
  with four ticks matches four frames with one tick. Cameras that opt out (the
  editor camera and node preview camera) advance by app time so they keep playing
  while the simulation is paused. Pause-following cameras hold still while
  `freezeGameTime` is set and advance on editor single steps.
- Render preview: `CameraAnimator::Update` takes a final `simRenderAlpha`
  (default 0), which `ProjectManager::updateCameraAnimations` fills with
  `GFXDevice::FrameInterpolationFactor`. For a pause-following, unpaused,
  unfrozen playback the pose is evaluated at
  `_elapsedUS + alpha * FIXED_UPDATE_RATE_US`, so motion is smooth between
  fixed ticks. The first sample of a playback is not offset. A non-finite or
  out-of-range alpha is sanitized to [0, 1] (non-finite values become zero)
  without logging, because it arrives every frame. The alpha is a render-only
  offset: it is never added to `_elapsedUS`, completion of an `ONCE` playback is
  decided from the un-offset fixed time, and the simulation is not written.
  Paused playbacks, frozen simulation (`freezeGameTime` reports alpha 1) and
  cameras that opt out of `followsSimulationPause()` ignore it. Scene nodes
  interpolate between their previous and current transforms, which lags the
  simulation by one tick, so a camera previewing `+alpha` runs one tick ahead
  of an interpolated node it looks at or follows. Keep this in mind when
  authoring tight chase shots.
- A driven camera is in `Camera::Mode::SCRIPTED`, which
  `Scene::updateCameraControls` excludes from input. The previous mode returns
  when the playback ends, unless something else changed the mode meanwhile.
- A new playback on a driven camera replaces the old one and keeps the original
  start pose and mode, so a later restore returns to the pose before any
  scripted motion.
- Playbacks reference cameras by GUID and resolve them under the camera-pool
  read lock each update. Destroying a camera ends its playback. Node targets are
  resolved before that lock is taken, so scene-graph lookups never nest inside
  it.
- Inspect with `CameraAnimator::Stats()` (active playbacks, look-at resolve
  counts, last update microseconds). The debug overlay prints the same counters
  when function profiling is enabled.

## Depth of field and saving

Depth of field is a global PostFX setting, so only the camera rendering the
first player drives it. While such a playback has a depth-of-field channel,
`PostFX::depthOfFieldOverride` contributes an independent camera bit to the
effective filter mask (`PostFX::activeFilterMask`, used by `getFilterState`,
`prePass` and `apply`) and feeds focal depth and aperture to
`DoFPreRenderOperator` with autofocus off. The editor and scene filter stacks
are not touched, so a toggle made while a track runs survives the track. Filters
are notified only when the effective state changes, and disabling the filter
with `setFilterState` does not notify off while the camera override remains.
When the playback ends, the override is cleared. The configuration is never
written, because the editor saves it.

Without an active simulation baseline, `Scene::saveXML` writes a driven player
camera's pre-playback pose, so autosave cannot store a mid-flight pose. This matters for
reference cameras such as WarScene's `Player_Cam_0`.

## Smoke camera tracks

The smoke `--smokeCameraScript` option (runner `-CameraScript`) plays a track
on the first displayed camera (the editor camera when editing). See
[Rendering smoke diagnosis](rendering.md#scripted-camera-and-frame-sequences)
for timing, captures and results. Until the Luau camera bindings exist, a script
is the built-in name `orbit` or a `.camtrack` text file, parsed by
`RenderSmokeTest::ParseCameraScript`. Both become a `CameraScript` that
`RenderSmokeTest::BuildCameraTrack` turns into a `CameraTrack` once the start
pose is known.

```text
# Rise above the start position and look down at a point ahead of it.
camtrack 1
frame start
path CATMULL_ROM
key 0 start
key 2 eye 0 20 0 look 0 0 25 ease IN_OUT_SINE
key 4 eye 5 20 0 look 0 0 25
```

- `#` starts a comment. Blank lines are ignored. Tokens are separated by spaces
  or tabs. Numbers are finite decimals.
- The first line that is not blank or a comment must be `camtrack 1`.
- `frame world` (default) takes positions in world metres and absolute angles.
  `frame start` takes positions as `right up forward` metres from the start
  eye, along the start camera's heading (its yaw only), and adds the start yaw
  to `ypr` and `spin` yaw. Pitch and roll stay absolute in both frames.
- `path LINEAR` (default) or `path CATMULL_ROM` sets `CameraTrack::eyePath`.
- `frame` and `path` may each appear once, before the first key.
- `key <seconds> <items>` adds keys at that time. Times are in
  [0, `CameraTrack::MAX_KEY_TIME`] and must not decrease from one line to the
  next; equal times form a cut. Items:
  - `start`: the eye and orientation the camera had when the playback began.
  - `eye x y z`: eye position.
  - `ypr yaw pitch roll`: Euler rotation in degrees, shortest arc.
  - `spin yaw pitch roll`: Euler rotation that interpolates the authored
    angles.
  - `look x y z`: look-at point, with an optional `roll r` item.
  - `fov degrees`: vertical field of view.
  - `ease NAME`: an `EaseType` name except `CUBIC_BEZIER`, applied to every
    channel on the line. Default `LINEAR`.
- A line has at least one channel item, each item at most once, and at most
  one of `start`, `ypr`, `spin` and `look`. `start` sets the eye, so it cannot
  be combined with `eye`.
- Limits: 64 KiB per file and `Config::SmokeCapture::MAX_CAMERA_SCRIPT_KEYS` (1024)
  key lines. Errors name the line number.

## Budget

- **Frame time:** with no active playbacks, `Update` drains the request queue and
  returns. A typical gameplay cutscene (one playback, no look-at nodes) should
  stay under 0.05 ms on the WarScene reference class of CPU. Cost scales with
  active playbacks, keys evaluated per channel, and look-at node resolves
  (`SceneGraph::findNode` per target). Keep concurrent playbacks and node
  targets small; prefer GUID-stable targets over deep graph searches each frame.
- **Memory:** one `Playback` entry per driven camera (start pose, options, and a
  `float3` per look-at node slot), the shared `CameraTrack` (ref-counted), a
  concurrent request queue, a retained `g_requestBatch` drain buffer, and a fixed
  `CameraAnimatorStats`. No per-frame heap traffic once `g_playbacks` and
  `g_requestBatch` have grown to their high-water marks; the per-frame
  `Camera::ForEachCamera` visitor captures a single reference to a local update
  context; `CameraVisitor` is an `eastl::fixed_function`, so a larger
  capture fails to compile instead of allocating. Tracks
  owned by scenes or scripts live for the playback's lifetime; do not rebuild
  them every frame.

## Known limitations

- Look-at node targets are found with `SceneGraph::findNode( GUID )`, a tree
  search per target node per frame. Keep the number of node targets small.
- A `CameraTrack` is immutable after `CameraAnimator::Play` until every
  playback referencing it has finished; mutating it from any thread meanwhile
  is not supported. As a defensive measure only, the animator sizes
  `_targetPositions` once at start and clamps look-at resolves to that count,
  so a late-added node target is ignored instead of writing out of bounds.
- Speed is clamped to zero or above; play a track in reverse with ping-pong mode.
- Track times are capped at `CameraTrack::MAX_KEY_TIME` (one day).
- The 0.05 ms cutscene budget and smoke harness reading of
  `CameraAnimator::Stats()` are stated contracts; automated verification is
  still pending (unit tests cover Stats counters, not the wall-time budget).
