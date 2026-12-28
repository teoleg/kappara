---
id: ADR-0029
title: "Gemma learns kappara from its documents and its code"
status: accepted
date: 2026-12-28
built: no
paths:
  - "cmd/tellme.c"
  - "cmd/wording.h"
  - "cmd/rules.h"
  - "cmd/manual.h"
  - "tools/index-manual.c"
---

# ADR-0029: Gemma learns kappara from its documents and its code

## Why

The owner asked for a RAG system with Gemma that knows kappara from its documents and its code.
ADR-0028 did this only for the documents, and added a step before the answer that nobody asked
for.

## Decision

1. **What it learns from:** all documents and all source code: kernel, libraries, commands,
   headers and the iPhone app.  They are cut into pieces by length.  Nobody writes questions or
   answers for it.
2. **How it learns:** when kappara is built, Gemma reads every piece once, and the result goes
   into the index.  When a document or the code changes, the next build reads what changed.
3. **How it answers:** the pieces nearest to the question are put in front of it, and Gemma
   answers.  Every question goes this one way.
4. The step where Gemma first picks texts is switched off.  No code and no file is deleted.
5. The owner judges the answers, on the phone.  No test by Claude decides whether an answer is
   good.
6. `CLAUDE.md` gets this as a rule in the owner's words.

This replaces points 7 to 9 of ADR-0028 and the two points of its "Done means" that count
answers.

## What it costs

- The code makes about 3,000 pieces.  The first reading takes about an hour on GitHub, so the
  first version with it reaches the phone that much later.  After that only changes are read.
- kappara grows by about 5 MB.

## Known problems

- On a copy, with texts always in front of the question, "what is a hash table" got a bad
  answer.  This is repaired in what Gemma is told, for all questions at once, before it goes to
  the phone.  If that is not enough, Claude says so and adds no second way.
- A piece of code can take the place of a better manual page.  How often is not known yet.

## Not chosen

Training that changes Gemma itself.  It needs a rented computer and a new 3 GB file on the phone
for every version of kappara, and for facts it usually does worse than RAG.

*Accepted by the owner on 2026-12-28.*
