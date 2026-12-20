---
name: divide-issues
description: Read, triage and manage GitHub Issues, specs, blockers and Wayfinder maps for IonutCava/Divide-Framework.
---

<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Work with Divide issues

Use [GitHub Issues](https://github.com/IonutCava/Divide-Framework/issues) for requests and specs. Read the full issue, labels, linked work and comments before proposing a change. Use the [glossary](../../../Docs/Glossary.md) and verify paths against the checkout.

With GitHub CLI, always target the upstream repository explicitly, including from forks. Set `ISSUE_NUMBER` to the requested number before reading an issue.

```sh
gh issue list --repo IonutCava/Divide-Framework --state open
gh issue view "$ISSUE_NUMBER" --repo IonutCava/Divide-Framework --json number,title,body,labels,comments
```

- Apply the [triage label mapping](../../../Docs/Agents/triage-labels.md) and retain unrelated labels. Identify the missing evidence for `needs-info` or the concrete handoff for a ready ticket.
- Publish, assign, relabel, comment or close only within the user's authorisation. Check existing issues and labels before creating anything. With `gh`, use `--body-file` for multiline content.
- Keep parentage and blocking separate. For a new issue use `--parent` or `--blocked-by`. For existing issues edit the parent with `--add-sub-issue` or the dependent with `--add-blocked-by`. Confirm the relationship after editing.
- Record the resolution and verification before closing. Report the issue link and outstanding blockers.

## Wayfinder

For a Wayfinder request, use one `wayfinder:map` issue. Link ordered sub-issues labelled `wayfinder:research`, `wayfinder:prototype`, `wayfinder:grilling` or `wayfinder:task`. Check label availability before filing. Pick the first open, unassigned ticket in map order with all blockers closed. Recheck before claiming. After resolving it, add the answer and ticket link to the map's Decisions-so-far section.
