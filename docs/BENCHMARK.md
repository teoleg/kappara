# The language model, measured

How good are the answers of the language model that runs on kappara, and what did it cost to make
the model fit a phone?  This page has what was measured: whether `tellme` finds the right texts for
72 questions and what the model does with them, what rounding the weights to 4 bits changed, the
speed, and that every machine computes the same numbers.  The public benchmarks near the end are
those of the model before.

## tellme and 72 questions

`tools/tellme-questions.txt` has 72 questions, typed as a person types them on a phone: 50 about
kappara, the 16 that the owner typed on the phone, and 6 about other things.  Beside each stands
the page that holds its answer.  A reader judged that, by page and not by piece.
`tools/ask-questions.py` types each question into kappara in `build/emu` with `tellme -v` and
keeps what came back.  How an answer comes to be is in [`TELLME.md`](TELLME.md), and the decision
with the trial before it is [ADR-0028](adr/0028-the-model-indexes-the-texts-itself.md).

This is the run of December 28, 2026, with the published model file and the index of the manual
and the documents, 1121 pieces.  It is history: since ADR-0029 the source code is in the index
too, the model no longer names pieces, a question gets up to twelve of them, and the owner judges
the answers on the phone.

**Does the index find the texts?**  Counted: is a page that holds the answer among the six
nearest pieces?

| Questions | A page with the answer is among the six | ADR-0028 wants at least |
|---|---|---|
| The 50 | 45 | 43 |
| The owner's 16 | 15 | 14 |

**Does the model choose as it should?**  It reads the six pieces and names those that help, or
says that none does.

| Questions | Names a piece | Says that none helps |
|---|---|---|
| 61 with a page that holds the answer among the six | 59 | 2 |
| 6 about kappara without such a page among the six | 4 | 2 |
| 5 that kappara's texts say nothing about | 3 | 2 |

ADR-0028 wants a piece named for at least 55 of 60 in the first row.  For the last row it wants
"none helps" at least 4 times, and the run has 2: **that number is not met.**  The three where
it named a piece: "what is a mutex" (the page `locks`; the answer is right), "what is a hash
table" (a piece of ADR-0028; the answer is right), and "who wrote the first unix" (the page
`kappara`; the answer tells where kappara's ideas come from and not who wrote Unix).

Nobody graded the answers of this run.  The owner asks on the phone and judges them.

**Time.**  The PC has 4 CPUs.  It read 115,351 tokens at 250 a second and wrote 5,313 at
22.8.  A question took 9.7 seconds on average and 12.6 at most.  A question reads
about 1600 tokens: its six pieces are most of that.  The owner's iPhone reads and writes a
little faster than this PC ("Speed" below).

## Before ADR-0028: the old search and 50 questions

Until ADR-0028 code found the texts for a question.  It compared the question with paragraphs by
a second, small model and by the word stems that they shared, and limits of closeness decided
which texts were near enough.  Two checks in code stood between the model and the reader.  All
of that is gone.  This is what was measured then, in the run of December 26, 2026, with the 50
questions:

| What `tellme` did then | Questions |
|---|---|
| The model wrote the answer | 31 |
| The model wrote the answer, and a check stopped one of its sentences | 4 |
| A check stopped the model's first sentence, and the text that was found was shown as it was | 2 |
| The model said that the texts did not answer the question, and the text was shown as it was | 13 |

One reader graded the 35 answers of the model beside the texts and the source code: 22 right, 10
partly right, 2 of no use and 1 false.  The reader was the assistant that also helped to write
what the model was told, and the wording had been tried on these same 50 questions.

- The check of each sentence stopped 6 sentences.  All 6 were true: the texts had the word,
  written another way, such as `file_ops` where the model wrote `file\_ops`.
- The question before the answer, whether the texts hold it, kept 2 false answers away, and 9
  that were right or partly right.
- Neither check stopped a false answer that the owner got on the phone with version 0.15.  Asked
  how to develop an app for kappara, the search found the pages about the iPhone app, which are
  full of the words "app" and "kappara", and the model made a sentence from their words.
  `man develop` and [`DEVELOP.md`](DEVELOP.md) were written after that.
- A question took 4.7 seconds on average on the PC and read 720 tokens.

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

Reading is what happens to the question and its pieces of text.  Writing is the answer, one token after the
other.  The two ways are in
[`ARCHITECTURE.md`](ARCHITECTURE.md#the-language-model-in-the-system).

| Where | Reads, tokens a second | Writes, tokens a second |
|---|---|---|
| A PC with 4 CPUs, the model alone: `make model-check` | 269 | 25.6 |
| The same PC, kappara in `build/emu`, the machine computes (way B): the 72 questions | 250 | 22.8 |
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

**It does not hold for every text.**  The index of kappara's texts was made on a PC and on
GitHub's ARM server on December 28, 2026, from the same 1119 pieces of about 250 tokens each.
1099 entries are the same byte for byte.  20 are not: their scores are up to 3.9 apart, and for 3
of them another token is the most likely.  The cause is not found yet.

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
| `modeld` (`cmd/modeld.c`) | the server on kappara, TCP port 8080.  Only in the image with the model |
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

The 72 questions, with the model file in `build/` (`make fetch-model`), which takes a quarter
of an hour:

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
