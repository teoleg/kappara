#!/usr/bin/env python3
"""The time of day (ADR-0041): python3 tools/test-clock.py build/kernel.img build/emu

kappara runs in real QEMU, and this program is the whole network behind its card: it gives the
address, answers for the name of the time server and is that server.  It can be wrong in every way,
and it sees kappara's clock in each question."""
import calendar
import os
import re
import socket
import struct
import subprocess
import sys
import threading
import time

US, THEM = bytes([10, 0, 2, 2]), bytes([10, 0, 2, 15])
OUR_MAC = b"\x02\0\0\0\0\x02"
DATE = "%Y-%m-%dT%H:%M:%S"
START = "2026-07-04T12:00:00"			# what QEMU's clock chip says at the start
FROM_1900 = 2208988800
# The shell writes it in three pieces, and what others say can come in between.
PROMPT = rb"(?s)kappara:.*?/.*?# "


def summed(data):
    data += b"\0" * (len(data) % 2)
    n = sum(struct.unpack(f"!{len(data) // 2}H", data))
    while n >> 16:
        n = (n & 0xffff) + (n >> 16)
    return ~n & 0xffff


def ntp_time(t):
    return struct.pack("!II", int(t) + FROM_1900 & 0xffffffff, int(t % 1 * 2**32))


class Network(threading.Thread):
    def __init__(self):
        super().__init__(daemon=True)
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind(("127.0.0.1", 0))
        self.guest = None					# where QEMU listens
        self.began = calendar.timegm(time.strptime(START, DATE)) - time.time()
        self.ahead = 5						# this server's clock, against the chip
        self.lies = [{}]					# one answer for each of these
        self.names = []						# that kappara asked for
        self.behind = []					# how far its clock was, at each question
        self.asked = threading.Condition()

    def now(self):
        return time.time() + self.began + self.ahead

    def run(self):
        while True:
            frame = self.socket.recv(65536)
            if frame[12:14] == b"\x08\x06" and frame[20:22] == b"\0\x01" and frame[38:42] != THEM:
                self.send(b"\x08\x06", frame[14:20] + b"\0\x02" + OUR_MAC + frame[38:42] + frame[22:32], frame)
            elif frame[12:14] == b"\x08\0" and frame[23] == 17:
                at = 14 + (frame[14] & 15) * 4
                port, data = struct.unpack("!H", frame[at + 2:at + 4])[0], frame[at + 8:]
                if port in (53, 67, 123):
                    {53: self.dns, 67: self.dhcp, 123: self.ntp}[port](frame, at, data)

    def send(self, kind, data, to):
        self.socket.sendto(to[6:12] + OUR_MAC + kind + data, self.guest)

    def udp(self, frame, at, data, source=US, port=None):
        """An answer to the packet in this frame."""
        theirs, ours = struct.unpack("!HH", frame[at:at + 4])
        head = struct.pack("!HHHH", port or ours, theirs, 8 + len(data), 0)
        to = THEM if ours != 67 else b"\xff" * 4
        ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 28 + len(data), 1, 0, 64, 17, 0, source, to)
        ip = ip[:10] + struct.pack("!H", summed(ip)) + ip[12:]
        self.send(b"\x08\0", ip + head + data, frame)

    def dhcp(self, frame, at, q):
        said = q[242]						# 1 discover, 3 request
        options = (b"\x35\x01" + bytes([said + 1 if said == 1 else 5]) + b"\x36\x04" + US
                   + b"\x01\x04\xff\xff\xff\0" + b"\x03\x04" + US + b"\x06\x04" + US + b"\xff")
        self.udp(frame, at, b"\2" + q[1:16] + THEM + q[20:240] + options)

    def dns(self, frame, at, q):
        end = q.index(b"\0", 12) + 5
        self.names.append(re.sub(rb"[\1-\x1f]", b".", q[13:end - 5]).decode())
        self.udp(frame, at, q[:2] + b"\x81\x80\0\1\0\1\0\0\0\0" + q[12:end]
                 + b"\xc0\x0c\0\1\0\1\0\0\0\x3c\0\4" + US)

    def ntp(self, frame, at, q):
        now, t1 = self.now(), struct.unpack("!II", q[40:48])
        with self.asked:
            self.behind.append(now - (t1[0] - FROM_1900 + t1[1] / 2**32))
            self.asked.notify()
        for lie in self.lies:
            a = {"first": 0x24, "stratum": 2, "delay": 0, "off": 0, "word": b"TEST", "ref": now - 9,
                 "t1": q[40:48], "t2": now, "t3": now, "source": US, "port": 123, **lie}
            self.udp(frame, at, struct.pack("!BBbbII4s", a["first"], a["stratum"], 6, -20, int(a["delay"] * 65536),
                                            int(a["off"] * 65536), a["word"])
                     + ntp_time(a["ref"]) + a["t1"] + ntp_time(a["t2"]) + ntp_time(a["t3"]),
                     a["source"], a["port"])


def check(what, got, want=True):
    if got != want:
        sys.exit(f"test-clock: {what}:\n  got  {got!r}\n  want {want!r}")
    print("test-clock:", what, flush=True)


class Console:
    machines = []

    def __init__(self, command):
        self.machine = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT)
        self.machines.append(self.machine)
        self.text = b""
        self.more = threading.Condition()
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        while (piece := os.read(self.machine.stdout.fileno(), 4096)):
            with self.more:
                self.text += piece
                self.more.notify()

    def wait(self, what, since=0, seconds=30):
        with self.more:
            if (found := self.more.wait_for(lambda: re.search(what, self.text[since:]), seconds)):
                return found
        sys.stdout.write(self.text[-1500:].decode(errors="replace"))
        sys.exit(f"test-clock: {what!r} did not come on the console")

    def do(self, line):
        """What kappara prints for this line."""
        since = len(self.text)
        self.machine.stdin.write(line.encode() + b"\n")
        self.machine.stdin.flush()
        self.wait(PROMPT, since)
        lines = re.sub(rb"\x1b\[[0-9;?]*[A-Za-z]|\r|\0", b"", self.text[since:]).decode(errors="replace")
        return "\n".join(lines.split("\n")[1:-1]).strip()

    def ready(self, *said):
        """The first prompt is there, and all that is said at a start without being asked."""
        for what in PROMPT, rb"ftpd: listening", rb"(?s)(uaccess probe good=.*?){8}", *said:
            self.wait(what)
        self.do("")

    def stop(self):
        self.machine.kill()
        self.machine.wait()


def right(con, now, slack=0.3):
    """Does date show a time between before and after?  A little more or less comes from the way that
    ntpd's question and its answer took, on a busy PC more.  small() looks closer."""
    before = now()
    shown = float(con.do("date +%s.%N"))
    after = now()
    return before - slack <= shown <= after + slack or (before, shown, after)


def ntpd(net, con):
    chip = int(con.wait(rb"clock: chip at \w+, (\d+) seconds since 1970")[1])
    check("the chip is read at the start", 0 <= chip - calendar.timegm(time.strptime(START, DATE)) < 5 or chip)
    with net.asked:
        check("ntpd asks when the network is there", bool(net.asked.wait_for(lambda: net.behind, 20)))
    check("the server of /etc/ntp.conf", set(net.names), {"time.cloudflare.com"})
    # QEMU's chip counts on whenever a second of this computer begins, so it can be up to one ahead.
    check("the server is 5 s ahead", 4 < net.behind[0] < 10 or net.behind[0])
    con.ready()
    check("and so is kappara now", right(con, net.now))
    check("in words, in New York", con.do("date")[:17], "Sat Jul  4 08:00:")
    check("ntpd runs once", con.do("ntpd"), "ntpd: runs already")


def zone(net, con):
    check("the clock is set", con.do("date -u 030806592026.58"), "Sun Mar  8 06:59:58 GMT 2026")
    seen = []
    while not seen or seen[-1] < "03:00:01" and len(seen) < 100:
        now = con.do("date +%H:%M:%S%t%Z")
        if not seen or seen[-1] != now:
            seen.append(now)
    winter, summer = r"01:59:5\d\tEST", r"03:00:0\d\tEDT"
    check("New York, summer time begins", bool(re.fullmatch(f"({winter} )+({summer} )+", " ".join(seen) + " ")) or seen)
    con.do("echo /etc/TIMEZONE TZ=GMT0")
    check("the next program uses another zone", con.do("date +%H%t%Z"), "07\tGMT")
    check("a clock that is months off is set again", con.do("ntpdate time.test").split("\n")[-1],
          "step: the clock is set")
    check("and is right", right(con, net.now))


def small(net, con):
    net.ahead += 0.06
    check("0.06 s are made up for", con.do("ntpdate time.test").split("\n")[-1],
          "adjust: it gets there little by little")
    # What the server sees is a little too much, because each question is on the way for a while.  Of
    # ten questions the one that was the quickest counts.
    behind, began = [], time.time()
    while time.time() - began < 4 or len(behind) < 30:
        at = len(net.behind)
        for _ in range(10):
            con.do("ntpdate -q time.test")
        behind.append((time.time() - began, min(net.behind[at:])))
    steps = [a - b for (_, a), (_, b) in zip(behind, behind[1:])]
    check("without a jump", max(map(abs, steps)) < 0.05 or behind)
    speed = (behind[0][1] - behind[-1][1]) / (behind[-1][0] - behind[0][0])
    check("and 0.05 % faster", 0.0003 < speed < 0.0007 or (speed, behind))


def lies(net, con):
    far = net.now() + 100
    net.lies = [{"t1": ntp_time(far), "t3": far}, {"first": 0x23, "t3": far}, {"first": 0x2c, "t3": far},
                {"source": bytes([10, 0, 2, 77]), "t3": far}, {"port": 124, "t3": far}, {}]
    said = con.do("ntpdate -q time.test")
    check("answers to somebody else and from somebody else are not taken",
          bool(re.match(r"server 10\.0\.2\.2, stratum 2\noffset -?0\.\d+, delay 0\.\d+ sec$", said)) or said)
    for what, lie in (("it says so", {"first": 0xe4}), ("nobody tells it", {"stratum": 16}),
                      ("it may be a second off", {"delay": 1, "off": 0.6}), ("it was set in the future", {"ref": far})):
        net.lies = [lie]
        check("a server without the right time: " + what, con.do("ntpdate time.test"),
              "ntpdate: the server does not know the time")
    net.lies = [{"stratum": 0, "word": b"RATE", "t3": far}]
    check("a server that is asked too much", con.do("ntpdate time.test"),
          "ntpdate: the server gives no time, it says RATE")
    check("the clock is as it was", right(con, net.now))


def never(net, con):
    def end():
        con.do("kill " + re.search(r"(\d+)[^\n]* ntpd\n", con.do("cat - /proc/ps") + "\n")[1])
    end()
    net.lies, asked = [{}], len(net.behind)
    check("typed by hand ntpd goes to the background", con.do("ntpd"), "")
    with net.asked:
        check("and asks there", net.asked.wait_for(lambda: len(net.behind) > asked, 20))
    end()
    net.lies = [{"stratum": 0, "word": b"DENY"}]
    asked, since = len(net.behind), len(con.text)
    con.do("ntpd")
    con.wait(rb"ntpd: no server wants to be asked", since)
    check("a server that wants no questions is told", True)
    check("gets no second one", len(net.behind) - asked, 1)
    con.do("echo /etc/ntp.conf # nobody")
    check("without a server ntpd says nothing", con.do("ntpd"), "")
    check("asks nobody", len(net.behind) - asked, 1)
    check("and ends", " ntpd" in con.do("cat - /proc/ps"), False)


def too_late():
    print("test-clock: too slow", flush=True)
    for machine in Console.machines:
        machine.kill()
    os._exit(1)


def main():
    kernel, emulator = sys.argv[1:3]
    late = threading.Timer(100, too_late)
    late.daemon = True
    late.start()
    app = Console([emulator, kernel])				# the iPhone app's machine
    net = Network()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        net.guest = s.getsockname()
    net.start()
    qemu = Console(["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a72", "-smp", "4", "-m", "256",
                    "-nographic", "-rtc", "base=" + START, "-global", "virtio-mmio.force-legacy=false",
                    "-netdev", "dgram,id=n,local.type=inet,local.host=127.0.0.1,"
                    f"local.port={net.guest[1]},remote.type=inet,remote.host=127.0.0.1,"
                    f"remote.port={net.socket.getsockname()[1]}", "-device", "virtio-net-device,netdev=n",
                    "-kernel", kernel])
    try:
        for part in ntpd, zone, small, lies, never:
            part(net, qemu)
        app.ready(rb"ENOENT '/dev/eth0'")
        # The chip has whole seconds, so the clock is up to one behind.
        check("the app's machine has this computer's time", right(app, time.time, 1))
    finally:
        qemu.stop()
        app.stop()
    print("test-clock: ok")


main()
