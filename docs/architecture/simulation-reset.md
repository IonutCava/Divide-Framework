# Simulation reset

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.
The decisions behind this guide are in
[decision 0016](../decisions/0016-simulation-reset.md).

## Scope and ownership

- `Source/Scenes/Headers/SimulationBaseline.h` and
  `Source/Scenes/SimulationBaseline.cpp`: `SimulationState`,
  `SimulationResetPolicy`, `ResetPolicyFor()` and `SimulationBaseline`, the
  store of a scene's default values while its simulation runs. It holds plain
  data and needs no GPU, window or scene, so unit tests can use it directly.
- `Source/Scenes/Scene.cpp`: owns one `SimulationBaseline` per scene and the
  begin, rebase and reset entry points.
- `Source/ECS/Systems/ECSManager.cpp`: forwards begin and reset to the systems
  that hold simulation state.
- `Source/Physics/PXDevice.cpp` and `Source/Physics/Jolt/Jolt.cpp`: reset
  bodies, characters and world-level bookkeeping.
- `Source/Editor/Editor.cpp` and
  `Source/Editor/Widgets/DockedWindows/SceneViewWindow.cpp`: the Play toggle, step
  buttons and Reset control and the calls that report editor edits.

## States

`SimulationState` is `STOPPED`, `PLAYING` or `PAUSED`.

| State | Game time | Scene values | Baseline |
|---|---|---|---|
| `STOPPED` | frozen | the defaults | none |
| `PLAYING` | runs | simulated | holds the defaults |
| `PAUSED` | frozen, steps allowed | simulated | holds the defaults |

- Stopped and Paused are edit states: the gizmo and the property window work
  in both. `Editor::simulationPaused()` is true in both, so existing callers
  keep their meaning.
- Play from Stopped calls `Scene::beginSimulation()`. Play from Paused only
  resumes.
- A step button pressed while Stopped begins the simulation and leaves the
  editor Paused.
- Stop calls `Scene::requestSimulationReset()` and clears the step queue, and
  so does Play.
  It also cancels a begin that an earlier Play queued behind a pending reset,
  so the editor never ends up Stopped with a baseline.
- A queued step is used up when `Kernel` runs the fixed tick for it, not at
  frame end, so a frame that skips the scene update (a minimised window)
  keeps the step.
- The scene view has two toolbars, each split into left, centre and right
  sections. The top one is the simulation: step buttons on the left (one
  fixed tick, and one second of fixed ticks, `TICKS_PER_SECOND`), the
  Play toggle and a state chip in the centre, and Reset on the far right,
  away from Play so it is hard to press by accident. The toggle switches
  between Playing and Paused. Reset asks for confirmation, then stops. The
  step buttons work only while Paused or Stopped, and Reset only while
  Playing or Paused. Sections that do not fit the window's width wrap to a
  new row, so Reset stays reachable. A Reset confirmation belongs to the
  scene it was opened for and closes if another scene becomes active. The
  bottom toolbar holds the editing tools: select and gizmo tools with
  Local/World on the left, axis and snapping in the centre, and the camera
  buttons and grid toggle on the right. Editing tools are locked while
  Playing. Keyboard navigation reaches every toolbar control and works in
  every state; the gizmo and undo shortcuts work only in the edit states. A border around the viewport shows the state: red
  when Stopped, amber when Paused, green when Playing. The colours live in
  `Util::ThemeColours` (`Source/Editor/Headers/Utils.h`).
- The editor starts Stopped. A smoke run that starts the simulation unpaused
  starts Playing.
- With the editor closed the scene runs as a game, so the state is never
  Stopped then. Closing the editor while Stopped begins the simulation and
  leaves the state Paused. An editor build that starts with the editor closed
  starts Paused. Opening the editor later shows Paused, and Stop returns to the
  defaults.
- A scene that is left returns to its defaults: `Scene::onRemoveActive()`
  applies the reset when a baseline is active, and `Scene::unload()` ends the
  baseline.
- `Editor::onChangeScene()` begins the new scene's simulation when the state
  is not Stopped, before that scene's first tick. A scene switch while Paused
  with the editor open leaves the editor Stopped.

## Scene API

```cpp
// Scene.h, public
void beginSimulation();
void requestSimulationReset() noexcept;
[[nodiscard]] bool simulationResetPending() const noexcept;
[[nodiscard]] SimulationBaseline& simulationBaseline() noexcept;
[[nodiscard]] const SimulationBaseline& simulationBaseline() const noexcept;
void rebaseSimulationDefault( const SceneGraphNode& node, U32 transformPartsMask );

// Scene.h, protected
virtual void onSimulationReset();
```

- `beginSimulation()` captures the defaults. It does nothing when the baseline
  is already active, with one exception: when a reset is queued, the capture
  is queued behind it and runs at the same frame start, right after the reset.
  Stop followed by Play in one frame therefore plays from the defaults. Call
  it on the main thread, outside the scene update.
- `requestSimulationReset()` only sets a flag. `Scene::frameStarted()` applies
  the reset at the next frame start, never inside the fixed update. It does
  nothing when no baseline is active.
- `rebaseSimulationDefault()` reports an editor edit of a node's transform.
  `transformPartsMask` is a mask of `TransformType` bits. The node's pending
  local values for those parts become its default. A node the baseline does
  not know (created in the editor after the simulation began) is added whole.
  It does nothing when no baseline is active.
- `onSimulationReset()` is the hook for scene-specific state such as scores,
  AI teams and scripts. The base implementation is empty.

A game that wants "restart level" calls `beginSimulation()` once its scene is
active and `requestSimulationReset()` when it wants to restart. A scene that
never calls `beginSimulation()` holds no baseline.

## SimulationBaseline

```cpp
enum class SimulationState : U8 { STOPPED = 0, PLAYING, PAUSED, COUNT };

enum class SimulationResetPolicy : U8
{
    NONE = 0,     // holds no state the simulation changes
    AUTHORED,     // authored values, captured in the baseline and restored from it
    RUNTIME,      // runtime-only state, cleared by its system's reset hook
    UNSUPPORTED,  // known gap: simulation changes are not reset yet
    COUNT
};

[[nodiscard]] SimulationResetPolicy ResetPolicyFor( ComponentType type ) noexcept;

class SimulationBaseline
{
  public:
    struct PlayerCameraDefault
    {
        quatf  _orientation;
        float3 _eye;
        float2 _zPlanes{ 0.1f, 1000.f };
        Angle::DEGREES_F _fov{ 60.f };
        U8     _playerIndex = 0u;
    };

    struct SceneDefaults
    {
        SimpleTime _timeOfDay;
        SimpleDate _sunDate;
        F32        _dayNightSpeedFactor = 1.f;
    };

    struct Stats
    {
        size_t _capturedTransforms = 0u;
        size_t _rebasedTransforms = 0u;
        size_t _restoredTransforms = 0u; // last reset
        size_t _memoryBytes = 0u;
        F32    _captureMS = 0.f;
        F32    _resetMS = 0.f;
    };

    [[nodiscard]] bool active() const noexcept;
    void begin( size_t expectedNodeCount );
    void end() noexcept;

    void captureTransform( I64 nodeGUID, const TransformValues& authored );
    void rebaseTransform( I64 nodeGUID, U32 transformPartsMask, const TransformValues& live );
    void rebaseSceneDefault( SceneDefaultsField field, const SceneDefaults& live ) noexcept; // one field only
    void forgetTransform( I64 nodeGUID ) noexcept;
    [[nodiscard]] const TransformValues* findTransform( I64 nodeGUID ) const noexcept;
    [[nodiscard]] size_t transformCount() const noexcept;

    [[nodiscard]] SceneDefaults& sceneDefaults() noexcept;
    [[nodiscard]] const SceneDefaults& sceneDefaults() const noexcept;
    [[nodiscard]] vector<PlayerCameraDefault>& playerCameras() noexcept;
    [[nodiscard]] const vector<PlayerCameraDefault>& playerCameras() const noexcept;

    [[nodiscard]] Stats& stats() noexcept;
    [[nodiscard]] const Stats& stats() const noexcept;
    void refreshMemoryStat() noexcept;
};
```

- `begin()` reserves storage for `expectedNodeCount` nodes, clears `Stats` and
  marks the baseline active. `end()` frees the storage and marks it inactive;
  `Stats` stay readable until the next `begin()`.
- Calls other than `begin()` and `active()` do nothing on an inactive
  baseline; `findTransform()` returns null.
- `rebaseTransform()` copies only the parts named in the mask from `live`. An
  unknown GUID is added with all of `live`.
- Storage is contiguous: one `TransformValues` and one GUID per node plus a
  GUID lookup. Nothing in it is touched per frame.
- `refreshMemoryStat()` recomputes `Stats::_memoryBytes` from the storage's
  capacity. `Scene` calls it after a capture and after each rebase.

## Reset order

`Scene::frameStarted()` runs the reset before any other frame-start work, so
bodies are resynchronised in the same frame:

1. Transforms. Every node whose pending local values differ from its default
   gets the default back through `TransformComponent::setTransform()`. Nodes
   without an entry are left alone.
2. Components. `ECSManager::onSimulationReset()` resets rigid bodies,
   character controllers and animation.
3. Physics world. `PXDevice::resetSimulationState()` clears world-level
   bookkeeping.
   `ECSManager::resolveTransformsNow()` then resolves the restored transforms
   and bounds immediately (Stop can arrive between fixed ticks) and snaps the
   interpolation history so nothing blends from the pre-reset pose.
4. Scene values. Time of day, sun date and day/night speed return to
   `SceneDefaults`. Each player camera's track playback is dropped
   synchronously (`CameraAnimator::ResetCamera()`, no RESTORE end action, other
   cameras untouched) and the camera returns to its `PlayerCameraDefault` (eye,
   orientation, field of view and clip planes).
   `Scene::sceneRuntimeUS` returns to 0.
5. `Scene::onSimulationReset()`.
6. The baseline's `Stats` are logged once and the baseline ends.

After a reset each rigid body's pose equals its node's pending world pose, its
collider matches the node's restored world scale, its velocities are zero, and
its bookkeeping is as if it had just been created there. A terrain collider
goes through the validated terrain sync, which suspends it rather than moving
it to an invalid pose. The next tick's sync and write-back must not move it or treat the
restore as simulated motion of an ancestor.

## Seams between systems

| Call | Owner | Purpose |
|---|---|---|
| `void ECSManager::onSimulationBegin()` | ECS | Lets systems record runtime start state (animation index) |
| `void ECSManager::onSimulationReset()` | ECS | Resets rigid bodies, characters and animation |
| `virtual void PhysicsAsset::resetSimulationState()` | Physics | One body: zero velocities, pose from the node, fresh bookkeeping, dynamic bodies awake |
| `virtual void PhysicsCharacter::resetSimulationState()` | Physics | One character: zero velocity, ground state cleared, pose from the node |
| `void PXDevice::resetSimulationState()` and `virtual void PhysicsAPIWrapper::resetSimulationState()` | Physics | World-level bookkeeping, after the per-body resets |

`Scene::beginSimulation()` calls `ECSManager::onSimulationBegin()` after it has
captured the transforms.

## Reset policies

`ResetPolicyFor()` names how each `ComponentType` resets. The
`[simulation_reset]` unit tests fail when a component type has no policy, and
when the set of `UNSUPPORTED` types changes without the test being updated.

| Component type | Policy | Notes |
|---|---|---|
| `TRANSFORM` | `AUTHORED` | Local position, rotation and scale |
| `ANIMATION` | `RUNTIME` | Animation index at begin, timers and frame index |
| `RIGID_BODY` | `RUNTIME` | Velocities, sleep state, sync bookkeeping |
| `CHARACTER_CONTROLLER` | `RUNTIME` | Velocity and ground state |
| `BOUNDS`, `SELECTION`, `ENVIRONMENT_PROBE`, `INVERSE_KINEMATICS`, `RAGDOLL`, `NETWORKING` | `NONE` | Derived, user-owned or empty |
| `RENDERING`, `NAVIGATION`, `UNIT`, `SCRIPT`, `DIRECTIONAL_LIGHT`, `POINT_LIGHT`, `SPOT_LIGHT` | `UNSUPPORTED` | Planned, see below |

## Editor edits

Editor code reports every transform edit with
`Scene::rebaseSimulationDefault()`: gizmo manipulation (the mask follows the
gizmo operation, and so do its undo and redo setters), the property window's
position, rotation and scale fields and their undo and redo setters, and nodes
the editor creates (spawned models, primitives and particle emitters). Loading
a node from its file outside Play rebases the whole local transform when the
file holds one (`Scene::loadNodeFromXML()` with `rebaseDefault`). An
editor reparent rebases the node's whole local transform after the deferred
parent change succeeds, through an opt-in flag on
`SceneGraphNode::setParent()`; simulation and game callers never set it. The
editor does not offer reparenting while playing: reset restores local
transforms, not parents, so Stop could not undo it. The property window's
transform controls are read-only while playing for the same reason, and undo
and redo (shortcuts and the Edit menu) work only in the edit states. As a last
guard, `Editor::onNodeTransformEdited()` never rebases while playing. Gizmo
undo and redo merge the operation's parts into the node's pending local
transform, so an unresolved earlier write is not lost.
Simulation code (physics write-back, scripts, AI, game code) never calls
`rebaseSimulationDefault()`.

Edits to the time of day, sun date and day/night time factor in the Day/Night
panel rebase only the field edited (`Scene::rebaseSimulationSceneDefault()`)
while the simulation is paused, so a paused edit survives Stop and a save. The
same edits made while playing are simulated values and revert on Stop.

Deleting a node in the editor removes its entry
(`SimulationBaseline::forgetTransform()` from `Scene::onNodeDestroy()`).

## Saving

While a baseline is active, `EditorComponent::saveToXML()` writes a node's
default transform instead of its live one, and `Scene::saveXML()` writes the
default time of day, sun date and day/night time factor. A scene saved while playing or paused is
therefore the same as one saved after Stop.

The save cache (`Saves/<scene>/current_save.sav`) belongs to game mode. When
the editor is running, or this launch resolved editor startup to open, the
cache is not applied in `Project::setActiveScene()`, not autosaved in
`ProjectManager::frameEnded()` and not written at exit in `Kernel::onLoop()`.

## Budget and inspection

Desktop tier, not yet measured:

- **Time:** capture and reset each finish within 2 ms for 10,000 nodes,
  excluding the systems' own reset hooks. Neither runs inside the fixed update.
- **Memory:** about 64 bytes per node while the baseline is active (40-byte
  `TransformValues`, 8-byte GUID, lookup entry). Nothing when Stopped.
- **Per frame:** no work and no allocation.
- **Inspection:** a reset logs one `[SimulationReset]` console line with the
  `Stats` fields, and the editor shows the restored node count in its status
  bar.

## Smoke flag

`--smokeResetSimulationAt=<present>` (`-ResetSimulationAt <present>` in
`Tools/FrameworkSmokeTest.ps1`, diagnostic runs only) requests a reset from
`ProjectManager::frameStarted()` once that many scene presents have happened,
then begins the simulation again. `RenderSmokeTest::ResetSimulationAtPresent()`
returns the value. The present must be greater than 0 and less than the run's
present target, so at least one frame follows the reset. The flag cannot be
combined with `--smokeEditorPaused` (a Stopped editor has no baseline to
reset) or with `--smokeCameraScript` (the reset restores the player camera the
script drives, so the script time in capture metadata would no longer match
the image). Both the engine and the PowerShell runner reject other values. The run's `console.log` then holds the `[SimulationReset]`
line. The flag does not yet compare the scene with its start state.

## Implemented and planned

Implemented in the first increment: the three editor states, the transform
baseline and editor rebase, rigid body, character and animation reset, time of
day and player cameras, default-aware saving of transforms and time of day,
the editor save-cache rule, and the smoke flag that requests a reset.

Planned, in order:

1. The smoke flag compares the scene XML snapshot taken after the reset with
   the one taken before Play, and fails the run when they differ.
2. Authored fields beyond transforms: every serialised `EditorComponent` field
   is captured generically and rebased when the property window or undo
   changes it. This moves `RENDERING` and the light types to `AUTHORED`.
3. Scene-specific and script state: `WarScene` AI and scores, `LightEngine`
   scripts (re-run the script body), `UNIT`, `NAVIGATION` and `SCRIPT`.
4. Particle emitters (clear live particles, restart from the saved seed),
   audio (stop sound effects, restart the playlist), wind and weather, and
   simulation random seeds. Player-camera track playback already resets (see
   Reset order).
5. Structure: remove nodes the simulation spawned, park and restore nodes it
   removed.
6. Keep simulation state for the selected nodes.
7. Undo of a mid-simulation edit restores the previous default as well as the
   previous live value. Today the value an undo applies becomes the default.
8. Deterministic replay of physics after a reset (Jolt contact cache), with a
   test that two Plays from Stopped produce the same poses.
