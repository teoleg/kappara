#!/usr/bin/env python3
"""A console comes back as it was, also with signs of two, three and four bytes (ADR-0042), and with
its cursor and the colour of the next sign (ADR-0046).

  python3 tools/test-terminal.py build/kernel.img

kappara runs in QEMU, with a file, vi and kc on console 0.  Ctrl-X 2 shows another console, and
Ctrl-X 0 this one again: kappara draws each from what it has remembered.  The small terminal in here
shows what came over the wire.  It takes nothing from kappara's, so the two have to agree on their own."""
import atexit
import codecs
import re
import subprocess
import sys
import threading
import time

COLS, ROWS = 80, 24                     # what kappara takes a serial line for
OFF = {22: 1, 24: 4, 27: 7, 39: "letters", 49: "ground"}        # ESC [ 24 m: no longer what 4 began
QEMU = ["qemu-system-aarch64", "-M", "virt,gic-version=3", "-cpu", "cortex-a72", "-smp", "4", "-m", "256",
        "-nographic", "-nic", "none", "-kernel", sys.argv[1]]


class Screen:
    """What the terminal at the other end of the wire shows: each place has a sign and its look."""
    def __init__(self):
        self.look, self.row, self.col, self.full = {}, 0, 0, False
        self.top, self.bottom, self.rest, self.cursor, self.kept = 0, ROWS - 1, "", True, {}
        self.places = [self.empty() for _ in range(ROWS)]
        self.decode = codecs.getincrementaldecoder("utf-8")("replace").decode

    def blank(self):                    # an erased place has the ground that is set
        return " ", {what: k for what, k in self.look.items() if what == "ground"}

    def empty(self):
        return [self.blank()] * COLS

    def down(self):
        if self.row == self.bottom:
            self.places.insert(self.bottom + 1, self.empty())
            del self.places[self.top]
        elif self.row < ROWS - 1:
            self.row += 1

    def code(self, numbers, end):
        n = [int(x or 0) for x in numbers.split(";")]
        one, y, x = max(n[0], 1), self.row, self.col
        if end == "m":
            for k in n:
                what = "letters" if k // 10 in (3, 9) else "ground" if k // 10 in (4, 10) else k
                self.look = {} if k == 0 else {w: x for w, x in self.look.items() if w != OFF.get(k, what)}
                if k and k not in OFF: self.look[what] = k
            return
        if end in "Hf": self.row, self.col = min(one, ROWS) - 1, min(max((n + [1])[1], 1), COLS) - 1
        elif end == "A": self.row = max(y - one, 0)
        elif end == "B": self.row = min(y + one, ROWS - 1)
        elif end == "C": self.col = min(x + one, COLS - 1)
        elif end == "D": self.col = max(x - one, 0)
        elif end == "G": self.col = min(one, COLS) - 1
        elif end == "r": self.top, self.bottom, self.row, self.col = one - 1, (n + [0])[1] - 1 or ROWS - 1, 0, 0
        elif end in "JK":
            first, last = [((y, x), (y if end == "K" else ROWS, COLS)), ((y if end == "K" else 0, 0), (y, x + 1)),
                           ((y if end == "K" else 0, 0), (y if end == "K" else ROWS, COLS))][n[0]]
            for r in range(ROWS):
                for c in range(COLS):
                    if first <= (r, c) < last: self.places[r][c] = self.blank()
        else:
            raise AssertionError(f"this terminal does not know ESC [ {numbers} {end}")
        self.full = False

    def show(self, data):
        text, self.rest = self.rest + self.decode(data), ""
        for code, numbers, end, start, sign in re.findall(
                r"(\x1b\[([0-9;]*)([@-~])|\x1b\[\?[0-9;]*[hl]|\x1b[=>78])|(\x1b(?:\[[0-9;?]*)?$)|(.)", text, re.S):
            if start: self.rest = start
            elif end: self.code(numbers, end)
            elif code == "\x1b[?1049h": self.kept = self.look           # an xterm does so
            elif code == "\x1b[?1049l": self.look = self.kept
            elif code in ("\x1b[?25h", "\x1b[?25l"): self.cursor = code[-1] == "h"
            elif code: pass
            elif sign == "\r": self.col, self.full = 0, False
            elif sign == "\n": self.down(); self.full = False
            elif sign == "\b": self.col, self.full = max(self.col - 1, 0), False
            elif sign == "\t": self.col, self.full = min(self.col // 8 * 8 + 8, COLS - 1), False
            elif sign >= " ":
                if self.full:
                    self.col = 0
                    self.down()
                self.places[self.row][self.col] = (sign, self.look)
                self.full = self.col == COLS - 1
                self.col = min(self.col + 1, COLS - 1)

    def now(self):
        return [list(row) for row in self.places], self.row, self.col, self.cursor, self.look

    def lines(self):
        return ["".join(sign for sign, look in row).rstrip() for row in self.places]


screen, quiet = Screen(), time.time()
qemu = subprocess.Popen(QEMU, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
atexit.register(qemu.kill)


def listen():
    global quiet
    while data := qemu.stdout.read1(4096):
        screen.show(data)
        quiet = time.time()


def press(keys, want, seconds=30):
    """Press keys, and wait until the screen says what they lead to and nothing more comes."""
    qemu.stdin.write(keys.encode())
    qemu.stdin.flush()
    end = time.time() + seconds
    while not re.search(want, "\n".join(screen.lines()).rstrip()) or time.time() - quiet < 0.3:
        if time.time() > end: sys.exit(f"test-terminal: no {want!r} after {keys!r}:\n" + "\n".join(screen.lines()))
        time.sleep(0.02)


def same(what, was):
    now = screen.now()
    for r in range(ROWS):
        for c in range(COLS):
            if was[0][r][c] != now[0][r][c]:
                sys.exit(f"test-terminal: {what}: row {r} column {c} was {was[0][r][c]} and is {now[0][r][c]}:\n" +
                         "\n".join(screen.lines()))
    if was != now:
        sys.exit(f"test-terminal: {what}: row, column, is there a cursor, look of the next sign:\n"
                 f"{was[1:]} and then {now[1:]}")


def redraw(want):
    """The kernel's own messages go to the wire only.  After this the screen has what kappara remembers."""
    global there
    press("\x182", "tty2")
    there = screen.now()
    press("\x180", want)


def there_and_back(what, want):
    here = screen.now()
    press("\x182", "tty2")
    same(what + ": console 2", there)
    press("\x180", want)
    same(what, here)
    print(f"test-terminal: {what}: the same again", flush=True)


threading.Thread(target=listen, daemon=True).start()
PROMPT = r"kappara:/# *$"
press("", "listening on TCP port 21")
press("\r", PROMPT)
redraw(PROMPT)
press("vi /home/w\r", "NORMAL w")
press("i" + "─" * 58 + "\ré € 😀 z\r" + "═" * 90 + "\x1b", r"NORMAL w \[\+\] 3:")
press(":wq\r", PROMPT)
press("cat /home/w\r", "═\n" + PROMPT)
there_and_back("a file with ─, é, € and an emoji", "═\n" + PROMPT)
press("ked /home/blue\r", r"\* *$")
press("a\r\x1b[44mblue\r.\rw\rq\r", PROMPT)
redraw(PROMPT)
press("cat /home/blue\r", "\nblue\n" + PROMPT)
if screen.look != {"ground": 44}: sys.exit(f"test-terminal: the prompt after a blue file: {screen.look}")
there_and_back("a prompt in the colour that a file has left", "\nblue\n" + PROMPT)
press("vi /home/w\r", "NORMAL w")
there_and_back("vi, with its bar", "NORMAL w")
press("\x182", "tty2")
press("cat /home/blue\r", "\nblue\n")
there = screen.now()
press("\x180", "NORMAL w")
press(":q!\r", PROMPT)
if screen.look: sys.exit(f"test-terminal: the prompt after vi: {screen.look}")
press("kc\r", "Kappara Commander")
if screen.cursor: sys.exit("test-terminal: kc shows a cursor")
there_and_back("kc, with frames, colours and no cursor", "Kappara Commander")
print("==> smoke-terminal PASS")
