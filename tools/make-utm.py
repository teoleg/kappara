#!/usr/bin/env python3
"""Pack kernel.img into a UTM virtual machine for iPhone / iPad / Mac.

  make-utm.py build/kernel.img build/kappara-test.utm.zip NAME
        write the bundle; NAME is what UTM lists the VM as
  make-utm.py --big MB build/kappara-big.elf build/kappara.utm.zip NAME
        the same with MB of memory, for the kernel with the big model (ADR-0005)
  make-utm.py --test MB test.elf build/phonetest.utm.zip NAME
        the same for the phone test: MB of memory, 4 CPUs, no disk, no network
  make-utm.py --args build/kappara.utm.zip DIR         unpack it into DIR and
        print the QEMU arguments UTM derives from its config, one per line
        (serial goes to stdio instead of UTM's terminal), for `make phone-run`

A .utm is a directory: config.plist (UTM configuration version 4) plus
Data/ holding the images it names: the kernel, and an empty disk for /home.  UTM installs one from a zip, and
only finds it if the zip has an explicit entry for the directory.  It then
renames the directory to the VM's name, which fails if a VM of that name is
already installed: NAME has to differ from one build to the next.
"""
import plistlib, struct, sys, uuid, zipfile
from pathlib import Path

KERNEL = "kernel.img"
HOME = "home.qcow2"
HOME_BYTES = 1 << 30  # the file only grows as the disk is used
# Fixed date, UUIDs from the name: same kernel and name, same zip.
DATE = (1980, 1, 1, 0, 0, 0)


def empty_disk(size):
    """A qcow2 image (version 2) with nothing in it: header, reference counts,
    and the first-level table, 64 KB each."""
    cluster = 1 << 16
    header = struct.pack(">4sIQIIQIIQQIIQ", b"QFI\xfb", 2, 0, 0, 16, size, 0,
                         -(-size // (cluster * cluster // 8)), 3 * cluster,
                         cluster, 1, 0, 0)
    clusters = [header, struct.pack(">Q", 2 * cluster),
                struct.pack(">4H", 1, 1, 1, 1), b""]
    return b"".join(c.ljust(cluster, b"\0") for c in clusters)


def config(vm_name, memory=256):
    ident = lambda what: str(uuid.uuid5(uuid.NAMESPACE_URL, f"{vm_name}/{what}")).upper()
    return {
        "Backend": "QEMU",
        "ConfigurationVersion": 4,
        "Information": {
            "Name": vm_name, "IconCustom": False, "UUID": ident("vm"),
            "Notes": "SVR4-flavored Unix-like kernel. Files in /home are kept in "
                     "this virtual machine; deleting it deletes them.",
        },
        "System": {
            "Architecture": "aarch64", "Target": "virt", 
            # The CPU with the widest vectors, for `tellme` (ADR-0004).
            "CPU": "max",
            "CPUFlagsAdd": [], "CPUFlagsRemove": [], "CPUCount": 4,
            "ForceMulticore": True, "MemorySize": memory,
            # MB for translated code.  kappara is small, and a phone short of memory.
            "JITCacheSize": 64,
        },
        "QEMU": {
            "DebugLog": False, "UEFIBoot": False, "RNGDevice": False,
            "BalloonDevice": False, "TPMDevice": False, "Hypervisor": False,
            "TSO": False, "RTCLocalTime": False, "PS2Controller": False,
            "MachinePropertyOverride": "gic-version=3",
            # The virtio drivers speak virtio-mmio v2 only.  UTM would put
            # the disk on PCI, which kappara finds only with UEFI, so the
            # drive has no interface below and gets its device here.
            "AdditionalArguments": ["-global virtio-mmio.force-legacy=false",
                f"-device virtio-blk-device,drive=drive{ident('home')}"],
        },
        "Input": {"UsbBusSupport": "Disabled", "UsbSharing": False,
                  "MaximumUsbShare": 0},
        "Sharing": {"DirectoryShareMode": "None", "DirectoryShareReadOnly": False,
                    "ClipboardSharing": False},
        "Display": [],
        "Sound": [],
        "Drive": [{"Identifier": ident("kernel"), "ImageName": KERNEL,
                   "ImageType": "LinuxKernel", "Interface": "None",
                   "InterfaceVersion": 1, "ReadOnly": True},
                  {"Identifier": ident("home"), "ImageName": HOME,
                   "ImageType": "Disk", "Interface": "None",
                   "InterfaceVersion": 1, "ReadOnly": False}],
        "Network": [{"Mode": "Emulated", "Hardware": "virtio-net-device",
                     "MacAddress": "52:54:00:12:34:56",
                     "IsolateFromHost": False, "PortForward": []}],
        "Serial": [{"Mode": "Terminal", "Target": "Auto",
                    "Terminal": {"Font": "Menlo", "FontSize": 12,
                                 "ForegroundColor": "#ffffff",
                                 "BackgroundColor": "#000000",
                                 "CursorBlink": True}}],
    }


def test_config(vm_name, memory):
    c = config(vm_name, memory)
    c["Information"]["Notes"] = "Measures speed and memory. Delete it afterwards."
    c["QEMU"]["AdditionalArguments"] = []
    del c["Drive"][1:]
    c["Network"] = []
    return c


def pack(kernel, out, vm_name, test_memory=0, memory=256):
    files = [("config.plist", plistlib.dumps(test_config(vm_name, test_memory)
                                             if test_memory else config(vm_name, memory))),
             ("Data/", b""), ("Data/" + KERNEL, Path(kernel).read_bytes())]
    if not test_memory:
        files.append(("Data/" + HOME, empty_disk(HOME_BYTES)))
    top = f"{vm_name}.utm/"
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data in [("", b"")] + files:
            name = top + name
            info = zipfile.ZipInfo(name, DATE)
            isdir = name.endswith("/")
            info.external_attr = ((0o40755 << 16) | 0x10) if isdir else (0o100644 << 16)
            info.compress_type = zipfile.ZIP_STORED if isdir else zipfile.ZIP_DEFLATED
            z.writestr(info, data)


def qemu_args(bundle, into):
    """What UTM's UTMQemuConfiguration+Arguments.swift does with our config."""
    with zipfile.ZipFile(bundle) as z:
        z.extractall(into)
        vm = Path(into) / z.namelist()[0]
    c = plistlib.loads((vm / "config.plist").read_bytes())
    s, q, net = c["System"], c["QEMU"], c["Network"]
    args = ["-nodefaults", "-vga", "none"]
    if net:
        args += ["-device", f"{net[0]['Hardware']},mac={net[0]['MacAddress']},netdev=net0",
                 "-netdev", "user,id=net0"]
    args += ["-nographic", "-chardev", "stdio,id=term0,signal=off",
            "-serial", "chardev:term0",
            "-cpu", s["CPU"], "-smp", f"cpus={s['CPUCount']}",
            "-machine", f"{s['Target']},{q['MachinePropertyOverride']},virtualization=on",
            "-accel", "tcg" + ",thread=multi" * s["ForceMulticore"]
            + f",tb-size={s['JITCacheSize']}" * (s["JITCacheSize"] > 0), "-m", str(s["MemorySize"]), "-audio", "none",
            "-kernel", str(vm / "Data" / c["Drive"][0]["ImageName"])]
    for d in c["Drive"][1:]:
        args += ["-drive", f"if=none,media=disk,id=drive{d['Identifier']},"
                 f"file.filename={vm / 'Data' / d['ImageName']},"
                 "discard=unmap,detect-zeroes=unmap,file.locking=off"]
    for extra in q["AdditionalArguments"]:
        args += extra.split()
    return args


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--args":
        print("\n".join(qemu_args(sys.argv[2], sys.argv[3])))
    elif len(sys.argv) == 6 and sys.argv[1] == "--test":
        pack(*sys.argv[3:], test_memory=int(sys.argv[2]))
    elif len(sys.argv) == 6 and sys.argv[1] == "--big":
        pack(*sys.argv[3:], memory=int(sys.argv[2]))
    elif len(sys.argv) == 4:
        pack(*sys.argv[1:])
    else:
        sys.exit(__doc__)
