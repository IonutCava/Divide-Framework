# 0020 · Simulation reset (Play, Pause and Stop)

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. Item 12 is planned.

## Context

The editor had two simulation states, Play and Pause, and Pause doubled as the edit mode. Nothing returned a scene to its loaded state short of reloading it. Bodies stayed where they fell, saving after a run wrote simulated transforms into the scene XML, and the autosaved `UserData/Saves/<Project>/<Scene>/current_save.sav` brought the previous session's simulated transforms back on the next load.

## Decision

1. **Three states.** The simulation is Stopped, Playing or Paused (`SimulationState`). Stopped and Paused are edit states. Play from Stopped begins the simulation; Play from Paused only resumes. A step while Stopped begins the simulation and leaves it Paused. Stop returns the scene to its defaults.
2. **Defaults are the authored scene.** The defaults are the scene XML plus every editor edit. They never include simulated values or the save cache.
3. **An editor edit becomes the default, only for what it touched.** Untouched parts still reset, and an edit is an absolute placement, not an offset. Nodes the editor creates join the defaults whole, and deleted nodes leave them. Simulation code, such as physics write-back, scripts, AI and game code, never changes the defaults.
4. **No structural or authored edits while Playing.** Reset restores local transforms, not parents, so the editor does not offer reparenting while Playing. A reparent in an edit state gives the node a default that keeps its authored world pose under the new parent's authored pose, so simulated motion of either parent does not leak into it. Where no such default exists, for example under a parent with an authored scale of zero, the node keeps its parent. Transform edits, undo and redo work only in the edit states; undoing an edit also restores the default it replaced. The editor does not add or remove nodes while Playing. Scene-value edits while Paused become defaults; the same edits while Playing are simulated values and revert on Stop.
5. **Stop resets in place, outside the fixed update.** The scene is not reloaded, so Stop is immediate and keeps the selection, undo history and loaded resources. The reset applies at a frame start. Physics must treat restored poses as new start poses, not as simulated motion. The play-mode physics tools drop their grabs and remove the nodes they spawned. A screen fade the scene started is cleared before the scene's reset hooks run, so a fade a hook starts survives. A project-authorised scene script restarts with a fresh Luau state, so globals from the Play run do not carry over. If that restart fails to evaluate, the failed instance is discarded, the failure is logged to the reset caller, and the scene continues without a script update rather than keeping the previous run's globals. The next Play retries the restart. Reset restores local transforms before hooks can read them and reapplies them afterward. Scene script initialization publishes native writes only on successful evaluation. Gameplay reset starts a fresh run, while editor Stop ends the run.
6. **Every component type declares a reset policy.** A coverage test fails for a type without one and when the set of unsupported types changes.
7. **Save writes defaults.** A save while Playing or Paused equals a save after Stop.
8. **The save cache is a game-mode feature.** With the editor running, or opening at startup, `current_save.sav` is neither applied nor written, with one exception: when a scene opens in the editor, or the editor opens on it, the editor voids the object moves it left in the save and its backup. The rest of both files stays as it was, so the next game starts with every object where the scene file has it and keeps its progress. An unsaved move that is still in the scene when the editor closes, one the game save restored included, can enter a later game save of that session. It lasts until the editor next opens the scene. The save holds the move as the editor made it, wherever the game has taken the object since. Scene activation captures the defaults before it applies the cache, so Reset returns to the authored scene, not to the checkpoint.
9. **Reset is an engine feature.** It lives in `Scene`, works without the editor, and games can use it for "restart level". The smoke runner can request a reset.
10. **Never reset:** the editor camera, selection, undo history and render or debug toggles.
11. **Gameplay changes to scene membership last for one run.** At frame end, removing an authored node detaches its subtree from simulation and lookup while retaining its resources and identity. Stop restores those subtrees and destroys gameplay spawns before the next baseline capture. A node can opt out of being restored, as the ones the physics tools spawn do. Editor creations and deletions in edit states persist. Generated model children follow their owner. Authored nodes cannot move under temporary parents. Saves include retained authored nodes and omit gameplay spawns. Retention trades memory until Stop for preserving unsaved edits and component identity.
12. **Planned:** reset every authored editor field, scene state, script state beyond the scene script, particles, audio, weather and random seeds, so every Play from Stopped runs the same way.

## Consequences

- A system that changes scene state during the simulation needs a reset policy and, where it holds state, a reset hook.
- Scenes reuse contiguous buffers for defaults until unload. Games without an editor also retain a baseline so a loaded checkpoint cannot replace the authored starting state.
- Editor code that changes a node must report the edit; simulation code must not.
- Mid-simulation saves and the save cache behave differently for editor users than for games.
