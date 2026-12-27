---
id: ADR-0028
title: "The model reads the question and looks things up itself"
status: proposed
date: 2026-12-27
paths:
  - "cmd/tellme.c"
  - "cmd/wording.h"
  - "cmd/rules.h"
  - "cmd/manual.h"
  - "tools/index-manual.c"
  - "ios/emu/model.c"
---

# ADR-0028: The model reads the question and looks things up itself

## Context

The owner's words on 2026-12-27: "understading of question must be done by llm not tellme code!",
"indexing of kapara data must be included in a process of figuring answer", "every new word used
by user will break your logic", "if i talk directly to gemma it work but tellme thing is what
breaks everything", "use same mechanism as u or gemma", "now if i see any parcing of text in any
my code now u faild".  And more than once before that day: no hardcoded logic.

What version 0.19 showed on the owner's phone:

- `tellme is kappara has any test gear`: a text of `man plans` about AWS and the Raspberry Pi.
- `tellme is kappara has any test tools`: the phone test in `tools/phonetest`.  Neither answer
  names the command `test`.

Between the question and the model stands code that decides what the model gets to read: the
search in `cmd/tellme.c`, with `cmd/look.h`, `cmd/meaning.h` and `tools/index-manual.c`.  It
repairs the typing from lists of words, compares the question with 4827 passages by a second,
small model (MiniLM) and by the word stems they share, and decides by limits of closeness which
texts are near enough.  The model has no say in it.  It sees only what this code chose.

Measured on 2026-12-27: the word "kappara" in a question pulls the general pages `kappara`,
`compare`, `plans` and `develop` ahead of the page `test`.  The same questions without that word
find `test`, `load` and `ping`, and the answer is good.  A word that no list has, "gear", changes
the result again.  Each such case can be met with one more rule, and the next word needs the
next rule.

The notes also hold comments cut out of source files.  Out of their place they mislead: one
answer spoke of "the listener L, where *c asks for it from the port *cport".

**A trial**, on a copy outside the repository, with the model file of the phone and no search
code.  The model got the question as typed and a list of the manual's 80 pages, one line each
(the first line of every page, 2858 characters), and wrote the names of the pages it wanted.
Those pages were fetched, and it answered from them by the rules of ADR-0027.  14 questions that
the owner had typed on the phone:

| The owner typed                                      | The model chose        | Its answer                                             |
|------------------------------------------------------|------------------------|--------------------------------------------------------|
| is kappara has any test gear                         | test, devices          | names the command `test`                               |
| is kappara has any test tools                        | test, help             | names the command `test`                               |
| about youself                                        | kappara, tellme        | "I am tellme, the built-in help for kappara ..."       |
| all about yourself                                   | kappara, tellme        | the same                                               |
| if kappara kernel supports dloating point operations | model, vectors         | the kernel: whole numbers only; programs: NEON and SVE |
| how to see network status                            | ifconfig, netstat      | `ifconfig`, then `netstat`                             |
| about os                                             | kappara, compare, boot | what kappara is and where its ideas come from          |
| do u support mknod                                   | mknod                  | yes: `mknod /dev/name c major minor`                   |
| how to develop app for kapara                        | develop                | `kappara-cc hello.c -o hello`, FTP, `exec`             |
| what schules this os uses                            | scheduler              | preemptive, 64 priorities, as SVR4                     |
| how many drivers loaded                              | drivers, streams       | names the drivers, but not their number                |
| what is a mutex                                      | locks                  | what a mutex is, and kappara's spinlocks               |
| why is the sky blue                                  | none                   | Rayleigh scattering, from what it learned              |
| how do i delete a folder                             | rmdir                  | `rmdir`, and the folder must be empty                  |

- All 14 choices lead to the right pages.  "dloating", "schules", "kapara", "youself" and "u"
  needed no repair.
- One answer is weak: the number of drivers stands at the start of the page `drivers`, and the
  model did not say it.
- Once the model wrote a name that no page has ("sdk", next to "develop").  It was left out.
- Time on a PC: 3.6 seconds to choose (834 tokens read, 3 written) and 5.0 to answer (506 read
  and 66 written on average); 8.6 together, 6.3 to 10.7.
- Only these 14 were run.  A run of the 129 questions of ADR-0027's measurement was stopped on
  the owner's word.

## Decision

1. **The model understands the question.**  `tellme` gives it the question as it was typed.  No
   code repairs the typing, compares words or meanings, sets a limit of closeness, sorts
   questions into kinds, or looks at the words of the answer.
2. **kappara's texts have an index: one line for each text**, its name and what it is about.
   First the manual pages (the first line of each), the files of `/proc` (the first line of the
   explanation that each begins with), and what was taught with `teach` (its question).  The
   index is made from the texts themselves.  No list is kept by hand.
3. **The model uses the index itself.**  It reads the index and the question, and writes the
   names of the texts it wants to read, at most three, or "none".  The trial told it so in these
   words:

   > Below is the list of kappara's manual pages and a question. Name the pages that hold the
   > answer: at most three, the best first, separated by commas. If the question is about
   > general knowledge and not about this system, write none. Write only the names.

4. **`tellme` fetches what was named and decides nothing**: a page with its live values filled
   in, a file of `/proc` as it is, a taught answer.  A name is in the index or it is not, as
   with `man NAME`; one that is not is left out.  A text too long for the room is cut at the end
   of a paragraph.
5. **The model answers from what it read**, by the rules of ADR-0027, and the answer is shown as
   the model writes it.  After "none" it answers from what it learned, and the grey line of
   ADR-0027 says so.  The names of the texts stand under the answer.
6. **Nothing is read twice.**  The two steps are one conversation: the model's choice and the
   fetched texts follow the index in the same text.  The app's model device no longer forgets
   its last text when the program closes it: a new text that begins with the same tokens goes on
   from where the two differ.  So the index is read once after kappara starts.  The room for a
   text grows from 2048 to 4096 tokens (`MODEL_ROOM`).
7. **A wrong choice or a wrong answer is repaired in the texts**: the first line of a page, or
   the page (ADR-0027, point 6).  Never in code.
8. **The old search is taken out of kappara**: the repair of typing and its lists of words
   (`man/tech-words`, the list of English words), the comparison by MiniLM and by word stems
   (`cmd/meaning.h`, `models/minilm`, most of `tools/index-manual.c`), the limits of closeness,
   the "? word" lines of pages, the search of `/proc` by words (`cmd/look.h`,
   `man/proc-words`), the check of each sentence, and what `tellme` did to a question before the
   search.  One model is left.
9. **Without a model `tellme` says so and shows the list of pages.**  `man`, `status` and
   `teach` work as before.
10. **`tellme`'s files join the list of the commit gate** (ADR-0017): a commit that changes
    `cmd/tellme.c`, `cmd/wording.h`, `cmd/rules.h`, `cmd/manual.h` or `tools/index-manual.c`
    must name an accepted ADR.
11. **The documents and the source get into the index in the same way**, after the manual's
    part was seen to work on the phone.  A document has one line in the index; when the model
    names it, it gets the list of the document's sections, their headings, and names one to
    read.  The decisions in `docs/adr` are documents.  The source has one line for each folder
    and one for each file: the first line of the comment at the file's head, which 259 of the
    306 files have and the others get.  The model names a folder, then a file, and reads the
    beginning of the file.  No program reads C to find out what a file is about.
12. This replaces points 2, 3, 7 and 9 of ADR-0027, the second sentence of its point 4, and what
    is left of the search of ADR-0014, point 2.  The rest of ADR-0027 stays: one answer for
    every question, nothing cut, the places named.  `/proc/tellme` and the dashboard count
    questions, answers with kappara's texts (the model named a text), answers from what it
    learned (it named none), and questions without a model.

Done means:

- In the repository's build, in the app's emulator, the model names for the 14 questions above
  the pages that it named in the trial, and answers from them.
- The files `cmd/look.h`, `cmd/meaning.h`, `man/tech-words`, `man/proc-words` and
  `models/minilm` are gone, and `cmd/tellme.c` has no list of words, no word stems and no limit
  of closeness.
- The owner asks on the phone, in the owner's own words, and judges the answers.  No list of
  questions decides it.
- On the owner's phone the first answer after a start comes within about 10 seconds, and later
  ones within about 6.
- `make test` passes.

## Consequences

- A word that no list has is read like any other: the model reads it.
- The model can choose a wrong page.  Then it answers from that page, or from what it learned,
  and the names under the answer show what it read.  Only 14 questions were tried.
- The answer comes from whole pages of the manual, no longer from single paragraphs, documents
  and comments of the source.  What only a document or the source says is not found until
  point 11 is built or the manual has a page for it.  Point 11 was not tried yet: the model then
  chooses three or four times for one answer.
- The first line of every page counts: the model chooses by it.
- **Without a model there is no answer any more**: in the UTM bundle, and in QEMU after a plain
  `make`.  The list of pages is shown.
- Time: one step more.  Expected on the phone, which reads about 270 tokens a second and writes
  24: about 9 seconds for the first question after a start, about 5 for the next ones.  Not
  measured yet.
- The model device keeps keys and values for 4096 tokens instead of 2048: about 24 MB more
  memory in the app, by the sizes in the model file.
- The kernel file loses MiniLM, 22 of its 33 MB, and the meanings of 4827 passages.
- New code: about 200 lines, an estimate.  Taken out: about 2000.
- With a model, a taught answer is a text that the model reads.  The answer is in the model's
  words.
- `tellme -v` shows what the model named and how long each step took.  `tellme -n` shows the
  texts it read, without an answer.  `more` goes.
- `smoke-tellme` tested the answers of the old search and is written anew.
  `docs/BENCHMARK.md` keeps the old measurements as history.
- `man/tellme.txt`, `docs/TELLME.md`, `docs/ARCHITECTURE.md`, `docs/PROCFS.md`, `docs/APP.md`,
  `docs/BUILDING.md` and `README.md` say how it works now.
- Not in this decision: training the model on kappara's texts, remembering the conversation, a
  bigger model.

## Alternatives

- **More rules in the search**: a list of words to pass over, such as "kappara"; more word
  forms.  The owner refused it: the next word needs the next rule.
- **Keep the old search for a kappara without a model.**  The owner refused it: no such code in
  the repository.
- **The usual RAG: compare meanings only**, without the hand rules.  The comparing model is
  MiniLM, far smaller than Gemma; it is what ranks the general pages first when a question says
  "kappara".  A better one would be a second model on the phone.
- **Let the model write the question anew, then search as today.**  One step more as well, and
  the search with its limits stays.
- **Give the model the whole manual with every question.**  89,000 characters, about 21,000
  tokens: 80 seconds to read on the phone, and ten times the room.
- **Train the model on kappara's texts**, as a small add-on to its weights.  It would know
  kappara without reading.  It needs a rented machine for every version of kappara, the engine
  has to learn to apply the add-on, and a trained model of this size still gets commands and
  numbers wrong, so it would still read the page.  A later step on top of this one, with a
  decision of its own.
- **Let the model ask again after it has read.**  More steps, each some seconds.  It can follow
  when two steps prove too few.
