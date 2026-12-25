#!/bin/sh
# Download the original of the big model (models/smollm2/README.md) into DIRECTORY.
#
#     get-model.sh DIRECTORY
#
# 3.4 GB, always the same revision, and checked.  What is there already stays.
set -e
dir=$1
from=https://huggingface.co/HuggingFaceTB/SmolLM2-1.7B-Instruct/resolve/31b70e2e869a7173562077fd711b654946d38674
[ -n "$dir" ] || { echo "usage: get-model.sh DIRECTORY"; exit 1; }
mkdir -p "$dir"
while read -r sum name; do
	if ! echo "$sum  $dir/$name" | sha256sum -c --status 2>/dev/null; then
		curl -fL --retry 5 --no-progress-meter -o "$dir/$name" "$from/$name"
		echo "$sum  $dir/$name" | sha256sum -c
	fi
done <<END
994f50b16abb4ae00880baefe03c10260b5bd608d2bf586f7056ca05a534feea config.json
9ca9acddb6525a194ec8ac7a87f24fbba7232a9a15ffa1af0c1224fcd888e47c tokenizer.json
f55217be716b6a997b97b9d8d7eb6fad02e00858f5010ec24f64603c3a98a0e8 model.safetensors
END
