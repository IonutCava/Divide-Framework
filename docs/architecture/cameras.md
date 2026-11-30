# Cameras and camera tracks

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Scope and ownership

- `Source/Rendering/Camera/Camera.cpp` and `Headers/Camera.h`: the camera pool
  (`Camera::CreateCamera`, `FindCamera`, `ForEachCamera`), modes and projection
  state. `Kernel::mainLoopScene` calls `Camera::Update` once per frame on app time.
- `Source/Core/Math/Headers/Easing.h`: `EaseType`, `EaseCurve`, `Ease`,
  `CubicBezierEase` and centripetal `CatmullRom`. The `IN_*` to `IN_OUT_BOUNCE`
  curves mirror the easing macros in `Assets/Shaders/GLSL/Common/utility.cmn`;
  change both together.
- `Source/Rendering/Camera/Headers/CameraTrack.h`: keyframe data and evaluation.
- `Source/Rendering/Camera/Headers/CameraAnimator.h`: playbacks that drive
  pooled cameras with tracks.
- `ProjectManager::updateCameraAnimations`: the per-frame owner. It resolves
  look-at node targets through the active scene graph and drives depth of field.
- `Source/UnitTests/Test-Engine/CameraTrackTests.cpp`: easing, track and
  animator tests.

ChaiScript bindings, scene startup scripts, the smoke `-CameraScript` hook and
editor track controls are planned and not implemented yet.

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

- Requests may come from any thread through a lock-free queue. `Update` applies
  them at the next frame. `Update` and the queries are main-thread only and
  reflect the last update.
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
`PostFX::depthOfFieldOverride` enables the filter on the override stack and
feeds focal depth and aperture to `DoFPreRenderOperator` with autofocus off.
When the playback ends, the override is cleared. The configuration is never
written, because the editor saves it.

While a playback drives a player camera, `Scene::saveXML` writes the camera's
pre-playback pose, so autosave cannot store a mid-flight pose. This matters for
reference cameras such as WarScene's `Player_Cam_0`.

## Budget

- **Frame time:** with no active playbacks, `Update` drains the request queue and
  returns. A typical gameplay cutscene (one playback, no look-at nodes) should
  stay under 0.05 ms on the WarScene reference class of CPU. Cost scales with
  active playbacks, keys evaluated per channel, and look-at node resolves
  (`SceneGraph::findNode` per target). Keep concurrent playbacks and node
  targets small; prefer GUID-stable targets over deep graph searches each frame.
- **Memory:** one `Playback` entry per driven camera (start pose, options, and a
  `float3` per look-at node slot), the shared `CameraTrack` (ref-counted), a
  lock-free request queue, a retained `g_requestBatch` drain buffer, and a fixed
  `CameraAnimatorStats`. No per-frame heap traffic once `g_playbacks` and
  `g_requestBatch` have grown to their high-water marks. Tracks owned by scenes
  or scripts live for the playback's lifetime; do not rebuild them every frame.

## Known limitations

- Look-at node targets are found with `SceneGraph::findNode( GUID )`, a tree
  search per target node per frame. Keep the number of node targets small.
- Speed is clamped to zero or above; play a track in reverse with ping-pong mode.
- Track times are capped at `CameraTrack::MAX_KEY_TIME` (one day).
