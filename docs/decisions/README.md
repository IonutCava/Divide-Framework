# Decisions

This folder records durable architectural decisions and contracts that several
agents or contributors must build against.

- Write the decision before the code that depends on it, and update it in the
  same commit as any code that changes it.
- Use one file per decision, named `NNNN-short-title.md` with a zero-padded,
  increasing number.
- Each record states the context, the decision, and its consequences. Mark
  whether the behavior is implemented or planned, and reference only existing
  source paths and symbols.
- Supersede a decision by adding a new record that links to the old one rather
  than rewriting history.
- Subsystem behavior that is already implemented belongs in
  [`docs/architecture/`](../architecture/index.md).
