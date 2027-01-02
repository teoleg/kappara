# Decisions: how kappara uses ADRs

An ADR, an architecture decision record, is a short text about one decision that is expensive to
undo: what the situation was, what was decided, what follows from it, and what was turned down.
kappara has them in [`docs/adr/`](adr).

## Why

The code says what the system does.  It does not say why, or what must not be changed without
thinking again.  Much of kappara is written with Claude Code, which starts each session without a
memory of the last one.  A decision that is only in a chat is lost.

## The decisions

| | Decision | Status |
|---|---|---|
| [0001](adr/0001-adrs-are-path-scoped-rules.md) | An accepted ADR is a rule linked into `.claude/rules` | accepted |
| [0002](adr/0002-fp-state-allocated-on-first-use.md) | Floating point registers are saved only for threads that use them | accepted |
| [0003](adr/0003-kfs-v3-extents-and-4k-blocks.md) | A new disk format for bigger files | accepted |
| [0004](adr/0004-sve-state-allocated-on-first-use.md) | The same as 0002 for the wide vectors of SVE | accepted |
| [0005](adr/0005-model-in-the-kernel-file.md) | The language model is a part of the kernel file, mapped through `/dev/weights` | accepted |
| [0006](adr/0006-only-the-first-cpu-runs-the-kernel.md) | Only the first CPU runs the kernel | accepted |
| [0007](adr/0007-own-emulator-and-ai-device.md) | The iPhone app has an emulator of its own, and the model is a device | accepted |
| [0008](adr/0008-programs-reach-only-their-own-memory.md) | A program reaches only its own memory, and a bad address never stops the kernel | accepted |
| [0009](adr/0009-signals-reach-computing-programs.md) | A signal also reaches a program that only computes | accepted |
| [0010](adr/0010-tcp-answers-every-segment.md) | TCP answers every segment that carries data, and notices a refusal | accepted |
| [0011](adr/0011-no-command-loses-part-of-a-file.md) | No command loses part of a file without saying so | accepted |
| [0012](adr/0012-tcp-asks-a-full-receiver.md) | TCP asks a full receiver whether there is room again | accepted |
| [0013](adr/0013-router-answers-about-room.md) | The app's router answers when it is asked whether it has room again | accepted |
| [0014](adr/0014-the-model-answers-in-its-own-words.md) | A newer model answers in its own words, when kappara's texts hold the answer | accepted |
| [0015](adr/0015-each-program-has-its-own-text-at-the-model.md) | Each program at the model device has a text of its own, and a second one waits | accepted |
| [0016](adr/0016-router-confirms-with-a-number-that-is-accepted.md) | The app's router confirms with a number that the other side accepts | accepted |
| [0017](adr/0017-every-commit-names-the-owners-yes.md) | Every commit names the owner's yes, and a script checks it | accepted |
| [0018](adr/0018-device-files-can-be-made-and-removed.md) | Device files can be made and removed: `mknod`, and `strsetup` after Digital UNIX | accepted |
| [0019](adr/0019-the-models-device-is-a-stream.md) | The model's device is a stream like the others: a driver, a pushed module, messages, a queue | accepted |
| [0020](adr/0020-a-threads-number-is-used-again.md) | A thread's number is used again, and a thread is found whatever its number | accepted |
| [0021](adr/0021-a-program-takes-again-what-it-gave-back.md) | A program can take again what it gave back: addresses of `mmap`, stacks of threads | accepted |
| [0022](adr/0022-tcp-finds-a-connection-by-its-four-numbers.md) | TCP finds a connection by its four numbers, and an accepted connection stands on its own | accepted |
| [0023](adr/0023-a-module-is-put-on-a-stream-in-one-place.md) | A module or driver is put on a stream and taken off in one place, and a queue that goes is off the list of service routines first | accepted |
| [0024](adr/0024-streams-takes-its-memory-from-caches-of-its-own.md) | STREAMS takes its memory from caches of its own, a message is one object, and a slab that is not needed goes back | accepted |
| [0025](adr/0025-a-waiting-thread-gets-the-priority-of-one-that-slept.md) | A thread that has waited a second for a CPU gets the priority of one that slept | accepted |
| [0026](adr/0026-tcp-counts-data-as-sent-before-it-sends-it.md) | TCP counts data as sent before it sends it, and takes no confirmation of bytes it never sent | accepted |
| [0027](adr/0027-the-model-answers-every-question.md) | The model answers every question, from kappara's texts and from what it learned | accepted |
| [0028](adr/0028-the-model-indexes-the-texts-itself.md) | The model indexes kappara's texts, finds them by that index, and says whether they help | accepted |
| [0029](adr/0029-gemma-learns-kappara-from-its-documents-and-code.md) | Gemma learns kappara from its documents and its code | accepted |
| [0030](adr/0030-the-shell-runs-jobs-in-the-background.md) | The shell runs jobs in the background, and Ctrl-Z stops one | accepted |
| [0031](adr/0031-floating-point-in-every-program.md) | Floating point in every program, without a flag | accepted |
| [0032](adr/0032-the-scheduler-writes-down-its-steps-when-somebody-looks.md) | The scheduler writes down its steps when somebody looks | accepted |
| [0033](adr/0033-once-a-second-busy-programs-go-back-up-to-25.md) | Once a second, busy programs go back up to 25 | accepted |
| [0034](adr/0034-a-second-scheduler-eevdf-and-a-switch.md) | A second scheduler, EEVDF, and a switch between the two | accepted |
| [0035](adr/0035-corrections-after-an-outside-review.md) | Corrections after an outside review | accepted |
| [0036](adr/0036-the-choice-of-scheduler-is-kept.md) | The choice of scheduler is kept in /etc/scheduler.conf | accepted |
| [0037](adr/0037-a-full-pipe-makes-its-writer-wait.md) | A full pipe makes its writer wait, or says EAGAIN | accepted |
| [0038](adr/0038-streams-get-system-v-flow-control-in-small-steps.md) | Streams get System V's flow control, in five small steps | proposed |
| [0039](adr/0039-a-message-block-comes-first.md) | A message block comes first, as in System V | accepted |
| [0040](adr/0040-a-turn-goes-by-also-when-nobody-waits.md) | With EEVDF a turn goes by also when nobody waits | accepted |
| [0041](adr/0041-kappara-knows-the-time.md) | kappara knows the time: clock chip, kernel clock, ntpd, time zone | accepted |
| [0042](adr/0042-the-iphone-is-one-more-machine.md) | The iPhone is one more machine: kappara and the app meet only at the devices | accepted |
| [0043](adr/0043-a-huge-number-cannot-freeze-the-kernel.md) | A huge number in a terminal code cannot freeze the kernel | accepted |
| [0044](adr/0044-a-program-waits-with-poll.md) | A program waits with poll, and what it waits for wakes it | accepted |
| [0046](adr/0046-a-console-comes-back-with-its-cursor-and-its-colour.md) | A console comes back with its cursor and its colour | accepted |
| [0047](adr/0047-kappara-writes-down-its-interrupts.md) | kappara writes down its interrupts, and the app shows them | accepted |
| [0048](adr/0048-kappara-shows-its-interrupt-table.md) | kappara shows its interrupt table | accepted |
| [0049](adr/0049-kappara-says-which-process-each-irq-woke.md) | kappara says which process each IRQ woke | accepted |
| [0051](adr/0051-the-cpu-page-shows-the-irq-table.md) | the CPU page shows the IRQ table | accepted |
| [0052](adr/0052-the-replay-shows-one-irq-at-a-time.md) | the replay shows one IRQ at a time | accepted |
| [0053](adr/0053-the-replay-shows-which-core-called.md) | the replay shows which core called | accepted |
| [0054](adr/0054-files-and-disks-get-a-tab-of-their-own.md) | files and disks get a tab of their own | accepted |
| [0055](adr/0055-vfs-has-system-vs-table-of-file-systems.md) | VFS has System V's table of file systems | accepted |
| [0056](adr/0056-proc-layers-says-what-a-read-goes-through.md) | `/proc/layers` says what a read goes through | accepted |
| [0057](adr/0057-proc-buf-says-what-is-in-the-buffers.md) | `/proc/buf` says what is in the 64 buffers | accepted |
| [0058](adr/0058-the-last-answers-lists-only-answers.md) | "The last answers" lists only answers | accepted |
| [0059](adr/0059-proc-extents-says-which-blocks-are-whose.md) | `/proc/extents` says which blocks of a disk are whose | accepted |
| [0060](adr/0060-the-sums-in-proc-slabinfo.md) | the sums in `/proc/slabinfo` stand under their columns | accepted |
| [0061](adr/0061-play-shows-the-way-of-each-block.md) | Play shows the way of each block, from `/proc/bio` | superseded |
| [0062](adr/0062-calls-shows-one-read-from-top-to-bottom-and-back.md) | Calls shows one `read()` from top to bottom and back | accepted |
| [0063](adr/0063-snapshot-shows-one-file-and-its-blocks.md) | Snapshot shows one file and its blocks | accepted |
| [0064](adr/0064-the-kernel-is-built-once.md) | The kernel is built once, and every platform takes that file | accepted |
| [0065](adr/0065-ftrace-as-in-linux-in-every-kernel.md) | ftrace as in Linux, in every kernel | accepted |
| [0066](adr/0066-vfs-stands-over-the-streams.md) | VFS stands over the streams | accepted |
| [0067](adr/0067-ftrace-shows-events.md) | ftrace shows events | accepted |
| [0068](adr/0068-an-event-is-an-empty-instruction.md) | While nobody asks, an event is an empty instruction | accepted |
| [0069](adr/0069-a-second-is-a-second.md) | A second is a second, also when the clock comes late | accepted |
| [0070](adr/0070-ping-says-how-long-it-took.md) | ping says how long the answer took, and can run until Ctrl-C | accepted |
| [0071](adr/0071-a-late-clock-counts-for-what-is-missing.md) | A late clock interrupt counts for all that are missing | accepted |
| [0073](adr/0073-the-app-fills-the-ipad.md) | The app fills the iPad, and the replay runs slower | accepted |
| [0074](adr/0074-snapshot-records-everything.md) | Snapshot records everything, and Play plays all of it | accepted |
| [0075](adr/0075-the-tests-are-one-list.md) | The tests are one list, and only the owner changes it | accepted |
| [0076](adr/0076-the-most-urgent-one-has-the-core.md) | The most urgent one has the core, and a snapshot ends by itself | accepted |
| [0077](adr/0077-the-test-poll-counts-the-clock.md) | The test poll counts the clock of its machine | accepted |
| [0078](adr/0078-kernel-code-on-all-four-cores.md) | Kernel code on all four cores, in Solaris' way, in six steps | proposed |
| [0079](adr/0079-work-begins-only-after-go.md) | Claude works only after `go`, and only so many steps | proposed |
| [0080](adr/0080-kappara-is-under-the-mit-license.md) | kappara is under the MIT License | accepted |

`tools/check-pages.py` ends the build when a file is missing in this table or has another status, so the
table cannot get old.

## How it works

```
docs/adr/0006-only-the-first-cpu-runs-the-kernel.md      the decision, with the paths it covers
.claude/rules/0006-only-the-first-cpu-runs-the-kernel.md a link to it: the decision is in force
```

Each ADR begins with a few lines for programs: its number, status, date, and `paths`, the files it
is about.  Claude Code reads the files in `.claude/rules/` by itself, each one only when a file is opened that
matches its `paths`.  So opening `uts/os/proc/sched.c` brings ADR-0006 with it, and work on the manual does not.

`built: no` in those lines means that the decision is accepted and the code is still to come.  The commit that
builds it takes the line out.

The link is what counts.  Accepting an ADR adds it, and replacing the ADR removes it.  That is the arrangement of
`/etc/init.d` and `/etc/rc2.d` in SVR4: the file is the content, and the link turns it on.

## The way of a decision

1. **Proposed.**  Claude reads the code and writes a draft.  It has no link, and nothing is built.
2. **Accepted.**  Only the owner does that.  The status changes and the link is added.
3. **Superseded**, when a later ADR replaces it, or **rejected**.  The file stays, because the reasons are
   worth keeping, and the link goes.

A serious fix gets an ADR as well: it says what was wrong, and which rule keeps it from coming back.  A small
fix or a new command needs none.  An ADR is also for a choice that spans several files or is hard to take back: which
registers are saved when, a disk format, the order of locks, an interface that programs use.

## The check at the commit

"Only the owner decides" was a rule in words, and words were not enough (ADR-0017).  So a script reads every
commit before it is made and again before it is pushed, and refuses it with the reason: `tools/adr-gate.py`.

1. **The last line of the message names the yes that the commit rests on:** an accepted ADR, `ADR: 0016`, or
   the owner's own words, `Owner-said: "streams yes"`.  So `git log` shows for each commit which yes it rests
   on.  An ADR that is named must be there and accepted.
2. **A commit that changes the ABI needs the first form.**  The ABI is: the system call numbers
   (`include/kappara/abi/`), what a program can call (`lib/libc/include/`), the device numbers
   (`include/kappara/io/cdevsw.h`, `include/kappara/fs/bdevsw.h`), the format on disk (`include/kappara/fs/kfs.h`),
   what the kernel and the app's model device say to each other (`include/kappara/io/model_req.h`), and which
   registers are saved (`uts/aarch64/switch.S`, `uts/aarch64/vectors.S`).  The same holds for how `tellme`
   answers (ADR-0028): `cmd/tellme.c`, `cmd/wording.h`, `cmd/rules.h`, `cmd/manual.h` and
   `tools/index-manual.c`.
3. **A commit that accepts an ADR needs the second form.**  It is one that sets a status to `accepted` or adds a
   link in `.claude/rules/`.  When it also changes the ABI it is refused: accept in one commit, build in the next.
4. **The tests are those of the list in ADR-0075.**  A test that is not on it, one that does not run any more, and a
   change of the list without the second form are refused.

Claude Code runs the script by itself.  `.claude/settings.json` names it as a hook: a command that the app runs
before each shell command of Claude, and that can refuse the command.  Tried in a cloud session on 2026-12-27:
the app ran the hook a few seconds after the file was there, and a commit without the line was refused.

- **A push** is checked on the commits themselves: all that it would send and that GitHub does not have yet.
  The commits from before that day have no such line, and are not looked at again.
- **A commit** does not exist yet when the script runs.  It reads the message and what is staged.  That is only
  right when both are final, so a commit is a call of its own: `git add` in one call, `git commit -F FILE` in
  the next, `git push` in a third.  A command that it cannot read is refused, with the way to write it.

What the script does not see: a commit that is made on GitHub itself, and a commit or push that another script
makes.  It runs in the same machine as Claude does, so it stops forgetting and not bad intent.  The owner's hard
stop is Plan mode in the app.

By hand:

```
python3 tools/adr-gate.py origin/main..HEAD     the commits that main does not have
python3 tools/adr-gate.py --staged FILE         what is staged, with the message in FILE
```

## What tellme does with them

Every ADR file is a document like the others: it is cut into pieces as it stands, and the model finds and
reads them (ADR-0028).  That holds for a decision that is not built yet and for the alternatives of each.  So
each paragraph of an ADR should say what it is about.

## In your own project

The method does not depend on kappara.  [claude-adr-rules](https://github.com/teoleg/claude-adr-rules) has it as a plugin
for Claude Code, with commands to draft, accept, reject, replace and check ADRs:

```
/plugin marketplace add teoleg/claude-adr-rules
/plugin install adr@adr-rules
/adr:init
```
