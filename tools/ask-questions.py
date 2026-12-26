#!/usr/bin/env python3
"""ask-questions.py EMU KERNEL MODEL QUESTIONS OUT.json

Type each question of a list into kappara, as a person does on the phone, and keep what came back.
That is how the numbers about tellme's answers in docs/BENCHMARK.md were made.

  EMU        the app's emulator, build/emu
  KERNEL     build/kernel.img
  MODEL      the big model, build/gemma4.model
  QUESTIONS  one question on a line (tools/tellme-questions.txt)
  OUT.json   for each question:
               notes     what the model got to read (tellme -n)
               close     how sure the search was of its text
               shown     what a person sees
               outcome   what the model did, in tellme -v's words; nothing when it was not asked
               stopped   the word that is in no note, and the sentence that was not shown for it
               tokens    read, in ms, written, in ms

Nothing here judges an answer: a reader does that, with the notes beside it.
"""
import codecs, json, re, subprocess, sys, threading, time

if len(sys.argv) != 6:
    sys.exit(__doc__)
emu_path, kernel, model, questions, out = sys.argv[1:]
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
    return '\n\n'.join(' '.join(p.split()) for p in '\n'.join(lines).split('\n\n')).strip()


NOTES = r'\(closeness (\d\.\d\d): [^)]*\)|The model gets no notes for this question\.'
END = r'\[(how|using it, not how) it is made\]'
ASIDE = r'\[\d\.\d\d |\[read \d|\[the model|\[not shown, |\[how it is made|\[using it, not how'

if not wait('listening on TCP port 21', 60):
    sys.exit('ask-questions.py: kappara did not start')
time.sleep(4)
at = len(text)
results = []
for q in [l.strip() for l in open(questions) if l.strip()]:
    typed = re.sub(r"[\"'`;|&<>$()*\\]", '', q)         # what the shell would take as its own
    start = at
    say(f'tellme -n {typed}\n')
    m = wait(NOTES, 120)
    notes = together(lines_of(text[start:at], typed))
    notes = re.sub(r'\(closeness \d\.\d\d: [^)]*\)\s*$', '', notes).strip()
    wait(r'kappara:/# ', 20)

    start, began = at, time.time()
    say(f'tellme -v {typed}\n')
    ended = wait(END, 600)
    raw = lines_of(text[start:at], typed)
    whole = '\n'.join(raw)
    seen = []
    for l in raw:
        if re.match(ASIDE, l):
            break
        seen.append(l)
    stats = re.search(r'\[read (\d+) tokens in (\d+) ms, wrote (\d+) in (\d+) ms\]', whole)
    joined = ' '.join(whole.split())
    outcome = re.search(r'\[the model[^\]]*\]', joined)
    stopped = re.search(r'\[not shown, since "(.+?)" is in no note: (.+?)\](?= \[|$)', joined)
    results.append(dict(question=q, notes=notes, close=float(m.group(1)) if m and m.group(1) else None,
                        shown=together(seen), outcome=outcome.group()[1:-1] if outcome else None,
                        stopped=list(stopped.groups()) if stopped else None,
                        tokens=[int(x) for x in stats.groups()] if stats else None,
                        seconds=round(time.time() - began, 1)))
    print(f'{len(results):3d} {results[-1]["seconds"]:6.1f} s  {q[:48]:48s}  {results[-1]["outcome"] or "-"}', flush=True)
    if not ended:
        print('ask-questions.py: no end of the answer, stopping', file=sys.stderr)
        break
    wait(r'kappara:/# ', 20)
say('halt\n')
wait('switching off', 10)
emu.kill()
json.dump(results, open(out, 'w'), indent=1, ensure_ascii=False)

asked = [r for r in results if r['tokens']]
read, read_ms, wrote, wrote_ms = (sum(r['tokens'][i] for r in asked) for i in range(4))
print(f'{len(results)} questions; the model was asked for {len(asked)} and answered',
      sum(1 for r in results if r['outcome'] and r['outcome'].startswith('the model answered')))
if read_ms and wrote_ms:
    print(f'read {read} tokens at {read * 1e3 / read_ms:.0f} a second, wrote {wrote} at {wrote * 1e3 / wrote_ms:.1f}')
