---
id: ADR-0017
title: Every commit names the owner's yes, and a script checks it
status: accepted
date: 2026-12-27
built: no
paths:
  - "CLAUDE.md"
  - "docs/ADR.md"
  - "docs/adr"
---

# ADR-0017: Every commit names the owner's yes, and a script checks it

## Context

Twice on 2026-12-26 Claude went ahead without the owner's yes: it wrote and pushed ADR-0016 as a
proposal before its text was shown, and it began on a new system call without an ADR.

The rule exists (`CLAUDE.md`: "ask before changing anything"; an ABI choice gets an ADR).  Nothing
checks it.

- **What works:** an accepted ADR is linked into `.claude/rules/`, and Claude gets its whole text when
  it opens a file the ADR covers.  So a decision that was already made is kept.
- **What is missing:** nothing checks that a *new* change has an ADR, or the owner's yes.  That half is
  only words in `CLAUDE.md`.  ADR-0001 says so itself: "a convention, not enforced".  It left "block
  with a hook" for later, with the words "nothing here has shown the need yet".  That day showed the
  need.
- The repository had no `.claude/settings.json` at all, so the app enforced nothing.

Claude Code can run a script before a command and refuse the command.  The documentation says that a
cloud session with one repository reads such a hook from `.claude/settings.json`.  *Not yet tried
here.*

## Decision

1. **Every commit says which yes it rests on**, in its last line: `ADR: 0016`, or
   `Owner-said: "streams yes"`.
2. **A commit that changes one of these needs an accepted ADR**, the first form:
   - system call numbers: `include/kappara/abi/`
   - what a program can call: `lib/libc/include/`
   - device numbers: `include/kappara/io/cdevsw.h`, `include/kappara/fs/bdevsw.h`
   - the format on disk: `include/kappara/fs/kfs.h`
   - what the kernel and the app's model device say to each other: `include/kappara/io/model_req.h`
   - which registers are saved: `uts/aarch64/switch.S`, `uts/aarch64/vectors.S`
3. **A commit that accepts an ADR** (status `accepted`, new link in `.claude/rules/`) carries the
   owner's words too.
4. **A script, `tools/adr-gate.py`, checks points 1 to 3.**  Claude Code runs it before every
   `git commit` and `git push`, and refuses with the reason.
5. **`CLAUDE.md` gets one sentence** in the first house rule: when what the owner asks for needs an
   ADR, the request is the yes for writing the proposal, not for building.
6. This replaces the "no hook" of ADR-0001.  The rest of ADR-0001 stays.

## Consequences

- A change to the ABI cannot be committed or pushed without an ADR that the owner accepted.
- The owner can read in `git log` which of their words each commit rests on.
- The check comes at the commit, not at the first edit.  Claude can still change files in its working
  copy; they cannot reach GitHub.
- The script runs in the same machine as Claude does.  It stops forgetting, not bad intent.  Plan mode
  in the app stays the owner's hard stop.
- One more line in every commit message.

## Alternatives

- **Sharper words in `CLAUDE.md` only.**  No work.  Words were there on that day.
- **Check only the ABI files (point 2), without point 1.**  Fewer lines in commits.  A change like
  `/proc/streams` would not be checked.
- **Plan mode for everything.**  The app's own gate, already there.  The owner approves every plan,
  also for reading and testing.
- **Ask in the app before every edit.**  The documentation does not say whether a cloud session shows
  that question, and Claude changes many files with scripts, which it would not see.
