# 0017 · Input and mouse ownership

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Fullscreen, camera look and editor drags can overlap. Restoring another owner's state can trap the cursor, swallow a release or re-enable a closed editor.

## Decision

Keep temporary [consumer exclusion](../../Source/Core/Headers/InputConsumerLock.h) independent of each consumer's enabled state. Consumers [request text input](../../Source/Core/Headers/TextInputRequests.h) instead of switching it on a window directly, so one letting go cannot silence another. Fullscreen owns window grab. Local players share [relative camera look](../../Source/Scenes/Headers/CameraLookLock.h). Keep coordinate remapping and button-release cleanup available during a drag without allowing locked-out consumers to act.

## Consequences

Releasing one player's look must respect other players. Release capture on its original window when focus or scene ownership changes. Avoid warping the cursor on focus loss or reacquiring it without fresh input.
