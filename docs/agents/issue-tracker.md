# GitHub issue tracker

Issues and specs live in GitHub Issues on `IonutCava/Divide-Framework`.
Pass `--repo IonutCava/Divide-Framework` to `gh issue` commands so they
target this repository from any checkout.

- Fetch a ticket with `gh issue view <number> --json number,title,body,labels,comments`.
- List tickets with `gh issue list`, using `--state` and `--label` as needed.
- Publish a ticket or spec with `gh issue create --title "<title>" --body-file <file>`.
- Post a comment with `gh issue comment <number> --body-file <file>`.
- Use `gh issue edit <number> --add-label <label>` or `--remove-label <label>` to change labels.
- Post the resolution before closing an issue with `gh issue close <number>`.

## Sub-issues and dependencies

- Use `gh issue create --parent <parent>` for a new sub-issue or
  `gh issue edit <parent> --add-sub-issue <child>` for an existing one.
- Record blockers with `gh issue create --blocked-by <numbers>` or
  `gh issue edit <child> --add-blocked-by <blocker>`. A ticket is ready
  when all its blockers are closed.

## Pull requests

**PRs as a request surface: no.**

## Wayfinding

Before creating a map or ticket, check that its Wayfinder label exists.
Create missing labels with `gh label create <label> --repo IonutCava/Divide-Framework`.

Use one issue labelled `wayfinder:map` for the map. Link tickets as
sub-issues and label each with `wayfinder:<type>` using `research`,
`prototype`, `grilling`, or `task`. Select the first open, unassigned
ticket in map order with no open blockers. Assign it to yourself to
claim it. To resolve it, post the answer, close the ticket, and add
a short summary and a link to the map's Decisions-so-far section.
