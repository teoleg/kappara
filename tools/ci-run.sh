#!/bin/bash
# ci-run.sh COMMAND...
#
# Run one step of a workflow in .github/workflows.  When it fails at GitHub, its last lines become a
# note on the job (an "annotation"), under the name of the command.  So the reason of a failure
# can be read from the list of jobs, also where the job's log cannot be fetched:
#
#     gh api repos/OWNER/REPO/check-runs/JOB/annotations
#
# Anywhere else it only runs the command.
log=$(mktemp)
trap 'rm -f "$log"' EXIT
"$@" 2>&1 | tee "$log"
status=${PIPESTATUS[0]}
if [ "$status" -ne 0 ] && [ -n "$GITHUB_ACTIONS" ]; then
	# In a note, %0A is a new line, and % itself is written %25.  Colours and the bytes of a
	# terminal are taken out.  GitHub cuts a note that is too long: so first the lines that name
	# what failed, then the last 22 lines, each cut at 150 characters.
	clean() { tr -d '\r\000' | sed -e 's/\x1b\[[0-9;?]*[A-Za-z]//g' -e 's/%/%25/g' | cut -c1-150; }
	title=$(printf '%s' "$*" | tr '\n,:' '   ' | cut -c1-60)
	{ grep -E '^(smoke|check|test)[-a-z]*: |^make.*\*\*\* | error: |FAIL' "$log" | tail -n 6
	  echo '...'
	  tail -n 22 "$log"; } | clean \
		| awk -v title="$title" 'BEGIN { printf "::error title=%s::", title }
		                         { printf "%s%%0A", $0 }
		                         END { print "" }'
fi
exit "$status"
