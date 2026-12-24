#!/usr/bin/env python3
"""Pack kernel.img into a UTM virtual machine for iPhone / iPad / Mac.

  make-utm.py build/kernel.img build/kappara.utm.zip NAME
        write the bundle; NAME is what UTM lists the VM as
  make-utm.py --args build/kappara.utm.zip DIR         unpack it into DIR and
        print the QEMU arguments UTM derives from its config, one per line
        (serial goes to stdio instead of UTM's terminal), for `make phone-run`

A .utm is a directory: config.plist (UTM configuration version 4) plus
Data/ holding the images it names.  UTM installs one from a zip, and
only finds it if the zip has an explicit entry for the directory.  It then
renames the directory to the VM's name, which fails if a VM of that name is
already installed: NAME has to differ from one build to the next.
"""
import plistlib, sys, uuid, zipfile
from pathlib import Path

KERNEL = "kernel.img"
# Fixed date, UUIDs from the name: same kernel and name, same zip.
DATE = (1980, 1, 1, 0, 0, 0)


def config(vm_name):
    ident = lambda what: str(uuid.uuid5(uuid.NAMESPACE_URL, f"{vm_name}/{what}")).upper()
    return {
        "Backend": "QEMU",
        "ConfigurationVersion": 4,
        "Information": {
            "Name": vm_name, "IconCustom": False, "UUID": ident("vm"),
            "Notes": "SVR4-flavored Unix-like kernel. /home is lost at power-off.",
        },
        "System": {
            "Architecture": "aarch64", "Target": "virt", 
            # Not cortex-a72: `story` needs SDOT to be fast.
            "CPU": "cortex-a76",
            "CPUFlagsAdd": [], "CPUFlagsRemove": [], "CPUCount": 1,
            "ForceMulticore": False, "MemorySize": 256, "JITCacheSize": 0,
        },
        "QEMU": {
            "DebugLog": False, "UEFIBoot": False, "RNGDevice": False,
            "BalloonDevice": False, "TPMDevice": False, "Hypervisor": False,
            "TSO": False, "RTCLocalTime": False, "PS2Controller": False,
            "MachinePropertyOverride": "gic-version=3",
            # The virtio-net driver speaks virtio-mmio v2 only.
            "AdditionalArguments": ["-global virtio-mmio.force-legacy=false"],
        },
        "Input": {"UsbBusSupport": "Disabled", "UsbSharing": False,
                  "MaximumUsbShare": 0},
        "Sharing": {"DirectoryShareMode": "None", "DirectoryShareReadOnly": False,
                    "ClipboardSharing": False},
        "Display": [],
        "Sound": [],
        "Drive": [{"Identifier": ident("kernel"), "ImageName": KERNEL,
                   "ImageType": "LinuxKernel", "Interface": "None",
                   "InterfaceVersion": 1, "ReadOnly": True}],
        "Network": [{"Mode": "Emulated", "Hardware": "virtio-net-device",
                     "MacAddress": "52:54:00:12:34:56",
                     "IsolateFromHost": False, "PortForward": []}],
        "Serial": [{"Mode": "Terminal", "Target": "Auto",
                    "Terminal": {"Font": "Menlo", "FontSize": 12,
                                 "ForegroundColor": "#ffffff",
                                 "BackgroundColor": "#000000",
                                 "CursorBlink": True}}],
    }


def pack(kernel, out, vm_name):
    top = f"{vm_name}.utm/"
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data in ((top, b""),
                           (top + "config.plist", plistlib.dumps(config(vm_name))),
                           (top + "Data/", b""),
                           (top + "Data/" + KERNEL, Path(kernel).read_bytes())):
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
    s, q, net = c["System"], c["QEMU"], c["Network"][0]
    args = ["-nodefaults", "-vga", "none",
            "-device", f"{net['Hardware']},mac={net['MacAddress']},netdev=net0",
            "-netdev", "user,id=net0",
            "-nographic", "-chardev", "stdio,id=term0,signal=off",
            "-serial", "chardev:term0",
            "-cpu", s["CPU"], "-smp", f"cpus={s['CPUCount']}",
            "-machine", f"{s['Target']},{q['MachinePropertyOverride']},virtualization=on",
            "-accel", "tcg", "-m", str(s["MemorySize"]), "-audio", "none",
            "-kernel", str(vm / "Data" / c["Drive"][0]["ImageName"])]
    for extra in q["AdditionalArguments"]:
        args += extra.split()
    return args


if __name__ == "__main__":
    if len(sys.argv) == 4 and sys.argv[1] == "--args":
        print("\n".join(qemu_args(sys.argv[2], sys.argv[3])))
    elif len(sys.argv) == 4:
        pack(*sys.argv[1:])
    else:
        sys.exit(__doc__)
