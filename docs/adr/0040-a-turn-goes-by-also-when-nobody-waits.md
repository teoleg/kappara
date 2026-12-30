---
id: ADR-0040
title: With EEVDF a turn goes by also when nobody waits
status: accepted
date: 2026-12-30
paths:
  - "uts/os/proc/eevdf.c"
  - "ios/app/runq.c"
  - "ios/app/SchedulerView.m"
---

# ADR-0040: With EEVDF a turn goes by also when nobody waits

## Context

**What is wrong.** With EEVDF the Scheduler screen can stand still while a load runs. And on the
owner's iPhone the word "kernel" in front of its first row is cut.

**The owner, 2026-12-30:** "load is running and here screen nithing is moving", "sysv works fine
fair screen is not", "u can appy fix for now and wait for other changes", "kernel word is abstracted
in phone view".

**How to see it.** Choose EEVDF, type `load cpu -j 1` and look at Scheduler. The bar over the core
says 0% in every look. With `load net send` the waiting threads are nearly all in the row 0.

**Why, in four parts:**

1. *The kernel.* With EEVDF each thread has an account of the core time it got. The account counts
   only while somebody else waits. That is right: who takes nothing from anybody owes nothing. But
   kappara measured the turn, 20 ms, by the same account. When nobody waits the account stands
   still, so the turn stood still too, and `/proc/runq` said the same in every look. In
   `uts/os/proc/eevdf.c`:

   ```c
   static void ask_again(struct kthread *t, int64_t got)     /* got: its account */
   {
   	if (t->t_till - got > (computes(t) ? all.tick / 2 : 0)) return;
   ```

2. *The rows.* They show how much time a thread is owed. EEVDF keeps that near 0 for everybody, that
   is what it is for. So nearly everybody stands in the row 0.
3. *The moment of the look.* The app looks once a second. A turn lasts 20 ms, so a second is exactly
   50 turns, and each look can find a turn at the same point.
4. *The word.* The iPhone's setting Bold Text makes the letters about 12% wider. "kernel" needs 41
   points then, and its place is 40 wide. The test phone on GitHub's Mac does not have that setting,
   and no test looks whether a single word is cut.

## Decision

**1. The turn goes by in real time.** The accounts stay as they are. One file of the kernel,
`uts/os/proc/eevdf.c`. New are two small functions:

```c
/* So much of its piece it has still to get.  That goes by also while its account stands still. */
static int64_t left(const struct cpu *c, const struct kthread *t)
{
	return t->t_till - t->t_got - (int64_t)(all.looked - c->cpu_since);
}

/* So where its deadline is now. */
static int64_t deadline(const struct cpu *c, const struct kthread *t)
{
	return account(c, t) + left(c, t);
}
```

These lines use them:

```diff
-static void ask_again(struct kthread *t, int64_t got)
+static void ask_again(struct kthread *t, int64_t got, int64_t more)
 {
-	if (t->t_till - got > (computes(t) ? all.tick / 2 : 0)) return;
-	t->t_from = got;
-	t->t_till = got + t->t_need;
+	if (more > (computes(t) ? all.tick / 2 : 0)) return;
+	t->t_from  = got;
+	t->t_till += t->t_need - more;
 }

 /* leave: a thread leaves its core */
+	const int64_t more = left(c, t);
 	t->t_got  = account(c, t);
+	t->t_till = t->t_got + more;
...
-		ask_again(t, t->t_got);
+		ask_again(t, t->t_got, more);

 /* eevdf_begin: the switch from TS */
 		begin_account(c->cpu_thread);
+		c->cpu_thread->t_till += (int64_t)(all.looked - c->cpu_since);

 /* goes_on: does it stay on its core? */
-	return mine ? t->t_till <= other->t_till : t->t_from <= other->t_from;
+	return mine ? deadline(c, t) <= other->t_till : t->t_from <= other->t_from;

 /* eevdf_first: who is next? */
-		ask_again(stays, account(c, stays));
+		ask_again(stays, account(c, stays), left(c, stays));

 /* eevdf_yield: a thread gives way */
-	if (last && t->t_till < last->t_till) t->t_till = last->t_till;
+	const int64_t till = deadline(curcpu(), t);
+	if (last && till < last->t_till) t->t_till += last->t_till - till;
```

`eevdf_says`, which fills in the numbers of `/proc/runq` and `/proc/dispq`, takes the deadline from
`deadline()` for a thread that is on a core.

**2. The rows show the time to the deadline**, as in the third drawing that the owner approved:
kernel, 0, 4, 8, 12, 16, 20 and "later", in milliseconds. A thread climbs while it waits. In "later"
are those that had more than their share. The bar in a core fills in 20 ms, again and again. The
words behind "Ready" are "ms to its deadline" and not "ms owed". This is `lane_for` in
`ios/app/runq.c`:

```diff
-	const double lane = 1 + (MOST_OWED - (f->share - w->got)) / STEP;	/* +10, in steps of 5 */
+	const double lane = 1 + (w->till - f->share) / STEP;			/* in steps of 4 */
```

The function `counts`, which stopped the bar while nobody waited, goes out.

**3. The app looks a little later each time**, by chance up to 50 ms. In `look`,
`ios/app/SchedulerPage.m`:

```diff
-	[self.machine now:^(NSString *text) { [me got:text]; }];
+	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, arc4random_uniform(50) * (int64_t)NSEC_PER_MSEC),
+	               dispatch_get_main_queue(), ^{
+		[me.machine now:^(NSString *text) { [me got:text]; }];
+	});
```

**4. "kernel" gets room.** Its place is 48 points wide and not 40, as in the drawing. If a word
should need even more, it gets smaller and is not cut. The words behind "Ready" begin where "Ready"
really ends. Three places in `ios/app/SchedulerView.m`.

**Tests that find these faults from now on:**

- `test eevdf`: one thread computes alone, and in ten looks its deadline has to move.
- `make check-status`: one thread computes alone, and in ten looks the bar has to be at different
  heights.
- `tools/check-screens.py`: every thread on the Mac's screen is in the row that its deadline says.
- `tools/test-app.sh`: one more picture, with Bold Text. A person has to look at it.

**Words that change in the manual:**

- `man scheduler`: "While nobody waits, nothing is counted: a thread keeps its core, one turn after
  the other."
- `man phone`: "With EEVDF the rows show how many milliseconds away the deadline of each thread is."

**Files, 19 in all:**

- Kernel: `uts/os/proc/eevdf.c`
- App: `ios/app/runq.c`, `ios/app/runq.h`, `ios/app/SchedulerView.m`, `ios/app/SchedulerPage.m`
- Tests: `cmd/test.c`, `tools/test-status.c`, `tools/check-screens.py`, `tools/test-app.sh`
- Documents: `docs/PROCFS.md`, `docs/APP.md`, `docs/ARCHITECTURE.md`, `docs/SHELL.md`,
  `man/scheduler.txt`, `man/phone.txt`, a note in ADR-0034
- This ADR, its link in `.claude/rules/`, its line in `docs/ADR.md`

**Not changed:** System V's scheduler; who is owed how much, and so who gets how much time; the
columns of `/proc/runq` and `/proc/dispq`; the switch, `dispadmin` and `/etc/scheduler.conf`.

## Measured

| | before | now |
|---|---|---|
| The bar of one thread alone, ten looks | 0% ten times | 80 22 79 44 100 54 96 53 97 18% |
| `test eevdf` with its new part | fails: the deadline moves by 0 ms | passes in all 18 runs |
| `make check-status` with its new part | fails: the bar moves by 15% | passes: by 80 to 100% |
| A pipe, MB/s, 96 runs each | 25.2 | 29.3 |
| The network to itself, MB/s, 30 runs each | 11.4 | 11.4 |
| Writing files, MB/s, 30 runs each | 10.9 | 10.9 |
| Thread switches a second, 30 runs each | 165,650 | 163,170 |

The bar and `check-status` are from the app's emulator, all else from real QEMU. The 18 runs are
with 1, 2 and 4 cores, started with System V and with EEVDF. The speeds are with EEVDF on 4 cores,
with each kernel at six places in memory. One run of the pipe says little: it was between 17 and 41
MB/s before and is between 17 and 55 now.

With more threads than cores everybody still gets the same, 0.98 to 1.01 s each
(`load sched share`). And the scheduler was changed 25 times while five loads ran: all five ended
well, and no thread was lost.

## Consequences

- When a thread has computed alone and another one comes and waits for its core, that one waits for
  the rest of the turn. Before, it could wait for a whole one.
- `DUE` in `/proc/runq` moves for a thread that computes alone. That is the number the screen draws.
- With System V nothing changes in the kernel: none of these lines runs there.

## Alternatives

- **Repair the screen only**, and let the app count the turn itself. No change in the kernel. But
  then the screen shows something that is not in the kernel.
- **Let the accounts go on also when nobody waits.** Then a thread that was alone would be behind
  afterwards and would have to wait, though it took nothing from anybody.
- **Real time only for threads that compute.** Built and measured too: not faster, and one rule
  more.
- **Leave the rows as they are.** The bar moves then, but nearly all threads stay in the row 0.

The rule is from Ion Stoica and Hussein Abdel-Wahab, 1995. How their paper counts time while only
one thread is there could not be read here, because the pages that have it cannot be reached.
Linux's source was not opened.
