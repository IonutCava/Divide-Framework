# Audio

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Scope and ownership

- `Source/Platform/Audio/SFXDevice.cpp` and `Headers/SFXDevice.h`: the engine-facing
  audio device, music playlists and `MusicAdvanceState`.
- `Source/Platform/Audio/Headers/AudioAPIWrapper.h`: the backend interface and
  `EnsureAudioLoaded`, the shared clip-loading policy.
- `Source/Platform/Audio/sdl_mixer/SDLWrapper.cpp`: the only working backend
  (SDL3_mixer). `fmod/` and `openAl/` are empty stubs.
- `Source/Utility/XMLParser.cpp` (`loadMusicPlaylist`): reads a scene's
  `musicPlaylist.xml` and resolves each `src` under `Paths::g_musicLocation`
  (`assets/music`).
- `Source/UnitTests/Test-Engine/AudioTests.cpp`: `[audio]` tests for the playlist
  advance and loading policies.

`SDL_API` retains a reference to its owning `SFXDevice` for callbacks and
playback control. The backend is closed and destroyed while its owner is still
alive, including when `PlatformContext` resets its device pointer. Stopping
music during teardown must also tolerate a mixer that was never initialized.

## Music playlists

`Scene::addMusic` creates one owned `AudioDescriptor` handle per track name in
`SceneState::music`. A repeated name keeps the first track and releases the handle the
duplicate call acquired. `Scene::unload` calls `Scene::releaseMusic` once the scene's
pending loads have finished: for each handle it first calls `SFXDevice::removeMusic`
(which drops it from every playlist, stops the current playlist if affected,
and evicts the backend's cached audio), then `DestroyResource`, then clears the
scene's list. A handle whose load
failed was already released by the resource cache; the generation check makes the
second release a no-op. `ScenePool` unloads every scene on shutdown, so no theme handle
outlives the cache.

`Scene::onSetActive` stops the current music, rebuilds the playlists from the
scene state and plays playlist 0. A track that ends on its own advances the
playlist at the next `SFXDevice::frameStarted`; a single-track playlist restarts
the same track. Background music is not looped through `AudioDescriptor::isLooping`,
so multi-track playlists can advance.

During startup, `Kernel` holds music playback until the splash handoff presents
a scene frame that passes the drawable-stability and real-scene-draw readiness
checks. While the splash is up, a music request loads its initial track into the
backend cache. The latest pending request starts from that cache on the next
frame after successful presentation releases the gate. If the clip failed to load,
the handoff stays silent and a later playback request can retry the load. If startup
never presents a ready scene frame, its music stays silent. Outside that startup
gate, music requests play immediately.

`SDL_API::stopMusic` stops a playing or paused track and marks the stop as
intentional with `SFXDevice::ignoreNextMusicFinished`, so it never advances the
playlist. The active-track check, the ignore arm, and `MIX_StopTrack` run under
`MIX_LockMixer` so a natural finish cannot race between them. SDL3_mixer fires
the stopped callback synchronously for an immediate stop (the mixer lock is
recursive), so the flag is always consumed by that stop.

`SFXDevice::playSound` restarts a clip that is already playing: each cached
sound owns one `MIX_Track`, and a repeated play reuses that entry's channel slot
instead of occupying another.

The editor pauses audio while Scene View playback is paused, including during
frame stepping. A paused startup sets this state before the first scene starts
its playlist. Play resumes the current music and allows new sound effects.
Entering the paused state stops active one-shot sounds, pauses looping sounds,
and drops new one-shot requests until Play. Resuming restarts active looping
sounds and music unless music is explicitly held paused. Audio playback
commands entered in the console while paused are also ignored.

A scene switch still starts the new playlist. Tracks started while paused
inherit the paused state under `MIX_LockMixer`. An explicit
`SFXDevice::pauseMusic` also holds music paused until `SFXDevice::resumeMusic`.

## Music configuration

`Configuration::audio.enableMusic` (`<audio><enableMusic>` in `XML/config.xml`,
default `true`) controls all music playback. `SFXDevice::musicEnabled` reads it,
and while it is `false`, `SFXDevice::playMusic` neither plays nor preloads a
track. A playlist request then returns `false` and does not become the current
playlist. Stop requests and sound effects are unaffected.

The editor toggles it from **File > Options > Music** through
`SFXDevice::setMusicEnabled`, which marks the configuration changed so the
choice is saved. Disabling stops the current track; enabling restarts
playlist 0 of the active scene.

Smoke runs set `audio.enableMusic` from `RenderSmokeTest::MusicRequested()`, so
music is off unless `--smokeMusic` (`-Music` on `Tools/FrameworkSmokeTest.ps1`)
is passed. The override stays in memory; `config.xml` is not rewritten.

## Sound effects and loading

`SFXDevice::playSound` plays a one-shot clip. `SFXDevice::preloadSound` decodes it
ahead of time; call it outside input handling, for example from a scene's
`onSetActive`, so the first play does no file I/O.

Both music and sounds load through `EnsureAudioLoaded`:

- A loaded clip stays cached until its `AudioDescriptor` is marked dirty, which
  releases it and loads again.
- A clip that fails to load is retried on the next request that can load clips,
  so it recovers once the file becomes readable. The splash handoff consumes
  cached clips only. Only the first failure after a descriptor change is
  logged. A missing or broken file never stops the engine.

## Selection sound (WarScene)

`Scene` calls `onSelectionGestureComplete(idx, simulationPaused)` only when the
drag-select input action ends a gesture that was actually dragging and that made
or confirmed a selection. A click counts when `findSelection` succeeds; a box drag
counts only when it replaced the selection itself, not when locked nodes were left
in place. Focus loss and the editor-focus early-out never call it.

`WarScene` owns the policy: it plays `assets/sounds/beep.wav` when a selected node
is one of its AI agents (`WarScene::findAI`) and the gesture did not start while
the editor had the simulation paused. It preloads the clip in
`WarScene::onSetActive`.

## Budgets

- Frame time: `SFXDevice::frameStarted` does one atomic exchange per frame. Music
  and sound calls run only on events (scene activation, track end, mouse-up), and
  a cached clip plays without file I/O or allocation in engine code. The selection
  check runs once per mouse-up and scans both WarScene armies per selected node.
- Memory: each music track keeps its whole encoded file in RAM while cached
  (`assets/music/background_music.ogg` is about 1.9 MB). Each sound keeps its
  decoded PCM and one `MIX_Track`; `beep.wav` is a 0.56 s mono clip, well under
  32 KB decoded.

## Known limitations

- Cached clips are released only in `SDL_API::closeAudioAPI`, not when a scene
  destroys its audio handles.
- There is no audio debug view or smoke-readable counter yet.
- The selection sound's clip name is a constant in `WarScene.cpp`, not scene data.
