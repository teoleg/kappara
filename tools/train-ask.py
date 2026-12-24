#!/usr/bin/env python3
"""Teach the story model to recognise questions, for `tellme`.

  train-ask.py facts.txt out          write what tellme loads
  train-ask.py --check facts.txt [seed]   hold back a quarter, print the score

The first form copies model.ask from next to facts.txt when that was made
from the same words.  Otherwise it trains, which takes some minutes and
needs numpy and jax.  Nothing is downloaded: it starts from models/stories15m.

The model reads a question, and its state averaged over the words becomes a
list of numbers.  Training makes the lists of questions with the same answer
point the same way, and the others apart.  `tellme` then takes the answer of the
known question that is closest, plus some weight for the words they share.
Only the layers are trained; the embedding, two thirds of the weights, stays
shared with `story`.

File, little endian:
  char magic[4] "KKA1", int32 layers, dim, questions, text bytes,
  int32 1000 * SURE, int32 1000 * WORDS, 0,
  char made_from[32]: SHA-256 of facts.txt and same-words.txt
  float rms_att[layers][dim], rms_ffn[layers][dim], rms_final[dim]
  per layer the matrices q k v o w1 w2 w3, as in quantize-model.py
  int8 list[questions][dim]: 127 * the unit vector of each known question
  text: "= answer" lines, each followed by its "?" line and question lines, in the same
  order as the lists
"""
import collections
import functools
import hashlib
import math
import os
import random
import re
import shutil
import sys
import time

try:
    import numpy as np
except ImportError:
    np = None       # fine for copying

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL = os.path.join(HERE, "..", "models", "stories15m")
SAME_WORDS = os.path.join(HERE, "..", "models", "ask", "same-words.txt")
MAX = 32            # tokens in a question; tellme.c has the same limit
STEPS, BATCH, RATE, SHARP = 800, 32, 3e-4, 8.0
WORDS = 1.0         # weight of shared words next to closeness
SURE = 1.1          # below this total, tellme says it is not sure
MATS = "q k v o w1 w2 w3".split()


ONLY = {}           # answer: the words of its "?" line


def allowed(answer, q):
    """May this answer be given to this question?  See "?" in facts.txt."""
    return answer not in ONLY or bool(ONLY[answer] & set(tidy(q).split()))


def parse(text):
    """[(answer, [question, ...]), ...] in file order."""
    facts = []
    for n, line in enumerate(text.splitlines(), 1):
        line = line.strip()
        if not line or line[0] == "#":
            continue
        if line[0] == "=":
            facts.append((line[1:].strip(), []))
        elif not facts:
            sys.exit(f"line {n}: a question before the first '=' answer")
        elif line[0] == "?":
            ONLY[facts[-1][0]] = set(tidy(line).split())
        else:
            if not allowed(facts[-1][0], line):
                sys.exit(f"line {n}: has none of the words on the '?' line of its answer")
            if tidy(line):
                facts[-1][1].append(line)
    facts = [f for f in facts if f[1]]
    if not facts:
        sys.exit("no answers with questions found")
    if sum(len(qs) for _, qs in facts) > 4000:
        sys.exit("more than 4000 questions: raise KNOWN_MAX in cmd/tellme.c")
    return facts


def tidy(q):
    """Small letters, digits and single spaces; tellme.c does the same."""
    q = re.sub("[A-Z]", lambda c: c[0].lower(), q)
    q = re.sub("['\u2018\u2019]", "", q)           # also the curly ones phones type
    q = re.sub("[\u2000-\u203f]", " ", q)
    return " ".join(re.sub(r"[^a-z0-9\x80-\U0010ffff]+", " ", q).split())


class Story:
    """stories15m/model.q8 as floats, and its tokenizer."""

    def __init__(self):
        raw = open(os.path.join(MODEL, "model.q8"), "rb").read()
        assert raw[:4] == b"KKQ8"
        self.dim, self.hidden, self.layers, self.heads, kv, self.vocab, _ = map(int, np.frombuffer(raw, "<i4", 7, 4))
        assert kv == self.heads
        at = 32

        def take(kind, *shape):
            nonlocal at
            a = np.frombuffer(raw, kind, int(np.prod(shape)), at).reshape(shape)
            at += a.nbytes
            return a

        def matrix(rows, cols):
            scale = take("<f4", rows)
            return take("i1", cols // 4, rows, 4).transpose(1, 0, 2).reshape(rows, cols) * scale[:, None]

        L, d, h = self.layers, self.dim, self.hidden
        p = {"n1": take("<f4", L, d), "n2": take("<f4", L, d), "norm": take("<f4", d)}
        self.embed = matrix(self.vocab, d).astype("f4")
        shape = dict(q=(d, d), k=(d, d), v=(d, d), o=(d, d), w1=(h, d), w2=(d, h), w3=(h, d))
        rows = [[matrix(*shape[m]) for m in MATS] for _ in range(L)]
        for i, m in enumerate(MATS):
            p[m] = np.stack([r[i] for r in rows]).astype("f4")
        self.params = p

        raw, at = open(os.path.join(MODEL, "tokens.bin"), "rb").read(), 4
        self.piece, self.score = [], []
        for _ in range(self.vocab):
            self.score.append(float(np.frombuffer(raw, "<f4", 1, at)[0]))
            n = int(np.frombuffer(raw, "<i4", 1, at + 4)[0])
            self.piece.append(raw[at + 8:at + 8 + n])
            at += 8 + n
        self.find = {}
        for i in range(259, self.vocab):
            self.find.setdefault(self.piece[i], i)

    @functools.lru_cache(None)
    def tokens(self, q):
        """BOS, the question, a newline: what tellme.c feeds the model."""
        t = []
        for c in " " + tidy(q):
            b = c.encode()
            t += [self.find[b]] if b in self.find else [x + 3 for x in b]
        while True:
            best = None
            for i in range(len(t) - 1):
                j = self.find.get(self.piece[t[i]] + self.piece[t[i + 1]])
                if j is not None and (best is None or self.score[j] > self.score[best[1]]):
                    best = i, j
            if best is None:
                return [1] + t[:MAX - 2] + [13]
            t[best[0]:best[0] + 2] = [best[1]]


STORY_WORDS = ["", "", "", "", "hey ", "please ", "can you tell me ", "kappara ", "so ", "and ", "tell me ", "i want to know "]
ENDINGS = ["", "", "", "", " please", " now", " on this machine", " here"]


def same_words():
    with open(SAME_WORDS) as f:
        lines = [l for l in f if l.strip() and l[0] != "#"]
    return [[w.strip() for w in l.split(",")] for l in lines]


def swap(q, groups, rng):
    """Put another phrase with the same meaning in up to three places."""
    found = [(w, g) for g in groups for w in g if f" {w} " in f" {q} "]
    rng.shuffle(found)
    for w, g in [f for f in found if rng.random() < 0.5][:3]:
        q = f" {q} ".replace(f" {w} ", f" {rng.choice(g)} ", 1).strip()
    return q


def vary(q, rng):
    """Another way to type the same question: extra words, or one typo."""
    q = rng.choice(STORY_WORDS) + q + rng.choice(ENDINGS)
    if len(q) > 6 and rng.random() < 0.15:
        i = rng.randrange(1, len(q) - 1)
        q = q[:i] + rng.choice([q[i + 1:], q[i + 1] + q[i] + q[i + 2:], q[i] + q[i:]])
    return q


class Trainer:
    def __init__(self, story, facts, seed=1):
        import jax
        import jax.numpy as jnp
        self.jax, self.jnp, self.story, self.facts = jax, jnp, story, facts
        self.rng = random.Random(seed)
        self.pairs = [(q, i) for i, (_, qs) in enumerate(facts) for q in qs]
        self.embed = story.embed
        heads, d = story.heads, story.dim
        hd = d // heads

        def rms(x, w):
            return x * jax.lax.rsqrt((x * x).mean(-1, keepdims=True) + 1e-5) * w

        def vectors(p, x, last):
            B, T, _ = x.shape
            angle = jnp.arange(T)[:, None] / 10000 ** (jnp.arange(0, hd, 2) / hd)
            c, s = jnp.cos(angle), jnp.sin(angle)
            mask = jnp.tril(jnp.ones((T, T), bool))

            def rope(x):
                a, b = x[..., ::2], x[..., 1::2]
                return jnp.stack([a * c - b * s, a * s + b * c], -1).reshape(x.shape)

            def layer(x, l):
                h = rms(x, l["n1"])
                q, k, v = ((h @ l[m].T).reshape(B, T, heads, hd).transpose(0, 2, 1, 3) for m in "qkv")
                a = rope(q) @ rope(k).swapaxes(-1, -2) / hd ** 0.5
                a = jax.nn.softmax(jnp.where(mask, a, -1e9), -1)
                x = x + (a @ v).transpose(0, 2, 1, 3).reshape(B, T, d) @ l["o"].T
                h = rms(x, l["n2"])
                return x + (jax.nn.silu(h @ l["w1"].T) * (h @ l["w3"].T)) @ l["w2"].T, None

            x, _ = jax.lax.scan(layer, x, {m: p[m] for m in ["n1", "n2"] + MATS})
            # Average over the tokens after BOS, up to the newline.
            at = jnp.arange(T)[None]
            use = ((at > 0) & (at <= last[:, None]))[..., None]
            x = (rms(x, p["norm"]) * use).sum(1)
            return x / jnp.linalg.norm(x, axis=-1, keepdims=True)

        def loss(p, x, last, y):
            c = p["centre"]
            c = c / jnp.linalg.norm(c, axis=-1, keepdims=True)
            lp = jax.nn.log_softmax(SHARP * vectors(p, x, last) @ c.T)
            return -jnp.take_along_axis(lp, y[:, None], -1).mean()

        @jax.jit
        def step(p, m1, m2, x, last, y, n, rate):
            l, g = jax.value_and_grad(loss)(p, x, last, y)
            size = jnp.sqrt(sum((a * a).sum() for a in jax.tree.leaves(g)))
            g = jax.tree.map(lambda a: a * jnp.minimum(1, 1 / size), g)
            m1 = jax.tree.map(lambda m, a: 0.9 * m + 0.1 * a, m1, g)
            m2 = jax.tree.map(lambda m, a: 0.99 * m + 0.01 * a * a, m2, g)
            p = jax.tree.map(lambda w, a, b: w - rate * (a / (1 - 0.9 ** n)) / (jnp.sqrt(b / (1 - 0.99 ** n)) + 1e-8), p, m1, m2)
            return p, m1, m2, l

        self.vectors, self.step = jax.jit(vectors), step

    def batch(self, qs):
        t = [self.story.tokens(q) for q in qs]
        x = np.zeros((len(t), MAX), int)
        for i, a in enumerate(t):
            x[i, :len(a)] = a
        width = 16 if max(map(len, t)) <= 16 else MAX
        return self.embed[x[:, :width]], np.array([len(a) - 1 for a in t])

    def lists(self, p, qs):
        out = []
        for i in range(0, len(qs), 32):
            c = qs[i:i + 32]
            out.append(np.array(self.vectors(p, *self.batch(c + ["x"] * (32 - len(c)))))[:len(c)])
        return np.concatenate(out)

    def train(self, steps):
        jax, p = self.jax, dict(self.story.params)
        first = self.lists(p, [q for q, _ in self.pairs])
        y = np.array([i for _, i in self.pairs])
        p["centre"] = np.stack([first[y == i].mean(0) for i in range(len(self.facts))]) * 5
        m1 = m2 = jax.tree.map(np.zeros_like, p)
        # Every answer equally often, however many questions it has.
        by = [[q for q, j in self.pairs if j == i] for i in range(len(self.facts))]
        groups = same_words()
        t0, seen = time.time(), []
        for n in range(1, steps + 1):
            pick = [self.rng.randrange(len(by)) for _ in range(BATCH)]
            x, last = self.batch([vary(swap(self.rng.choice(by[i]), groups, self.rng), self.rng) for i in pick])
            rate = RATE * min(1, n / 20) * max(0.03, 1 - n / steps)
            p, m1, m2, l = self.step(p, m1, m2, x, last, np.array(pick), n, rate)
            seen.append(l)
            if n % 100 == 0:
                print(f"  step {n}/{steps}, {time.time() - t0:.0f} s, loss {np.mean([float(a) for a in seen[-50:]]):.3f}", flush=True)
        return p


def squeeze(w):
    """One matrix to 1-byte weights: (scale, bytes in file order, as floats)."""
    rows, cols = w.shape
    scale = np.abs(w).max(1) / 127
    scale[scale == 0] = 1
    b = np.clip(np.rint(w / scale[:, None]), -127, 127).astype("i1")
    return scale.astype("<f4"), b.reshape(rows, cols // 4, 4).transpose(1, 0, 2), b * scale[:, None]


def shared_words(new, known):
    """Cosine of the two word lists; rare words count more.  As in tellme.c."""
    split = [set(tidy(q).split()) for q in known]
    uses = collections.Counter(w for ws in split for w in ws)
    weight = lambda w: math.log(1 + len(known) / uses.get(w, 0.5)) ** 2
    size = [sum(map(weight, ws)) for ws in split]
    out = np.zeros((len(new), len(known)))
    for i, q in enumerate(new):
        mine = set(tidy(q).split())
        all_ = sum(map(weight, mine))
        for j, ws in enumerate(split):
            if mine & ws:
                out[i, j] = sum(map(weight, mine & ws)) / math.sqrt(all_ * size[j])
    return out


def write(path, trainer, p, made_from):
    s = trainer.story
    p = {k: np.array(v, "f4") for k, v in p.items()}
    body = b""
    for i in range(s.layers):
        for m in MATS:
            scale, b, back = squeeze(p[m][i])
            p[m][i] = back
            body += scale.tobytes() + b.tobytes()
    lists = np.rint(127 * trainer.lists(p, [q for q, _ in trainer.pairs])).astype("i1")
    text = "".join(f"= {a}\n" + (f"? {' '.join(sorted(ONLY[a]))}\n" if a in ONLY else "") + "".join(q + "\n" for q in qs) for a, qs in trainer.facts).encode()
    with open(path + ".tmp", "wb") as f:
        f.write(b"KKA1" + np.array([s.layers, s.dim, len(lists), len(text),
                                    round(1000 * SURE), round(1000 * WORDS), 0], "<i4").tobytes() + made_from)
        for m in ("n1", "n2", "norm"):
            f.write(p[m].astype("<f4").tobytes())
        f.write(body + lists.tobytes() + text)
    os.replace(path + ".tmp", path)


def check(text, seed=1):
    facts, rng = parse(text), random.Random(seed)
    train, test = [], []
    for i, (a, qs) in enumerate(facts):
        qs = qs[:]
        rng.shuffle(qs)
        k = max(1, len(qs) // 4)
        test += [(q, i) for q in qs[:k]]
        train.append((a, qs[k:]))
    t = Trainer(Story(), train, seed)
    print(f"{len(facts)} answers, {len(t.pairs)} questions to learn, {len(test)} held back", flush=True)
    p = t.train(STEPS)
    known, new = t.lists(p, [q for q, _ in t.pairs]), t.lists(p, [q for q, _ in test])
    word = shared_words([q for q, _ in test], [q for q, _ in t.pairs])
    near = new @ known.T + WORDS * word
    near -= 9 * np.array([[not allowed(facts[i][0], q) for _, i in t.pairs] for q, _ in test])
    kind = np.array([i for _, i in t.pairs])
    want = np.array([i for _, i in test])
    per = np.stack([near[:, kind == i].max(1) for i in range(len(facts))], 1)
    order = per.argsort(1)[:, ::-1]
    got, best = order[:, 0], per.max(1)
    right = got == want
    n = len(want)
    print(f"SCORE seed {seed}: {right.sum()} of {n} right; in the best three {(order[:, :3] == want[:, None]).any(1).sum()}; "
          f"shared words alone {(kind[word.argmax(1)] == want).sum()}")
    for lim in np.arange(0.9, 1.5, 0.1):
        ask = best < lim
        print(f"  sure from {lim:.1f}: right {(right & ~ask).sum()}, wrong {(~right & ~ask).sum()}, "
              f"not sure {ask.sum()} (right one offered {((order[:, :3] == want[:, None]).any(1) & ask).sum()})")
    for (q, w), g, b in zip(test, got, best):
        if g != w:
            print(f"  wrong {b:.2f}: {q} -> {facts[g][0]}")


def stamp(path):
    """What the model file was made from, or None."""
    try:
        with open(path, "rb") as f:
            head = f.read(64)
    except OSError:
        return None
    return head[32:] if head[:4] == b"KKA1" else None


def main():
    args = sys.argv[1:]
    checking = args[:1] == ["--check"]
    if len(args) < 2 or len(args) > 2 + checking:
        sys.exit(__doc__)
    path = args[checking]
    with open(path, encoding="utf-8") as f:
        text = f.read()
    ready = os.path.join(os.path.dirname(path), "model.ask")
    with open(SAME_WORDS, "rb") as f:
        made_from = hashlib.sha256(text.encode() + b"\0" + f.read()).digest()
    if not checking and stamp(ready) == made_from:
        shutil.copyfile(ready, args[1])
        return
    if np is None:
        sys.exit("models/ask changed, so tellme must be trained again: pip install numpy jax")
    if checking:
        check(text, *map(int, args[2:]))
        return
    t = Trainer(Story(), parse(text))
    print(f"training tellme: {len(t.facts)} answers, {len(t.pairs)} questions", flush=True)
    write(args[1], t, t.train(STEPS), made_from)


if __name__ == "__main__":
    main()
