---
id: ADR-0011
title: No command loses part of a file without saying so
status: accepted
date: 2026-12-26
paths:
  - "user/init.c"
  - "cmd/cp.c"
  - "cmd/mv.c"
  - "cmd/text.h"
  - "cmd/vi.c"
  - "cmd/ked.c"
---

# ADR-0011: No command loses part of a file

## Context

- `vi` and `ked` hold 64 lines of 119 letters.  They open a bigger file without a warning, and saving it
  throws the rest away.
- `cp` and `mv` onto a file that exists and is longer leave its old end behind the new text.
- `vi` leaves with `:wq` even when saving failed.

## Decision

1. **An editor refuses a file that it cannot hold completely**, and says why.
2. **A command that replaces a file empties it first** (`O_TRUNC`).
3. **`mv` removes the old file only after all of it is written.**
   *2026-12-30: on one disk nothing is written again, the file gets its new name with `rename`
   (ADR-0035).*
4. **An editor stays open when saving failed**, and says so.

## Consequences

- Bigger files cannot be edited until the editors can hold them.  `more` and `cat` still show them.
  *2026-12-28, as the owner wished: they hold them now, up to a new limit (`docs/VI.md`, "Limits").*
- `cp` and `mv` refuse to copy a file onto itself, which would now empty it.  `kc` too.
- `ftpd` says when an upload broke off in the middle, instead of "complete".
- `tools/test-files.py` tries all of it, on a full disk too.
- When the disk is full, `cp` onto an existing file loses the old one.  It says so, as in Unix.

## Alternatives

- **Bigger buffers in the editors.**  Useful too, but there would still be a limit, and the same loss beyond it.
- **Open such files for reading only.**  Friendlier, and more work.  Possible later.
