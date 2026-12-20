# 0036 · Checkout layout and local state

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

The launcher, engine, tests and tools share a checkout root. Saving preferences into versioned inputs
makes a normal run change the next developer's defaults. Cleaning a build must preserve authored work.

## Decision

Keep shared inputs at the root under `Assets/`, `Config/` and `Projects/`. Keep code in `Source/`,
development tools with their inputs in `Tools/` and engineering guidance in `Docs/`. Use PascalCase
for these directories and their structural children. Preserve project identifiers, vendor trees and
names required by external tools. Match path spelling exactly on every filesystem.

Each checkout owns disposable `Output/` and persistent `UserData/`. Neither belongs in Git.
Store preferences separately from shared defaults so a new default reaches users who never changed it.
Keep saves separate by project and scene. Smoke runs use shared inputs and explicit run settings, without
reading or writing personal state. Keep supervised evidence and cross-checkout GPU coordination external.

## Consequences

Worktrees can use different preferences. Local state must be backed up before discarding a worktree
or cleaning ignored files. A coordinated path change updates all readers, writers and validation together.
Do not maintain alternative spellings or aliases.

See [runtime paths](../../Source/Platform/File/FileManagementPaths.cpp) and the [component map](../Architecture/index.md).
