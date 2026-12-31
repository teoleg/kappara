#!/usr/bin/env python3
"""Jobs of the shell (ADR-0030): python3 tools/test-jobs.py build/emu build/kernel.img

&, jobs, Ctrl-Z, fg, bg, kill %1 and Ctrl-C at the terminal of QEMU, over telnet into the same
kappara, and in the emulator of the iPhone app, all at the same time.  At the end a telnet
connection breaks off while it has a job in front, one that is stopped and one in the background."""
import atexit
import os
import pty
import re
import socket
import subprocess
import sys
import threading
import time

EMU, KERNEL = sys.argv[1:]
PROMPT = r"kappara:\S*# $"
CTRL_C, CTRL_Z = "\x03", "\x1a"
FILE = "/etc/strsetup.conf"             # longer than a page of ten rows


class Terminal:
    def __init__(self, name, read, write):
        self.name, self.write, self.text = name, write, b""
        threading.Thread(target=self.listen, args=(read,), daemon=True).start()

    def listen(self, read):
        try:
            while piece := read():
                self.text += piece
        except OSError:
            pass

    def seen(self, since=0):
        """The text without what moves the cursor and sets colours, and without the lines that
        the kernel itself writes on the serial terminal, in the middle of others."""
        got = re.sub(rb"\x1b(\[[0-9;?]*[A-Za-z]|[78])|\xff[\xfb-\xfe].", b"", self.text[since:])
        got = re.sub(rb"(sys_open|telnetd|tcp): [^\n]*\n", b"", got.replace(b"\r", b""))
        return got.decode(errors="replace")

    def type(self, keys, end=PROMPT):
        """Type, wait until the text ends with `end`, and return what came."""
        since = len(self.text)
        self.write(keys.encode())
        return self.wait(end, since, f"after {keys!r}")

    def wait(self, end, since=0, when="at the start", seconds=20):
        until = time.time() + seconds
        while not re.search(end, self.seen(since)):
            if time.time() > until:
                raise AssertionError(f"no {end!r} {when}:\n{self.seen(since)[-1500:]}")
            time.sleep(0.01)
        return self.seen(since)

    def check(self, what, got, want, there=True):
        if bool(re.search(want, got, re.M)) != there:
            raise AssertionError(f"{what}: {'want' if there else 'do not want'} {want!r} in\n{got}")
        print(f"test-jobs: {self.name}: {what}", flush=True)

    def until(self, command, want, seconds=20):
        """Give a command, then press Enter until the shell says `want`.  Returns all of it."""
        since, end = len(self.text), time.time() + seconds
        self.write(command.encode() + b"\r")
        while not re.search(want, self.seen(since), re.M):
            if time.time() > end:
                raise AssertionError(f"the shell does not say {want!r}:\n{self.seen(since)[:1500]}")
            self.write(b"\r")
            time.sleep(0.2)
        self.type("\r")
        return self.seen(since)

    def stop(self, command, start, end, more=None):
        """Start a program in front, stop it, and let it go on.  Returns what it writes then."""
        self.type(command + "\r", start)
        if more:
            self.type(*more)
        self.check(f"Ctrl-Z stops {command}", self.type(CTRL_Z), rf"^\[1\] Stopped   {re.escape(command)}$")
        self.check("and jobs says so", self.type("jobs\r"), rf"^\[1\] Stopped   {re.escape(command)}$")
        return self.type("fg\r", end)


def jobs(t):
    t.type("stty rows 10 columns 60\r")
    began = time.time()
    t.check("& gives the prompt back", t.type("load cpu -t 3 -q &\r"), r"^\[1\] \d+$")
    if time.time() - began > 2.5:
        raise AssertionError("... but only after the program")
    t.check("jobs shows it", t.type("jobs\r"), r"^\[1\] Running   load cpu -t 3 -q$")
    t.check("a command of the shell cannot do that", t.type("cd /proc &\r"), "cannot run in the background")
    t.until("", r"^\[1\] Done      load cpu -t 3 -q$")
    t.check("the shell says when it has ended", t.type("jobs\r"), r"^\[", False)
    t.check("fg without a job", t.type("fg\r"), "^fg: there is no such job$")

    got = t.stop(f"more {FILE}", "--More--$", "--More--$")
    t.check("fg: more shows its page again", got, "^ *# The device files")
    t.check("and goes on", t.type(" ", "--More--$"), "/dev/console")
    t.type("q")

    file = f"/home/{t.name}"
    got = t.stop(f"vi {file}", "NORMAL", "NORMAL", ("ione two\x1b", r"NORMAL[^\n]*1:8"))
    t.check("fg: vi shows its window again", got, "one two")
    t.type(":wq\r")
    t.check("and it has lost nothing", t.type(f"cat {file}\r"), "^one two$")

    t.stop("ping 10.0.2.77", "PING", "ping 10.0.2.77$")
    t.type(CTRL_C)
    got = t.stop("load cpu -t 2", "Ctrl-C ends it$", PROMPT)
    t.check("fg: load ends as if it had never stopped", got, "^Result: ok, ")
    t.stop("tellme", r"\? $", "tellme$")
    t.check("fg: tellme still waits for a question", t.type("\r"), "WRONG", False)

    t.type("load cpu -t 60 -q &\r")
    t.type("load cpu -t 60 | more\r", "Ctrl-C ends it$")
    t.type(CTRL_C)
    got = t.type("jobs\r")
    t.check("Ctrl-C ends both sides of a pipe", got, "more", False)
    t.check("but not the job in the background", got, r"^\[1\] Running   load cpu -t 60 -q$")
    t.until("kill %1", r"^\[1\] Signal 15 load cpu -t 60 -q$")
    print(f"test-jobs: {t.name}: kill %1 ends that one")

    t.until("more &", r"^\[1\] Stopped   more$")
    print(f"test-jobs: {t.name}: a job in the background gets no keys: it stops")
    t.type("fg\r", "more$")
    t.type(CTRL_C)
    t.until("more &", r"^\[1\] Stopped   more$")
    got = t.until("kill %1", r"^\[1\] Signal 15 more$")
    t.check("kill %1 ends a stopped one too, and nobody says that it runs", got, "Running", there=False)

    t.type("stty rows 24 columns 60\r")     # one page for all that load writes: more waits for no key
    t.type("load cpu -t 2 | more\r", "Ctrl-C ends it$")
    t.check("Ctrl-Z stops a pipe", t.type(CTRL_Z), r"^\[1\] Stopped   load cpu -t 2 \| more$")
    got = t.until("bg", r"^\[1\] Done      load cpu -t 2 \| more$")
    t.check("bg", got, r"^\[1\] Running   load cpu -t 2 \| more$")
    t.check("it goes on there, and what it writes appears", got, "Result: ok, ")


def pipes(command):
    p = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    atexit.register(p.kill)

    def write(keys):
        p.stdin.write(keys)
        p.stdin.flush()
    return (lambda: os.read(p.stdout.fileno(), 65536)), write


def telnet(tty=""):
    """A new caller.  With `tty`: one who gets this terminal, from which the last caller goes."""
    if tty:
        time.sleep(1)                   # kappara takes a moment for that
    others = []
    while True:
        s = socket.create_connection(("127.0.0.1", port), 10)
        s.settimeout(None)
        t = Terminal("telnet", lambda s=s: s.recv(65536), s.sendall)
        t.leave = lambda s=s: s.shutdown(socket.SHUT_RDWR)  # close() alone waits for listen()
        t.tty = re.search(r"shell on (tty\d)", t.wait(PROMPT)).group(1)
        # As a telnet client does it: kappara shows the keys, and each one goes at once.
        s.sendall(b"\xff\xfd\x01\xff\xfd\x03\xff\xfb\x03")
        if tty in ("", t.tty):
            break
        others.append(t)                # as long as he stays, the next one gets another terminal
    for other in others:
        other.leave()
    return t


def programs(t):
    """The names of the programs that run; not the shells and what starts with kappara."""
    return [l.split()[-1] for l in t.type("ps\r").split("\n")
            if re.match(r" *\d+ +[A-Z]+ +\d+ +TS ", l) and not re.search("user-init|ftpd|ntpd| ps$", l)]


def broken_off(serial):
    t = telnet()
    t.type("load cpu -t 60 -q &\r")
    t.type(f"more {FILE}\r", "--More--$")
    t.type(CTRL_Z)
    t.type("vi /home/x\r", "NORMAL")
    now = set(programs(serial))
    if now != {"load", "more", "vi"}:
        raise AssertionError(f"these run: {now}")
    t.leave()
    until = time.time() + 10
    while (now := set(programs(serial))) != {"load"}:
        if time.time() > until:
            raise AssertionError(f"after the end of the connection these run: {now}")
        time.sleep(0.2)
    print("test-jobs: the connection ends: so do the job in front and the stopped one")
    t = telnet(t.tty)
    t.check("who comes next finds the job in the background", t.type("jobs\r"),
            r"^\[1\] Running   load cpu -t 60 -q$")
    t.until("kill %1", r"^\[1\] Signal 15 ")
    t.leave()


def started(name, read, write, sign):
    t = Terminal(name, read, write)
    t.wait(sign, seconds=60)
    time.sleep(0.5)
    t.type("\r")
    return t


def run(what, *args):
    try:
        what(*args)
    except (AssertionError, OSError) as e:
        faults.append(f"{getattr(args[0], 'name', '')}: {e}")


with socket.socket() as s:
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
qemu = pipes(["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a72", "-smp", "4",
              "-nographic", "-m", "256", "-global", "virtio-mmio.force-legacy=false",
              "-netdev", f"user,id=n0,hostfwd=tcp:127.0.0.1:{port}-:23",
              "-device", "virtio-net-device,netdev=n0", "-kernel", KERNEL])
pid, tty = pty.fork()
if pid == 0:
    os.execv(EMU, [EMU, "-smp", "4", KERNEL])
atexit.register(os.kill, pid, 9)

faults = []
serial = started("qemu", *qemu, "eth0 bound")
app = started("app", lambda: os.read(tty, 65536), lambda keys: os.write(tty, keys), "listening on TCP port 21")
remote = telnet()
threads = [threading.Thread(target=run, args=(jobs, t)) for t in (serial, app, remote)]
for t in threads:
    t.start()
for t in threads:
    t.join()
remote.leave()
if not faults:
    run(broken_off, serial)
for t in (serial, app):
    if not faults and (left := programs(t)):
        faults.append(f"{t.name}: these still run: {left}")
print("\n".join(["test-jobs: " + f for f in faults]) or "==> smoke-jobs PASS", flush=True)
sys.exit(bool(faults))
