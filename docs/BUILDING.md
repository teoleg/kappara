# Building and running kappara

## Host requirements

- Cross toolchain and QEMU:

  ```
  sudo apt-get install gcc gcc-aarch64-linux-gnu qemu-system-aarch64 python3
  ```

  Tested with Debian 12 toolchain (gcc-12).

  Where no package has the cross compiler, `make cross` fetches one into `cross/`: gcc 15.2.1
  for `aarch64-none-elf`, a download of 150 MB.  `make` uses it from then on, and all of
  `make test` passes with a kernel built by it.  A Mac builds the SDK that way
  ([`DEVELOP.md`](DEVELOP.md), "On a Mac").

- `make` (GNU make 4.x; `make cross` and `make sdk` alone also work with 3.81, the `make`
  of a Mac) and a C compiler for the build machine itself (`cc`; another
  one with `make HOSTCC=...`).  It builds `tools/index-manual.c`, which packs the manual pages, the
  documents and the source code and makes the index of them ("The index of the texts" below).
  The build fails when a command has no manual page, or when `tools/check-pages.py` finds that a page names
  a file or function that does not exist, or that [`ADR.md`](ADR.md) and the ADRs disagree.  It also
  fails when a file crosses the border between kappara and the iPhone app ([`APP.md`](APP.md), "The border").

## Build

```
make                 # build/kernel.img (QEMU virt; the AWS Graviton on-ramp)
make TRACE=1         # build with gcc -finstrument-functions for ftrace
make clean
```

Single-arch since the raspi3b retirement -- Pi-specific drivers live
in `attic/raspi3b/`.  The same image boots in QEMU `virt`, on an iPhone in
UTM (`docs/PHONE.md`) and on AWS EC2 Graviton (`docs/AWS.md`).

### The index of the texts

`tellme` finds kappara's texts by an index that the language model makes of them
([`TELLME.md`](TELLME.md)).  The build keeps it in `build/kappara.index` and packs it into the
kernel file.  It is not in the repository.

| What is there | What `make` does |
|---|---|
| Nothing more | It builds.  The pieces have no entries, and `build/kappara.index.missing` says how many.  `tellme` cannot answer without a model anyway, and `make test` needs neither |
| GitHub's index, from `make fetch-index` | It takes every entry of `build/kappara.index.fetched` that fits today's texts.  About 4 MB |
| The model, from `make fetch-model` | The model reads each piece that still has no entry: about 1.3 seconds a piece on 4 CPUs.  That is an hour and a half for all 4300 pieces, and seconds or a few minutes after a change of a file.  GitHub's ARM server took 78 minutes for the 3231 pieces of the source code |

The source code is among the texts, so with the model file in `build/` every `make` after a
change of the code lets the model read again what comes after the change in that file.
`make MODEL=none` builds without waiting for that, and `tellme` does not find those pieces.
After a small change this compiles what changed, and takes the texts and the index of the last build:

```
make -o build/manual -o build/kappara.index -o build/usrsrc.S -o build/usrsrc.list
```

An entry fits while the piece's text, the model file (`models/gemma4/sha256`) and the words that
the model is asked with (`cmd/rules.h`) are the same.  The file has the entries of today's
pieces and no others, in the order of their checksums.  Two machines do not make quite the
same file ([`BENCHMARK.md`](BENCHMARK.md#the-same-numbers-on-every-machine)).

GitHub keeps the index at the release `phone`, beside the model.  The workflow "Kernel" fetches it, lets
the model read what is missing, and puts it back ("What a push starts at GitHub" below).

### The source in the image

Every kernel shows under `/usr/src` what it was made from: the source code, the `Makefile`,
`tools/`, `man/`, the documents, `COPYRIGHT` and the licence of the language model, byte for
byte.  `USR_SRC` in the `Makefile` lists the files,
by kind (`SRC_KINDS`), and `tools/make-src.py` writes a table of them that the kernel puts into
its file tree when it starts (`usr_src_init` in `uts/os/user/user.c`).  The table is made again when one of the files
changes, is new or is gone, so a kernel cannot show another version than its own.
`make smoke-files` reads every file from the running system and compares it, and it fails when a
source file in git is of a kind that is not on the list.

Most of these texts are in the kernel anyway, for `man` and `tellme`.  The table points to them
there, so only the others are added: about 340 KB.

Left out is what belongs to Claude or to git (the owner, 2026-12-28): `.claude`, `CLAUDE.md`,
`.github`, `.gitignore`, `tools/adr-gate.py`, `tools/ci-changed.sh`, `tools/ci-run.sh`,
`tools/take-kernel.sh`, `docs/releases`, and ADR-0001 and ADR-0017, which are about nothing else.  Left out too:
pictures, what the converter of the model in `models/` reads and writes, and `attic/`, but for the
letters that the app's green terminal uses.

### `TRACE=1` — function tracing

Passing `TRACE=1` turns on gcc's `-finstrument-functions` for the
whole kernel except a handful of TUs that sit on the tracer's own
path (`uts/aarch64/uart.c` and `ftrace.c`, `printk.c`, `string.c` and
`kallsyms.c` in `uts/os/core/`).  Each instrumented function
entry and exit becomes an event in a per-CPU ring buffer; `cat
/proc/ftrace` formats the buffer with symbol names + offsets.

This is a debug build — instrumentation forces de-inlining of
`static inline` helpers, slows the kernel materially, and is not
intended for the default build.  Run `make clean` when switching it on or
off: `make` does not notice the changed flag.  See `docs/FTRACE.md`.

The AArch64 build does a **two-pass link** to populate the symbol
table for backtraces — first link produces a temp ELF, `tools/gen_kallsyms.sh`
nm's it and emits a `.S` file with the sorted (address, name) table,
second link replaces the stub with the real table.  This is all
automatic; `make` Just Works.

### Header dependency tracking

`-MMD -MP` is on, and the `.d` files are `-include`'d at the bottom of
the Makefile.  Touching a header forces a rebuild of every `.o` that
includes it — no more silent ABI mismatches across stale .o files
(the bug from commit `3c2189b`).

## Version

The version is `0.<number of commits>`, printed at boot and by each shell,
and used in the iPhone VM's name.  `make` writes it to `build/version.h`.
A shallow clone cannot count commits and gives `0.0`; run
`git fetch --unshallow` to fix that.

## Run

| Target          | Behavior                                                      |
|-----------------|---------------------------------------------------------------|
| `make run`      | Boots `build/kernel.img` in QEMU `virt`, networking forwarded (FTP 2121, telnet 2323, FTP-PASV 30000-30007).  4 CPUs; `SMP=1` gives it one, for the tests too |
| `make test`     | Full health check: smoke-ftp + smoke-sdk + smoke-linux + smoke-linux-mmap + smoke-tcp + smoke-telnet + smoke-loss + smoke-tellme + smoke-disk + smoke-files + smoke-load + smoke-model + smoke-jobs + smoke-clock + smoke-terminal + smoke-emu + `test all`, every self-test of `cmd/test` |
| `make smoke-ftp` | One smoke test alone; also `smoke-sdk`, `smoke-linux`, `smoke-linux-mmap`, `smoke-tcp`, `smoke-telnet`, `smoke-loss`, `smoke-tellme`, `smoke-disk`, `smoke-files`, `smoke-load`, `smoke-model`, `smoke-jobs`, `smoke-clock`, `smoke-terminal`, `smoke-emu` |
| `make smoke-load` | `load all` (`man load`) on a fresh disk: every test has to pass, and a test that cannot work has to say WRONG |
| `make smoke-jobs` | `&`, Ctrl-Z, `jobs`, `fg` and `bg` (`tools/test-jobs.py`), at the same time in QEMU, over telnet and in the app's emulator |
| `make smoke-clock` | The clock: kappara in QEMU on a network where the test is everything, also the time server, one that is 5 s ahead, one that lies and one that wants no questions (`tools/test-clock.py`); the time in the app's emulator; and the calendar compared with the PC's (`tools/test-calendar.c`) |
| `make smoke-terminal` | Ctrl-X 2 and back with Ctrl-X 0, in QEMU (`tools/test-terminal.py`): a file with ─, é, € and an emoji, a coloured prompt, `vi` and `kc` stand there as before: each sign with its colour, the cursor, and the colour of the next sign |
| `make check-text` | The text that `vi` and `ked` work on (`cmd/text.h`), on the PC: the biggest one that is allowed, one that is bigger by a byte, and random changes.  Part of `smoke-files` |
| `make check-kfs` | The filesystem alone, on the PC: random changes, a disk that stops after every write or takes the last writes in any order, `rename` stopped half-way, a mount with too little memory, conversion of old disks, damaged disks, and a setting in `/etc` that is saved while the disk stops.  Part of `smoke-disk` |
| `make run-emu`  | Boots `build/kernel.elf` in our own emulator, `build/emu` (`make emu`, `docs/APP.md`), with a network; with `-open` telnet and FTP into it work from this PC, on ports 2323 and 2121 of 127.0.0.1.  Ctrl-A x quits, Ctrl-A r restarts, Ctrl-A s shows what the app's dashboard asks for.  Needs clang |
| `make smoke-emu` | Compares that emulator with QEMU, instruction by instruction (`tools/test-emulator.py`), then runs `test all` in it, with 1 and 4 CPUs, and tries disk and network.  `tools/test-window.py` gives it a window of 46 columns, as on the phone, and looks at the shell, `vi`, `kc` and the tables there, also while the size changes.  The biggest file of `/usr/src` goes through `vi` and `more` page by page, and no row may be missing |
| `make smoke-net` | The network of that emulator (`ios/emu/net.c`) against Linux's TCP; part of `smoke-emu`.  Needs root or `sudo` without a password |
| `make check-vt` | The terminal of the iPhone app (`uts/os/io/vt.c` with `ios/app/history.c`) and the letters of its green look (`ios/app/dots.c`), on a PC; part of `smoke-emu` |
| `make check-memtest` | The app's test whether a bigger model fits into the phone's memory (`ios/app/memtest.c`), with small sizes on a PC; part of `smoke-emu` |
| `make check-status` | Does the app's dashboard understand kappara's `/proc`?  Also draws who runs and who waits, and the replay of a snapshot, as the screen Scheduler does, with both schedulers, and switches kappara off and on; part of `smoke-emu` |
| `make smoke-emu-model` | The language model as a device in that emulator (ADR-0007): a question, two more typed ahead, one that is stopped, and `test all` after it.  Then two programs at the same moment (ADR-0015): two questions from two terminals, which the model must both answer in about the time of the two in a row, and `test all` on the other terminal while the model computes.  Last, `/proc/streams` must show the two pieces of the model's stream while `tellme` asks (ADR-0019).  Needs the model, `build/gemma4.model` |
| `make check-loops`, `make model-check` | Does this machine compute the model exactly like others, and how fast?  The second needs the model, and also checks that it is the published one (`models/gemma4/sha256`) |
| `make emu-speed` | The same small programs in both, with times |
| `make sdk`      | Headers, `libc.so` and the `kappara-cc` wrapper, for building programs outside this tree ([`DEVELOP.md`](DEVELOP.md)); `make sdk-tarball` packs them for another computer |
| `make cross`    | Fetches a cross compiler into `cross/`, for a computer that has none, such as a Mac: gcc 15.2.1 for `aarch64-none-elf` as the xPack project builds it, 150 MB, checked against its SHA-256.  When it is there, `make` uses it |
| `make ami`      | Build a GPT+ESP raw disk image at `build/kappara-ami.img` (AWS.md stage G) -- requires `parted`, `dosfstools`, `mtools` |
| `make ami-run`  | Smoke-boot that image under QEMU + AAVMF -- requires `qemu-efi-aarch64` |
| `make smoke-ami` | Test that image: it is started twice under QEMU + AAVMF, as EC2 starts it.  The firmware has to load the kernel, `/home` on an NVMe disk has to keep a file from the first start to the second, `/etc` the scheduler, and `test all` has to pass.  Not part of `make test`; the workflow "AMI deploy" runs it before it sends the image |
| `make smoke-boot` | The shortest test: kappara starts in QEMU and passes `test all`.  It needs QEMU and a shell and nothing else.  Not part of `make test`, which starts kappara many times; the workflow "Mac" runs it |
| `make phone`    | Pack the kernel as a ready-made UTM virtual machine for iPhone, `build/kappara.utm.zip` (see `docs/PHONE.md`).  It has no language model (ADR-0014) |
| `make model`    | Make the language model of `tellme`, `build/gemma4.model`, from Google's weights (`models/gemma4/README.md`).  Not part of `make`: it downloads 10 GB once, needs python3 with NumPy 2.5.5 and 16 GB of memory, and takes an hour and a half on 4 CPUs |
| `make fetch-index` | Take the index of kappara's texts that GitHub keeps, for the next `make` ("The index of the texts" above) |
| `make fetch-model` | Take the published model instead: two files, 3 GB, checked against `models/gemma4/sha256`.  When they are not that model, it says which release is published and which one this source wants: after a change of the model CI publishes the new one at the end of its run |
| `make phone-run`, `make run-big` | Boot that bundle with the arguments UTM would use; or boot the kernel with the model behind it, `build/kappara-big.elf`, with networking forwarded and 3584 MB of memory |
| `make smoke-big` | Ask the model something there, with `tellme` and over the network with `modeld`, and compare every score of one request with what this machine computes (`tools/test-big.py`, `tools/test-modeld.py`); QEMU computes the model slowly, so this is not part of `make test` |
| `make build/serve-model` | The server of `modeld` for the PC, for benchmarks: `build/serve-model build/gemma4.model 8099` (`docs/BENCHMARK.md`) |
| `make phonetest`, `make phonetest-run` | The same for the phone test, which measures speed and memory, `build/phonetest.utm.zip` |
| `make stop`     | `pkill` any running QEMU                                      |
| `make run-telnet` | Boot headless + a shell over telnet in front, with `nc`; `exit` ends both |
| `make run-ftp`  | Boot headless + an interactive `ftp 127.0.0.1 2121` session |

The last step of `make test` runs `test all` in two QEMUs at one time: one as `make run` starts
it, and one with QEMU's newest processor (`-cpu max`), which has SVE.  The step gives them no
fixed time.  It waits for the result line of each and ends that QEMU then, and without a result
line it gives up after two minutes.  On a PC with 4 CPUs it takes about 25 seconds.

### What a push starts at GitHub

Every push to a branch starts four workflows.  "Kernel" builds the kernel, once, and the other three take that
file (ADR-0064).  They wait for the kernel and not for one another, so the result for Linux does not wait for the
iPhone app, and each has a badge at the top of [`README.md`](../README.md).

A badge names no branch.  GitHub then shows the last run on `main`, and when there is none, the
last run on any branch.  So these four do not run on `main`, and the badges show the branch that
is worked on.  `main` gets only what has passed there: GitHub merges a pull request when
`build-and-test` has passed for its last commit and the branch has everything that `main` has.
A pull request starts no run of its own.

| Workflow | File in `.github/workflows` | What it shows |
|----------|------|---------------|
| Kernel | `kernel.yml` | kappara builds, the language model has read each of its texts ("The index of the texts" above), and the kernel comes to its prompt in QEMU |
| Linux QEMU | `linux.yml` | The kernel passes `make test` in QEMU on a Linux PC |
| Mac | `mac.yml` | It starts in QEMU on a Mac with an Apple chip and passes `test all`.  This is no app for the Mac |
| iPhone app | `iphone.yml` | The app's emulator on an ARM server, and the app in the simulated iPhone |

**Everywhere it is the same file.**  `tools/take-kernel.sh` waits for the kernel of the same commit and fetches it.
So what is tested is what the phone gets, and the script prints the sum of the file on each machine.
Where `make test` or `make smoke-emu` runs it fetches all files of that build (`take-kernel.sh all`), and make compiles
only programs for the tests: `make -o build/kernel.img -o build/version.h test`.  When "Kernel" fails, the
others fail too, because there is nothing to take.

Two more run only when they are wanted.  `release.yml` makes the page of a
release ([`APP.md`](APP.md), "A release").  `deploy.yml`, "AMI deploy", sends the image for AWS to Amazon
when somebody starts it ([`AWS.md`](AWS.md), "Pushing to AWS").

The first job of each of the three that test, `changed`, says what the push changed (`tools/ci-changed.sh`), and
their other jobs start by that:

| Workflow | Job | What it does | Minutes | Starts |
|----------|-----|--------------|---------|--------|
| Kernel | `kernel` | Builds the kernel, lets the model read the texts that are new, and starts the kernel once | 1, and up to 10 with many new texts | always |
| Kernel | `index` | Puts the index of the texts back at the release `phone` | under 1 | when a text was new |
| each of the other three | `changed` | Code, or only documents?  Did the app change, and what fetches the model? | under 1 | always |
| Linux QEMU | `build-and-test` | Runs `make test` on a PC, all but `smoke-emu` | 8 | always; for documents it runs the short test |
| Linux QEMU | `big`, `phone` | Make the model and publish it with the bundle | hours | when the number in `models/gemma4/release` is new |
| Mac | `qemu` | Runs `make smoke-boot` on a Mac | | not for documents |
| iPhone app | `testflight` | Builds the app around the kernel and sends it to Apple; waits for no test | 3 | when the number in `ios/release` is new ([`APP.md`](APP.md), "Sending it to the phone") |
| iPhone app | `emulator-on-arm` | `make smoke-emu` and the model's numbers on an ARM server | 7 | not for documents |
| iPhone app | `app-on-mac` | The app in the simulated iPhone, on two Macs at the same time, each with one half of the test.  For the App Store also that build on a simulated iPad, and pictures of all screens, some 20 minutes more | 14 and 19 | only when the app changed |
| iPhone app | `kernel-tests` | Waits for Linux QEMU of the same commit | | when there is something for the App Store |
| iPhone app | `app-store` | Sends the App Store's build to Apple; after the three before | 3 | when the number in `ios/store` is new (`docs/APPSTORE.md`) |

The minutes are without the time that a job waits for the kernel, or until GitHub has a machine free: for a Mac
that was 2 to 10 minutes.

**A push that changes only documents gets the short test.**  A document is a file under `docs/`
or `.claude/`, a manual page (`man/*.txt`), and every file whose name ends in `.md`.  Manual
pages and documents are in the kernel file, as the manual and as what the model reads for
`tellme`.  So "Kernel" builds it for them too, which checks the pages (`tools/check-pages.py`), and
"Linux QEMU" runs `make smoke-tellme` with it: `man`, `status` and `teach` work with them.  The other two
workflows run nothing: not the Mac, not the emulator and the app.  What that
leaves out: the ARM server asks the model questions too (`tools/test-emu-model.py`).  When a
changed page changes one of those answers, that shows at the next push with code.

**The simulated iPhone, `app-on-mac`, runs only when the app changed.**  For version 0.20 it
took 31 minutes: 2 to build the app, 12 until the simulated iPhone had started and the app had
fetched the model, 3 GB, 9 for three questions to the model, which is slow there, and 8 for
the other starts of the app.  Since then curl puts the published model into the app's folder.
The app fetches the model itself, as on a phone, only when the push changed what does that
(`changed`, fetch): `ios/app/ModelDownload.m` and its header, the project file
`ios/kappara.xcodeproj`, or the sums of the model in `models/gemma4/sha256`.

For version 0.21 the job took 23 minutes, not the 31 of before: 1 to build the app, 10 until
curl had fetched the two parts of the model and their sums were checked, 3 for the one question,
and 8 for the other starts of the app.  So the starts of the app are 11 minutes now and were 17.
Those 10 minutes for the model were spent at every run of the job, although the model is the same
file each time.  Now GitHub keeps the two parts for this job (`actions/cache`,
under the sums in `models/gemma4/sha256`), and curl fetches them only when they are not kept:
the first time, after a new model, and after a week in which the job did not run.  With the
kept model the job took 18 minutes for version 0.22: 2 until GitHub had brought the two parts
back, 2 to build the app, 5 until the simulated iPhone had started, and 9 for the starts of the
app, 3 of them for the eleven views of the dashboard.

**Two Macs at the same time.**  On 31 December 2026 one Mac needed 19, 34 and 26 minutes, 5 to 10 of them
until the simulated iPhone had started.  Now each of two Macs runs one half of the starts of the app,
`terminal` or `dashboard`.  The simulated iPhone starts first, while the Mac
waits for the kernel and for the model's parts anyway.  The builds come after its start and not beside it:
it takes all processors, and beside it the two builds needed 12 minutes.  Nothing is left out: without the
name of a half `tools/test-app.sh` makes the same starts, one after the other.  When the app has to fetch the
model itself, it does so on one of the two Macs.  The first run with two took 14 and 19 minutes.  7 and 8 of
them went into the model's parts, which GitHub's store hands over in 1 to 3 on other days.

**Pictures only of what is new.**  For version 2.0.36 the job took 39 minutes.  11 of them were for the
build for the App Store, only because `tools/test-app.sh` had changed, and some 8 for pictures, which no
test looks at.  Now that build starts, and all pictures are taken, when the number in `ios/store` is new or
`tools/store-build.py` changed (`changed`, store), and in a run that somebody starts by hand.  In every
other run the script takes the few pictures that it names itself, and one of a start that fails.  What is
tested stays the same: each run makes every start of the app, opens every screen of the dashboard, and
compares its words and numbers with what kappara said.

**The build that is published asks Gemma nothing.**  In the simulated iPhone one question took 9
of the 31 minutes that `app-on-mac` needed for version 0.25.  So the job now only looks whether
kappara got the model from the app, which takes a second.  On a Mac `tools/test-app.sh OUT MODEL
ask` asks one: the key `tellme`, a question, the answer, and the dashboard that counts it.  What
that leaves out: when something between the key `tellme`, the model and the dashboard breaks in
the app, GitHub does not show it.  The phone does.

The app is the code under `ios/` and the files from outside that it is compiled with ([`APP.md`](APP.md),
"What the app takes from kappara").  The job also runs when one of its own files changed:
`tools/test-app.sh`, `tools/send-app.sh`, `tools/take-kernel.sh`, `tools/store-build.py`, `tools/model-parts.sh`,
`tools/check-screens.py`, `tools/echo-server.py`, `models/gemma4/sha256`, and its workflow, `iphone.yml`.  The numbers in
`ios/release` and `ios/store` are under `ios/`, so the job runs for each version that goes to
Apple.  What that leaves out: the kernel file is in the app, and a push that
changes only the kernel is tested in the app's emulator on the ARM server, not in the app.  When
such a change breaks what only the app shows, for example the dashboard, which reads files of
`/proc`, that shows at the next push that changes the app, at the latest with the next version.

**A newer push stops the tests of the older one.**  `build-and-test`, `qemu`,
`emulator-on-arm` and each half of `app-on-mac` are in a group for the branch (`concurrency` in the
workflows).  When the job of a newer run starts, the same job of an older run is cancelled, and
that run ends as cancelled.  The newer commit has the older one in it, and `changed` compares
with the last run that passed, so nothing stays untested.  `testflight`, `app-store`, `big` and `phone` are
in no such group: a job that sends or publishes is not stopped in the middle.

"Kernel" is not stopped either.  The newer run waits until the older one has ended, and finds its texts in the index, so
the model reads none twice.  Only one run can wait: of three pushes in a row the second gets no kernel, and so no
results.

**What is compared** is the commit of the last run of the same workflow that passed on the
branch, not the push before.  A run that failed has shown nothing, so a push with only a
document after it runs every test of that workflow again, and only of that one: the workflows
that passed stay as they are.  The file of a workflow is code for that workflow alone: a push
that changes only `mac.yml` starts the test on the Mac, and is to the other workflows what
a push without a change is.  Only `kernel.yml` is code for all of them.  Whenever the script cannot tell (a run started by hand, a branch
without a run that passed), every test runs, `app-on-mac` too.
`tools/ci-changed.sh OLD NEW WORKFLOW.yml` says the same for two commits on a PC, with the
reason.

### When a job at GitHub fails

The one-line steps of the workflows run through `tools/ci-run.sh`.  When such a
step fails, the script writes the lines that name what failed and the last 22 lines of the step's
output as a note on the job (GitHub calls it an annotation).  The note is on the page of the run,
and `gh api repos/OWNER/REPO/check-runs/JOB/annotations` prints it.  So the reason of a failure
can be read where the job's log cannot be fetched.

### Exercising the UEFI / AWS path

The same `build/kernel.img` is a PE32+ EFI Application (AWS.md
stages A-D); to actually take that path under QEMU you need
AAVMF as the firmware and an ESP partition holding the kernel
as `\EFI\BOOT\BOOTAA64.EFI`.  `make ami-run` does all of that.  Once you're under AAVMF, drop in
extra PCIe devices to exercise stage D-F:

```
-device nvme,drive=nvm,serial=foo \
-drive id=nvm,format=raw,if=none,file=nvme.img
```

`nvme.img` can be any pre-created raw disk file; the driver
self-test in `nvme_init` writes a pattern to the last block, reads it
back and restores the block.  kappara formats the disk for `/home`,
starting 32 MB in, so make the file larger than that.

## Quitting QEMU

`make run` execs QEMU in the foreground with `-nographic`, which
multiplexes monitor + serial onto stdio:

| What you type                | What happens                                |
|------------------------------|---------------------------------------------|
| `halt` in kappara's shell    | Switches the machine off, and QEMU exits    |
| `Ctrl-A x`                   | QEMU `-nographic` escape -- exits cleanly   |
| `make stop` (other terminal) | `pkill -x` any running QEMU                 |

`Ctrl-C` goes to kappara, where it interrupts the running command.  It does
not quit QEMU.

In `screen` and `tmux`, `Ctrl-A` is normally the prefix key, so QEMU never
sees it; type `Ctrl-A a x` in `screen`.  The shell's `halt` command
switches the machine off, which ends QEMU too.

## Reading the boot log

Early boot prints over UART (a PL011 at 0x09000000, which `-nographic`
connects to your terminal).  Once the shell is up, kernel diagnostics
keep going to UART; the in-RAM ring buffer (`/dev/klog`) keeps a copy.

```
kappara:/# cat /dev/klog
... boot log ...
```

## Adding a new file to the build

Edit `Makefile`:

```
KERNEL_OBJS := \
    ...
    $(BUILD)/uts/os/core/your_new_file.o \
    ...
```

That's it — `-MMD -MP` picks up the header deps automatically.

## Adding a /usr/bin command

1. Create `cmd/<name>.c`.  It may include kernel ABI headers from
   `include/kappara/` (e.g., `net/icmp.h` for the `struct icmp_ping_req`
   layout) — `CMD_CFLAGS` already carries `-Iinclude`.
2. Add `<name>` to `CMD_NAMES` in `Makefile`.
3. Add an `.incbin` stanza to `uts/aarch64/usrblobs.S`.
4. Add `extern char <name>_blob_start/end[]` and a `PAY(...)` entry
   to `exec_space_init()` in `uts/os/user/user.c`.
5. Update `docs/SHELL.md` (the /usr/bin table).

`/usr/bin` is a ramdisk of 512 KB (`RAMDISK0_BLOCKS` in `uts/os/fs/ramdisk.c`); the console says
"no room for" a program that does not fit.  Big programs go in `/bin`, which reads
them from the kernel file: follow `tellme` through the `Makefile`, `usrblobs.S` and
`exec_space_init()`.  A new self-test needs no program of its own; add it to the registry in
`cmd/test.c`.
