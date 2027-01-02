---
id: ADR-0080
title: kappara is under the MIT License
status: accepted
date: 2027-01-02
paths:
  - "LICENSE"
  - "NOTICE"
---

# ADR-0080: kappara is under the MIT License

## Context

- Until now the file `COPYRIGHT` said "All rights reserved".  One could read kappara, build it and try it out.  For
  everything else one had to ask.
- The owner, on 2 January 2027: "changed my mind in licnecing . make it MIT and update docs".

## Decision

1. **`LICENSE`, new:** the text of the MIT License, word for word, with the line of the copyright that `COPYRIGHT` had.
2. **`COPYRIGHT` goes.**  What is not a licence in it moves to **`NOTICE`**: the parts that others made, the names of others,
   and the warning that nothing important may depend on kappara.  One right stays too: a program that was written with the
   SDK belongs to its author, and may be given away without the text of kappara's licence.
3. **Two files, because of GitHub.**  Its page says "MIT" only when nothing else stands in `LICENSE`, and when no second file
   has a name such as `COPYRIGHT` (the rules of Licensee, the program that GitHub uses for it).
4. **What others made keeps its own licence:** the mathematics in `lib/libm`, and the language model.
5. **`README.md` is new.**  The owner, on the same day: "lets put emphasis in addition that i can talk to os that its
   pirpose eductinal", "also readme contans some outdates statmemts too much details", "its boring....".  It shows before
   it explains: first somebody asks the system, and it answers.  Then come five things to do with it, and three pictures of
   the app.  What a document in `docs/` says already is only a link.  The table of the source files is gone: it missed
   about 60 of them, and each file says in its first line what it is for.

## Files

| File | Change |
|---|---|
| `LICENSE`, `NOTICE` | new, in the place of `COPYRIGHT` |
| `Makefile` | both are in `/usr/src`, and the SDK gets `LICENSE` with the notices of `lib/libm` behind it |
| `README.md` | "License" in the place of "Copyright", and all that point 5 says |
| `docs/pictures/` | three pictures, which the app's own test took on GitHub's Mac |
| `docs/BUILDING.md`, `docs/DEVELOP.md`, `lib/libm/COPYRIGHT` | the new names |
| `docs/ADR.md`, this ADR and its link | |

## Tests

No new one.

1. `smoke-files` at GitHub: `/usr/src` has every file that this kernel was made from, so also these two.  8 seconds.
2. `smoke-sdk` at GitHub: the SDK is built, and a program with it.  12 seconds.
3. After the merge GitHub's page of the repository says "MIT License".

## Consequences

- Anyone may copy, change, publish and sell kappara, also as an app, and need not show what they changed.  The line of the
  copyright and the text of the licence have to stay with it.
- For what was published under it, that cannot be taken back.  A later version can have another licence.
- Older versions keep the text that lies in them.

## Alternatives

- **All rights reserved, as before.**  Nobody else could use kappara in work of their own.
- **GPL.**  Whoever gives away a changed kappara would have to show the source.  The owner chose MIT.

## When it was built

- It went in with version 2.1.68.  The README came after it, with the page of the release 2.1.
- **Test 1** passed: `/usr/src` has the 628 files that kappara was made from, and no others.
- **Test 2** passed.
