---
id: ADR-0046
title: A console comes back with its cursor and its colour
status: accepted
date: 2026-12-31
paths:
  - "uts/os/io/tty.c"
---

# ADR-0046: A console comes back with its cursor and its colour

## Context

**What is wrong.** kappara has four consoles on one screen. Ctrl-X and a number from 0 to 3 shows
another one, and kappara draws it from what it remembers: every sign with its colour, and the place of
the cursor. It remembers two things more, but does not send them: the colour of the *next* sign, and
whether the cursor shows.

**How to see it.** The terminal of the iPhone app, with the kernel of 2.0.40 (`892748b`):

| what you do | what comes |
|---|---|
| `vi /etc/motd`, Ctrl-X 2, Ctrl-X 0, `:q` | the prompt stands in inverted colours |
| `kc`, Ctrl-X 2 | the shell there has no cursor |

**Why.** A terminal has one colour for what comes next, and one switch for the cursor, not one for each
console. The last thing that kappara draws of `vi` is its bar, inverted, and the terminal stays at
"inverted". `kc` switches the cursor off, and nobody switches it on for the next console. The fault is
as old as the consoles (2026-06-09, `9f5cc01`).

**Where.** `tty_repaint()` in `uts/os/io/tty.c`.

**What the standard says.** [xterm's list of codes](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html)
has `ESC [ ? 25 h` and `l` for the cursor, from the VT220. With `ESC [ ? 1049 h` a program takes the
whole screen, and the terminal saves the cursor; `l` brings it back. An xterm saves the colour with
it (tried with version 390), the terminal of the app does not. So there must be no colour when kappara
sends this code, and none after it. Otherwise the colour of one console comes up on another.

## Decision

**1. At its end `tty_repaint()` sends the colour of the next sign, and whether the cursor shows.**

**2. It begins without a colour**, before and after the code for the whole screen.

```diff
  /* uts/os/io/tty.c, tty_repaint() */
+ tty_emit_str("\x1b[0m");
  tty_emit_str(v->full ? "\x1b[?1049h" : "\x1b[?1049l");
- tty_emit_str("\x1b[2J\x1b[H");
- tty_emit_str("\x1b[0m");
+ tty_emit_str("\x1b[0m\x1b[2J\x1b[H");
  ...                                       every sign, and the place of the cursor, as before
+ tty_emit_look(&v->pen);
+ tty_emit_str(v->cursor_visible ? "\x1b[?25h" : "\x1b[?25l");
```

The lines that send a colour are needed twice now. So they move into a function, `tty_emit_look()`.

**3. `make smoke-terminal` compares both consoles at each change**: every sign with its colour, the
place of the cursor, whether it shows, and the colour of the next sign. New in it is a prompt in the
colour that a file has left.

**Files, 7 in all:** `uts/os/io/tty.c`, `tools/test-terminal.py`, `docs/ARCHITECTURE.md` (one sentence),
`docs/BUILDING.md` (the line about the test), this ADR, its link in `.claude/rules/`, its line in
`docs/ADR.md`.

**Not changed.** kappara remembers more that it does not send: which rows scroll (`ESC [ 2 ; 20 r`),
that a line stops at the right edge (`ESC [ ? 7 l`), and that the last column is just full. Inverted
blanks at the end of a row are not drawn again either. No command of kappara uses the first two or the
last.

**Done means.**

| check | what has to come out |
|---|---|
| the two cases above in real QEMU, read by the app's own terminal | a plain prompt, and a cursor |
| six kernels, in each of which one part of the repair is missing or wrong | `make smoke-terminal` finds each one |
| `make test`, `make smoke-ami` | pass |

## Consequences

- A change of the console sends 20 bytes more, a few more with a coloured prompt. Nothing else is touched, so
  nothing else gets slower.

## Alternatives

- Let `vi` and `kc` clean up: they do not learn that another console is shown.
- Reset the terminal with `ESC c` at each change: it brings the cursor back, but not the colour that a
  program has set.
