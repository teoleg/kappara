# Plan: kappara as an iPhone app

Status: proposed.  Nothing here is built.  The two choices that are hard to take back
are in [ADR-0007](adr/0007-own-emulator-and-ai-device.md).

## Why

kappara runs on the iPhone inside UTM SE (`PHONE.md`).  An answer of `tellme` is slow there: on the
owner's iPhone 24 seconds for a short one, 15.8 to read 36 tokens and 8.2 to write 13.  The
emulator goes through the model's arithmetic one instruction at a time; the memory is nearly
too small; and each new version is a new virtual machine with an empty `/home`.  An app of our own
can fix all three.

iOS does not let an app take over the processor or run code that Apple has not
signed.  So the app has an emulator too.  What is new is that it hands the model's arithmetic to the
real chip.

## The parts

```
 iPhone app (Objective-C)       screen, keyboard, files
 ├── emulator (C)               an ARM computer with just what kappara uses
 │    └── kappara               the same kernel, shell, network and programs as today
 └── model (C)                  cmd/bigmodel.h, run directly by the iPhone's chip
```

- **Emulator.**  Our own, in C, in `ios/`.  It has to do only what kappara needs: the kernel uses
  113 different instructions, one interrupt controller, a timer, a serial port, and virtio for disk
  and network.
- **AI device.**  kappara sees a device on the bus, like an accelerator card.  A program says
  "read these tokens" and "how likely is each next token", and the card answers.  Choosing the
  words, the manual, and the check of every sentence stay in `tellme`.
- **Screen.**  A terminal, and a row of keys: Esc, Ctrl, Tab, arrows, `|`, `/`.
- **`/home`.**  A disk file in the app's folder.  It stays when the app is updated, and the Files
  app shows it.
- **Network.**  Outgoing connections as today, through the app's sockets.

The model is not inside the app.  The app fetches it once, 0.9 GB, checks it, and keeps it, so that an
update is a small download.  It is mapped from the file, so iOS can drop its pages when
memory is short, and kappara needs 256 MB and not 1536.

Everything stays in this repository.  `make` and UTM go on working.

## Steps

Each ends with something that can be checked.  After steps 1 and 2 we decide whether to go on.

| Step | What | Done when |
|---|---|---|
| 1 | The emulator, on a PC | kappara reaches its prompt, `test all` passes 20/20, and it is about as fast as in UTM or faster |
| 2 | The model on ARM chips and the AI device | the scores are the same to the last bit as in [`BENCHMARK.md`](BENCHMARK.md), and the speed is measured on GitHub's Macs, whose chips are relatives of the iPhone's |
| 3 | The app in the simulated iPhone | a picture of the prompt, made by GitHub |
| 4 | TestFlight | kappara starts on the owner's iPhone |
| 5 | Network, keyboard row, model download, `/home` | `tellme`, `ping` and `vi` work, and files survive an update |

Until step 4 no Apple account is needed, and at no point a Mac: GitHub builds, signs and uploads.

## What the owner does, for step 4

1. In App Store Connect: accept new agreements, and add the app with a name and a bundle ID.
2. Create an App Store Connect API key and store it in the repository's Actions secrets.  It must never
   be in the code or in a chat, because this repository is public.
3. Install it from TestFlight as an internal tester.

## What can go wrong

- **Our emulator may be slower than UTM's**, which has been tuned for years.  Then the shell and
  the small model get slower while the big one gets faster.  Step 1 measures it before anything depends on it.
- **Mistakes in the emulator** look like bugs in kappara.  So the same tests run in QEMU and in it, and
  their results are compared.
- **How fast the model gets is not known yet.**  Step 2 measures it.
- **iOS stops an app in the background.**  kappara pauses then; a long answer has to wait.
- **TestFlight versions end after 90 days** and need a new upload.
- **The App Store has rules for emulators** and for downloaded data.  TestFlight for one's own team needs no
  review.  Before a public release the rules have to be read again.

## Not in this plan

A graphics screen, several windows, the iPad, Apple's neural chip, and the public App Store.
