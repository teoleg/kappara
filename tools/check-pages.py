#!/usr/bin/env python3
"""Check the pages in man/ against the source, and the list of decisions.

  check-pages.py              the checks; an error here ends the build
  check-pages.py --commands   print everything one can type, one name in a line

A page has its headings in one order.  And a page that says where something is
in the source must not be wrong after a file or a function moved.

The list of commands is for tools/index-manual.c: man shows the pages of
commands first, and a command without a page ends the build.

Nothing here is for tellme.  It reads the pages as they are (ADR-0028).
"""
import glob, os, re, sys

HEADINGS = ('How it works', 'Why it is made this way', 'In the source')
PATH = re.compile(r'(?<![\w/.])((?:uts|include|cmd|user|lib|docs|ios|tools)/[\w./-]*\w)')
NAME = re.compile(r'\b([a-z]+(?:_[a-z0-9]+)+)\b(?!\.\w)')
TOP = ('uts', 'include', 'user', 'cmd', 'lib')


def commands():
    """Everything one can type: the shell's own commands and the programs."""
    shell = open('user/init.c').read()
    found = set(re.findall(r'!ustrcmp\(argv\[0\], "(\w+)"\)', shell))
    found |= {os.path.basename(f)[:-2] for f in glob.glob('cmd/*.c')}
    return sorted(found | set(re.findall(r'\(bin, "(\w+)"', open('uts/os/user/user.c').read())))


if sys.argv[1:] == ['--commands']:
    print('\n'.join(commands()))
    sys.exit(0)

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
