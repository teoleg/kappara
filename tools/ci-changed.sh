#!/bin/sh
# ci-changed.sh
#
# Says what a push changed, for the first job of each workflow that tests kappara
# (.github/workflows/linux.yml, mac.yml and iphone.yml):
#
#     code=yes   a file changed that a compiler, a test or a job reads: every test runs
#     code=no    only documents changed: the short test in linux.yml, nothing in the others
#                (docs/BUILDING.md, "What a push starts")
#     app=yes    the app changed, or what the job for it runs: the app is built on a Mac and
#                tested in the simulated iPhone
#     app=no     nothing of the app changed: that job, app-on-mac, does not run
#     fetch=yes  the app's code that fetches the model changed, or the model: in the simulated
#                iPhone the app fetches the model itself, as on a phone, some 10 minutes
#     fetch=no   it did not: the model's two parts are put into the app's folder, from what
#                GitHub kept of an earlier run, or else by curl
#     store=yes  the number in ios/store is new, or what makes the build for the App Store is: the
#                test of the app also starts that build, on a simulated iPad, and takes a picture
#                of every screen, some 20 minutes more
#     store=no   neither is
#
# A document is a file under docs/ or .claude/, a manual page (man/*.txt), and every file whose
# name ends in .md.  Manual pages and documents are in the kernel file, as the manual and as what
# the model reads for tellme.  So kernel.yml, which asks nobody, builds it for them too, and that
# checks the pages (tools/check-pages.py); the short test runs make smoke-tellme with it.
#
# This commit is compared with the commit of the last run of the same workflow that passed on
# the branch, not with the push before.  A run that failed has shown nothing: what it was for is
# still to be tested, also when the next push changes only a document.  Each workflow asks for
# itself, so one that failed runs again while the others, which passed, do not.
#
# The file of another workflow is nobody's code but that workflow's: a push that changes only
# mac.yml starts the test on the Mac, and is to the others what a push without a change is.  But
# kernel.yml is code for all of them: it makes the kernel that they test.
#
# The app is the code under ios/, with the numbers in ios/release and ios/store that send a
# version to Apple, and the files from outside that it is compiled with (docs/APP.md, "What the app
# takes from kappara"; tools/check-border.py compares that list with APP below).  The job for it also
# reads its own scripts, the sums of the model, and its workflow, iphone.yml.  The kernel file
# is in the app too, and a push that changes only the kernel does not start that job: the same
# emulator runs that kernel on the ARM server in every run, and the job runs for each version that
# the phone gets, because the number is under ios/.
#
# What fetches the model is ios/app/ModelDownload.m with its header, and the project file,
# which says what the app may do while it is not in front.  The sums of the model are in
# models/gemma4/sha256.
#
# Whenever something is not clear every answer is yes: a run that was started by hand, a branch
# without a run that passed, a commit that is not here any more, GitHub without an answer.
#
# The answers go to standard output, and the reason to standard error and to the page of the
# run.  Away from GitHub, `tools/ci-changed.sh OLD [NEW]` compares two commits.

DOCUMENT='^docs/|^\.claude/|^man/[^/]*\.txt$|\.md$'
APP='^ios/|^cmd/(bigmodel|maths)\.h$|^include/kappara/(abi/elf|core/ftrace|io/model_req|io/modeldev|io/vt)\.h$|^uts/(aarch64/platform/virt\.h|os/io/vt\.c)$'
APP="$APP"'|^attic/raspi3b/font8x8\.c$|^include/kappara/arch/font8x8\.h$'
APP="$APP"'|^tools/(test-app|send-app|take-kernel|model-parts)\.sh$|^tools/(check-screens|echo-server|store-build)\.py$'
APP="$APP"'|^models/gemma4/sha256$|^\.github/workflows/iphone\.yml$'
FETCH='^ios/app/ModelDownload\.[mh]$|^ios/kappara\.xcodeproj/|^models/gemma4/sha256$'
STORE='^ios/store$|^tools/store-build\.py$'

# The file of the workflow that asks: .github/workflows/NAME.yml.  GitHub gives
# OWNER/REPO/.github/workflows/NAME.yml@REF; away from GitHub, or with a third argument, it is
# the one named there, and linux.yml without one.
workflow=${3:-${GITHUB_WORKFLOW_REF%@*}}
workflow=${workflow##*/}
workflow=${workflow:-linux.yml}

# answer CODE APP REASON [FETCH STORE]: without the last two they are what APP is
answer() {
	echo "code=$1"
	echo "app=$2"
	echo "fetch=${4:-$2}"
	echo "store=${5:-$2}"
	echo "ci-changed: code=$1 app=$2 fetch=${4:-$2} store=${5:-$2}: $3" >&2
	if [ -n "$GITHUB_STEP_SUMMARY" ]; then
		if [ "$1" = no ]; then echo "No code changed that this workflow tests.  ($3)"
		elif [ "$2" = no ]; then echo "Code changed, and nothing of the app.  ($3)"
		else echo "Code changed, the app too.  ($3)"; fi >> "$GITHUB_STEP_SUMMARY"
	fi
	exit 0
}

new=HEAD
if [ $# -ge 1 ]; then
	old=$1
	[ $# -ge 2 ] && new=$2
else
	[ "$GITHUB_EVENT_NAME" = push ] ||
		answer yes yes "started by '$GITHUB_EVENT_NAME', not by a push"
	runs="repos/$GITHUB_REPOSITORY/actions/workflows/$workflow/runs"
	old=$(gh api "$runs?branch=$GITHUB_REF_NAME&event=push&status=success&per_page=1" \
	             --jq '.workflow_runs[0].head_sha // empty' 2> /dev/null)
	[ -n "$old" ] || answer yes yes "no run that passed is known for $GITHUB_REF_NAME"
	passed=", the commit of the last run that passed"
fi

git cat-file -e "$old^{commit}" 2> /dev/null || answer yes yes "the commit $old is not here"
old="$(git rev-parse --short "$old")$passed"

# Without --no-renames a file that moved shows only where it is now.
list=$(mktemp)
trap 'rm -f "$list" "$list.all"' EXIT
git diff --name-only --no-renames "${old%%,*}" "$new" -- > "$list.all" 2> /dev/null ||
	answer yes yes "git could not compare ${old%%,*} and $new"
# The file of another workflow is not this workflow's code, but for the one that makes the kernel.
grep -v -E '^\.github/workflows/' "$list.all" > "$list"
grep -x -F -e ".github/workflows/$workflow" -e .github/workflows/kernel.yml "$list.all" >> "$list"

# changed PATTERN: is there a file of that name among them?
changed() { if grep -q -E "$1" "$list"; then echo yes; else echo no; fi; }

files=$(grep -c '' "$list")
other=$(grep -c -v -E "$DOCUMENT" "$list")
if [ "$other" -gt 0 ]; then
	first=$(grep -v -E "$DOCUMENT" "$list" | head -n 1)
	[ "$other" -gt 1 ] && first="$first and $((other - 1)) more"
	app=$(grep -v -E "$DOCUMENT" "$list" | grep -E "$APP" | head -n 1)
	[ -n "$app" ] || answer yes no "changed since $old: $first; nothing of the app"
	answer yes yes "changed since $old: $first; of the app: $app" "$(changed "$FETCH")" "$(changed "$STORE")"
fi
case $files in
0) answer no no "nothing that $workflow tests differs from $old" ;;
1) answer no no "changed since $old: one document and nothing else" ;;
*) answer no no "changed since $old: $files documents and nothing else" ;;
esac
