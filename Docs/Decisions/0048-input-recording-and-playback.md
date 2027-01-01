# 0048 · Input recording and playback

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Gameplay checks need the same keyboard and mouse input on every run, whether a person recorded it or an author wrote it. Replaying it after the editor, GUI or bindings have handled it would skip the layers that turn device input into gameplay.

## Decision

Record and replay at the [Kernel](../../Source/Core/Kernel.cpp) input entry, before the editor, GUI and scene route an event. Stamp each event with the first [fixed tick](0002-physics-step-coupling.md) that sees it and deliver it at the start of that tick, before scene input is processed. This holds whether window events are polled before or after the frame's ticks. While a playback runs, drop real keyboard, mouse, gamepad and text input; window events still arrive. Release real keys and buttons that are held when a playback starts, centre gamepad sticks and triggers, and swallow the real releases whose presses the consumers never saw, so no input stays down or is released twice.

An [input script](../../Source/Core/Headers/InputScript.h) is the text form of a recording. Recordings save to it and authored scripts compile to the same event list. Keep it separate from per-tick gameplay commands recorded after bindings. Editor builds toggle a recording with a [hotkey](../../Source/EngineConfig.h) that is never recorded. They save it under `UserData/` by project and scene, following [0037](0037-checkout-layout.md).

See the [recorder and player](../../Source/Core/Headers/InputRecording.h) and their [tests](../../Source/UnitTests/Test-Engine/InputScriptTests.cpp).

## Consequences

Bindings and mouse sensitivity are part of what a replay exercises, so changing them can change its outcome. Gamepad, joystick and text input are not recorded yet. Mouse input in detached editor windows is left out and counted, because a playback delivers everything to the main window. Absolute mouse coordinates need the same window size, so a playback refuses a different one instead of rescaling. A hotkey recording starts in the middle of a session, so its first tick depends on the state the scene was in. A recording continues across a scene switch and saves under the scene it started in. A key still held when a playback ends acts again from its next automatic repeat. Modifier keys may not repeat, so they also come back with the first key or button event that carries them. A mouse or gamepad button held through the end has no repeats, so it must be pressed again. A gamepad stick or trigger held through the end acts again from its next movement. Connecting or disconnecting a device still reaches the scene during a playback, and disconnecting a gamepad stops the movement of the player that used it.
