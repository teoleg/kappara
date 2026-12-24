#!/usr/bin/env python3
"""Convert all-MiniLM-L6-v2 to the 1-byte-weight file cmd/meaning.h reads.

  convert-minilm.py model.safetensors vocab.txt model.q8        (needs numpy)

Layout, little endian:
  int32 magic "KKM1", dim, hidden, layers, heads, vocab, positions, text bytes
  float position[positions][dim]       (the embedding of the text type added in)
  float norm scale[dim], shift[dim]    for the embedding
  per layer: norm scale, shift after attention; the same after feed-forward;
             then per matrix q k v o w1 w2: float shift[rows], and the matrix
  float scale[vocab], int8 embedding[vocab][dim]
  uint16 rank[vocab]: the smaller, the more common the word is in English
  the tokens in the order of strcmp(), each with a NUL at the end
A matrix is one float scale per row and then its weights as int8, stored
[column / 4][row][4]: the order in which the SDOT instruction, which adds up
4 products per row, wants them.  weight = scale[row] * int8.
Tokens that cannot come up
in small ASCII letters are left out, which saves a quarter of the file.
"""
import json
import sys
import numpy as np

POSITIONS = 128


def main(src, vocab_txt, dst):
    raw = open(src, "rb").read()
    n = int.from_bytes(raw[:8], "little")
    head = json.loads(raw[8:8 + n])

    def get(name):
        t = head[name]
        assert t["dtype"] == "F32", t["dtype"]
        a, b = t["data_offsets"]
        return np.frombuffer(raw[8 + n + a:8 + n + b], "<f4").reshape(t["shape"])

    tokens = open(vocab_txt, encoding="utf-8").read().split("\n")
    if tokens[-1] == "":
        tokens.pop()
    keep = [i for i, t in enumerate(tokens)
            if t in ("[UNK]", "[CLS]", "[SEP]") or (t.isascii() and "[unused" not in t and t not in ("[PAD]", "[MASK]"))]
    keep.sort(key=lambda i: tokens[i].encode())
    while len(keep) % 4:
        keep.pop()
    text = b"".join(tokens[i].encode() + b"\0" for i in keep)

    embed = get("embeddings.word_embeddings.weight")[keep]
    place = get("embeddings.position_embeddings.weight")[:POSITIONS] + get("embeddings.token_type_embeddings.weight")[0]
    dim = embed.shape[1]
    layers = 1 + max(int(k.split(".")[2]) for k in head if k.startswith("encoder.layer."))
    hidden = get("encoder.layer.0.intermediate.dense.weight").shape[0]

    def one_byte(w):
        scale = np.abs(w).max(1) / 127
        scale[scale == 0] = 1
        return scale.astype("<f4").tobytes(), np.clip(np.rint(w / scale[:, None]), -127, 127).astype("i1")

    with open(dst, "wb") as out:
        def norm(name):
            out.write(get(name + ".weight").tobytes() + get(name + ".bias").tobytes())

        out.write(b"KKM1" + np.array([dim, hidden, layers, dim // 32, len(keep), POSITIONS, len(text)], "<i4").tobytes())
        out.write(place.astype("<f4").tobytes())
        norm("embeddings.LayerNorm")
        for i in range(layers):
            at = f"encoder.layer.{i}."
            norm(at + "attention.output.LayerNorm")
            norm(at + "output.LayerNorm")
            for name in ("attention.self.query", "attention.self.key", "attention.self.value",
                         "attention.output.dense", "intermediate.dense", "output.dense"):
                out.write(get(at + name + ".bias").tobytes())
                scale, b = one_byte(get(at + name + ".weight"))
                rows, cols = b.shape
                assert rows % 4 == 0 and cols % 4 == 0
                out.write(scale + b.reshape(rows, cols // 4, 4).transpose(1, 0, 2).tobytes())
        scale, b = one_byte(embed)
        out.write(scale + b.tobytes())
        out.write(np.array(keep, "<u2").tobytes())
        out.write(text)
    print(f"{len(keep)} of {len(tokens)} tokens kept")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    main(*sys.argv[1:])
