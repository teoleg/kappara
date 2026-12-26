#!/usr/bin/env python3
"""What kappara shows fits the window, and follows when that gets another size (make smoke-emu).

  test-window.py EMU KERNEL SCREEN

kappara runs in a terminal of 46 by 30 letters, like on a phone.  SCREEN is build/test-vt: it
says what the app's terminal looks like after some bytes."""
import fcntl, os, pty, re, struct, subprocess, sys, termios, threading, time

emu, kernel, show = sys.argv[1:]
cols, rows = 46, 30
text = b''
pid, tty = pty.fork()
if pid == 0:
    fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack('HHHH', rows, cols, 0, 0))
    os.execv(emu, [emu, kernel])


def listen():
    global text
    try:
        while b := os.read(tty, 4096): text += b
    except OSError:
        pass


def fail(why):
    os.kill(pid, 9)
    sys.exit(f'test-window: {why}')


def screen(since):
    """The lines of the window, and the cursor, after what came since then."""
    out = subprocess.run([show, str(cols), str(rows)], input=text[since:], stdout=subprocess.PIPE).stdout.decode()
    lines = out.split('\n')
    return [l.split('|', 1)[1] for l in lines[:rows]], lines[rows]


def wait(what, since, seconds=10):
    end = time.time() + seconds
    while not re.search(what, text[since:]):
        if time.time() > end: fail(f'no {what!r} in\n' + '\n'.join(screen(since)[0]))
        time.sleep(0.01)


def say(keys, what, since=None):
    """Press the keys, wait for what they lead to, and return where that began."""
    n = len(text)
    os.write(tty, keys.encode())
    wait(what, n if since is None else since)
    return n


def size(c, r, what):
    """Another size: the program in front has to draw again."""
    global cols, rows
    n, cols, rows = len(text), c, r
    fcntl.ioctl(tty, termios.TIOCSWINSZ, struct.pack('HHHH', r, c, 0, 0))
    wait(what, n)
    time.sleep(0.2)
    return screen(n)[0]


def check(what, got, want):
    if got != want: fail(f'{what}: {got!r} and not {want!r}')


threading.Thread(target=listen, daemon=True).start()
wait(rb'listening on TCP port 21', 0, 30)
time.sleep(0.5)
say('\n', rb'# $')
say('stty\n', b'rows 30; columns 46')
wait(rb'46\s+kappara:/# $', 0)

# A line longer than the window, taken back over the edge and typed again.
at = len(text) - len('kappara:/# ')
long = 'echo ' + '0123456789' * 9
say(long + 'X', b'X')
line = 'kappara:/# ' + long + 'X'
lines, cursor = screen(at)
check('a long line', lines[:4], [line[:46], line[46:92], line[92:], ''])
say('\x7f' * 70 + 'Y', b'Y')
lines, cursor = screen(at)
line = 'kappara:/# ' + (long + 'X')[:-70] + 'Y'
check('taken back', lines[:4], [line, '', '', ''])
check('the cursor', cursor.split(',  ')[0].split(', ')[0], f'cursor {len(line)},0')
say('\x1b[A', rb'stty$')			# the last command again
check('the last command', screen(at)[0][:3], ['kappara:/# stty', '', ''])
say('\x7f' * 4, rb'(\x08 \x08){4}$')

# vi: the status bar is the last row, and lines that are too wide go on below.
at = say('vi /etc/motd\n', rb'NORMAL motd 1:1')
time.sleep(0.2)
lines = screen(at)[0]
check('the bar of vi', lines[29][:15], 'NORMAL motd 1:1')
lines = size(60, 20, rb'NORMAL motd 1:1')
check('its bar in another window', lines[19][:15], 'NORMAL motd 1:1')
say(':q!\n', rb'kappara:/# $')

# kc: the list only, and what is known about a file too when there is room.
at = say('kc\n', b'Quit')
time.sleep(0.2)
lines = screen(at)[0]
check('the frame of kc', (lines[0][0], lines[0][59], lines[17][0], lines[17][59]), ('╔', '╗', '╚', '╝'))
check('no info', ' Info ' in lines[0], False)
check('its keys', lines[19], '1Help 3View 4Edit 5Copy 6Move 7Dir 8Del qQuit')
lines = size(100, 25, b'Quit')
check('info', (' Info ' in lines[0], lines[0][99], lines[24][-5:]), (True, '╗', 'qQuit'))
lines = size(46, 30, b'Quit')
check('small again', (lines[0][45], lines[29][-5:]), ('╗', 'qQuit'))
say('q', rb'kappara:/# $')

# No program writes over the edge: help, a page of the manual, tables of /proc.
for command in 'help', 'man terminal', 'ps', 'netstat', 'cat /proc/slabinfo':
    at = say(command + '\n', rb'\n\r?kappara:/# $')
    for l in re.sub(rb'\x1b\[[0-9;]*[A-Za-z]', b'', text[at:]).decode(errors='replace').split('\n'):
        if len(l.rstrip()) > 46: fail(f'{command}: too wide: {l.rstrip()!r}')

say('halt\n', b'switching off')
os.waitpid(pid, 0)
print('test-window: PASS')
