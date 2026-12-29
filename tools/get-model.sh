#!/bin/sh
# Download Google's Gemma 4 E2B, the original of the model (models/gemma4/README.md), into DIRECTORY.
#
#     get-model.sh DIRECTORY
#
# 10 GB, always the same revision, and checked.  What is there already stays.
set -e
dir=$1
from=https://huggingface.co/google/gemma-4-E2B-it/resolve/4adf15748de9e1a0097b6274cee9c15836c41c37
[ -n "$dir" ] || { echo "usage: get-model.sh DIRECTORY"; exit 1; }
mkdir -p "$dir"
while read -r sum name; do
	if ! echo "$sum  $dir/$name" | sha256sum -c --status 2>/dev/null; then
		curl -fL --retry 5 --no-progress-meter -C - -o "$dir/$name" "$from/$name"
		echo "$sum  $dir/$name" | sha256sum -c
	fi
done <<END
1b28f3d2c3100f6c594754b81107428bd7b822a7f48272ca681dae9d2ec38330 config.json
ab26b2add729e6f645bd869f228f14190a06615538f3be6f7786f33d13d78ad2 tokenizer.json
2db5482b20d746879bb3ef79b5203e9075a2e2b98f54ec7c2f281c1477ddc550 model.safetensors
END
