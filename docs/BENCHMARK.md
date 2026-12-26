# The big model in public benchmarks

How good is the language model that runs on kappara, compared with others?  Public
benchmarks ask every model the same thousands of questions, so their scores can be
compared.  This page says how kappara takes them.

## Results

**These are the scores of the model before, SmolLM2-1.7B.**  Since ADR-0014 the model is Gemma 4 E2B,
and the benchmarks have not been taken again with it.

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

**kappara gives the same.**  It took the first 40 questions of ARC-Easy itself, in QEMU: all 160 scores
are the same as on the PC.

**Making the model smaller did not cost anything we can measure.**  The original, 16 bits a number and
3.4 GB, against ours with 4 bits and 0.9 GB, on the same first 400 questions, by length:

| | Original | Ours | Only the original right | Only ours right |
|---|---|---|---|---|
| ARC-Easy | 63.3 % | 66.8 % | 11 | 25 |
| ARC-Challenge | 42.0 % | 42.5 % | 16 | 18 |
| OpenBookQA | 48.8 % | 47.0 % | 21 | 14 |
| together | 51.3 % | 52.1 % | 48 | 57 |

A difference this small is chance, in either direction.

**Compared with others of its size** it is where its makers say.  Their numbers, for ARC the average of
both parts.  They may have asked in another way, so a few points mean nothing:

| | Ours | SmolLM2 1.7B | Qwen2.5 1.5B | Llama 3.2 1B |
|---|---|---|---|---|
| ARC | 54.6 | 51.7 | 46.2 | 41.6 |
| PIQA | 74.9 | 74.4 | 73.2 | 72.3 |

These benchmarks test general knowledge, not whether `tellme` finds the right page of the manual.

## How it works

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

In QEMU on a PC kappara reads about two tokens a second, so a whole benchmark would take it
days.  The PC server runs the same source code, without the emulator, about 25
times as fast.  So the PC takes the whole benchmark, and kappara a part of it.  When the
two agree on that part, the PC's score is kappara's.

Both must calculate exactly the same.  The innermost loops are written three times, for SVE, for
ARM chips with NEON and for the PC, and work with whole numbers.  `make check-loops` compares them, and
`make model-check` compares all scores after 133 tokens with those of other machines.  For the rest `SAME_MATHS` in the `Makefile` keeps the
compilers from rounding `a * b + c` once on one machine and twice on the other.  Before
that, a last digit that differed grew through the rounding to 8 bits: scores were 0.2 apart
in the middle and 1.0 at most, and 1 of 40 questions got another result.

`tools/run-benchmark.py` sorts the requests by their text.  The server keeps what it read for the
request before and reads only what is new, so it reads each question once and not four
times.  The scores stay the same: the largest difference was 0 in 20 questions.

## Doing it

```
python3 -m venv v && v/bin/pip install 'lm-eval[api]==0.4.13' transformers
make build/serve-model fetch-model
build/serve-model build/gemma4.model 8099 &
v/bin/python3 tools/run-benchmark.py http://127.0.0.1:8099 google/gemma-4-E2B-it arc_easy out
```

For kappara boot `build/kappara-big.elf` as `make smoke-big` does, with port 8080
forwarded, type `modeld`, and give that port.  A last argument such as `40` takes only the first 40
questions.
