# `tellme`: ask about the system, and `man`

```
tellme do u know what command to use to check network status

ifconfig shows the status of the network: which interfaces there are, whether
each one is up, and its IP address and netmask.
(man ifconfig)
```

```
tellme how much ram is left   one answer
tellme                        keeps asking; an empty line ends
more                          after an answer: the next best one
tellme -v ...                 also shows the closest texts and how close
tellme -m ...                 the big model alone, from what it learned, without a text of kappara
tellme -n ...                 the notes that the big model would get, without asking it
man                           lists the commands, then the other pages
man vi                        shows one
```

On a terminal an answer stands between two coloured lines.  Its main part and the headings are
bold, where it is from is grey, and lines end between words after at most 58 letters, because a phone held
upright shows 60 (`cmd/paper.h`).  `/proc` tables keep their lines.  Into a pipe, as in `tellme ... | more`,
goes only the bare text.

Nobody writes down questions.  `tellme` searches what is there anyway:

- the pages in [`man/`](../man), which say how to use the system, one paragraph for
  each thing there is to say, with live numbers filled in,
- the documents in [`docs/`](.) (all but this one) and `README.md`, and the comments
  in the source, which say how it is made,
- `/proc`, which shows its state now.

A search index that already knows English finds the text closest in meaning to the
question, and `tellme` shows it and where it is from.  It cannot write; in the documents it is
also called the small model.

In the iPhone app [the language model](#the-big-model) then writes the answer itself, from
the texts that were found.

```
tellme how is the scheduler implemented

The scheduler is preemptive, with 64 priorities, like in Unix SVR4. ...
(man scheduler)

The portable scheduler. Knows about threads, the dispatch queues, and cooperative +
preemptive yields. ...
(uts/os/proc/sched.c, line 7)
```

`tellme` reads its own name as part of the sentence: `tellme about vi` and `tellme me
about vi` are "tell me about vi".

When nothing is close enough it says it is not sure, shows the closest paragraph if that is
not far off, and names up to three pages.  Or it says that it does not know.  A question without a subject, such as "what can you do", is
about `tellme` itself.

While it thinks it shows a line such as `Negotiating with the TLB...`, on stderr,
so that it stays out of pipes.  They are in `thoughts[]` in `cmd/tellme.c`.

## Teach it for good: write a page

Edit a page in [`man/`](../man) or add one, for example in the browser on GitHub, and
commit.  A page is a file `man/NAME.txt`:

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
- Each paragraph must make sense alone, because it is shown alone.  Say what
  the thing is and what it is for, in the words that people use for it:
  "directory (folder)", "deletes (removes)".  Do not list questions.
- One thing per paragraph.  A long one about several things is close to none.
- Put the most important sentence first, and write as you would say it.  `tellme` may start
  with another sentence, so do not begin one with "After that".
- A page about something that has a state now begins with that state, not with the command that
  shows it: "The network is $network. ifconfig shows ...".  Who asks how the network is wants to
  know that, and not what to type.
- `tellme` fills in the live values: `$network` (up, with which address), `$ip`, `$ports`,
  `$connections`, `$neighbours`, `$programs` (those in the background), `$threads`, `$busy` (cores,
  without `tellme`, `man` or `status` itself), `$cores`, `$disks` (with the free space), `$free_mb`, `$total_mb`,
  `$uptime`, `$drivers` and `$version`.  `value()` in `cmd/tellme.c` reads them from `/proc`.  The language model
  does not reword a paragraph with a live value, so the numbers are exact.
- A page about a part of the system has the same order as all the others.  First, without a heading,
  what it is and its state now.  Then, each on a line of its own between empty lines:
  `How it works`, what happens inside, in the order in which it happens; `Why it is made this way`, with
  the price of that choice and how other systems do it; and `In the source`, the files and functions.
- Say what the code does and not what it should do, also when that is a weakness.  Check it against the
  source and not against a comment.
- A last line `? word word` limits the paragraph to questions that have one of those
  words.  The one that says "I am an AI" has such a line, so that it is never the answer to
  a question about something else.

`tools/check-pages.py` runs in every build and ends it when a page breaks these rules: a paragraph that begins
with "It", "This", "So" or another word that needs the paragraph before; one that is too long; a file or
function that does not exist (any more); a page that says how it works and not where.  It cannot know whether a
sentence is true.

The build works out the meaning of each text, and nothing is trained.  CI then publishes a new phone version ([`PHONE.md`](PHONE.md)).

## How it learns the source

`tools/collect-knowledge.py` runs in every build.  It takes the paragraphs of the
documents and the comments in `uts`, `include`, `user`, `cmd` and `lib` that are
sentences, about 3300 texts, with the heading or the function they belong to.  So a
better comment is a better answer, and there is no list to maintain.  It does not read
the code itself: what no comment or document explains, `tellme` does not know.

Plans and history would be told as if they were so now.  A line `<!-- tellme: history -->` under a heading
leaves out what is under it, up to the next heading of the same rank; under the title it leaves out the
document.  ADRs that are not accepted are left out too, and what an accepted one turned down is shown with
"Decided against:" in front.

That is thirty times as much text as the manual has, so some of it is close to any
question by chance.  Therefore a text from the source has to be closer than a page to
win: much closer for a question about using something, and not at all for one about how
it is made.  The model tells the two apart by itself: `tools/index-manual.c` gives it three
sentences of each kind, and the line between them is the scale.  When both a page and a
text from the source are close enough, `tellme` shows both, unless the question is
clearly of one kind.

## Teach it on the spot

```
teach what do zebras like = Zebras like jazz.
tellme which music do zebras enjoy
Zebras like jazz.
```

One wording is enough, because questions are compared by meaning too.  `teach` alone
asks for both parts, and `teach -l` lists what was taught.  It keeps up to 50 answers
in `/home/taught2`, which stays when kappara is restarted, if `/home` is on a disk
([`PHONE.md`](PHONE.md)).  Teaching the same
question again replaces its answer; `rm /home/taught2` forgets all.

## Questions the manual does not answer

```
tellme what is the mtu

The manual does not say, but /proc/netif does:
MTU is the biggest chunk of data it will send in one piece.
NAME    FLAGS  MTU     IP              NETMASK
eth0    UP      1500  10.0.2.15       255.255.255.0
lo0     UP      1500  127.0.0.1       255.0.0.0
```

Every `/proc` file starts with an explanation in plain language.  `tellme` finds
the file with most of the question's words, then shows the part of the
explanation and the rows that have them.  Everything after the first line is
copied from that file, so a new `/proc` file is found without a page about it.

It looks there when no paragraph is close, and also when one is only fairly close and
the question has a word that `/proc` lists or explains and the manual has not, but not
for a question that is clearly about how something is made.  This
matches words, not meaning.  [`man/proc-words`](../man/proc-words) lists other names for
what is in `/proc`, so `what is the congestion window` finds `cwnd`, and the
answer says that it looked for that.

## Typing mistakes

A word that is in no list becomes the closest one that is, if few letters differ,
and `tellme` says so: `(reading schules as schedules)`.  It knows the words of the
manual, those of the documents and the source unless they are short and rare, some 24000 common English ones that come with the model, and the
technical ones in [`man/tech-words`](../man/tech-words).  Add a word there when it is
changed although it was right.  Short forms such as `u` and `pls` are written out.

## How well it works

Another AI model wrote
these questions, knowing only the titles or subjects.  Many have typing mistakes on
purpose.  "Right" means that a text shown is on the page, or in the file or section, that
the writer had in mind.

| | right | wrong | not sure | quoted `/proc` |
|---|---|---|---|---|
| 62 about the source | 32 | 23 | 6 | 1 |
| 106 about all pages | 68 | 15 | 21 | 2 |
| 80 about the design of the system | 66 | 9 | 4 | 1 |
| 120 about commands and live values, in tech talk | 84 | 19 | 14 | 3 |

Of 63 questions about other things it answered 6, and said that it does not know or is
not sure to the others.

The limits in `cmd/tellme.c` were chosen with 206 more questions and with those about the
design, and the other rows only checked.  About the source, "wrong" is often a
related text from another file.  With only the manual, before, `tellme` got 73 of the 106
and 69 of the 80 right: more to find also means more to mix up.

Other models of this kind did not do better.  Nor did one five times as big, with the manual
alone or with all the texts: 195 of 364 right instead of 192.  With only
the manual to search, `tellme` could answer hardly anything about the source: what helps is
more to read, not a bigger model.

## The big model

```
tellme how do i delete a folder

To delete a folder, you use the command `rmdir`. This command removes a directory, but it
must be empty. For example, you would use `rmdir work`.
(man mkdir; man rm; man cd; uts/os/fs/kfs.c, line 309; uts/os/fs/kfs.c, line 426)
```

[Gemma 4 E2B](../models/gemma4/README.md), which Google made, writes the answers in the iPhone app
([`APP.md`](APP.md)).  A kernel from plain `make` and the bundle for UTM do without: there `tellme`
shows the text it found.  The model knows a lot about computers and next to nothing about kappara.
So (ADR-0014, ADR-0027):

- **The model answers every question**, once, in two to four sentences of its own.  Only a taught
  answer and a value from `/proc` are shown as they are.
- **kappara is the source of every fact about kappara.**  `tellme` searches as always and fills in
  the live values.  The model gets what was found, as notes: the part of the page around the best
  paragraph, up to 1900 characters, the best paragraphs of two other pages, and two texts from the
  source or the documents.  It is told to use them for everything about kappara, and to copy
  commands, keys, file names and numbers from them exactly.
- **General ideas of computing it explains from what it learned.**  "What is a mutex" gets an
  explanation, and what kappara's pages say about locks goes into it.
- **When the search finds nothing near the question**, the model gets no notes and answers from
  what it learned.  A grey line under the answer says so: `(from what the model learned: kappara's
  texts have nothing near this)`.
- **Nothing is cut from an answer.**  Until ADR-0027 the model was asked first whether the notes
  hold the answer, and a sentence with a name or a number that is in no note ended the answer.
  Both kept a false answer away now and then, and far more good ones
  ([`BENCHMARK.md`](BENCHMARK.md)).
- **Under the answer stands where it is from**: the pages and the places in the source of all the
  notes, so that it can be checked.  `more` shows the texts themselves.
- **A wrong answer about kappara is repaired in the manual.**  The page gets the sentence that was
  missing, and `teach` works on the spot.

There are no answers and no questions in the code.  What the model is told is in `cmd/rules.h`, the
same for every question: five sentences.  Longer rules made the answers worse.  Told to say so when
the manual lacks the answer, the model said that of things the manual has.  The question stands
before the notes and again after them.

An answer can be wrong and read as well as a right one.  That is why the places are named.

`tellme -n` shows the notes for a question as the model gets them, or says that it gets none.
`tellme -v` also shows what the model did: `[read 445 tokens in 1830 ms, wrote 36 in 1516 ms]` and
`[the model answered, with the notes]` or `[the model answered from what it learned, without
notes]`.  It also remarks on the first sentence with a number, a name, an option such as `-l` or a
quoted word that is in no note and not in the question: `[a remark: "ID" is in no note: You can
stop a running program by its process ID ...]`.  The sentence is shown all the same.  The remark
compares spellings, not meanings: of seven such sentences in 105 answers, six were true.

**How often does the model use kappara's texts?**  `tellme` tells the kernel what became of each
question, and `cat /proc/tellme` shows the counts since kappara started
([`PROCFS.md`](PROCFS.md)): answered by the model with kappara's texts, answered from what the
model learned, taught, from `/proc`, and without a model.  The dashboard of the iPhone app shows
them as shares ([`APP.md`](APP.md)).  They do not say whether an answer is right: that is in
[`BENCHMARK.md`](BENCHMARK.md).

`tellme -m` asks the model alone, without the search: `tellme -m what is a mutex`.  It answers from
what it learned, in two to four sentences and at most 150 tokens, and nothing checks what it says.
In a trial it answered seven of eight textbook questions about computers well and was wrong about
STREAMS.  About kappara it makes things up, which is why `tellme` itself gives it notes whenever
the search finds something near.

How good it is, and how fast, is in [`BENCHMARK.md`](BENCHMARK.md).

How it is made:

- **The file.**  4 bits per weight, in the order in which they are read, with one scale for each
  row of a matrix ([`models/gemma4`](../models/gemma4/README.md)).
- **Reading is cheaper than writing.**  The last 20 layers look back at what layers 13 and 14 kept.
  So a token that is only read, such as the notes, goes through the first 15 layers, and only what is
  written goes through all 35.  That matters, because an answer reads about 650 tokens and writes
  about 50.
- **The table stays on storage.**  What each layer is told about each of the 262,144 tokens is
  1.8 GB, more than half of the file.  The app reads the rows of the tokens in use, a few hundred,
  and maps the rest of the file, 1.2 GB.
- **Four CPUs.**  Three more threads take parts of each multiplication, and never more than the
  machine has CPUs: with one too many an Apple M1 read 42 tokens a second instead of 90.
- **Nothing is copied.**  `/dev/weights` is the file where the machine put it (ADR-0005, ADR-0007).

| | |
|---|---|
| `cmd/bigmodel.h` | runs the model |
| `cmd/wording.h` | what it gets, and what may be shown |
| `cmd/rules.h` | what it is told |
| `tools/get-model.sh`, `convert-model.py` | from the original to the file |
| `tools/model-parts.sh` | the file as the two parts that are published, and back |
| `tools/ask-model.c` | the same model on the build machine |
| `tools/join-model.py` | puts kernel and model in one ELF file, for QEMU |

In QEMU, where the program in kappara computes the model itself, it needs SVE2 with 2048-bit
vectors, which QEMU's CPU `max` has.  On another CPU `tellme` works as without it.

## How it works

The model is [all-MiniLM-L6-v2](../models/minilm/README.md): 22 million weights, trained by
others on a billion pairs of English sentences.  It turns a text into a list of 384
numbers, a direction, and texts that mean the same point the same way.  It reads a
question once and writes nothing, so it is quick: about 1.5 seconds per question
in the slow kind of QEMU that phones use, on a PC, and 3 to 4 when it has to load first.

| | |
|---|---|
| `cmd/meaning.h` | runs the model: text to direction |
| `cmd/maths.h` | the 1-byte matrix product and other maths it needs |
| `tools/collect-knowledge.py` | runs on the build machine: collects the texts from the documents and the source into `build/knowledge.txt` |
| `tools/index-manual.c` | runs on the build machine: packs these and `man/*.txt` with the direction of each text into `build/manual`, on all CPUs.  `build/meanings` keeps the directions, so that only new texts take time |
| `cmd/manual.h` | the format of that file |
| `cmd/tellme.c` | `tellme`, `teach` and `man`: one program with three names |
| `cmd/look.h` | the search in `/proc` |
| `tools/convert-minilm.py` | made `models/minilm/model.q8` from the original |

The direction of a paragraph of a page is a mix: the paragraph alone, the title, and both
together.  When the title alone is closer, the question is about the whole subject, and
the first paragraph is shown.  The other texts have one direction, for heading and text
together.  How close a question is gets a small bonus for the words both have, where rare
words count more.  A page is an answer above 0.36, and from 0.30 if the next page is 0.05
behind.  Another text is one above 0.50.

The sentence that answers comes first.  The build also gives every sentence of a page a
direction.  A sentence that needs the one before it, such as "It must be empty", stays
with that one.  When a later sentence is 0.10 closer to the question than the first, the
answer starts with it: "is there swap" gets "There is no swap." before the rest of the
paragraph about memory.  For "how many", "how much" or "how long", a sentence with a
number counts as 0.20 closer.

How something works takes more than a paragraph.  When the question is about that, and
about the subject of a page as a whole, `tellme` shows the whole page.  "How many" and "how
much" want a number, so they never do.  When the source
is close too, a last line says where.  The paragraphs after
the lines "How it works", "Why it is made this way" and "In the source" are explanations.  They count 0.10 less when the question is about
using something.

`cmd/look.h` searches `/proc`.  A word counts for more the fewer files have it,
and more as a file's name, in its live data or where it is explained ("MTU is
...") than elsewhere in the explanation.  Names such as `uart_rx` or `10.0.2.2`
must match whole.  At least half of the question has to be found, by that count.
