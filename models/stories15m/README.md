# stories15M

The model behind the `story` command.  Andrej Karpathy trained it on the
TinyStories dataset for [llama2.c](https://github.com/karpathy/llama2.c): a
Llama-2 style transformer with 15 million weights.

| File         | From | sha256 |
|--------------|------|--------|
| `model.q8`   | `stories15M.bin` through `tools/quantize-model.py` | `6ae431e4a02ef3a918a4b750c42843a3cc341675900db8594153ce27e6c4e238` |
| `tokens.bin` | `tokenizer.bin` in llama2.c, unchanged | `50a52ef822ee9e83de5ce9d0be0a025a773d019437f58b5ff9dcafb063ece361` |

`stories15M.bin` is
<https://huggingface.co/karpathy/tinyllamas/blob/main/stories15M.bin>
(60.8 MB, sha256 `cd590644d963867a2b6e5a1107f51fad663c41d79c149fbecbbb1f95fa81f49a`).
That repository lists the license as MIT.  `LICENSE` here is the one from
llama2.c.

The converter stores each weight in 1 byte instead of 4.  On 1179 tokens of
sampled stories the average loss went from 1.136 to 1.143, and the likeliest
next token stayed the same 97% of the time.

Both files are built into the kernel image and show up in
`/usr/share/story`.  Shape: 288 components, 6 layers, 6 heads, a vocabulary
of 32000 tokens, and at most 256 tokens (about 200 words) per story.
