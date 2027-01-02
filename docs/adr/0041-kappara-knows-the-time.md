---
id: ADR-0041
title: kappara knows the time: clock chip, kernel clock, ntpd, time zone
status: accepted
date: 2026-12-31
paths:
  - "uts/os/core/clock.c"
  - "include/kappara/core/clock.h"
  - "uts/virt/pl031.c"
  - "lib/libc/src/calendar.c"
  - "lib/libc/src/time.c"
  - "cmd/date.c"
  - "cmd/ntpd.c"
---

# ADR-0041: kappara knows the time: clock chip, kernel clock, ntpd, time zone

## Context

**What is missing.** kappara has no time of day, no date, no time zone and no NTP. It only counts
how long it has been running.

**How to see it.** Type `date`: "command not found". `man date` says "no clock".

**Where.**

- There is no driver for a clock chip. QEMU's machine has one. The emulator in the app has none.
- `sys_clock_gettime` in `uts/os/proc/syscall.c` does not look at which clock a program asks for. It
  always gives the time since the start.
- So `time()` in the C library gives the time since the start too. By the C standard that is wrong.

**The owner, 2026-12-31:** "it has to be core feature not something integrated with ipone", "ok lets
do clock then now", "you need some ntp like service. chip give tick which never going to stay even
need to deal with time sync then tz and etc". On NTP version 4 now and its protection, NTS, as a
later step: "ok agreed."

**What the standards say**, read for this:

- **System V and Solaris** (`stime`, `adjtime`, `clock_settime`, `ctime`, `date`, in the text of
  illumos). The kernel has one clock, in UTC. `clock_settime` sets it. `adjtime` makes it a little
  faster or slower until it is right, and it never goes back meanwhile. Programs turn UTC into local
  time with the variable `TZ`, which System V keeps in `/etc/TIMEZONE`.
- **NTP version 4** (RFC 5905). A computer asks a server over UDP, port 123. Four times, two of its
  own and two of the server, tell how far off its clock is. For a computer that nobody asks for the
  time, section 14 allows the simple form, SNTP.
- **The chip**, ARM's PL031. ARM's manual cannot be opened from here, so the chip was measured in
  real QEMU: register 0 has the seconds since 1970, and a write to register 8 sets them.

## Decision

```
 clock chip      time server
     | once          | ntpd asks
     v               v
 the kernel's clock, always UTC
     |
     v        /etc/TIMEZONE
 C library <-------'
     |
     v
 date, uptime, your programs
```

**1. The chip gives the time once, at the start.** New driver `uts/virt/pl031.c`, about 40 lines.
The device tree says whether there is a chip, and where. It is written only when somebody sets the
clock.

```diff
  /* uts/os/main.c, while the device tree is still there */
  uintptr_t pmm_end = fdt_ram_end();
+ tod_init(fdt_reg("pl031"));	/* 0: this machine has none */
```

**2. The kernel's clock runs by itself.** New `uts/os/core/clock.c`, about 70 lines. The time is
worked out from the CPU's counter when a program asks. Nothing is done at the ticks, so the clock
costs nothing while nobody looks.

```c
int64_t clock_real(void)	/* ns since 1970 */
{
	int64_t d = clock_up() - since;	/* since the last change */
	int64_t most = d / 2000;	/* 0.05 % */
	int64_t c = left >  most ?  most
	          : left < -most ? -most : left;
	return base + d + c;
}
```

`left` is what `adjtime` still has to add or take away. 0.05 % is the most that RFC 5905 and
Solaris's `ntpd` allow.

**3. Three system calls**, two of them new:

| call | number | what it does |
|---|---|---|
| `clock_gettime` | 35, there already | clock 0 becomes the time of day. Clock 1 stays the time since the start |
| `clock_settime` | 51, new | sets the clock, and the chip |
| `adjtime` | 52, new | corrects the clock slowly |

```diff
  /* uts/os/proc/syscall.c, sys_clock_gettime() */
- (void)a0;
+ if (a0 != CLOCK_REALTIME && a0 != CLOCK_MONOTONIC)
+ 	return -EINVAL;
```

`time`, `stime` and `gettimeofday` are functions of the C library on top of these.

**4. `ntpd` keeps the clock right.** New program `cmd/ntpd.c`, about 360 lines.

It starts by itself when the network has its address: `dhcpagent` starts it. So nothing waits by the
clock for the network. In Solaris `dhcpagent` starts `/etc/dhcp/eventhook` at the same moment.

```diff
  /* cmd/dhcpagent.c, at its end */
+ static const char *const ntpd[] = { "/usr/bin/ntpd", 0 };
+ (void)wait(execve(ntpd[0], ntpd));	/* it goes to the background by itself */
```

It asks at once, then after 64 seconds. The pause doubles up to 1024 seconds, 17 minutes. Those are
the limits that the RFC suggests.

| how far off the clock is | what `ntpd` does |
|---|---|
| less than 0.128 s | `adjtime`: a little faster or slower |
| more | sets it at once |
| more than 1000 s, but not at the first answer | ends and says so, as the RFC asks |

- An answer that is old, doubled, to somebody else's question or from a server without the right
  time is thrown away, as the RFC says.
- When a server says RATE, `ntpd` asks it half as often. After DENY or RSTR it never asks it again.
- It is a client only: it tells nobody the time.
- It is silent while all is well. `ntpdate -q SERVER` shows how far off the clock is, and
  `ntpdate SERVER` corrects it once. That is the same file under a second name.

**5. The servers are in `/etc/ntp.conf`.** `ntpd` makes the file when it is missing:

```
# Time servers for ntpd, one in each line.
# When one does not answer, the next is asked.
server time.cloudflare.com
```

This server is [free for everybody](https://developers.cloudflare.com/time-services/ntp/). That is
from search results: the page itself cannot be opened from here. The best known one, `pool.ntp.org`,
[forbids](https://ntppool.org/vendors) being the default of a product. Which name stands here is the
owner's choice.

**6. The time zone is one line in `/etc/TIMEZONE`**, the file of System V. The first start makes it:

```
# The time zone of all programs.  Examples:
#  TZ=EST5EDT                     New York
#  TZ=PST8PDT                     Los Angeles
#  TZ=GMT0BST,M3.5.0/1,M10.5.0    London
#  TZ=CET-1CEST,M3.5.0,M10.5.0/3  Berlin
#  TZ=JST-9                       Tokyo
TZ=GMT0
```

*Changed by the owner on 2026-12-31: the first start writes `TZ=EST5EDT`, and the examples have `TZ=GMT0`.*

One changes it once, with `vi /etc/TIMEZONE`. It is on the disk, so it stays. The next program uses
it, and summer time comes and goes by itself. The five examples were compared with the world's list
of time zones, for every hour of 2026.

**7. The calendar is in the C library.** New `lib/libc/src/calendar.c`, about 450 lines: `gmtime`,
`localtime`, `mktime`, `strftime`, `asctime`, `ctime`, `tzset`. `EST5EDT` without dates means the
dates of the United States in that year, as System V says.

**8. Two commands.** `date` is new, about 150 lines: it shows the time, sets it (`date 12312359`),
and knows `-u`, `-a` and `+format`, as in System V. `uptime` gets the time of day in front.

```
kappara:/# date
Thu Dec 31 02:10:00 GMT 2026
kappara:/# uptime
 2:10am  up 1h 03m 12s, load average: ...
```

**9. The app's emulator plays the same chip**, about 10 lines in `ios/emu/`. It shows the iPhone's
time, and what is written to it is ignored. The app has no other part in this.

**What you see then:**

| you | kappara |
|---|---|
| type `date` on the phone | shows the iPhone's time, in UTC |
| write your zone into `/etc/TIMEZONE` | shows local time, also after a restart |
| leave the app and come back | is still right, because the phone's counter goes on (to be seen on the phone) |
| start it in QEMU | shows the PC's time, and `ntpd` corrects it |
| start it on AWS, which has no such chip | shows 1970 until the first answer |
| have no network | shows the chip's time, up to 1 s behind |
| take out the line `server` | asks nobody: `ntpd` ends |

**Different from System V and Solaris:**

- There, `init` puts `TZ` into the environment of every program. kappara's programs have no
  environment, so the C library reads the file itself.
- Everybody may set the clock, because kappara has no users.
- `ntpd` takes any difference at its first answer. Solaris's does so with `-g`.
- `ntpd` says why it ends on the terminal. kappara has no system log.

**Left out:**

- Names such as `America/New_York`: they need the list of all time zones of the world.
- The full NTP: several servers that are compared, and learning how wrong the own clock runs.
- NTP version 5: it is only a [draft](https://datatracker.ietf.org/group/ntp/documents/), planned to
  be finished in December 2027.
- NTS ([RFC 8915](https://rfc-editor.org/rfc/rfc8915)), which protects against faked answers: it
  needs TLS, and kappara has none.
- Leap seconds. The last one was in 2016. At another one kappara would be 1 s off until the next
  answer.
- Dates on files. They need a new format of the disk, and so an ADR of their own.

**Files, 53 in all:**

- Kernel: `uts/virt/pl031.c`, `uts/os/core/clock.c`, `include/kappara/core/clock.h` (new),
  `uts/virt/fdt.c`, `include/kappara/arch/fdt.h`, `uts/os/main.c`, `uts/os/proc/syscall.c`,
  `include/kappara/abi/syscall.h`, `uts/os/user/user.c`, `uts/aarch64/usrblobs.S`
- C library: `lib/libc/src/calendar.c`, `lib/libc/include/sys/time.h` (new), `lib/libc/src/time.c`,
  `lib/libc/include/time.h`, `lib/libc/include/unistd.h`, `lib/libc/include/errno.h`,
  `lib/libc/include/sys/types.h`, `lib/libc/aarch64/internal.h`
- Programs: `cmd/date.c`, `cmd/ntpd.c` (new), `cmd/uptime.c`, `cmd/dhcpagent.c`, `cmd/test.c`,
  `user/init.c`
- The app: `ios/emu/devices.c`, `ios/emu/boot.c`
- Build and tests: `tools/test-clock.py`, `tools/test-calendar.c` (new), `tools/test-jobs.py`,
  `tools/test-app.sh`, `Makefile`
- Manual: `man/ntpd.txt`, `man/ntpdate.txt`, `man/timezone.txt` (new), `man/date.txt`,
  `man/uptime.txt`, `man/boot.txt`, `man/network.txt`, `man/syscalls.txt`, `man/develop.txt`
- Documents: `docs/SHELL.md`, `docs/ARCHITECTURE.md`, `docs/DEVELOP.md`, `docs/DYNAMIC.md`,
  `docs/DLPI.md`, `docs/BUILDING.md`, `docs/APP.md`, `docs/PRIVACY.md`, `README.md`, and in
  `CLAUDE.md` the names and the number of the tests
- This ADR, its link in `.claude/rules/`, its line in `docs/ADR.md`

**Not changed:** the format of the disk, both schedulers, STREAMS, TCP/IP, `tellme`, the start code
for AWS, the app's screens.

**Done means.** In real QEMU (`virt`, 4 cores):

| check | what has to come out |
|---|---|
| QEMU starts at a date of the test | `date` shows it |
| 8 March 2026 in New York, two seconds before summer time | 1:59:58, then 3:00:00 |
| the calendar, every day from 1970 to 2105, in the five zones above | the same as the PC's own C library |
| the test's own time server is 5 s ahead | the clock is set at the first answer |
| it is 0.02 s ahead | the clock gets there without a jump, and never goes back |
| it sends wrong, old and foreign answers, RATE, DENY | nothing is taken, and it is asked less or never again |
| no network, no server, no chip | kappara starts as fast as today, and `ntpd` goes on asking |
| the kernel's file, the memory, thread switches a second | measured before and after, and told |
| the app's emulator, on a PC | `date` shows the PC's time |
| `test all`, `make test`, `make smoke-ami` | 38/38, ALL TESTS PASS, PASS |
| on the phone, by the owner | `date` beside the iPhone's clock, also after leaving the app |

## Consequences

- kappara then talks to another company's computer by itself: at every start, and about every 17
  minutes. That company sees the address of the connection. `docs/PRIVACY.md` says so before such a
  version goes to the phone.
- `ntpd` takes 2.2 MB of memory while it waits, about what `ftpd` takes (measured).
- A read with a time limit looks at the clock 100 times a second in kappara. So `ntpd` costs 97
  thread switches a second, 0.2 % of one core (measured), and it notices an answer up to 0.01 s
  late: the clock can be 0.005 s behind. The cure belongs into STREAMS, which is not changed here.
- A faked answer can set the clock wrong. NTS would stop that.
- Numbers of system calls get scarce: kappara's end at 52 then, and those of Linux programs begin at
  57.
- What comes next, the recording of what the system does, can write the time beside each number.

## Alternatives

- The app hands kappara the time: a way for the iPhone only.
- The chip alone: enough on the phone. AWS has none, and in QEMU it is only as good as the PC's
  clock.
- Asking the chip every time: whole seconds only, and the time would jump.
- Counting ticks, as the first Unix did: an idle CPU of kappara switches its ticks off.
- Leave it: `date` stays without an answer.

Unix before: the kernel's clock and `stime` are from the first Unix, `adjtime` is from 4.3BSD, `TZ`
and `/etc/TIMEZONE` are from System V, and `dhcpagent`'s hook is from Solaris.
