#!/bin/sh
# ci-changed.sh
#
# Says what a push changed, for the first job of .github/workflows/build.yml:
#
#     code=yes   a file changed that a compiler, a test or a job reads: every test runs
#     code=no    only documents changed: the short test (docs/BUILDING.md, "What a push starts")
#
# A document is a file under docs/ or .claude/, a manual page (man/*.txt), and every file whose
# name ends in .md.  Manual pages and documents are in the kernel file, as the manual and as what
# tellme searches, so the short test still builds, which checks the pages
# (tools/check-pages.py), and asks tellme its questions (make smoke-tellme).
#
# This commit is compared with the commit of the last run that passed on the branch, not with
# the push before.  A run that failed has shown nothing: what it was for is still to be tested,
# also when the next push changes only a document.
#
# Whenever something is not clear the answer is code=yes: a run that was started by hand, a pull
# request, a branch without a run that passed, a commit that is not here any more, GitHub
# without an answer.
#
# The answer goes to standard output, and the reason to standard error and to the page of the
# run.  Away from GitHub, `tools/ci-changed.sh OLD [NEW]` compares two commits.

DOCUMENT='^docs/|^\.claude/|^man/[^/]*\.txt$|\.md$'

answer() {
	echo "code=$1"
	echo "ci-changed: code=$1: $2" >&2
	if [ -n "$GITHUB_STEP_SUMMARY" ]; then
		if [ "$1" = no ]; then echo "Only documents changed: the short test.  ($2)"
		else echo "Every test runs.  ($2)"; fi >> "$GITHUB_STEP_SUMMARY"
	fi
	exit 0
}

new=HEAD
if [ $# -ge 1 ]; then
	old=$1
	[ $# -ge 2 ] && new=$2
else
	[ "$GITHUB_EVENT_NAME" = push ] ||
		answer yes "started by '$GITHUB_EVENT_NAME', not by a push"
	runs="repos/$GITHUB_REPOSITORY/actions/workflows/build.yml/runs"
	old=$(gh api "$runs?branch=$GITHUB_REF_NAME&event=push&status=success&per_page=1" \
	             --jq '.workflow_runs[0].head_sha // empty' 2> /dev/null)
	[ -n "$old" ] || answer yes "no run that passed is known for $GITHUB_REF_NAME"
	passed=", the commit of the last run that passed"
fi

git cat-file -e "$old^{commit}" 2> /dev/null || answer yes "the commit $old is not here"
old="$(git rev-parse --short "$old")$passed"

# Without --no-renames a file that moved shows only where it is now.
list=$(mktemp)
trap 'rm -f "$list"' EXIT
git diff --name-only --no-renames "${old%%,*}" "$new" -- > "$list" 2> /dev/null ||
	answer yes "git could not compare ${old%%,*} and $new"

files=$(grep -c '' "$list")
other=$(grep -c -v -E "$DOCUMENT" "$list")
if [ "$other" -gt 0 ]; then
	first=$(grep -v -E "$DOCUMENT" "$list" | head -n 1)
	[ "$other" -gt 1 ] && first="$first and $((other - 1)) more"
	answer yes "changed since $old: $first"
fi
case $files in
0) answer no "nothing differs from $old" ;;
1) answer no "changed since $old: one document and nothing else" ;;
*) answer no "changed since $old: $files documents and nothing else" ;;
esac
