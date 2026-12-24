---
name: git-sync
description: Sync the working branch with main. Run this at the start of every session before touching any code. Fast-forwards when nothing is unmerged, keeps unmerged commits, and handles the rare squash-merged PR.
---

# Git sync

PRs here are merged with true merge commits, so a merged branch is an
ancestor of `main` and syncing is normally a fast-forward.

## Procedure

1. `git fetch origin`
2. `git status --short` must be empty.  If not, stop and report.
3. `git log --oneline origin/main..HEAD` lists what is not on main.
   - **Empty** -> fast-forward and push:
     ```sh
     git merge --ff-only origin/main
     git push -u origin claude/custom-os-build-kUWVJ
     ```
   - **Unmerged work** -> `git merge --no-edit origin/main`, then push.
     Stop and report on conflicts.
   - **Subjects that match an already-merged PR** -> that PR was
     squashed.  Reset, keeping only the commits not in main:
     ```sh
     git checkout -B claude/custom-os-build-kUWVJ origin/main
     git cherry-pick <sha>...      # genuinely unmerged commits, if any
     git push -u origin claude/custom-os-build-kUWVJ --force-with-lease
     ```
4. Report: "branch is now N commit(s) ahead of main".
