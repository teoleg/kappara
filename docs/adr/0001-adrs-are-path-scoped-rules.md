---
id: ADR-0001
title: An accepted ADR is a rule linked into .claude/rules
status: accepted
date: 2026-12-24
paths:
  - "docs/adr/**"
  - ".claude/**"
---

# ADR-0001: An accepted ADR is a rule linked into .claude/rules

## Context

The next stretch of work (floating point, large files, real RAM sizing,
SMP, then running a model) is full of decisions that later changes must
not quietly undo.  Today such decisions live in commit bodies and in the
"Hot bug-class reminders" list in `CLAUDE.md`, which loads in every
session whether or not it is relevant.

Two earlier projects tried ADRs:

- **hoshen** generates an index, a constraints file and (proposed) a
  full-text file, and imports them into every session.  Its ADR-0005
  budgets 20,000 tokens for that and names path-scoped rules as the way
  out once the budget is reached.  It also builds a UI and an agent
  runner around approval.
- **urim** scopes its rules by path, and blocks edits to validated code
  unless an accepted ADR names the file.

Claude Code now covers most of what hoshen's generator was for.  Files in
`.claude/rules/` load only when a file matching their `paths` is touched,
may be symlinks, and ignore frontmatter keys other than `paths`.

Checked in this repo on 2026-12-24 with a throwaway ADR: reading
`uts/aarch64/switch.S` loaded a linked ADR scoped to it.  An unlinked,
proposed ADR with the same scope did not load.

## Decision

1. ADRs live in `docs/adr/NNNN-short-slug.md`.  Frontmatter is `id`,
   `title`, `status`, `date`, `paths`, and `supersedes` when it applies.
   Sections are Context, Decision, Consequences, Alternatives.
2. Status is `proposed`, `accepted`, `rejected` or `superseded`.
3. **The link means "in force".**  Accepting an ADR adds
   `.claude/rules/NNNN-short-slug.md -> ../../docs/adr/NNNN-short-slug.md`.
   Superseding it removes the link.  This is the `/etc/init.d` and
   `/etc/rc2.d` arrangement from SVR4: the file is the content, the link
   turns it on.
4. The owner accepts.  Claude drafts ADRs as `proposed`, and changes the
   status and adds the link only after the owner says so.
5. An ADR is for a choice that is expensive to reverse or that spans
   files: a register-save policy, an on-disk format, a lock order, an ABI.
   Bug fixes and single-command changes do not need one.
   *Changed by the owner on 2026-12-26: a fix of a serious problem gets one too.*
   *Changed by the owner on 2027-01-01: everything gets one, and nothing is
   built or tested before it is accepted (`CLAUDE.md`).*
6. `paths` must name real files or directories.  An ADR without `paths`
   loads in every session, so that needs a reason in the text.

## Consequences

- No generator, no index to go stale, no CI job, no Node dependency.
- An ADR's full reasoning is present exactly when its code is open.
- Loading is triggered by reading or editing a file.  Work that never
  opens a matching file never sees the ADR.  Rules that apply everywhere
  (slab memory is not zeroed, refcounts are atomic) stay in `CLAUDE.md`.
- Frontmatter is stripped on load, so the text must not rely on the
  reader seeing `status`.
- Point 4 is a convention, not enforced.  The pull request is the
  backstop: a new link in `.claude/rules/` is visible in the diff.
  *Changed by ADR-0017 on 2026-12-27: `tools/adr-gate.py` checks it
  at every commit and push.*

## Alternatives

- **Load every ADR in every session (hoshen ADR-0005).**  Costs grow with
  each decision and most of the text is irrelevant to any one task.
- **Require an approved ADR for all work (hoshen ADR-0001).**  Too heavy
  for a one-person kernel where most commits are fixes.
- **Block edits with a hook (urim).**  Worth adding later for a file that
  keeps getting broken.  Nothing here has shown the need yet.
  *Changed by ADR-0017 on 2026-12-27: a hook checks each commit and
  push.  Edits are still not blocked.*
