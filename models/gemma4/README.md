# Gemma 4 E2B

The model that writes the answers of `tellme` in the iPhone app ([`docs/TELLME.md`](../../docs/TELLME.md),
ADR-0014).  Google made it.  It comes from Hugging Face:
<https://huggingface.co/google/gemma-4-E2B-it>, revision `4adf1574`, under the Apache License 2.0
(`LICENSE`).

The weights are not here (ADR-0005).  `make model` downloads the original, 10 GB, checks its
sha256 (`tools/get-model.sh`) and converts it (`tools/convert-model.py`).  That needs NumPy 2.5.5,
16 GB of memory and about an hour and a half on 4 CPUs.  CI does it when `release` changes, and
publishes the file in two parts, because GitHub takes 2 GB for a file.  `make fetch-model` takes
those two instead: 3 GB.

| File | |
|------|--|
| `calibration` | 58 texts as token numbers, one text on a line.  They are 46 questions about kappara as the model gets them: with the notes that `tellme` found, and with the answer that the model itself gave; and 12 of them once more as the question whether the notes answer it.  The converter looks at what the model computes for these texts |
| `sha256` | of the two published parts.  The app has the same two (`tools/test-app.sh` compares them) |
| `release` | CI makes the model, tests it and publishes it, with the bundle for UTM, when this number changes |

What the converter changes:

- **Each weight takes 4 bits instead of 16**, with one scale for each row of a matrix.  The small
  matrices for keys, values and what a layer is told about a token keep 8 bits.  Rounding each weight
  to the nearest number made the model pick another next word than the original 19 times in 100.
  So a row is rounded one weight after the other, and the weights that follow take over the error, as
  far as their inputs move together in the calibration texts.  That leaves 12 in 100
  ([`docs/BENCHMARK.md`](../../docs/BENCHMARK.md)).
- **The weights are in the order in which they are read**, 16 rows at a time, so that the processor
  reads the memory from the first byte to the last.
- **The inputs of a multiplication are bytes.**  Inputs that are usually large are divided by a power
  of two first, and the columns are sorted by that power.
- **The table is apart.**  Gemma keeps, for each of its 262,144 tokens, what each of the 35 layers is
  told about it: 2.3 billion numbers, of which an answer needs a few hundred rows.  They are the second
  part of the file, at 5 bits a number, and are read from storage row by row.  The first part, all that
  has to be in memory, is 1.2 GB.

**The same file on every x86 PC.**  Which number a weight is rounded to depends on the last bits of
sums of fractions, and those depend on the processor.  So the converter starts itself with one kind
of loops for NumPy and OpenBLAS, with four threads, and computes exp, tanh, sin and cos itself.
It also tells OpenBLAS a size of the processor's cache (`OPENBLAS_L2_SIZE`).  Left to look for
itself, OpenBLAS cuts its sums into other pieces on an AMD processor with AVX-512 and 1 MB of
cache: that gave other last bits there, and a crash.
`tools/convert-model.py probe` prints fingerprints of what a machine computes, to compare two of them.
A file made another way, such as with another NumPy or on an ARM machine, works as well and has other
sums; `make model-check` says so.
