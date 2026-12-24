# `tellme`: questions about the system, and how to teach it

```
tellme how much ram do i have left   You have 219 MB of memory free.
tellme                               keeps asking; an empty line ends
tellme -v ...                        also shows the closest known questions
```

People write the answers, in [`models/ask/facts.txt`](../models/ask/facts.txt).
The model only decides which answer a question is about, and `tellme` fills in
the live numbers.  It can pick the wrong answer, but it cannot invent a number.
When nothing is close enough it says so and offers up to three questions it
does know.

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
lists the live values such as `$free_mb`.  `same-words.txt` next to it lists
words that mean the same.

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

`tools/train-ask.py --check models/ask/facts.txt` hides a quarter of the
questions, trains on the rest and asks the hidden ones.  Over two different
quarters, 322 questions in all:

| | |
|---|---|
| The right answer was the closest | 71% |
| The right answer was among the closest three | 86% |
| Matching shared words only, no model | 53% |

With the limit below which `tellme` says it is not sure, it answered 64% rightly
and 17% wrongly, and offered suggestions for the other 19%.  The questions were
all written by one author, so expect other numbers for yours.

## How it works

`tools/train-ask.py` starts from the story model (`models/stories15m`).  The
state of the model, averaged over the tokens of a question, is a list of 288
numbers.  Training turns the lists of questions with the same answer in the same
direction, and the others away.  While training, it swaps in words from
`same-words.txt`, adds phrases like "can you tell me", and makes some typos.

`cmd/tellme.c` runs the question through the trained layers and compares its list
with that of every known question.  It adds the share of words they have in
common, where rare words count more, and takes the best.

Only the layers are trained.  They are 6 MB in `models/ask/model.ask`; the
other 9 MB, the embedding, is shared with `story`.  `make` copies
`model.ask` when it was made from the current `facts.txt` and `same-words.txt`
and trains otherwise, which takes some minutes and needs
`pip install numpy jax`.  To store a newly trained model in the repo:

```
cp build/model.ask models/ask/model.ask
```
