# The language model, measured

How good are the answers of the language model that runs on kappara, and what did it cost to make
the model fit a phone?  This page has what was measured: the answers of `tellme` to 50 questions,
what rounding the weights to 4 bits changed, the speed, and that every machine computes the same
numbers.  The public benchmarks near the end are those of the model before.

## The answers of tellme to 50 questions

`tools/tellme-questions.txt` has 50 questions about kappara, typed as a person types them on a
phone: short, some with spelling mistakes.  `tools/ask-questions.py` types each one into kappara in
`build/emu` and keeps what came back.  This is the run of December 26, 2026, with the published
model file.  All 50 went to the model: none had a taught answer.

| What `tellme` did | Questions |
|---|---|
| The model wrote the answer | 31 |
| The model wrote the answer, and the check stopped one of its sentences | 4 |
| The check stopped the model's first sentence: the text that was found is shown as it is | 2 |
| The model said that the notes do not answer the question: the text is shown as it is | 13 |

The 35 answers of the model, read beside the notes and the source code:

| Grade | Answers | What it means |
|---|---|---|
| Right | 22 | a person can act on it, and nothing in it is wrong |
| Partly | 10 | the main point is right, and something needed is missing or a detail is wrong |
| No use | 2 | nothing in it is wrong, and it does not answer the question |
| False | 1 | the main point is wrong |

The false one: asked for the command of `ked` that deletes a line, the model said `dd`.  That is
the command of `vi`; in `ked` it is `d`.  The manual page of `ked` says how to add lines, to save
and to quit, and not how to delete a line, so the notes did not hold the answer.

**Who graded.**  One reader did: the assistant that also helped to write what the model is told.
And these 50 questions are the ones that wording was tried on.  So the numbers show where `tellme`
stands.  They are not an exam on questions it has never seen.

### What the two checks did

`tellme` wants the model to say only what the notes hold ([`TELLME.md`](TELLME.md)).  Two checks are
there for that.  This run shows what each of them kept away and what it cost.

**The question before the answer.**  When the search is not sure of its texts, `tellme` first asks
the model whether the notes answer the question.  That was so for 27 of the 50, and the model said
no 13 times.  Readers had judged the notes of these questions on an earlier run: for 10 of the 13 they
hold the answer, for 3 a part of it.  In an earlier run the model was made to answer these 13 all the same: 3 answers
were right, 6 partly right, 2 of no use and 2 false.  So this check kept 2 false answers away, and
9 that were right or partly right.

**The check of each sentence.**  A sentence with a word, a name or a number that is in no note is
not shown, and nothing after it.  It stopped 6 sentences.  Each time the notes did have the word,
written another way:

| The model wrote | The notes have |
|---|---|
| `file\_ops` | `file_ops` |
| memory-mapped I/O | MMIO |
| about 30 times smaller | ~30x smaller |
| process ID (two sentences) | number (pid) |
| Architecture Decision Records | architecture decision record |

All 6 sentences were true, and 5 of them answered the question.  The check stopped no false sentence
in this run, and the one false answer passed it.

### A false answer that both checks let through
<!-- tellme: history -->

It was not one of the 50.  With version 0.15 on the phone the owner asked `tellme how to develop app
for kapara` and read: "You can develop an app for kappara by creating a language model file that
resides beside kappara, which the phone's chip computes directly."  That is false.

The manual had no page about writing a program.  The search found the pages about the iPhone app,
which are full of the words "app" and "kappara", and the model made a sentence from their words.
Neither check stopped it.  A page about the app still has a closeness of 0.75 to this question, above
the 0.63 at which `tellme` takes the search as sure and does not ask the model first.  And the check of
each sentence looks for numbers, names, options and quoted words that are in no note; the false
sentence has none.

`man develop` and [`DEVELOP.md`](DEVELOP.md) are there now, and the same question gets its answer from
them, with a closeness of 0.91.  What stays: when no page answers a question, a page that shares its
words can be close enough, and then the model writes.

### The search

Whether the notes hold the answer was judged by readers, with the source code beside them, on an
earlier run: for 40 of the 50 questions they do, for 8 a part of it, for 2 not.  For 41 of the 50
the notes are the same today.

### What the model is told

What the model is told is in `cmd/rules.h`.  The first wording and the one that is there now were
tried on the same 50 questions with the same notes and an earlier conversion of the model, and the
model had to answer every question:

| | Right | Partly | No use | False | No answer shown |
|---|---|---|---|---|---|
| The first wording | 24 | 15 | 4 | 5 | 2 |
| The wording now | 33 | 11 | 3 | 3 | 0 |

In the second row only the answers that had changed were graded again, by one reader.

### Time

The PC has 4 CPUs.  It read 36,025 tokens at 249 a second and wrote 1,848 at 24.1.  A question took
between 1.5 and 10 seconds, 4.7 on average.  The notes with the question are 720 tokens on average.

## What 4 bits cost

Google's file has 16 bits for each weight, and kappara's has 4
([`models/gemma4/README.md`](../models/gemma4/README.md)).  The original's scores were computed
without any rounding, and those of kappara's file by `cmd/bigmodel.h`, for the same texts: 12
questions with their notes and the answer of the model, which are 678 places where a next token is
chosen, and 12 questions whether the notes hold the answer.

| | |
|---|---|
| Places where both find the same token the most likely | 88.2 % of 678 |
| Yes/no questions with the other answer | 0 of 12 |

So in 12 places of 100 kappara's file would choose another next token than the original, each
place taken alone, with the original's words before it.  Whether an answer says something else
because of that was not measured.

## Speed

Reading is what happens to the question and the notes.  Writing is the answer, one token after the
other.  The two ways are in
[`ARCHITECTURE.md`](ARCHITECTURE.md#the-language-model-in-the-system).

| Where | Reads, tokens a second | Writes, tokens a second |
|---|---|---|
| A PC with 4 CPUs, the model alone: `make model-check` | 269 | 25.6 |
| The same PC, kappara in `build/emu`, the machine computes (way B): the 50 questions | 249 | 24.1 |
| The same PC, kappara in QEMU computes (way A): `make smoke-big` | 4.8 | 0.85 |
| GitHub's PC, the model alone | 291 | 29.5 |
| GitHub's PC, kappara in QEMU computes (way A) | 3.9 | 0.7 |
| The owner's iPhone, in the app version 0.15 (way B): the model line of the app after two answers | 277 and 284 | 23 and 24 |

## The same numbers on every machine

An answer that is wrong on the phone can be looked at on a PC, because both compute exactly the
same.  The innermost loops are written four times, for SVE2, for ARM chips with NEON, for a PC with
AVX-512 and in plain C, and work with whole numbers.  `make check-loops` compares them.
`make model-check` compares a checksum of all scores after 133 tokens with the one in the
`Makefile`.  `make smoke-big` sends the same request to `modeld` in kappara in QEMU and to
`build/serve-model` on the PC, and compares each of the 24 scores.  For the rest `SAME_MATHS` in the
`Makefile` keeps the compilers from rounding `a * b + c` once on one machine and twice on the
other.  Before that, a last digit that differed grew through the rounding to 8 bits: scores were
0.2 apart in the middle and 1.0 at most, and 1 of 40 questions of a benchmark got another result.

## The model before in public benchmarks
<!-- tellme: history -->

Public benchmarks ask every model the same thousands of questions, so their scores can be
compared.  **These are the scores of the model before, SmolLM2-1.7B.**  Since ADR-0014 the model
is Gemma 4 E2B, and the benchmarks have not been taken again with it.

December 2026, all questions of five benchmarks, without examples in the prompt.  "By length" divides the
score of an answer by its length, so that short answers have no advantage; the usual score of each
benchmark is in bold.

| Benchmark | Questions | Right | Right, by length | Guessing |
|---|---|---|---|---|
| ARC-Easy, science at school | 2376 | 70.0 % | **64.3 %** | 25 % |
| ARC-Challenge, the harder ones | 1172 | 41.5 % | **44.9 %** | 25 % |
| OpenBookQA, facts and what follows | 500 | 31.2 % | **44.0 %** | 25 % |
| WinoGrande, who is "it" in a sentence | 1267 | **66.5 %** | | 50 % |
| PIQA, everyday things | 1838 | **74.9 %** | 75.6 % | 50 % |

**kappara gave the same.**  It took the first 40 questions of ARC-Easy itself, in QEMU: all 160 scores
were the same as on the PC.

**Making that model smaller did not cost anything we could measure.**  The original, 16 bits a number and
3.4 GB, against ours with 4 bits and 0.9 GB, on the same first 400 questions, by length:

| | Original | Ours | Only the original right | Only ours right |
|---|---|---|---|---|
| ARC-Easy | 63.3 % | 66.8 % | 11 | 25 |
| ARC-Challenge | 42.0 % | 42.5 % | 16 | 18 |
| OpenBookQA | 48.8 % | 47.0 % | 21 | 14 |
| together | 51.3 % | 52.1 % | 48 | 57 |

A difference this small is chance, in either direction.

**Compared with others of its size** it was where its makers say.  Their numbers, for ARC the average of
both parts.  They may have asked in another way, so a few points mean nothing:

| | Ours | SmolLM2 1.7B | Qwen2.5 1.5B | Llama 3.2 1B |
|---|---|---|---|---|
| ARC | 54.6 | 51.7 | 46.2 | 41.6 |
| PIQA | 74.9 | 74.4 | 73.2 | 72.3 |

These benchmarks test general knowledge, not whether `tellme` finds the right page of the manual.

## How a public benchmark is taken

The benchmark program is [lm-evaluation-harness](https://github.com/EleutherAI/lm-evaluation-harness)
0.4.13.  It runs on another machine and asks over the network.  For a question with
four answers it sends the question four times, each time with another answer, and asks
how likely the model finds that text.  The most likely answer counts as the model's.

| | |
|---|---|
| `modeld` (`cmd/modeld.c`) | the server on kappara, TCP port 8080.  Only in the image with the big model |
| `build/serve-model` (`tools/serve-model.c`) | the same on a PC, port 8099 below |
| `cmd/completions.h` | what both share: HTTP, JSON, and the scores |
| `cmd/bigmodel.h` | the network itself, the same file as in `tellme` |
| `tools/test-modeld.py` | tests either server |
| `tools/run-benchmark.py` | starts the harness |

The server knows `POST /v1/completions`, with a prompt as text or as tokens, `echo`, `logprobs`,
`max_tokens` and `stop`, and `GET /v1/models`.  A text can have 1024 tokens, with the token
`<bos>` that every text starts with for this model: the server puts it in front when the prompt does
not have it, and leaves it out of what it sends back.  There is
no password: whoever reaches the port can use it, and nothing starts `modeld` by itself.

In QEMU on a PC kappara reads about four tokens a second, so a whole benchmark would take it
days.  The PC server runs the same source code, without the emulator, about 50
times as fast.  So the PC takes the whole benchmark, and kappara a part of it.  When the
two agree on that part, the PC's score is kappara's.

`tools/run-benchmark.py` sorts the requests by their text.  The server keeps what it read for the
request before and reads only what is new, so it reads each question once and not four
times.  The scores stay the same: the largest difference was 0 in 20 questions.

## Doing it

The 50 questions, with the model file in `build/` (`make fetch-model`):

```
make build/emu
python3 tools/ask-questions.py build/emu build/kernel.img build/gemma4.model tools/tellme-questions.txt out.json
```

A public benchmark:

```
python3 -m venv v && v/bin/pip install 'lm-eval[api]==0.4.13' transformers
make build/serve-model fetch-model
build/serve-model build/gemma4.model 8099 &
v/bin/python3 tools/run-benchmark.py http://127.0.0.1:8099 google/gemma-4-E2B-it arc_easy out
```

For kappara boot `build/kappara-big.elf` as `make smoke-big` does, with port 8080
forwarded, type `modeld`, and give that port.  A last argument such as `40` takes only the first 40
questions.
