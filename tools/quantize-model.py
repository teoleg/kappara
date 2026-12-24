#!/usr/bin/env python3
"""Convert a llama2.c checkpoint to the 1-byte-weight file `story` reads.

  quantize-model.py stories15M.bin model.q8        (needs numpy)

Layout, little endian:
  int32 magic "KKQ8", dim, hidden, layers, heads, kv_heads, vocab, seq
  float rms_att[layers][dim], rms_ffn[layers][dim], rms_final[dim]
  the token embedding, then per layer: q k v o w1 w2 w3
Each matrix is one float scale per row and then its weights as int8, stored
[column / 4][row][4]: the order in which the SDOT instruction, which adds up
4 products per row, wants them.  weight = scale[row] * int8.
"""
import sys
import numpy as np


def main(src, dst):
    raw = open(src, "rb").read()
    dim, hidden, layers, heads, kv_heads, vocab, seq = map(int, np.frombuffer(raw, "<i4", 7))
    if vocab < 0:
        sys.exit("models with a separate output matrix are not supported")
    f, at = np.frombuffer(raw, "<f4", offset=28), 0

    def take(*shape):
        nonlocal at
        n = int(np.prod(shape))
        at += n
        return f[at - n:at].reshape(shape)

    kv = dim // heads * kv_heads
    embed, rms_att = take(vocab, dim), take(layers, dim)
    q, k, v = take(layers, dim, dim), take(layers, kv, dim), take(layers, kv, dim)
    o, rms_ffn = take(layers, dim, dim), take(layers, dim)
    w1, w2, w3 = take(layers, hidden, dim), take(layers, dim, hidden), take(layers, hidden, dim)
    rms_final = take(dim)

    with open(dst, "wb") as out:
        out.write(b"KKQ8" + np.array([dim, hidden, layers, heads, kv_heads, vocab, seq], "<i4").tobytes())
        for a in (rms_att, rms_ffn, rms_final):
            out.write(a.astype("<f4").tobytes())

        def matrix(w):
            rows, cols = w.shape
            assert rows % 4 == 0 and cols % 4 == 0
            scale = np.abs(w).max(1) / 127
            scale[scale == 0] = 1
            b = np.clip(np.rint(w / scale[:, None]), -127, 127).astype("i1")
            out.write(scale.astype("<f4").tobytes())
            out.write(b.reshape(rows, cols // 4, 4).transpose(1, 0, 2).tobytes())

        matrix(embed)
        for i in range(layers):
            for w in (q, k, v, o, w1, w2, w3):
                matrix(w[i])


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
