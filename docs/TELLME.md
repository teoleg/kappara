# `tellme`: ask about the system, and `man`

```
tellme how do i delete a folder

To delete a directory in kappara, you use the command rmdir.

rmdir removes a directory. It must be empty to succeed.

To use it, you would type: rmdir [directory_name]

For example, if you want to delete a directory named my_folder, you would type: rmdir
my_folder

Note that if the folder contains files, you might need a different approach to remove
it.
(read for this: man rm; README.md; user/kc.c; and 5 more)
```

```
tellme how much ram is left   one answer
tellme                        keeps asking; an empty line ends
tellme -v ...                 also shows the pieces that were found and how long it took
tellme -n ...                 the pieces for a question, without an answer
tellme -m ...                 the model alone, from what it learned, without a text of kappara
man                           lists the commands, then the other pages
man vi                        shows one
```

On a terminal an answer stands between two coloured lines.  Its main part is bold, where it is
from is grey, and lines end between words after at most 58 letters, because a phone held upright
shows 60 (`cmd/paper.h`).  Into a pipe, as in `tellme ... | more`, goes only the bare text.

While it thinks it shows a line such as `Negotiating with the TLB...`, on stderr, so that it stays
out of pipes.  They are in `thoughts[]` in `cmd/tellme.c`.

## How an answer comes to be

The language model understands the question, finds the texts, and writes the answer.  No code
reads the words of a question or of an answer.  Every question goes the same way (ADR-0029).
There is one model,
[Gemma 4 E2B](../models/gemma4/README.md), no second one and no database.

```
 when kappara is built                       when somebody asks

 manual, documents, source code              "how do i delete a folder"
      |  cut by length, about 800 letters          |
      v                                             v
   a piece  --> the model: "the one most     the model, the same way:
                important word?"              128 likely tokens of the question
      |         128 likely tokens, scores           |
      v                                             v
 kappara.index: 128 tokens for each piece --> 1. the nearest pieces, by arithmetic
                                                    |
                                                    v
                                              2. the model reads them, then the
                                                 question, and answers
```

1. **The words.**  The model reads the question once, and is asked which word one would look it
   up by ([`cmd/rules.h`](../cmd/rules.h) has the exact words).  What is taken is not a word
   that it writes.  It is the model's own table of how likely each of its 262,144 tokens is as
   the next one: the 128 best, with their scores.  "schules" gives schedule and scheduler,
   "delete a folder" gives delete, folder, remove and directory.  Every piece of kappara's texts
   has such a list too, made the same way when kappara was built.  Two lists are near when they
   share tokens with high scores: a sum of products, of the roots of the scores.  The root makes
   many shared tokens count for more than a single one.  The twelve nearest pieces are taken,
   always.  There is no limit that says whether a piece is near enough.
2. **The answer.**  The model reads what it is told, the pieces as its notes about kappara, each
   with the name of its file, that the notes end there, and then the question as it was typed,
   and answers in its own words.  No number says how long the answer shall be.  It ends where
   the model ends it, and `Ctrl-C` stops it.  The nearest piece stands last, right before the
   question, because the model holds on to what it read last.  The question is a turn of its
   own: as long as it stood in one turn with the pieces, the model wrote about the pieces when
   they had nothing to do with the question.  The grey line under the answer names the three
   nearest files.

An answer can be wrong and read as well as a right one.  That is why the files are named.
Whether the answers are good is judged by asking on the phone, and no test decides it.  What an
answer costs in time is in [`BENCHMARK.md`](BENCHMARK.md).

Until ADR-0029 a step stood between the two: the model first named the pieces that help, and
answered without any when it named none.  It is switched off, and its code is kept: `PICKING` in
`cmd/wording.h`.

## The texts and the index

The texts are the pages in [`man/`](../man), `README.md`, the documents in [`docs/`](.), the
decisions in [`docs/adr/`](adr), and all of the source code: the kernel, the libraries, the
commands, the headers and the iPhone app (`SOURCE` in the [`Makefile`](../Makefile)).  That is
about 4300 pieces, 3200 of them code (ADR-0029).

A piece is whole lines of one file until it has 800 characters.  The next piece begins with the
last two lines of the one before, so that a sentence at the cut is whole in one of them.  Nothing
looks at what a line says: a heading, a table and a paragraph are lines like any other.

`tools/index-manual.c` cuts the texts when kappara is built and lets the model read each piece
that has no entry yet.  That takes more than a second for a piece, so the entries are kept:

- An entry is a checksum and the 128 tokens with their scores, about 1 KB.  The checksum is of
  the piece's text, of the model file and of the words that the model is asked with.  Change one
  of the three, and the entry no longer fits and is made anew.
- All entries are one file, `build/kappara.index`, which is packed into the kernel beside the
  manual: `/usr/share/man/index`.  It is not in the repository.  GitHub keeps it beside the
  model, and `make fetch-index` takes it from there ([`BUILDING.md`](BUILDING.md)).
- A build without the model file still builds.  A piece that has no entry yet is not found until
  a build with the model has made it.
- Two machines do not make quite the same file
  ([`BENCHMARK.md`](BENCHMARK.md#the-same-numbers-on-every-machine)).

A line that changes near the top of a file moves every cut below it, so all later pieces of that
file are new.

## Teach it for good: write a page

Edit a page in [`man/`](../man) or add one, for example in the browser on GitHub, and commit.  A
page is a file `man/NAME.txt`:

```
memory - RAM

You have $free_mb MB of memory (RAM) free. That is what is left of $total_mb MB in
total. cat /proc/meminfo shows how much is used.

Memory is handed out in pages of 4 KB, and every program has its own page
tables.
```

- The first line is the name, ` - ` and what the page is about.  A page can have
  several names, `head, tail - ...`; the file is called like the first.
- Every command needs a page with its name, or the build fails and says which is
  missing.  `man` lists a page under "Commands" when its first name is one.
- All pages begin the same way, so `man` says which kind a page is.  Under the title of a page about a
  subject it writes `A page to read. There is no command memory.`, with the name that was asked for.  It
  leaves the line out when a program has that name, as with `man ftpd`, whose page is `ftp, ftpd`.
- The page of a command can have the form of the manual of Unix: headings in capitals (`SYNOPSIS`,
  `DESCRIPTION`, `OPTIONS`, `OPERANDS`, `EXAMPLES`, `EXIT STATUS`, `SEE ALSO`, `NOTES`), and all other
  lines moved in by five spaces.  `man` keeps the lines of such a page, puts `NAME` above the first
  one, and lets a line that is too long go on under its beginning.  `man/load.txt` has this form.
- Say what the thing is and what it is for, in the words that people use for it:
  "directory (folder)", "deletes (removes)".  The model reads a piece of about 800 letters, cut
  where the lines fall, so a paragraph should make sense without the one before it.  Do not list
  questions.
- A wrong answer about kappara is repaired here: the page gets the sentence that was missing.
  It is never repaired in code, for one word or one question.
- A page about something that has a state now begins with that state, not with the command that
  shows it: "The network is $network. ifconfig shows ...".  Who asks how the network is wants to
  know that, and not what to type.
- `tellme` fills in the live values: `$network` (up, with which address), `$ip`, `$ports`,
  `$connections`, `$neighbours`, `$programs` (those in the background), `$threads`, `$busy` (cores,
  without `tellme`, `man` or `status` itself), `$cores`, `$disks` (with the free space), `$free_mb`, `$total_mb`,
  `$uptime`, `$drivers` and `$version`.  `value()` in `cmd/tellme.c` reads them from `/proc`.  They are
  filled in when a page is shown by `man`, and in a piece of a page before the model reads it.  The
  documents have no live values.
- A page about a part of the system has the same order as all the others.  First, without a heading,
  what it is and its state now.  Then, each on a line of its own between empty lines:
  `How it works`, what happens inside, in the order in which it happens; `Why it is made this way`, with
  the price of that choice and how other systems do it; and `In the source`, the files and functions.
- Say what the code does and not what it should do, also when that is a weakness.  Check it against the
  source and not against a comment.

`tools/check-pages.py` runs in every build and ends it when a page names a file or a function that does not
exist (any more), has its headings in another order, or says how something works and not where.  It cannot
know whether a sentence is true.

After such a change the build lets the model read the pieces that are new, and nothing is trained.
CI then publishes a new phone version ([`PHONE.md`](PHONE.md)).

## Teach it on the spot

```
teach what do zebras like = Zebras like jazz.
tellme which music do zebras enjoy
```

What is taught is one more piece for the model, with the label "what the owner of this computer
taught with the command teach, which is right where the manual says something else".  The model
makes its index entry when it is taught, finds it like any other piece, and answers from it in
its own words.  The grey line then has `teach -l` among the files.

`teach` alone asks for both parts, and `teach -l` lists what was taught.  It keeps up to 50
answers in `/home/taught3`, which stays when kappara is restarted, if `/home` is on a disk
([`PHONE.md`](PHONE.md)).  Teaching the same question again replaces its answer;
`rm /home/taught3` forgets all.  Where there is no model, `teach` keeps the text, and the first
`tellme` with a model makes its entry.

## What the model is told

Everything that the model is told stands in [`cmd/rules.h`](../cmd/rules.h), word for word, and is
the same for every question.  There are no answers, no questions and no lists of words in the code.

| For | What it is told |
|---|---|
| the index, a piece or a question | that it helps to search the manual of kappara, that every text there is about kappara, so that this name is never the word to look a text up by, and to name the word that is (`search_rules`, `passage_words`, `question_words`) |
| the answer | that it is the built-in help of kappara and answers every question; to begin with the answer, and to explain it well enough to understand and to use, with the commands to type; to write without Markdown; to take what it says about kappara from the pieces, and commands, keys, file names and numbers exactly as they stand there; and not to mention them (`tellme_rules`) |
| the answer, after the pieces | that the notes end there, that the question may have nothing to do with them, to answer it in full, and to leave kappara out when it is about something else (`notes_end`).  Then comes the question |

What the first row says about the name is there for a reason that was measured: without it the
model gave "kappara" as the word of every question that says kappara.

All of this and the answer share the model's room: 4096 tokens, about 3000 words (`MODEL_ROOM` in
`include/kappara/io/model_req.h`).  1024 tokens stay free for the answer, so the farthest pieces
are left out when they do not fit: mostly ten of the twelve are read.  Gemma itself has room for
128,000 tokens.  A larger number here means a longer wait, because the model reads everything
before it writes its first word: the owner's phone reads about 280 tokens a second.

## Looking at what it did

`tellme -n` shows the pieces for a question as the model gets them, and how near each is,
where 1 is the same list.  `tellme -v` answers and then shows each step:

```
[the model's words for the question: delete folder de _delete remove folders directory deletion]
[1: 0.51 man/rm.txt, line 1]
[2: 0.38 README.md, line 20]
[3: 0.37 user/kc.c, line 1156]
[4: 0.36 man/mkdir.txt, line 1]
[5: 0.34 docs/adr/0018-device-files-can-be-made-and-removed.md, line 60]
[6: 0.33 docs/adr/0018-device-files-can-be-made-and-removed.md, line 89]
[7: 0.32 cmd/rm.c, line 1]
[8: 0.32 uts/os/fs/kfs.c, line 432]
[9: 0.32 uts/os/fs/kfs.c, line 299]
[10: 0.32 cmd/load.c, line 492]
[11: 0.30 user/kc.c, line 1128, left out: no room]
[12: 0.30 uts/os/fs/vfs.c, line 943, left out: no room]
[steps: the words 496 ms, the answer 16890 ms]
[read 2871 tokens in 12866 ms, wrote 92 in 4358 ms]
[the model answered, with kappara's texts]
```

`tellme` tells the kernel what became of each question, and `cat /proc/tellme` shows the counts
since kappara started ([`PROCFS.md`](PROCFS.md)).  The dashboard of the iPhone app shows them too
([`APP.md`](APP.md)).  They do not say whether an answer is right.

`tellme -m` asks the model alone, without a piece of kappara's texts: `tellme -m what is a
mutex`.  It answers from what it learned, and nothing checks what it says.  About kappara it
makes things up.

## Without a model

A kernel from plain `make` and the bundle for UTM have no language model.  There `tellme` says
that it cannot answer and names `man`.  `man`, `status` and `teach` work as everywhere.

In QEMU, where the program in kappara computes the model itself, it needs SVE2 with 2048-bit
vectors, which QEMU's CPU `max` has.  On another CPU `tellme` is as without a model.

## The language model

Gemma 4 E2B, which Google made, knows a lot about computers and next to nothing about kappara.
That is why it reads kappara's texts for every question.  How it is made:

- **The file.**  4 bits per weight, in the order in which they are read, with one scale for each
  row of a matrix ([`models/gemma4`](../models/gemma4/README.md)).
- **Reading is cheaper than writing.**  The last 20 layers look back at what layers 13 and 14 kept.
  So a token that is only read, such as the pieces, goes through the first 15 layers, and only what is
  written goes through all 35.  That matters, because for an answer the model reads about 3000
  tokens and writes a few hundred.
- **The table stays on storage.**  What each layer is told about each of the 262,144 tokens is
  1.8 GB, more than half of the file.  The app reads the rows of the tokens in use, a few hundred,
  and maps the rest of the file, 1.2 GB.
- **Four CPUs.**  Three more threads take parts of each multiplication, and never more than the
  machine has CPUs: with one too many an Apple M1 read 42 tokens a second instead of 90.
- **Nothing is copied.**  `/dev/weights` is the file where the machine put it (ADR-0005, ADR-0007).

## In the source

| | |
|---|---|
| `cmd/tellme.c` | `tellme`, `teach`, `man` and `status`: one program with four names |
| `cmd/wording.h` | the two steps: what the model reads and what it writes |
| `cmd/rules.h` | what the model is told |
| `cmd/manual.h` | the format of the packed texts and of the index |
| `cmd/bigmodel.h`, `cmd/maths.h` | run the model |
| `cmd/devmodel.h` | asks the machine's model device, where there is one |
| `tools/index-manual.c` | runs on the build machine: packs the texts, cuts them, and lets the model make the entries that are missing |
| `tools/check-pages.py` | checks the pages against the source, and lists the commands |
| `tools/get-model.sh`, `convert-model.py` | from the original model to the file |
| `tools/model-parts.sh` | the file as the two parts that are published, and back |
| `tools/ask-model.c` | the same model on the build machine |
| `tools/join-model.py` | puts kernel and model in one ELF file, for QEMU |
| `tools/ask-questions.py`, `tellme-questions.txt` | ask `tellme` a list of questions and count what was found ([`BENCHMARK.md`](BENCHMARK.md)) |
