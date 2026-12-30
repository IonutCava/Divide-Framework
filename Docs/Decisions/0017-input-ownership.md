# 0017 · Input and mouse ownership

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Fullscreen, camera look and editor drags can overlap. Restoring another owner's state can trap the cursor, swallow a release or re-enable a closed editor.

## Decision

Keep temporary [consumer exclusion](../../Source/Core/Headers/InputConsumerLock.h) independent of each consumer's enabled state. Consumers [request text input](../../Source/Core/Headers/TextInputRequests.h) instead of switching it on a window directly, so one letting go cannot silence another. Fullscreen owns window grab. Local players share [relative camera look](../../Source/Scenes/Headers/CameraLookLock.h). Keep coordinate remapping and button-release cleanup available during a drag without allowing locked-out consumers to act.

An isolated editor panel such as [Node Preview](../../Source/Editor/Widgets/DockedWindows/NodePreviewWindow.cpp) owns each mouse press that starts inside it and the matching release. [`Editor::routeIsolatedMouseButton`](../../Source/Editor/Editor.cpp) decides this before focus changes, gizmo input and scene actions, including during a consumer lock. A press that starts in the scene keeps its release in the scene.

## Consequences

Releasing one player's look must respect other players. Release capture on its original window when focus or scene ownership changes. Avoid warping the cursor on focus loss or reacquiring it without fresh input.

A panel press can never pick, drag-select or clear the scene selection, and a release without its matching press does nothing. Focus loss ends a panel gesture and discards its late releases.
