#!/usr/bin/env python3
"""What kappara shows fits the window, and follows when that gets another size (make smoke-emu).

  test-window.py EMU KERNEL SCREEN FILE

kappara runs in a terminal of 46 by 30 letters, like on a phone.  SCREEN is build/test-vt: it
says what the app's terminal looks like after some bytes.  FILE is the biggest file of /usr/src."""
import fcntl, os, pty, re, struct, subprocess, sys, termios, threading, time

emu, kernel, show, big = sys.argv[1:]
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


def edited(what, keys, want):
    """The keys change the line at the prompt to this one.  ^ is where the cursor stands then."""
    os.write(tty, keys.encode())
    row, column = divmod(len('kappara:/# ') + want.index('^'), cols)
    want = 'kappara:/# ' + want.replace('^', '')
    want = [want[i:i + cols].rstrip() for i in range(0, len(want), cols)] + [''] * 3
    end = time.time() + 10
    while True:
        lines, cursor = screen(at)
        got = lines[:4], cursor.split(',  ')[0].split(', ')[0]
        if got == (want[:4], f'cursor {column},{row}'): return
        if time.time() > end: fail(f'{what}: {got!r} and not {want[:4]!r}, cursor {column},{row}')
        time.sleep(0.01)


edited('the last command', '\x1b[A', 'stty^')
edited('taken away', '\x7f' * 4, '^')
digits = '0123456789' * 9
edited('a long line again', digits, digits + '^')
edited('Home goes up two rows', '\x1b[H', '^' + digits)
edited('a letter there', 'X', 'X^' + digits)
edited('Right', '\x1b[C' * 40, 'X' + digits[:40] + '^' + digits[40:])
edited('Left', '\x1b[D' * 2, 'X' + digits[:38] + '^' + digits[38:])
edited('Delete, and the rows below follow', '\x1b[3~' * 3, 'X' + digits[:38] + '^' + digits[41:])
edited('Backspace over the edge', '\x7f' * 9, 'X' + digits[:29] + '^' + digits[41:])
edited('End', '\x1b[F', 'X' + digits[:29] + digits[41:] + '^')
edited('Ctrl-U', '\x15', '^')

# vi: the status bar is the last row, and lines that are too wide go on below.
at = say('vi /etc/motd\n', rb'NORMAL motd 1:1')
time.sleep(0.2)
lines = screen(at)[0]
check('the bar of vi', lines[29][:15], 'NORMAL motd 1:1')
lines = size(60, 20, rb'NORMAL motd 1:1')
check('its bar in another window', lines[19][:15], 'NORMAL motd 1:1')
say(':q!\n', rb'kappara:/# $')
size(46, 30, b'')

# A tab goes to the next eighth column, and a letter with more bytes takes one.
at = say('vi /home/w\n', rb'NORMAL w 1:1')
say('ié\tone\rа—b\x7f\x7fc', rb'INSERT w \[\+\] 2:3')
time.sleep(0.1)
lines, cursor = screen(at)
check('a tab', lines[:3], ['é       one', 'аc', '~'])
check('the cursor after it', cursor.split(',  ')[0].split(', ')[0], 'cursor 2,1')

# A line that is higher than the window: the row with the cursor is always there.
size(46, 10, rb'2:3')
say('\rx' + 'y' * 46 * 12 + 'z', rb'INSERT w \[\+\] 3:555')
time.sleep(0.1)
lines, cursor = screen(at)
check('the end of a very long line', (lines[7], lines[8], cursor.split(', ')[0]), ('y' * 46, 'yz', 'cursor 2,8'))
say('\x1b0', rb'NORMAL w \[\+\] 3:1 ')
time.sleep(0.1)
check('and its beginning', screen(at)[0][0], 'x' + 'y' * 45)
say(':q!\n', rb'kappara:/# $')


def shown(s):
    """The rows that a line of a file takes."""
    s = s.expandtabs(8)
    return [s[i:i + cols] for i in range(0, len(s), cols)] or ['']


# The biggest file of /usr/src, page by page in vi and in more: every row comes.  The window is as
# wide as a phone's, and higher, to have fewer pages.
size(46, 100, b'')
with open(big) as f:
    whole = f.read()
rows_of_it = [r.rstrip() for l in whole.split('\n')[:-1] for r in shown(l)]
at, seen, last = say(f'vi /usr/src/{big}\n', rb'NORMAL \S+ 1:1 '), 0, None
while True:
    time.sleep(0.004)
    page = [l for l in screen(at)[0][:rows - 1] if l != '~']
    if page == last: break
    # A line that fills its last row has one more while the cursor is in it.
    more = next((i for i in range(1, len(page)) if len(page[i - 1]) == cols and not page[i]), None)
    pages = [page] + ([page[:more] + page[more + 1:]] if more else [])
    found = next(((i, p) for i in range(seen, max(seen - rows, -1), -1) for p in pages if rows_of_it[i:i + len(p)] == p), None)
    if not found: fail(f'vi: after row {seen} of {big} comes\n' + '\n'.join(page))
    seen, last = found[0] + len(found[1]), page
    if seen == len(rows_of_it): break
    at = say('\x06', rb'\x1b\[0m\x1b\[\d+;\d+H$')
check('vi at the end of it', seen, len(rows_of_it))
for _ in range(400):
    at = say('\x1b[5~', rb'\x1b\[0m\x1b\[\d+;\d+H$')
    if re.search(rb'NORMAL \S+ 1:1 ', text[at:]): break
time.sleep(0.1)
check('and back at its beginning', screen(at)[0][:rows - 1], rows_of_it[:rows - 1])
say(':q\n', rb'kappara:/# $')
at, rest = say(f'more /usr/src/{big}\n', rb'--More--$|# $'), whole
at += text[at:].index(b'\n') + 1
while True:
    page = re.sub(rb'^\r *\r', b'', text[at:]).replace(b'\r', b'').decode()
    end = not page.endswith('--More--')
    page = page[:page.rindex('kappara:/# ')] if end else page[:-8]
    if not rest.startswith(page): page = page[:-1]	# more ended a line that goes on
    if not rest.startswith(page): fail(f'more: {page[:200]!r} and not {rest[:200]!r}')
    rest = rest[len(page):]
    if end: break
    at = say(' ', rb'--More--$|# $')
check('more has shown all of it', rest, '')
size(60, 20, b'')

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
