---
id: ADR-0014
title: A newer model answers in its own words, when kappara's texts hold the answer
status: accepted
date: 2026-12-26
paths:
  - "cmd/tellme.c"
  - "cmd/wording.h"
  - "cmd/rules.h"
  - "cmd/bigmodel.h"
  - "tools/convert-model.py"
  - "ios/emu/model.c"
  - "ios/app/ModelDownload.m"
---

# ADR-0014: A newer model answers in its own words, when kappara's texts hold the answer

## Context
<!-- tellme: history -->

The owner's words: the only answer one really sees is the content of a manual page, and it all seems
fixed.  That is measured: in 116 of 122 answers `tellme` shows the text of a page word for word.

It is so on purpose (ADR-0005, point 6).  The model, SmolLM2-1.7B, gets one text of at most 900
characters and may only say it again in other words.  Left more room, it makes things up.  Given all the texts
that `tellme` found for 14 questions, and asked to answer in its own words, it was right once and
wrote something false 9 times.

**Other models, same 14 questions** (right / partly / says that it does not know / false):

| Model | Right | Partly | Does not know | False |
|-------|-------|--------|---------------|-------|
| SmolLM2-1.7B, today's | 1 | 3 | 1 | 9 |
| SmolLM3 | 7 | 4 | 0 | 3 |
| Qwen3 | 6 | 5 | 1 | 2 |
| Granite 4 | 10 | 1 | 0 | 3 |
| Qwen3.5, 4 billion weights | 10 | 1 | 2 | 1 |
| MiniCPM5, 2 billion | 10 | 4 | 0 | 0 |
| Gemma 4 E2B | 9 | 3 | 2 | 0 |

MiniCPM5 writes far more than it was asked for.  Qwen3.5 is twice the size.

**Three kinds of Gemma 4, 50 other questions.**  Each got the texts that kappara's own search found
(`tellme -v`).  The answers were graded without knowing which model wrote which.

| Model | Right | Partly | Says it is not in the texts | No use | False |
|-------|-------|--------|-----------------------------|--------|-------|
| E2B, the small one, 4 bits | 27 | 9 | 1 | 6 | 7 |
| E4B, the big one, 4 bits | 26 | 13 | 5 | 2 | 4 |
| E2B, Google's own 4 bits | 24 | 13 | 2 | 2 | 9 |

The big one is not right more often.  It is more honest, three times as slow, and needs 2.5 to 2.8 GB of
memory.  The phone's own test (version 0.13) says: "there is room for a model of 1.5 GB".

**Where the false answers come from.**  In 14 of the 50 questions the texts did not hold the answer.
All 7 false answers of the small Gemma are among these 14.  In the other 36 it was right 27 times, partly
right 7 times, and of no use twice, both times because the test had not filled in live values, which kappara does.

Today's check of each sentence (`stays` in `cmd/wording.h`: a number or a name that is not in the text
ends the answer) stops 1 of the 7.  A false answer is made of the texts' own words.

Two things tell these 14 apart, each not well enough alone:

| The model writes an answer when… | Answers | Right | Partly | No use | False |
|----------------------------------|---------|-------|--------|--------|-------|
| always | 50 | 27 | 9 | 6 | 7 |
| it says first that the texts answer the question | 17 | 15 | 1 | 1 | 0 |
| kappara's search is sure of its text (closeness 0.63 or more) | 19 | 16 | 2 | 1 | 0 |
| one of the two | 26 | 22 | 3 | 1 | 0 |

In the first line one answer is missing: once the model said by itself that the texts do not hold the
answer.  With a limit between 0.55 and 0.70 the last line is 19 to 31 answers, 16 to 23 right, 0 or 1 false.
*The limit was chosen on these same 50 questions.  Other questions have to confirm it.*

**Speed and size.**  On the owner's phone today's model reads about 30 tokens a second and writes
about 26.  An answer from several texts reads about 650 tokens and writes about 50, so today's model
would need 22 seconds for the reading alone.

- Google measured Gemma 4 on an iPhone 17 Pro, with 4 CPU threads: E2B reads 532 tokens a second and
  writes 25; E4B 159 and 9.7.  The owner's phone is older, and kappara's code is not Google's.
- Measured on an Apple M1 at GitHub, 3 CPUs: with the weights in the order they are read, and one scale
  for each row, the same loop does 275 billion weights a second instead of 116, and 568 instead of 150
  when they are in the cache.  With one thread more than there are CPUs the whole model reads 42 tokens a
  second instead of 90.
- E2B has 35 layers.  Expected, not measured: reading needs only the first 15, which is a third of the
  weights that today's model takes per token.
- At 4 bits E2B has 1.5 GB that must be in memory, and a table of 1.6 GB of which only the rows for the
  tokens in use are read.  Together a download of 3.1 GB; today's is 0.9 GB.

## Decision

1. **Gemma 4 E2B, 4 bits per weight, becomes the model.**  It replaces SmolLM2: there is one model.
   Its licence is Apache 2.0.
2. **kappara stays the source of every fact.**  `tellme` finds the texts as today, fills in the live
   values, and names the pages under the answer.  The model never answers without texts.
   *Changed by ADR-0027: the model answers from what it learned when the search finds nothing
   near the question.*
3. **The model writes the answer itself**, in two to four sentences, from all the texts found: the part of
   the page around the best paragraph, the other close paragraphs, and two texts from the source.
   Today it gets one paragraph.
   *Changed by the owner on 2026-12-28: nothing says how long an answer shall be (ADR-0028,
   point 6).*
4. **Only when the texts hold the answer.**  That is when the search is sure of its text, or when the model,
   asked first, says that the texts answer the question.  Otherwise `tellme` shows the text it found,
   as today.  It never shows an answer that the model made up alone.
   *Changed by ADR-0027: the model answers every question, once, and is not asked first.*
5. **The check of each sentence stays**: a number, a name, an option or a quoted word that is in no text
   ends the answer.
   *Changed by ADR-0027: nothing is cut.  The check is a remark in `tellme -v`.*
6. **No answers, sentences or lists of questions in the code**, as today.
7. **The file has the weights in the order they are read**, with one scale for each row.  The model never
   runs on more threads than the machine has CPUs.
8. **In the iPhone app only.**  The app downloads the file in two parts, since GitHub takes 2 GB per
   file, and maps it.  The table stays on storage.  In UTM the model is part of the kernel file and has
   to be in memory whole, about 3.4 GB.  The most that machine was seen to get from iOS is 2816 MB, and
   UTM has warned about memory with less.  So the UTM bundle comes without a model.  QEMU on a PC has
   the memory, and the tests go on there.
9. **This replaces point 6 of ADR-0005, and the model in the UTM bundle of its point 4.**  The rest of
   ADR-0005 stays.

Done means, measured and written into `docs/BENCHMARK.md`:

- On 50 questions that were not used to set the limit: the model answers at least 20 itself and right,
  and at most 1 false.
- On the owner's phone it reads at least 150 tokens a second and writes at least 12, so that an answer
  takes about 10 seconds.  If the phone is slower than that, the decision goes back to the owner.
- The model computes the same numbers in QEMU, in the app's emulator and on a PC, as today.

*Measured when it was built (`docs/BENCHMARK.md`).  Of 50 questions the model answered 35 itself: 22
right, 10 partly right, 2 of no use and 1 false.  These 50 are the questions that the wording of the
prompt was tried on, so this is where `tellme` stands and not an exam on questions it has never seen.
The owner's iPhone reads about 280 tokens a second and writes 24, in version 0.15 of the app.  The numbers
are the same in QEMU, in the emulator and on a PC (`make smoke-big`).*

## Consequences
<!-- tellme: history -->

- About half of the questions get an answer in the model's own words, and the others look as today.
  Better pages move more questions to the first half: the last work on the pages raised the fully right
  answers from 24 to 40 of 100.
- A false answer stays possible: 0 or 1 of 50 in the measurement above.  The pages are named under
  it, so it can be checked.
- A download of 3.1 GB once, and that much storage on the phone.  1.5 GB of it is in memory while the
  model works; iOS can take these pages away and read them again, since they are a mapped file.
- The UTM bundle has no model: `tellme` shows the pages' texts there.
- `cmd/bigmodel.h` is written for the layers of SmolLM2.  Gemma has other ones: another way to split text
  into tokens, the table per layer, keys and values shared between layers.  This is the largest part of the
  work.  Each step is compared with the numbers of the original, as `make model-check` does today.
- Not in this decision: remembering the conversation, letting the model choose commands that kappara runs,
  and training on kappara's own texts.  Each is a later step with a decision of its own.

## Alternatives

- **The big Gemma, E4B.**  26 right instead of 27, 4 false instead of 7.  With the check of point 4 it
  answers 34 itself: 24 right and 2 false, where the small one has 22 and 0.  Three times as slow by
  Google's numbers, and too big for what the phone's test allows.
- **Today's model, allowed to write.**  1 right of 14, 9 false.
- **Always answer, without point 4.**  7 false answers in 50, each one in good English.
- **Only the model's own yes or no.**  No false answer, but it also says no to 19 of 36 questions that
  the texts do answer.
- **Ask a model on the network** (`tellme -c`).  The best answers.  kappara would then need a network, a
  key and somebody's service for its own help.  It can be added later as a switch and changes nothing here.
- **Train a model on kappara first.**  A later step.  It needs a place to compute, and a trained model
  still needs the texts for the values that change.
- **The phone's graphics chip.**  Google measures five times the reading speed.  The model would no
  longer be the same code in QEMU, in the emulator and on the phone.
