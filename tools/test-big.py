#!/usr/bin/env python3
"""test-big.py QEMU ELF MEGABYTES SERVER MODEL: the big model in kappara in QEMU, computed by a program there.

tellme asks it something, `test model` maps it twice, and modeld serves it over the network
(tools/test-modeld.py).  Then the same request goes to modeld in kappara and to SERVER
(build/serve-model) with the same MODEL on this machine: every score must be the same number,
though kappara computes with SVE and this machine with its own loops.  QEMU computes a model slowly."""
import http.client, json, re, socket, subprocess, sys, threading, time

qemu, elf, megabytes, server, model = sys.argv[1:]
PORT, HERE = 8088, 8089
STATS = r'\[read (\d+) tokens in (\d+) ms, wrote (\d+) in (\d+) ms\]'


class Machine:
    def __init__(self, *more):
        self.run = subprocess.Popen(
            [qemu, '-M', 'virt,gic-version=3', '-cpu', 'max', '-smp', '4', '-nographic',
             '-m', megabytes, *more, '-kernel', elf],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.text, self.at = '', 0
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        while b := self.run.stdout.read1(4096):
            self.text += b.decode(errors='replace').replace('\0', '')

    def wait(self, what, seconds):
        """Until this appears after what was found before; returns the match."""
        end = time.time() + seconds
        while not (m := re.search(what, self.text[self.at:])):
            if time.time() > end or self.run.poll() is not None: self.fail(f'no {what!r}')
            time.sleep(0.05)
        self.at += m.end()
        return m

    def say(self, line):
        self.run.stdin.write(line.encode())
        self.run.stdin.flush()

    def fail(self, why):
        self.run.kill()
        sys.exit(f'{self.text[-3000:]}\ntest-big: {why}')


one = Machine('-nic', 'none')
one.wait('listening on TCP port 21', 120)	# the last line of a boot; the prompt can come in two pieces
time.sleep(2)
start = one.at
one.say('tellme -v how do i delete a folder\n')
m = [int(x) for x in one.wait(STATS, 1500).groups()]
came_to = one.wait(r'\[the model answered[^\]]*\]', 10).group()
print(f'read {m[0]} tokens in {m[1]} ms, wrote {m[2]} in {m[3]} ms; {came_to}')
if m[0] < 100 or m[2] < 1: one.fail('the model did not read the texts and write')
if 'rmdir' not in one.text[start:one.at]: one.fail('no rmdir')
one.say('test model\n')
print(one.wait(r'model: PASS \((\d\d\d\d) MB[^)]*\)', 300).group())
one.say('halt\n')
one.wait('switching off', 30)
one.run.wait(10)

two = Machine('-global', 'virtio-mmio.force-legacy=false', '-netdev',
              f'user,id=n0,hostfwd=tcp:127.0.0.1:{PORT}-:8080', '-device', 'virtio-net-device,netdev=n0')
two.wait('listening on TCP port 21', 120)
time.sleep(2)
two.say('modeld\n')
two.wait('modeld: listening', 300)
served = subprocess.run([sys.executable, sys.argv[0].replace('test-big.py', 'test-modeld.py'),
                         f'http://127.0.0.1:{PORT}'], timeout=1500)
if served.returncode: two.fail('modeld')


def scores(port):
    """What a server says to one request: the text, and a score for each of its tokens."""
    c = http.client.HTTPConnection('127.0.0.1', port, timeout=1500)
    c.request('POST', '/v1/completions', json.dumps(dict(
        prompt='How do I see which programs are running, and how much memory is left?',
        max_tokens=8, logprobs=1, echo=True)).encode(), {'Content-Type': 'application/json'})
    return json.loads(c.getresponse().read())['choices'][0]


there = scores(PORT)
two.run.kill()
here = subprocess.Popen([server, model, str(HERE)], stdout=subprocess.DEVNULL)
for i in range(600):
    try:
        socket.create_connection(('127.0.0.1', HERE), timeout=1).close()
        break
    except OSError:
        time.sleep(0.1)
same = scores(HERE)
here.kill()
if there != same:
    sys.exit(f'in kappara: {there}\non this machine: {same}\ntest-big: not the same scores')
print(f'{len(there["logprobs"]["token_logprobs"])} scores are the same in kappara and on this machine:',
      repr(there['text']))
print('test-big: PASS')
