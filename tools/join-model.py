#!/usr/bin/env python3
"""Put the kernel and a language model in one ELF file (ADR-0005).

    join-model.py KERNEL.img MODEL OUT.elf

QEMU loads each segment to its place before the kernel starts.  The model goes to
MODEL_BASE of include/kappara/io/modeldev.h.  With "test:MEGABYTES" as MODEL,
it is a file of that size which only has the right start: for `test model`.
"""
import os, shutil, struct, sys, zlib

KERNEL, MODEL = 0x40200000, 0x60000000
PAGE = 1 << 16


def join(kernel, model, out):
    if model.startswith("test:"):
        size = int(model[5:]) << 20
        first = struct.pack("<8sQII", b"KAPMODEL", size, 0, 0)
        start = first + struct.pack("<I", zlib.crc32(first))
    else:
        size, start = os.path.getsize(model), None
    at1 = PAGE
    k = os.path.getsize(kernel)
    at2 = (at1 + k + PAGE - 1) // PAGE * PAGE
    # ELF64, little-endian, executable, AArch64, two segments to load
    head = struct.pack("<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01", 2, 183, 1, KERNEL,
                       64, 0, 0, 64, 56, 2, 0, 0, 0)
    for flags, at, to, n in ((7, at1, KERNEL, k), (4, at2, MODEL, size)):
        head += struct.pack("<IIQQQQQQ", 1, flags, at, to, to, n, n, PAGE)
    with open(out, "wb") as f:
        f.write(head)
        f.seek(at1)
        with open(kernel, "rb") as src:
            shutil.copyfileobj(src, f)
        f.seek(at2)
        if start:
            f.write(start)
            f.truncate(at2 + size)
            for mb in range(1, size >> 20):         # something to add up
                f.seek(at2 + (mb << 20))
                f.write(struct.pack("<Q", mb * 0x9E3779B97F4A7C15 % 2**64))
        else:
            with open(model, "rb") as src:
                shutil.copyfileobj(src, f, 1 << 24)


if __name__ == "__main__":
    join(*sys.argv[1:])
