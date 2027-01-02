---
id: ADR-0068
title: While nobody asks, an event is an empty instruction
status: accepted
date: 2027-01-01
paths:
  - "uts/os/core/ftrace.c"
  - "include/kappara/core/ftrace.h"
---

# ADR-0068: While nobody asks, an event is an empty instruction

## Context

Since 2.0.61 each place of an event checks whether somebody wants events, also while ftrace is off (ADR-0067).  For that
it reads a number from memory.  Two threads that only wake each other are about 3 percent slower.  The owner: "yes no
checks just wmpty insteuction".

Linux had the same check and replaced it: "we will patch the 'no-op' in the straight-line codepath with a 'jump'
instruction" ([static-keys.rst](https://raw.githubusercontent.com/torvalds/linux/master/Documentation/staging/static-keys.rst)).
kappara has done this for functions since 2.0.60 (ADR-0065).

## Decision

### 1. What stands in the kernel

For example where a thread is woken:

```
off:  nop
on:   b    to ftrace_event, and back
```

`ftrace set_event ...` writes the jump into all places, about 15.  `ftrace off`, and `ftrace set_event` alone, write the
empty instruction back.  What one types and sees stays the same.

### 2. How it works

In `ftrace.h`:

```c
/* 1 when the nop has become a jump */
static inline int events_asked(void)
{
	asm goto ("1:	nop\n"
		  "	.pushsection .ftrace_events\n"
		  "	.quad	1b, %l[yes]\n"
		  "	.popsection" :::: yes);
	return 0;
yes:
	return 1;
}

-#define trace(...)	do { if (ftrace_events) ftrace_event(__VA_ARGS__); } while (0)
+#define trace(...)	do { if (events_asked()) ftrace_event(__VA_ARGS__); } while (0)
```

In `ftrace.c`, for each place and its jump:

```c
	write_insn(at, want ? jump : NOP);
```

`syscall.c` uses `events_asked()` too, and the number `ftrace_events` goes.  While `ftrace dump` prints, `ftrace_event`
returns at once.

### 3. What is different from Linux

Linux can switch each event alone.  kappara switches all places together, and `ftrace_event` keeps only what was asked
for, as today.

## Files

| What | Files |
|---|---|
| kernel | `include/kappara/core/ftrace.h`, `uts/os/core/ftrace.c`, `uts/os/proc/syscall.c`, `uts/virt/linker.ld` (the list of places) |
| the app | `ios/release` (62) |
| texts | `docs/FTRACE.md`, one line in ADR-0067, `docs/ADR.md`, this ADR and its link |

## Tests

1. Compile, link, and look that one `nop` stands at each place.  Seconds.
2. One start in the app's machine, about a minute: the `ping` example, then `test all` with all events on, then `ftrace
   off`.  It shows that the kernel can rewrite these places while it runs.

There is no speed test, as the owner said.

On the phone the owner runs block 1 of 2.0.61 again, and it has to show the same.

## Consequences

- While ftrace is off, an event costs one empty instruction, like each function.  The 3 percent should go, but that is
  not measured.

## Alternatives

- **Put the number next to data that the kernel reads anyway.**  Less work, but the check stays.

## When it was built

- **Test 1**: everything compiles, and the kernel's file has the same size.  There are 18 places.  At each one stands one
  `nop`, and each jump leads to the call of `ftrace_event`, or of `traced()` for the system calls.
- **Test 2**: `ping google.com 1` shows the same lines as in 2.0.61.  `test all` passed 39 of 39 while every event was on,
  9 million of them, and after `ftrace off` kappara went on.
