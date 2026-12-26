#!/usr/bin/env python3
"""Collect what the documents and the comments in the source explain.

  collect-knowledge.py > build/knowledge.txt

tools/index-manual.c works out the meaning of each passage, and tellme finds
the one that fits a question.  Nobody has to list anything: whatever a comment
or a document says, tellme can find after the next build.

Output, one per line:  !COMMAND            a command that exists
                       PLACE <tab> SUBJECT <tab> PASSAGE
"""
import glob, os, re, sys

LONGEST = 420           # characters in a passage: what fits a phone's screen,
                        # and the 128 tokens that the model reads
SIGNS = {'—': '--', '–': '-', '→': '->', '←': '<-', '↔': '<->', '×': 'x', '≥': '>=',
         '≤': '<=', '≠': '!=', '…': '...', '’': "'", '‘': "'", '“': '"', '”': '"',
         '§': 'section ', '≈': '~', 'µ': 'u'}
# Pages of documents with example questions would answer those and nothing else.
NOT_DOCS = ('docs/TELLME.md',)
# In a document after a heading: what follows, up to the next heading of the same
# rank, was a plan or is history.  tellme must not tell it as the state of things.
HISTORY = '<!-- tellme: history -->'


def clean(s):
    s = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', s)
    s = ''.join(SIGNS.get(c, c) for c in s.replace('`', '').replace('**', ''))
    return re.sub(r'\s+', ' ', s.encode('ascii', 'ignore').decode()).strip()


def is_prose(p):
    """English, not a drawing, a table or a list of names?"""
    letters = sum(c.isalpha() or c == ' ' for c in p)
    return (len(p) >= 50 and letters > .78 * len(p)
            and len(re.findall(r'\b[a-z]{2,}\b', p)) >= 8)


def passages(text):
    """Cut a long paragraph between sentences."""
    part = ''
    for s in re.split(r'(?<=[.!?;]) +', text):
        if part and len(part) + len(s) > LONGEST:
            yield part
            part = ''
        part = (part + ' ' + s).strip()
    if part:
        yield part


def item(line):
    return re.match(r'\s*([-*]|\d+[.)]) ', line)


def document(path):
    heads, buf, code = [], [], False

    def flush():
        text = clean(' '.join(buf))
        buf.clear()
        if is_prose(text):
            for p in passages(text):
                if heads and heads[-1] == 'Alternatives':
                    p = 'Decided against: ' + p
                yield f'{path}, {heads[-1] if heads else ""}', ' - '.join(heads[-2:]), p

    lines = open(path, encoding='utf-8').read().split('\n')
    if lines[0] == '---':       # an ADR starts with data for programs: id, paths
        end = lines.index('---', 1)
        if 'status: accepted' not in lines[:end] or 'built: no' in lines[:end]:
            return              # a proposal, or replaced by another one
        del lines[:end + 1]
    past = 0                    # the rank of the heading that HISTORY is under
    for line in lines:
        head = not code and re.match(r'(#+) (.*)', line)
        if head and past and len(head[1]) <= past:
            past = 0
        if line.strip() == HISTORY:
            past = max(len(heads), 1)
            continue
        if past:
            if line.lstrip().startswith('```'):
                code = not code
            elif head:
                heads = heads[:len(head[1]) - 1] + [clean(head[2])]
            continue
        if line.lstrip().startswith('```'):
            code = not code
            yield from flush()
        elif code:
            continue
        elif head:
            yield from flush()
            heads = heads[:len(head[1]) - 1] + [clean(head[2])]
        elif not line.strip() or line.startswith('|'):
            yield from flush()
        else:
            if item(line):
                yield from flush()
                line = line[item(line).end():]
            buf.append(line.strip().lstrip('> '))
    yield from flush()


KINDS = r'(?:static\s+|extern\s+|inline\s+|const\s+|unsigned\s+|volatile\s+)*'
DEFINED = re.compile(r'\s*(?:#define\s+(\w+)|' + KINDS +
                     r'(?:struct\s+(\w+)\s*\{|[\w\s\*]*?\b(\w+)\s*[\(\[=;]))')
STARTS = re.compile(r'^[a-z][\w\s\*]*?\b(\w+)\s*(?:\([^;]*?$|\{|\[[^;]*$)', re.M)


def about(text, start, end):
    """The function or variable that a comment is in front of, or inside."""
    if start == 0 or text[start - 1] == '\n':
        m = DEFINED.match(text[end:end + 400])
        return m and (m[1] or m[2] or m[3]) or ''
    name = ''
    for m in STARTS.finditer(text[max(0, start - 9000):start]):
        name = m[1]
    return name


def source(path):
    text = open(path, encoding='utf-8', errors='replace').read()
    title = None
    for c in re.finditer(r'/\*(.*?)\*/', text, re.S):
        lines = [re.sub(r'^\s*\*? ?', '', x) for x in c[1].split('\n')]
        first = text.count('\n', 0, c.start()) + 1
        name = about(text, c.start(), c.end())
        if title is None:       # "uts/os/core/pmm.c -- physical page allocator"
            top = lines[0] or (lines[1] if len(lines) > 1 else '')
            title = clean(re.sub(r'^\S+\.[chS]\s*(--|-|:)?\s*', '', top))
            title = title or os.path.splitext(os.path.basename(path))[0]
            name = ''
            lines[0 if lines[0] else 1 if len(lines) > 1 else 0] = ''
        found, buf, head = [], [], ''       # [line, heading, text]
        for n, line in enumerate(lines + ['']):
            if re.match(r'^[-=]{3,}\s*$', line):    # underlined: a heading
                head = buf.pop() if buf else head
                continue
            if (not line.strip() or item(line)) and buf:
                found.append([at, head, clean(' '.join(buf))])
                buf = []
            if line.strip():
                if not buf:
                    at = first + n
                buf.append(line.strip())
        # A sentence goes on after a drawing or a formula: put it together.
        for i in range(len(found) - 1, 0, -1):
            before, p = found[i - 1][2], found[i][2]
            if before and (p[:1].islower() and before[-1] not in '.!?'
                           or before[-1] == ':' and not is_prose(p)):
                found[i - 1][2] += ' ' + found.pop(i)[2]
        for at, head, p in found:
            if is_prose(p):
                subject = ' - '.join(x for x in (
                    title, head, name.replace('_', ' ').strip()) if x)
                for part in passages(p):
                    yield f'{path}, line {at}', clean(subject), part


def commands():
    """Everything one can type: the shell's own commands and the programs."""
    shell = open('user/init.c').read()
    found = set(re.findall(r'!ustrcmp\(argv\[0\], "(\w+)"\)', shell))
    found |= {os.path.basename(f)[:-2] for f in glob.glob('cmd/*.c')}
    return sorted(found | set(re.findall(r'\(bin, "(\w+)"', open('uts/os/user/user.c').read())))


for name in commands():
    print('!' + name)
files = [f for top in ('uts', 'include', 'user', 'cmd', 'lib')
         for f in glob.glob(top + '/**/*.[chS]', recursive=True)]
for f in sorted(glob.glob('docs/**/*.md', recursive=True)) + ['README.md']:
    if f not in NOT_DOCS:
        for passage in document(f):
            print('\t'.join(passage))
for f in sorted(files):
    for passage in source(f):
        print('\t'.join(passage))
