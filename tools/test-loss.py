#!/usr/bin/env python3
"""TCP on a bad network (ADR-0010): python3 tools/test-loss.py build/kernel.img build/cmd/ifconfig.elf

QEMU never loses a packet.  Here all packets of kappara go through this program: a second
QEMU without a machine is the network behind it, and the two exchange Ethernet frames
over UDP.  First this program plays another computer on the network, 10.0.2.77, and
does with single segments what can happen to them.  Then files are copied
while it drops and swaps packets, always the same ones, because the seed is fixed."""
import ftplib
import io
import os
import random
import re
import select
import socket
import struct
import subprocess
import sys
import threading
import time

SYN, ACK, FIN, RST, PSH = 2, 16, 1, 4, 8
US = bytes([10, 0, 2, 77])
OUR_MAC = b"\x02\0\0\0\0\x77"
PASV = range(30000, 30008)
FAR = bytes([192, 0, 2, 9])		# beyond the router


def udp():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.bind(("127.0.0.1", 0))
    return s


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def summed(data):
    data += b"\0" * (len(data) % 2)
    n = sum(struct.unpack(f"!{len(data) // 2}H", data))
    while n >> 16:
        n = (n & 0xffff) + (n >> 16)
    return ~n & 0xffff


class Wire(threading.Thread):
    """Everything between the two QEMUs."""

    def __init__(self):
        super().__init__(daemon=True)
        self.guest, self.net = udp(), udp()			# our ends
        self.guest_at = self.net_at = None			# theirs
        self.loss = self.swap = 0
        self.random = random.Random(int(os.environ.get("SEED", 1)))
        self.dropped = self.swapped = self.passed = 0
        self.held = {}
        self.opening = None					# ports of QEMU's last SYN
        self.segments = []					# for 10.0.2.77 and beyond
        self.seen = threading.Condition()
        self.mac = self.ip = None

    def run(self):
        while True:
            ready, _, _ = select.select([self.guest, self.net], [], [], 0.02)
            for s in ready:
                frame = s.recv(65536)
                if s is self.guest and self.mine(frame):
                    continue
                self.forward(s, frame)
            for s, (frame, when) in list(self.held.items()):	# nothing came to swap it with
                if time.time() - when > 0.02:
                    del self.held[s]
                    self.send(s, frame)

    def send(self, source, frame):
        if source is self.guest:
            self.net.sendto(frame, self.net_at)
        else:
            self.guest.sendto(frame, self.guest_at)

    def forward(self, s, frame):
        tcp = frame[12:14] == b"\x08\0" and frame[23] == 6
        self.passed += tcp
        spared = tcp and s is self.net and self.spared(frame)
        if tcp and self.random.random() < self.loss and not spared:
            self.dropped += 1
            return
        if tcp and s not in self.held and self.random.random() < self.swap:
            self.held[s] = frame, time.time()
            return
        self.send(s, frame)
        if tcp and s in self.held:
            self.swapped += 1
            self.send(s, self.held.pop(s)[0])

    def spared(self, frame):
        """The first and last segments of QEMU's TCP are not dropped.  It repeats a lost FIN only after
        ftpd has stopped waiting, and when its first ACK is lost it may cut off an upload: it sends
        its FIN before the last data.  That kappara copes with such losses, Peer shows."""
        tcp = frame[14 + (frame[14] & 15) * 4:]
        first = tcp[:4] == self.opening
        self.opening = tcp[:4] if tcp[13] & SYN else None if first else self.opening
        return first or bool(tcp[13] & (SYN | FIN))

    def mine(self, frame):
        kind = frame[12:14]
        if kind == b"\x08\x06" and frame[38:42] == US:
            if frame[20:22] == b"\0\x01":
                self.guest.sendto(frame[6:12] + OUR_MAC + frame[12:20] + b"\0\x02" + OUR_MAC + US
                                  + frame[22:32], self.guest_at)
            return True
        if kind != b"\x08\0" or frame[30:34] not in (US, FAR):
            return False
        if frame[23] == 6:
            with self.seen:
                self.mac, self.ip = frame[6:12], frame[26:30]
                self.segments.append(frame[14:14 + struct.unpack("!H", frame[16:18])[0]])
                self.seen.notify()
        return True


class Peer:
    """One end of a TCP connection, segment by segment."""

    def __init__(self, wire, port, at=US):
        self.wire, self.port, self.at = wire, port, at
        self.seq, self.ack, self.theirs = 1000, 0, None
        self.window = 60000

    def send(self, flags, data=b"", seq=None, ack=None):
        seq = self.seq if seq is None else seq
        ack = self.ack if ack is None else ack
        head = struct.pack("!HHIIBBHHH", self.port, self.theirs, seq & 0xffffffff, ack & 0xffffffff,
                           5 << 4, flags, self.window, 0, 0)
        pseudo = self.at + self.wire.ip + struct.pack("!HH", 6, len(head) + len(data))
        head = head[:16] + struct.pack("!H", summed(pseudo + head + data)) + head[18:]
        ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(head) + len(data), 1, 0, 64, 6, 0,
                         self.at, self.wire.ip)
        ip = ip[:10] + struct.pack("!H", summed(ip)) + ip[12:]
        self.wire.guest.sendto(self.wire.mac + OUR_MAC + b"\x08\0" + ip + head + data,
                               self.wire.guest_at)

    def get(self, wait=0.6):
        """The next segment to us: flags, seq, ack, data, options; or None."""
        end = time.time() + wait
        with self.wire.seen:
            while True:
                for i, p in enumerate(self.wire.segments):
                    sport, dport, seq, ack, off, flags = struct.unpack("!HHIIBB", p[20:34])
                    if dport == self.port and self.theirs in (None, sport):
                        del self.wire.segments[i]
                        n = 20 + (off >> 4) * 4
                        self.theirs = sport
                        return flags, seq, ack, p[n:], p[40:n]
                left = end - time.time()
                if left <= 0:
                    return None
                self.wire.seen.wait(left)

    def quiet(self, wait=0.3):
        """Wait until nothing has come for a while; everything that came."""
        got = []
        while (s := self.get(wait)):
            got.append(s)
            if s[3] or s[0] & (SYN | FIN):
                end = (s[1] + len(s[3]) + bool(s[0] & SYN) + bool(s[0] & FIN)) & 0xffffffff
                if s[1] == self.ack or s[0] & SYN:
                    self.ack = end
                    self.send(ACK)
        return got


def check(what, got, want=True):
    if got != want:
        sys.exit(f"test-loss: {what}:\n  got  {got!r}\n  want {want!r}")
    print("test-loss:", what, flush=True)


class Ftp(ftplib.FTP):
    """PASV names a port of kappara; QEMU has it under another number."""

    def makepasv(self):
        return "127.0.0.1", self.ports[super().makepasv()[1]]


class Console:
    def __init__(self, qemu):
        self.qemu, self.text = qemu, b""
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        while (piece := os.read(self.qemu.stdout.fileno(), 4096)):
            self.text += piece

    def wait(self, what, seconds=20, since=0):
        end = time.time() + seconds
        while time.time() < end:
            if re.search(what, self.text[since:]):
                return True
            time.sleep(0.02)
        sys.stdout.write(self.text[-1500:].decode(errors="replace"))
        sys.exit(f"test-loss: {what!r} did not come on the console")

    def type(self, line):
        n = len(self.text)
        self.qemu.stdin.write(line.encode() + b"\n")
        self.qemu.stdin.flush()
        return n


def answers(peer, *segment, **where):
    """What kappara says to one segment: the place it waits for, or None."""
    peer.send(*segment, **where)
    got = peer.get()
    return got and (got[0], (got[2] - peer.first) & 0xffffffff, len(got[3]))


def served(wire):
    """kappara is the server: its telnetd, which shows what it gets."""
    p = Peer(wire, 7001)
    p.theirs = 23
    p.send(SYN)
    flags, seq, ack, _, _ = p.get(3)
    check("a connection is answered", (flags, ack), (SYN | ACK, 1001))
    p.send(SYN)
    got = p.get()
    check("the SYN comes again: so does the answer", got and got[:3], (SYN | ACK, seq, 1001))
    p.seq, p.ack = 1001, (seq + 1) & 0xffffffff
    p.first = 1001
    p.send(ACK | PSH, b"\n")				# the ACK in between got lost
    p.seq += 1
    got = p.quiet(1)
    check("data instead of the lost last packet of the handshake is taken",
          (got[0][2], b"kappara:/# " in b"".join(s[3] for s in got)), (1002, True))

    p.send(ACK | PSH, b"pwd ")
    p.seq += 4
    check("data is confirmed", [s[2] - 1001 for s in p.quiet()][0], 5)
    check("the same data again is confirmed again", answers(p, ACK | PSH, b"pwd ", seq=1002),
          (ACK, 5, 0))
    check("an early segment is answered with what is missing",
          answers(p, ACK | PSH, b"/x\n", seq=p.seq + 3), (ACK, 5, 0))
    check("and so is the next", answers(p, ACK | PSH, b"/x\n", seq=p.seq + 6), (ACK, 5, 0))
    check("a segment without data is not answered", answers(p, ACK, seq=p.seq - 4), None)
    check("a late SYN is answered with where we are", answers(p, SYN, seq=1000), (ACK, 5, 0))
    p.send(ACK | PSH, b"pwd    \n", seq=1002)		# 4 old bytes, 4 new
    p.seq += 4
    got = p.quiet(0.5)
    check("a segment that is partly new is taken from its first new byte",
          (got[0][2] - 1001, b"".join(s[3] for s in got).count(b"/\r")), (9, 1))
    check("the question whether it is still there is answered", answers(p, ACK, seq=p.seq - 1), (ACK, 9, 0))
    full(p, "when there is room again, everything comes", lambda first: p.send(ACK))
    full(p, "and also when only the question shows that there is room", None)
    p.send(RST | ACK)


def full(p, what, tell):
    """We have no room, and say so when kappara has something for us (ADR-0012)."""
    p.window = 0
    p.send(ACK | PSH, b"pwd\n")
    p.seq += 4
    asked = [s for s in iter(lambda: p.get(2.6), None) if s[3]][:2]
    check("without room it asks with one byte, and again", [(s[1], len(s[3])) for s in asked],
          [(p.ack, 1)] * 2)
    p.window = 60000
    start = time.time()
    if tell:
        tell(asked)
    else:						# we take the byte of the next question
        check("it asks a third time", (p.get(6) or [0] * 4)[1], p.ack)
        p.ack += 1
        p.send(ACK)
        asked = asked[:1]
    got = b"".join(s[3] for s in p.quiet(0.5))
    check(what, (b"kappara:/# " in got, time.time() - start < 8), (True, True))


def dialled(wire, con):
    """kappara calls us."""
    p = Peer(wire, 80)
    n = con.type("tcpconnect 10.0.2.77 80")
    flags, seq, _, _, _ = p.get(5)
    start = time.time()
    p.send(RST | ACK, seq=0, ack=seq + 9)
    time.sleep(0.3)
    check("a refusal that is not for our SYN is not believed", b"refused" in con.text[n:], False)
    p.send(RST | ACK, seq=0, ack=seq + 1)
    con.wait(rb"refused[^#]*# ", 2, n)
    check("a refused connection fails at once", time.time() - start < 1)

    p = Peer(wire, 81, FAR)
    n = con.type("tcpconnect 192.0.2.9 81")
    flags, seq, _, _, options = p.get(5)
    check("beyond the router: segments of 1460 bytes", options[:4], b"\x02\x04" + struct.pack("!H", 1460))
    p.send(RST | ACK, seq=0, ack=seq + 1)
    con.wait(rb"refused[^#]*# ", 2, n)

    p = Peer(wire, 82)
    n = con.type("tcpconnect 10.0.2.77 82")
    flags, seq, _, _, _ = p.get(5)
    p.ack = seq + 1
    p.send(SYN | ACK)
    check("our call is confirmed", p.get()[:3], (ACK, seq + 1, 1001))
    p.quiet()						# one more ACK when the program reads
    p.send(SYN | ACK)
    p.seq = p.first = 1001
    got = p.get()
    check("the answer comes again: so does the confirmation", got and got[:3], (ACK, seq + 1, 1001))
    con.wait(rb"connected", 2, n)
    p.quiet()
    con.type(".")
    fin = p.get(2)
    check("kappara closes", fin and fin[0], FIN | ACK)
    # Its FIN has not reached us, and ours comes with data.
    p.send(FIN | ACK, b"bye")
    got = p.get()
    check("after its own FIN it takes data and our FIN", got and got[2], 1001 + 4)
    again = p.get(2.5)
    if again and again[0] & RST:			# the program has ended meanwhile
        again = None
    if again:
        check("its FIN comes again", again[:2], fin[:2])
    con.wait(rb"# ", 5, n)


def stop(*running):
    for q in running:
        q.kill()
        q.wait()


def main():
    kernel, elf = sys.argv[1:3]
    wire = Wire()
    ends = [udp(), udp()]
    wire.guest_at, wire.net_at = (e.getsockname() for e in ends)
    for e in ends:
        e.close()
    ports = {p: free_port() for p in [21, *PASV]}

    def cable(name, at, to):
        return (f"dgram,id={name},local.type=inet,local.host=127.0.0.1,local.port={at[1]},"
                f"remote.type=inet,remote.host=127.0.0.1,remote.port={to.getsockname()[1]}")
    net = subprocess.Popen(
        ["qemu-system-aarch64", "-M", "none", "-display", "none", "-monitor", "none", "-serial", "none",
         "-netdev", "user,id=u" + "".join(f",hostfwd=tcp:127.0.0.1:{h}-:{g}" for g, h in ports.items()),
         "-netdev", cable("c", wire.net_at, wire.net),
         "-netdev", "hubport,id=h1,hubid=0,netdev=u", "-netdev", "hubport,id=h2,hubid=0,netdev=c"],
        stdin=subprocess.DEVNULL)
    guest = subprocess.Popen(
        ["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a72", "-smp", "2",
         "-nographic", "-m", "256", "-global", "virtio-mmio.force-legacy=false",
         "-netdev", cable("c", wire.guest_at, wire.guest), "-device", "virtio-net-device,netdev=c",
         "-kernel", kernel], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    try:
        wire.start()
        late = threading.Timer(120, lambda: (print("test-loss: too slow", flush=True), stop(guest, net), os._exit(1)))
        late.daemon = True
        late.start()
        con = Console(guest)
        con.wait(rb"ftpd: listening")
        con.wait(rb"dhcpagent: eth0 bound")
        # kappara has to know our Ethernet address, and we its.
        con.type("ping 10.0.2.77")
        n = con.type("tcpconnect 10.0.2.77 79")
        first = Peer(wire, 79)
        seq = first.get(20)[1]
        first.send(RST | ACK, seq=0, ack=seq + 1)
        con.wait(rb"refused[^#]*# ", 5, n)
        served(wire)
        dialled(wire, con)

        data = open(elf, "rb").read()
        want = data[:30000]
        big = open(sys.argv[3], "rb").read()
        for loss, swap in ((0, 0), (0.05, 0), (0, 0.2), (0.05, 0.1)):
            wire.loss, wire.swap = loss, swap
            wire.dropped = wire.swapped = wire.passed = 0
            start = time.time()
            f = Ftp()
            f.ports = ports
            f.connect("127.0.0.1", ports[21], 30)
            f.login()
            f.storbinary("STOR /home/lossy", io.BytesIO(want))
            got = io.BytesIO()
            f.retrbinary("RETR /home/lossy", got.write)
            check("a file there and back is the same", got.getvalue() == want)
            got = io.BytesIO()
            f.retrbinary("RETR /bin/tellme", got.write)
            check("and a big one arrives", got.getvalue() == big)
            f.quit()
            print(f"  loss {loss}, swap {swap}: {time.time() - start:.1f} s, {wire.passed} packets,"
                  f" {wire.dropped} dropped, {wire.swapped} swapped")
    finally:
        stop(guest, net)
    print("==> smoke-loss PASS")


main()
