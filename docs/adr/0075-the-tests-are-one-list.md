---
id: ADR-0075
title: The tests are one list, and only the owner changes it
status: accepted
date: 2027-01-02
paths:
  - ".github/workflows/**"
  - "Makefile"
  - "cmd/test.c"
  - "tools/adr-gate.py"
  - "tools/ci-changed.sh"
  - "tools/test-app.sh"
  - "tools/test-emu-model.py"
  - "tools/test-status.c"
---

# ADR-0075: The tests are one list, and only the owner changes it

## Context

- The rule in `CLAUDE.md` says that an ADR names each test.  Four ADRs after it (0065, 0067, 0070, 0074) said only "GitHub's
  usual tests", and nothing said which those are.  ADR-0073 named one start on an iPad, and three were built.
- Two Macs each prepared the simulated iPhone, built the app and loaded Gemma: 18 of their 26 and 33 minutes.
- The owner: "u starting phone 2 times each 20 min long why cant u do it once? also i sidnt provide eact test i suspect u have
  a lot of diolicTed tests", "i set to put rule in adr to control exCly wjat to test and u did it again.... added sruff
  without my ok".

## Decision

1. **The list stands here.**  Nothing else runs, at GitHub or on Claude's computer.  An ADR that needs a test more names it,
   and with the owner's yes it comes into this list.
2. **A script enforces it.**  `tools/adr-gate.py` looks at each commit before it is made and before it is sent.  It reads which
   tests the workflows, `Makefile`, `tools/test-app.sh` and `cmd/test.c` have, and refuses the commit when
   - one of them is not on the list,
   - one on the list does not run any more,
   - the list changes, and the last line of the message is not in the owner's words (`Owner-said: "..."`).
3. **The phone is prepared once.**  One Mac, and 11 starts of the app in place of 24.
4. **`check-status` is repaired.**  It failed for 2.0.66.  One core called another one while that one was still at work for the
   call before.  The app keeps the newer call, as it has to, and the check forgot it:

```c
 	case IRQ_HANDLER_ENTRY:
+		core_of[c].called = e->a[0] == 4 ? core_of[c].callers : 0;	/* what it is at work for */
+		if (e->a[0] == 4) core_of[c].callers = 0;			/* who calls from now on waits */
 	case IRQ_HANDLER_EXIT:
-		if (core_of[c].kind == 4) core_of[c].callers = 0;
```

## The list

The times are GitHub's for `92d2751`, on 2 January 2027.  Those of the app are worked out from the same run.

### Kernel: `kernel.yml`, for each push, 2 minutes

| Job or test | What it does | Time |
|---|---|---|
| `kernel` | Builds kappara, and Gemma reads the texts that are new | 2 min |
| `model-check`, `check-loops` | Only when a text is new: does this machine compute Gemma exactly as the others do? | 5 s |
| `qemu-system-aarch64` | kappara starts once, up to its prompt | 5 s |
| `index` | Keeps what Gemma has read, when a text was new | 10 s |

### Linux QEMU: `linux.yml`, for each push, 10 minutes, 4 of them to install tools

| Job or test | What it does | Time |
|---|---|---|
| `changed` | Did only documents change?  Then only `smoke-tellme` runs | 10 s |
| `build-and-test`, `test` | Runs all of these, one after the other | |
| `phonetest` | Packs a small program for UTM on the phone.  It tests nothing here | 1 s |
| `smoke-ftp` | A program goes to kappara by FTP and back, and runs there | 11 s |
| `smoke-sdk` | A program and a library from outside, built with the SDK | 12 s |
| `smoke-linux`, `smoke-linux-mmap` | Two programs of Linux | 22 s |
| `smoke-tcp` | kappara connects to a server outside | 10 s |
| `smoke-telnet` | The shell from another computer | 45 s |
| `smoke-loss` | TCP while packets get lost or change places | 34 s |
| `smoke-tellme` | `man`, `teach`, `halt`, and `tellme` without a model, on three kinds of CPU | 21 s |
| `smoke-disk`, `check-kfs` | `/home` after a crash, and the file system alone with a disk that stops at any moment | 63 s |
| `smoke-files`, `check-text` | `cp`, `mv`, `vi` and `ked` lose nothing | 8 s |
| `smoke-load` | `load all` | 42 s |
| `smoke-model` | The model's memory, with a model of 5 MB | 30 s |
| `smoke-jobs` | `&`, Ctrl-Z, `jobs`, `fg`, `bg` | 23 s |
| `smoke-clock` | The calendar, and the clock with a time server | 10 s |
| `smoke-terminal` | Ctrl-X 2 and back | 9 s |
| the last step of `test` | `test all`, the self-tests below, once, on a CPU with SVE | 30 s |
| `big`, `smoke-big`, `model-check`, `check-loops`, `phone` | Only for a new Gemma, `models/gemma4/release`: makes it, tests it, and keeps it at GitHub | hours |

### Mac: `mac.yml`, for each push with code, 3 minutes

| Job or test | What it does | Time |
|---|---|---|
| `changed` | As above | 10 s |
| `qemu`, `smoke-boot` | kappara starts in QEMU with 4 CPUs, and runs `test all` once | 50 s |

### iPhone app: `iphone.yml`

| Job or test | What it does | Time |
|---|---|---|
| `changed` | As above, and did the app change? | 10 s |
| `testflight` | Sends the app to the phone, when `ios/release` has a new number.  It waits for no test | 4 min |
| `emulator-on-arm` | For each push with code: the app's machine on an ARM server, with the tests down to `smoke-emu-model` | 7 min |
| `emu-speed` | How fast this machine is | 5 s |
| `model-check`, `check-loops` | Does this chip compute Gemma exactly as the others do? | 5 s |
| `smoke-emu` | Single instructions as in QEMU.  Then `test all` once and 500,000 changes of the scheduler with 4 CPUs, `man`, a disk, the network, and a window of 46 columns | 60 s |
| `check-vt` | The app's terminal alone | 5 s |
| `check-status` | The app's Scheduler and Files alone: what they draw from what kappara says | 40 s |
| `check-memtest`, `smoke-net` | The memory test, and the machine's network alone | 15 s |
| `smoke-emu-model` | `tellme` with Gemma: one question after the other, one stopped, two at the same moment, and two with `test model` beside them | 3 min |
| `app-on-mac`, `test-app.sh` | When the app changed: the app in the simulated iPhone, with the starts below | 13 min |
| `kernel-tests`, `app-store` | Only for the App Store, `ios/store`: waits for Linux QEMU, then sends the app | 5 min |

### The starts of the app: `tools/test-app.sh`

| Start | What it does | Time |
|---|---|---|
| `prompt` | The terminal, and a file in `/home` | 10 s |
| `bigger`, `smaller` | The size of the letters, kept until the next start | 20 s |
| `dashboard` | kappara restarts.  Then all 15 screens under load, and every number is compared with kappara's | 2.4 min |
| `eevdf` | Scheduler: Snapshot and Play, with System V and with EEVDF, and every text | 1 min |
| `calls` | Files, Flow: one `read()` down to the driver | 40 s |
| `switch` | The key that changes the scheduler | 15 s |
| `looks` | Opens the dashboard 12 times | 1 min |
| `guests` | telnet and FTP from outside | 11 s |
| `green` | The green look | 12 s |
| `vi` | The files, the scheduler and the green look are still there at the next start | 14 s |
| `pad`, `pad-overview`, `pad-model` | Only for the App Store: that build on a simulated iPad | 20 min |
| `fetch` | Only when the code that fetches Gemma changed: the app fetches it itself | 10 min |
| `key` | Only by hand: a question to Gemma with the key `tellme` | 10 min |

When the simulated iPhone itself crashes before the app has written a word, the script starts it again, and then that start
of the app.  It does so once in each run.  When the app crashes, the test fails.

### `test all`, the self-tests: `cmd/test.c`

`fork`, `wait`, `sig`, `sigpriv`, `mask`, `segv`, `pipe`, `pipework`, `malloc`, `udp`, `pktfilt`, `tcp`, `tcpmulti`, `tcpbig`,
`dl`, `mmap`, `badptr`, `fp`, `sve`, `cpus`, `sigcpu`, `model`, `mknod`, `rename`, `tid`, `push`, `munmap`, `threads`, `tcpfind`,
`turn`, `tcpidle`, `jobs`, `slabs`, `dispq`, `queues`, `eevdf`, `pipefull`, `clock`, `poll`.  What each of them does stands above it
in that file.

### AMI deploy: `deploy.yml`, only by hand

| Job or test | What it does | Time |
|---|---|---|
| `ami`, `smoke-ami` | Starts the image for AWS as Amazon does, with `test all`, before it is sent there | not measured |

### The page of a release: `release.yml`, only for a release

| Job or test | What it does | Time |
|---|---|---|
| `release` | Makes the page.  It tests nothing | not measured |

### Not at GitHub by itself: `Makefile`

| Test | What it does | Time |
|---|---|---|
| `check-border` | In every build, with the check of the manual pages: does a file cross the border between kappara and the app? | 1 s |
| `phonetest-run` | Only by hand: the small program for UTM, in QEMU | not measured |

### The programs behind the tests: `tools/`

`check-border.py`, `check-pages.py`, `check-screens.py`, `test-app.sh`, `test-big.py`, `test-calendar.c`, `test-clock.py`,
`test-emu-model.py`, `test-emulator.py`, `test-files.py`, `test-jobs.py`, `test-kfs.c`, `test-loops.c`, `test-loss.py`,
`test-memtest.c`, `test-modeld.py`, `test-net.c`, `test-status.c`, `test-telnet.py`, `test-terminal.py`, `test-text.c`,
`test-vt.c`, `test-window.py`.

## What goes

| What | Why |
|---|---|
| The second Mac | It prepared everything again: 18 minutes |
| `calm`, `scheduler`, `replay`, `grey` | They are in `dashboard` and `eevdf` |
| `overview` | It is in `switch` |
| `net`, `room`, `files` | `smoke-emu`, `check-memtest` and `check-status` test the same |
| `bold`, `green-kc` | They were for pictures that nobody takes now.  `vi` looks whether the green look was kept |
| `mini`, `mini-scheduler`, `mini-files` | A simulated iPad mini.  The owner has a real one |
| Gemma in the app's test, 10 minutes | The test asks it nothing, and `smoke-emu-model` does |
| The build for the App Store at each push | `app-store` makes its own |
| 4 of 7 runs of `test all` | Each platform keeps one: Linux, the Mac, and the app's machine |

## Consequences

- A push that changes the app is through in about 13 minutes, not 26 and 33.  That is worked out, not yet measured.
- Nobody sees the app on an iPad before the owner does.  That start did find a fault, the "no answer" of 2.0.65.
- Whether the app finds Gemma's file shows only on the phone.
- The script sees names, not contents: it does not notice when a test does more than before.  That stays with Claude.

## Alternatives

- **Two Macs, with fewer starts each.**  Both would still prepare everything, and the owner asked to do that once.
- **A rule without a script.**  It was there, and it was not kept.

## Files

| What | Files |
|---|---|
| what GitHub runs | `.github/workflows/iphone.yml`, `tools/ci-changed.sh` |
| the tests | `tools/test-app.sh`, `Makefile`, `tools/test-emu-model.py`, `tools/test-status.c`, `tools/check-screens.py` |
| the script | `tools/adr-gate.py` |
| texts | `CLAUDE.md`, `docs/BUILDING.md`, `docs/APP.md`, `docs/APPSTORE.md`, `docs/ADR.md`, this ADR and its link |

## Tests of this change

1. The script refuses three commits that are made up for it: one with a new start of the app, one with a new test in
   `Makefile`, one that changes the list without the owner's words.  A usual one passes.  Seconds.
2. `make check-status` here, about a minute: the repair.
3. One run at GitHub.  It shows the real times.  Nothing new goes to the phone.

## When it was built

- `check-status` had a second fault, which showed while the repair was tested.  It compares two records of the same second.
  An interrupt in the last 2 ms of a record has no consequences in it, and the check knew that of one record only.  Now it
  knows it of both.
- `tools/check-screens.py` was not in this ADR at first.  Without Gemma the card on Overview shows no speeds, and the
  script asked for them.
- The owner said yes to these two before they went in: "yes finish the workflow adr, then show the scheduler adr".
- In `smoke-emu-model`, `test model` stands where `test all` ran beside two questions.  It is one of the 39, and asks Gemma
  too, so that three texts want it at the same moment, as before.
- The first run at GitHub: Kernel 2:26, Mac 3:11, Linux QEMU 8:48 and the ARM server 6:56 minutes, all passed.
  `app-on-mac` failed at its first start, before the app had written a word: "The system shell (SpringBoard) probably
  crashed".  That is the simulated iPhone itself.  So the script starts it again now, once in each run (the owner: "yes to
  both, build 76 and push to the phone").
- The first whole run of `app-on-mac`, with version 2.0.67: 11:08 minutes until the kernel was there, then 6:58 for the
  build and the 11 starts.  No start had to be repeated.
