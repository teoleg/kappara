#!/usr/bin/env python3
"""No command loses part of a file (ADR-0011): python3 tools/test-files.py build/kernel.img"""
import ftplib
import io
import os
import re
import socket
import subprocess
import sys
import threading
import time



def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Ftp(ftplib.FTP):
    """PASV names a port of kappara; QEMU has it under another number."""

    def makepasv(self):
        return "127.0.0.1", ports[super().makepasv()[1]]


ports = {p: free_port() for p in [21, *range(30000, 30008)]}
qemu = subprocess.Popen(
    ["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a72", "-nographic", "-m", "256",
     "-global", "virtio-mmio.force-legacy=false", "-device", "virtio-net-device,netdev=u",
     "-netdev", "user,id=u" + "".join(f",hostfwd=tcp:127.0.0.1:{h}-:{g}" for g, h in ports.items()),
     "-kernel", sys.argv[1]],
    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
text = b""


def read():
    global text
    while (piece := os.read(qemu.stdout.fileno(), 4096)):
        text += piece


def type(keys, end=rb"# $"):
    """Type, wait for `end`, and return what came.  Lines of the kernel itself are left out."""
    n = len(text)
    qemu.stdin.write(keys.encode())
    qemu.stdin.flush()
    until = time.time() + 15
    while time.time() < until:
        if re.search(end, text[n:]):
            got = text[n:].replace(b"\r", b"").decode(errors="replace")
            return "\n".join(l for l in got.split("\n")
                             if not l.startswith(("kfs_", "sys_", "user:", "\0")))
        time.sleep(0.01)
    done(f"no {end!r} after {keys!r}:\n{text[n:].decode(errors='replace')[-1500:]}")


def done(why=None):
    qemu.kill()
    qemu.wait()
    print(f"test-files: {why}" if why else "==> smoke-files PASS", flush=True)
    os._exit(1 if why else 0)


def check(what, got, want, there=True):
    if (want in got) != there:
        done(f"{what}:\n  {'want' if there else 'do not want'} {want!r} in\n{got}")
    print("test-files:", what, flush=True)


threading.Thread(target=read, daemon=True).start()
def cat(path):
    return type(f"cat {path}\n").split("\n", 1)[1].rsplit("\n", 1)[0]


def ls(path):
    return [w.rstrip("/") for w in type(f"ls {path}\n").split("\n", 1)[1].rsplit("\n", 1)[0].split()]


# It has started when it answers.
until = time.time() + 20
while not re.search(rb"kappara:/# \s+kappara:/# $", text):
    if time.time() > until:
        done("no prompt")
    if b"dhcpagent: eth0 bound" in text:
        qemu.stdin.write(b"\n")
        qemu.stdin.flush()
    time.sleep(0.5)
type("cp /etc/motd /home/long\n")
type("touch /home/short\n")
type("echo /home/short ab\n")
type("cp /home/short /home/long\n")
if cat("/home/long") != "ab":
    done(f"cp left something of the longer file: {cat('/home/long')!r}")
print("test-files: cp over a longer file leaves nothing of it")
for command in ("cp /home/long /home/../home/./long", "mv /home/long /home/long"):
    check(command + ": refused", type(command + "\n"), "the same file")
type("cd /home\n", rb"home# $")
check("the same with a name without a directory", type("mv long /home/long\n"), "the same file")
type("cd /\n", rb"/# $")
if cat("/home/long") != "ab":
    done("a file copied onto itself is empty")
type("cp /etc/motd /home/long\n")
type("mv /home/short /home/long\n")
if cat("/home/long") != "ab":
    done("mv left something of the longer file")
check("mv has moved it", type("ls /home\n"), "short\n", False)
for i in range(20):
    if "has only the first" in (got := type(f"cp /bin/tellme /home/fill{i}\n")):
        break
else:
    done(f"the disk does not get full: {got}")
print("test-files: a file that does not fit is not copied without a word")
type("mv /home/fill0 /home/big\n")
if not {"big"} <= (names := set(ls("/home"))) or "fill0" in names:
    done(f"a new name on a full disk: {sorted(names)}")
print("test-files: mv gives another name when the disk is full")
got = type("mv /usr/bin/uptime /home/long\n")
if "has only the first" not in got or cat("/home/long") != "ab" or set(ls("/home")) != names \
        or "uptime" not in ls("/usr/bin"):
    done(f"mv from another disk to a full one: {got}{type('ls /home')}")
print("test-files: mv from another disk to a full one leaves both files as they were")
type(f"rm /home/fill{i} /home/fill1 /home/fill2\n")
got = type("mv /usr/bin/uptime /home/long\n")
if "uptime" in ls("/usr/bin") or any(".part" in n for n in ls("/home")):
    done(f"mv from another disk: {got}{type('ls /home')}")
type("mv /home/long /usr/bin/uptime\n")
check("mv from one disk to another and back", type("uptime\n"), "load average")
check("mv keeps the file when there is no such directory",
      type("mv /home/big /nowhere/big\n") + type("ls /home\n"), "big\n")

check("vi refuses a file that is not text", type("vi /home/big\n"), "not a text file")
check("ked too", type("ked /home/big\n"), "not a text file")
ftp = Ftp()
ftp.connect("127.0.0.1", ports[21], 10)
ftp.login()

# /usr/src has the files that this kernel was made from, byte for byte, and no others.
def is_ours(path):
    got = io.BytesIO()
    ftp.retrbinary("RETR /usr/src/" + path, got.write)
    with open(path, "rb") as f:
        if got.getvalue() != f.read():
            done(f"/usr/src/{path} is not the file that kappara was made from")


with open(os.path.join(os.path.dirname(sys.argv[1]), "usrsrc.list")) as f:
    made_from = f.read().split()
folders = {}
for path in made_from:
    is_ours(path)
    parts = path.split("/")
    for i, name in enumerate(parts):
        folders.setdefault("/".join(["/usr/src"] + parts[:i]), set()).add(name)
for folder, names in folders.items():
    if names != (got := set(ls(folder))):
        done(f"{folder} should have {sorted(names)} and has {sorted(got)}")
theirs = re.compile(r"claude|(^|/)\.git|adr-gate|/ci-|/take-kernel|/adr/00(01|17)-|/releases/", re.I)
if wrong := [p for p in made_from if theirs.search(p)]:
    done(f"these belong to Claude or to git: {wrong}")
# Also the files that are new and not committed yet: without them this passes here and fails on GitHub.
in_git = subprocess.run(["git", "ls-files", "--cached", "--others", "--exclude-standard",
                         *{p.split("/")[0] for p in made_from}],
                        capture_output=True, text=True).stdout.split()
# No source: pictures, what the converter of the model reads and writes, and what is retired.
not_source = re.compile(r"\.png$|^models/gemma4/(calibration|release|sha256)$|^attic/")
if missing := [p for p in in_git if os.path.exists(p) and p not in made_from
               and not not_source.search(p) and not theirs.search(p)]:
    done(f"these are not in /usr/src: {missing} (SRC_KINDS in the Makefile)")
print(f"test-files: /usr/src has the {len(made_from)} files that kappara was made from, and no others")
long = max(folders["/usr/src/docs/adr"], key=len)
check("ll shows a long name whole", type("ll /usr/src/docs/adr\n"), f" {long}\n")
type("cd /usr/src/docs/adr\n")
type("kc\n", rb"0002-fp-state")
check("kc opens a file with a long name", type("\033[B\r", rb"--More--|press any key"), "ADR-0002")
type("q", rb"press any key")
type(" ", rb"0002-fp-state")
type("q")
type("cd /\n")
check("grep finds a line there", type("grep more(1) /usr/src/cmd/more.c\n"), "Real more(1) does the same")
check("more shows a page", type("more /usr/src/uts/os/net/tcp.c\n", rb"--More--"), "uts/os/net/tcp.c")
type("q")
for command in ("rm /usr/src/Makefile", "cp /etc/motd /usr/src/Makefile", "touch /usr/src/new",
                "mkdir /usr/src/more", "mv /usr/src/README.md /home/r"):
    type(command + "\n")
is_ours("Makefile")
is_ours("README.md")
if set(ls("/usr/src")) != folders["/usr/src"]:
    done("something was added to /usr/src or taken away")
print("test-files: nobody can change /usr/src")

# vi and ked open the biggest of them, and save every line of it.
big = max(made_from, key=os.path.getsize)
with open(big, "rb") as f:
    whole = f.read()


def copy_is(what, want):
    got = io.BytesIO()
    ftp.retrbinary("RETR /home/copy", got.write)
    if got.getvalue() != want:
        done(f"{what}: {len(got.getvalue())} bytes and not the {len(want)} that it should have")
    print("test-files:", what, flush=True)


for name in ls("/home"):		# the test disk has 512 KB
    type(f"rm /home/{name}\n")
check("the copy is whole", type(f"cp /usr/src/{big} /home/copy\n"), f"cp: {len(whole)} bytes")
type("vi /home/copy\n", rb"NORMAL copy 1:1")
type("Othe first line\033", rb"NORMAL copy \[\+\] 1:15")
type("Gothe last line\033", rb"NORMAL copy \[\+\] %d:14" % (whole.count(b"\n") + 2))
type(":wq\n")
copy_is(f"vi writes at both ends of {big}", b"the first line\n" + whole + b"the last line\n")
check("ked opens it too", type("ked /home/copy\n", rb"\* $"), f"({whole.count(10) + 2} lines)")
for command in ("1d", "$d", "w"):
    type(command + "\n", rb"\* $")
type("q\n")
copy_is("ked takes both lines out again", whole)
type(f"vi /usr/src/{big}\n", rb"1:1")
check("vi cannot change it in /usr/src", type("x:wq\n", rb"NOT saved"), "NOT saved")
type(":q!\n")
is_ours(big)
type("rm /home/copy\n")
ftp.quit()

for i in range(200):
    if "failed" in (got := type(f"touch /home/f{i}\n")):
        break
else:
    done(f"there is always room for one more file: {got}")
for i in range(i):
    type(f"rm /home/f{i}\n")
type("touch /home/new\n")
for i in range(20):
    if "has only the first" in (got := type(f"cp /bin/tellme /home/full{i}\n")):
        break
else:
    done(f"the disk does not get full again: {got}")
type("vi /home/new\n", rb"wq=save\+quit")
type("iprecious", rb"1:9")
check("on a full disk vi stays open", type("\033:wq\n", rb"NOT saved[^\0]*\+?"), "NOT saved")
type(":q!\n")
type("ked /home/new\n", rb"\* $")
type("a\nprecious\n.\n", rb"\* $")
check("ked too", type("w\n", rb"\* $"), "NOT saved")
check("and does not leave without a warning", type("q\n", rb"\* $"), "unsaved")
type("q!\n")
type("rm /home/full0\n")
type("vi /home/new\n", rb"wq=save\+quit")
type("iprecious", rb"1:9")
type("\033:wq\n")
if cat("/home/new") != "precious":
    done("vi did not save when there was room again")
print("test-files: when there is room again, it saves")
done()
