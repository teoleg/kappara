#!/usr/bin/env python3
"""lm-evaluation-harness against modeld or build/serve-model (docs/BENCHMARK.md):

    run-benchmark.py URL TOKENIZER TASKS OUT [LIMIT]

The harness sends the longest text first, which takes the answers of a question
apart.  The server only reads what is new since the request before, so here equal
beginnings come one after the other.  The order does not change the scores.
"""
import sys

from lm_eval.__main__ import cli_evaluate
from lm_eval.models import api_models


class SameBeginningTogether(api_models.Collator):
    def __init__(self, arr, sort_fn, **more):
        if arr and len(arr[0]) == 3:                    # (texts, context, answer) in tokens
            sort_fn = lambda r: tuple(r[1]) + tuple(r[2])
        super().__init__(arr, sort_fn=sort_fn, **more)


if len(sys.argv) not in (5, 6):
    sys.exit(__doc__)
url, tokenizer, tasks, out = sys.argv[1:5]
limit = ["--limit", sys.argv[5]] if len(sys.argv) == 6 else []
api_models.Collator = SameBeginningTogether
sys.argv = ["lm-eval", "run", "--model", "local-completions", "--model_args",
            f"model=smollm2,base_url={url}/v1/completions,tokenizer={tokenizer},"
            "tokenizer_backend=huggingface,max_length=1024,timeout=1800,num_concurrent=1",
            "--tasks", tasks, "--output_path", out, "--log_samples", *limit]
cli_evaluate()
