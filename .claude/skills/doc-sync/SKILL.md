---
name: doc-sync
description: Audit current changes against kappara's mandatory doc-update table from CLAUDE.md. Use after kernel edits, before commits, or when the user asks "what docs need updating?", "doc audit", "did I miss any docs?", "doc sync". Surfaces concrete missing doc edits — not vague reminders.
---

# Doc-sync audit

CLAUDE.md is explicit: "a commit that changes a public-facing command, a syscall number, a major number, a /proc file, or a build target without updating the relevant docs is **incomplete**. Treat the doc edit as part of the same commit, not a follow-up."

## Mapping table (authoritative)

| Touched files / change                                              | Required doc                |
|---------------------------------------------------------------------|-----------------------------|
| `user/init.c` — new/changed shell command, help text                | `docs/SHELL.md`             |
| `user/init.c` — `ked` / `vi` editor behavior                        | `docs/KED.md`, `docs/VI.md` |
| `uts/os/fs/procfs.c`, new `/proc/*` STREAMS cdev                    | `docs/PROCFS.md`            |
| New `/dev/*` major (touches `include/kappara/io/cdevsw.h`)          | `docs/PROCFS.md`            |
| `uts/os/proc/sched.c`, `uts/os/fs/vfs.c`, `uts/os/io/stream*.c`, `uts/os/proc/signal.c`, `uts/os/core/pmm.c`, `uts/aarch64/mmu.c`, `uts/virt/boot.S`, `uts/virt/gic.c`, `uts/virt/timer.c` | `docs/ARCHITECTURE.md` |
| `uts/virt/ena.c`, `uts/virt/nvme.c`, `uts/virt/acpi.c`, `uts/virt/pcie.c`, `uts/virt/efi_main.c` — AWS/Graviton driver changes | `docs/AWS.md` |
| `Makefile` (build targets, CFLAGS, ARCH), QEMU rig changes          | `docs/BUILDING.md`          |
| Top-level structure, status, what-works list                         | `README.md`                 |
| `cmd/tellme.c`, `cmd/meaning.h`, `cmd/look.h`, `tools/index-manual.c`, `man/`, `models/minilm/` | `docs/TELLME.md`            |
| `tools/make-utm.py`, the `phone` CI job                             | `docs/PHONE.md`             |
| ftrace API or workflow                                              | `docs/FTRACE.md`            |
| New syscall number (`include/kappara/abi/syscall.h`)                | `docs/ARCHITECTURE.md` (Syscall section) |

## Procedure

1. Collect touched files:
   ```sh
   git diff --name-only HEAD
   git diff --cached --name-only
   ```
2. For each touched code file, look up required docs from the table.
3. Cross-reference: are those docs also in the diff?
4. **Report shape:**
   - **OK**: list code-file → doc pairs that are covered
   - **MISSING**: code-file → doc that needs an edit, with a one-sentence suggestion of what to add (e.g. "user/init.c added `cmd_foo` → docs/SHELL.md needs an entry under 'Commands' between `ftrace` and `help`")
   - **NOT NEEDED**: changes that don't trigger any rule (e.g. internal kernel refactor with no public surface)

## Output discipline

- Be concrete. "Update SHELL.md" is useless. "SHELL.md needs an entry for `cmd_ftrace` with synopsis + the four sub-verbs" is useful.
- Don't lecture about the policy — the user knows. Just give the audit result.
- If the doc edit is already in the diff but the content looks thin, say so once and stop.
