---
id: ADR-0022
title: "TCP finds a connection by its four numbers, and an accepted connection stands on its own"
status: accepted
date: 2026-12-27
paths:
  - "uts/os/net/tcp.c"
  - "uts/os/net/ipv4.c"
  - "include/kappara/net/tcp.h"
---

# ADR-0022: TCP finds a connection by its four numbers, and an accepted connection stands on its own

## Context

- **IP has 16 places for everybody who wants packets** (`IP_MAX_UPPERS`, `uts/os/net/ipv4.c`): every
  TCP listener, every outgoing TCP connection, every `ping`, every UDP port. telnetd and ftpd hold
  two from the start. When all are taken, a bind is refused.
  - Measured: `load net -j 13` passes, `-j 14` fails with "kappara gave no port for it".
- **IP does not look at the port.** It hands every arriving TCP packet to every TCP stream in its
  list, and each throws away what is not its own. With 13 connections a packet is handed out 16
  times.
  - Measured: 5.7 MB/s with 4 connections, 4.4 MB/s with 13. Whether this is the reason was not
    measured.
- **An accepted connection is not in IP's list.** It uses its listener's port, and its packets
  arrive at the listener's stream, which passes them on. When the listener is closed, its place in
  IP's list goes, and the accepted connections get no more packets.
  - Seen in the first version of `load`, which closed each listener after the accept: the data
    stopped. Then read in the code (`handle_conn_res`, `tcp_qclose` in `uts/os/net/tcp.c`).
- **TCP's own table has 32 places** (`TCP_MAX_TCBS`). The open of a 33rd stream succeeds, but it is
  not in the table. No timer runs for it, so nothing is sent again; `netstat` does not show it; it
  cannot take an accepted connection. Read in the code, not tried: IP's 16 come first.
- **The port of an outgoing connection is the next of a counter** from 49152 to 65535, without a
  look whether a living connection still has it. `load net` goes round in 3 seconds. Read in the
  code, not seen to fail.
- **Two streams can bind the same port**, and both then answer the same SYN. Read in the code.
- Where the answer comes from:
  - 4.2BSD keeps one list of all TCP connections and listeners. `in_pcblookup` finds for an arriving
    segment the entry whose four numbers fit: its own address and port, the other side's address and
    port. A listener fits when no connection does.
  - An accepted connection is a full entry of its own there, and it lives on when the listener is
    closed. System V's TLI is the same; kappara's accept into a second open stream is TLI's
    `t_accept`.
  - In System V Release 4, TCP is linked above IP once and finds its connections itself.

## Decision

1. **TCP keeps all its connections and listeners in one list without a fixed length.** A stream
   comes in at the open and goes out at the close. The table of 32 goes.
2. **An arriving segment goes to one stream**: the connection whose four numbers fit; else the
   listener on that port; else nobody, and a SYN is answered with a reset.
3. **IP hands a TCP packet over once, and TCP finds the stream.** TCP's ports are no longer in IP's
   list.
4. **An accepted connection is found by its own four numbers.** Closing the listener does not touch
   it.
5. **A port has one owner.** A second bind to it is refused. An outgoing connection gets a port that
   no living connection has.
6. **IP's list of 16 stays for `ping` and UDP.**

Done means, measured:

- `load net -j 15` passes, the most that `load` asks for. Today 13.
- A listener accepts a connection and is closed. 1 MB then goes through the connection each way,
  right to the byte.
- `load net` is no slower than today: 5.7 MB/s with 4 connections, 4.4 MB/s with 13.
- 40 TCP streams are open in several programs, and each one connects and carries data. Today the
  33rd would not work.
- A second bind to port 7777 is refused.
- `smoke-tcp`, `smoke-telnet`, `smoke-ftp`, `smoke-loss` and the whole `make test` pass.

*Measured when it was built, in QEMU with 4 CPUs.  The new self-test, `test tcpfind`, has
these points, and on the kernel before (`8908f19`) all four of its parts fail.  A second bind
to port 7777 is refused, and the port is free again after its owner is closed.  A listener
accepts a connection and is closed; 1 MB then goes each way through the connection, right to
the byte, and a second listener at the same port takes a second connection beside the first.
40 streams in 5 programs are connected at one time, and each carries its data.  16500 streams
ask for a port one after the other while a connection lives, and none gets its port; before,
the 16383rd got it.  `load net -j 15` passes, four times in one start with 11.4 to 12.3 MB/s,
and as much memory is free after as before.  With 4 connections `load net` carries 10.0 to
12.3 MB/s and makes 7400 to 10200 connections a second (110 runs); the kernel before, on the
same machine, 7.3 to 7.6 MB/s and about 6800.  With 13 connections it carries 10.1 to 12.4
MB/s; before, 4.9 to 5.7.  `/proc/tcp` showed 34 streams while `load net -j 15` ran.
`smoke-tcp`, `smoke-telnet`, `smoke-ftp` and `smoke-loss` pass, and `make test` passes whole,
with 28 self-tests.*

## Consequences

- How many connections kappara holds depends on memory and on open files (16 for a thread), no
  longer on two tables.
- For every packet TCP walks its list once. BSD did so until lists got long, and then added a hash.
  With some dozens of connections the walk is short.
- A listener can be closed while its connections go on, as programs from Unix expect.
- The messages with which TCP asks IP for a port go. A TCP stream still sends its packets down
  through IP as today.
- Different from System V Release 4, and it stays: TCP is a module on every stream, not one driver
  above IP.
- *Found when it was built:* one caller for nobody gets no reset, as before and as in 4.3BSD:
  the caller of a port that a stream has bound and does nothing with yet.  That stream will
  listen or connect soon, and the caller's next SYN finds it.
- *Found when it was built:* after a listener is closed its port has no owner, and another
  stream can bind it while the accepted connections live.  The connections are told apart by
  the other side's address and port.  A connect that would give two connections the same four
  numbers is refused.
- *Found when it was built:* the kernel opens one stream at boot that takes every TCP packet
  from IP (`tcp_input_start`).  It has one of IP's 16 places, and the TCP streams of programs
  have none.
- *Found when it was built:* `/proc/tcp` shows every stream and goes to the reader in pieces.
  Its text was one piece of 4 KB before, which is about 32 rows.
- *Found when it was built, and not changed:* a thread that has used up its time and then
  needs the kernel waits in the first CPU's queue for as long as threads that sleep often keep
  that CPU busy.  Nothing lifts it.  `load net -j 13 -t 8` met this in 2 runs of 37: its first
  thread never ran again, so nobody told the others to stop.  The kernel before has the same
  fault; a test with pipes and without TCP shows it there every time, a thread waits 7.8 s of
  8.  `load net` did not meet it there in 44 runs, with TCP half as fast.  With 4 connections,
  as `make test` runs it, 110 runs of 110 ended.
- *Found when it was built, and not changed:* after data that kappara sends to itself, the
  timer for sending again goes on with nothing on the way.  After a second of rest such a
  connection begins again with one segment, and one that rests for a minute is closed.  A
  test shows it on the kernel before as well.  Connections through the network card do not
  have it.
- Not in this decision:
  - UDP, which IP still hands to every UDP stream
  - why the network to itself carries only 5 to 6 MB/s. The queue work that runs only 100 times a
    second is a guess; it has not been measured.
  - a read with a time limit, which looks only at every clock tick, 10 ms

## Alternatives

- **Bigger tables**, 64 and 256. Two lines. An accepted connection still dies with its listener, and
  every packet still goes to every stream.
- **Put the four numbers into IP's list** and let IP pick the stream (Solaris 10 does so). IP would
  have to know the ports of TCP. kappara's IP knows only the protocol today.
- **TCP as one driver linked above IP**, as in System V Release 4. The cleanest STREAMS form. It
  turns the whole network around: every stream to `/dev/tcp`, `netstat`, telnetd, ftpd.
- **Leave it and write it down.** 13 connections at once, and a listener must stay open as long as
  its connections.
