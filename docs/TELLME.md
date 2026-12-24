# `tellme`: ask the manual, and `man`

```
tellme do u know what command to use to check network status

ifconfig shows the status of the network: which interfaces there are, whether
each one is up, and its IP address and netmask.
(man ifconfig)
```

```
tellme how much ram is left   one answer
tellme                        keeps asking; an empty line ends
tellme -v ...                 also shows the closest paragraphs and how close
man                           lists the manual pages
man vi                        shows one
```

Nobody writes down questions.  The pages in [`man/`](../man) describe the system,
one paragraph for each thing there is to say.  A language model that already knows
English finds the paragraph closest in meaning to the question, and `tellme` shows
it with the live numbers filled in.  It can show the wrong paragraph, but it cannot
make up an answer.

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

- The first line is the name, ` - ` and what the page is about.
- Each paragraph must make sense alone, because it is shown alone.  Say what
  the thing is and what it is for, in the words that people use for it:
  "directory (folder)", "deletes (removes)".  Do not list questions.
- One thing per paragraph.  A long one about several things is close to none.
- `tellme` fills in `$free_mb`, `$ip`, `$uptime`, `$threads`, `$cores`, `$ports`,
  `$version` and `$drivers`.
- A last line `? word word` limits the paragraph to questions that have one of those
  words.  The one that says "I am an AI" has such a line, so that it is never the answer to
  a question about something else.

The build works out the meaning of each paragraph, which takes seconds; nothing is
trained.  CI then publishes a new phone version ([`PHONE.md`](PHONE.md)).

## Teach it on the spot

```
teach what do zebras like = Zebras like jazz.
tellme which music do zebras enjoy
Zebras like jazz.
```

One wording is enough, because questions are compared by meaning too.  `teach` alone
asks for both parts, and `teach -l` lists what was taught.  It keeps up to 50 answers
in `/home/taught2`, which on a phone is gone after a restart.  Teaching the same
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
the question has a word that `/proc` lists or explains and the manual has not.  This
matches words, not meaning.  [`man/proc-words`](../man/proc-words) lists other names for
what is in `/proc`, so `what is the congestion window` finds `cwnd`, and the
answer says that it looked for that.

## Typing mistakes

A word that is in no list becomes the closest one that is, if few letters differ,
and `tellme` says so: `(reading schules as schedules)`.  It knows the words of the
manual, some 24000 common English ones that come with the model, and the
technical ones in [`man/tech-words`](../man/tech-words).  Add a word there when it is
changed although it was right.  Short forms such as `u` and `pls` are written out.

## How well it works

Another AI model wrote
these questions, knowing only the titles or subjects.  Many have typing mistakes on
purpose.  "Right" means that the paragraph shown is on the page the writer had in mind.

| | right | wrong | not sure | quoted `/proc` |
|---|---|---|---|---|
| 106 about all pages | 73 | 14 | 17 | 2 |
| 80 about the design of the system | 69 | 6 | 4 | 1 |
| 120 about commands and live values, in tech talk | 84 | 13 | 20 | 3 |

Before, `tellme` compared questions with 830 examples that were written for it, and
got 53 of those 80 right and 7 wrong.  Of 55 questions about other things, it answered 4,
and said that it does not know or is not sure to the others.

The limits in `cmd/tellme.c` were chosen with 136 more questions, not these.  The rule
for when `/proc` is quoted was changed after the first run on these.

## How it works

The model is [all-MiniLM-L6-v2](../models/minilm/README.md): 22 million weights, trained by
others on a billion pairs of English sentences.  It turns a text into a list of 384
numbers, a direction, and texts that mean the same point the same way.  It reads a
question once and writes nothing, so it is quick: about 1.5 seconds per question
in the slow kind of QEMU that phones use, on a PC, and 3 to 4 when it has to load first.

| | |
|---|---|
| `cmd/meaning.h` | runs the model: text to direction |
| `cmd/maths.h` | the 1-byte matrix product and other maths, shared with `story` |
| `tools/index-manual.c` | runs on the build machine: packs `man/*.txt` with the direction of each paragraph into `build/manual` |
| `cmd/manual.h` | the format of that file |
| `cmd/tellme.c` | `tellme`, `teach` and `man`: one program with three names |
| `cmd/look.h` | the search in `/proc` |
| `tools/convert-minilm.py` | made `models/minilm/model.q8` from the original |

The direction of a paragraph is a mix: the paragraph alone, the title, and both together.
How close a question is gets a small bonus for the words both have, where rare
words count more.  Above 0.36 that is an answer; from 0.30 it is one if the next page is
0.05 behind.

A bigger model that writes its own answers was tried first: four of them, with 135 to
600 million weights, each given the right page.  They said that `rmdir` brings a deleted file back,
and that there is swap when the page says there is none.  They would also take minutes per
answer on a phone.  Picking the right sentence was better.

`cmd/look.h` searches `/proc`.  A word counts for more the fewer files have it,
and more as a file's name, in its live data or where it is explained ("MTU is
...") than elsewhere in the explanation.  Names such as `uart_rx` or `10.0.2.2`
must match whole.  At least half of the question has to be found, by that count.
