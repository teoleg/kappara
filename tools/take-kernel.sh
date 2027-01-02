#!/bin/bash
# take-kernel.sh [all]
#
# Fetch the kernel that the workflow "Kernel" builds for this commit (.github/workflows/kernel.yml),
# as build/kernel.img, for a job of another workflow.  When it is not ready yet, this waits for it.
# When that build failed, this fails too.
#
# With `all` it fetches all files of that build, for a Linux machine.  Then make finds nothing of
# kappara to compile, only programs for the tests:
#
#     make -o build/kernel.img -o build/version.h test
#
# -o: take this file as it is.  Without it make looks at the kernel's sources again, and writes
# version.h again at every start.
#
# GitHub can also start a workflow when another one has ended.  But then it takes the workflow's file
# from `main`, and the result belongs to no commit of the branch.  So this asks: every 15 seconds,
# and after ten minutes once a minute.  GitHub answers a repository 1000 questions an hour, and up
# to six jobs of a push wait here.
#
# It needs GH_TOKEN, with `actions: read`.

at=repos/$GITHUB_REPOSITORY/actions
if [ "${1:-}" = all ]; then name=build; else name=kernel; fi
fail() { echo "::error title=No kernel::$1"; exit 1; }

run= state= there=
for (( try = 0; ; try++ )); do
	# How is that build?  Every fourth time.  When GitHub gives no answer, the last one stays.
	if [ $((try % 4)) = 0 ]; then
		if answer=$(gh api "$at/workflows/kernel.yml/runs?head_sha=$GITHUB_SHA&per_page=1" \
		               --jq '.workflow_runs[] | "\(.id) \(.status) \(.conclusion)"') && [ -n "$answer" ]; then
			read -r run state <<< "$answer"
		fi
		echo "take-kernel: run ${run:-not there yet} of \"Kernel\": ${state:--}"
	fi
	if [ -z "$run" ]; then
		[ $try -lt 40 ] || fail "\"Kernel\" has no run for the commit $GITHUB_SHA"
	elif there=$(gh api "$at/runs/$run/artifacts?name=$name" --jq .total_count); then
		if [ "$there" -ge 1 ]; then break; fi
		case $state in
		"completed success") fail "GitHub does not keep the files of run $run any more; start \"Kernel\" again" ;;
		completed*) fail "\"Kernel\" ended without one: run $run, $state" ;;
		esac
	fi
	sleep $((try < 40 ? 15 : 60))
done

mkdir -p build
for try in 1 2 3; do
	gh run download "$run" -R "$GITHUB_REPOSITORY" -n $name -D build && break
	[ $try != 3 ] || fail "GitHub did not hand over the files of run $run"
	sleep 10
done
if [ $name = build ]; then
	tar -xf build/build.tar && rm build/build.tar || fail "the files of run $run cannot be unpacked"
	# make goes by the age of files.  These are older than the sources, which came here a moment ago.
	# Now all of them are newer, and equally old.
	touch build/now
	find build -exec touch -h -r build/now {} +
	rm build/now
fi
echo "take-kernel: build/kernel.img of run $run, sum and bytes: $(cksum < build/kernel.img)"
