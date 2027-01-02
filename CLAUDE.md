# Notes for Claude when working in this repo

## House rules

- **Ask the owner before changing anything in the repository** (the
  owner, 2026-12-26).  Say in the chat what would change, in which
  files and why, and wait for a yes.  A request from the owner is the
  yes for what it names, and for nothing more: "show me" is not "do
  it", and finding a fault is not permission to fix it.

- **Nothing is done outside an accepted ADR** (the owner, 2027-01-01:
  "Everything that you do should be within any ADR scope.  You can't do
  anything if it's outside of ADR.  You can't do anything unless it was
  actually agreed.", "you have to actually put documentation before you
  touch anything").
  - A request is the yes for writing the proposal, not for building
    (ADR-0017).  Until the owner has accepted it, Claude reads, answers
    and writes the proposal, and nothing else: no code, no build, no
    test and no measurement, also not in a copy outside the repository.
  - The ADR is short: short sentences, the pieces of code that change,
    every file, and every test with what it does, what it shows and how
    long it takes.  Its full text is shown in the chat before its file
    is written.
  - A test that the ADR does not name is not written and not run.  All
    tests there are, at GitHub and here, are the list in ADR-0075, and
    only the owner changes it.  "The usual tests" is no name.
  - What turns up on the way and is not in the ADR is told to the owner
    and left alone, until the ADR has it and they have said yes to that.

- **When Claude waits for the owner, it asks in a question prompt**
  (the owner, 2026-12-27: "im not mind reader").  Whatever Claude
  cannot decide itself (a yes for an ADR, a choice between two ways, a
  version to publish) is asked with the app's question card
  (`AskUserQuestion`), one question for each decision, and each answer
  says what it leads to.  A line such as "waiting for your word" inside
  a report is not asking.  Meanwhile Claude goes on only with work that
  an accepted ADR has and that does not depend on the answer.

- **No code that works out what a person means** (the owner,
  2026-12-27: "understading of question must be done by llm not tellme
  code!", "stop hardcoding logic of parsing").  What a person types is
  understood by the language model, as typed.  Claude does not write,
  and does not recommend, code that does it: lists of words, rules for
  spelling or word forms, kinds of question, limits of closeness that
  decide what a question is about, or tests on the words of the model's
  answer.  What the model must know about kappara it gets as texts and
  an index of them, and it uses that index itself while it works out
  the answer.  A wrong answer is cured in the texts or in what the
  model is told, for all questions at once, never in code for one word
  or one question.  Code may do what needs no understanding: fetch a
  text that the model named, fill in a value from `/proc`, cut a text
  to a length.  What `cmd/tellme.c` has of the old kind stays until an
  ADR replaces it; nothing is added to it.

- **tellme has one simple path: the question goes to Gemma with RAG
  attached** (the owner, 2026-12-28: "i need simple path to prompt
  gemma with rag attached that is trained on knowlage abiut kapara
  that is req!!!! hard code rule!!!", "traning data is simple parcing
  of documents inckding code thats all i asked").  kappara's documents
  and source code are cut into pieces, and Gemma reads them into an
  index when kappara is built.  For every question the nearest pieces
  are put in front of it, and Gemma answers (ADR-0029).  Nothing
  stands in between: no step before the answer, by code or by the
  model, that decides whether the texts are used, picks among them or
  sends a question another way, and no code reads what the model
  wrote, except to print it.  Claude adds nothing to this and writes
  no questions for it.  Claude does not judge tellme's answers by
  questions or limits of its own ("dont build any code that test
  sustem on your own rules", "i dont trust your tests anymore"): the
  owner judges on the phone.

- This is a **SVR4-flavored Unix-like kernel**, not Linux-flavored.
  When given a choice between the two design lineages, prefer SVR4 /
  Solaris idioms (vnodes, cdevsw[major], STREAMS modules with
  qinit/streamtab, M_HANGUP / M_PROTO / M_DATA message types, vnode
  v_count + vop_inactive lifecycle, DEC/BSD reliable signals with
  sigaction).  Diverge only when SVR4's shape is genuinely more
  complex AND the gain doesn't justify it, and only after the owner
  has said yes to it (the next rule).  Then note it explicitly in
  the commit body.

- **Kernel code follows the standard, without improvisation** (the
  owner, 2026-12-30: "when it comes to kernel code espqcially
  implementing standards no improvisatin unless discussed and
  approved!!").  Where System V, POSIX or an RFC says how something
  works, kappara does it that way, and all of it.  Before Claude
  writes such code, it reads the text of the standard (the manual
  page, the RFC), not its own memory, and names it in the ADR or the
  commit.  What would be left out, made shorter or done in another
  way is told to the owner first, in plain words, and is built only
  after a yes.  The same goes for what is found different in the code
  that is there already: it is told, and not worked around.  Always:
  - Nothing waits by the clock for what somebody else does ("no fake
    pauses").  A thread sleeps until what it waits for wakes it.
  - The calling program decides whether a call waits (`O_NONBLOCK`).
    No wait and no limit is hidden from it.

- **Code of the operating system stands outside `ios/`, and only
  there** (the owner, 2026-12-30: "make rule in claude that all code
  changes related to os componets must be in outside of ios folder u
  have created some files dups of core to support emu for iphone not
  good").  `ios/` holds the iPhone app and nothing else: its screens,
  and the emulator that plays the machine.
  - Whatever is part of kappara (kernel, drivers, files, network,
    terminal, scheduler, libraries, commands) is changed in `uts/`,
    `include/`, `lib/`, `cmd/` and `user/`.  A fault there is repaired
    there, never worked around in `ios/`.
  - No file in `ios/` does again what a part of kappara does already.
    Where the app needs such a part, it compiles kappara's own file, as
    `ios/emu/model.c` does with `cmd/bigmodel.h`.
  - Nothing from `ios/` is used on another platform ("none of the code
    in ios folder should be use on non ios platfroms").  Only the tests
    of the app build it on a PC.
  - The two meet only at the devices (ADR-0042): `docs/APP.md`, "The
    border", has both halves of each device and the list of what the
    app takes from kappara.  `tools/check-border.py` ends every build
    in which a file crosses that border.  It does not see when a part
    of kappara is written a second time: that stays with Claude.
  - The TCP in `ios/emu/net.c` is no double: it plays the router at
    the other end of the cable, as QEMU does, and is no part of
    kappara.

- **The kernel is built once, at GitHub** (the owner, 2027-01-01: "what
  i asked stop bulding same thing twice", "u have to build ai part").
  "Kernel" builds it for each push, with the AI part, and every platform
  takes that file (ADR-0064).  Claude does not build it here too.  Here it
  compiles only the files that it changed.  When it needs a whole build
  here to look for a fault, it says so first.

- **Linux was not the model; the whole history of Unix is** (the
  owner, 2026-12-26).  kappara takes from Research Unix, BSD, SVR4,
  SunOS and Solaris what the owner judges the best answer.  The docs
  must say so where a reader meets the project first: `README.md`,
  "Where the ideas come from" in `docs/ARCHITECTURE.md`,
  `man/kappara.txt`, `man/compare.txt`.  When a text says where an
  idea comes from, name the Unix system that had it first.  Linux is
  one of the systems to compare with, never the source.  One part
  follows Linux: ftrace, which shows the functions of the kernel while
  they run.  Solaris had that first, in DTrace.  It is the one
  exception, by the owner's word (2027-01-01: "i like linux ftrace that
  what i put orginally", ADR-0065).

- **Say each thing once in the docs** (the owner, 2026-12-27: "dont
  repeat same info in docs i see it all the time").  Each fact stands
  in one document: the one that the table below names for it.  Where
  another document needs it, that one gets a line and a link to the
  place, not the text again.  Before a fact is written down, look
  whether it stands somewhere already, and if it does, change it
  there.

- **Always update the docs when changing code.**  Specifically:

  | When you change…                       | Update…                                  |
  |----------------------------------------|------------------------------------------|
  | Shell command set in `user/init.c`     | `docs/SHELL.md`                          |
  | `ked` behavior                         | `docs/KED.md`                            |
  | `tellme`, `teach`, `man` or how they work | `docs/TELLME.md`                      |
  | A shell command or program             | its manual page in `man/`                |
  | `/proc/*` or `/dev/*` entries          | `docs/PROCFS.md`                         |
  | Kernel internals (sched, vfs, streams, signals, mmu, boot) | `docs/ARCHITECTURE.md` |
  | Build/run/QEMU flags                   | `docs/BUILDING.md`                       |
  | The iPhone app and its emulator, `ios/` | `docs/APP.md`                           |
  | What a program can use: `lib/libc`, `tools/kappara-cc.in` | `docs/DEVELOP.md`, `man/develop.txt` |
  | Top-level layout, big-picture status   | `README.md`                              |

  This is non-optional: a commit that changes a public-facing
  command, a syscall number, a major number, a /proc file, or a
  build target without updating the relevant docs is incomplete.
  Treat the doc edit as part of the same commit, not a follow-up.

## Build invariants

- `make` produces `build/kernel.img`.  Single ARCH (QEMU `virt`),
  used on an iPhone in UTM (`docs/PHONE.md`); AWS Graviton is parked
  (`docs/AWS.md`).
  Pi-specific drivers moved to `attic/raspi3b/` and the
  `ARCH=aarch64` build path is retired.
- Two-pass link populates `.kallsyms` for backtraces.  Don't reorder
  the linker script around `.kallsyms` — its position **after** BSS
  is what makes the two-pass scheme work.
- `-MMD -MP` + `-include $(DEPS)` is in the Makefile.  Adding a new
  field to a struct in a shared header should automatically rebuild
  every dependent .o.  If it doesn't, the `-include` got moved
  before `.DEFAULT_GOAL := all` again — fix that, don't paper over.

## Testing convention

- Which tests there are, where each runs and how long it takes: the
  list in ADR-0075.  `tools/adr-gate.py` refuses a commit with a test
  that is not on it.
- Canonical "is HEAD healthy?": `make test`.  Runs `smoke-ftp +
  smoke-sdk + smoke-linux + smoke-linux-mmap + smoke-tcp + smoke-telnet + smoke-loss + smoke-tellme + smoke-disk + smoke-files + smoke-load + smoke-model + smoke-jobs + smoke-clock + smoke-terminal + smoke-emu` plus `cmd/test all
  39/39` and reports a single "ALL TESTS PASS" line.
- Run interactively: `make run` (Ctrl-A x to quit QEMU).
- Drive specific shell commands:
  ```
  /tmp/test_in.sh | timeout NN qemu-system-aarch64 \
      -M virt,gic-version=3 -cpu cortex-a72 -smp 4 -nographic -m 256 \
      -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
      -kernel build/kernel.img 2>&1 | tail -N
  ```
- For input-driven tests, the script does `sleep N; echo "command"`
  pairs — boot is fast enough that 3-4 second sleeps are plenty
  before the first command.
- Boot to prompt: ~3 seconds in QEMU TCG.

## Hot bug-class reminders

- **Slab returns recycled memory, not zero pages.**  If you add fields
  to a struct that gets `kmalloc`'d (kthread, file, inode, ...), make
  sure the allocator zeros via `kmemset` or each caller sets every
  field.  See commit `983e1c2` for the canonical bug.
- **`struct file_ops` growth is an ABI break** between .o files unless
  `make clean` runs.  With `-MMD -MP` this is now automatic — don't
  remove it.
- **Interrupts run on the kernel stack of the thread they interrupt**, and
  a packet goes through IP and TCP there.  `KSTACK_SIZE` is 16 KB; with
  4 KB the overflow overwrote other pages without a sound.  No big arrays
  in kernel functions.  "kernel stack overflow" comes from `kstack_check`.
- **`context_switch` saves/restores DAIF per thread** (`switch.S`).
  Don't remove the daif slot from the saved-register frame; the
  sleep/wake path depends on each thread carrying its own IRQ-mask
  state.  See commit `0929814`.
- **Secondary cores in `.Lpark` use `wfi`, not `wfe`** (boot.S) —
  WFE wakes on barrier instructions anywhere in the system; in QEMU
  TCG that means tight-spinning a host CPU per parked vCPU.  Don't
  re-add `msr daifset` before the WFI — that segfaults at least one
  QEMU version when secondary cores are still at EL2.  See
  `aa8759f`.
- **EL0 faults must NOT panic the kernel.**  `trap_dispatch` checks
  `vec_id == VEC_SYNC_LO64` and calls `sys_exit_impl` after marking
  SIGSEGV.  EL1 faults still panic — those are kernel bugs.
- **The trap-exit epilogue must run with IRQs masked**
  (`uts/aarch64/vectors.S`, `KERNEL_EXIT` macro; same shape in
  `aarch64_enter_userspace`).  The sequence is `msr elr_el1, …` /
  `msr spsr_el1, …` / … / `eret`.  If an IRQ fires between the
  ELR write and the ERET, AArch64 hardware silently overwrites
  ELR_EL1 with the resume-here kernel PC; when the nested IRQ
  eret's back, the outer epilogue's final ERET reads that stale
  ELR_EL1 and jumps EL0 to a kernel address — instruction abort
  at `trap_tail+0xc`.  Don't remove the `msr daifset, #2` at the
  top of `KERNEL_EXIT` or `aarch64_enter_userspace`.  See commit
  for the canonical fix.
- **Refcounts that are touched from multiple CPUs are lock-free
  atomics, not plain `int`.**  Every counter where multiple threads
  can race the increment/decrement — `struct file::f_refs`,
  `struct inode::i_count` today — goes through
  `atomic_inc(&p)` / `atomic_dec_and_test(&p)` in
  `include/kappara/core/atomic.h`.  Never write raw `++` / `--`; one
  lost decrement either leaks the object or double-frees it,
  and the symptom (close hook running on already-freed memory)
  is delayed enough that it presents as random later corruption.
  The canonical wrappers are `file_get` / `file_put` for files
  and `vfs_iget` / `vfs_iput` for inodes — those are the only
  acceptable touchpoints.  If you add a new shared refcount,
  follow the same shape and document it here.
- **Only the first CPU runs kernel code, and nothing preempts it
  there** (`uts/os/proc/sched.c`, "Several CPUs").  Kernel threads must
  yield or sleep, never spin on something another thread does.  Pages and
  code that go away must go away on all CPUs: `tlbi ...is`, `ic ialluis`.
- **SMP-shared allocator/freelist state needs a spinlock.**  pmm
  and kmem are guarded by `pmm_lock` and `kmem_lock`.  Lock
  order is **kmem → pmm** (`grow_cache` holds `kmem_lock` across
  `pmm_alloc`).  If you add any other multi-word state that all
  CPUs touch (a global queue, a hash table, etc.), pick a lock
  for it before the first SMP test, not after.

## Git workflow

PRs are merged with true merge commits, so branch commits keep their
hashes on `main`.  At the start of every session, before writing code:

```sh
git fetch origin
git log --oneline HEAD..origin/main   # merged since last time
git log --oneline origin/main..HEAD   # not merged yet
```

If the second list is empty, fast-forward:
`git merge --ff-only origin/main`, then push.  If it is not empty,
those commits are unmerged work: keep them.  Only when a subject there
matches an already-merged PR was that PR squashed; `/git-sync` covers it.

## Decisions (ADRs)

All work gets an ADR in `docs/adr/` before it begins (house rule
"Nothing is done outside an accepted ADR").
Draft it as `proposed` and stop; only the owner accepts.  Accepting
adds a link in `.claude/rules/`, which is what makes it load when the
code it covers is opened.  See ADR-0001 for the format.

**Plans and design notes** belong in `docs/` as `.md` files,
following the same table in the "Always update the docs" rule
above.  Do not create HTML artifacts or scratchpad files for
design decisions — write them as docs commits instead.

## Commit message style

- Imperative subject, 60 chars max.
- Body explains **why**, not just what.  Reference prior commits
  by their short hash when relevant (the project leans on that
  history a lot).
- Don't put model-id / co-author tags in commit messages.
