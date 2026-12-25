#!/usr/bin/env python3
"""Measure how strongly a model uses each input: models/smollm2/importance.

    calibrate-model.py DIRECTORY OUT        (needs torch and transformers)

convert-model.py rounds weights to 4 bits.  An error in a weight matters as much as
the input it is multiplied with is large, so this runs the original model on our
documents and some questions and writes the mean square of each input: a byte
each, 16 * log2 + 128 relative to the mean of its matrix.  The result is in the
repository, so that only a new model needs this.
"""
import glob, os, sys
import torch
from transformers import AutoModelForCausalLM, AutoTokenizer

src, out = sys.argv[1:]
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
tok = AutoTokenizer.from_pretrained(src)
model = AutoModelForCausalLM.from_pretrained(src, dtype=torch.float32).eval()
inputs = ("self_attn.q_proj", "self_attn.o_proj", "mlp.gate_proj", "mlp.down_proj")
ids = []
for f in ("docs/ARCHITECTURE.md", "docs/BUILDING.md", "docs/PHONE.md", "docs/INDIE.md",
          "uts/os/proc/sched.c", "README.md"):
    ids += tok(open(f"{root}/{f}").read()[3000:6500], add_special_tokens=False)["input_ids"]
for page in sorted(glob.glob(root + "/man/*.txt")):
    text = open(page).read().split("\n\n")
    ids += tok(f"<|im_start|>user\nText: {text[0][:300]}\n\nQuestion: what is this?<|im_end|>\n"
               "<|im_start|>assistant\n", add_special_tokens=False)["input_ids"]
names = [f"model.layers.{i}.{n}" for i in range(model.config.num_hidden_layers) for n in inputs]
names.append("lm_head")
total = {}


def watch(name):
    def add(_, args):
        x = args[0].reshape(-1, args[0].shape[-1])
        total[name] = total.get(name, 0) + (x ** 2).sum(0)
    return add


for name in names:
    model.get_submodule(name).register_forward_pre_hook(watch(name))
with torch.no_grad():
    for i in range(0, len(ids), 1024):
        model(torch.tensor([ids[i:i + 1024]]))
with open(out, "wb") as f:
    for name in names:
        h = total[name]
        f.write((16 * torch.log2(h / h.mean()) + 128).round().clamp(0, 255).byte().numpy().tobytes())
print(f"{out}: {len(ids)} tokens")
