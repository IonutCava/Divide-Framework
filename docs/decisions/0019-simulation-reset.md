# 0019 · Simulation reset (Play, Pause and Stop)

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. The editor states, transform defaults, physics, character, animation, time of day and player camera reset, default-aware saving and the editor save-cache rule are implemented. Items marked planned describe intent only.

## Context

The editor had two simulation states, Play and Pause, and Pause doubled as the edit mode. Nothing returned a scene to its loaded state short of reloading it. Bodies stayed where they fell, saving after a run wrote simulated transforms into the scene XML, and the autosaved `Saves/<scene>/current_save.sav` brought the previous session's simulated transforms back on the next load.

## Decision

1. **Three states.** The simulation is Stopped, Playing or Paused (`SimulationState`). Stopped and Paused are edit states. Play from Stopped begins the simulation; Play from Paused only resumes. A step while Stopped begins the simulation and leaves it Paused. Stop returns the scene to its defaults. Play and Stop both clear queued steps, and a step is used up by the fixed tick that runs it, not by frame end.
2. **Defaults are the authored scene.** The defaults are the scene XML plus every editor edit. They never include simulated values or the save cache.
3. **An editor edit becomes the default, only for what it touched.** A transform edit rebases only the parts it changed (`Scene::rebaseSimulationDefault`). Untouched parts still reset, and an edit is an absolute placement, not an offset. Nodes the editor creates are added whole, and deleted nodes are forgotten. Loading a node from its file outside Play rebases its whole local transform. Simulation code, such as physics write-back, scripts, AI and game code, never rebases.
4. **No structural or authored edits while Playing.** Reset restores local transforms, not parents, so the editor does not offer reparenting while Playing. A reparent made in an edit state rebases the node's whole local transform once the deferred parent change succeeds. Transform fields, undo and redo work only in the edit states. Day/night edits rebase their single field while Paused; the same edits while Playing are simulated values and revert on Stop.
5. **Stop resets in place, at frame start.** The scene is not reloaded, so Stop is immediate and keeps the selection, undo history and loaded resources. A reset is queued and applied at the next frame start, never inside the fixed update. Transforms come back first, then components (rigid bodies, characters, animation), then physics-world bookkeeping. Transforms and bounds are resolved at once, without interpolating from the pre-reset pose, and then come scene values (time of day, sun date, day/night speed, player cameras and their track playback, scene runtime) and finally the scene's own hook. A restored body sits on its node's pose with zero velocity and bookkeeping as if just created, so the next tick does not treat the restore as simulated motion.
6. **Every component type declares a reset policy.** `ResetPolicyFor` names how each `ComponentType` resets (`NONE`, `AUTHORED`, `RUNTIME` or `UNSUPPORTED`). A coverage test fails for a type without a policy and when the set of unsupported types changes.
7. **Save writes defaults.** While a baseline is active, saving writes default transforms, scene values and player camera poses, so a save while Playing or Paused equals a save after Stop.
8. **The save cache is a game-mode feature.** With the editor running, or opening at startup, `current_save.sav` is neither applied nor written.
9. **Reset is an engine feature.** It lives in `Scene`, works without the editor, and games can use it for "restart level". The smoke runner can request a reset at a chosen present.
10. **Never reset:** the editor camera, selection, undo history and render or debug toggles.
11. **Planned.** Generic capture of every serialised editor field, so rendering and light components become `AUTHORED`. Scene, script, unit and navigation state. Particles, audio, wind, weather and simulation random seeds. Removing nodes the simulation spawned and restoring nodes it removed. A "keep simulation state" action for selected nodes. Undo of a mid-simulation edit restoring the previous default. Identical physics after every Play from Stopped (Jolt's contact cache is kept today). A smoke check that compares the scene after a reset with its start state.

## Consequences

- A system that changes scene state during the simulation needs a reset policy and, where it holds state, a reset hook.
- Defaults exist only between begin and the end of the reset, so a Stopped scene, and a game that never asks for a reset, pays no memory for them. Capture and reset do no per-frame work.
- Editor code that changes a node must report the edit; simulation code must not.
- Mid-simulation saves and the save cache behave differently for editor users than for games.
