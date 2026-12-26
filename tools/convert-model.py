#!/usr/bin/env python3
"""convert-model.py FROM CALIBRATION OUT [texts=N] [tokens=N] [check=1]
   convert-model.py probe

Make the file that cmd/bigmodel.h reads from Google's Gemma 4 E2B.  See models/gemma4/README.md.

  FROM         what tools/get-model.sh fetched: config.json, tokenizer.json, model.safetensors
  CALIBRATION  texts as token numbers, one text on a line (models/gemma4/calibration)
  OUT          the model file.  Its layout is described at the top of cmd/bigmodel.h.

Every weight becomes a whole number of 4 bits (8 bits in a few small matrices) times a scale for its
row.  Rounding each weight to the nearest number costs too much (docs/BENCHMARK.md).  So the weights of
a row are rounded one after the other, and those not yet rounded take over the error, as far as the
inputs they are multiplied with move together in the calibration texts (Frantar and others, "GPTQ",
2022).  For that the texts go through Google's weights once, layer by layer; a layer is rounded and
written as soon as its inputs are known.

Which number a weight is rounded to depends on the last bits of sums of fractions, and those depend
on the processor.  So that every x86 PC makes the same file, the program starts itself again with one
kind of loops for NumPy and OpenBLAS, with four threads and one size of the cache, and computes exp,
tanh, sin and cos itself from additions and multiplications.  `probe` prints fingerprints of what this machine computes, to
compare two machines.  texts=N, tokens=N: only the first texts and the records of the first tokens
(to try things out).  check=1: print how much of each multiplication's result is rounding error.

Needs NumPy, 16 GB of memory and about an hour and a half on 4 CPUs.
"""
import hashlib, json, math, os, struct, sys, time, zlib

NUMPY = '2.5.5'         # the published file was made with this one


def same_everywhere():
    """Start again so that NumPy and OpenBLAS compute with the same loops on every x86 PC."""
    if os.environ.get('KAPPARA_SAME') or os.uname().machine != 'x86_64':
        return
    # OPENBLAS_L2_SIZE: on an AMD processor with AVX-512 and a cache of 1 MB, OpenBLAS cuts its sums
    # into other pieces.  That gives other last bits, and its loops for Haswell then write past the
    # end of their buffer.  Told a size, it does not look.
    env = dict(os.environ, KAPPARA_SAME='1', OPENBLAS_CORETYPE='Haswell', OPENBLAS_NUM_THREADS='4',
               OPENBLAS_L2_SIZE='512')
    try:
        from numpy._core import _multiarray_umath as m
        env['NPY_DISABLE_CPU_FEATURES'] = ' '.join(f for f in m.__cpu_dispatch__ if m.__cpu_features__.get(f))
    except (ImportError, AttributeError):
        pass
    os.execve(sys.executable, sys.orig_argv, env)


same_everywhere()
import numpy as np

F = np.float32
MAGIC, VERSION = b'KAPMODEL', 2
FIELDS = ('dim layers own heads head_near head_far ffn_low ffn_high per window vocab turn_far '
          'pairs text chars first_byte record far records told_bits emb_bits cap').split()
RUNS = 12               # classes of columns in one multiplication, at most
SMALL = 8               # bits of the weights for keys, values and what a layer is told
TOLD_BITS, EMB_BITS = 5, 6
DAMP = 0.01
STEP = 16384            # rows that are rounded at a time
# The largest weight of a row becomes one of these numbers; the one with the smallest error wins.
TRY = {4: [7.5, 8.7328, 10.1682, 11.8395, 13.7856, 16.0515, 18.6899, 21.7619, 25.3389, 29.5038, 34.3534, 40.0],
       8: [100.0, 127.0, 160.0, 200.0, 260.0]}


# ---- Google's file ----

class Original:
    """config.json and model.safetensors: tensors of bfloat16, which are the upper halves of floats."""
    def __init__(self, path):
        c = json.load(open(path + '/config.json'))['text_config']
        self.layers, self.dim, self.heads = c['num_hidden_layers'], c['hidden_size'], c['num_attention_heads']
        self.near = [t == 'sliding_attention' for t in c['layer_types']]
        self.window, self.own = c['sliding_window'], c['num_hidden_layers'] - c['num_kv_shared_layers']
        self.per, self.eps, self.cap = c['hidden_size_per_layer_input'], c['rms_norm_eps'], c['final_logit_softcapping']
        r = c['rope_parameters']
        self.base_far, self.base_near = r['full_attention']['rope_theta'], r['sliding_attention']['rope_theta']
        self.turn_far = int(r['full_attention']['partial_rotary_factor'] * c['global_head_dim'] // 2)
        self.file = path + '/model.safetensors'
        with open(self.file, 'rb') as f:
            n = struct.unpack('<Q', f.read(8))[0]
            self.head = json.loads(f.read(n))
        self.at = 8 + n

    def raw(self, name):
        h = self.head['model.language_model.' + name]
        assert h['dtype'] == 'BF16', name
        return np.memmap(self.file, dtype='<u2', mode='r', offset=self.at + h['data_offsets'][0],
                         shape=tuple(h['shape']) or (1,))

    def get(self, name, rows=None):
        r = self.raw(name)
        return (np.asarray(r if rows is None else r[rows]).astype(np.uint32) << 16).view(F)


# ---- The model's arithmetic, the same on every machine ----

def exp(v):
    """e to the power of the floats v."""
    v = np.clip(v, F(-87), F(88))
    k = np.rint(v * F(1.4426950408889634))
    r = (v - k * F(0.693145751953125)) - k * F(1.428606765330187e-06)
    p = F(1 / 5040)
    for c in (1 / 720, 1 / 120, 1 / 24, 1 / 6, 0.5, 1.0, 1.0):
        p = p * r + F(c)
    return np.ldexp(p, k.astype(np.int32))


def tanh(u):
    e = exp(F(-2) * np.abs(u))
    return np.copysign((F(1) - e) / (F(1) + e), u)


def gelu(x):
    return F(0.5) * x * (F(1) + tanh(F(0.7978845608028654) * (x + F(0.044715) * x * x * x)))


def rms(x, w=None, eps=1e-6):
    y = x / np.sqrt((x * x).mean(-1, keepdims=True) + F(eps))
    return y if w is None else y * w


def theta(base, d):
    """How fast each pair of a head turns with the position: base^(-2j/d)."""
    return (1 / np.float64(base) ** (np.arange(0, d, 2) / d)).astype('<f4')


def turn(x, pos, th):
    """Turn the pairs (j, j + d/2) of x [n, heads, d] by the angles pos * th."""
    a = (pos.astype(F)[:, None] * th[None, :]).astype(np.float64)
    k = np.rint(a * 0.6366197723675814)                         # quarter turns
    r = (a - k * 1.5707963267341256) - k * 6.077100506506192e-11
    r2, sn, cs = r * r, 0.0, 0.0
    for i in range(7, -1, -1):
        sn = sn * r2 + (-1) ** i / math.factorial(2 * i + 1)
        cs = cs * r2 + (-1) ** i / math.factorial(2 * i)
    sn = sn * r
    q = k.astype(np.int64) & 3
    sin = np.choose(q, [sn, cs, -sn, -cs]).astype(F)[:, None, :]
    cos = np.choose(q, [cs, -sn, -cs, sn]).astype(F)[:, None, :]
    half = x.shape[-1] // 2
    x0, x1 = x[..., :half], x[..., half:]
    return np.concatenate([x0 * cos - x1 * sin, x1 * cos + x0 * sin], -1)


def told_of(g, rows, view_w, view_norm):
    """What these tokens start with [n, dim], and what every layer is told about them [n, layers, per]."""
    x = g.get('embed_tokens.weight', rows) * F(np.sqrt(F(g.dim)))
    n = len(x)
    table = g.get('embed_tokens_per_layer.weight', rows).reshape(n, g.layers, g.per) * F(math.sqrt(g.per))
    view = rms(((x @ view_w.T) * F(1 / math.sqrt(g.dim))).reshape(n, g.layers, g.per), view_norm, g.eps)
    return x, (view + table) * F(math.sqrt(0.5))


# ---- Rounding ----

class Seen:
    """The inputs of one multiplication in the texts: how many, their sum, and how each two move together."""
    def __init__(self):
        self.n, self.sum, self.h, self.sq = 0, 0.0, None, 0.0

    def add(self, x, pairs=True):
        self.n += len(x)
        self.sum = self.sum + x.sum(0, dtype=np.float64)
        if not pairs:
            self.sq = self.sq + (x.astype(np.float64) ** 2).sum(0)
        else:
            if self.h is None:
                self.h = np.zeros((x.shape[1], x.shape[1]))
            self.h += x.T @ x

    def size(self):
        """The usual size of each input."""
        m = np.sqrt((np.diagonal(self.h) if self.h is not None else self.sq) / self.n)
        return np.maximum(m, 1e-4 * np.median(m)).astype(F)


def plain_scale(w, u, bits):
    """One scale for each row of w with the smallest error of plain rounding; column c counts u[c]."""
    lo, hi = -(1 << bits - 1), (1 << bits - 1) - 1
    top = np.maximum(np.abs(w).max(1), F(1e-30))
    best, scale = np.full(len(w), np.inf, dtype=F), top / F(hi)
    for f in TRY[bits]:
        s = top / F(f)
        for _ in range(2):
            q = np.clip(np.rint(w / s[:, None]), lo, hi)
            s = np.maximum(((q * u) * w).sum(1) / np.maximum(((q * u) * q).sum(1), F(1e-30)), F(1e-30))
        e = np.clip(np.rint(w / s[:, None]), lo, hi) * s[:, None] - w
        err = (e * e * u).sum(1)
        scale = np.where(err < best, s, scale)
        best = np.minimum(err, best)
    return scale


def inv_upper(t):
    """The inverse of an upper triangular matrix, from products of its halves."""
    n = len(t)
    if n <= 256:
        return np.triu(np.linalg.inv(t))
    h = n // 2
    out = np.zeros((n, n))
    a, c = inv_upper(t[:h, :h]), inv_upper(t[h:, h:])
    out[:h, :h], out[h:, h:] = a, c
    out[:h, h:] = -(a @ t[:h, h:]) @ c
    return out


def factor(hd):
    """For rounding with the inputs' matrix hd: the order of the columns (the largest first), and the
    upper triangular U with U' U = the inverse of hd in that order."""
    order = np.argsort(-np.diagonal(hd), kind='stable')
    low = np.linalg.cholesky(hd[np.ix_(order[::-1], order[::-1])])
    up = np.ascontiguousarray(low[::-1, ::-1])              # hd in that order = up up'
    del low
    return order, inv_upper(up).astype(F)


def one_by_one(w, u, order, scale, bits, block=128):
    """Round the columns of w one after the other; those that follow take over the error."""
    lo, hi = -(1 << bits - 1), (1 << bits - 1) - 1
    w = w[:, order]
    rows, cols = w.shape
    q = np.empty((rows, cols), dtype=np.int8)
    for i1 in range(0, cols, block):
        i2 = min(i1 + block, cols)
        w1, u1 = w[:, i1:i2].copy(), u[i1:i2, i1:i2]
        e1 = np.empty_like(w1)
        for i in range(i2 - i1):
            x = np.clip(np.rint(w1[:, i] / scale), lo, hi)
            q[:, i1 + i] = x
            e = (w1[:, i] - x * scale) / u1[i, i]
            w1[:, i:] -= e[:, None] * u1[i, i:][None, :]
            e1[:, i] = e
        if i2 < cols:
            w[:, i2:] -= e1 @ u[i1:i2, i2:]
    back = np.empty_like(order)
    back[order] = np.arange(cols)
    return q[:, back]


def noise(e, h):
    """The mean square of what the error e of the weights does to the results."""
    return sum(float(((e[r:r + 4096].astype(np.float64) @ h) * e[r:r + 4096]).sum()) for r in range(0, len(e), 4096))


def round_all(seen, mats, check=None):
    """mats: [(rows, function that gives rows a to b as floats, bits)], all with the inputs `seen`.
    Returns for each the whole numbers, the scale of each row, a constant for each row that makes up for
    the error on the part of the input that is the same for every token, and the bits."""
    mu = seen.sum / seen.n
    h = seen.h / seen.n - np.outer(mu, mu)              # how the inputs move together
    h = (h + h.T) * 0.5
    d = np.clip(np.diagonal(h), 0, None)
    raw = (d + mu * mu).astype(F)[None, :]              # the mean square of each input
    hd = h if check is None else h.copy()
    hd[np.diag_indices_from(hd)] += DAMP * d + 1e-8 * float(d.mean())
    order = u = None
    out = []
    for rows, get, bits in mats:
        lo, hi = -(1 << bits - 1), (1 << bits - 1) - 1
        if bits == 4 and u is None:
            order, u = factor(hd)
        q, scale, const = np.empty((rows, len(mu)), dtype=np.int8), np.empty(rows, dtype=F), np.empty(rows, dtype=F)
        sig = before = after = 0.0
        for r in range(0, rows, STEP):
            w = get(r, min(r + STEP, rows))
            s = plain_scale(w, raw, bits)
            if check is not None:
                e = np.clip(np.rint(w / s[:, None]), lo, hi) * s[:, None] - w
                sig, before = sig + noise(w, h), before + noise(e, h)
            if bits == 4:
                qr = one_by_one(w, u, order, s, bits)
                qh = qr.astype(np.float64) @ hd                 # the best scale for these numbers
                s = ((qh * w).sum(1) / np.maximum((qh * qr).sum(1), 1e-30)).astype(F)
            else:
                qr = np.clip(np.rint(w / s[:, None]), lo, hi).astype(np.int8)
            e = qr * s[:, None] - w
            if check is not None:
                after += noise(e, h)
            q[r:r + STEP], scale[r:r + STEP], const[r:r + STEP] = qr, s, -(e.astype(np.float64) @ mu)
        if check is not None:
            db = lambda x: 10 * math.log10(sig / max(x, 1e-30))
            print(f'  {check[len(out)]:12s} {bits} bits  signal to noise {db(before):5.1f} -> {db(after):5.1f} dB', flush=True)
        out.append((q, scale, const, bits))
    return out


# ---- The file ----

def pad(b, to=256):
    return b + bytes(-len(b) % to)


def classes(m, gain=None):
    """The order of the columns for inputs of the usual sizes m: sorted into classes by size, the largest
    first.  Inputs of class k are divided by 2^k, so that all are about as large and a byte is enough for
    each; the sum of a class is doubled as often as it is larger than the next.

    Returns where each input goes, what it is multiplied by, the runs [(groups of 16, doublings after)],
    and the number of columns."""
    n = len(m)
    for most in range(RUNS - 1, -1, -1):
        k = np.clip(np.rint(np.log2(np.maximum(m, 1e-30) / np.percentile(m, 10))), 0, most).astype(int)
        if float((2.0 ** (k - k.min())).sum()) * 15 * 127 < 2 ** 31:    # the largest sum of a row fits in 32 bits
            break
    else:
        raise ValueError('these inputs are too many')
    order = np.lexsort((np.arange(n), -k))
    at, shift, runs, pos, i = np.zeros(n, dtype='<u2'), np.zeros(n, dtype=int), [], 0, 0
    while i < n:
        cur = k[order[i]]
        j = i
        while j < n and k[order[j]] == cur:
            j += 1
        need = -(j - i) % 16
        while need and j < n and cur - k[order[j]] <= 2:        # fill the last 16 with the next smaller ones
            j += 1
            need -= 1
        who = order[i:j]
        shift[who] = cur
        at[who] = pos + np.arange(len(who))
        pos += len(who) + need                                  # the rest stays empty
        runs.append([(len(who) + need) // 16, cur])
        i = j
    last = runs[-1][1]
    shift -= last
    runs = [(g, c - (runs[x + 1][1] if x + 1 < len(runs) else last)) for x, (g, c) in enumerate(runs)]
    assert len(runs) <= RUNS and pos % 16 == 0 and pos < 65536
    assert float((2.0 ** shift).sum()) * 15 * 127 < 2 ** 31, 'a sum would not fit in 32 bits'
    by = F(2.0) ** (-shift).astype(F)
    if gain is not None:
        by = gain.astype(F) * by
    return at, by.astype('<f4'), runs, pos


def panels(n):
    """Numbers 0..15 [rows, columns] in the order in which the loop reads them."""
    rows, cols = n.shape
    assert rows % 16 == 0 and cols % 16 == 0
    n = n.reshape(rows // 16, 16, cols // 16, 2, 2, 4)          # panel, row, group, half, low or high, 4 columns
    b = (n[:, :, :, :, 0] | n[:, :, :, :, 1] << 4).astype(np.uint8)
    return np.ascontiguousarray(b.transpose(0, 2, 3, 1, 4)).tobytes()


def mul_block(parts, m, gain=None):
    """A multiplication.  parts: what round_all gave, the rows of 4 bits first; m: the usual sizes of the
    inputs; gain: what each input is multiplied by before."""
    at, by, runs, cols = classes(m, gain)
    four = [p for p in parts if p[3] == 4]
    eight = [p for p in parts if p[3] == 8]
    assert [p[3] for p in parts] == [4] * len(four) + [8] * len(eight)

    def spread(q, fill):
        out = np.full((q.shape[0], cols), fill, dtype=np.uint8)
        out[:, at] = q
        return out
    rows = []
    if four:
        rows.append(spread(np.concatenate([p[0] for p in four]).astype(np.int16) + 8, 8))
    if eight:               # 16 rows of 8 bits are two panels: their upper halves, then their lower halves
        u = np.concatenate([p[0] for p in eight]).astype(np.int16) + 128
        hi, lo = spread(u >> 4, 8), spread(u & 15, 0)
        rows.append(np.stack([hi.reshape(-1, 16, cols), lo.reshape(-1, 16, cols)], 1).reshape(-1, cols))
    rows4, rows8 = sum(len(p[0]) for p in four), sum(len(p[0]) for p in eight)
    assert rows4 % 256 == 0 and rows8 % 128 == 0, (rows4, rows8)
    head = struct.pack('<5I', rows4, rows8, len(m), cols, len(runs))
    head += b''.join(struct.pack('<2H', g, s) for g, s in runs)
    scale = np.concatenate([p[1] for p in parts]).astype('<f4')
    const = np.concatenate([p[2] for p in parts]).astype('<f4')
    return (pad(head) + pad(at.tobytes()) + pad(by.tobytes()) + pad(scale.tobytes()) + pad(const.tobytes())
            + pad(panels(np.concatenate(rows))))


def sizes():
    """2^((i - 128) / 32) for a byte i: the sizes a row of a token's record can have."""
    r = 2.0
    for _ in range(5):
        r = math.sqrt(r)
    step = [1.0]
    for _ in range(31):
        step.append(step[-1] * r)
    return np.array([math.ldexp(step[(i - 128) % 32], (i - 128) // 32) for i in range(256)], dtype='<f4')


SIZES = sizes()


def size_byte(u):
    """The size of each row of u as a byte."""
    s = np.sqrt((u.astype(np.float64) ** 2).mean(-1))
    return np.clip(np.rint(32 * np.log2(np.maximum(s, 1e-30))) + 128, 0, 255).astype(np.uint8)


def encode(u, book):
    """Rows of numbers as a size byte and the nearest numbers of the book."""
    b = size_byte(u)
    return b, np.searchsorted((book[1:] + book[:-1]) / 2, u / SIZES[b][..., None])


def pack_bits(codes, bits):
    """Rows of codes of 5 or 6 bits as bytes: the first code in the lowest bits."""
    n, per = codes.shape[-1], {5: 8, 6: 4}[bits]
    c = codes.reshape(*codes.shape[:-1], n // per, per).astype(np.uint64)
    v = np.zeros(c.shape[:-1], dtype=np.uint64)
    for i in range(per):
        v |= c[..., i] << np.uint64(bits * i)
    out = np.zeros((*v.shape, bits * per // 8), dtype=np.uint8)
    for i in range(bits * per // 8):
        out[..., i] = (v >> np.uint64(8 * i)) & np.uint64(255)
    return out.reshape(*codes.shape[:-1], -1)


def lloyd(x, n, rounds=40):
    """The n numbers that stand for the numbers x with the smallest mean square error (Lloyd, Max)."""
    x = np.sort(np.asarray(x, dtype=np.float64).ravel())
    lv = np.quantile(x, (np.arange(n) + 0.5) / n)
    for _ in range(rounds):
        i = np.searchsorted((lv[1:] + lv[:-1]) / 2, x)
        c = np.bincount(i, minlength=n)
        lv = np.sort(np.where(c > 0, np.bincount(i, x, n) / np.maximum(c, 1), lv))
    return lv.astype(F)


def token_tables(path):
    """What cmd/bigmodel.h needs to turn text into tokens and back: where the text of each token starts;
    the text as it is shown (U+2581 is a space, a byte token is its byte); the pairs that join (a, b,
    rank, joined), sorted by a, b; the tokens of single characters (code point, token), sorted."""
    t = json.load(open(path, encoding='utf-8'))
    m = t['model']
    assert m['type'] == 'BPE' and m['byte_fallback'] and not m.get('ignore_merges')
    assert t['normalizer'] == {'type': 'Replace', 'pattern': {'String': ' '}, 'content': '\u2581'}, t['normalizer']
    vocab = m['vocab']
    n = len(vocab)
    name = [None] * n
    for s, i in vocab.items():
        name[i] = s
    assert all(x is not None for x in name)
    first = vocab['<0x00>']
    assert all(vocab[f'<0x{b:02X}>'] == first + b for b in range(256))
    special = {a['id'] for a in t['added_tokens']}
    shown = []
    for i, s in enumerate(name):
        if first <= i < first + 256:
            shown.append(bytes([i - first]))
        elif i in special:
            shown.append(s.encode())
        else:
            shown.append(s.replace('\u2581', ' ').encode())
    at = np.zeros(n + 1, dtype='<u4')
    at[1:] = np.cumsum([len(b) for b in shown])
    text = b''.join(shown)
    pairs = np.array([(vocab[a], vocab[b], rank, vocab[a + b]) for rank, (a, b) in enumerate(m['merges'])], dtype='<u4')
    pairs = pairs[np.lexsort((pairs[:, 1], pairs[:, 0]))]
    key = pairs[:, 0].astype(np.uint64) << np.uint64(32) | pairs[:, 1]
    assert (np.diff(key.astype(np.int64)) > 0).all()            # no pair twice
    chars = np.array(sorted((ord(s), i) for s, i in vocab.items() if len(s) == 1 and i not in special), dtype='<u4')
    return dict(vocab=n, pairs=len(pairs), text=len(text), chars=len(chars), first_byte=first), \
        [at.tobytes(), text, pairs.tobytes(), chars.tobytes()]


def first_page(size, f):
    """struct big_file.  The kernel checks the first 32 bytes."""
    shape = struct.pack('<13I5IQQ2IfI', VERSION, *[f[k] for k in FIELDS], 0)
    first = struct.pack('<8sQII', MAGIC, size, zlib.crc32(shape), 0)
    return pad(first + struct.pack('<II', zlib.crc32(first), 0) + shape, 4096)


# ---- All of it ----

def convert(src, calibration, out, opt):
    g, t0 = Original(src), time.time()
    took = lambda: f'{(time.time() - t0) / 60:5.1f} min'
    L, dim, per, heads = g.layers, g.dim, g.per, g.heads
    layer = lambda il, name: g.get(f'layers.{il}.{name}.weight')
    texts = [np.array(line.split(), dtype=np.int64) for line in open(calibration) if line.strip() and line[0] != '#']
    texts = texts[:opt.get('texts', len(texts))]
    tok, tok_parts = token_tables(src + '/tokenizer.json')
    hd = [g.raw(f'layers.{il}.self_attn.q_norm.weight').shape[0] for il in range(L)]
    th_near, th_far = theta(g.base_near, min(hd)), theta(g.base_far, max(hd))
    th_far[g.turn_far:] = 0
    view_w, view_norm = g.get('per_layer_model_projection.weight'), g.get('per_layer_projection_norm.weight')

    f = open(out, 'wb')
    f.write(bytes(4096))
    put = lambda a: f.write(pad(a if isinstance(a, bytes) else np.ascontiguousarray(a, dtype='<f4').tobytes()))
    for p in tok_parts:
        put(p)
    put(th_near)
    put(th_far)
    books = f.tell()                # what a token's record is decoded with: known after the last layer
    f.write(bytes(len(pad(bytes(4 * L << TOLD_BITS))) + len(pad(bytes(4 * L * per))) + len(pad(bytes(4 << EMB_BITS)))))
    put(SIZES)

    # The texts start as what their tokens start with.
    ids, where = np.unique(np.concatenate(texts), return_inverse=True)
    start, told = told_of(g, ids, view_w, view_norm)
    S, at = [], 0
    for t in texts:
        w = where[at:at + len(t)]
        at += len(t)
        S.append(dict(w=w, x=start[w], pos=np.arange(len(t)), keys={}, values={}))
    print(f'{len(texts)} texts, {at} tokens, {len(ids)} different ones', flush=True)

    even, gig, proj_size = {}, [], []
    for il in range(L):
        own, near = il < g.own, g.near[il]
        src_l = il if own else g.own - (2 if near else 1)       # whose keys and values this layer reads
        th = th_near if near else th_far
        wq, wo = layer(il, 'self_attn.q_proj'), layer(il, 'self_attn.o_proj')
        wk, wv = (layer(il, 'self_attn.k_proj'), layer(il, 'self_attn.v_proj')) if own else (None, None)
        wg, wu, wd = layer(il, 'mlp.gate_proj'), layer(il, 'mlp.up_proj'), layer(il, 'mlp.down_proj')
        wi, wp = layer(il, 'per_layer_input_gate'), layer(il, 'per_layer_projection')
        n_in, n_q, n_att = layer(il, 'input_layernorm'), layer(il, 'self_attn.q_norm'), layer(il, 'post_attention_layernorm')
        n_k = layer(il, 'self_attn.k_norm') if own else None
        n_ffn, n_out, n_told = (layer(il, 'pre_feedforward_layernorm'), layer(il, 'post_feedforward_layernorm'),
                                layer(il, 'post_per_layer_input_norm'))
        scalar = g.get(f'layers.{il}.layer_scalar')
        seen = {r: Seen() for r in ('qkv', 'q', 'k', 'o', 'ffn', 'down', 'ig', 'gig', 'proj')}
        for s in S:
            x, pos = s['x'], s['pos']
            n = len(x)
            h = rms(x, n_in, g.eps)
            seen['qkv'].add(h)
            qn = rms((h @ wq.T).reshape(n, heads, hd[il]), n_q, g.eps)
            seen['q'].add(qn.reshape(-1, hd[il]), False)
            if own:
                kn = rms((h @ wk.T).reshape(n, 1, hd[il]), n_k, g.eps)[:, 0]
                seen['k'].add(kn, False)
                s['keys'][il], s['values'][il] = turn(kn[:, None], pos, th)[:, 0], rms(h @ wv.T, None, g.eps)
                for old in [k for k in s['keys'] if k < min(il, g.own - 2)]:
                    del s['keys'][old], s['values'][old]
            att = np.ascontiguousarray(turn(qn, pos, th).transpose(1, 0, 2)) @ s['keys'][src_l].T
            ok = pos[None, :] <= pos[:, None]
            if near:
                ok = ok & (pos[:, None] - pos[None, :] < g.window)
            att = np.where(ok[None], att, F(-1e30))
            p = exp(att - att.max(-1, keepdims=True)) * ok[None]
            p = p / p.sum(-1, keepdims=True)
            mix = np.ascontiguousarray((p @ s['values'][src_l]).transpose(1, 0, 2)).reshape(n, heads * hd[il])
            seen['o'].add(mix)
            x = x + rms(mix @ wo.T, n_att, g.eps)
            h = rms(x, n_ffn, g.eps)
            seen['ffn'].add(h)
            h = gelu(h @ wg.T) * (h @ wu.T)
            seen['down'].add(h)
            x = x + rms(h @ wd.T, n_out, g.eps)
            seen['ig'].add(x)
            h = gelu(x @ wi.T)
            seen['gig'].add(h, False)
            h = h * told[s['w'], il]
            seen['proj'].add(h)
            x = x + rms(h @ wp.T, n_told, g.eps)
            s['x'] = x * scalar
        del att, p, mix, h, x

        check = (lambda *names: [f'{il}.{n}' for n in names]) if opt.get('check') else (lambda *names: None)
        whole = lambda w, bits=4: (len(w), lambda a, b: w[a:b], bits)
        if own:                     # queries times this and keys divided by it: both get even, their product stays
            q, k = seen['q'].size(), seen['k'].size()
            half = hd[il] // 2
            a = np.sqrt(np.sqrt((k[:half] ** 2 + k[half:] ** 2) / (q[:half] ** 2 + q[half:] ** 2)))
            even[il] = np.concatenate([a, a]).astype(F)
        f.write(mul_block(round_all(seen['qkv'], [whole(wq)] + ([whole(wk, SMALL), whole(wv, SMALL)] if own else []),
                                    check('q', 'k', 'v')), seen['qkv'].size(), n_in))
        put(n_q * even[src_l])
        if own:
            put(n_k / even[src_l])
        f.write(mul_block(round_all(seen['o'], [whole(wo)], check('o')), seen['o'].size()))
        put(n_att)
        f.write(mul_block(round_all(seen['ffn'], [whole(wg), whole(wu)], check('gate', 'up')), seen['ffn'].size(), n_ffn))
        f.write(mul_block(round_all(seen['down'], [whole(wd)], check('down')), seen['down'].size()))
        put(n_out)
        f.write(mul_block(round_all(seen['ig'], [whole(wi, SMALL)], check('inp_gate')), seen['ig'].size()))
        f.write(mul_block(round_all(seen['proj'], [whole(wp, SMALL)], check('proj')), seen['proj'].size()))
        put(n_told)
        put(scalar)
        gig.append(seen['gig'].size())
        proj_size.append(np.sqrt((wp * wp).sum(0)))
        del seen
        print(f'layer {il + 1} of {L}  {took()}  {f.tell() >> 20} MB', flush=True)

    n_last, seen = g.get('norm.weight'), Seen()
    for s in S:
        seen.add(rms(s['x'], n_last, g.eps))
    emb = lambda a, b: g.get('embed_tokens.weight', slice(a, b))
    f.write(mul_block(round_all(seen, [(tok['vocab'], emb, 4)], ['scores'] if opt.get('check') else None), seen.size(), n_last))
    f.write(bytes(-f.tell() % 4096))
    records = f.tell()
    print(f'the scores  {took()}  {records >> 20} MB', flush=True)

    # A token's record: for each layer what it is told about the token, then what the token starts
    # with.  Each row is a size byte and numbers of a book; the books are fitted to the texts' tokens.
    # What a layer is told is weighed first by how much an error in each place matters.
    weight = np.stack([gig[il] * proj_size[il] for il in range(L)])
    weight = np.maximum(weight, weight.max(1, keepdims=True) / 64)
    u = told * weight[None]
    weight = (weight / np.sqrt((u * u).mean((0, 2)))[:, None]).astype(F)       # the usual size becomes 1
    u = told * weight[None]
    told_book = np.stack([lloyd(u[:, il] / SIZES[size_byte(u[:, il])][:, None], 1 << TOLD_BITS) for il in range(L)])
    emb_book = lloyd(start / SIZES[size_byte(start)][:, None], 1 << EMB_BITS)
    f.seek(books)
    put(told_book)
    put(F(1) / weight)
    put(emb_book)
    f.seek(records)
    n_tokens = opt.get('tokens', tok['vocab'])
    for r in range(0, n_tokens, 4096):
        x, t = told_of(g, slice(r, min(r + 4096, n_tokens)), view_w, view_norm)
        n = len(x)
        rec = np.zeros((n, L, 1 + per * TOLD_BITS // 8), dtype=np.uint8)
        for il in range(L):
            size, code = encode(t[:, il] * weight[il], told_book[il])
            rec[:, il, 0] = size
            rec[:, il, 1:] = pack_bits(code, TOLD_BITS)
        size, code = encode(x, emb_book)
        f.write(np.concatenate([rec.reshape(n, -1), size[:, None], pack_bits(code, EMB_BITS)], 1).tobytes())
    f.write(bytes(-f.tell() % 4096))
    size = f.tell()
    f.seek(0)
    f.write(first_page(size, dict(
        dim=dim, layers=L, own=g.own, heads=heads, head_near=min(hd), head_far=max(hd),
        ffn_low=len(g.raw('layers.0.mlp.gate_proj.weight')), ffn_high=len(g.raw(f'layers.{L - 1}.mlp.gate_proj.weight')),
        per=per, window=g.window, vocab=tok['vocab'], turn_far=g.turn_far, pairs=tok['pairs'], text=tok['text'],
        chars=tok['chars'], first_byte=tok['first_byte'], record=L * (1 + per * TOLD_BITS // 8) + 1 + dim * EMB_BITS // 8,
        far=sum(1 << il for il in range(L) if not g.near[il]), records=records, told_bits=TOLD_BITS,
        emb_bits=EMB_BITS, cap=float(g.cap))))
    f.close()
    print(f'{out}: {size >> 20} MB, of which {records >> 20} MB are kept in memory; {took()}')


def probe():
    """Fingerprints of what this machine computes."""
    def numbers(*shape, seed=1):
        v = (np.arange(int(np.prod(shape)), dtype=np.uint64) + np.uint64(seed)) * np.uint64(6364136223846793005)
        v ^= v >> np.uint64(29)
        v *= np.uint64(0xBF58476D1CE4E5B9)
        v ^= v >> np.uint64(32)
        return ((v >> np.uint64(40)).astype(np.float64) / 2 ** 23 - 1).astype(F).reshape(shape)
    mark = lambda name, a: print(f'{name:9s}', hashlib.sha256(np.ascontiguousarray(a).tobytes()).hexdigest()[:16], flush=True)
    x, w = numbers(1500, 2100), numbers(1300, 2100, seed=2)
    mark('product', x @ w.T)
    mark('stacked', np.ascontiguousarray(x.reshape(4, 375, 2100)) @ w.T)
    h = x.T @ x
    mark('pairs', h)
    hd = h.astype(np.float64) / 1500
    hd[np.diag_indices_from(hd)] += DAMP * np.diagonal(hd)
    mark('double', hd[:900] @ hd[:, :800])
    mark('vector', hd @ hd[0])
    order, u = factor(hd)
    mark('factor', u)
    mark('rounded', one_by_one(w, u, order, plain_scale(w, np.diagonal(hd).astype(F)[None, :], 4), 4))
    mark('exp', exp(x * F(20)))
    mark('gelu', gelu(x * F(4)))
    mark('turn', turn(x.reshape(1500, 1, 2100)[:, :, :512], np.arange(1500), theta(1e6, 512)))
    mark('mean', (x * x).mean(-1))
    mark('sizes', np.concatenate([SIZES, theta(1e4, 256), size_byte(x).astype(F)]))
    mark('book', lloyd(x[:200], 32))


if __name__ == '__main__':
    if np.__version__ != NUMPY:
        print(f'convert-model.py: NumPy {np.__version__} and not {NUMPY}: the file may differ from the published one',
              file=sys.stderr)
    if sys.argv[1:] == ['probe']:
        probe()
    elif len(sys.argv) < 4:
        sys.exit(__doc__)
    else:
        convert(sys.argv[1], sys.argv[2], sys.argv[3], {k: int(v) for k, v in (a.split('=') for a in sys.argv[4:])})
