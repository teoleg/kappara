#!/usr/bin/env python3
"""test-emu-model.py EMU KERNEL MODEL: kappara in our emulator, with the model as a device.

A question, two programs that ask at the same time, one that is stopped in the middle,
and `test all` while the model computes."""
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
wait('listening on TCP port 21')
time.sleep(0.5)
say('tellme -v how do i delete a folder\n')
wait(r'you\s+can\s+use\s+the\s+rmdir\s+command')
m = [int(x) for x in wait(STATS).groups()]
print(f'read {m[0]} tokens in {m[1]} ms, wrote {m[2]} in {m[3]} ms')
if (m[0], m[2]) != (36, 13): sys.exit('test-emu-model: other tokens than in QEMU')

start = at
say('tellme -v how do i delete a folder &\n')
say('tellme -v how do i leave vi\n')
wait(STATS)
wait(STATS)
for want in 'rmdir command', ':wq':
    if want not in re.sub(r'\s+', ' ', text[start:at]): sys.exit(f'{text[start:]}\ntest-emu-model: two at once: no {want}')

say('tellme -v how do i leave vi\n')
time.sleep(0.5)
say('\x03')
time.sleep(0.5)
say('tellme -v how do i delete a folder &\n')
say('test all\n')
wait(r'you\s+can\s+use\s+the\s+rmdir\s+command')
wait('test: 22 passed, 0 failed', 120)
say('halt\n')
wait('switching off')
emu.wait(5)
print('test-emu-model: PASS')
