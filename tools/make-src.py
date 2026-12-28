#!/usr/bin/env python3
"""make-src.py OUT.S MANUAL FILE... -- the table of /usr/src (uts/os/user/user.c, usr_src_init)

An entry is the path of a FILE, and its text, byte for byte as it is now.  So what a kernel
shows under /usr/src is what it was made from: make runs this again when one of them changes.

Most of the texts are in the kernel already, inside MANUAL, which man and tellme read.  Such a
text is not stored a second time: its entry points to the place there.  The place is found by
looking for the whole text, so nothing here knows how MANUAL is laid out.

The last path comes first.  A new name goes to the front of its directory (new_dentry in
uts/os/fs/vfs.c), so ls then shows the names in order."""
import sys


def main():
    out, manual, files = sys.argv[1], sys.argv[2], sys.argv[3:]
    with open(manual, "rb") as f:
        held = f.read()
    entries, names, texts, more = [], [], [], 0
    for i, path in enumerate(sorted(files, key=lambda p: p.split("/"), reverse=True)):
        with open(path, "rb") as f:
            text = f.read()
        at = held.find(text) if text else 0
        where = f"manual_start + {at}" if at >= 0 else f"text{i}"
        if at < 0:
            texts.append(f'text{i}:\t.incbin "{path}"\n')
            more += len(text)
        names.append(f'name{i}:\t.asciz "{path}"\n')
        entries.append(f"\t.quad name{i}, {where}, {len(text)}, 0\n")
    with open(out, "w") as f:
        f.write("/* Made by tools/make-src.py: struct src_file, uts/os/user/user.c */\n"
                '\t.section ".rodata.usr_src","a",%progbits\n\t.balign 8\n'
                "\t.global usr_src_start\n\t.global usr_src_end\nusr_src_start:\n"
                + "".join(entries) + "usr_src_end:\n" + "".join(names) + "".join(texts))
    print(f"/usr/src: {len(files)} files, {more // 1024} KB that the kernel did not have yet")


main()
