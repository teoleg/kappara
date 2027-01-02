---
id: ADR-0079
title: Claude works only after `go`, and only so many steps
status: proposed
date: 2027-01-02
paths:
  - ".claude/settings.json"
  - "tools/adr-gate.py"
---

# ADR-0079: Claude works only after `go`, and only so many steps

**This is a proposal.  Nothing of it is built.**

## Context

- The rules for Claude are words in `CLAUDE.md`.  Claude broke them although they were there.  On 2 January 2027 the owner
  asked for the text of ADR-0078.  Claude also watched GitHub's tests and offered a push.
- `tools/adr-gate.py` checks only `git commit` and `git push` (ADR-0017).  Nothing checks what Claude reads, builds, tests or
  starts before that.
- Claude writes `Owner-said: "…"` into a commit itself, and the script believes it.
- With each step, or each group of steps that run at once, the whole conversation is read again.  On that day it was about
  200,000 tokens.  So steps cost money.

A step is one command, or one file that Claude reads or changes.  Counted in this conversation since 8 July 2026:

| What | How many |
|---|---|
| messages of the owner | 388 |
| steps of Claude | 18,874 |
| half of the messages took | 6 steps or fewer |
| messages with more than 20 steps | 117, with 93 in 100 of all steps |
| most steps after one message | 1,823 |

## Decision

**1. The key is the word `go` at the start of a message that the owner types.**  `go`, `Go on` and `go 79` open the lock.
Every other message closes it, so the last message decides.  It is a key, not code that guesses what the owner means.

**2. Without `go`, Claude can only read and answer.**  What is not in this list is refused:

| What | Allowed |
|---|---|
| files | read and search |
| shell | `cat`, `grep`, `sed -n`, `head`, `tail`, `wc`, `ls`, `diff`, `git log`, `git show`, `git diff`, `git status`, and `gh api` that only asks |
| web | search, and read a page |
| its own | task list, a question to the owner |

So without `go` there is no change of a file, no script, build, test, watcher, agent, commit or push.  That also holds for a
copy outside the repository.

**3. The steps are counted: 20 without `go`, 50 with it.**  Then everything is refused, and Claude has to say what is done and
what is left.  Each message of the owner starts again at 0.  The steps of agents count too.

| Limit | Reached after (middle value) | Stops in the owner's last 100 messages |
|---|---|---|
| 20 | 7 minutes | 169 |
| 30 | 10 minutes | 103 |
| 50 | 17 minutes | 55 |

Version 2.0.67 took 93 steps.  With 50 that is two `go`.

**4. `Owner-said` is compared with what the owner really typed.**  The script keeps each typed message in `.git/`, which is
never pushed.  A quote that stands in none of them is refused.  It knows only the messages since the lock exists.

**5. Always:**

- Stopping something that runs is allowed.
- A message that Claude sends to itself for later is refused, because it could open the lock.
- A commit that changes the lock or its numbers needs the owner's words.
- If the script itself breaks, everything is refused except its repair.

**The code:**

```diff
 .claude/settings.json
+  "UserPromptSubmit":  tools/adr-gate.py --said         at each message
   "PreToolUse":
-    "matcher": "Bash"  tools/adr-gate.py --hook
+    "matcher": "*"     tools/adr-gate.py --hook 20 50   before each step
```

```python
def said(text):                         # a message came
    if text.startswith('<') and not text.startswith('<pasted_content'):
        return                          # a watcher or an agent reports
    save(open=bool(re.match(r'\s*go\b', text, re.I)), steps=0, said=text)

def lock(tool, call, closed, opened):   # before each step
    if tool == 'TaskStop':
        return None                     # stopping is always allowed
    state = count_one_step()
    if state.steps > (opened if state.open else closed):
        return 'All steps are used.  Say what is done and what is left.'
    if tool in LATER:
        return 'A message to itself is not allowed.'
    if not state.open and not only_reads(tool, call):
        return 'The lock is closed.  It opens with "go".'
```

## How it looks

| The owner writes | Claude |
|---|---|
| "why is poll red?" | reads and answers |
| "fix it" | "The lock is closed.  If I may change `cmd/test.c`, write `go`." |
| "go" | does it |
| nothing, and 50 steps are used | "50 steps used.  Done: …  Left: …  With `go` I go on." |

## What it cannot do

- It does not know whether Claude does what was meant after `go`.  It only ends it after 50 steps.
- It does not end a long thought between two steps.  A lower thinking level helps there (`/effort`).
- One step can take long, for example a test.
- An answer on a question card does not open it, only a typed message does.
- It runs on the same computer as Claude.  It stops forgetting, not bad intent, as in ADR-0017.
- If the script cannot start at all, nothing is refused.
- Claude did not find in the manual whether the script also sees a message that the owner sends while Claude is working.  That
  is tried when it is built, and the answer is written here.  If it does not, such a message does not close the lock, and the
  app's Stop button is the way.

## Files

| File | What changes |
|---|---|
| `.claude/settings.json` | runs the script at each message and each step; the two numbers |
| `tools/adr-gate.py` | the lock and the comparison of `Owner-said`, about 125 lines (estimated) |
| `CLAUDE.md` | three lines: the lock, and that each question for a yes ends with what to type |
| `docs/adr/0079-work-begins-only-after-go.md`, `docs/ADR.md`, the link in `.claude/rules/` | this text |
| `docs/adr/0017-every-commit-names-the-owners-yes.md` | one line: changed by ADR-0079 |
| `Makefile`, `tools/test-files.py`, `docs/BUILDING.md` | one entry each: this ADR stays out of kappara's `/usr/src`, like ADR-0001 and ADR-0017, because it is about Claude |

## Tests

**One test, once, on Claude's computer, 1 second.**  It sends made-up messages and steps to the script, in the form in which
Claude Code sends them:

| Message | Step | Has to be |
|---|---|---|
| `what is poll?` | read a file | allowed |
| the same | change a file | refused |
| the same | `make test` | refused |
| the same | `grep a b > c` | refused |
| the same | step 21 | refused |
| `Go 79` | change a file | allowed |
| the same | step 51 | refused |
| the same | a message to itself for later | refused |
| the same | stop a watcher after step 51 | allowed |
| `going home` | change a file | refused |
| a watcher reports | change a file | as before the report |
| `go push it` | commit with `Owner-said: "yes"` | refused |

**The owner's own look:** write a wish without `go`.  Claude has to say that the lock is closed.  Then write `go`.

**At GitHub:** one push.  The `Makefile` changes by one entry, so Linux, Mac and ARM run their tests from the list of ADR-0075,
up to 20 minutes.  The app is not built, and nothing goes to the phone.  The finished fix of `poll` (ADR-0077) goes along, so
that these tests run once for both.

## Consequences

- The owner has to write `go` for every piece of work.  That includes "tell me when it is in TestFlight", because a watcher
  has to run, and counting with a script.
- A question in the middle of the work closes the lock.  After the answer it needs `go` again.
- If the lock closes in the middle, changed files stay as they are.  Claude Code's own check then asks for a commit and a
  push.  Claude does not do it, and says so.

## Alternatives

- **Only words in `CLAUDE.md`.**  They were there.
- **The app's Plan mode.**  Claude reads and proposes, but shell commands can still run, and nothing counts the steps.
- **The app asks before each command.**  In this conversation that would have been 16,381 questions.
- **`yes` and `ok` as keys too.**  The owner often writes them as an answer, so the lock would open by mistake.
- **A limit in minutes.**  A build at GitHub would use them up while Claude does nothing.

## When it was built

It is not built.
