#!/usr/bin/env python3
"""Telnet, as nc and as a telnet client see it: python3 tools/test-telnet.py HOST PORT FTP-PORT

nc shows a line itself and sends it whole, so kappara must not show it again.  A
telnet client sends each key and shows nothing, so kappara must.  Then the keys that are no
letters, several computers at once, and those that go away without a word."""
import socket
import sys
import time

at = sys.argv[1], int(sys.argv[2])
ftp = sys.argv[1], int(sys.argv[3])
CLEARED = b"\r\x1b[K"
ASKED = b"\x1b7\x1b[999;999H\x1b[6n\x1b8"		# how big is your window?  At the first single key


def session():
    """A connection of which the first prompt has arrived."""
    for _ in range(40):
        try:
            s = socket.create_connection(at, 5)
            s.settimeout(1.5)
            got = until(s, b"# ")
            if b"# " in got:
                return s, got
            s.close()
        except OSError:
            pass
        time.sleep(1)
    sys.exit("test-telnet: no prompt")


asked = []


def until(s, end):
    got = b""
    try:
        while not got.endswith(end):
            piece = s.recv(4096)
            if not piece:
                break
            got += piece
    except socket.timeout:
        pass
    asked.append(got.count(ASKED))
    return got.replace(ASKED, b"").replace(b"\r\r\n", b"\r\n")     # the shell and the terminal both add a CR


def check(what, got, want):
    if got != want:
        sys.exit(f"test-telnet: {what}:\n  got  {got!r}\n  want {want!r}")
    print("test-telnet:", what)


def closed(s):
    """Whether kappara ends the connection."""
    try:
        while s.recv(4096):
            pass
        return True
    except socket.timeout:
        return False


PROMPT = b"kappara:/# "
RAW = b"stty raw -echo; nc ADDRESS PORT; stty sane\r\n"

s, hello = session()
check("the telnet bytes come first, and the line is cleared",
      (hello.startswith(b"\xff\xfb\x01"), hello.count(b"\xff"), hello.find(CLEARED)), (True, 3, 9))
s.sendall(b"pwd\n")
check("nc: a line is not shown again", until(s, PROMPT), b"/\r\n" + PROMPT)
s.sendall(b"\n")
check("nc: nor an empty one", until(s, PROMPT), PROMPT)
s.sendall(b"pwd\npwd\n")
check("nc: two lines at once", until(s, PROMPT) + until(s, PROMPT), (b"/\r\n" + PROMPT) * 2)
s.sendall(b"tellme\n")
until(s, b"? ")
s.sendall(b"is there swap\n")
got = until(s, b"? ")
# Without a model tellme says so, in lines as wide as the window.
check("nc: nor a line for a program",
      (b"is there swap" in got, b"no language model" in b" ".join(got.split())), (False, True))
s.sendall(b"\n")
until(s, PROMPT)
s.sendall(b"objdump -h /usr/bin/test | more\n")
until(s, b"--More--")
s.sendall(b"q\n")
check("nc: more listens to this terminal, and Enter is no second key", until(s, PROMPT)[-11:], PROMPT)
s.sendall(b"pwd\n")
check("nc: and the shell goes on", until(s, PROMPT), b"/\r\n" + PROMPT)
s.sendall(b"pwd " + b"x" * 90 + b"\npwd\n")
check("nc: the end of a long line is not lost", until(s, PROMPT) + until(s, PROMPT),
      (b"/\r\n" + PROMPT) * 2)
s.sendall(b"\x1b[A\n")
check("nc: after an arrow key the line is shown, and what to do about it",
      until(s, RAW + PROMPT).startswith(PROMPT + b"pwd\r\n/\r\nYour terminal sends whole lines"), True)
s.sendall(b"\x1b[A\n")
check("nc: the second time only the line", until(s, b"/\r\n" + PROMPT), PROMPT + b"pwd\r\n/\r\n" + PROMPT)
for full in b"kc\n", b"vi /etc/motd\n":
    s.sendall(full)
    got = until(s, PROMPT)
    check(f"nc: {full.decode().split()[0]} says that it cannot work here", (RAW in got, b"\x1b" in got), (True, False))
check("nc: nobody asks a terminal that keeps the answer until Enter", sum(asked), 0)
s.close()
time.sleep(1)

s, _ = session()
s.sendall(b"\xff\xfd\x01\xff\xfd\x03\xff\xfb\x03")
s.sendall(b"\xff\xfb\x18\xff\xfd\x1f")
check("telnet: options it does not know are refused", until(s, b"\xff\xfc\x1f"),
      b"\xff\xfe\x18\xff\xfc\x1f")
for key in b"pwd":
    s.sendall(bytes([key]))
    check(f"telnet: {chr(key)} is shown", until(s, bytes([key])), bytes([key]))
s.sendall(b"\r\0")
check("telnet: and Enter", until(s, PROMPT), b"\r\n/\r\n" + PROMPT)
s.close()
time.sleep(1)

s, _ = session()
asked.clear()
for key in b"pwd":
    s.sendall(bytes([key]))
    check(f"nc without the terminal's echo: {chr(key)} is shown", until(s, bytes([key])), bytes([key]))
check("nc without the terminal's echo: its terminal is asked for the size, once", sum(asked), 1)
s.sendall(b"\x1b[33;101R")
s.sendall(b"\r")
check("nc without the terminal's echo: and Enter", until(s, PROMPT), b"\r\n/\r\n" + PROMPT)

s.sendall(b"stty\r")
check("nc without the terminal's echo: kappara knows the size", until(s, PROMPT), b"stty\r\nrows 33; columns 101\r\n" + PROMPT)

# The keys on the shell's line.  Each time pwd is what stands there in the end.
UP, DOWN, RIGHT, LEFT = (b"\x1b[" + c for c in (b"A", b"B", b"C", b"D"))
HOME, END, DELETE = b"\x1b[H", b"\x1b[F", b"\x1b[3~"
for what, typed in (
        ("Left", [b"pd", LEFT, b"w"]),
        ("Left as other terminals send it", [b"pd", b"\x1bOD", b"w"]),
        ("Left with Shift", [b"pd", b"\x1b[1;2D", b"w"]),
        ("Left and Right", [b"pd", LEFT, LEFT, RIGHT, b"w"]),
        ("Home and End", [b"w", HOME, b"p", END, b"d"]),
        ("Ctrl-A and Ctrl-E", [b"w", b"\x01", b"p", b"\x05", b"d"]),
        ("Backspace inside the line", [b"pxwd", LEFT, LEFT, b"\x7f"]),
        ("Delete", [b"pxwd", HOME, RIGHT, DELETE]),
        ("Ctrl-U", [b"cat pwd", LEFT, LEFT, LEFT, b"\x15"]),
        ("a letter of two bytes, and Backspace", ["pé".encode(), b"\x7f", b"wd"]),
        ("a key that means nothing here", [b"\x1b[2~", b"pwd"]),
        ("Tab, a space", [b"\tpwd"]),
        ("Up", [UP]),
        ("Up, Up and Down", [b"nothing", UP, UP, DOWN])):
    for key in typed:
        s.sendall(key)
        time.sleep(.03)
    s.sendall(b"\r")
    check("keys: " + what, until(s, PROMPT).endswith(b"\r\n/\r\n" + PROMPT), True)

# exit, and Ctrl-D: the connection ends, and the terminal is free for the next one.
s.sendall(b"exit\r")
check("exit ends the connection", closed(s), True)
s.close()
s, _ = session()
s.sendall(b"test spin\r")
until(s, b"signal comes\r\n")
time.sleep(.5)
s.sendall(b"\x1a")
until(s, PROMPT)
s.sendall(b"exit\r")
check("exit: not while a job is stopped", b"There are stopped jobs." in until(s, PROMPT), True)
s.sendall(b"\x04")
check("Ctrl-D is exit, and the second one ends the job", closed(s), True)
s.close()
time.sleep(1)
s, _ = session()
s.sendall(b"jobs\n")
check("exit: the job is gone", until(s, PROMPT), PROMPT)
s.close()
time.sleep(1)

# Four at once, and each has its own directory.
four = [session()[0] for _ in range(4)]
four[0].sendall(b"cd /home\n")
check("four sessions: cd in one of them", until(four[0], b"# "), b"kappara:/home# ")
for other in four[1:]:
    other.sendall(b"pwd\n")
    check("four sessions: not in another", until(other, PROMPT), b"/\r\n" + PROMPT)
fifth = socket.create_connection(at, 5)
fifth.settimeout(5)
check("the fifth is told why not", until(fifth, b"again.\r\n"),
      b"\r\nAll terminals of kappara for other computers are in use.  Close one and try again.\r\n")
fifth.close()

# Ctrl-C reaches only the program of its own session.  tellme waits for a question there.
for s in four[:2]:
    s.sendall(b"tellme\n")
    until(s, b"? ")
four[1].sendall(b"\x03")
check("Ctrl-C ends the program here", until(four[1], PROMPT).endswith(PROMPT), True)
four[0].sendall(b"is there swap\n")
check("Ctrl-C does not reach the one there", b"no language model" in b" ".join(until(four[0], b"? ").split()), True)

four[1].sendall(b"test spin\n")
until(four[1], b"signal comes\r\n")
time.sleep(.5)
four[1].sendall(b"\x03")
check("Ctrl-C ends a program that only computes", until(four[1], PROMPT).endswith(PROMPT), True)

# They leave, one of them in the middle of a program.
for s in four:
    s.close()
time.sleep(1.5)
four = []
for i in range(4):
    s, hello = session()
    s.sendall(b"pid\n")
    check("who comes next gets a prompt", until(s, b"# ").rstrip(b"# ")[:1].isdigit(), True)
    four.append(s)
for s in four:
    s.close()
time.sleep(1.5)

# More output than fits on the way, for somebody who does not read for a while.
many = b"cat" + b" /usr/bin/test" * 8 + b"\n"
sizes = []
for wait in 0, 6:
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
    s.settimeout(5)
    s.connect(at)
    until(s, b"# ")
    s.sendall(many)
    time.sleep(wait)
    sizes.append(len(until(s, PROMPT)))
    s.close()
    time.sleep(1.5)
check(f"a slow reader misses nothing of {sizes[0]} bytes", (sizes[1], sizes[0] > 200000), (sizes[0], True))

# ftpd serves one at a time.  Who waits sends the same SYN again and again, and that must
# not become a queue of connections that do not exist.
def greeting(s, wait):
    s.settimeout(wait)
    return until(s, b"\r\n")[:3]


first = socket.create_connection(ftp, 5)
check("ftp: the first is served", greeting(first, 5), b"220")
waiting = [socket.create_connection(ftp, 5) for _ in range(2)]
time.sleep(12)
for s in waiting:
    s.close()
first.close()
start = time.time()
while greeting(s := socket.create_connection(ftp, 5), 2) != b"220":
    s.close()
    if time.time() - start > 6:
        sys.exit("test-telnet: ftp: nobody gets in after some have waited")
print("test-telnet: ftp: the next one is served after others gave up waiting")
