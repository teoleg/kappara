---
id: ADR-0027
title: "The model answers every question, from kappara's texts and from what it learned"
status: accepted
date: 2026-12-27
paths:
  - "cmd/tellme.c"
  - "cmd/wording.h"
  - "cmd/rules.h"
---

# ADR-0027: The model answers every question, from kappara's texts and from what it learned

## Context

The owner's words on 2026-12-27: "i expect intelegent reponse good model should be able to use
trained data to repond intelegentky".  Earlier: "i really hoped to get real AI experiance but all
semms so fixed", and "this design will fail more then u think it is too ridgit for human
imagination".

Three things that version 0.18 showed on the owner's phone that day:

- `tellme all about yourself`: "I am not sure. Is it on one of these pages? man tellme ...".
- `tellme if kappara kernel supports dloating point operations`: a paragraph of
  `docs/DEVELOP.md` about `--fp`, which does not answer the question.
- The dashboard after them: answered by the model 0%, straight from the manual 100%.

It is so by ADR-0014, points 2, 4 and 5.  The model may answer only when kappara's texts hold the
answer.  Unless the search is sure of its text, the model is asked first whether they do, and after
a "no" `tellme` shows the text it found, or "I am not sure".  A sentence with a name or a number
that is in no text ends the answer.  The model never answers from what it was trained on, so "what
is a mutex" gets a page of kappara, or nothing.

That was decided on a measurement of its time: allowed to answer always, the model wrote 7 false
answers to 50 questions.  The manual has grown since: made to answer also where it had said no, the
model wrote 3 false of 50 (`docs/BENCHMARK.md`).

**A trial**, on a copy of the tree outside the repository.  The model is asked once for every
question, with what the search found, and all that it writes is shown.  105 questions went through
the app's emulator on a PC, once with today's way and once with the trial's: the 50 of
`tools/tellme-questions.txt`, 11 that the owner asked on the phone, 16 about computing in general,
5 about what kappara lacks or about other things, 20 fresh ones that were written after the wording
was chosen, and 3 more about `tellme` and floating point.  One reader graded them, Claude, each
answer against the manual.  What the person gets:

| 105 questions | Right | Partly right | No use | No answer | False |
|---------------|-------|--------------|--------|-----------|-------|
| Today         | 63    | 20           | 12     | 9         | 1     |
| Trial         | 81    | 20           | 1      | 0         | 3     |

| Kind of question                         | Way   | Right | Partly | No use, no answer | False |
|------------------------------------------|-------|-------|--------|-------------------|-------|
| About kappara, 74                        | today | 55    | 15     | 3                 | 1     |
|                                          | trial | 55    | 16     | 0                 | 3     |
| Computing in general, 23                 | today | 7     | 4      | 12                | 0     |
|                                          | trial | 20    | 3      | 0                 | 0     |
| What kappara lacks, and other things, 8  | today | 1     | 1      | 6                 | 0     |
|                                          | trial | 6     | 1      | 1                 | 0     |

The 20 fresh questions alone: today 10 right, 3 partly, 7 of no use or without an answer; trial 16
right, 3 partly, 1 false.

What the trial showed:

- **About kappara the trial is not right more often: 55 and 55.**  Today the model said 40 times of
  105 that its notes lack the answer.  Then the page's own text is shown, and for questions about
  kappara that text was mostly right.  Worded by the model, 7 answers got better and 8 got worse.
- **The three false answers**: "use mv" to copy a file under another name, "a program cannot block
  a signal", and `dd` to delete a line in `ked` (today's way says that too).  Each time the manual
  did not have the fact, or not in the words of the question.  With one sentence added to each of
  the three pages, tried on the copy, all three answers were right: `cp`, `sigprocmask`, `d`.
- **The check of each sentence** would have stopped a sentence in 7 of the 105 answers: 6 that are
  true, and 1 of the 3 false ones.
- **Asking the model first what kind of question it is does not work**: it called 22 of the 50
  questions about kappara general.
- **Longer rules made the answers worse.**  Five wordings and two ways to lay the texts out were
  tried on a PC, which computes the same numbers as the emulator.  With "say so when the manual
  does not have it", the model said that of things the manual has, and of general questions.  The
  shortest wording was the best; it is in the Decision.
- **Time**, in the emulator on a PC: 5.8 seconds for an answer on average, 5.0 today; the longest
  8.7, today 11.0, for a question where the model was called twice.  An answer reads about 650
  tokens and writes 65.  The owner's phone reads about 280 tokens a second and writes 24, so
  about 5 seconds there.
- A second run gave the same answers word for word.  Nothing in it is random.
- The floating point question, spelled right, is answered right in both ways: "The kappara kernel
  itself calculates only with whole numbers. User programs can use floating point ...".  With
  "dloating" the search misses the page `vectors`: a typing mistake is repaired only when the first
  letter is right (`meant` in `cmd/tellme.c`).

## Decision

1. **The model answers every question**, once, in its own words.  `tellme` no longer asks it first
   whether the texts hold the answer, and no longer shows the text of a page in place of an answer.
   An answer that was taught with `teach` is shown as it was taught, as today.
2. **It gets what the search found, as today**: the best page, the other close paragraphs, two
   texts of the source, with the live values filled in.  They stand under the line "Excerpts from
   kappara's manual and source:".  Its rules are these, in `cmd/rules.h`:

   > You are tellme, the built-in help of kappara, a small Unix-like operating system; you are a
   > language model running inside it. Answer the question in two to four plain sentences,
   > beginning with the answer itself. Use the excerpts from kappara's manual and source for
   > everything about kappara, and copy commands, keys, file names and numbers from them exactly.
   > Use your own knowledge to explain general ideas of computing. Do not mention the excerpts.

3. **When the search finds nothing near the question**, the model answers from what it learned,
   and a grey line under the answer says so: "(from what the model learned: kappara's texts have
   nothing near this)".
4. **Nothing is cut from an answer.**  The check of each sentence stays in `tellme -v` only, as a
   remark.
5. **The places are named under the answer, as today**, so that it can be checked: `man cp`.
6. **A wrong answer about kappara is repaired in the manual, not in the code.**  The page gets the
   sentence that was missing, and `teach` still works on the spot.  The first three: `man cp`
   (a copy "under another name"), `man signals` (`sigprocmask`), `man ked` (its commands).  No
   answers, sentences or lists of questions in the code, as before.
7. **A typing mistake in the first letter of a word is repaired too**: "dloating".  It is done when
   the word is in neither list of words, no word with the same first letter is near it, and exactly
   one word of the manual differs from it in that letter alone.
8. **`/proc/tellme` and the dashboard count what there is now**: questions, answered by the model
   with kappara's texts, answered from what the model learned, taught, from `/proc`, and without a
   model.  Hit and miss go away, since the model always answers.
9. **Without a model** (UTM, or QEMU after a plain `make`) nothing changes: the text is shown.
10. This replaces the last sentence of point 2 of ADR-0014, and its points 4 and 5.  The rest of
    ADR-0014 stays.

Done means, measured and written into `docs/BENCHMARK.md`:

- The same 105 questions, with the repository's build: at least 80 right, at most 2 false.
- 20 further questions that were never asked before: at most 2 false.
- The owner's three questions of 2026-12-27 get an answer of the model.
- On the owner's phone an answer takes about 10 seconds at most.

*Built on 2026-12-27, except point 7.  Not measured: the run of the questions through the
repository's build was stopped on the owner's word, so `docs/BENCHMARK.md` has no numbers for it and
the trial's numbers above stand as what is known.  The owner's three questions get an answer of the
model in the build.*

*Found when it was built:*

- *Point 7 was written and taken out again.  It is a rule of spelling in code, which the owner
  ruled out on that day (`CLAUDE.md`, "No code that works out what a person means").*
- *The search still chooses the texts, and it chooses wrong for some questions: "is kappara has
  any test gear" gets the pages `plans`, `kappara` and `compare`, because the word "kappara" pulls
  the general pages; without that word the page `test` is found.  The model then answers from the
  wrong texts.  ADR-0028 proposes to let the model choose.*
- *A misspelled word that a page, a document or a comment quotes becomes a word that the repair
  knows.*

## Consequences

- Every question gets an answer in the model's words while there is a model.  "I am not sure" and a
  page shown as it stands are gone.  Questions about computing in general are answered: 20 of 23
  right in the trial, 7 today.
- **About kappara the answers are not right more often, and a false one is a little more likely**:
  3 of 74 in the trial, 1 today, before the three sentences in the manual.  A false answer reads as
  well as a right one.  The page is named under it.
- The page's own words are seen only with `man`.
- One call of the model for each question, where today some need two.  On average an answer takes
  a little longer, because every answer is written now.
- `cmd/rules.h` loses the question with yes or no.  `cmd/wording.h` loses the cut.
- The dashboard's rows "hit" and "miss" go, in a later version of the app; `ios/app/status.c`,
  `tools/test-status.c`, `docs/PROCFS.md` and `docs/APP.md` follow `/proc/tellme`.
- `man/tellme.txt`, `docs/TELLME.md`, `docs/BENCHMARK.md`, `README.md` and the part about the model
  in `docs/ARCHITECTURE.md` say how it answers now.
- `tellme -m`, the model alone, stays as it is.
- Not in this decision: remembering the conversation, training the model on kappara's texts, and a
  bigger model.

## Alternatives

- **Stay with ADR-0014.**  1 false answer in 105.  21 questions without a useful answer, among them
  most of those about computing, and the owner's "all about yourself".
- **Keep the first question, and let the model answer freely only after its "no".**  Two calls of
  the model for an answer that is the same, since after a "no" it gets the same texts.
- **Ask the model first what kind of question it is**, and give it kappara's texts only for
  kappara.  Tried: 22 of 50 wrong.
- **Show the closest paragraph of the manual under every answer.**  The person could compare.  It
  is twice as much to read on a phone, and for a general question the paragraph is about something
  else.
- **Mark what the check of each sentence doubts.**  It marked 6 true answers and missed 2 of the 3
  false ones.
- **More rules for the model.**  Tried, four wordings, each worse than the short one.
- **A bigger model.**  Three times as slow, and too big for what the phone's memory test allows
  (ADR-0014).
