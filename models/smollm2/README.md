# SmolLM2-1.7B-Instruct

The model that words the answers of `tellme` in the big version ([`docs/TELLME.md`](../../docs/TELLME.md)).
It comes from Hugging Face:
<https://huggingface.co/HuggingFaceTB/SmolLM2-1.7B-Instruct>, revision `31b70e2e`, under the Apache License
2.0 (`LICENSE`).

The weights are not here (ADR-0005).  `make phone-big` downloads the original, 3.4 GB, checks its
sha256 (`tools/get-model.sh`) and converts it on all CPUs in about 2 minutes.

| File | |
|------|--|
| `importance` | how strongly the model uses each input of its matrices, a byte each, by `tools/calibrate-model.py` from kappara's documents |
| `release` | CI publishes a new big bundle when this number changes |

Changed by the converter: each weight takes 4 bits instead of 16, with a scale of 8 bits for
each 32 of them.  `tools/ask-model.c` then adds what the model remembers after the rules in `cmd/rules.h`.
