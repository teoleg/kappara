---
id: ADR-0022
title: "TCP finds a connection by its four numbers, and an accepted connection stands on its own"
status: accepted
date: 2026-12-27
built: no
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
