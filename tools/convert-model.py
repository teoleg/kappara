#!/usr/bin/env python3
"""Turn a Llama-style model into the file that kappara maps at /dev/model.

    convert-model.py DIRECTORY IMPORTANCE OUT

DIRECTORY has config.json, tokenizer.json and model.safetensors.  IMPORTANCE comes
from calibrate-model.py.

Weights get 4 bits.  32 neighbours in a row share a scale of 1 byte, and a row has
one float for all its scales.  cmd/bigmodel.h explains the order they are stored
in and is the only reader; uts/os/io/modeldev.c checks the first 32 bytes.
"""
import json, math, multiprocessing, struct, sys, zlib
import numpy as np

ROWS, GROUP, BLOCK = 256, 32, 128       # rows and columns of a block, columns per scale
TRY = np.linspace(6.2, 12.5, 10, dtype=np.float32)      # largest weight / scale


def tensors(path):
    f = open(path, "rb")
    n = struct.unpack("<Q", f.read(8))[0]
    head = json.loads(f.read(n))
    data = np.memmap(path, np.uint8, "r", 8 + n)

    def get(name, rows=slice(None)):
        t = head[name]
        raw = data[slice(*t["data_offsets"])].reshape(t["shape"][0], -1)[rows].reshape(-1)
        if t["dtype"] == "BF16":        # the upper half of a float32
            a = (raw.view("<u2").astype(np.uint32) << 16).view(np.float32)
        else:
            a = raw.view({"F16": "<f2", "F32": "<f4"}[t["dtype"]]).astype(np.float32)
        return a.reshape(-1, *t["shape"][1:])
    return get


def quantize(w, use):
    """4-bit values 0..15 (8 is zero), a byte per 32 of them, a float per row.

    use says how strongly each column is used.  For each group try some scales, improve
    each by least squares, and keep the one with the smallest weighted error.
    """
    rows, cols = w.shape
    g = w.reshape(rows, cols // GROUP, GROUP)
    use = use.reshape(1, cols // GROUP, GROUP)
    top = np.maximum(np.abs(g).max(2), 1e-12)
    best, scale = np.full(top.shape, np.inf, np.float32), top / 8
    for f in TRY:
        s = top / f
        for _ in range(2):
            q = np.clip(np.rint(g / s[:, :, None]), -8, 7)
            uq = use * q
            s = np.maximum((uq * g).sum(2) / np.maximum((uq * q).sum(2), 1e-20), 1e-12)
        q = np.clip(np.rint(g / s[:, :, None]), -8, 7)
        err = (use * (q * s[:, :, None] - g) ** 2).sum(2)
        scale = np.where(err < best, s, scale)
        best = np.minimum(err, best)
    row = scale.max(1) / 255
    k = np.clip(np.rint(scale / row[:, None]), 1, 255)
    q = np.clip(np.rint(g / (k * row[:, None])[:, :, None]), -8, 7)
    return (q + 8).astype(np.uint8).reshape(rows, cols), k.astype(np.uint8), row


def pack_rows(job):
    """256 rows: their scales, and their blocks as cmd/bigmodel.h explains."""
    path, name, r, use = job
    w = tensors(path)(name, slice(r, r + ROWS))
    cols = w.shape[1]
    assert w.shape[0] == ROWS and cols % BLOCK == 0
    q, k, s = quantize(w, use)
    k = k.reshape(ROWS, cols // BLOCK, 4).transpose(1, 0, 2).reshape(-1, 4 * ROWS)
    q = q.reshape(ROWS, cols // 8, 2, 4)                # low and high half of 4 bytes
    b = (q[:, :, 0] | q[:, :, 1] << 4).transpose(1, 0, 2).reshape(-1, 16 * 4 * ROWS)
    return s.astype("<f4").tobytes(), np.concatenate([k, b], 1).tobytes()


def tokens(path, vocab):
    """The text of each token, and for each pair that may be joined its rank."""
    t = json.load(open(path))
    m = t["model"]
    # GPT-2 writes the bytes that cannot be printed as letters from U+0100 on.
    plain = [*range(33, 127), *range(161, 173), *range(174, 256)]
    byte = {chr(b): b for b in plain}
    byte.update({chr(256 + i): b for i, b in enumerate(sorted(set(range(256)) - set(plain)))})
    text = [b""] * vocab
    special = {a["id"]: a["content"].encode() for a in t["added_tokens"]}
    for s, i in m["vocab"].items():
        text[i] = special.get(i) or bytes(byte[c] for c in s)
    at = np.cumsum([0] + [len(s) for s in text]).astype("<u4")
    pairs = []
    for rank, p in enumerate(m["merges"]):
        a, b = p.split(" ") if isinstance(p, str) else p
        pairs.append((m["vocab"][a], m["vocab"][b], rank, m["vocab"][a + b]))
    pairs = np.array(sorted(pairs), "<u4")
    return at, b"".join(text), pairs


def main():
    src, importance, out = sys.argv[1:]
    c = json.load(open(src + "/config.json"))
    path = src + "/model.safetensors"
    get = tensors(path)
    dim, ffn, layers, vocab = (c[k] for k in ("hidden_size", "intermediate_size",
                                              "num_hidden_layers", "vocab_size"))
    assert c["num_attention_heads"] == c["num_key_value_heads"] and c["tie_word_embeddings"]
    use = np.fromfile(importance, np.uint8).astype(np.float32)
    use = 2 ** ((use - 128) / 16) + 0.01
    assert len(use) == layers * (3 * dim + ffn) + dim
    at, text, pairs = tokens(src + "/tokenizer.json", vocab)
    f = open(out, "wb")
    f.write(bytes(4096))

    def put(data):
        f.write(data + bytes(-len(data) % 256))         # a vector is 256 bytes

    def put_floats(name):
        put(get(name).astype("<f4").tobytes())

    def put_matrix(name, rows, use):
        parts = pool.map(pack_rows, [(path, name, r, use) for r in range(0, rows, ROWS)], 1)
        put(b"".join(p[0] for p in parts) + b"".join(p[1] for p in parts))

    pool = multiprocessing.Pool()
    put(at.tobytes())
    put(text)
    put(pairs.tobytes())
    put_floats("model.norm.weight")
    put_matrix("model.embed_tokens.weight", vocab, use[-dim:])
    for i in range(layers):
        p = f"model.layers.{i}."
        u = use[i * (3 * dim + ffn):]
        put_floats(p + "input_layernorm.weight")
        put_floats(p + "post_attention_layernorm.weight")
        for name in "qkv":
            put_matrix(p + f"self_attn.{name}_proj.weight", dim, u[:dim])
        put_matrix(p + "self_attn.o_proj.weight", dim, u[dim:2 * dim])
        put_matrix(p + "mlp.gate_proj.weight", ffn, u[2 * dim:3 * dim])
        put_matrix(p + "mlp.up_proj.weight", ffn, u[2 * dim:3 * dim])
        put_matrix(p + "mlp.down_proj.weight", dim, u[3 * dim:3 * dim + ffn])
        print(f"layer {i + 1} of {layers}", flush=True)
    f.write(bytes(-f.tell() % 4096))
    size = f.tell()
    shape = struct.pack("<7IfI", dim, ffn, layers, c["num_attention_heads"], vocab,
                        len(pairs), len(text), math.log(c["rope_theta"]), 0)
    # What the kernel checks: magic, size, checksum of these 36 bytes.
    first = struct.pack("<8sQII", b"KAPMODEL", size, zlib.crc32(shape), 0)
    f.seek(0)
    f.write(first + struct.pack("<II", zlib.crc32(first), 0) + shape)
    f.close()
    print(f"{out}: {size / 1e6:.0f} MB")


if __name__ == "__main__":
    main()
