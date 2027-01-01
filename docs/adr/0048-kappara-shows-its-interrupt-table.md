---
id: ADR-0048
title: kappara shows its interrupt table
status: accepted
date: 2027-01-01
paths:
  - "uts/virt/gic.c"
  - "uts/virt/timer.c"
  - "uts/os/fs/procfs.c"
  - "include/kappara/arch/gic.h"
  - "include/kappara/arch/intr.h"
  - "ios/emu/dev/gic.c"
---

# ADR-0048: kappara shows its interrupt table

## Context

kappara counts its interrupts, but nothing shows which ones exist and how they are set up.  The drivers'
handlers are in `device[]` in `uts/virt/timer.c`, and nothing outside that file can see them.  The owner:
"I expect to see IRQ table.  With the clear definition of IRQs, only ones that actually used and
registered."

This is the first of several small parts about interrupts.  Each has an ADR of its own, and the owner
checks each one on the phone ("need to break on much smaller testable parts").

`uts/virt/gic.c` was tested on AWS Graviton.  The owner: "no matter what u do have to presrve its logic
timer probably the same".

## Decision

### 1. The table is that of Solaris

A new file, `/proc/intr`, has one row for each interrupt that has a handler, and no other.  On the phone:

```
IRQ IPL Trg Type  CPU Share ISR(s)
  0   - Edg IPI   all     1 ipi_handle
 30   - Lvl Fixed all     1 sched_tick
 76   - Lvl Fixed   0     1 virtio_net_irq
 77   - Lvl Fixed   0     1 virtio_console_irq
 78   - Lvl Fixed   0     1 virtio_model_irq
```

The columns and their names are those of `::interrupts` in `mdb`, the debugger of Solaris.  What differs:

- **Vect, Bus and APIC/INT#** are left out.  They describe PC hardware.
- **IPL** is `-`.  In Solaris every device interrupt has a priority level, and System V's file `sdevice`
  has the same field.  kappara has no levels: while it handles one interrupt, all others wait.
- **The clock** has its own line to each core, so it is `Fixed`.  Solaris on a PC lists it as `IPI`.
- **The place.**  kappara has no debugger, so the table is a file in `/proc`.

How often each one came stays in `/proc/cpuload`.  Solaris has the counts apart too (`vmstat -i`).

### 2. In `gic.c` and `timer.c` lines are only added

No line that is there changes.  What is new only reads, and only when somebody opens `/proc/intr`.

`uts/virt/gic.c`:

```c
int gic_look(unsigned irq, int *edge, int *core)
{
	const unsigned bit = 2 * (irq % 16) + 1;
	if (acpi_present) return -1;	/* AWS: reads nothing */
	if (irq < 32) {			/* each core has its own */
		*edge = r_read(0, GICR_ICFGR(irq / 16)) >> bit & 1;
		*core = -1;
	} else {
		*edge = d_read(GICD_ICFGR(irq / 16)) >> bit & 1;
		*core = d_read(GICD_IROUTER(irq)) & 0xff;
	}
	return 0;
}
```

`uts/virt/timer.c`:

```c
intr_fn intr_handler(unsigned irq)
{
	if (irq == PLAT_IPI_SGI)   return ipi_handle;
	if (irq == PLAT_TIMER_PPI) return sched_tick;
	if (irq >= 48 && irq <= 79)
		return device[irq - 48].handler;
	return 0;
}
```

### 3. On AWS the GIC is not touched

Some writes to the GIC have reset the machine on EC2.  So `gic_look` does not even read there, and Trg
shows `-`.

### 4. The app's controller says that 0 to 15 are edges

One line in `ios/emu/dev/gic.c`.  GICv3 requires it: the calls between cores are always edges.

## Files

| What | Files |
|---|---|
| kernel | `uts/virt/gic.c`, `uts/virt/timer.c`, `uts/os/fs/procfs.c` |
| headers | `include/kappara/arch/gic.h`, `include/kappara/arch/intr.h`, `include/kappara/io/cdevsw.h` (number 36) |
| the app | `ios/emu/dev/gic.c`, `ios/release` (43) |
| texts | `docs/PROCFS.md`, `docs/APP.md`, `docs/ADR.md`, `man/procfs.txt`, `man/interrupts.txt`, this ADR and its link |

Drivers, scheduler and the app's screens do not change.

## Tests

None is written.  Before the version is sent, kappara is built, `git diff` shows that `gic.c` and `timer.c`
have only added lines, and kappara is started once in the app's emulator to run `cat /proc/intr`.

The owner checks on the phone:

1. `cat /proc/intr` shows the five rows above.
2. `cat /proc/cpuload`, twice: it counts the same five, and `clock` is higher the second time.
3. Typing, `tellme` and the screen CPU work as before.

## Consequences

- The disk and the keys are not in the table, because they have no interrupt yet.
- `intr_handler` names the clock and the calls between cores a second time.  They are fixed in
  `irq_dispatch`, which stays as it is.  Who changes them there changes them here.
- On AWS the table has two rows, 0 and 30: network and disk have no interrupt there.  This has not been
  tried on a real Graviton.
- The replay on the screen Scheduler stays as it is.  Its yellow is wrong, and a later part repairs it.

## Alternatives

- **More columns in `/proc/cpuload`.**  Too wide for the phone.
- **A table only in the app.**  Nobody could check it against kappara.
- **Columns of our own.**  They were proposed first: who it is, when it fires, how often it came.  The
  owner: "do dont invent stuff again!!!"
