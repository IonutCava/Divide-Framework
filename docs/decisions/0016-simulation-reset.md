# 0016: Simulation reset (Play / Pause / Stop)

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Status: accepted 2026-12-10. The first increment is being implemented; the
[simulation reset guide](../architecture/simulation-reset.md) says which parts
exist and which are planned.

## Context

The editor had two simulation states, Play and Pause. Pause was also the edit
mode. Nothing could return a scene to the state it had when it loaded, short of
reloading it:

- Physics bodies stayed where they fell, animations stayed where they were, and
  AI and script state carried on.
- Saving the scene after the simulation had run wrote the simulated transforms
  into the scene XML.
- `Saves/<scene>/current_save.sav` was autosaved while the simulation ran and
  applied again at the next scene activation, so the previous session's
  simulated transforms came back on load.

## Decision

1. **Three states.** The editor's simulation control is Play, Pause and Stop
   (`SimulationState::PLAYING`, `PAUSED`, `STOPPED`). Stop returns the scene to
   its defaults. Stopped and Paused are both edit states.
2. **Defaults are the authored scene.** The default state is the scene XML plus
   every editor edit. It never includes simulated values or the save cache.
3. **An editor edit is the new default, and only for what was touched.** An
   edit made at any time (Stopped, Paused or Playing) makes the edited property
   the default. Properties the edit did not touch still reset. Moving a fallen,
   tumbled box keeps its new position after Stop, and its rotation returns to
   the authored one. An edit is an absolute placement, not an offset on the old
   default.
4. **Stop resets in place.** Each simulated system keeps or can rebuild its
   start state and resets on Stop. The scene is not reloaded, so Stop is
   immediate and keeps the selection, the undo history and loaded resources. A
   coverage test fails when a component type has no declared reset policy.
5. **Save writes defaults.** Saving the scene while the simulation is playing
   or paused writes the defaults, never simulated values.
6. **Keep simulation state.** A separate editor action copies the simulated
   values of the selected nodes and their children into the defaults.
7. **The save cache is a game-mode feature.** With the editor open,
   `current_save.sav` is neither applied on scene activation nor written.
8. **Structure resets too.** Nodes the simulation spawned are removed on Stop.
   A default node the simulation removes is parked, not destroyed, so Stop can
   put it back. Nodes added or deleted in the editor stay as edited.
9. **Stop also resets** player cameras and scripted camera tracks, the scene
   clock, time of day, wind and weather, audio, and the simulation's random
   seeds, so every Play from Stopped runs the same way. The editor camera,
   selection, undo history and render or debug toggles are never reset.
10. **Reset is an engine feature.** It lives in `Scene`, works without the
    editor, and the smoke harness gets a flag that plays, resets and checks the
    scene against its start state. Games can call it for "restart level".

## Consequences

- Every system that changes scene state during the simulation needs a reset
  policy and, where it holds state, a reset hook. New component types fail the
  coverage test until they declare one.
- Defaults are captured when the simulation begins and freed when it stops, so
  a stopped scene and a game that never asks for reset pay no memory for them.
- Editor code that changes a node must report the edit so the default follows
  it. Simulation code must not.
- Mid-simulation saves and the save cache change behaviour for editor users, as
  listed above.
