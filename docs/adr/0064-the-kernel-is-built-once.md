---
id: ADR-0064
title: The kernel is built once, and every platform takes that file
status: accepted
date: 2027-01-01
paths:
  - ".github/workflows/**"
  - "tools/take-kernel.sh"
  - "tools/ci-changed.sh"
---

# ADR-0064: The kernel is built once, and every platform takes that file

## Context

The owner, on 2027-01-01: "what i asked stop bulding same thing twice", "need to build for qemu, mac, iphone and
keep deply to aws and appstore releases", "we need to separate buikd for kernel which common for all platforms and
then ios is on top of it".

| | 2.0.41 | 2.0.56 | after this |
|---|---|---|---|
| Kernel compiled at GitHub | 3 times | 4 times | once |
| Gemma reads the new texts | once | twice | once |
| From the push to Apple | 25 min | 8½ min | about 9 min |

2.0.41 waited for every test before it was sent.  Since 2.0.43 nothing waits, and since then Gemma reads twice: that
came with `phone.yml`.  The kernels that "Linux QEMU" and "AWS image" test have no AI part at all.

## Decision

1. **A new workflow, "Kernel", builds the kernel: once for each push, always with the AI part.**  No other one
   builds it.

   ```
   Kernel          built once
    ├ Linux QEMU   all tests
    ├ Mac          starts it, runs test all
    ├ iPhone app   phone, App Store, tests
    └ AMI deploy   to AWS, when the owner starts it
   ```

2. **Every platform takes that file.**  `tools/take-kernel.sh` waits for the kernel of the same commit and fetches it:

   ```yaml
   - name: Take the kernel
     run: tools/take-kernel.sh
   ```

   The PC that runs the tests gets all files of that build.  So `make test` compiles only its own test programs.
   *Added on 2027-01-02, by the owner's word ("release utm file must be sharable with others"): the page of a release has
   that file packed for UTM too, which anybody can download and start.  Its name has the version ("version in a name also
   important"): `kappara-2.1.utm.zip`.*
3. **Before the file is handed over, it starts once in QEMU, up to the prompt.**  That takes about 10 seconds.  So
   the phone never gets a kernel that does not start.
4. **"To the phone" becomes a job of "iPhone app".**  It still waits for no test.
5. **"AWS image" goes.**  Its test moves into "AMI deploy", right before the image is sent.
6. **"Mac" is new.**  It builds nothing.  It takes the same file, starts it in QEMU on a Mac with an Apple chip, and
   runs `test all`.  This is QEMU on a Mac, not a Mac app.
7. **The app's emulator is tested once**, on the ARM server, and no longer on the PC too.
8. **Claude builds no kernel on its own computer.**  `CLAUDE.md` gets this rule: "The kernel is built once, at GitHub".

In kappara and in the app nothing changes.

## Files

- new: `.github/workflows/kernel.yml`, `.github/workflows/mac.yml`, `tools/take-kernel.sh`
- changed: `.github/workflows/linux.yml`, `iphone.yml`, `deploy.yml` and `release.yml` there, `tools/ci-changed.sh`,
  `ios/release` (58)
- gone: `.github/workflows/phone.yml`, `.github/workflows/aws.yml`
- texts: `CLAUDE.md`, `README.md` (the badges), `docs/BUILDING.md`, `docs/APP.md`, `docs/AWS.md`, `docs/ADR.md`, a line
  in ADR-0028, this ADR and its link

## Tests

At GitHub, with the push:

- **Kernel**: it builds, Gemma has read every text, it starts.  2 to 8 minutes, by how many texts are new.
- **Linux QEMU**: today's tests, with that file.  9 minutes.
- **Mac**: it starts on a Mac and `test all` passes.  A few minutes.  It has never run before.
- **iPhone app**: today's tests, and 2.0.58 reaches Apple.  24 minutes.

On Claude's computer, and nothing is compiled there:

- A program reads the workflow files and finds typing mistakes.  1 second.
- `make -n test` in a second copy, with the files of the last build.  It only lists what it would do.  No kernel file
  may be in the list.  1 minute.

Not tried: the deploy to AWS and a release.  They run only when the owner starts them.

The owner checks: 2.0.58 arrives and looks like 2.0.57.

## Consequences

- "Linux QEMU" waits for the kernel.  With as many new texts as in 2.0.56 its result comes about 7 minutes later.
- When "Kernel" fails, nothing else runs for that push.
- "Kernel" does not run on `main`, as the other workflows today.  "AMI deploy" started there builds the kernel itself.
- A push no longer shows whether the AWS image starts.  The next deploy does, before anything is sent.
- GitHub lists a workflow as long as one of its old runs is there.  So "Apple chip", "Gemma in the app", "Probe",
  "AWS image" and "To the phone" stay in the list until their 125 runs are deleted.
- For a release made from 2.0.57 or older, GitHub wants the tag made by hand.

## Alternatives

- **One workflow for everything.**  No waiting between workflows.  But then there is one badge for all platforms, and
  the kernel's result waits for the iPhone.
- **Each platform builds its own kernel, as today.**  No hand-over.  The same work four times.

## When it was built

- The `Makefile` and `tools/test-files.py` changed too, by one name each: what belongs to git is not in `/usr/src`, and
  so `tools/take-kernel.sh` is not.  `docs/APPSTORE.md` needed no change.
- Claude does not build this version at home once more.  Its texts are new, so the model would read them here too.
- **One job still compiles the kernel a second time**: `big`, which runs only for a new language model.  "Kernel" needs
  the published model, and `big` makes the one that is to be published.  So it no longer waits for the tests, which need
  the kernel of "Kernel".
- `take-kernel.sh` asks GitHub every 15 seconds whether the kernel is there.  GitHub can also start a workflow when
  another one has ended (`workflow_run`), but then it takes the workflow's file from `main`, and the result belongs to
  no commit of the branch.
- Three pushes in a row: "Kernel" works on the first, the third waits, and GitHub drops the second.
- A push with only documents lets the model read too, because documents are in the kernel file.
- The PC still compiles the app's emulator: `smoke-jobs` and `smoke-clock` use it.
- "To the phone" is called `testflight` now, as it was up to 2.0.42.  A start by hand no longer sends the app.  When
  the sending fails, GitHub's "Re-run failed jobs" does it again with the same kernel.
- "Mac" needs a free Mac with an Apple chip, and GitHub has few.  In December a job for one was dropped after 15
  minutes of waiting.  When that happens the badge is red, and kappara has no fault.
- The whole index takes the model about two hours, not half an hour as the workflows said.  So every job that takes the
  kernel may wait up to three hours.
