#!/usr/bin/env python3
"""check-border.py -- nothing crosses the border between kappara and the iPhone app (ADR-0042)

kappara is the same on every machine, and the iPhone is one of them.  The two meet only at the devices.
Every build runs this.  It ends the build and names the file when

  - a file of kappara takes something from ios/,
  - the app takes a file of kappara that is not in the list in docs/APP.md, "The border", or no longer
    takes one that is,
  - a device has only one half,
  - a change of a file in the list would not start the app's test at GitHub (tools/ci-changed.sh).
"""
import os, re, subprocess, sys

os.chdir(os.path.dirname(os.path.abspath(__file__)) + "/..")
KAPPARA = ("uts", "include", "lib", "cmd", "user")
wrong = []

def files(*tops):
    for top in tops:
        for at, dirs, names in os.walk(top):
            dirs[:] = [d for d in dirs if d[0] != "."]
            yield from (f"{at}/{n}" for n in names if n.endswith((".c", ".h", ".m", ".S")))

def takes(name):
    """The files that this one includes.  A system header is not here, so it does not count."""
    text = open(name, encoding="utf-8", errors="replace").read()
    for what in re.findall(r'^\s*(?:#\s*(?:include|import)|\.incbin)\s*["<]([^">]+)[">]', text, re.M):
        for place in (os.path.dirname(name), "include", "."):
            f = os.path.normpath(f"{place}/{what}")
            if os.path.isfile(f):
                yield f
                break

for f in files(*KAPPARA):
    wrong += [f"{f} takes {g}: kappara takes nothing from ios/" for g in takes(f) if g.startswith("ios/")]

# What the app is compiled with from outside, also when one of those files takes another.
taken, todo = {}, [(f, g) for f in files("ios") for g in takes(f)]
while todo:
    f, g = todo.pop()
    if not g.startswith("ios/") and g not in taken:
        taken[g] = f
        todo += [(g, h) for h in takes(g)]

border = open("docs/APP.md", encoding="utf-8").read().split("\n## The border\n")[1].split("\n## ")[0]
devices, listed = border.split("\n### What the app takes from kappara\n")
listed = re.findall(r"^\| `([^`]+)` \|", listed, re.M)
wrong += [f"{taken[g]} takes {g}, which is not in the list in docs/APP.md" for g in sorted(set(taken) - set(listed))]
wrong += [f"docs/APP.md lists {g}, and nothing in ios/ takes it" for g in sorted(set(listed) - set(taken))]

halves = re.findall(r"^\|[^|]+\| `(uts/[^`]+)` \| `(ios/emu/dev/[^`]+)`", devices, re.M)
for pair in halves:
    wrong += [f"the device of {pair[0]} and {pair[1]}: there is no {f}" for f in pair if not os.path.isfile(f)]
    if len({os.path.splitext(os.path.basename(f))[0] for f in pair}) > 1:
        wrong.append(f"{pair[0]} and {pair[1]}: the two halves of a device have the same name")
for f in files("ios/emu/dev"):
    if f.endswith(".c") and f not in [p[1] for p in halves]:
        wrong.append(f"{f}: a device without kappara's half, or not in the table in docs/APP.md")

starts = subprocess.run(["sh", "-c", 'eval "$(grep "^APP=" tools/ci-changed.sh)"; printf %s "$APP"'],
                        capture_output=True, text=True, check=True).stdout
wrong += [f"{g}: tools/ci-changed.sh does not start the app's test for it" for g in listed if not re.search(starts, g)]

if not (halves and listed and starts):
    wrong.append("the tables in docs/APP.md or the pattern in tools/ci-changed.sh were not found")
for w in wrong:
    print("check-border:", w, file=sys.stderr)
sys.exit(bool(wrong))
