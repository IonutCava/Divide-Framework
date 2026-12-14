# Copilot Instructions for Divide-Framework

Read and follow [`AGENTS.md`](../AGENTS.md) for shared project conventions, documentation, and validation guidance.

Follow applicable `.github/instructions/*.instructions.md` files. Use the [component map](../docs/architecture/index.md) to find source and [task guides](../AGENTS.md#task-guides) for procedures.

## Agent selection

Use the [architect](agents/architect.agent.md) once when the cause is unclear, a design choice is needed or the change has significant cross-system, lifetime, concurrency, data-flow or API implications.

Implement clear, local changes directly. When using the architect, give its spec and only the necessary context to the [implementer](agents/backend-worker.agent.md). Keep the required independent review. Add parallel agents or extra reviews only for an independent question or a concrete blocker.
