#!/usr/bin/env python3
"""test-emu-model.py EMU KERNEL MODEL: kappara in our emulator, with the model as a device.

A question, two more that are typed ahead, one that is stopped in the middle, and `test all`
after it.

The shell has no `&` yet, so nothing here runs at the same time as a question.  Two programs that
ask the model at the same moment are not tested, and do not work (docs/ARCHITECTURE.md, "One
program at a time")."""
import re, subprocess, sys, threading, time

emu = subprocess.Popen([sys.argv[1], '-smp', '4', '-model', sys.argv[3], sys.argv[2]],
                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
text, at = '', 0


def listen():
    global text
    while b := emu.stdout.read1(4096): text += b.decode(errors='replace').replace('\0', '')


threading.Thread(target=listen, daemon=True).start()


def wait(what, seconds=60):
    """Until this appears after what was found before; returns the match."""
    global at
    end = time.time() + seconds
    while not (m := re.search(what, text[at:])):
        if time.time() > end or emu.poll() is not None:
            emu.kill()
            sys.exit(f'{text[-3000:]}\ntest-emu-model: no {what!r}')
        time.sleep(0.02)
    at += m.end()
    return m


def say(line):
    emu.stdin.write(line.encode())
    emu.stdin.flush()


STATS = r'\[read (\d+) tokens in (\d+) ms, wrote (\d+) in (\d+) ms\]'
CAME_TO = r'\[the model[^\]]*\]'


def flat(since):
    return re.sub(r'\s+', ' ', text[since:at])


wait('listening on TCP port 21')
time.sleep(0.5)
# Which words the model writes depends on the pages, so the test does not look at them: what it
# computes is compared by `make model-check`.  Here it has to read, to write, and to say what came
# of it, and the command the question is about has to be in what tellme shows.
start = at
say('tellme -v how do i delete a folder\n')
m = [int(x) for x in wait(STATS, 180).groups()]
print(f'read {m[0]} tokens in {m[1]} ms, wrote {m[2]} in {m[3]} ms; {wait(CAME_TO).group()}')
if m[0] < 100 or m[2] < 1: sys.exit('test-emu-model: the model did not read the notes and write')
if 'rmdir' not in flat(start): sys.exit(f'{text[start:]}\ntest-emu-model: no rmdir')

start = at
say('tellme -v how do i delete a folder\n')
say('tellme -v how do i leave vi\n')
wait(STATS, 300)
wait(STATS, 300)
for want in 'rmdir', ':wq':
    if want not in flat(start): sys.exit(f'{text[start:]}\ntest-emu-model: two in a row: no {want}')

say('tellme -v how do i leave vi\n')
time.sleep(0.5)
say('\x03')
time.sleep(0.5)
start = at
say('tellme -v how do i delete a folder\n')
say('test all\n')
wait(STATS, 300)
if 'rmdir' not in flat(start): sys.exit(f'{text[start:]}\ntest-emu-model: after a stopped one: no rmdir')
at = start
wait('test: 22 passed, 0 failed', 300)
say('halt\n')
wait('switching off')
emu.wait(5)
print('test-emu-model: PASS')
