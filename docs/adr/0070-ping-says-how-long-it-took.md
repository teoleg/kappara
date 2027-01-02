---
id: ADR-0070
title: ping says how long the answer took, and can run until Ctrl-C
status: accepted
date: 2027-01-01
paths:
  - "uts/os/net/icmp.c"
  - "include/kappara/net/icmp.h"
  - "cmd/ping.c"
---

# ADR-0070: ping says how long the answer took, and can run until Ctrl-C

## Context

- `ping` always says `rtt=0ms`, because the kernel writes a fixed 0.  The owner's list from ftrace showed about 13.5 ms.  The
  manual page has promised the time all along.
- It sends 4 packets, or as many as one says.  It cannot run on and on.

## Decision

### 1. The time, as in Unix

`ping` puts the time into the packet, and the answer brings it back.  BSD's page says so: "uses the first eight bytes of this
space to include a timestamp"
([ping(8)](https://raw.githubusercontent.com/freebsd/freebsd-src/main/sbin/ping/ping.8)).  The kernel only carries these 8
bytes:

```c
 struct icmp_ping_rep {
 	uint32_t src_ip;
 	uint16_t seq;
-	int16_t  rtt_ms;
+	uint16_t _pad;
+	uint64_t data;	/* as it was sent */
 };
```

In `ping`:

```c
req.data = now_us();		/* when it goes out */
took     = now_us() - rep.data;	/* when it is back */
```

### 2. Every answer reaches ping

Until now the kernel passed on only the answer to the last packet.  With one packet a second, a slow answer would get lost.

### 3. `ping -s google.com` runs until Ctrl-C

As in Solaris: "Send one datagram per second and collect statistics"
([ping(8)](https://raw.githubusercontent.com/illumos/illumos-gate/master/usr/src/man/man8/ping.8)).  It looks like this (the
numbers are examples):

```
PONG from 142.251.211.78: seq=1 rtt=13.52ms
PONG from 142.251.211.78: seq=2 rtt=14.06ms
^C
2 transmitted, 2 received
rtt min/avg/max = 13.52/13.79/14.06ms
```

`ping google.com` and `ping google.com 1` stay as they are, now with the real time.

### 4. New in the manual page

"ping google.com sends four packets. ping -s google.com sends one every second until you press Ctrl-C. Then it says how many
answers came and how long they took."

### Different from Solaris

`ping google.com` does not just say "is alive".  There is no packet size, no other interval and no standard deviation.

## Files

| What | Files |
|---|---|
| kernel | `uts/os/net/icmp.c`, `include/kappara/net/icmp.h` |
| command | `cmd/ping.c` |
| app | `ios/release` (63) |
| texts | `man/ping.txt`, `docs/SHELL.md`, `docs/ARCHITECTURE.md`, `docs/ADR.md`, this ADR and its link |

## Tests

1. Compile and link: seconds.
2. One start in the app's machine, about a minute:
   - `ping 10.0.2.2 2` with ftrace on: the time has to fit the list.
   - `ping -s 127.0.0.1`, and Ctrl-C after 3 seconds: the sums appear.
   - `ping 192.0.2.1 1`: nobody answers, and it still ends after 3 seconds.
   - `test slabs`, kappara's own test that sends 20 pings.
3. GitHub's usual tests after the push.

On the phone the owner runs `ping google.com 1` with ftrace on again, where `rtt` has to fit the list, and then
`ping -s google.com` with Ctrl-C.

## Consequences

- With `-s`, a lost packet has no line of its own.  Only the sums show it, as in Unix.
- If an answer comes back without the 8 bytes, `ping` shows no time for it.

## Alternatives

- **The kernel measures the time.**  Fewer lines, but in Unix the program does it.
- **`ping google.com` runs without end, as in BSD.**  Then every plain `ping` needs Ctrl-C.

## When it was built

- **Tests 1 and 2** passed.  With ftrace on, `ping` said `rtt=0.31ms`.  The list has it asleep from 0.609228 to 0.609394 s, and
  the sending comes before that.
- The kernel asks `canputnext`, as System V's modules do, before it passes an answer on.  When nobody reads them and the
  stream is full, they are thrown away.  Without that, a stranger could fill the memory, now that every answer goes up.
- When the stream breaks, `ping` ends with "ping: read failed".
- `ping` with too many words says how to use it.
