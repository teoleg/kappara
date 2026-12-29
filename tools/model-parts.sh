#!/bin/sh
# The model file in the two parts in which it is published (models/gemma4/README.md): MODEL, which
# is kept in memory, and MODEL.2, the table of which only the rows of the tokens in use are read.
# Each is under the 2 GB that GitHub takes for a file.  Put after one another they are the whole file.
#
#     model-parts.sh sums WHOLE         the two lines of models/gemma4/sha256 for this file
#     model-parts.sh check WHOLE        is it the file of models/gemma4/sha256?
#     model-parts.sh split WHOLE DIR    write DIR/gemma4.model and DIR/gemma4.model.2
#     model-parts.sh fetch WHOLE        download the published parts, check them, join them
#     model-parts.sh parts DIR          download the published parts into DIR and check them
set -e
here=$(dirname "$0")/../models/gemma4
at=https://github.com/teoleg/kappara/releases/download/phone
what=$1 whole=$2
# A Mac has no sha256sum.  Its shasum reads and writes the same lines.
if [ "$(uname)" = Darwin ]; then sha256="shasum -a 256"; else sha256=sha256sum; fi
# Where the table starts: struct big_file, records.
table() { od -An -tu8 -j112 -N8 "$whole" | tr -d ' '; }
first() { head -c "$(table)" "$whole"; }
second() { tail -c +"$(($(table) + 1))" "$whole"; }
sums() {
	echo "$(first | $sha256 | cut -d' ' -f1)  gemma4.model"
	echo "$(second | $sha256 | cut -d' ' -f1)  gemma4.model.2"
}
# parts DIR: the two published parts in DIR, and they are the model of models/gemma4/sha256.
parts() {
	mkdir -p "$1"
	for name in gemma4.model gemma4.model.2; do
		curl -fL --retry 5 --no-progress-meter -o "$1/$name" "$at/$name"
	done
	(cd "$1" && $sha256 -c) < "$here/sha256" && return
	echo "model-parts: the published parts are not the model of models/gemma4/sha256."
	echo "model-parts: published is release $(curl -fsSL "$at/release.txt" || echo '?')," \
	     "and this source wants release $(cat "$here/release")."
	echo "model-parts: when the two differ, CI is still making or publishing the new model" \
	     "(the jobs big and phone).  Fetch again after that."
	rm -f "$1/gemma4.model" "$1/gemma4.model.2"
	exit 1
}
case $what in
sums)
	sums ;;
check)
	sums | cmp -s - "$here/sha256" || {
		echo "model-parts: $whole is not the file of models/gemma4/sha256.  It has:"; sums; exit 1; } ;;
split)
	mkdir -p "$3"
	first > "$3/gemma4.model"
	second > "$3/gemma4.model.2" ;;
fetch)
	dir=$(dirname "$whole")/parts
	parts "$dir"
	cat "$dir/gemma4.model" "$dir/gemma4.model.2" > "$whole"
	rm -r "$dir" ;;
parts)
	parts "$2" ;;
*)
	sed -n '2,10p' "$0"; exit 1 ;;
esac
