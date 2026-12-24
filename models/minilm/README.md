# all-MiniLM-L6-v2

The model behind `tellme` ([`docs/TELLME.md`](../../docs/TELLME.md)).  It turns an English
text into a list of 384 numbers that stands for its meaning.  It comes from the
sentence-transformers project:
<https://huggingface.co/sentence-transformers/all-MiniLM-L6-v2>, under the Apache
License 2.0 (`LICENSE`).

| File | From | sha256 |
|------|------|--------|
| `model.q8` | `model.safetensors` and `vocab.txt` through `tools/convert-minilm.py` | `6212368b0d5be90abeaa0305e6516836ad4a55c707174295ecad647f19d86562` |

The originals have sha256 `53aa51172d142c89d9012cce15ae4d6cc0ca6895895114379cacb4fab128d9db` and
`07eced375cec144d27c900241f3e339478dec958f92fddbc551f295c992038a3`.

Changed by the converter: each weight takes 1 byte instead of 4, texts have at most 128
tokens, and the 2898 of 30522 tokens that small ASCII letters cannot spell are gone.  On 222
texts the direction stayed the same as the original's to 0.997 (cosine) on average, and to 0.972
in the worst case.
