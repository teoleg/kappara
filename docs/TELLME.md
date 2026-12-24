# `tellme`: questions about the system, and how to teach it

```
tellme how much ram do i have left   You have 219 MB of memory free.
tellme                               keeps asking; an empty line ends
tellme -v ...                        also shows the closest known questions
```

People write the answers, in [`models/ask/facts.txt`](../models/ask/facts.txt).
The model only decides which answer a question is about, and `tellme` fills in
the live numbers.  It can pick the wrong answer, but it cannot invent a number.
For anything else about the system it looks through `/proc`, as below.  When that
has nothing either, it says it is not sure and offers up to three questions it
does know.

## Questions nobody taught it

```
tellme what is the mtu

Nobody taught me that, but /proc/netif says:
MTU is the biggest chunk of data it will send in one piece.
NAME    FLAGS  MTU     IP              NETMASK
eth0    UP      1500  10.0.2.15       255.255.255.0
lo0     UP      1500  127.0.0.1       255.0.0.0
```

Every `/proc` file starts with an explanation in plain language.  `tellme` finds
the file with most of the question's words, then shows the part of the
explanation and the rows that have them.  Everything after the first line is
copied from that file.

It searches when no taught answer is close enough, and also when the question has
a word that `/proc` lists or explains and that is in no taught question.  So a new
`/proc` file, or a new name in one, is found without teaching.

This matches words, not meaning, and shows the rows rather than answering yes or
no.  [`models/ask/proc-words.txt`](../models/ask/proc-words.txt) lists other names
for what is in `/proc`, so `what is the congestion window` finds `cwnd`, and the
answer says that it looked for that.  A line there is a group of phrases with the
same meaning.  Adding one needs a new build but no training.

## Teach it for good

Edit [`models/ask/facts.txt`](../models/ask/facts.txt), for example in the
browser on GitHub, and commit:

```
= You have $free_mb MB of memory free.
how much memory is free
how much ram do i have left
```

The `=` line is the answer.  Below it is one way to ask per line; about 15 of
them, worded as differently as possible, work well.  The start of the file
lists the live values such as `$free_mb`.  A line starting with `?` below an answer
limits it to questions that have one of the words on it.  The answer "I am a small
language model" has one, so that it is never given to a question about something
else.  `same-words.txt` next to it lists
words that mean the same, everyday ones and those people in tech use, such as
`dir` for a folder or `daemon` for a service.  It helps only with subjects that
`facts.txt` has questions about; words for things in `/proc` go to
`proc-words.txt`.

CI then trains a new model, tests it and publishes a new phone version, which
you install as in [`PHONE.md`](PHONE.md).

## Teach it on the spot

```
teach what do zebras like = Zebras like jazz.
teach                                asks for the question and the answer
teach -l                             lists what was taught, ready for facts.txt
```

This works at once but is weaker, because the model itself does not change: the
same words always match, other wordings only sometimes.  It keeps up to 60
answers in `/home/taught`, which on a phone is gone after a restart.  Teaching
the same question again replaces its answer; `rm /home/taught` forgets all.

## How well it works

Two sets of questions by a writer who had not seen `facts.txt`, `same-words.txt`
or `proc-words.txt`, asked on kappara itself:

| | right | wrong | not sure | quoted `/proc` |
|---|---|---|---|---|
| 80 about the design of the system, half of them typed badly | 53 | 7 | 17 | 3 |
| 145 about everything else it was taught, in tech talk | 83 | 8 | 45 | 9 |

When it is not sure it offers up to three questions it does know.  The search
through `/proc` was tried with two more sets that nobody had taught it.  Of 38, it
did what it should with 34, including all 8 about other things, where it must not
show anything.  Of 25 by the other writer it found 15.

`tools/train-ask.py --check models/ask/facts.txt` measures the model alone, while
you change the training: it hides a quarter of the questions, trains on the rest
and asks the hidden ones.  Over two different quarters, 388 questions, the right
answer was the closest for 64% and among the closest three for 78%; shared words
without the model find 53%.  More answers make this harder: it was 72% with 36
answers instead of 46.

## How it works

`tools/train-ask.py` starts from the story model (`models/stories15m`).  The
state of the model, averaged over the tokens of a question, is a list of 288
numbers.  Training turns the lists of questions with the same answer in the same
direction, and the others away.  While training, it swaps in words from
`same-words.txt`, adds phrases like "can you tell me", and makes some typos.

`cmd/tellme.c` runs the question through the trained layers and compares its list
with that of every known question.  It adds the share of words they have in
common, where rare words count more, and takes the best.

Before that it repairs typing mistakes: a word of four letters or more that is in
no question and not in the word lists becomes the closest one that is, if at most
two letters differ (one in words of up to six), and it says so: `(reading schules
as schedules)`.  A word that stays unknown may be the one that matters, as in "fix
nginx", so each one lowers the closeness by 0.2.

`cmd/look.h` searches `/proc`.  A word counts for more the fewer files have it,
and more as a file's name, in its live data or where it is explained ("MTU is
...") than elsewhere in the explanation.  Names such as `uart_rx` or `10.0.2.2`
must match whole.  At least half of the question has to be found, by that count.

Only the layers are trained.  They are 6 MB in `models/ask/model.ask`; the
other 9 MB, the embedding, is shared with `story`.  `make` copies
`model.ask` when it was made from the current `facts.txt` and `same-words.txt`
and trains otherwise, which takes some minutes and needs
`pip install numpy jax`.  To store a newly trained model in the repo:

```
cp build/model.ask models/ask/model.ask
```
