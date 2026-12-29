#!/usr/bin/env python3
"""test-emu-model.py EMU KERNEL MODEL: kappara in our emulator, with the model as a device.

A question, which the machine must have counted as tellme did, two more that are typed ahead,
one that is stopped in the middle, and `test all` after it.  Then two programs at the same
moment (ADR-0015): two questions from two terminals, which the model must both answer in about
the time of the two in a row, and `test all` on the other terminal while the model computes for
two more questions.  Its test of the model asks the machine too.  Last, /proc/streams must show
the two pieces of the model's stream while tellme asks (ADR-0019).

The shell has no `&` yet, so "at the same moment" is the second terminal, Ctrl-X 1.  What is on a
terminal that is not in front does not come out, so /proc/tellme says what became of a question
there: a tellme that the model did not answer ends before it is counted."""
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
CAME_TO = r'\[the model answered[^\]]*\]'


def flat(since):
    return re.sub(r'\s+', ' ', text[since:at])


marks = 0


def terminal(n):
    """Ctrl-X and a number brings another terminal to the front.  Its screen is drawn again, with
    what was on it before: go on behind that."""
    global marks
    marks += 1
    say(f'\x18{n}')
    say(f'/usr/bin/echo mark-{marks}\n')
    wait(rf'\nmark-{marks}\r?\n')


def in_streams(what, seconds=30):
    """cat /proc/streams, again and again, until it has this.  A question on the other terminal is
    at work, and its stream is there only while it asks."""
    global marks
    end = time.time() + seconds
    while time.time() < end:
        marks += 1
        start = at
        say(f'cat /proc/streams\n/usr/bin/echo mark-{marks}\n')
        wait(rf'\nmark-{marks}\r?\n')
        if what in text[start:at]: return True
        time.sleep(0.2)
    return False


def counts():
    """How many questions tellme has counted, and how many of them the model answered with
    kappara's texts."""
    say('cat /proc/tellme\n')
    return (int(wait(r'questions:\s+(\d+)').group(1)),
            int(wait(r'by the model, with texts:\s+(\d+)').group(1)))


def until_counted(want, seconds=120):
    """The question on the other terminal may still be at work."""
    end = time.time() + seconds
    while (now := counts()) != want and time.time() < end: time.sleep(0.5)
    return now


wait('listening on TCP port 21')
time.sleep(0.5)
# Which words the model writes depends on the pages, so the test does not look at them: what it
# computes is compared by `make model-check`.  Here it has to read, to write, and to say what came
# of it, and the command the question is about has to be in what tellme shows.
start = at
say('tellme -v how do i delete a folder\n')
m = [int(x) for x in wait(STATS, 180).groups()]
print(f'read {m[0]} tokens in {m[1]} ms, wrote {m[2]} in {m[3]} ms; {wait(CAME_TO).group()}')
if m[0] < 100 or m[2] < 1: sys.exit('test-emu-model: the model did not read the texts and write')
if 'rmdir' not in flat(start): sys.exit(f'{text[start:]}\ntest-emu-model: no rmdir')

# The machine counts each piece of work for the app's dashboard (model_history in
# ios/emu/model.c), and Ctrl-A s shows it.  It must have counted the tokens that tellme counted.
say('\x01s')
piece = [int(x) for x in wait(r'\[model piece\] read (\d+) tokens in (\d+) ms, wrote (\d+) in (\d+) ms').groups()]
if (piece[0], piece[2]) != (m[0], m[2]):
    sys.exit(f'test-emu-model: tellme read {m[0]} tokens and wrote {m[2]}, '
             f'the machine counted {piece[0]} and {piece[2]}')
print(f'the machine counted the same: {piece[0]} tokens in {piece[1]} ms, {piece[2]} in {piece[3]} ms')

start = at
began = time.time()
say('tellme -v how do i delete a folder\n')
say('tellme -v how do i leave vi\n')
wait(STATS, 300)
wait(STATS, 300)
in_a_row = time.time() - began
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
wait(r'test: (\d+) passed, 0 failed \(of \1\)', 300)

# Two questions at the same moment.  The second one waits for its turn, and both are answered in
# about the time of the two in a row.  Without the turn the model would read a whole text again
# after every token of the other one, and that takes minutes.
asked, by_model = counts()
began = time.time()
say('tellme -v how do i delete a folder\n')
time.sleep(0.3)
terminal(1)
say('tellme -v how do i leave vi\n')
wait(STATS, 300)
now = until_counted((asked + 2, by_model + 2))
took = time.time() - began
if now != (asked + 2, by_model + 2):
    sys.exit(f'{text[-3000:]}\ntest-emu-model: two at the same moment: the model answered '
             f'{now[1] - by_model} of 2')
if took > 1.5 * in_a_row + 3:
    sys.exit(f'test-emu-model: two at the same moment took {took:.1f} s, and {in_a_row:.1f} s '
             'in a row')
print(f'two at the same moment: {took:.1f} s; in a row: {in_a_row:.1f} s')

# Two questions, typed ahead, and `test all` on the other terminal while the model computes for
# them.  Its test of the model asks the machine from two files of its own, so three texts want
# the turn.
terminal(0)
asked, by_model = counts()
say('tellme -v how do i delete a folder\n')
say('tellme -v how do i leave vi\n')
time.sleep(0.3)
terminal(1)
began = time.time()
say('test all\n')
wait(r'test: (\d+) passed, 0 failed \(of \1\)', 300)
print(f'test all beside two questions: {time.time() - began:.1f} s')
now = until_counted((asked + 2, by_model + 2))
if now != (asked + 2, by_model + 2):
    sys.exit(f'{text[-3000:]}\ntest-emu-model: with test all beside them the model answered '
             f'{now[1] - by_model} of 2')

# The model's device is a stream of two pieces, a module on a driver (ADR-0019).  /proc/streams
# shows them while tellme asks, and not before or after: the stream is tellme's open file.
PIECES = 'strhead -> model -> virtio_model'
terminal(0)
asked, by_model = counts()
if in_streams(PIECES, 1):
    sys.exit('test-emu-model: the stream of the model is open, and nobody asks')
say('tellme -v how do i delete a folder\n')
time.sleep(0.3)
terminal(1)
if not in_streams(PIECES):
    sys.exit(f'{text[-3000:]}\ntest-emu-model: /proc/streams does not show {PIECES} '
             'while tellme asks')
now = until_counted((asked + 1, by_model + 1))
if now != (asked + 1, by_model + 1):
    sys.exit(f'{text[-3000:]}\ntest-emu-model: with cat /proc/streams beside it the model '
             'did not answer')
if in_streams(PIECES, 1):
    sys.exit('test-emu-model: the stream of the model is still open after the answer')
print(f'/proc/streams while tellme asks: {PIECES}')
say('halt\n')
wait('switching off')
emu.wait(5)
print('test-emu-model: PASS')
