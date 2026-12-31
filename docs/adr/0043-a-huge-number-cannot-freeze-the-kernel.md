---
id: ADR-0043
title: A huge number in a terminal code cannot freeze the kernel
status: accepted
date: 2026-12-31
paths:
  - "uts/os/io/vt.c"
---

# ADR-0043: A huge number in a terminal code cannot freeze the kernel

## Context

**What is wrong.** Text can have codes for the terminal in it. `ESC [ 5 @` means: make room for 5
signs. kappara's kernel reads these codes too, so that it can draw each console again. It takes any
number. One above 2,147,483,647 can become negative, and then the kernel writes outside of the
memory for the screen.

**How to see it.** Real QEMU, the kernel of 2.0.37, a file with one such code, shown with `cat`:

| the file has | kappara |
|---|---|
| `ESC [ 5 @` | goes on |
| `ESC [ 4294966296 @` | does not answer any more |
| `ESC [ 2294967296 @` | does not answer any more |
| `ESC [ 2294967296 P` | does not answer any more |
| `ESC [ 4294966296 P` | goes on |

Any text on the screen can do it: a file, what a server sends, a program, somebody who is logged in
with telnet. The fault has been there since the first version of this terminal (2026-06-09,
`d50dd22`).

**Where.** `vt_feed()` in `uts/os/io/vt.c`, line 594, reads the number. `vt_dispatch_csi()` uses it
for the codes `@` and `P` without looking whether it is negative.

**What the standard says.** [Each terminal decides itself](https://vt100.net/emu/dec_ansi_parser)
how long such a code may be. The app's own terminal, `ios/app/vt.c`, has the limit that is proposed
here.

## Decision

**1. A number stops growing at five digits.** No screen of kappara has more than 132 columns.

```diff
  /* uts/os/io/vt.c, vt_feed(): the digits of a number */
  int idx = v->n_params - 1;
- v->params[idx] = v->params[idx] * 10 + (b - '0');
+ if (v->params[idx] < 10000)
+ 	v->params[idx] = v->params[idx] * 10 + (b - '0');
```

**2. The kernel's own test of the terminal** at every start, `vt_selftest()` in the same file, gets
such a number too, about 10 lines.

**What you see then:** the text appears, and kappara goes on.

**Files, 5 in all:** `uts/os/io/vt.c`, `docs/ARCHITECTURE.md` (one line), this ADR, its link in
`.claude/rules/`, its line in `docs/ADR.md`.

**Not changed:** everything else that the terminal does.

**Done means.**

| check | what has to come out |
|---|---|
| the five files above, real QEMU | the text appears, and kappara answers |
| 24 million bytes of random text and codes, with numbers of any length, on a PC that checks every address | no fault. Today there is none as long as numbers have up to four digits |
| `make test`, `make smoke-ami` | pass |

## Consequences

- One comparison for each digit in a terminal code.
- The app's terminal is not touched. ADR-0042, step C, would make one of the two.

## Alternatives

- Look for negative numbers at `@` and `P` only: then the next code that somebody adds has the same
  fault.
- Leave it: then one line of text can stop the machine.
