# Running kappara on an iPhone

kappara runs on the phone itself, inside
[UTM SE](https://apps.apple.com/app/id1564628856), a free App Store app
that is QEMU for iOS.  No server, no Mac and no jailbreak are involved.

## Install

`make phone` packs the kernel into `build/kappara.utm.zip`, a complete
virtual machine of about 30 MB.  Either way of getting it into UTM works:

- **From the link (easiest).**  With UTM SE installed, paste this into
  Safari's address bar and confirm the download in UTM:

  ```
  utm://downloadVM?url=https://github.com/teoleg/kappara/releases/download/phone/kappara.utm.zip
  ```

  It always gives the newest build: CI replaces that file after every push
  to `main` or the development branch whose tests pass (the `phone` job in
  `.github/workflows/build.yml`).
- **From a file.**  Save the zip to the Files app and tap it to unzip; UTM
  cannot open the zip itself.  Then, in UTM, tap `+`, choose "Open..." at the
  bottom under "Existing", and pick the `.utm`.  If that fails, use Files
  to move it into "On My iPhone" > "UTM SE" and reopen UTM: it
  lists every VM in that folder.

Press play in UTM, and the boot log and the `kappara:/#` prompt appear in
its terminal.

To update, open the link again.  Every build has its own name, such as
`kappara-0.392`, so it installs next to the old one; the higher number is
the newer build, and the shell prints the same number when it starts.  Once
it works, delete the old VM: stop it, then touch and hold it in the list and
choose Delete.

UTM does not replace a VM, and refuses to install one whose name it already
has.  That is also what happens when the link is opened twice for one build.

## Try it

`tellme what can i do here` answers questions about the system, also about how it is
made (`tellme how is the scheduler implemented`), and `teach` adds answers.  `man`
lists the manual.  [`TELLME.md`](TELLME.md) shows how
to add a page, from the phone.

`story` runs a small language model on the phone and prints the story as it
is written, after a second or so of loading.  `story Tom had a red car`
continues your words.

## What to expect

- **It is slow.**  iOS does not let App Store apps generate machine code,
  so UTM SE interprets every instruction.  In a QEMU built the same way
  (`--enable-tcg-interpreter`) on a PC, the prompt still comes up in about
  a second and `test all` passes 17/17.  Heavy math suffers most.
  What costs time is the number of instructions, not the work each one does,
  so `story` packs 16 multiply-adds into one (SDOT).  That is why the VM's
  CPU is a `cortex-a76`.  In that same QEMU on a PC it writes 2.6 words per
  second.  An iPhone ran an earlier, smaller model at 27.1 words per second,
  3 times faster than the PC did.
- **`/home` is lost at power-off.**  The NVMe driver finds its disk through
  ACPI, which exists only when booting with UEFI firmware.  The bundle boots
  the kernel directly, so `/home` is the RAM disk.
- **Networking is outbound only.**  The VM gets an address by DHCP and
  can open connections; no ports are forwarded into it.
- iOS suspends UTM when it is in the background.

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
`make smoke-tellme` tests both cases.

The config keys follow UTM's own source, `Configuration/UTMQemuConfiguration*.swift`.
`tools/make-utm.py` is the only place that knows them.
