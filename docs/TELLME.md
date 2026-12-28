# `tellme`: ask about the system, and `man`

```
tellme how do i delete a folder

To delete a folder in kappara, you use the `rmdir` command. This command removes a
directory, but it must be empty before it can be used. For example, you would use
`rmdir work` to remove the directory named `work`.
(man mkdir)
```

```
tellme how much ram is left   one answer
tellme                        keeps asking; an empty line ends
tellme -v ...                 also shows the pieces that were found and what the model said of them
tellme -n ...                 the six pieces for a question, without an answer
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
reads the words of a question or of an answer (ADR-0028).  There is one model,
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
 kappara.index: 128 tokens for each piece --> 1. the six nearest pieces, by arithmetic
                                                    |
                                              2. the model reads the six and the
                                                 question: "which of them help?"
                                                    |               |
                                                 "3"              "0"
                                                    v               v
                                              3. it answers     3. it answers from
                                                 from them         what it learned
```

1. **The words.**  The model reads the question once, with the words "Use the one most important
   word to represent the question in a search", and its answer is begun for it: `The word is: "`.
   What is taken is not a word that it writes.  It is the model's own table of how likely each of
   its 262,144 tokens is as the next one: the 128 best, with their scores.  "schules" gives
   schedule and scheduler, "delete a folder" gives delete, folder, remove and directory.  Every
   piece of kappara's texts has such a list too, made the same way when kappara was built.  Two
   lists are near when they share tokens with high scores: a sum of products.  The six nearest
   pieces are taken, always.  There is no limit that says whether a piece is near enough.
2. **The choice.**  The model reads the six pieces, numbered and each with the name of its file,
   and the question, and writes the numbers of the pieces that help, or 0.  Of what it writes,
   `tellme` takes the tokens of the numbers and nothing else.  This is the one place where code
   acts on what the model wrote: it fetches the texts that the model named.
3. **The answer.**  When the model named a piece, it answers from the six, in two to four
   sentences of its own, and the grey line under the answer names the pages of the pieces that it
   named.  The pieces are not read a second time: what the model wrote in step 2 is taken away
   again and the request for an answer stands in its place.  When it wrote 0, it answers from what
   it learned when it was trained, without the pieces.  The grey line says so and names the
   nearest page, in case the model was wrong about the pieces:
   `(from what the model learned, not from kappara's texts; the nearest is man locks)`.

An answer can be wrong and read as well as a right one.  That is why the places are named.

What was measured, how often the pieces hold the answer and how long it takes, is in
[`BENCHMARK.md`](BENCHMARK.md).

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
its own words.  The grey line then says `teach -l`.

`teach` alone asks for both parts, and `teach -l` lists what was taught.  It keeps up to 50
answers in `/home/taught3`, which stays when kappara is restarted, if `/home` is on a disk
([`PHONE.md`](PHONE.md)).  Teaching the same question again replaces its answer;
`rm /home/taught3` forgets all.  Where there is no model, `teach` keeps the text, and the first
`tellme` with a model makes its entry.

## What the model is told

Everything that the model is told is in `cmd/rules.h`, the same for every question.  There are no
answers, no questions and no lists of words in the code.

| For | Words |
|---|---|
| the index, a piece or a question | "You help to search the manual of kappara, an operating system. Every passage of the manual is about kappara, so the name kappara is never the word to search for." Then the text, and "Use the one most important word to represent the passage in a search. Write the word in lowercase." |
| the choice | "Write only the numbers of the excerpts that help to answer the question, or 0 if none of them does." |
| the answer from the pieces | "Answer the question in two to four plain sentences, beginning with the answer itself. Use the excerpts for everything about kappara, and copy commands, keys, file names and numbers from them exactly. Use your own knowledge to explain general ideas of computing. Do not mention the excerpts." |
| the answer without pieces | "kappara's manual has nothing about this question. Answer it from your own knowledge in two to four plain sentences, beginning with the answer itself." |

The second sentence of the first row is there for a reason that was measured: without it the
model gave "kappara" as the word of every question that says kappara.

The six pieces and the question fill most of the model's room, 2048 tokens.  When they do not
fit, the farthest piece is left out.

## Looking at what it did

`tellme -n` shows the six pieces for a question as the model gets them, and how near each is,
where 1 is the same list.  `tellme -v` answers and then shows each step:

```
[the model's words for the question: delete folder de _delete remove folders directory deletion]
[1: 0.58 man/rm.txt, line 1]
[2: 0.29 docs/SHELL.md, line 331]
[3: 0.28 man/mkdir.txt, line 1, named]
[4: 0.27 docs/adr/0018-device-files-can-be-made-and-removed.md, line 89]
[5: 0.26 docs/adr/0018-device-files-can-be-made-and-removed.md, line 60]
[6: 0.25 man/mkfs.txt, line 1]
[the model wrote of them: 3]
[steps: the words 424 ms, the choice 4922 ms, the answer 2528 ms]
[read 1371 tokens in 5457 ms, wrote 54 in 2345 ms]
[the model answered, with kappara's texts]
```

`tellme` tells the kernel what became of each question, and `cat /proc/tellme` shows the counts
since kappara started ([`PROCFS.md`](PROCFS.md)).  The dashboard of the iPhone app shows them as
shares ([`APP.md`](APP.md)).  They do not say whether an answer is right.

`tellme -m` asks the model alone, without a piece of kappara's texts: `tellme -m what is a
mutex`.  It answers from what it learned, in two to four sentences and at most 150 tokens, and
nothing checks what it says.  About kappara it makes things up.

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
  written goes through all 35.  That matters, because an answer reads about 1600 tokens and writes
  about 60.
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
| `cmd/wording.h` | the three steps: what the model reads and what it writes |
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
