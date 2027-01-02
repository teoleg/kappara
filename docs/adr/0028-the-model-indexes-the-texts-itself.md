---
id: ADR-0028
title: "The model indexes kappara's texts, finds them by that index, and says whether they help"
status: accepted
date: 2026-12-28
paths:
  - "cmd/tellme.c"
  - "cmd/wording.h"
  - "cmd/rules.h"
  - "cmd/manual.h"
  - "tools/index-manual.c"
  - "ios/emu/model.c"
  - "include/kappara/io/model_req.h"
---

# ADR-0028: The model indexes kappara's texts, finds them by that index, and says whether they help

*Points 7 to 9, and the two points of "Done means" that count answers, were replaced on
2026-12-28 by [ADR-0029](0029-gemma-learns-kappara-from-its-documents-and-code.md): every
question goes to the model with the nearest pieces, and nothing chooses before the answer.*

## Context

The owner's words on 2026-12-27: "understading of question must be done by llm not tellme code!",
"indexing of kapara data must be included in a process of figuring answer", "every new word used
by user will break your logic", "we are missing something like rag", "now if i see any parcing of
text in any my code now u faild", "using c code parser very bad approach".

Between the question and the model stands code that decides what the model gets to read: the
search in `cmd/tellme.c`, with `cmd/look.h`, `cmd/meaning.h` and `tools/index-manual.c`.  It
repairs the typing from lists of words, compares the question with the paragraphs of 80 pages and
4451 passages of the documents and the source by a second, small model (MiniLM) and by the word
stems they share, and decides by limits of closeness which texts are near enough.  What version
0.19 showed on the owner's phone: `tellme is kappara has any test gear` gets a text about AWS and
the Raspberry Pi, and `tellme about youself` gets "I am not sure".

**The first text of this decision was refused by the owner.**  It gave the model a list with one
line for each page and let it name pages.  The owner: that is "not proper alternative" to an index
of the content, and it "will lead to wrong results".  Also from the owner: "do not inteiduce more
model unless gemma cant do the job!", and "we dont have and not planing to manitain db".

So the question of this decision: can Gemma, the one model, make an index of the content itself,
without a second model, without a database, and without code that reads words?

**A trial**, on a PC, outside the repository, with the model file of the phone.  The manual and
the documents were cut into pieces by length alone.  For each piece, and later for each question,
Gemma was asked for "the one most important word", and its answer was begun for it.  What is kept
is not a word that it writes.  It is the model's own table of how likely each of its 262,144
tokens is as the next one, of which the 128 best are kept with their scores.  A question that says
"schules" gets schedule, scheduler, scheduling; "how do i delete a folder" gets delete, folder,
remove, directory; "about youself" gets yourself, about, self, identity.  Two such lists are
close when they share tokens with high scores: a sum of products, no more.  The way is not new
here: it was published in 2024 as PromptReps (Zhuang, Ma, Koopman, Lin and Zuccon), for models
that were never trained to compare texts.

**Does it find the texts?**  Counted: is a page that holds the answer among the pieces nearest to
the question?  The 16 questions are the owner's own from the phone, as typed; the 50 are
`tools/tellme-questions.txt`.  Which pages hold an answer was judged by Claude, by page and not by
piece.

| What is compared, 6 nearest pieces                  | Owner's 16 | The 50 |
|------------------------------------------------------|------------|--------|
| Manual alone, 166 pieces: Gemma's likely words       | 15         | 48     |
| Manual and documents, 824 pieces: Gemma's words      | 15         | 46     |
| The same 824 pieces: MiniLM, the second model        | 12         | 45     |
| Manual alone: the state inside Gemma, as one vector  | 6 to 13    | -      |

- **Gemma does the job alone.**  It finds the pieces as well as the second model does, and
  better where the typing is poor.
- With 4 pieces in place of 6 it is 15 of 16 and 45 of 50; with 8, the same as with 6.
- Not found among the six: "dloating point", which the model reads as "loading", and four of the
  50, such as "how do i add a line to the end of a file".
- **What Gemma is told matters.**  Told only to help search "the manual of an operating system",
  it gave "kappara" as the word of every question that says kappara, and the two questions about
  test gear found the general pages.  Told once that every passage is about kappara, so that the
  name is never the word to search for, it puts the page `test` first for both.  That is a
  sentence for the model, not a rule in code.

**Six pieces for every question do harm where kappara's texts say nothing.**  Seven questions
about other things were answered from their six nearest pieces, with three wordings of the rules.
"why is the sky blue" was answered with how `tellme` works, by all three.  "what is the capital of
france" and "who wrote the first unix" got "the provided text does not specify", by all three.
Only "what is a mutex" and "how do i list files" were answered right each time.

**No limit of closeness tells these questions apart.**  The nearest piece of "what is a mutex" is
at 0.32 and that of "who wrote the first unix" at 0.35, where 1 is the same list.  The nearest
piece of "about youself" is at 0.14, and of "can it show pictures or only text?" at 0.23.

**The model tells them apart itself.**  It read the question with its six pieces, numbered, and
was asked for the numbers of the pieces that help, or 0.  72 questions: the 50, the owner's, and
the seven about other things.

| 72 questions                                                   | Names a piece | Says 0 |
|----------------------------------------------------------------|---------------|--------|
| 60 about kappara, a page with the answer among the six         | 57            | 3      |
| 5 about kappara, no such page among the six                    | 4             | 1      |
| 5 that kappara's texts say nothing about                       | 0             | 5      |
| 2 about computing that kappara's texts also answer             | 2             | 0      |

The three of the first line: "can a program block a signal for a while", "can it tell me what
time it is" and "can i make a second user acount".  The sixteenth question of the owner, "what is
a mutex", is one of the five of the third line: the page `locks` is among its six pieces, but
that page never says the word, and the model said 0 and explained it from what it learned.  The
two of the last line are "what is tcp slow start" and "how do i list files".

So the model chose as it should for 64 of the 72, for 3 it said that nothing helps although the
answer was there, and for 5 the search had not found the page.

**Answers**, of 22 of these questions, as this decision proposes: from the six pieces where the
model named one, and without pieces, by today's rules for that, where it said 0.  Read by Claude,
against the manual.

| 22 questions                 | Right | Partly right | Wrong or false |
|------------------------------|-------|--------------|----------------|
| 15 of the owner, on kappara  | 10    | 4            | 1              |
| 7 about other things         | 6     | 0            | 1              |

- Both questions about test gear name `test`; "about youself" answers as `tellme`; "what schules
  this os uses" tells of the 64 priorities.
- Wrong: "dloating point", answered with `dlopen`.  False: "who wrote the first unix", answered
  from what the model learned with "Linus Torvalds".
- Partly right: a file name with `_` where it has `-`; "do u support mknod" begins with "I do not
  directly support" and then tells rightly what `mknod` does; "how many drivers loaded" lists
  them and gives no number.
- Not measured: whether the answers are right more often than today's.  This trial shows where
  today's search fails on the owner's questions and this one does not.

**Time.**  On a PC with 4 CPUs a piece takes 0.9 to 1.8 seconds to index: the manual 2.5 minutes,
the documents about 16.  A question takes 0.3 seconds.  With six pieces the model reads about
1450 tokens, 1850 at most, of the 2048 that it has room for, and writes about 80.  The owner's
phone reads 280 tokens a second and writes 24: about 9 seconds for an answer, where today's takes
about 5.  That is reckoned, not measured on the phone.

Not tried: the source as pieces, which is about 5000 more, and more than these 72 questions.  The
way to weigh the scores and the words for the model were chosen on these same questions.

## Decision

1. **The model understands the question.**  `tellme` gives it the question as it was typed.  No
   code repairs the typing, compares words, sets a limit of closeness, sorts questions into
   kinds, or reads the words of an answer.
2. **kappara's texts are cut into pieces by length**: about 800 characters, cut at the end of a
   line, with two lines said again in the next piece.  Nothing reads what a line says.  First the
   manual (`man/*.txt`) and the documents (`README.md`, `docs/*.md`, `docs/adr/*.md`); then the
   source, the same way, with no program that reads C.
3. **Gemma makes the index.**  The model reads each piece once with the words below, and the 128
   most likely next tokens with their scores are the piece's entry in the index.  The words, in
   `cmd/rules.h`:

   > You help to search the manual of kappara, an operating system. Every passage of the manual
   > is about kappara, so the name kappara is never the word to search for.
   >
   > Passage: "..."  Use the one most important word to represent the passage in a search.
   > Write the word in lowercase.

   and the model's answer is begun with `The word is: "`.
4. **The index is one file, `kappara.index`, and it is not in the repository.**  It holds, for
   each piece, a checksum and the 128 tokens with their weights: about 1 KB a piece.
   - `make` packs `build/kappara.index` into the kernel file beside the manual, read only.
   - An entry belongs to the checksum of three things: the text of the piece, the model file,
     and the words of point 3.  A build takes over every entry that still fits.  The model reads
     only the pieces that are new or changed, when the model file is there.
   - GitHub keeps the file at the release `phone`, beside the model.  `make fetch-index` takes it
     from there, as `make fetch-model` takes the model.  GitHub's job that builds the kernel for
     the app adds the entries that are missing and puts the file back.
   - There is no database and nothing to maintain: the file can be made anew from the texts and
     the model at any time.
5. **A question goes the same way.**  `tellme` lets the model read the question with the same
   words ("Question" for "Passage") and takes the 128 tokens with their scores.
6. **The six nearest pieces are found by arithmetic alone**: for each piece the sum, over the
   tokens that it shares with the question, of the products of the weights.  A weight is a score
   less the 128th score of its list, and a piece's weights are divided by their length.  There is
   no limit that decides whether a piece is near enough: the six nearest are taken, always.
   *Changed by the owner on 2026-12-28, as point 16 asks: a weight is the root of that.  With the
   source in the index, a piece of code that had one word of the question pushed better pages out.
   A page with the answer was among the six for 62 of 67 questions before the source, for 48 with
   it, and for 56 with the root.  This counts pages that were found and says nothing about the
   answers.*

   *Changed by the owner on 2026-12-28, for version 0.26: the twelve nearest pieces in place of
   six, and room for 4096 tokens in place of 2048.  1024 of them stay free for the answer, so
   mostly ten pieces fit.  Nothing says any more how long an answer shall be.  "In two to four
   plain sentences" is gone, and so is a cut after 170 tokens that stood only in the code.  The
   owner, that day: "we never agreed on any such limits".  An answer takes longer for it than the
   10 seconds of "Done means": 20 to 30 on the phone, reckoned and not measured.*
7. **The model says which of the six help.**  It reads the six pieces, numbered and each with the
   name of its file, and the question, and then:

   > Write only the numbers of the excerpts that help to answer the question, or 0 if none of
   > them does.

   Of what the model writes there, `tellme` takes the tokens of the numbers 0 to 6 and nothing
   else.
8. **When it named a piece, the model answers from the six pieces.**  What it wrote for point 7
   is taken away again, and in its place stands:

   > Answer the question in two to four plain sentences, beginning with the answer itself. Use
   > the excerpts for everything about kappara, and copy commands, keys, file names and numbers
   > from them exactly. Use your own knowledge to explain general ideas of computing. Do not
   > mention the excerpts.

   The pieces and the question are not read a second time.  The answer is shown as the model
   writes it, the live values are filled in as today, and the files of the pieces that the model
   named are named under the answer.
9. **When it said 0, the model answers from what it learned**, without pieces, by today's rules
   for that (ADR-0027, point 3).  The grey line under the answer says so and names the file of
   the nearest piece, in case the model was wrong about the pieces.
10. **What was taught with `teach` is a piece too.**  The model indexes it when it is taught, and
    it is found and read like the others; the rules tell the model that a taught text is right
    where it differs from the manual.
11. **The model device gets one request more**: the 128 most likely tokens after a text, with
    their scores (`include/kappara/io/model_req.h`).  Today it tells only the best one.
12. **A wrong answer is repaired in the texts or in what the model is told**, for all questions
    at once (ADR-0027, point 6).  Never in code.
13. **The old search is taken out of kappara**: the repair of typing and its lists of words
    (`man/tech-words`, the list of English words), the comparison by MiniLM and by word stems
    (`cmd/meaning.h`, `models/minilm`, `tools/index-manual.c` as it is), the limits of closeness,
    the "? word" lines of pages, the search of `/proc` by words (`cmd/look.h`,
    `man/proc-words`), the program that cuts comments out of the source
    (`tools/collect-knowledge.py`), the check of each sentence, and what `tellme` did to a
    question before the search.  One model is left.
14. **Without a model `tellme` says so** and names `man`.  `man`, `status` and `teach` work as
    before.
15. **`tellme`'s files join the list of the commit gate** (ADR-0017): a commit that changes
    `cmd/tellme.c`, `cmd/wording.h`, `cmd/rules.h`, `cmd/manual.h` or the program that makes the
    index must name an accepted ADR.
16. **In two steps.**  First the manual and the documents, as measured above.  Then the source,
    after its own measurement: when the source's pieces push the right ones out, the decision
    goes back to the owner.
17. This replaces points 2, 3, 7 and 9 of ADR-0027, the last sentence of its point 1, the second
    sentence of its point 4, the list in its point 8, and what is left of the search of ADR-0014,
    point 2.  The rest of ADR-0027 stays: one answer for every question, nothing cut, the places
    named.  `/proc/tellme` and the dashboard count questions, answers with kappara's texts,
    answers from what the model learned, and questions without a model.

Done means, measured with the repository's build and written into `docs/BENCHMARK.md`:

- For the owner's 16 questions and the 50, a page that holds the answer is among the six pieces
  for at least 14 and 43.
- Of the 60 questions about kappara with such a page among the six, the model names a piece for
  at least 55.  Of the 5 that kappara's texts say nothing about, it says 0 for at least 4.
- The owner asks on the phone, in the owner's own words, and judges the answers.
- On the owner's phone an answer takes about 10 seconds at most.
- `cmd/look.h`, `cmd/meaning.h`, `man/tech-words`, `man/proc-words`, `models/minilm` and
  `tools/collect-knowledge.py` are gone, and `cmd/tellme.c` has no list of words, no word stems
  and no limit of closeness.
- The index is the same file from a PC and from GitHub, and `make test` passes.

*Step 1, the manual and the documents, was built on 2026-12-28.  Step 2, the source, was built
the same day, as part of [ADR-0029](0029-gemma-learns-kappara-from-its-documents-and-code.md).
Measured with the build of that day (`docs/BENCHMARK.md`): a page with the answer is among the six
for 15 of the owner's 16 and 45 of the 50, and of 61 questions with such a page the model named a
piece for 59.  **Not met:** of the 5 questions that kappara's texts say nothing about, the model
said 0 for 2, where at least 4 were wanted.  Four of the five answers are right all the same.
**Not met either:** the index from GitHub's ARM server and the one from a PC have the same 1119
entries, and 20 of them differ (`docs/BENCHMARK.md`, "The same numbers on every machine").
`make test` passes.  Not yet judged: the phone.*

*Found when it was built:*

- *Point 11: the device tells one of the 128 tokens with each request, in the answer of 16 bytes
  that it has.  A list is 128 small requests.*
- *The trial had no ADR texts.  The build has them, as point 2 says: 1121 pieces where the trial
  had 824.  A decision that is not built yet, the alternatives of each, and what a document
  marks as history are pieces like the others.  So the model can read of what kappara does not
  do.*
- *A piece is cut by length from the top of its file.  A line added near the top moves every cut
  after it, and the model reads the rest of that file again.*
- *The checks in `tools/check-pages.py` that served the old search are gone with it.*
- *`docs/TELLME.md` lost its table of how well the old search worked.  `docs/BENCHMARK.md` keeps
  the old measurements in short.*

## Consequences

- A word that no list has is read like any other: the model reads it.  "gear", "tools" and
  "youself" need no rule.
- **Point 7 is the one place where code acts on what the model wrote.**  It takes numbers of
  pieces, as tokens, and no words: it fetches the texts that the model named.  Whether to answer
  with the pieces or without them is the model's choice, not a limit in the code.
- **The model can be wrong about the pieces.**  For 3 of 60 questions in the trial it said that
  none helps although a page with the answer was among them.  Such a question is answered from
  what the model learned, which knows nothing of kappara; the grey line names the nearest file.
- **What the model learned can be false**, as today: "Linus Torvalds" wrote the first Unix.  The
  grey line says where the answer comes from.
- **A typing mistake in the first letter can still lead to the wrong pieces** ("dloating"), and
  then to a wrong answer in good English.  The files are named under it.
- **An answer takes about 9 seconds on the phone, 4 more than today**: six pieces are more to
  read than today's texts, and that reading is 5 of the 9 seconds.
- **Building kappara with new or changed texts needs Gemma's file, 3.1 GB, and time**: about 20
  minutes for the manual and the documents the first time, on a PC with 4 CPUs, and seconds after
  that.  The source will need about two hours the first time.  A build without the model still
  builds; a piece that has no entry yet is not found until a build with the model has made it.
- **GitHub's first run after this is built makes the whole index**, and so does the first run
  after a new model or new words for it.  How long its ARM server needs is not measured.  The
  test in the simulated iPhone waits for the kernel of that run (`.github/workflows/iphone.yml`),
  10 minutes today, and must wait longer for such a run.  *Since ADR-0064 the workflow "Kernel" makes the
  index, and everything else waits for its kernel, up to three hours.*
- **Without a model there is no answer and no search any more**: in the UTM bundle, and in QEMU
  after a plain `make`.  `tellme` says so.
- The six pieces and the question fill most of the model's room, 2048 tokens.  A piece is cut to
  its length by code, and the farthest piece is left out when they do not fit.  *Since version
  0.26: point 6.*
- The model sees only the first token of the word it would write.  A long name counts by its
  beginning.
- The kernel file loses MiniLM, 22 of its 33 MB, and gains the index: about 1 MB for the manual
  and the documents, about 5 MB more with the source.
- A taught answer is no longer shown word for word.  The model reads it and answers in its own
  words.
- `tellme -v` shows the pieces that were found, what the model said of them, and how long each
  step took.
- `smoke-tellme` tested the answers of the old search and is written anew.
  `docs/BENCHMARK.md` keeps the old measurements as history.
- `man/tellme.txt`, `docs/TELLME.md`, `docs/ARCHITECTURE.md`, `docs/PROCFS.md`, `docs/APP.md`,
  `docs/BUILDING.md` and `README.md` say how it works now.
- Not in this decision: training the model on kappara's texts, remembering the conversation, a
  bigger model.

## Alternatives

- **A list with one line for each page, from which the model names pages** (the first text of
  this decision).  Refused by the owner: it is no index of the content.
- **MiniLM as the model that compares** (the usual RAG, with a model made for it).  Measured
  above: not better than Gemma itself, and it is a second model.
- **The state inside Gemma as one vector for each piece** (what a model made for comparing
  gives).  Measured: 6 to 13 of 16.  Gemma was not trained for it.
- **Answer from the six pieces always, without point 7.**  One step less, and the 3 of 60 keep
  their pieces.  But a question that kappara's texts say nothing about is answered from texts
  about something else, as measured above: the sky with how `tellme` works.
- **A limit of closeness in place of point 7.**  Measured above: no limit tells the questions
  apart.  It is also what the owner ruled out.
- **Four pieces in place of six.**  About 1.5 seconds less on the phone.  One question of 66
  less finds its page.
- **Newer forms of RAG.**  A vector for every token of a piece: the index grows a hundredfold.
  The model first writes a guess of the answer, and the guess is searched for: about 3 seconds
  more.  A graph of names that the model draws from the texts: hours of the model's time at each
  build, and code that reads what it wrote.  The model searches again and again until it is
  content: each round is 5 seconds on the phone.  Each can be added later; none changes the file.
  Two of the newer forms are in this decision: the model that answers makes the index itself, and
  the model judges what was found.
- **Give the model all texts with every question.**  The manual and the documents are about
  160,000 tokens: ten minutes to read on the phone, and the model has room for 2048.
- **Train the model on kappara's texts.**  It would know kappara without reading.  It needs a
  machine to train on for every version of kappara, and a model of this size still gets commands
  and numbers wrong, so it would still read the pieces.  A later step with a decision of its own.
- **The index in the repository.**  Every build has it without a download, and `git` shows when
  it changed.  It is a file of 1 to 6 MB that is not text and changes with every change of a
  page; the repository grows by that much each time.
- **Keep the old search for a kappara without a model.**  The owner refused it: no such code in
  the repository.
