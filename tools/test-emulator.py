#!/usr/bin/env python3
"""Compare the emulator of the iPhone app (ios/emu) with QEMU, instruction by
instruction.

  tools/test-emulator.py EMU [--count N] [--seed S]
  tools/test-emulator.py EMU --one WORD      show all registers for one of them

Random instructions of every kind that ios/emu knows run in both, with registers
full of difficult values: the results have to be equal.  An instruction that does not exist must
be undefined in both.  What ios/emu leaves out on purpose is listed at the end.
"""
import argparse, collections, os, random, struct, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
HARNESS = os.path.join(HERE, '..', 'ios', 'emu', 'test', 'harness.c')

# Name, pattern (x: any bit), how: 'mem' uses memory, 'new' is not in a Cortex-A72.
KINDS = [
    ('adr',             'xxx10000xxxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('add immediate',   'xxx100010xxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('logic immediate', 'xxx100100xxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('move wide',       'xxx100101xxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('bitfield',        'xxx100110xxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('extract',         'x00100111x0xxxxxxxxxxxxxxxxxxxxx', ''),
    ('logic register',  'xxx01010xxxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('add register',    'xxx01011xxxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('add with carry',  'xxx11010000xxxxx000000xxxxxxxxxx', ''),
    ('conditional compare', 'xx111010010xxxxxxxxxx0xxxxx0xxxx', ''),
    ('conditional select',  'xx011010100xxxxxxxxx0xxxxxxxxxxx', ''),
    ('two sources',     'x0011010110xxxxx00xxxxxxxxxxxxxx', ''),
    ('one source',      'x10110101100000000xxxxxxxxxxxxxx', ''),
    ('three sources',   'x0011011xxxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('b.cond',          '010101000000000000000000010x' + 'xxxx', ''),
    ('cbz',             'x011010x0000000000000000010xxxxx', ''),
    ('tbz',             'x011011xxxxxx00000000000010xxxxx', ''),
    ('load literal',    'xx011x00000000000000000010xxxxxx', ''),
    ('load immediate',  'xx111x01xx000000xxxxxxxxxxxxxxxx', 'mem'),
    ('load 9 bits',     'xx111x00xx0xxxxxxxxxxxxxxxxxxxxx', 'mem'),
    ('load register',   'xx111x00xx1xxxxxxxxx10xxxxxxxxxx', 'mem'),
    ('load pair',       'xx101x0xxxxxxxxxxxxxxxxxxxxxxxxx', 'mem'),
    ('exclusive',       'xx001000x1011111x11111xxxxxxxxxx', 'mem'),
    ('store release',   'xx001000100111111' + '11111xxxxxxxxxx', 'mem'),
    ('structures',      '0x0011000x000000xxxxxxxxxxxxxxxx', 'mem'),
    ('structures post', '0x0011001x0xxxxxxxxxxxxxxxxxxxxx', 'mem'),
    ('one structure',   '0x0011010xx00000xxxxxxxxxxxxxxxx', 'mem'),
    ('one structure post', '0x0011011xxxxxxxxxxxxxxxxxxxxxxx', 'mem'),
    ('fp two sources',  '000111100x1xxxxxxxxx10xxxxxxxxxx', ''),
    ('fp one source',   '00011110xx1xxxxxx10000xxxxxxxxxx', ''),
    ('fp compare',      '000111100x1xxxxx001000xxxxx0x000', ''),
    ('fp constant',     '000111100x1xxxxxxxx10000000xxxxx', ''),
    ('fp conditional',  '000111100x1xxxxxxxxxx1xxxxxxxxxx', ''),
    ('fp three',        '000111110xxxxxxxxxxxxxxxxxxxxxxx', ''),
    ('fp and integers', 'x0011110xx1xxxxx000000xxxxxxxxxx', ''),
    ('fp fixed point',  'x00111100x0xxxxxxxxxxxxxxxxxxxxx', ''),
    ('vector same',     '0xx01110xx1xxxxxxxxxx1xxxxxxxxxx', ''),
    ('vector longer',   '0xx01110xx1xxxxxxxxx00xxxxxxxxxx', ''),
    ('vector one',      '0xx01110xx10000xxxxx10xxxxxxxxxx', ''),
    ('vector across',   '0xx01110xx11000xxxxx10xxxxxxxxxx', ''),
    ('vector copy',     '0xx01110000xxxxx0xxxx1xxxxxxxxxx', ''),
    ('vector permute',  '0x001110xx0xxxxx0xxx10xxxxxxxxxx', ''),
    ('vector table',    '0x001110000xxxxx0xxx00xxxxxxxxxx', ''),
    ('vector extract',  '0x101110000xxxxx0xxxx0xxxxxxxxxx', ''),
    ('vector constant', '0xx0111100000xxxxxxxx1xxxxxxxxxx', ''),
    ('vector shift',    '0xx011110xxxxxxxxxxxx1xxxxxxxxxx', ''),
    ('vector element',  '0xx01111xxxxxxxxxxxxx0xxxxxxxxxx', ''),
    ('dot product',     '0xx01110100xxxxx100101xxxxxxxxxx', 'new'),
    ('dot product element', '0xx0111110xxxxxx1110x0xxxxxxxxxx', 'new'),
    ('scalar same',     '01x11110xx1xxxxxxxxxx1xxxxxxxxxx', ''),
    ('scalar one',      '01x11110xx10000xxxxx10xxxxxxxxxx', ''),
    ('scalar pair',     '01x11110xx11000xxxxx10xxxxxxxxxx', ''),
    ('scalar copy',     '01011110000xxxxx000001xxxxxxxxxx', ''),
    ('scalar shift',    '01x111110xxxxxxxxxxxx1xxxxxxxxxx', ''),
    ('scalar element',  '01x11111xxxxxxxxxxxxx0xxxxxxxxxx', ''),
]

def pick(rng, pattern):
    assert len(pattern) == 32, pattern
    return int(''.join(rng.choice('01') if c == 'x' else c for c in pattern), 2)

def make(rng, count, new):
    tests = []
    for name, pattern, how in KINDS:
        if (how == 'new') != new: continue
        for _ in range(count):
            w = pick(rng, pattern)
            if name == 'three sources' and w >> 21 & 3 == 2: w |= 31 << 10   # smulh: no other is allowed
            rt, rn, rm, rt2 = w & 31, w >> 5 & 31, w >> 16 & 31, w >> 10 & 31
            if how == 'mem':
                # Overlapping registers are unpredictable; so avoid them.
                if len({rt, rn, rm, rt2, (rt + 1) & 31, (rt + 2) & 31, (rt + 3) & 31} - {31}) < 7 \
                   or rn == 31 or rm == 31 and 'post' not in name:
                    w = w & ~(31 | 31 << 5) | rng.randrange(0, 8) | rng.randrange(12, 18) << 5
                    if name in ('load register', 'one structure post', 'structures post'):
                        w = w & ~(31 << 16) | rng.randrange(20, 31) << 16
                    if name == 'load pair':
                        w = w & ~(31 << 10) | rng.randrange(18, 31) << 10
                    rt, rn, rm = w & 31, w >> 5 & 31, w >> 16 & 31
                tests.append((name, w, 1, rn, rm if name in ('load register',) else 30, len(tests)))
            else:
                tests.append((name, w, 0, 0, 0, len(tests)))
    return tests

def inputs(rng, n):
    whole = [0, 1, 2, 7, 31, 32, 63, 64, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0x7fffffff, 0x80000000,
             0xffffffff, 1 << 32, (1 << 63) - 1, 1 << 63, (1 << 64) - 1, (1 << 64) - 2]
    f32 = [0, 1 << 31, 0x3f800000, 0xbf800000, 0x3f000000, 0x40200000, 0xc0200000, 0x7f800000,
           0xff800000, 0x7fc00000, 0xffc12345, 0x7f812345, 0xff800001, 0x00000001, 0x807fffff,
           0x7f7fffff, 0x4f000000, 0xcf000000, 0x4f800000, 0x5f000000, 0x33800000, 0x477fe000,
           0x477ff000, 0x38800000, 0x387fc000]
    f64 = [0, 1 << 63, 0x3ff << 52, 0xbff << 52, 0x3fe << 52, 0x4004 << 48, 0xc004 << 48,
           0x7ff << 52, 0xfff << 52, 0x7ff8 << 48, 0xfff8123456789abc, 0x7ff0000012345678, 1,
           0x7fefffffffffffff, 0x43e << 52, 0xc3e << 52, 0x41e << 52, 0x47efffffe0000000,
           0x47effffff0000000, 0x380 << 52, 0x3e60000000000000, 0x40effe0000000000, 0x40effc0000000000]
    def x():
        r = rng.random()
        return rng.choice(whole) if r < .35 else rng.getrandbits(64) >> rng.randrange(64) \
            if r < .6 else rng.getrandbits(64)
    def v():
        r = rng.random()
        if r < .3: return rng.choice(f64)
        if r < .4: return struct.unpack('Q', struct.pack('d', rng.uniform(-1e3, 1e3)))[0]
        if r < .7: return rng.choice(f32) | rng.choice(f32) << 32
        if r < .8: return struct.unpack('Q', struct.pack('ff', rng.uniform(-1e3, 1e3),
                                                          rng.gauss(0, 3)))[0]
        if r < .85: return x()
        return rng.getrandbits(64)
    sets = []
    for _ in range(n):
        sets.append([x() for _ in range(31)] + [rng.getrandbits(40) << 4]
                    + [rng.getrandbits(4) << 28, 0] + [v() for _ in range(64)])
    return sets

def build(tmp, tests, sets, nsets, dump):
    with open(f'{tmp}/list.c', 'w') as f:
        f.write('#include <stdint.h>\nstruct test { uint32_t w, seed; uint16_t k; uint8_t rn, rm; };\n'
                'struct state { uint64_t x[98]; };\n')
        f.write(f'const unsigned ntests = {len(tests)}, ninputs = {len(sets)};\n')
        f.write('const struct test tests[] = {\n'
                + ''.join(f'{{{w:#x},{at},{k},{rn},{rm}}},\n' for _, w, k, rn, rm, at in tests) + '};\n')
        f.write('const struct state inputs[] = {\n'
                + ''.join('{{' + ','.join(f'{x:#x}UL' for x in s) + '}},\n' for s in sets) + '};\n')
    cross = os.environ.get('CROSS', 'aarch64-linux-gnu-')
    subprocess.run([cross + 'gcc', '-O2', '-ffreestanding', '-nostdlib', '-mgeneral-regs-only',
                    '-fno-stack-protector', '-fno-pic', '-no-pie', '-static', '-mstrict-align',
                    f'-DNSETS={nsets}', f'-DDUMP={int(dump)}', '-Wl,-Ttext-segment=0x40200000',
                    '-Wl,--section-start=.text.start=0x40201000', '-Wl,-z,noexecstack', '-Wl,--no-warn-rwx-segments',
                    '-Wl,--omagic', '-Wl,--build-id=none',
                    '-march=armv8-a+simd', '-Wa,-march=armv8.2-a+simd',
                    '-o', f'{tmp}/test.elf', HARNESS, f'{tmp}/list.c'], check=True)
    return f'{tmp}/test.elf'

def output(cmd):
    r = subprocess.run(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, timeout=300)
    return r.stdout.decode(errors='replace').replace('\r', '').splitlines()

def main():
    p = argparse.ArgumentParser()
    p.add_argument('emu')
    p.add_argument('--count', type=int, default=400, help='instructions of each kind')
    p.add_argument('--seed', type=int, default=1)
    p.add_argument('--one', type=lambda s: int(s, 16))
    a = p.parse_args()
    rng = random.Random(a.seed)
    sets = inputs(random.Random(99), 64)
    old, new = make(rng, a.count, False), make(rng, a.count, True)
    if a.one is not None:
        old, new = ([t for t in l if t[1] == a.one][:1] for l in (old, new))
        if not old and not new: old = [('?', a.one, 0, 0, 0, 0)]
    def run(cpu, tests, dump):
        qemu = ['qemu-system-aarch64', '-M', 'virt,gic-version=3', '-cpu', cpu, '-m', '128',
                '-nographic', '-nic', 'none', '-kernel']
        with tempfile.TemporaryDirectory() as tmp:
            elf = build(tmp, tests, sets, 6, dump)
            return output(qemu + [elf]), output([a.emu, elf])

    def show(cpu, test):
        for w, g in zip(*run(cpu, [test], True)): print(w if w == g else f'QEMU {w}\nours {g}')

    results = []
    for cpu, tests in ('cortex-a72', old), ('cortex-a76', new):
        if not tests: continue
        if a.one is not None: return show(cpu, tests[0])
        want, got = run(cpu, tests, False)
        if len(want) != len(tests) or len(got) != len(tests):
            sys.exit(f'{len(tests)} instructions, but QEMU printed {len(want)} and ours {len(got)}')
        results += zip(tests, want, got, [cpu] * len(tests))
    wrong, missing, undefined = collections.defaultdict(list), collections.Counter(), 0
    first = {}
    for t, w, g, cpu in results:
        undefined += w.endswith('E00') and g.endswith('E00')
        if w == g: continue
        if t[0] == 'vector element' and t[1] >> 12 & 15 == 14: continue   # 'dot product element'
        # ldtr and sttr ask for the rights of EL0, which may not touch this memory
        as_el0 = t[0] == 'load 9 bits' and t[1] >> 10 & 3 == 2
        if g.endswith('E00') and (' E' not in w or as_el0): missing[t[0]] += 1; wrong['missing: ' + t[0]].append(t[1])
        else:
            wrong[t[0]].append(t[1])
            first.setdefault(t[0], (cpu, t))
    bad = sum(len(v) for k, v in wrong.items() if not k.startswith('missing'))
    print(f'{len(results)} instructions: {len(results) - bad - sum(missing.values())} equal '
          f'({undefined} of them undefined), {sum(missing.values())} not in ours, {bad} different')
    for name, words in wrong.items():
        with tempfile.NamedTemporaryFile(suffix='.bin') as f:
            f.write(b''.join(struct.pack('<I', w) for w in words))
            f.flush()
            text = subprocess.run(['aarch64-linux-gnu-objdump', '-D', '-b', 'binary', '-m', 'aarch64',
                                   '-M', 'no-aliases', f.name], capture_output=True, text=True).stdout
        lines = [l.split('\t', 1)[1] for l in text.splitlines() if l.count('\t') >= 2]
        names = collections.Counter(l.split('\t')[1] for l in lines)
        print(f'  {name}: {len(words)}  ' + ' '.join(f'{k}:{v}' for k, v in names.most_common(14)))
        if not name.startswith('missing'):
            for l in lines[:6]: print('      ' + l)
    for name, (cpu, t) in list(first.items())[:4]:
        print(f'{name}, {t[1]:08x}:')
        show(cpu, t)
    sys.exit(bad != 0)

main()
