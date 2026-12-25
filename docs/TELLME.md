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
man                           lists the commands, then the other pages
man vi                        shows one
```

Nobody writes down questions.  `tellme` searches what is there anyway:

- the pages in [`man/`](../man), which say how to use the system, one paragraph for
  each thing there is to say, with live numbers filled in,
- the documents in [`docs/`](.) (all but this one) and `README.md`, and the comments
  in the source, which say how it is made,
- `/proc`, which shows its state now.

A language model that already knows English finds the text closest in meaning to the
question, and `tellme` shows it and where it is from.  It can show the wrong text, but
it cannot make up an answer.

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

When nothing is close enough it says it is not sure and names up to three pages, or
that it does not know.  A question without a subject, such as "what can you do", is
about `tellme` itself.

While it thinks it shows a line such as `Negotiating with the TLB...`, on stderr,
so that it stays out of pipes.  They are in `thoughts[]` in `cmd/tellme.c`.

## Teach it for good: write a page

Edit a page in [`man/`](../man) or add one, for example in the browser on GitHub, and
commit.  A page is a file `man/NAME.txt`:

```
memory - RAM

You have $free_mb MB of memory (RAM) free. That is what is left of 256 MB in
total. cat /proc/meminfo shows how much is used.

Memory is handed out in pages of 4 KB, and every program has its own page
tables.
```

- The first line is the name, ` - ` and what the page is about.  A page can have
  several names, `head, tail - ...`; the file is called like the first.
- Every command needs a page with its name, or the build fails and says which is
  missing.  `man` lists a page under "Commands" when its first name is one.
- Each paragraph must make sense alone, because it is shown alone.  Say what
  the thing is and what it is for, in the words that people use for it:
  "directory (folder)", "deletes (removes)".  Do not list questions.
- One thing per paragraph.  A long one about several things is close to none.
- Put the most important sentence first, and write as you would say it.  `tellme` may start
  with another sentence, so do not begin one with "After that".
- `tellme` fills in `$free_mb`, `$ip`, `$uptime`, `$threads`, `$cores`, `$ports`,
  `$version` and `$drivers`.
- After a line `How it works`, on its own between empty lines, explain what happens inside.
  Say it in plain words, in the order in which it happens, and check it against the source.
- A last line `? word word` limits the paragraph to questions that have one of those
  words.  The one that says "I am an AI" has such a line, so that it is never the answer to
  a question about something else.

The build works out the meaning of each text, and nothing is trained.  CI then publishes a new phone version ([`PHONE.md`](PHONE.md)).

## How it learns the source

`tools/collect-knowledge.py` runs in every build.  It takes the paragraphs of the
documents and the comments in `uts`, `include`, `user`, `cmd` and `lib` that are
sentences, about 3100 texts, with the heading or the function they belong to.  So a
better comment is a better answer, and there is no list to maintain.  It does not read
the code itself: what no comment or document explains, `tellme` does not know.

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
the line "How it works" are explanations.  They count 0.10 less when the question is about
using something.

A bigger model that writes its own answers was tried first: four of them, with 135 to
600 million weights, each given the right page.  They said that `rmdir` brings a deleted file back,
and that there is swap when the page says there is none.  They would also take minutes per
answer on a phone.  Picking the right sentence was better.

A much bigger one, SmolLM2-1.7B, was tested later.  Given the right short paragraph it words
the answer well: 22 of 24 questions.  Given kappara's documents to explain how the network
works, it wrote fluent text with invented parts, such as a stack "built in phases, and each
phase is completed before moving on".  It would take minutes on a phone.  So explanations are
written by hand, in the pages.

With 4 bits per weight that model is 0.9 GB.  Two ways to load it without a disk driver, tried
with 900 MB of it:

| Loaded by QEMU as | Memory QEMU uses |
|-------------------|------------------|
| a second segment of an ELF kernel file | 1172 MB |
| an initrd | 1985 MB, because QEMU keeps a copy |

kappara started as fast as before with either.  The phone test measured what an iPhone allows
([`PHONE.md`](PHONE.md)), and [ADR-0005](adr/0005-model-in-the-kernel-file.md) proposes how to
build it.

`cmd/look.h` searches `/proc`.  A word counts for more the fewer files have it,
and more as a file's name, in its live data or where it is explained ("MTU is
...") than elsewhere in the explanation.  Names such as `uart_rx` or `10.0.2.2`
must match whole.  At least half of the question has to be found, by that count.
