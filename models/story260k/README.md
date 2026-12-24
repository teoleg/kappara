# stories260K

The model behind the `story` command.  Andrej Karpathy trained it on the
TinyStories dataset for [llama2.c](https://github.com/karpathy/llama2.c): a
Llama-2 style transformer with 260 thousand weights, stored as 32-bit floats.

| File         | Original name     | sha256 |
|--------------|-------------------|--------|
| `model.bin`  | `stories260K.bin` | `b0a507e7ad0f626624f17112325e66691f9076d622e1d3274d103d00299f2696` |
| `tokens.bin` | `tok512.bin`      | `037cb335abb25d1fa9e8ecae30ed2a3a8ace9302862ebcdc05d51a6bbb10c312` |

Both come unchanged from
<https://huggingface.co/karpathy/tinyllamas/tree/main/stories260K>, which
lists the license as MIT.  `LICENSE` here is the one from llama2.c.

The files are built into the kernel image and show up in `/usr/share/story`.
Shape: 64 components, 5 layers, 8 query and 4 key/value heads, a vocabulary
of 512 tokens, and at most 512 tokens (about 230 words) per story.
