#!/usr/bin/env python3
"""test-modeld.py URL: is the server of cmd/completions.h all right?

A thousand small requests, connections that are dropped or closed half way,
requests that make no sense, and a score that must not depend on what was read
before.  With --quick nothing that needs the model."""
import http.client, json, socket, sys, time

url = [a for a in sys.argv[1:] if a != '--quick'][0].split('/')[2]
quick = '--quick' in sys.argv
addr = (url.split(':')[0], int(url.split(':')[1]))


def post(body, raw=None, timeout=60):
    c = http.client.HTTPConnection(*addr, timeout=timeout)
    c.request('POST', '/v1/completions', raw if raw is not None else json.dumps(body).encode(),
              {'Content-Type': 'application/json'})
    r = c.getresponse()
    answer = json.loads(r.read())
    c.close()
    return r.status, answer


def check(what, ok):
    if not ok: sys.exit(f'test-modeld: {what}')


t = time.time()
for i in range(1000):
    check(f'request {i} was not refused', post(dict(prompt=[-1]), timeout=5)[0] == 400)
print(f'1000 requests in {time.time() - t:.1f} s')
for i in range(10):
    socket.create_connection(addr, timeout=5).close()
    time.sleep(0.15)
s = socket.create_connection(addr, timeout=5)
s.sendall(b'GET /v1/models HTTP/1.1\r\n\r\n')
s.shutdown(socket.SHUT_WR)
got = b''
while b := s.recv(4096): got += b
check('no answer on a half closed connection', b'smollm2' in got)
for what, body, raw, want in [
        ('no prompt', {}, None, 400), ('a token that does not exist', dict(prompt=[99999999]), None, 400),
        ('1100 tokens', dict(prompt=[5] * 1100), None, 400), ('half of a request', None, b'{"prompt": "abc', 400),
        ('no JSON', None, b'\x00\xff{{{[', 400), ('5000 brackets', None, b'[' * 5000, 400)]:
    check(f'{what} was not refused', post(body, raw)[0] == want)
if not quick:
    code, a = post(dict(prompt='The capital of France is', max_tokens=1))
    check(f'the capital of France is {a}', code == 200 and a['choices'][0]['text'] == ' Paris')
    ask = dict(prompt=[504, 3575, 282, 4649, 314], max_tokens=1, logprobs=1, echo=True)
    first = post(ask)[1]['choices'][0]['logprobs']
    post(dict(prompt=[504, 3575, 9, 9], max_tokens=1))
    check('a score depends on what was read before', post(ask)[1]['choices'][0]['logprobs'] == first)
    print('scores', first['token_logprobs'])
print('test-modeld: PASS')
