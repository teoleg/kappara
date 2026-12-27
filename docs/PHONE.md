# Running kappara on an iPhone

kappara runs on the phone itself, inside
[UTM SE](https://apps.apple.com/app/id1564628856), a free App Store app
that is QEMU for iOS.  No server, no Mac and no jailbreak are involved.

**This version has no language model**: `tellme` finds the texts and shows them as they are.
The model that writes the answers needs 3 GB of memory in a virtual machine, more than iOS
gives UTM, so it is in kappara's own app ([`APP.md`](APP.md), ADR-0014), which is also many times
as fast.

## Install

`make phone` packs the kernel into `build/kappara.utm.zip`, a complete
virtual machine.  It is a download of 22 MB and uses 256 MB of memory.  Either way of getting it into UTM works:

- **From the link (easiest).**  With UTM SE installed, paste this into
  Safari's address bar and confirm the download in UTM:

  ```
  utm://downloadVM?url=https://github.com/teoleg/kappara/releases/download/phone/kappara.utm.zip
  ```

  CI replaces that file when the number in `models/gemma4/release` changes and the
  tests pass (the `phone` job in `.github/workflows/build.yml`), not after every push: the same job
  makes the model for the app, which takes hours.
- **From a file.**  Save the zip to the Files app and tap it to unzip; UTM
  cannot open the zip itself.  Then, in UTM, tap `+`, choose "Open..." at the
  bottom under "Existing", and pick the `.utm`.  If that fails, use Files
  to move it into "On My iPhone" > "UTM SE" and reopen UTM: it
  lists every VM in that folder.

When UTM says that memory is low, stop other virtual machines and close other
apps.  iOS may close UTM when they need the memory; the files in `/home` survive that.

Press play in UTM, and the boot log and the `kappara:/#` prompt appear in
its terminal.

To update, open the link again.  Every build has its own name, such as
`kappara-0.392`, so it installs next to the old one; the higher number is
the newer build, and the shell prints the same number when it starts.  The new one
starts with an empty `/home`; see "Your files" before you delete the old VM (stop it,
then touch and hold it in the list and choose Delete).

UTM does not replace a VM, and refuses to install one whose name it already
has.  That is also what happens when the link is opened twice for one build.

## Your files

`/home` is on a disk that belongs to the virtual machine, `home.qcow2`.  Files stay there
when you restart kappara, close UTM or restart the phone, and so does what `teach` and
`tellme` learned.  A write is on the disk when the command returns, so it does not matter
that iOS ends apps without a warning.  `mount` shows `vioblk0` on `/home`.

**A new version comes with a new, empty disk**, and deleting a virtual machine deletes
its disk.  There is no way yet to take the files along.  A new version could use the old
`home.qcow2`, but the Files app shows a virtual machine as one file and does not let you in, also
after it is renamed.  For what you taught: `teach -l` in
the old one prints it as text that can be copied.

iOS lets no app use a partition of the phone itself.  UTM can also share a folder of the
Files app with a virtual machine.  kappara cannot use that yet: it needs PCI
without UEFI, a virtio-9p driver and a filesystem on top.

The disk may grow to 1 GB, and `/home` can use all of it.  `mount` shows how much is free.  A disk
of an older version is converted at the first start, with all its files.  After that the older
version cannot read it.

## Try it

`tellme what can i do here` answers questions about the system, also about how it is
made (`tellme how is the scheduler implemented`).  `man`
lists the manual.  [`TELLME.md`](TELLME.md) shows how
to add a page, from the phone.

## What to expect

- **It is slow.**  iOS does not let App Store apps generate machine code,
  so UTM SE interprets every instruction.  In a QEMU built the same way
  (`--enable-tcg-interpreter`) on a PC, the prompt still comes up in about
  a second and `test all` passed, all 22 tests of that day.  Heavy math suffers most.
  What costs time is the number of instructions, not the work each one does,
  so the search of `tellme` packs up to 256 multiply-adds into one (SVE).  That is why
  the VM's CPU is `max`, the one with the widest vectors; `cat - /proc/cpuload` shows
  2048 bits.  The VM has 4 CPUs, which run at the same time.  In that same QEMU on a PC an answer takes 1.5 to 3 seconds.
- **Networking is outbound only.**  The VM gets an address by DHCP and
  can open connections; no ports are forwarded into it.
- iOS suspends UTM when it is in the background.

## The phone test

A bigger model needs to know what a phone can give it.  The phone test is a small virtual
machine of its own, without kappara (`tools/phonetest/`):

```
utm://downloadVM?url=https://github.com/teoleg/kappara/releases/download/phone/phonetest.utm.zip
```

It takes about a minute and prints:

- **How fast the inner loops of a language model run** on 1, 2 and 4 CPUs, in million weights per
  second: with 8 and with 4 bits per weight for writing an answer, and with SME's matrix
  instruction (SMOPA) for reading text.
- **Whether SMOPA gives correct results.**  In QEMU 8.2 three quarters of them are wrong.
- **How much memory iOS lets UTM use.**  The test uses 128 MB more at each step, up to 2816 MB.
  When iOS does not allow more, it closes UTM without a message, so watch the numbers.
  Nothing is damaged by that, but save what you are doing in other virtual machines first.

On an iPhone with 6 GB, with UTM SE:

| Million weights per second | 1 CPU | 2 CPUs | 4 CPUs |
|----------------------------|-------|--------|--------|
| 8 bits, writing            | 2498  | 4467   | 5766   |
| 4 bits, writing            | 2632  | 4500   | 5910   |
| 8 bits, reading (SMOPA)    | 2513  | 4618   | 4841   |

SMOPA was correct at every vector size, but no faster.  All 2816 MB could be used.

Delete it afterwards.  `make phonetest-run` runs the same bundle on a PC.

## If the network does not work

Run these in order; the first one that fails says where the problem is:

| Command           | Tests                                          |
|-------------------|------------------------------------------------|
| `ifconfig`        | DHCP: `eth0` should have `10.0.2.15`           |
| `ping 10.0.2.2`   | kappara's network driver, up to UTM's router   |
| `host google.com` | DNS, through the phone's own connection        |
| `ping google.com` | Outside traffic                                |
| `cat /proc/arp`   | The router's hardware address, learned at boot |

`halt` switches the virtual machine off.

## Checking it without a phone

`make phone-run` unpacks the same zip and starts QEMU with the arguments
UTM derives from its config, with the terminal on stdio.  One difference
from `make run` matters: UTM adds `virtualization=on`, so the kernel is
entered at EL2.  The power-off call depends on that (`uts/virt/psci.c`), and
`make smoke-tellme` tests both cases.  Every `make phone-run` starts with a new disk;
`make smoke-disk` checks that files survive when QEMU is killed.

The config keys follow UTM's own source, `Configuration/UTMQemuConfiguration*.swift`.
`tools/make-utm.py` is the only place that knows them.
