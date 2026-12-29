#!/usr/bin/env python3
"""ask-questions.py EMU KERNEL MODEL QUESTIONS OUT.json

Type each question of a list into kappara, as a person does on the phone, and keep what came back.
That is how the numbers about tellme's answers in docs/BENCHMARK.md were made.

  EMU        the app's emulator, build/emu
  KERNEL     build/kernel.img
  MODEL      the model, build/gemma4.model
  QUESTIONS  tools/tellme-questions.txt: a question, a TAB, the pages that hold its answer
  OUT.json   for each question, from tellme -v:
               pieces    those that were found: how near, the file, and whether the model named it
               wrote     what the model wrote when it was asked which pieces help
               shown     what a person sees
               under     the grey line under the answer
               tokens    read, in ms, written, in ms
               steps     ms for the words, the choice and the answer

It counts three things, by the pages in QUESTIONS: is such a page among the pieces, did the
model name a piece, and did it name none where kappara's texts say nothing.  Whether an answer is
right it does not judge: a reader does that.
"""
import codecs, json, re, subprocess, sys, threading, time

if len(sys.argv) != 6:
    sys.exit(__doc__)
emu_path, kernel, model, questions, out = sys.argv[1:]

asked = []                      # (group, question, pages, nothing)
group = ''
for l in open(questions):
    l = l.rstrip('\n')
    if l.startswith('## '):
        group = l[3:]
    elif l and not l.startswith('#'):
        q, _, pages = l.partition('\t')
        pages = pages.split()
        asked.append((group, q.strip(), [p for p in pages if p != '-'], '-' in pages))

emu = subprocess.Popen([emu_path, '-smp', '4', '-model', model, kernel],
                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
text, at = '', 0


def listen():
    global text
    decode = codecs.getincrementaldecoder('utf-8')(errors='replace').decode
    while b := emu.stdout.read1(4096):
        text += decode(b).replace('\0', '')


threading.Thread(target=listen, daemon=True).start()


def wait(what, seconds):
    """Up to the next text like this; None when it does not come."""
    global at
    end = time.time() + seconds
    while not (m := re.search(what, text[at:])):
        if time.time() > end or emu.poll() is not None:
            return None
        time.sleep(0.02)
    at += m.end()
    return m


def say(line):
    emu.stdin.write(line.encode())
    emu.stdin.flush()


def lines_of(s, typed):
    """The lines as they stand on the screen at the end, without tellme's frame."""
    s = re.sub(r'\x1b\[[0-9;?]*[A-Za-z]', '', s)
    got = [l.rstrip('\r').split('\r')[-1].rstrip() for l in s.split('\n')]     # the thinking line is drawn over
    return [l for l in got if '─' not in l and typed not in l]


def together(lines):
    """tellme breaks lines for a phone's screen: a paragraph on one line again."""
    return ' '.join(' '.join(lines).split())


PIECE = r'\[(\d+): (\d\.\d\d) (.+?)(?:, line (\d+))?(, named|, left out: no room)?\]$'
END = r'\[the model answered[^\]]*\]'

if not wait('listening on TCP port 21', 60):
    sys.exit('ask-questions.py: kappara did not start')
time.sleep(4)
at = len(text)
results = []
for group, q, pages, nothing in asked:
    typed = re.sub(r"[\"'`;|&<>$()*\\]", '', q)         # what the shell would take as its own
    start, began = at, time.time()
    say(f'tellme -v {typed}\n')
    ended = wait(END, 600)
    raw = lines_of(text[start:at], typed)
    seen = []
    for l in raw:
        if l.startswith("[the model's words"):
            break
        seen.append(l)
    seen = together(seen)
    under = re.search(r'\((?:read for this: |man |teach |docs/|README|from what the model|the model wrote)[^()]*(?:\([^()]*\)[^()]*)*\)$', seen)
    whole = '\n'.join(raw)
    pieces = [dict(close=float(m.group(2)), file=m.group(3), named=m.group(5) == ', named')
              for m in (re.match(PIECE, l) for l in raw) if m]
    wrote = re.search(r'\[the model wrote of them: (.*)\]', whole)
    stats = re.search(r'\[read (\d+) tokens in (\d+) ms, wrote (\d+) in (\d+) ms\]', whole)
    steps = re.search(r'\[steps: the words (\d+) ms,(?: the choice (\d+) ms,)? the answer (\d+) ms\]', whole)
    results.append(dict(group=group, question=q, pages=pages, nothing=nothing, pieces=pieces,
                        wrote=wrote.group(1) if wrote else None,
                        shown=seen[:under.start()].strip() if under else seen,
                        under=under.group() if under else None,
                        tokens=[int(x) for x in stats.groups()] if stats else None,
                        steps=[int(x or 0) for x in steps.groups()] if steps else None,
                        seconds=round(time.time() - began, 1)))
    r = results[-1]
    r['found'] = any(p['file'] in pages for p in pieces)
    r['named'] = any(p['named'] for p in pieces)
    print(f'{len(results):3d} {r["seconds"]:5.1f} s  {q[:50]:50s}  '
          f'{"page found" if r["found"] else "no page   "}  wrote: {r["wrote"]}', flush=True)
    if not ended:
        print('ask-questions.py: no end of the answer, stopping', file=sys.stderr)
        break
    wait(r'kappara:/# ', 20)
say('halt\n')
wait('switching off', 10)
emu.kill()
json.dump(results, open(out, 'w'), indent=1, ensure_ascii=False)

print()
for g in dict.fromkeys(r['group'] for r in results):
    of = [r for r in results if r['group'] == g and r['pages']]
    print(f'{g}: a page with the answer is among the pieces for {sum(r["found"] for r in of)} of {len(of)}')
about = [r for r in results if not r['nothing'] and r['found']]
print(f'of the {len(about)} with such a page among the pieces, the model named a piece for '
      f'{sum(r["named"] for r in about)}')
lost = [r for r in results if not r['nothing'] and not r['found']]
print(f'of the {len(lost)} without such a page among the pieces, it named a piece for '
      f'{sum(r["named"] for r in lost)}')
none = [r for r in results if r['nothing']]
print(f'of the {len(none)} that kappara\'s texts say nothing about, it named none for '
      f'{sum(not r["named"] for r in none)}')
timed = [r for r in results if r['tokens']]
read, read_ms, wrote, wrote_ms = (sum(r['tokens'][i] for r in timed) for i in range(4))
if read_ms and wrote_ms:
    took = sorted(r['seconds'] for r in timed)
    print(f'read {read} tokens at {read * 1e3 / read_ms:.0f} a second, wrote {wrote} at '
          f'{wrote * 1e3 / wrote_ms:.1f}; an answer took {sum(took) / len(took):.1f} s, '
          f'the longest {took[-1]:.1f} s')
