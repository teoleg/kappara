#!/usr/bin/env python3
"""Check that the pages in man/ fit tellme and the source.

  check-pages.py

tellme shows one paragraph of a page, never the page.  So each has to make sense
alone, and be short enough to be read whole by the search.  And a page that says
where something is in the source must not be wrong after a file or a function
moved.  An error here ends the build.
"""
import glob, os, re, sys

HEADINGS = ('How it works', 'Why it is made this way', 'In the source')
LONGEST = 560       # characters; the search reads the first 128 tokens
# A paragraph that begins so is about something in the one before it.
LEANS = re.compile(r'(It|Its|This|That|These|Those|They|Then|So|But|Also|Therefore|Both|'
                   r'Such|Here|There it|After that|Otherwise|Instead)\b')
PATH = re.compile(r'(?<![\w/.])((?:uts|include|cmd|user|lib|docs|ios|tools)/[\w./-]*\w)')
NAME = re.compile(r'\b([a-z]+(?:_[a-z0-9]+)+)\b(?!\.\w)')
TOP = ('uts', 'include', 'user', 'cmd', 'lib')

wrong = []
source = ''.join(open(f, errors='replace').read() for top in TOP
                 for f in glob.glob(top + '/**/*.[chS]', recursive=True))
names = set(re.findall(r'\w+', source))

for page in sorted(glob.glob('man/*.txt')):
    text = open(page).read()
    parts = [p.strip() for p in re.split(r'\n\s*\n', text)][1:]
    heads = [p for p in parts if p in HEADINGS]

    def say(what):
        wrong.append(f'{page}: {what}')

    if heads != [h for h in HEADINGS if h in heads]:
        say('the order is ' + ', '.join(HEADINGS))
    if 'How it works' in heads and 'In the source' not in heads and page != 'man/compare.txt':
        say('"How it works" without "In the source"')
    for p in parts:
        if p in HEADINGS:
            continue
        p = re.sub(r'\n\? .*', '', p)
        first = ' '.join(p.split()[:6])
        if LEANS.match(p):
            say(f'"{first} ..." does not make sense alone')
        if len(p) > LONGEST:
            say(f'"{first} ..." has {len(p)} characters, more than {LONGEST}')
        for path in PATH.findall(p):
            if not (glob.glob(path) or glob.glob(path + '*')):
                say(f'there is no {path}')
        for name in NAME.findall(re.sub(r'\$\w+', '', p)):
            if name not in names:
                say(f'the source has no {name}')

# docs/ADR.md lists the decisions with their status.
table = dict(re.findall(r'^\| \[\d+\]\(adr/([\w.-]+)\) \|.*\| (\w+) \|$', open('docs/ADR.md').read(), re.M))
for f in sorted(glob.glob('docs/adr/*.md')):
    name = os.path.basename(f)
    status = re.search(r'^status: (\w+)', open(f).read(), re.M)[1]
    link = os.path.islink('.claude/rules/' + name)
    if table.pop(name, None) != status:
        wrong.append(f'docs/ADR.md: {name} is {status}')
    if link != (status == 'accepted'):
        wrong.append(f'{f}: {status}, but {"" if link else "not "}linked in .claude/rules')
wrong += [f'docs/ADR.md: there is no {name}' for name in table]

for w in wrong:
    print(w, file=sys.stderr)
sys.exit(bool(wrong))
