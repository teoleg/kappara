#!/usr/bin/env python3
"""Refuse a commit or a push that does not name the owner's yes (ADR-0017), or that changes what is
tested without it (ADR-0075).

  adr-gate.py --hook           Claude Code runs it so before each shell command
  adr-gate.py REV...           check commits by hand:  adr-gate.py origin/main..HEAD
  adr-gate.py --staged FILE    check what is staged, with the message in FILE

Four things are checked for each commit:

  1. The last line of its message names the yes that it rests on:
         ADR: 0016
         Owner-said: "streams yes"
  2. A commit that changes the ABI or how tellme answers, the paths in ABI below, needs
     the first form, and the ADR that it names is accepted.
  3. A commit that accepts an ADR (its status becomes accepted, or a link is new in
     .claude/rules/) needs the second form: the owner's words.
  4. The tests are those of the list in ADR-0075, none more and none less, and a commit that
     changes that list needs the second form too.

As a hook the script gets the shell command as text, before the command runs.  A push
is checked on the commits themselves: all that it would send and no remote has yet.
A commit does not exist yet, so its message and what is staged are read instead.  That
works only when both are final before the command runs.  So a commit has to be made in
a call of its own, and the push in another; any other shape is refused with the reason.

What is not seen: a commit or push that a script makes, or one inside $( ), eval or
"bash -c".  A commit that git makes itself (merge, cherry-pick, revert) is checked at
the push.  Of a test only its name is seen, not that it does more than before.  The
script stops forgetting.  It cannot stop somebody who wants to pass it.
"""
import json, os, re, subprocess, sys

ABI = ('include/kappara/abi/',              # system call numbers
       'lib/libc/include/',                 # what a program can call
       'include/kappara/io/cdevsw.h',       # device numbers
       'include/kappara/fs/bdevsw.h',
       'include/kappara/fs/kfs.h',          # the format on disk
       'include/kappara/io/model_req.h',    # the kernel and the app's model device
       'uts/aarch64/switch.S',              # which registers are saved
       'uts/aarch64/vectors.S',
       # How tellme answers (ADR-0028, point 15): the model understands the question, and
       # no code does.
       'cmd/tellme.c', 'cmd/wording.h', 'cmd/rules.h', 'cmd/manual.h',
       'tools/index-manual.c')
BY_ADR = re.compile(r'ADR: (\d{4})')
BY_WORDS = re.compile(r'Owner-said: ".*\S.*"')
FORMS = '`ADR: NNNN` or `Owner-said: "the owner\'s words"`'
HERE = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))

HOW = '''A commit is made in a call of its own (only `cd` before it), from what is staged:
    git commit -F FILE
    git commit -m 'Subject' -m 'Why.' -m 'Owner-said: "the words"'
    git commit -F - <<'EOF'   or   git commit -m "$(cat <<'EOF' ... EOF)"
A push is made in another call:
    git push -u origin BRANCH'''


class Unreadable(Exception):
    """The command is one whose commit or push the check cannot read."""


# ---- git --------------------------------------------------------------------------

def run(where, *args):
    return subprocess.run(('git', '-C', where) + args, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, encoding='utf-8', errors='replace')


def out(where, *args):
    r = run(where, *args)
    if r.returncode:
        raise Unreadable('git %s: %s' % (' '.join(args), r.stderr.strip()))
    return r.stdout


def repository(where):
    """The .git folder that a folder belongs to: the same for all its work trees."""
    r = run(where, 'rev-parse', '--git-common-dir')
    return os.path.realpath(os.path.join(where, r.stdout.strip())) if not r.returncode else None


def status(text):
    """The status in the first lines of an ADR."""
    head = re.match(r'---\n(.*?)\n---', text or '', re.S)
    found = head and re.search(r'^status:\s*(\w+)', head[1], re.M)
    return found[1] if found else None


class Tree:
    """The files of a commit, of the index (rev '') or of nothing (rev None)."""

    def __init__(self, where, rev):
        self.where, self.rev = where, rev

    def read(self, path):
        if self.rev is None:
            return None
        r = run(self.where, 'show', self.rev + ':' + path)
        return None if r.returncode else r.stdout

    def names(self, folder):
        if self.rev is None:
            return []
        return (out(self.where, 'ls-files', '--', folder) if self.rev == '' else
                out(self.where, 'ls-tree', '-r', '--name-only', self.rev, '--', folder)).splitlines()

    def adr(self, number):
        """The status of the ADR with this number; None when there is none."""
        for name in self.names('docs/adr'):
            if re.fullmatch(r'docs/adr/%s-[^/]*\.md' % number, name):
                return status(self.read(name)) or 'without a status'
        return None


def changes(where, new, parents):
    """What a commit changes: the paths that differ from each of its parents.

    So a merge changes only what it does itself, not what it brings together.
    """
    found = None
    for parent in parents or [out(where, 'hash-object', '-t', 'tree', os.devnull).strip()]:
        fields = out(where, 'diff', '--name-status', '--no-renames', '-z',
                     *(['--cached', parent] if new == '' else [parent, new])).split('\0')
        here = dict(zip(fields[1::2], fields[0::2]))
        found = here if found is None else {p: how for p, how in found.items() if p in here}
    return found


# ---- the list of tests (ADR-0075) -------------------------------------------------

LIST = 'docs/adr/0075-the-tests-are-one-list.md'
TEST = r'(?:smoke|check|test|phonetest)[\w-]*|emu-speed|model-check'      # a target in the Makefile
FLOWS = '.github/workflows/'
TESTED_BY = re.compile(r'Makefile|cmd/test\.c|tools/(?:test|check)-[^/]*|%s.*|%s' % (re.escape(FLOWS), re.escape(LIST)))


def the_list(text):
    """That part of the ADR, as it stands there."""
    part = re.search(r'^## The list\n(.*?)(?=^## |\Z)', text or '', re.S | re.M)
    return part[1] if part else ''


def listed(text):
    """What is on the list: file -> names.  A heading names the file, `linux.yml` or `cmd/test.c`.  Below it the
    names are the first cells of a table that begin with one, or all that the text has."""
    places = {}
    for head, body in re.findall(r'^### ([^\n]*)\n(.*?)(?=^### |\Z)', the_list(text), re.S | re.M):
        cells = re.findall(r'^\| (`.*?) \|', body, re.M) or ([] if '|---' in body else [body])
        names = {n for cell in cells for n in re.findall('`([^`]+)`', cell)}
        places.setdefault(re.findall('`([^`]+)`', head)[-1], set()).update(names)
    return places


def runs(tree):
    """The tests that the files have: file -> names."""
    make, needs, places = tree.read('Makefile') or '', {}, {}
    for targets, behind in re.findall(r'^([^\s#:=.][^:=\n]*):(?!=)([^\n]*)', make, re.M):
        for t in targets.split():
            needs.setdefault(t, set()).update(w for w in behind.split() if re.fullmatch(TEST, w))
    tests = {t for t in needs if re.fullmatch(TEST, t)}

    def with_needs(names, without):
        found, todo = set(), set(names)
        while todo:
            t = todo.pop()
            if t not in found and t not in without:
                found.add(t)
                todo |= needs.get(t, set())
        return found

    by_hand = set(tests)
    for name in tree.names(FLOWS):
        text = re.sub(r'(?m)(^|\s)#.*$', '', tree.read(name) or '')
        found = set(re.findall(r'^  ([\w-]+):\s*$', text.partition('\njobs:\n')[2], re.M))         # its jobs
        for line in re.findall(r'\bg?make\b([^\n;&|]*)', text):
            words = line.split()
            without = {b for a, b in zip(words, words[1:]) if a == '-o'}
            found |= with_needs([w for w in words if re.fullmatch(TEST, w)], without)
        found |= set(re.findall(r'tools/((?:test|check)-[\w.-]+)', text))
        found |= set(re.findall(r'(qemu-system-\w+)\s+-M', text))                           # a start of its own
        by_hand -= found
        places[name[len(FLOWS):]] = found
    places['Makefile'] = by_hand
    places['tools/test-app.sh'] = set(re.findall(r'^\s*(?:start|tour) ([\w-]+) ', tree.read('tools/test-app.sh') or '', re.M))
    places['cmd/test.c'] = set(re.findall(r'^\t\{ "(\w+)", *test_\w+ \},', tree.read('cmd/test.c') or '', re.M))
    places['tools/'] = {n[6:] for n in tree.names('tools') if re.match(r'tools/(?:test|check)-', n)}
    return places


def wrong_tests(changed, old, new, words):
    """What is wrong with the tests that a commit has, as sentences."""
    before, now, said = old.read(LIST), new.read(LIST), []
    if now is None or not any(TESTED_BY.fullmatch(p) for p in changed):
        return ['the list of tests is gone (ADR-0075)'] if before and not now else []
    if the_list(before) != the_list(now) and not words:
        said.append('it changes the list of tests in ADR-0075: the last line must carry the owner\'s words, '
                    '`Owner-said: "..."`')
    have, are = listed(now), runs(new)
    for place in sorted(have.keys() | are.keys()):
        more = sorted(are.get(place, set()) - have.get(place, set()))
        less = sorted(have.get(place, set()) - are.get(place, set()))
        if more:
            said.append('a test that is not on the list in ADR-0075: %s in %s' % (some(more), place))
        if less:
            said.append('on the list in ADR-0075 and not in %s any more: %s' % (place, some(less)))
    return said


# ---- the checks -------------------------------------------------------------------

def some(paths):
    return ', '.join(paths[:3]) + (' and %d more' % (len(paths) - 3) if len(paths) > 3 else '')


def wrong(message, changed, old, new):
    """What is wrong with one commit, as sentences; none when it is right.

    changed: path -> A, M, D or T.  old, new: the trees before and after the commit.
    """
    lines = message.strip().splitlines()
    last = lines[-1].strip() if lines else ''
    adr, words = BY_ADR.fullmatch(last), BY_WORDS.fullmatch(last)
    said = []
    if not adr and not words:
        said.append('the last line of the message must name the yes that the commit rests '
                    'on, %s; it is `%s`' % (FORMS, last))
    abi = sorted(p for p in changed
                 if any(p == a or a.endswith('/') and p.startswith(a) for a in ABI))
    accepts = sorted(p for p, how in changed.items()
                     if p.startswith('.claude/rules/') and how == 'A'
                     or re.fullmatch(r'docs/adr/[^/]+\.md', p)
                     and status(new.read(p)) == 'accepted' != status(old.read(p)))
    if abi and accepts:
        said.append('it accepts an ADR (%s) and changes the ABI or how tellme answers (%s): '
                    'accept in one commit, build in the next' % (some(accepts), some(abi)))
    elif abi and not adr:
        said.append('it changes the ABI or how tellme answers (%s): the last line must name '
                    'the accepted ADR for it, `ADR: NNNN`' % some(abi))
    elif accepts and not words:
        said.append('it accepts an ADR (%s): the last line must carry the owner\'s words, '
                    '`Owner-said: "..."`' % some(accepts))
    if adr:
        state = new.adr(adr[1])
        if state is None:
            said.append('there is no ADR %s in docs/adr' % adr[1])
        elif state != 'accepted':
            said.append('ADR %s is %s, not accepted' % (adr[1], state))
    return said + wrong_tests(changed, old, new, words)


def wrong_commit(where, rev):
    parents = out(where, 'rev-list', '--parents', '-n', '1', rev).split()[1:]
    return wrong(out(where, 'log', '-1', '--format=%B', rev), changes(where, rev, parents),
                 Tree(where, parents[0] if parents else None), Tree(where, rev))


def wrong_commits(where, revs):
    """The lines to say about these commits; none when all are right."""
    lines = []
    for rev in revs:
        said = wrong_commit(where, rev)
        if said:
            lines.append(out(where, 'log', '-1', '--format=%h %s', rev).strip())
            lines += ['    ' + s for s in said]
    return lines


def wrong_staged(where, message, amend=False):
    """The same for the commit that `git commit` would make now from the index."""
    head = run(where, 'rev-parse', '--verify', '--quiet', 'HEAD^{commit}').stdout.strip()
    if amend:
        if not head:
            raise Unreadable('there is no commit to amend')
        parents = out(where, 'rev-list', '--parents', '-n', '1', 'HEAD').split()[1:]
    else:
        parents = [head] if head else []
        merge = os.path.join(where, out(where, 'rev-parse', '--git-path', 'MERGE_HEAD').strip())
        if os.path.exists(merge):
            parents += open(merge).read().split()
    return wrong(message, changes(where, '', parents),
                 Tree(where, parents[0] if parents else None), Tree(where, ''))


# ---- reading a shell command ------------------------------------------------------

class Word:
    mark = False                    # True for the ( or ) around commands of a subshell

    def __init__(self, text=''):
        self.text, self.fixed, self.quoted = text, True, False  # fixed: no $ or ` in it


HEREDOC = re.compile(r'''(?<!<)<<(-?)[ \t]*(?:'(\w+)'|"(\w+)"|(\\?)(\w+))''')
PLACE = re.compile(r'@@H(\d+)@@')


def heredocs(command):
    """Take the here-documents out: the command with @@Hn@@ in their place, and the texts.

    Each text comes with a True when the shell leaves it as it is written.
    """
    lines, kept, texts, i = command.split('\n'), [], [], 0
    while i < len(lines):
        line = lines[i]
        i += 1
        pieces, at = [], 0
        for m in HEREDOC.finditer(line):
            name = m[2] or m[3] or m[5]

            def body(l):
                return l.lstrip('\t') if m[1] else l
            end = next((j for j in range(i, len(lines)) if body(lines[j]) == name), None)
            if end is None:                 # no end: not a here-document
                continue
            text = '\n'.join(body(l) for l in lines[i:end])
            pieces += [line[at:m.start()], ' @@H%d@@ ' % len(texts)]
            texts.append((text, bool(m[2] or m[3] or m[4]) or not re.search(r'[$`\\]', text)))
            at, i = m.end(), end + 1
        kept.append(''.join(pieces) + line[at:])
    return '\n'.join(kept), texts


def closing(text, i):
    """Where the ( at i is closed: the place after its )."""
    depth = 0
    while i < len(text):
        c = text[i]
        if c == '\\':
            i += 1
        elif c == "'":
            i = text.find("'", i + 1)
            if i < 0:
                break
        elif c == '"':
            i += 1
            while i < len(text) and text[i] != '"':
                i = i + 2 if text[i] == '\\' else closing(text, i + 1) if text[i:i + 2] == '$(' else i + 1
        elif c == '(':
            depth += 1
        elif c == ')':
            depth -= 1
            if not depth:
                return i + 1
        i += 1
    raise Unreadable('a ( is not closed')


def commands(text):
    """The simple commands of a shell command, each a list of Word.

    What is redirected, and to where, is left out.  A $( ) stays inside its word.
    """
    found, now, word, drop, i, n = [], [], None, False, 0, len(text)

    def end_word():
        nonlocal word, drop
        if word is not None and not drop:
            now.append(word)
        if word is not None:
            drop = False
        word = None

    def end_command():
        nonlocal now, drop
        end_word()
        drop = False
        if now:
            found.append(now)
        now = []

    while i < n:
        c = text[i]
        if word is None and c == '#':                       # a comment
            while i < n and text[i] != '\n':
                i += 1
        elif c in ' \t\r':
            end_word()
            i += 1
        elif c in '<>' or c == '&' and text[i + 1:i + 2] == '>':
            if word is not None and word.text.isdigit() and not word.quoted:
                word = None                                 # 2> : the number of a file
            end_word()
            while i < n and text[i] in '<>&|':
                i += 1
            drop = True                                     # the next word is the target
        elif c in '\n;|&()':
            end_command()
            if c in '()':
                found.append([Word(c)])
                found[-1][0].mark = True
            i += 1
        else:
            if word is None:
                word = Word()
            if c == "'":
                j = text.find("'", i + 1)
                if j < 0:
                    raise Unreadable("a ' is not closed")
                word.text, word.quoted, i = word.text + text[i + 1:j], True, j + 1
            elif c == '"':
                word.quoted, i = True, i + 1
                while True:
                    if i >= n:
                        raise Unreadable('a " is not closed')
                    d = text[i]
                    if d == '"':
                        i += 1
                        break
                    if d == '\\' and text[i + 1:i + 2] in ('$', '`', '"', '\\', '\n'):
                        word.text, i = word.text + text[i + 1].strip('\n'), i + 2
                    elif d == '$' and text[i + 1:i + 2] == '(':
                        j = closing(text, i + 1)
                        word.text, word.fixed, i = word.text + text[i:j], False, j
                    elif d == '`':
                        j = text.find('`', i + 1)
                        if j < 0:
                            raise Unreadable('a ` is not closed')
                        word.text, word.fixed, i = word.text + text[i:j + 1], False, j + 1
                    else:
                        word.fixed = word.fixed and d != '$'
                        word.text, i = word.text + d, i + 1
            elif c == '$' and text[i + 1:i + 2] == "'":         # $'...': \n is a new line
                word.quoted, i = True, i + 2
                while True:
                    if i >= n:
                        raise Unreadable("a $' is not closed")
                    d = text[i]
                    if d == "'":
                        i += 1
                        break
                    if d == '\\' and i + 1 < n:
                        d = {'n': '\n', 't': '\t', '\\': '\\', "'": "'", '"': '"'}.get(text[i + 1])
                        word.fixed = word.fixed and d is not None
                        d, i = d or text[i:i + 2], i + 1
                    word.text, i = word.text + d, i + 1
            elif c == '\\':
                word.text, i = word.text + text[i + 1:i + 2], i + 2
            elif c == '$' and text[i + 1:i + 2] == '(':
                j = closing(text, i + 1)
                word.text, word.fixed, i = word.text + text[i:j], False, j
            elif c == '`':
                j = text.find('`', i + 1)
                if j < 0:
                    raise Unreadable('a ` is not closed')
                word.text, word.fixed, i = word.text + text[i:j + 1], False, j + 1
            else:
                word.fixed = word.fixed and c != '$'
                word.text, i = word.text + c, i + 1
    end_command()
    return found


QUIET = {'cd', 'set', 'export', 'true', ':'}                # may stand before a commit
READS = {'status', 'log', 'show', 'diff', 'rev-parse', 'rev-list', 'describe', 'fetch',
         'remote', 'ls-remote', 'push'}                     # may stand beside a push


def git_call(words):
    """(the folder of -C, the subcommand, its arguments) when the words run git.

    git may stand behind other words, as in `timeout 60 git push`.
    """
    i = next((i for i, w in enumerate(words) if os.path.basename(w.text) == 'git'), None)
    if i is None or words[0].text in ('echo', 'printf'):
        return None
    i, where = i + 1, None
    while i < len(words) and words[i].text.startswith('-'):
        if words[i].text == '-C' and i + 1 < len(words):
            where = (False if where is False or not words[i + 1].fixed else
                     os.path.join(where or '', words[i + 1].text))
        i += 2 if words[i].text in ('-C', '-c', '--git-dir', '--work-tree', '--namespace') else 1
    return where, words[i].text if i < len(words) else '', words[i + 1:]


def commit_message(where, args, texts):
    """The message that `git commit args` gives the commit, and whether it amends one."""
    files, messages, reuse, flags, rest = [], [], [], set(), []
    plain = [w for w in args if not PLACE.fullmatch(w.text)]
    here = [texts[int(PLACE.fullmatch(w.text)[1])] for w in args if PLACE.fullmatch(w.text)]
    i = 0

    def value(given=None):
        nonlocal i
        if given is not None:
            w = Word()
            w.text, w.fixed = given, plain[i].fixed
            return w
        i += 1
        if i >= len(plain):
            raise Unreadable('an option of the commit has no value')
        return plain[i]

    while i < len(plain):
        t = plain[i].text
        if t == '--':
            rest += plain[i + 1:]
            break
        if t.startswith('--'):
            name, eq, given = t.partition('=')
            into = {'--message': messages, '--file': files, '--reuse-message': reuse,
                    '--reedit-message': reuse}.get(name)
            if into is not None:
                into.append(value(given if eq else None))
            elif name in ('--author', '--date', '--template', '--trailer', '--cleanup',
                          '--pathspec-from-file', '--fixup', '--squash') and not eq:
                value()
            flags.add(name)
        elif t.startswith('-') and len(t) > 1:
            for j in range(1, len(t)):
                into = {'m': messages, 'F': files, 'C': reuse, 'c': reuse}.get(t[j])
                if into is not None:
                    into.append(value(t[j + 1:] or None))
                    break
                if t[j] == 't':
                    value(t[j + 1:] or None)
                    break
                flags.add('-' + t[j])
                if t[j] in 'Su':                            # the rest is their own value
                    break
        else:
            rest.append(plain[i])
        i += 1

    if rest or flags & {'-a', '--all', '-i', '--include', '-o', '--only', '-p', '--patch',
                        '--interactive', '--pathspec-from-file'}:
        raise Unreadable('it commits more than what is staged (-a, or files by name); '
                         'stage with `git add` in a call before it')
    if flags & {'--fixup', '--squash'}:
        raise Unreadable('git writes the message of a --fixup or --squash itself')

    def literal(text, fixed):
        if not fixed:
            raise Unreadable("the shell changes a $, ` or \\ in the message; put the message "
                             "in a file, or quote the end mark: <<'EOF'")
        return text

    amend = '--amend' in flags
    if files:
        f = files[-1]
        if f.text == '-':
            if not here:
                raise Unreadable('the message comes from the input of the command')
            return literal(*here[-1]), amend
        path = os.path.join(where, os.path.expanduser(literal(f.text, f.fixed)))
        try:
            return open(path, encoding='utf-8', errors='replace').read(), amend
        except OSError:
            raise Unreadable('there is no %s yet; write it in a call before the commit' % f.text)
    if messages:
        parts = []
        for w in messages:
            m = re.fullmatch(r'\$\(\s*cat\s+@@H(\d+)@@\s*\)', w.text)
            parts.append(literal(*texts[int(m[1])]) if m else literal(w.text, w.fixed))
        return '\n\n'.join(parts), amend
    if reuse:
        return out(where, 'log', '-1', '--format=%B', literal(reuse[-1].text, reuse[-1].fixed)), amend
    if amend:
        return out(where, 'log', '-1', '--format=%B', 'HEAD'), amend
    raise Unreadable('the commit has no message; give it with -F FILE')


def pushed(where, args):
    """The commits that `git push args` would send and that no remote has yet."""
    names, revs, everything, delete, i = [], [], False, False, 0
    while i < len(args):
        t = args[i].text
        if t == '--':
            names += args[i + 1:]
            break
        if t in ('--all', '--branches', '--mirror'):
            revs.append('--branches')
        if t in ('--tags', '--mirror'):
            revs.append('--tags')
        everything = everything or t in ('--all', '--branches', '--mirror', '--tags')
        delete = delete or t in ('-d', '--delete')
        if t in ('-o', '--push-option', '--repo', '--receive-pack', '--exec'):
            i += 1
        elif not t.startswith('-'):
            names.append(args[i])
        i += 1
    if delete:
        return []
    specs = [w for w in names[1:]]
    if not specs and not everything:
        revs.append('HEAD')
    i = 0
    while i < len(specs):
        if not specs[i].fixed:
            raise Unreadable('what it pushes is not written out')
        source = specs[i].text.lstrip('+')
        if source == 'tag' and i + 1 < len(specs):
            i += 1
            source = 'refs/tags/' + specs[i].text
        elif ':' in source:
            source = source.partition(':')[0]
        i += 1
        if '*' in source:
            revs.append('--branches')
        elif source:                                        # an empty source removes a ref
            r = run(where, 'rev-parse', '--verify', '--quiet', source + '^{commit}')
            if r.returncode:
                raise Unreadable('there is no %s here' % source)
            revs.append(r.stdout.strip())
    return out(where, 'rev-list', '--reverse', *revs, '--not', '--remotes').split() if revs else []


def hook(call):
    """What to say to refuse the shell command of this call; None lets it run."""
    if not isinstance(call, dict) or call.get('tool_name', 'Bash') != 'Bash':
        return None
    command = (call.get('tool_input') or {}).get('command')
    if not isinstance(command, str) or not re.search(r'\bgit\b', command) \
            or not re.search(r'\b(commit|push)\b', command):
        return None
    try:
        text, texts = heredocs(command.replace('\\\n', ''))
        found = commands(text)
    except Unreadable as e:
        return ['The check cannot read this command: %s.' % e, HOW]

    ours = repository(HERE)
    where = call.get('cwd') or os.getcwd()
    gits, others, outside = [], [], []      # gits: (place in found, folder, subcommand, arguments)
    for at, words in enumerate(found):
        if words[0].mark:                                   # a cd inside ( ) ends with it
            if words[0].text == '(':
                outside.append(where)
            elif outside:
                where = outside.pop()
            continue
        if words[0].text == 'popd':
            where = None
            continue
        if words[0].text in ('cd', 'pushd'):
            to = [w for w in words[1:] if not w.text.startswith('-') or w.text == '-']
            if not to:
                where = os.path.expanduser('~')
            elif not to[0].fixed or to[0].text == '-' or not where and not os.path.isabs(to[0].text):
                where = None                                # we do not know where it goes
            else:
                where = os.path.normpath(os.path.join(where or '', os.path.expanduser(to[0].text)))
            continue
        call_ = git_call(words)
        if call_ is None:
            if words[0].text not in QUIET and not re.match(r'[A-Za-z_]\w*=', words[0].text):
                others.append(at)
            continue
        folder = HERE if where is None or call_[0] is False else os.path.join(where, call_[0] or '')
        if repository(folder) == ours:
            gits.append((at, folder, call_[1], call_[2]))

    commits = [g for g in gits if g[2] == 'commit']
    pushes = [g for g in gits if g[2] == 'push']
    try:
        if pushes:
            beside = sorted({g[2] for g in gits if g[2] not in READS})
            if beside:
                return ['A push runs in a call of its own, so that the check sees the commits '
                        'that it sends.  Run `git %s` first, then the push.' % beside[0]]
            revs = []
            for _, folder, _, args in pushes:
                revs += [r for r in pushed(folder, args) if r not in revs]
            said = wrong_commits(pushes[0][1], revs)
            return said and (['This push is refused (ADR-0017).  It would send:'] + said +
                             ['Give each the right last line (the last commit: '
                              '`git commit --amend -F FILE`), then push again.'])
        if commits:
            at, folder, _, args = commits[0]
            if len(commits) > 1 or any(g[0] < at for g in gits) or any(o < at for o in others):
                raise Unreadable('other commands stand before the commit, or it makes two')
            message, amend = commit_message(folder, args, texts)
            said = wrong_staged(folder, message, amend)
            return said and ['This commit is refused (ADR-0017):'] + ['    ' + s for s in said]
    except Unreadable as e:
        return ['The check cannot read this command: %s.' % e, HOW]
    return None


def main(argv):
    if argv == ['--hook']:
        try:
            call = json.load(sys.stdin)
        except ValueError:
            return 0
        try:
            said = hook(call)
        except Exception as e:      # a fault here must not let a commit through unseen
            said = ['The check itself failed (%s: %s).  Look at tools/adr-gate.py.'
                    % (type(e).__name__, e)]
        if said:
            print('adr-gate: ' + '\n'.join(said), file=sys.stderr)
            return 2                # Claude Code refuses the command and shows the lines
        return 0
    where = os.getcwd()
    try:
        if len(argv) == 2 and argv[0] == '--staged':
            said = wrong_staged(where, open(argv[1]).read())
        elif argv and not argv[0].startswith('--'):
            said = wrong_commits(where, out(where, 'rev-list', '--reverse', *argv).split())
        else:
            print(__doc__.strip(), file=sys.stderr)
            return 64
    except (Unreadable, OSError) as e:
        said = [str(e)]
    for line in said:
        print(line, file=sys.stderr)
    return 1 if said else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
