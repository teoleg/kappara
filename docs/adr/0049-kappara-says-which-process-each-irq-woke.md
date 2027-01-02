---
id: ADR-0049
title: kappara says which process each IRQ woke
status: accepted
date: 2027-01-01
paths:
  - "uts/os/proc/sched.c"
  - "uts/os/fs/procfs.c"
  - "uts/virt/timer.c"
  - "include/kappara/arch/intr.h"
---

# ADR-0049: kappara says which process each IRQ woke

## Context

kappara writes down how many threads an interrupt woke (`/proc/dispq`, ADR-0047), but not which ones.  So
nobody can check it, and the app cannot know it either.  The owner: "when those IRQs fired, I should see
reaction.  On the actual processes that affected by those IRQs."

This is the second of the small parts about interrupts.  The first is ADR-0048, the interrupt table.

The interrupt tables of System V and Solaris do not say whom an interrupt woke.  Solaris shows it with
DTrace: the probe `sched:::wakeup` fires when a sleeping thread is woken, and names it (known from a web
search, Oracle's site could not be opened).  kappara has no DTrace.

## Decision

### 1. A list below the table

`cat /proc/intr` has a second list, below the table of ADR-0048, which stays as it is:

```
IRQ   TID WOKE
 30     n uart_rx
 30     n tcp_rtx
 76     n ping
 76     n ntpd
 77     n monitor
 78     n tellme
```

- `n` is the number of the thread, as in `ps`.  The names depend on what ran.
- Each interrupt has the last six threads that it woke, the newest first.  A program stays in the list
  after it has ended.

The layout is kappara's own.

### 2. Who counts as woken

A thread that slept, and that the handler of the interrupt itself made ready.  The kernel notes it where a
sleep ends: in `kthread_wake_all`, `kthread_wake_one` and `unsleep` (`uts/os/proc/sched.c`).

```c
static void woken(const struct kthread *t)
{
	const struct cpu *c = curcpu();
	struct intr_woke *w = intr_woke[c->cpu_intr_kind];
	unsigned i = 0;

	if (!c->cpu_intr_since) return;	/* no IRQ did it */
	while (i < INTR_WOKE - 1 && w[i].tid != t->tid)
		i++;
	for (; i; i--)			/* newest first */
		w[i] = w[i - 1];
	w[0].tid = t->tid;
	kmemcpy(w[0].name, t->comm, sizeof w[0].name);
}
```

A small function beside it copies the list for `/proc/intr`.

### 3. `timer.c` gets one more function that only reads, and `gic.c` is not touched

No line that is there changes.

```c
enum intr_kind intr_kind_of(unsigned irq)
{
	if (irq == PLAT_IPI_SGI)   return INTR_CORES;
	if (irq == PLAT_TIMER_PPI) return INTR_CLOCK;
	return device[irq - 48].kind;
}
```

## Files

| What | Files |
|---|---|
| kernel | `uts/os/proc/sched.c`, `uts/os/fs/procfs.c`, `uts/virt/timer.c`, `include/kappara/arch/intr.h` |
| the app | `ios/release` (44) |
| texts | `docs/PROCFS.md`, `docs/ARCHITECTURE.md`, `docs/ADR.md`, `man/interrupts.txt`, this ADR and its link |

## Tests

None is written.  Before the version is sent:

1. kappara is built, and `git diff` shows that `timer.c` has only added lines.
2. It is started once in the app's emulator, with `ping 192.0.2.1 1`, `cat /proc/intr` and `ps`.  That
   shows that it starts, and that the numbers are those of `ps`.

The owner checks on the phone:

1. `ping google.com`, then `cat /proc/intr`: `ping` stands at 76, the network woke it.
2. `ping 192.0.2.1 1`: nobody has that address, and it gives up after 3 seconds.  Then `ping` stands at 30,
   the clock woke it.
3. The screen CPU, and back: 77 has `monitor`.
4. `tellme hello`: 78 has `tellme`.
5. `ps`: `uart_rx`, `tcp_rtx` and `monitor` have the same numbers there.

## Consequences

- One comparison more each time a thread is woken, and some dozens of instructions when an interrupt did
  it.  That is not measured.
- The shell is not in the list, because the keys have no interrupt yet.  The clock wakes `uart_rx`, which
  finds the key and wakes the shell.
- Interrupt 0 wakes nobody.  It tells a core to look at the run queue.
- The screens of the app stay as they are, and the yellow of the replay stays wrong until a later part.
- AWS starts and handles interrupts as before.  Its list has only rows for 30.

## Alternatives

- **A column in the table.**  One interrupt can wake several processes, and the table of Solaris has no
  such column.
- **Only in the scheduler's record, `/proc/dispq`.**  The replay needs it there, and a later part puts it
  there.  But the record is full after a few seconds, so nobody could check it by hand.
