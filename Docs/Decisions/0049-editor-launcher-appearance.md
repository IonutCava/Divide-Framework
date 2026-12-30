# 0049 · Editor and launcher appearance

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

The [standalone launcher](../../Source/ProjectManager/ProjectManager.cpp) had its own colours and
fonts and ignored the theme and UI scale chosen in the [editor](../../Source/Editor/Editor.cpp).

## Decision

Both programs apply the [same style](../../Source/Editor/EditorAppearance.cpp) to their own ImGui
contexts. This code stays independent of editor windows so the launcher can use its SDL renderer
without constructing an editor. Each program handles its own window sizing, input and font atlas.

The programs share the saved theme through the [personal editor settings](0037-checkout-layout.md).
The launcher changes only the theme there. The editor keeps a newer launcher choice when it saves
unrelated settings. Each program reads preferences at startup and follows OS changes in System mode.
The editor owns UI scale and the other preferences.

## Consequences

The programs do not lock settings across processes, so overlapping saves can still overwrite each other.
A launcher theme change reaches a running editor only at its next start.
